/*
 * AutoFilterDsp.h - RT-safe Zero-Delay Feedback SVF Filter with LFO & Envelope Follower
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

#ifndef OPENLOOPS_AUTO_FILTER_DSP_H
#define OPENLOOPS_AUTO_FILTER_DSP_H

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <numbers>

#include "SampleFrame.h"

namespace lmms
{

enum class AutoFilterType : int
{
	LowPass12 = 0,
	LowPass24 = 1,
	HighPass12 = 2,
	HighPass24 = 3,
	BandPass12 = 4,
	Notch = 5
};

enum class AutoFilterLfoShape : int
{
	Sine = 0,
	Triangle = 1,
	Saw = 2,
	SampleHold = 3
};

class StereoAutoFilterDsp
{
public:
	struct Params
	{
		AutoFilterType type = AutoFilterType::LowPass12;
		float cutoffHz = 2000.0f;       // 20 .. 20000 Hz
		float resonance = 0.25f;        // 0.0 .. 0.98
		float driveDb = 0.0f;           // 0 .. 24 dB
		float lfoRateHz = 1.0f;         // 0.05 .. 20 Hz
		float lfoDepth = 0.0f;          // -1.0 .. +1.0 (±4 octaves)
		AutoFilterLfoShape lfoShape = AutoFilterLfoShape::Sine;
		float envDepth = 0.0f;          // -1.0 .. +1.0 (±4 octaves)
	};

	void reset() noexcept
	{
		for (auto& st : m_stages)
		{
			st = SvfStage{};
		}
		m_lfoPhase = 0.0;
		m_envLevel = 0.0f;
		m_shValue = 0.0f;
		m_rngState = 0x12345678u;
		m_effectiveCutoffHz.store(2000.0f, std::memory_order_relaxed);
	}

	void processBlock(SampleFrame* buf, int frames, double sampleRate, const Params& p) noexcept
	{
		if (!buf || frames <= 0) { return; }

		const double sr = sampleRate > 0.0 ? sampleRate : 44100.0;
		const float baseCutoff = std::clamp(p.cutoffHz, 20.0f, static_cast<float>(std::min(20000.0, sr * 0.45)));
		const float res = std::clamp(p.resonance, 0.0f, 0.98f);
		const float driveGain = std::pow(10.0f, std::clamp(p.driveDb, 0.0f, 24.0f) / 20.0f);
		const bool hasDrive = p.driveDb > 0.05f;
		const double lfoInc = std::clamp(static_cast<double>(p.lfoRateHz), 0.01, 40.0) / sr;
		const float lfoDepthOct = std::clamp(p.lfoDepth, -1.0f, 1.0f) * 4.0f;
		const float envDepthOct = std::clamp(p.envDepth, -1.0f, 1.0f) * 4.0f;

		const float envAttack = std::exp(-1.0f / static_cast<float>(0.008 * sr));
		const float envRelease = std::exp(-1.0f / static_cast<float>(0.120 * sr));

		// Cytomic ZDF SVF damping k = 2 - 2*res (clamped to avoid self-oscillation blowup)
		const float k = std::max(0.05f, 2.0f * (1.0f - res));
		const bool twoStage = (p.type == AutoFilterType::LowPass24 || p.type == AutoFilterType::HighPass24);
		const float maxFreq = static_cast<float>(std::min(20000.0, sr * 0.45));

		float lastCutoff = baseCutoff;

		for (int i = 0; i < frames; ++i)
		{
			float xL = buf[i][0];
			float xR = buf[i][1];
			if (!std::isfinite(xL)) { xL = 0.0f; }
			if (!std::isfinite(xR)) { xR = 0.0f; }

			// Envelope follower on stereo peak
			const float peak = std::max(std::abs(xL), std::abs(xR));
			const float coeff = (peak > m_envLevel) ? envAttack : envRelease;
			m_envLevel = coeff * m_envLevel + (1.0f - coeff) * peak;

			// LFO value in [-1, +1]
			float lfoVal = 0.0f;
			switch (p.lfoShape)
			{
			case AutoFilterLfoShape::Triangle:
				lfoVal = 1.0f - 4.0f * std::abs(static_cast<float>(m_lfoPhase) - 0.5f);
				break;
			case AutoFilterLfoShape::Saw:
				lfoVal = 2.0f * static_cast<float>(m_lfoPhase) - 1.0f;
				break;
			case AutoFilterLfoShape::SampleHold:
				lfoVal = m_shValue;
				break;
			case AutoFilterLfoShape::Sine:
			default:
				lfoVal = std::sin(2.0f * std::numbers::pi_v<float> * static_cast<float>(m_lfoPhase));
				break;
			}

			m_lfoPhase += lfoInc;
			if (m_lfoPhase >= 1.0)
			{
				m_lfoPhase -= 1.0;
				// Fast xorshift32 for RT-safe S&H
				m_rngState ^= m_rngState << 13;
				m_rngState ^= m_rngState >> 17;
				m_rngState ^= m_rngState << 5;
				m_shValue = (static_cast<float>(m_rngState & 0xFFFFu) / 32767.5f) - 1.0f;
			}

			// Compute modulated cutoff
			const float totalOct = lfoVal * lfoDepthOct + std::min(1.5f, m_envLevel * 1.5f) * envDepthOct;
			const float effCutoff = std::clamp(baseCutoff * std::pow(2.0f, totalOct), 20.0f, maxFreq);
			lastCutoff = effCutoff;

			if (hasDrive)
			{
				xL = std::tanh(xL * driveGain);
				xR = std::tanh(xR * driveGain);
			}

			const float g = std::tan(std::numbers::pi_v<float> * effCutoff / static_cast<float>(sr));
			const float a1 = 1.0f / (1.0f + g * (g + k));
			const float a2 = g * a1;
			const float a3 = g * a2;

			float outL = processStage(m_stages[0], xL, k, a1, a2, a3, p.type);
			float outR = processStage(m_stages[1], xR, k, a1, a2, a3, p.type);

			if (twoStage)
			{
				outL = processStage(m_stages[2], outL, k, a1, a2, a3, p.type);
				outR = processStage(m_stages[3], outR, k, a1, a2, a3, p.type);
			}

			buf[i][0] = outL;
			buf[i][1] = outR;
		}

		m_effectiveCutoffHz.store(lastCutoff, std::memory_order_relaxed);
	}

	float effectiveCutoffHz() const noexcept { return m_effectiveCutoffHz.load(std::memory_order_relaxed); }

private:
	struct SvfStage
	{
		float ic1eq = 0.0f;
		float ic2eq = 0.0f;
	};

	static float processStage(
		SvfStage& st, float v0, float k, float a1, float a2, float a3, AutoFilterType type) noexcept
	{
		const float v3 = v0 - st.ic2eq;
		const float v1 = a1 * st.ic1eq + a2 * v3;
		const float v2 = st.ic2eq + a2 * st.ic1eq + a3 * v3;
		st.ic1eq = 2.0f * v1 - st.ic1eq;
		st.ic2eq = 2.0f * v2 - st.ic2eq;

		switch (type)
		{
		case AutoFilterType::HighPass12:
		case AutoFilterType::HighPass24:
			return v0 - k * v1 - v2;
		case AutoFilterType::BandPass12:
			return v1;
		case AutoFilterType::Notch:
			return v0 - k * v1;
		case AutoFilterType::LowPass12:
		case AutoFilterType::LowPass24:
		default:
			return v2;
		}
	}

	std::array<SvfStage, 4> m_stages{};
	double m_lfoPhase = 0.0;
	float m_envLevel = 0.0f;
	float m_shValue = 0.0f;
	uint32_t m_rngState = 0x12345678u;
	std::atomic<float> m_effectiveCutoffHz{2000.0f};
};

} // namespace lmms

#endif // OPENLOOPS_AUTO_FILTER_DSP_H
