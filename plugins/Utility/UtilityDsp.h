/*
 * UtilityDsp.h - RT-safe Gain Staging, Mid/Side, Bass Mono, Phase, and Stereo Widener DSP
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

#ifndef OPENLOOPS_UTILITY_DSP_H
#define OPENLOOPS_UTILITY_DSP_H

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <numbers>

#include "SampleFrame.h"

namespace lmms
{

struct UtilityParams
{
	float gainDb = 0.0f;         // -60 .. +24 dB (<= -59.9 treated as silence)
	float balance = 0.0f;        // -1.0 (Left) .. +1.0 (Right)
	float width = 1.0f;          // 0.0 (Mono) .. 2.0 (200% wide)
	bool bassMono = false;       // High-pass the Side signal below bassMonoFreqHz
	float bassMonoFreqHz = 120.0f; // 20 .. 300 Hz
	float haasWidener = 0.0f;    // 0.0 .. 1.0 subtle mono-compatible allpass/Haas spread
	bool invertL = false;
	bool invertR = false;
	bool swapLR = false;
	bool monoSum = false;
	bool mute = false;
};

//! 2nd-order Butterworth high-pass biquad (Direct Form II Transposed) used on Side channel for Bass Mono.
class SideHighPass
{
public:
	void configure(double freqHz, double sampleRate) noexcept
	{
		const double sr = std::max(8000.0, sampleRate);
		const double fc = std::clamp(freqHz, 20.0, std::min(300.0, sr * 0.4));
		if (std::abs(fc - m_freq) < 0.05 && std::abs(sr - m_sr) < 1.0)
		{
			return;
		}
		m_freq = fc;
		m_sr = sr;

		const double w0 = 2.0 * std::numbers::pi * fc / sr;
		const double c = std::cos(w0);
		const double s = std::sin(w0);
		const double alpha = s / std::numbers::sqrt2; // Butterworth Q = 0.7071
		const double a0 = 1.0 + alpha;

		m_b0 = ((1.0 + c) * 0.5) / a0;
		m_b1 = -(1.0 + c) / a0;
		m_b2 = ((1.0 + c) * 0.5) / a0;
		m_a1 = (-2.0 * c) / a0;
		m_a2 = (1.0 - alpha) / a0;
	}

	void reset() noexcept
	{
		m_z1 = 0.0;
		m_z2 = 0.0;
	}

	float process(float x) noexcept
	{
		const double in = static_cast<double>(x);
		const double out = m_b0 * in + m_z1;
		m_z1 = m_b1 * in - m_a1 * out + m_z2;
		m_z2 = m_b2 * in - m_a2 * out;
		return static_cast<float>(out);
	}

private:
	double m_freq = -1.0;
	double m_sr = -1.0;
	double m_b0 = 1.0, m_b1 = 0.0, m_b2 = 0.0;
	double m_a1 = 0.0, m_a2 = 0.0;
	double m_z1 = 0.0, m_z2 = 0.0;
};

//! 1st-order allpass decorrelator stage (mono-compatible stereo widener: summing L+R cancels wet side!).
class AllpassStage
{
public:
	float process(float x, float a) noexcept
	{
		const float y = -a * x + m_z;
		m_z = x + a * y;
		return y;
	}
	void reset() noexcept { m_z = 0.0f; }

private:
	float m_z = 0.0f;
};

class UtilityDsp
{
public:
	void reset() noexcept
	{
		m_sideHp1.reset();
		m_sideHp2.reset();
		for (auto& ap : m_allpass) { ap.reset(); }
		m_smoothGain = 1.0f;
		m_smoothWidth = 1.0f;
		m_peakL.store(0.0f, std::memory_order_relaxed);
		m_peakR.store(0.0f, std::memory_order_relaxed);
		m_correlation.store(1.0f, std::memory_order_relaxed);
	}

	void processBlock(SampleFrame* buf, int frames, const UtilityParams& p, float sampleRate) noexcept
	{
		if (!buf || frames <= 0) { return; }

		const float sr = std::max(8000.0f, sampleRate);
		if (p.bassMono)
		{
			// 2 cascaded 2nd-order Butterworth HPF = 24 dB/oct Linkwitz-Riley-style clean bass mono
			m_sideHp1.configure(p.bassMonoFreqHz, sr);
			m_sideHp2.configure(p.bassMonoFreqHz, sr);
		}

		const float targetGain = (p.mute || p.gainDb <= -59.9f)
			? 0.0f
			: std::pow(10.0f, std::clamp(p.gainDb, -60.0f, 24.0f) / 20.0f);
		const float targetWidth = p.monoSum ? 0.0f : std::clamp(p.width, 0.0f, 2.0f);

		// Constant-balance stereo attenuation: 0 = unity both, -1 = R attenuated, +1 = L attenuated
		const float bal = std::clamp(p.balance, -1.0f, 1.0f);
		const float balL = (bal > 0.0f) ? (1.0f - bal) : 1.0f;
		const float balR = (bal < 0.0f) ? (1.0f + bal) : 1.0f;
		const float signL = p.invertL ? -1.0f : 1.0f;
		const float signR = p.invertR ? -1.0f : 1.0f;
		const float widen = std::clamp(p.haasWidener, 0.0f, 1.0f);

		// 5 ms parameter smoothing coefficient
		const float smoothCoeff = 1.0f - std::exp(-1.0f / (0.005f * sr));

		float blockPeakL = 0.0f;
		float blockPeakR = 0.0f;
		double sumLR = 0.0;
		double sumLL = 0.0;
		double sumRR = 0.0;

		for (int f = 0; f < frames; ++f)
		{
			m_smoothGain += (targetGain - m_smoothGain) * smoothCoeff;
			m_smoothWidth += (targetWidth - m_smoothWidth) * smoothCoeff;

			float l = buf[f][0];
			float r = buf[f][1];

			if (p.swapLR)
			{
				std::swap(l, r);
			}

			l *= signL;
			r *= signR;

			// Encode Mid / Side
			const float mid = 0.5f * (l + r);
			float side = 0.5f * (l - r);

			// Mono-compatible stereo widener: adds allpass-decorrelated mid into Side ONLY
			// (completely cancels when summed back to mono!)
			if (widen > 1e-4f)
			{
				float d = mid;
				d = m_allpass[0].process(d, 0.62f);
				d = m_allpass[1].process(d, -0.45f);
				d = m_allpass[2].process(d, 0.78f);
				d = m_allpass[3].process(d, -0.33f);
				side += d * (widen * 0.45f);
			}

			// Width scaling
			side *= m_smoothWidth;

			// Bass Mono: high-pass the Side channel so low frequencies stay strictly centered
			if (p.bassMono)
			{
				side = m_sideHp2.process(m_sideHp1.process(side));
			}

			// Decode L / R + balance + gain
			const float outL = (mid + side) * balL * m_smoothGain;
			const float outR = (mid - side) * balR * m_smoothGain;

			buf[f][0] = outL;
			buf[f][1] = outR;

			blockPeakL = std::max(blockPeakL, std::abs(outL));
			blockPeakR = std::max(blockPeakR, std::abs(outR));
			sumLR += static_cast<double>(outL) * static_cast<double>(outR);
			sumLL += static_cast<double>(outL) * static_cast<double>(outL);
			sumRR += static_cast<double>(outR) * static_cast<double>(outR);
		}

		auto decay = [](std::atomic<float>& atom, float cur) noexcept {
			const float prev = atom.load(std::memory_order_relaxed);
			atom.store((cur > prev) ? cur : (prev * 0.85f + cur * 0.15f), std::memory_order_relaxed);
		};
		decay(m_peakL, blockPeakL);
		decay(m_peakR, blockPeakR);

		const double denom = std::sqrt(sumLL * sumRR);
		if (denom > 1e-10)
		{
			const float corr = static_cast<float>(std::clamp(sumLR / denom, -1.0, 1.0));
			const float prev = m_correlation.load(std::memory_order_relaxed);
			m_correlation.store(prev * 0.75f + corr * 0.25f, std::memory_order_relaxed);
		}
	}

	float peakL() const noexcept { return m_peakL.load(std::memory_order_relaxed); }
	float peakR() const noexcept { return m_peakR.load(std::memory_order_relaxed); }
	float correlation() const noexcept { return m_correlation.load(std::memory_order_relaxed); }

private:
	SideHighPass m_sideHp1;
	SideHighPass m_sideHp2;
	std::array<AllpassStage, 4> m_allpass{};
	float m_smoothGain = 1.0f;
	float m_smoothWidth = 1.0f;

	std::atomic<float> m_peakL{0.0f};
	std::atomic<float> m_peakR{0.0f};
	std::atomic<float> m_correlation{1.0f};
};

} // namespace lmms

#endif // OPENLOOPS_UTILITY_DSP_H
