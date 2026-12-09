/*
 * LimiterDsp.h - RT-safe stereo Lookahead Brickwall Limiter & Soft Clipper DSP
 *
 * Copyright (c) 2026 OpenLoops Studio Contributors
 *
 * This file is part of OpenLoops Studio (forked from LMMS).
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 */

#ifndef OPENLOOPS_LIMITER_DSP_H
#define OPENLOOPS_LIMITER_DSP_H

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>

#include "SampleFrame.h"

namespace lmms
{

enum class LimiterMode : int
{
	Brickwall = 0, // Transparent lookahead brickwall peak limiter
	SoftClip = 1,  // Smooth tanh soft clipper (Fruity Soft Clipper style)
	WarmSat = 2    // Asymmetric soft saturator + ceiling guard
};

class StereoLimiterDsp
{
public:
	static constexpr int kMaxLookaheadSamples = 2048; // > 10 ms even at 192 kHz

	struct Params
	{
		float inputGainDb = 0.0f;   // -12 .. +24 dB
		float ceilingDb = -0.3f;    // -24 .. 0 dB
		float releaseMs = 80.0f;    // 5 .. 1000 ms
		float lookaheadMs = 2.0f;   // 0 .. 10 ms
		LimiterMode mode = LimiterMode::Brickwall;
	};

	StereoLimiterDsp()
	{
		reset();
	}

	void reset() noexcept
	{
		m_delayBuf.fill(SampleFrame{0.0f, 0.0f});
		m_peakRing.fill(0.0f);
		m_writePos = 0;
		m_envelope = 1.0f;
		m_currentGainReductionDb.store(0.0f, std::memory_order_relaxed);
		m_outputPeakL.store(0.0f, std::memory_order_relaxed);
		m_outputPeakR.store(0.0f, std::memory_order_relaxed);
	}

	static int computeLookaheadSamples(float lookaheadMs, double sampleRate) noexcept
	{
		if (lookaheadMs <= 0.0f || sampleRate <= 0.0) { return 0; }
		const int s = static_cast<int>(std::lround(static_cast<double>(lookaheadMs) * 0.001 * sampleRate));
		return std::clamp(s, 0, kMaxLookaheadSamples - 1);
	}

	void processBlock(SampleFrame* buf, int frames, double sampleRate, const Params& p) noexcept
	{
		if (!buf || frames <= 0) { return; }

		const double sr = sampleRate > 0.0 ? sampleRate : 44100.0;
		const float inGain = std::pow(10.0f, std::clamp(p.inputGainDb, -24.0f, 36.0f) / 20.0f);
		const float ceiling = std::pow(10.0f, std::clamp(p.ceilingDb, -36.0f, 0.0f) / 20.0f);
		const float releaseSec = std::clamp(p.releaseMs, 5.0f, 2000.0f) * 0.001f;
		const float releaseCoeff = std::exp(-1.0f / static_cast<float>(releaseSec * sr));

		const int lookahead = (p.mode == LimiterMode::Brickwall)
			? computeLookaheadSamples(p.lookaheadMs, sr)
			: 0;
		const float attackCoeff = lookahead > 0
			? std::exp(-3.0f / static_cast<float>(lookahead))
			: 0.0f;

		float maxGrDb = 0.0f;
		float peakL = 0.0f;
		float peakR = 0.0f;

		for (int i = 0; i < frames; ++i)
		{
			float xL = buf[i][0] * inGain;
			float xR = buf[i][1] * inGain;
			if (!std::isfinite(xL)) { xL = 0.0f; }
			if (!std::isfinite(xR)) { xR = 0.0f; }

			float outL = xL;
			float outR = xR;

			if (p.mode == LimiterMode::SoftClip)
			{
				const float safeCeil = std::max(ceiling, 1e-4f);
				outL = safeCeil * std::tanh(xL / safeCeil);
				outR = safeCeil * std::tanh(xR / safeCeil);
				const float inPeak = std::max(std::abs(xL), std::abs(xR));
				const float outPeak = std::max(std::abs(outL), std::abs(outR));
				if (inPeak > outPeak && inPeak > 1e-6f)
				{
					const float grDb = 20.0f * std::log10(inPeak / std::max(outPeak, 1e-6f));
					maxGrDb = std::max(maxGrDb, grDb);
				}
			}
			else if (p.mode == LimiterMode::WarmSat)
			{
				const float safeCeil = std::max(ceiling, 1e-4f);
				auto sat = [safeCeil](float x) noexcept -> float {
					const float n = x / safeCeil;
					// Mild asymmetric warm saturation soft-clipped to [-safeCeil, +safeCeil]
					const float y = (n >= 0.0f)
						? std::tanh(n)
						: std::tanh(n * 0.92f) / 0.92f;
					return std::clamp(y * safeCeil, -safeCeil, safeCeil);
				};
				outL = sat(xL);
				outR = sat(xR);
				const float inPeak = std::max(std::abs(xL), std::abs(xR));
				const float outPeak = std::max(std::abs(outL), std::abs(outR));
				if (inPeak > outPeak && inPeak > 1e-6f)
				{
					const float grDb = 20.0f * std::log10(inPeak / std::max(outPeak, 1e-6f));
					maxGrDb = std::max(maxGrDb, grDb);
				}
			}
			else
			{
				// Brickwall lookahead peak limiter
				const float samplePeak = std::max(std::abs(xL), std::abs(xR));
				m_delayBuf[static_cast<size_t>(m_writePos)] = SampleFrame{xL, xR};
				m_peakRing[static_cast<size_t>(m_writePos)] = samplePeak;

				const int readPos = (m_writePos - lookahead + kMaxLookaheadSamples) % kMaxLookaheadSamples;
				const SampleFrame delayed = m_delayBuf[static_cast<size_t>(readPos)];

				// Find maximum peak in lookahead window (or current sample when lookahead == 0)
				float windowPeak = samplePeak;
				if (lookahead > 0)
				{
					for (int k = 1; k <= lookahead; ++k)
					{
						const int idx = (m_writePos - k + kMaxLookaheadSamples) % kMaxLookaheadSamples;
						windowPeak = std::max(windowPeak, m_peakRing[static_cast<size_t>(idx)]);
					}
				}

				const float targetGain = (windowPeak > ceiling && windowPeak > 1e-6f)
					? (ceiling / windowPeak)
					: 1.0f;

				if (targetGain < m_envelope)
				{
					m_envelope = (lookahead > 0)
						? (attackCoeff * m_envelope + (1.0f - attackCoeff) * targetGain)
						: targetGain;
					// Never exceed the gain needed for the sample exiting the delay line
					const float delayedPeak = std::max(std::abs(delayed[0]), std::abs(delayed[1]));
					if (delayedPeak * m_envelope > ceiling && delayedPeak > 1e-6f)
					{
						m_envelope = ceiling / delayedPeak;
					}
				}
				else
				{
					m_envelope = releaseCoeff * m_envelope + (1.0f - releaseCoeff) * targetGain;
				}

				// Final brickwall safety clamp guarantees zero overshoots above ceiling
				outL = std::clamp(delayed[0] * m_envelope, -ceiling, ceiling);
				outR = std::clamp(delayed[1] * m_envelope, -ceiling, ceiling);

				if (m_envelope < 0.9999f)
				{
					const float grDb = -20.0f * std::log10(std::max(m_envelope, 1e-6f));
					maxGrDb = std::max(maxGrDb, grDb);
				}

				m_writePos = (m_writePos + 1) % kMaxLookaheadSamples;
			}

			buf[i][0] = outL;
			buf[i][1] = outR;
			peakL = std::max(peakL, std::abs(outL));
			peakR = std::max(peakR, std::abs(outR));
		}

		m_currentGainReductionDb.store(maxGrDb, std::memory_order_relaxed);
		m_outputPeakL.store(peakL, std::memory_order_relaxed);
		m_outputPeakR.store(peakR, std::memory_order_relaxed);
	}

	float gainReductionDb() const noexcept { return m_currentGainReductionDb.load(std::memory_order_relaxed); }
	float outputPeakLeft() const noexcept { return m_outputPeakL.load(std::memory_order_relaxed); }
	float outputPeakRight() const noexcept { return m_outputPeakR.load(std::memory_order_relaxed); }

private:
	std::array<SampleFrame, kMaxLookaheadSamples> m_delayBuf{};
	std::array<float, kMaxLookaheadSamples> m_peakRing{};
	int m_writePos = 0;
	float m_envelope = 1.0f;

	std::atomic<float> m_currentGainReductionDb{0.0f};
	std::atomic<float> m_outputPeakL{0.0f};
	std::atomic<float> m_outputPeakR{0.0f};
};

} // namespace lmms

#endif // OPENLOOPS_LIMITER_DSP_H
