/*
 * StereoUtilityDsp.h - RT-safe Gain, Pan, Stereo Width, Mono-Bass, Widener, Phase & M/S Utility DSP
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

#ifndef OPENLOOPS_STEREO_UTILITY_DSP_H
#define OPENLOOPS_STEREO_UTILITY_DSP_H

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <numbers>

#include "SampleFrame.h"

namespace lmms
{

enum class StereoListenMode : int
{
	Stereo = 0,
	MidOnly = 1,
	SideOnly = 2,
	Mono = 3
};

class StereoUtilityDsp
{
public:
	struct Params
	{
		float gainDb = 0.0f;            // -60 .. +24 dB
		float pan = 0.0f;               // -1.0 (L) .. +1.0 (R)
		float widthPercent = 100.0f;    // 0% (mono) .. 100% (normal) .. 200% (wide)
		float monoBassHz = 0.0f;        // 0 = Off, 20 .. 500 Hz (24 dB/oct Side HPF)
		float widenerPercent = 0.0f;    // 0 .. 100% mono-compatible allpass stereo widener
		bool invertLeft = false;
		bool invertRight = false;
		bool swapLR = false;
		bool mute = false;
		StereoListenMode listenMode = StereoListenMode::Stereo;
	};

	void reset() noexcept
	{
		m_hp1Z1 = m_hp1Z2 = 0.0;
		m_hp2Z1 = m_hp2Z2 = 0.0;
		m_allpassZ.fill(0.0f);
		m_lastCutoff = -1.0;
		m_lastSampleRate = -1.0;
		m_correlation.store(1.0f, std::memory_order_relaxed);
		m_peakL.store(0.0f, std::memory_order_relaxed);
		m_peakR.store(0.0f, std::memory_order_relaxed);
	}

	void processBlock(SampleFrame* buf, int frames, double sampleRate, const Params& p) noexcept
	{
		if (!buf || frames <= 0) { return; }

		const double sr = sampleRate > 0.0 ? sampleRate : 44100.0;
		const float gain = (p.mute || p.gainDb <= -59.9f)
			? 0.0f
			: std::pow(10.0f, std::clamp(p.gainDb, -60.0f, 24.0f) / 20.0f);
		const float pan = std::clamp(p.pan, -1.0f, 1.0f);
		// Constant-power balance law
		const float panAngle = (pan + 1.0f) * 0.25f * std::numbers::pi_v<float>;
		const float panL = std::cos(panAngle) * std::numbers::sqrt2_v<float>;
		const float panR = std::sin(panAngle) * std::numbers::sqrt2_v<float>;

		const float width = std::clamp(p.widthPercent, 0.0f, 200.0f) * 0.01f;
		const float widen = std::clamp(p.widenerPercent, 0.0f, 100.0f) * 0.01f;
		const bool useMonoBass = p.monoBassHz >= 20.0f;
		if (useMonoBass)
		{
			updateSideHighpass(std::clamp(static_cast<double>(p.monoBassHz), 20.0, 500.0), sr);
		}

		double sumLR = 0.0;
		double sumL2 = 0.0;
		double sumR2 = 0.0;
		float peakL = 0.0f;
		float peakR = 0.0f;

		static constexpr std::array<float, 4> kApCoeffs = {0.62f, -0.45f, 0.78f, -0.33f};

		for (int i = 0; i < frames; ++i)
		{
			float l = buf[i][0];
			float r = buf[i][1];
			if (!std::isfinite(l)) { l = 0.0f; }
			if (!std::isfinite(r)) { r = 0.0f; }

			if (p.swapLR) { std::swap(l, r); }
			if (p.invertLeft) { l = -l; }
			if (p.invertRight) { r = -r; }

			// Mid/Side encode
			const float mid = 0.5f * (l + r);
			float side = 0.5f * (l - r);

			// Mono-compatible stereo widener: injects allpass-decorrelated Mid into Side ONLY
			// so summing (L+R)/2 cancels it cleanly with zero comb-filtering.
			if (widen > 1e-4f)
			{
				float d = mid;
				for (size_t s = 0; s < kApCoeffs.size(); ++s)
				{
					const float a = kApCoeffs[s];
					const float y = -a * d + m_allpassZ[s];
					m_allpassZ[s] = d + a * y;
					d = y;
				}
				side += d * (widen * 0.45f);
			}

			side *= width;

			// 24 dB/oct Linkwitz-Riley-style Mono-Bass: 2 cascaded Butterworth HPF stages on Side
			if (useMonoBass)
			{
				const double x1 = static_cast<double>(side);
				const double y1 = m_b0 * x1 + m_hp1Z1;
				m_hp1Z1 = m_b1 * x1 - m_a1 * y1 + m_hp1Z2;
				m_hp1Z2 = m_b2 * x1 - m_a2 * y1;

				const double y2 = m_b0 * y1 + m_hp2Z1;
				m_hp2Z1 = m_b1 * y1 - m_a1 * y2 + m_hp2Z2;
				m_hp2Z2 = m_b2 * y1 - m_a2 * y2;
				side = static_cast<float>(y2);
			}

			switch (p.listenMode)
			{
			case StereoListenMode::MidOnly:
			case StereoListenMode::Mono:
				l = mid;
				r = mid;
				break;
			case StereoListenMode::SideOnly:
				l = side;
				r = -side;
				break;
			case StereoListenMode::Stereo:
			default:
				l = mid + side;
				r = mid - side;
				break;
			}

			l *= gain * panL;
			r *= gain * panR;

			buf[i][0] = l;
			buf[i][1] = r;

			sumLR += static_cast<double>(l) * static_cast<double>(r);
			sumL2 += static_cast<double>(l) * static_cast<double>(l);
			sumR2 += static_cast<double>(r) * static_cast<double>(r);
			peakL = std::max(peakL, std::abs(l));
			peakR = std::max(peakR, std::abs(r));
		}

		const double denom = std::sqrt(sumL2 * sumR2);
		const float corr = (denom > 1e-12) ? static_cast<float>(std::clamp(sumLR / denom, -1.0, 1.0)) : 1.0f;
		m_correlation.store(corr, std::memory_order_relaxed);
		m_peakL.store(peakL, std::memory_order_relaxed);
		m_peakR.store(peakR, std::memory_order_relaxed);
	}

	float correlation() const noexcept { return m_correlation.load(std::memory_order_relaxed); }
	float peakLeft() const noexcept { return m_peakL.load(std::memory_order_relaxed); }
	float peakRight() const noexcept { return m_peakR.load(std::memory_order_relaxed); }

private:
	void updateSideHighpass(double freqHz, double sr) noexcept
	{
		if (std::abs(freqHz - m_lastCutoff) < 1e-3 && std::abs(sr - m_lastSampleRate) < 1e-3)
		{
			return;
		}
		m_lastCutoff = freqHz;
		m_lastSampleRate = sr;

		// 2nd-order Butterworth section (cascaded x2 = 24 dB/oct Linkwitz-Riley sub-bass monoing)
		const double w0 = 2.0 * std::numbers::pi * freqHz / sr;
		const double cosW0 = std::cos(w0);
		const double alpha = std::sin(w0) / std::numbers::sqrt2;
		const double a0 = 1.0 + alpha;
		m_b0 = ((1.0 + cosW0) * 0.5) / a0;
		m_b1 = (-(1.0 + cosW0)) / a0;
		m_b2 = ((1.0 + cosW0) * 0.5) / a0;
		m_a1 = (-2.0 * cosW0) / a0;
		m_a2 = (1.0 - alpha) / a0;
	}

	double m_b0 = 1.0, m_b1 = 0.0, m_b2 = 0.0, m_a1 = 0.0, m_a2 = 0.0;
	double m_hp1Z1 = 0.0, m_hp1Z2 = 0.0;
	double m_hp2Z1 = 0.0, m_hp2Z2 = 0.0;
	std::array<float, 4> m_allpassZ{};
	double m_lastCutoff = -1.0;
	double m_lastSampleRate = -1.0;

	std::atomic<float> m_correlation{1.0f};
	std::atomic<float> m_peakL{0.0f};
	std::atomic<float> m_peakR{0.0f};
};

} // namespace lmms

#endif // OPENLOOPS_STEREO_UTILITY_DSP_H
