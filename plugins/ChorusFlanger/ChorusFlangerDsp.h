/*
 * ChorusFlangerDsp.h - RT-safe 4-in-1 Stereo Chorus, Flanger, 6-Stage Phaser & Dimension Expander DSP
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
	Chorus = 0,    // 3-voice modulated stereo chorus ensemble
	Flanger = 1,   // Short resonant comb flanger with bipolar feedback
	Phaser = 2,    // 6-stage cascaded stereo allpass phaser
	Dimension = 3  // Xfer-style 4-tap detuned stereo dimension expander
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
		float rateHz = 0.6f;           // 0.05 .. 10.0 Hz
		float depth = 0.55f;           // 0.0 .. 1.0
		float feedback = 0.25f;        // -0.95 .. +0.95 (or Size in Dimension mode)
		float stereoSpreadDeg = 90.0f; // 0 .. 180 deg
		float toneHz = 16000.0f;       // 800 .. 20000 Hz wet low-pass damping
		float mix = 0.5f;              // 0.0 .. 1.0
	};

	StereoChorusFlangerDsp()
	{
		reset();
	}

	void reset() noexcept
	{
		m_delayL.fill(0.0f);
		m_delayR.fill(0.0f);
		m_writePos = 0;
		m_phase = 0.0;
		m_fbL = 0.0f;
		m_fbR = 0.0f;
		m_toneL = 0.0f;
		m_toneR = 0.0f;
		m_apStateL.fill(0.0f);
		m_apStateR.fill(0.0f);
		m_lfoIndicator.store(0.0f, std::memory_order_relaxed);
	}

	void processBlock(SampleFrame* buf, int frames, double sampleRate, const Params& p) noexcept
	{
		if (!buf || frames <= 0) { return; }

		const double sr = sampleRate > 0.0 ? sampleRate : 44100.0;
		const double rate = std::clamp(static_cast<double>(p.rateHz), 0.05, 10.0);
		const float depth = std::clamp(p.depth, 0.0f, 1.0f);
		const float fb = std::clamp(p.feedback, -0.95f, 0.95f);
		const double spreadCycles = std::clamp(static_cast<double>(p.stereoSpreadDeg), 0.0, 180.0) / 360.0;
		const float mix = std::clamp(p.mix, 0.0f, 1.0f);
		const float dry = 1.0f - mix;
		const double phaseInc = rate / sr;
		constexpr double kTwoPi = 2.0 * std::numbers::pi;

		const float toneFc = std::clamp(p.toneHz, 800.0f, static_cast<float>(sr * 0.45));
		const float toneAlpha = 1.0f - std::exp(-2.0f * std::numbers::pi_v<float> * toneFc / static_cast<float>(sr));

		float lastLfo = 0.0f;

		for (int i = 0; i < frames; ++i)
		{
			float inL = buf[i][0];
			float inR = buf[i][1];
			if (!std::isfinite(inL)) { inL = 0.0f; }
			if (!std::isfinite(inR)) { inR = 0.0f; }

			const float lfoL = static_cast<float>(std::sin(kTwoPi * m_phase));
			const float lfoR = static_cast<float>(std::sin(kTwoPi * (m_phase + spreadCycles)));
			lastLfo = lfoL;

			float wetL = inL;
			float wetR = inR;

			switch (p.mode)
			{
			case ModulationMode::Chorus:
			{
				// 3-voice BBD ensemble chorus with cubic Hermite interpolation
				m_delayL[static_cast<size_t>(m_writePos)] = std::tanh(inL + m_fbL * (fb * 0.35f));
				m_delayR[static_cast<size_t>(m_writePos)] = std::tanh(inR + m_fbR * (fb * 0.35f));

				const float lfo2L = static_cast<float>(std::sin(kTwoPi * (m_phase + 0.333)));
				const float lfo3L = static_cast<float>(std::sin(kTwoPi * (m_phase + 0.667)));
				const float lfo2R = static_cast<float>(std::sin(kTwoPi * (m_phase + spreadCycles + 0.333)));
				const float lfo3R = static_cast<float>(std::sin(kTwoPi * (m_phase + spreadCycles + 0.667)));

				const float srF = static_cast<float>(sr);
				const float d1L = (0.0080f + 0.0040f * depth * lfoL) * srF;
				const float d2L = (0.0125f + 0.0035f * depth * lfo2L) * srF;
				const float d3L = (0.0170f + 0.0030f * depth * lfo3L) * srF;

				const float d1R = (0.0085f + 0.0040f * depth * lfoR) * srF;
				const float d2R = (0.0132f + 0.0035f * depth * lfo2R) * srF;
				const float d3R = (0.0178f + 0.0030f * depth * lfo3R) * srF;

				wetL = (readCubic(m_delayL, d1L) + readCubic(m_delayL, d2L) + readCubic(m_delayL, d3L)) / 3.0f;
				wetR = (readCubic(m_delayR, d1R) + readCubic(m_delayR, d2R) + readCubic(m_delayR, d3R)) / 3.0f;
				m_fbL = wetL;
				m_fbR = wetR;
				break;
			}
			case ModulationMode::Flanger:
			{
				const float srF = static_cast<float>(sr);
				const float dL = (0.0005f + 0.0055f * depth * (0.5f + 0.5f * lfoL)) * srF;
				const float dR = (0.0005f + 0.0055f * depth * (0.5f + 0.5f * lfoR)) * srF;

				const float tapL = readCubic(m_delayL, dL);
				const float tapR = readCubic(m_delayR, dR);
				m_delayL[static_cast<size_t>(m_writePos)] = std::tanh(inL + tapL * fb);
				m_delayR[static_cast<size_t>(m_writePos)] = std::tanh(inR + tapR * fb);

				wetL = 0.5f * (inL + tapL);
				wetR = 0.5f * (inR + tapR);
				break;
			}
			case ModulationMode::Phaser:
			{
				// 6-stage allpass cascade swept exponentially (180 Hz .. 4.3 kHz)
				const float srF = static_cast<float>(sr);
				const float fMin = 180.0f;
				const float fMax = fMin * std::pow(24.0f, depth);
				const float fcL = std::min(srF * 0.4f, fMin * std::pow(fMax / fMin, 0.5f + 0.5f * lfoL));
				const float fcR = std::min(srF * 0.4f, fMin * std::pow(fMax / fMin, 0.5f + 0.5f * lfoR));

				auto apCoeff = [srF](float fc) noexcept {
					const float t = std::tan(std::numbers::pi_v<float> * fc / srF);
					return (t - 1.0f) / (t + 1.0f);
				};
				const float aL = apCoeff(fcL);
				const float aR = apCoeff(fcR);

				float xL = std::tanh(inL + m_fbL * (fb * 0.85f));
				float xR = std::tanh(inR + m_fbR * (fb * 0.85f));
				for (int s = 0; s < kPhaserStages; ++s)
				{
					const float yL = aL * xL + m_apStateL[static_cast<size_t>(s)];
					m_apStateL[static_cast<size_t>(s)] = xL - aL * yL;
					xL = yL;

					const float yR = aR * xR + m_apStateR[static_cast<size_t>(s)];
					m_apStateR[static_cast<size_t>(s)] = xR - aR * yR;
					xR = yR;
				}
				m_fbL = xL;
				m_fbR = xR;
				wetL = 0.5f * (inL + xL);
				wetR = 0.5f * (inR + xR);
				break;
			}
			case ModulationMode::Dimension:
			{
				// 4-tap Xfer-style stereo Dimension Expander
				const float srF = static_cast<float>(sr);
				const float mono = 0.5f * (inL + inR);
				m_delayL[static_cast<size_t>(m_writePos)] = mono;
				m_delayR[static_cast<size_t>(m_writePos)] = inL - inR;

				const float sizeScale = 0.35f + 0.65f * std::abs(fb);
				const float modA = 0.0014f * depth * lfoL;
				const float modB = 0.0016f * depth * lfoR;

				const float t1 = readCubic(m_delayL, (0.0067f * sizeScale + modA) * srF);
				const float t2 = readCubic(m_delayL, (0.0113f * sizeScale - modB) * srF);
				const float t3 = readCubic(m_delayL, (0.0179f * sizeScale + modB) * srF);
				const float t4 = readCubic(m_delayL, (0.0241f * sizeScale - modA) * srF);

				wetL = 0.35f * (t1 - t2 + t3 - t4) + 0.35f * inL;
				wetR = 0.35f * (-t1 + t2 - t3 + t4) + 0.35f * inR;
				break;
			}
			}

			// 1-pole wet tone low-pass damping
			m_toneL += toneAlpha * (wetL - m_toneL);
			m_toneR += toneAlpha * (wetR - m_toneR);

			buf[i][0] = dry * inL + mix * m_toneL;
			buf[i][1] = dry * inR + mix * m_toneR;

			m_writePos = (m_writePos + 1) & kDelayBufMask;
			m_phase += phaseInc;
			if (m_phase >= 1.0) { m_phase -= 1.0; }
		}

		m_lfoIndicator.store(lastLfo, std::memory_order_relaxed);
	}

	float lfoIndicator() const noexcept { return m_lfoIndicator.load(std::memory_order_relaxed); }

private:
	float readCubic(const std::array<float, kDelayBufSize>& ring, float delaySamples) const noexcept
	{
		const float clamped = std::clamp(delaySamples, 1.0f, static_cast<float>(kDelayBufSize - 4));
		const int idxInt = static_cast<int>(clamped);
		const float frac = clamped - static_cast<float>(idxInt);

		const int base = (m_writePos - idxInt) & kDelayBufMask;
		const float xm1 = ring[static_cast<size_t>((base + 1) & kDelayBufMask)];
		const float x0  = ring[static_cast<size_t>(base)];
		const float x1  = ring[static_cast<size_t>((base - 1) & kDelayBufMask)];
		const float x2  = ring[static_cast<size_t>((base - 2) & kDelayBufMask)];

		const float c0 = x0;
		const float c1 = 0.5f * (x1 - xm1);
		const float c2 = xm1 - 2.5f * x0 + 2.0f * x1 - 0.5f * x2;
		const float c3 = 0.5f * (x2 - xm1) + 1.5f * (x0 - x1);
		return ((c3 * frac + c2) * frac + c1) * frac + c0;
	}

	std::array<float, kDelayBufSize> m_delayL{};
	std::array<float, kDelayBufSize> m_delayR{};
	int m_writePos = 0;
	double m_phase = 0.0;
	float m_fbL = 0.0f;
	float m_fbR = 0.0f;
	float m_toneL = 0.0f;
	float m_toneR = 0.0f;
	std::array<float, kPhaserStages> m_apStateL{};
	std::array<float, kPhaserStages> m_apStateR{};

	std::atomic<float> m_lfoIndicator{0.0f};
};

} // namespace lmms

#endif // OPENLOOPS_CHORUS_FLANGER_DSP_H
