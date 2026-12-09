/*
 * ModulationDsp.h - RT-safe 4-in-1 Chorus, Dimension Expander, Flanger & Phaser DSP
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

#ifndef OPENLOOPS_MODULATION_DSP_H
#define OPENLOOPS_MODULATION_DSP_H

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
	Chorus = 0,     // Vintage BBD dual-voice stereo chorus
	Dimension = 1,  // Xfer-style 4-tap detuned stereo dimension expander
	Flanger = 2,    // Through-zero / jet flanger with bipolar feedback
	Phaser = 3      // 6-stage allpass phaser with resonance feedback
};

struct ModulationParams
{
	ModulationMode mode = ModulationMode::Chorus;
	float rateHz = 0.8f;       // 0.05 .. 10.0 Hz
	float depth = 0.55f;       // 0.0 .. 1.0
	float feedback = 0.25f;    // -0.9 .. +0.9 (Flanger/Phaser) or Size (Dimension)
	float stereoPhase = 0.5f;  // 0.0 .. 1.0 (0..180 deg L/R LFO offset)
	float toneHz = 12000.0f;   // 800 .. 20000 Hz wet low-pass damping
	float mix = 0.5f;          // 0.0 .. 1.0
};

//! Fixed-capacity RT-safe circular delay line with cubic Hermite interpolation (0 heap allocations).
template<int MaxSamples>
class ModDelayLine
{
public:
	static constexpr int kMask = MaxSamples - 1;
	static_assert((MaxSamples & (MaxSamples - 1)) == 0, "MaxSamples must be a power of two");

	void reset() noexcept
	{
		m_buf.fill(0.0f);
		m_write = 0;
	}

	void write(float sample) noexcept
	{
		m_buf[static_cast<size_t>(m_write)] = sample;
		m_write = (m_write + 1) & kMask;
	}

	float readCubic(float delaySamples) const noexcept
	{
		const float clamped = std::clamp(delaySamples, 1.0f, static_cast<float>(MaxSamples - 4));
		const int idxInt = static_cast<int>(clamped);
		const float frac = clamped - static_cast<float>(idxInt);

		const int base = (m_write - 1 - idxInt) & kMask;
		const float xm1 = m_buf[static_cast<size_t>((base + 1) & kMask)];
		const float x0  = m_buf[static_cast<size_t>(base)];
		const float x1  = m_buf[static_cast<size_t>((base - 1) & kMask)];
		const float x2  = m_buf[static_cast<size_t>((base - 2) & kMask)];

		// Catmull-Rom cubic interpolation
		const float c0 = x0;
		const float c1 = 0.5f * (x1 - xm1);
		const float c2 = xm1 - 2.5f * x0 + 2.0f * x1 - 0.5f * x2;
		const float c3 = 0.5f * (x2 - xm1) + 1.5f * (x0 - x1);
		return ((c3 * frac + c2) * frac + c1) * frac + c0;
	}

private:
	std::array<float, MaxSamples> m_buf{};
	int m_write = 0;
};

class ModulationDsp
{
public:
	static constexpr int kDelayLen = 8192; // ~170 ms @ 48 kHz (plenty for chorus/dimension/flanger)
	static constexpr int kPhaserStages = 6;

	void reset() noexcept
	{
		for (auto& d : m_delay) { d.reset(); }
		for (auto& ch : m_apState) { ch.fill(0.0f); }
		m_fbState = {0.0f, 0.0f};
		m_toneState = {0.0f, 0.0f};
		m_phase = 0.0f;
		m_lfoVisL.store(0.0f, std::memory_order_relaxed);
		m_lfoVisR.store(0.0f, std::memory_order_relaxed);
	}

	void processBlock(SampleFrame* buf, int frames, const ModulationParams& p, float sampleRate) noexcept
	{
		if (!buf || frames <= 0) { return; }

		const float sr = std::max(8000.0f, sampleRate);
		const float rate = std::clamp(p.rateHz, 0.05f, 10.0f);
		const float depth = std::clamp(p.depth, 0.0f, 1.0f);
		const float fb = std::clamp(p.feedback, -0.90f, 0.90f);
		const float stereoOffset = std::clamp(p.stereoPhase, 0.0f, 1.0f) * 0.5f; // 0..0.5 cycles = 0..180 deg
		const float wet = std::clamp(p.mix, 0.0f, 1.0f);
		const float dry = 1.0f - wet;

		// 1-pole tone low-pass coefficient on wet path
		const float toneFc = std::clamp(p.toneHz, 600.0f, sr * 0.45f);
		const float toneAlpha = 1.0f - std::exp(-2.0f * std::numbers::pi_v<float> * toneFc / sr);
		const float phaseInc = rate / sr;
		constexpr float kTwoPi = 2.0f * std::numbers::pi_v<float>;

		float lastLfoL = 0.0f;
		float lastLfoR = 0.0f;

		for (int f = 0; f < frames; ++f)
		{
			const float inL = buf[f][0];
			const float inR = buf[f][1];

			const float pL = m_phase;
			const float pR = m_phase + stereoOffset;
			const float lfoL = std::sin(kTwoPi * pL);
			const float lfoR = std::sin(kTwoPi * pR);
			lastLfoL = lfoL;
			lastLfoR = lfoR;

			float wetL = 0.0f;
			float wetR = 0.0f;

			switch (p.mode)
			{
			case ModulationMode::Chorus:
			{
				// Classic Juno-inspired 2-voice stereo BBD chorus (5..16 ms base + LFO sweep)
				m_delay[0].write(inL + m_fbState[0] * (fb * 0.35f));
				m_delay[1].write(inR + m_fbState[1] * (fb * 0.35f));

				const float lfo2L = std::sin(kTwoPi * (pL * 0.73f + 0.25f));
				const float lfo2R = std::sin(kTwoPi * (pR * 0.73f + 0.25f));

				const float d1L = (0.0085f + 0.0045f * depth * lfoL) * sr;
				const float d2L = (0.0135f + 0.0035f * depth * lfo2L) * sr;
				const float d1R = (0.0092f + 0.0045f * depth * lfoR) * sr;
				const float d2R = (0.0143f + 0.0035f * depth * lfo2R) * sr;

				wetL = 0.5f * (m_delay[0].readCubic(d1L) + m_delay[0].readCubic(d2L));
				wetR = 0.5f * (m_delay[1].readCubic(d1R) + m_delay[1].readCubic(d2R));
				m_fbState[0] = std::tanh(wetL);
				m_fbState[1] = std::tanh(wetR);
				break;
			}
			case ModulationMode::Dimension:
			{
				// 4-tap Xfer-style stereo Dimension Expander: mono input fed into 4 opposing-polarity short taps
				const float mono = 0.5f * (inL + inR);
				m_delay[0].write(mono);
				m_delay[1].write(inL - inR); // keep original stereo detail available

				// feedback knob acts as Size (0.15..1.0 -> 4..26 ms tap spread)
				const float sizeScale = 0.35f + 0.65f * std::abs(fb);
				const float modA = 0.0014f * depth * lfoL;
				const float modB = 0.0016f * depth * lfoR;

				const float t1 = m_delay[0].readCubic((0.0067f * sizeScale + modA) * sr);
				const float t2 = m_delay[0].readCubic((0.0113f * sizeScale - modB) * sr);
				const float t3 = m_delay[0].readCubic((0.0179f * sizeScale + modB) * sr);
				const float t4 = m_delay[0].readCubic((0.0241f * sizeScale - modA) * sr);

				// Balanced +/- sum ensures crisp stereo field without washing out center
				wetL = 0.35f * (t1 - t2 + t3 - t4) + 0.35f * inL;
				wetR = 0.35f * (-t1 + t2 - t3 + t4) + 0.35f * inR;
				break;
			}
			case ModulationMode::Flanger:
			{
				// Short resonant comb-filter flanger (0.4 .. 6.5 ms) with soft-saturated feedback
				const float dL = (0.0005f + 0.0055f * depth * (0.5f + 0.5f * lfoL)) * sr;
				const float dR = (0.0005f + 0.0055f * depth * (0.5f + 0.5f * lfoR)) * sr;

				const float tapL = m_delay[0].readCubic(dL);
				const float tapR = m_delay[1].readCubic(dR);
				m_delay[0].write(std::tanh(inL + tapL * fb));
				m_delay[1].write(std::tanh(inR + tapR * fb));

				wetL = 0.5f * (inL + tapL);
				wetR = 0.5f * (inR + tapR);
				break;
			}
			case ModulationMode::Phaser:
			{
				// 6-stage 1st-order allpass cascade swept exponentially between 180 Hz and 4200 Hz
				const float sweepL = 0.5f + 0.5f * lfoL;
				const float sweepR = 0.5f + 0.5f * lfoR;
				const float fMin = 180.0f;
				const float fMax = fMin * std::pow(24.0f, depth);
				const float fcL = std::min(sr * 0.4f, fMin * std::pow(fMax / fMin, sweepL));
				const float fcR = std::min(sr * 0.4f, fMin * std::pow(fMax / fMin, sweepR));

				auto apCoeff = [sr](float fc) noexcept {
					const float t = std::tan(std::numbers::pi_v<float> * fc / sr);
					return (t - 1.0f) / (t + 1.0f);
				};
				const float aL = apCoeff(fcL);
				const float aR = apCoeff(fcR);

				float xL = std::tanh(inL + m_fbState[0] * (fb * 0.85f));
				float xR = std::tanh(inR + m_fbState[1] * (fb * 0.85f));

				for (int s = 0; s < kPhaserStages; ++s)
				{
					const float yL = aL * xL + m_apState[0][static_cast<size_t>(s)];
					m_apState[0][static_cast<size_t>(s)] = xL - aL * yL;
					xL = yL;

					const float yR = aR * xR + m_apState[1][static_cast<size_t>(s)];
					m_apState[1][static_cast<size_t>(s)] = xR - aR * yR;
					xR = yR;
				}
				m_fbState[0] = xL;
				m_fbState[1] = xR;
				wetL = 0.5f * (inL + xL);
				wetR = 0.5f * (inR + xR);
				break;
			}
			}

			// Wet tone damping filter
			m_toneState[0] += toneAlpha * (wetL - m_toneState[0]);
			m_toneState[1] += toneAlpha * (wetR - m_toneState[1]);

			buf[f][0] = dry * inL + wet * m_toneState[0];
			buf[f][1] = dry * inR + wet * m_toneState[1];

			m_phase += phaseInc;
			if (m_phase >= 1.0f) { m_phase -= 1.0f; }
		}

		m_lfoVisL.store(lastLfoL, std::memory_order_relaxed);
		m_lfoVisR.store(lastLfoR, std::memory_order_relaxed);
	}

	float lfoVisL() const noexcept { return m_lfoVisL.load(std::memory_order_relaxed); }
	float lfoVisR() const noexcept { return m_lfoVisR.load(std::memory_order_relaxed); }

private:
	std::array<ModDelayLine<kDelayLen>, 2> m_delay{};
	std::array<std::array<float, kPhaserStages>, 2> m_apState{};
	std::array<float, 2> m_fbState = {0.0f, 0.0f};
	std::array<float, 2> m_toneState = {0.0f, 0.0f};
	float m_phase = 0.0f;

	std::atomic<float> m_lfoVisL{0.0f};
	std::atomic<float> m_lfoVisR{0.0f};
};

} // namespace lmms

#endif // OPENLOOPS_MODULATION_DSP_H
