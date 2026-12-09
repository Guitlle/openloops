/*
 * ChorusFlangerDsp.h - RT-safe 3-in-1 Stereo Chorus, Flanger, and 6-Stage Phaser DSP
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

#ifndef OPENLOOPS_CHORUS_FLANGER_DSP_H
#define OPENLOOPS_CHORUS_FLANGER_DSP_H

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <numbers>

#include "SampleFrame.h"

namespace lmms
{

enum class ModulationMode : int
{
	Chorus = 0,  // 3-voice modulated stereo chorus ensemble
	Flanger = 1, // Short resonant comb flanger with bipolar feedback
	Phaser = 2   // 6-stage cascaded stereo allpass phaser
};

class StereoChorusFlangerDsp
{
public:
	static constexpr int kDelayBufSize = 8192; // > 40 ms even at 192 kHz
	static constexpr int kDelayBufMask = kDelayBufSize - 1;
	static constexpr int kPhaserStages = 6;

	struct Params
	{
		ModulationMode mode = ModulationMode::Chorus;
		float rateHz = 0.6f;          // 0.05 .. 10.0 Hz
		float depth = 0.55f;          // 0.0 .. 1.0
		float feedback = 0.25f;       // -0.95 .. +0.95
		float stereoSpreadDeg = 90.0f; // 0 .. 180 deg
		float mix = 0.5f;             // 0.0 .. 1.0
	};

	StereoChorusFlangerDsp()
	{
		reset();
	}

	void reset() noexcept
	{
		m_delayL.fill(0.0f);
		m_delayR.fill(0.0f);
		m_writeIdx = 0;
		m_apStateL.fill(0.0f);
		m_apStateR.fill(0.0f);
		m_fbL = 0.0f;
		m_fbR = 0.0f;
		m_phase = 0.0;
		m_lfoIndicator.store(0.0f, std::memory_order_relaxed);
	}

	void processBlock(SampleFrame* buf, int frames, double sampleRate, const Params& p) noexcept
	{
		if (!buf || frames <= 0) { return; }

		const double sr = sampleRate > 0.0 ? sampleRate : 44100.0;
		const double phaseInc = std::clamp(static_cast<double>(p.rateHz), 0.02, 20.0) / sr;
		const float depth = std::clamp(p.depth, 0.0f, 1.0f);
		const float fb = std::clamp(p.feedback, -0.95f, 0.95f);
		const float spreadRad = std::clamp(p.stereoSpreadDeg, 0.0f, 180.0f) * (std::numbers::pi_v<float> / 180.0f);
		const float mix = std::clamp(p.mix, 0.0f, 1.0f);
		const float dry = 1.0f - mix;

		float lastLfo = 0.0f;

		for (int i = 0; i < frames; ++i)
		{
			float inL = buf[i][0];
			float inR = buf[i][1];
			if (!std::isfinite(inL)) { inL = 0.0f; }
			if (!std::isfinite(inR)) { inR = 0.0f; }

			const float baseRad = static_cast<float>(2.0 * std::numbers::pi * m_phase);
			lastLfo = std::sin(baseRad);

			float wetL = inL;
			float wetR = inR;

			if (p.mode == ModulationMode::Chorus)
			{
				// 3-voice stereo ensemble chorus (120° voice phase spacing, 7..22 ms delay range)
				m_delayL[static_cast<size_t>(m_writeIdx)] = std::clamp(inL + m_fbL * fb * 0.4f, -4.0f, 4.0f);
				m_delayR[static_cast<size_t>(m_writeIdx)] = std::clamp(inR + m_fbR * fb * 0.4f, -4.0f, 4.0f);

				float sumL = 0.0f;
				float sumR = 0.0f;
				constexpr std::array<float, 3> kVoiceOffsets = {0.0f, 2.0943951f, 4.1887902f};
				constexpr std::array<float, 3> kVoiceBaseMs = {9.0f, 13.5f, 18.0f};
				const float modMs = 5.5f * depth;

				for (int v = 0; v < 3; ++v)
				{
					const float lfoL = std::sin(baseRad + kVoiceOffsets[static_cast<size_t>(v)]);
					const float lfoR = std::sin(baseRad + kVoiceOffsets[static_cast<size_t>(v)] + spreadRad);
					const float baseMs = kVoiceBaseMs[static_cast<size_t>(v)];
					const float dL = (baseMs + modMs * lfoL) * 0.001f * static_cast<float>(sr);
					const float dR = (baseMs + modMs * lfoR) * 0.001f * static_cast<float>(sr);
					sumL += readDelayLinear(m_delayL, dL);
					sumR += readDelayLinear(m_delayR, dR);
				}

				wetL = sumL / 3.0f;
				wetR = sumR / 3.0f;
				m_fbL = wetL;
				m_fbR = wetR;
			}
			else if (p.mode == ModulationMode::Flanger)
			{
				// Short modulated comb delay (0.5 .. 8.5 ms) with resonant bipolar feedback
				const float lfoL = 0.5f * (1.0f + std::sin(baseRad));
				const float lfoR = 0.5f * (1.0f + std::sin(baseRad + spreadRad));
				const float dL = (0.5f + 7.5f * depth * lfoL) * 0.001f * static_cast<float>(sr);
				const float dR = (0.5f + 7.5f * depth * lfoR) * 0.001f * static_cast<float>(sr);

				m_delayL[static_cast<size_t>(m_writeIdx)] = std::clamp(inL + m_fbL * fb, -4.0f, 4.0f);
				m_delayR[static_cast<size_t>(m_writeIdx)] = std::clamp(inR + m_fbR * fb, -4.0f, 4.0f);

				wetL = readDelayLinear(m_delayL, dL);
				wetR = readDelayLinear(m_delayR, dR);
				m_fbL = wetL;
				m_fbR = wetR;
			}
			else
			{
				// 6-stage cascaded stereo first-order allpass phaser (250 Hz .. 4500 Hz sweep)
				const float lfoL = 0.5f * (1.0f + std::sin(baseRad));
				const float lfoR = 0.5f * (1.0f + std::sin(baseRad + spreadRad));
				const float fL = 250.0f * std::pow(18.0f, lfoL * depth);
				const float fR = 250.0f * std::pow(18.0f, lfoR * depth);

				const float aL = allpassCoeff(fL, static_cast<float>(sr));
				const float aR = allpassCoeff(fR, static_cast<float>(sr));

				float yL = std::clamp(inL + m_fbL * fb, -4.0f, 4.0f);
				float yR = std::clamp(inR + m_fbR * fb, -4.0f, 4.0f);
				for (int s = 0; s < kPhaserStages; ++s)
				{
					const float outStageL = -aL * yL + m_apStateL[static_cast<size_t>(s)];
					m_apStateL[static_cast<size_t>(s)] = yL + aL * outStageL;
					yL = outStageL;

					const float outStageR = -aR * yR + m_apStateR[static_cast<size_t>(s)];
					m_apStateR[static_cast<size_t>(s)] = yR + aR * outStageR;
					yR = outStageR;
				}
				wetL = yL;
				wetR = yR;
				m_fbL = wetL;
				m_fbR = wetR;
			}

			buf[i][0] = dry * inL + mix * wetL;
			buf[i][1] = dry * inR + mix * wetR;

			m_writeIdx = (m_writeIdx + 1) & kDelayBufMask;
			m_phase += phaseInc;
			if (m_phase >= 1.0) { m_phase -= 1.0; }
		}

		m_lfoIndicator.store(lastLfo, std::memory_order_relaxed);
	}

	float lfoIndicator() const noexcept { return m_lfoIndicator.load(std::memory_order_relaxed); }

private:
	float readDelayLinear(const std::array<float, kDelayBufSize>& buf, float delaySamples) const noexcept
	{
		const float clamped = std::clamp(delaySamples, 1.0f, static_cast<float>(kDelayBufSize - 2));
		const int dInt = static_cast<int>(clamped);
		const float frac = clamped - static_cast<float>(dInt);
		const int idx0 = (m_writeIdx - dInt + kDelayBufSize) & kDelayBufMask;
		const int idx1 = (idx0 - 1 + kDelayBufSize) & kDelayBufMask;
		return buf[static_cast<size_t>(idx0)] * (1.0f - frac) + buf[static_cast<size_t>(idx1)] * frac;
	}

	static float allpassCoeff(float freqHz, float sr) noexcept
	{
		const float f = std::clamp(freqHz, 40.0f, sr * 0.42f);
		const float t = std::tan(std::numbers::pi_v<float> * f / sr);
		return (1.0f - t) / (1.0f + t);
	}

	std::array<float, kDelayBufSize> m_delayL{};
	std::array<float, kDelayBufSize> m_delayR{};
	int m_writeIdx = 0;

	std::array<float, kPhaserStages> m_apStateL{};
	std::array<float, kPhaserStages> m_apStateR{};

	float m_fbL = 0.0f;
	float m_fbR = 0.0f;
	double m_phase = 0.0;
	std::atomic<float> m_lfoIndicator{0.0f};
};

} // namespace lmms

#endif // OPENLOOPS_CHORUS_FLANGER_DSP_H
