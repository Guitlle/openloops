/*
 * RealtimeStretcher.cpp - RT-safe, zero-allocation WSOLA real-time elastic time/pitch stretcher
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

#include "RealtimeStretcher.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace lmms
{

void RealtimeStretcher::configure(sample_rate_t srcRate, sample_rate_t outRate, WarpMode mode) noexcept
{
	m_srcRate = srcRate > 0 ? srcRate : 44100;
	m_outRate = outRate > 0 ? outRate : 44100;
	m_mode = mode;

	// Beats: 24 ms Hann window (12 ms hop), ±6 ms search -> crisp percussion transients
	// Tonal: 48 ms Hann window (24 ms hop), ±12 ms search -> smooth backing/vocals/pads
	const double winSec = (mode == WarpMode::Beats) ? 0.024 : 0.048;
	const double searchSec = (mode == WarpMode::Beats) ? 0.006 : 0.012;

	int len = static_cast<int>(std::lround(static_cast<double>(m_outRate) * winSec));
	len = std::clamp(len, 256, 4096);
	// Force even grain length so hopOut = grainLen / 2 sums Hann windows to exact 1.0
	len &= ~1;
	m_grainLen = len;
	m_hopOut = len / 2;
	m_searchRadius = std::clamp(static_cast<int>(std::lround(static_cast<double>(m_srcRate) * searchSec)), 32, 1024);
}

void RealtimeStretcher::reset(double startSourceFrame) noexcept
{
	m_idealSrcPos = startSourceFrame;
	m_grains[0] = Grain{};
	m_grains[1] = Grain{};
	m_initialized = false;
	m_finished = false;
}

SampleFrame RealtimeStretcher::sampleHermite(
	const SampleFrame* srcData, f_cnt_t totalSrcFrames,
	f_cnt_t regionStart, f_cnt_t regionEnd, bool reversed,
	double logicalFrame) noexcept
{
	if (!srcData || totalSrcFrames <= 0 || regionEnd <= regionStart) { return SampleFrame{}; }
	if (logicalFrame < static_cast<double>(regionStart) || logicalFrame >= static_cast<double>(regionEnd))
	{
		return SampleFrame{};
	}

	const double physFrame = reversed
		? (static_cast<double>(totalSrcFrames - 1) - logicalFrame)
		: logicalFrame;

	const f_cnt_t i0 = static_cast<f_cnt_t>(std::floor(physFrame));
	const float frac = static_cast<float>(physFrame - static_cast<double>(i0));

	auto at = [&](f_cnt_t idx) noexcept -> SampleFrame {
		idx = std::clamp(idx, f_cnt_t{0}, totalSrcFrames - 1);
		return srcData[idx];
	};

	const SampleFrame ym1 = at(i0 - 1);
	const SampleFrame y0 = at(i0);
	const SampleFrame y1 = at(i0 + 1);
	const SampleFrame y2 = at(i0 + 2);

	SampleFrame out{};
	for (int ch = 0; ch < 2; ++ch)
	{
		const float c0 = y0[ch];
		const float c1 = 0.5f * (y1[ch] - ym1[ch]);
		const float c2 = ym1[ch] - 2.5f * y0[ch] + 2.0f * y1[ch] - 0.5f * y2[ch];
		const float c3 = 0.5f * (y2[ch] - ym1[ch]) + 1.5f * (y0[ch] - y1[ch]);
		out[ch] = ((c3 * frac + c2) * frac + c1) * frac + c0;
	}
	return out;
}

double RealtimeStretcher::findBestWsolaOffset(
	const SampleFrame* srcData, f_cnt_t totalSrcFrames,
	f_cnt_t regionStart, f_cnt_t regionEnd, bool reversed,
	double refSrcPos, double targetSrcPos, double srcStep) const noexcept
{
	if (!srcData || totalSrcFrames <= 0) { return 0.0; }

	// Compare a subsampled window of 48 points across the overlap region (ultra-fast, RT-safe)
	constexpr int kCorrSamples = 48;
	const double corrSpan = std::max(16.0, static_cast<double>(m_hopOut) * srcStep);
	const double corrStep = corrSpan / static_cast<double>(kCorrSamples);

	auto evalCorr = [&](int lag) noexcept -> float {
		float dot = 0.0f;
		float normA = 1e-9f;
		float normB = 1e-9f;
		const double candBase = targetSrcPos + static_cast<double>(lag);
		for (int k = 0; k < kCorrSamples; ++k)
		{
			const double off = static_cast<double>(k) * corrStep;
			const SampleFrame a = sampleHermite(srcData, totalSrcFrames, regionStart, regionEnd, reversed, refSrcPos + off);
			const SampleFrame b = sampleHermite(srcData, totalSrcFrames, regionStart, regionEnd, reversed, candBase + off);
			const float ma = 0.5f * (a[0] + a[1]);
			const float mb = 0.5f * (b[0] + b[1]);
			dot += ma * mb;
			normA += ma * ma;
			normB += mb * mb;
		}
		return dot / std::sqrt(normA * normB);
	};

	// Coarse search with stride 8, then fine refinement around best lag
	int bestLag = 0;
	float bestScore = -2.0f;
	const int rad = m_searchRadius;
	for (int lag = -rad; lag <= rad; lag += 8)
	{
		const float s = evalCorr(lag);
		if (s > bestScore)
		{
			bestScore = s;
			bestLag = lag;
		}
	}

	const int refineMin = std::max(-rad, bestLag - 7);
	const int refineMax = std::min(rad, bestLag + 7);
	for (int lag = refineMin; lag <= refineMax; ++lag)
	{
		if ((lag - (-rad)) % 8 == 0) { continue; }
		const float s = evalCorr(lag);
		if (s > bestScore)
		{
			bestScore = s;
			bestLag = lag;
		}
	}

	return static_cast<double>(bestLag);
}

f_cnt_t RealtimeStretcher::process(
	const SampleFrame* srcData,
	f_cnt_t totalSrcFrames,
	f_cnt_t regionStart,
	f_cnt_t regionEnd,
	bool reversed,
	SampleFrame* dst,
	f_cnt_t numFrames,
	double tempoRatio,
	double pitchRatio) noexcept
{
	if (!srcData || !dst || numFrames <= 0 || totalSrcFrames <= 0 || regionEnd <= regionStart)
	{
		m_finished = true;
		return 0;
	}

	tempoRatio = std::clamp(tempoRatio, 0.125, 8.0);
	pitchRatio = std::clamp(pitchRatio, 0.25, 4.0);

	const double srRatio = static_cast<double>(m_srcRate) / static_cast<double>(m_outRate);
	const double idealStep = tempoRatio * srRatio;

	// Re-Pitch mode: pure Hermite resampling at tempoRatio * pitchRatio (zero WSOLA overhead)
	if (m_mode == WarpMode::RePitch)
	{
		const double step = tempoRatio * pitchRatio * srRatio;
		if (!m_initialized)
		{
			if (m_idealSrcPos < static_cast<double>(regionStart))
			{
				m_idealSrcPos = static_cast<double>(regionStart);
			}
			m_initialized = true;
		}

		f_cnt_t written = 0;
		for (; written < numFrames; ++written)
		{
			if (m_idealSrcPos >= static_cast<double>(regionEnd))
			{
				m_finished = true;
				break;
			}
			dst[written] = sampleHermite(srcData, totalSrcFrames, regionStart, regionEnd, reversed, m_idealSrcPos);
			m_idealSrcPos += step;
		}
		return written;
	}

	// WSOLA mode (Beats / Tonal): 2 overlapping Hann-windowed grains staggered by m_hopOut
	const double grainStep = pitchRatio * srRatio;
	const double twoPiOverLen = (2.0 * std::numbers::pi) / static_cast<double>(m_grainLen);

	if (!m_initialized)
	{
		if (m_idealSrcPos < static_cast<double>(regionStart))
		{
			m_idealSrcPos = static_cast<double>(regionStart);
		}
		// Seed Grain 0 at mid-point (pos = m_hopOut) and Grain 1 at start (pos = 0)
		// so that from output sample 0 the two Hann windows already sum to exact 1.0!
		m_grains[0].srcStart = m_idealSrcPos - static_cast<double>(m_hopOut) * grainStep;
		m_grains[0].srcStep = grainStep;
		m_grains[0].pos = m_hopOut;
		m_grains[0].active = true;

		m_grains[1].srcStart = m_idealSrcPos;
		m_grains[1].srcStep = grainStep;
		m_grains[1].pos = 0;
		m_grains[1].active = true;

		m_initialized = true;
	}

	f_cnt_t written = 0;
	for (; written < numFrames; ++written)
	{
		// Relaunch any grain that finished its full Hann cycle
		for (int g = 0; g < 2; ++g)
		{
			if (m_grains[g].pos >= m_grainLen)
			{
				m_idealSrcPos += static_cast<double>(m_hopOut) * idealStep;
				if (m_idealSrcPos >= static_cast<double>(regionEnd))
				{
					m_grains[g].active = false;
					continue;
				}

				const Grain& other = m_grains[1 - g];
				const double refSrcPos = other.srcStart + static_cast<double>(other.pos) * other.srcStep;
				const double bestOff = findBestWsolaOffset(
					srcData, totalSrcFrames, regionStart, regionEnd, reversed,
					refSrcPos, m_idealSrcPos, grainStep);

				m_grains[g].srcStart = std::clamp(
					m_idealSrcPos + bestOff,
					static_cast<double>(regionStart),
					static_cast<double>(regionEnd - 1));
				m_grains[g].srcStep = grainStep;
				m_grains[g].pos = 0;
				m_grains[g].active = true;
			}
		}

		if (!m_grains[0].active && !m_grains[1].active)
		{
			m_finished = true;
			break;
		}

		SampleFrame sum{};
		for (int g = 0; g < 2; ++g)
		{
			if (!m_grains[g].active) { continue; }
			const float w = 0.5f * (1.0f - static_cast<float>(std::cos(twoPiOverLen * static_cast<double>(m_grains[g].pos))));
			const double sPos = m_grains[g].srcStart + static_cast<double>(m_grains[g].pos) * m_grains[g].srcStep;
			const SampleFrame s = sampleHermite(srcData, totalSrcFrames, regionStart, regionEnd, reversed, sPos);
			sum[0] += s[0] * w;
			sum[1] += s[1] * w;
			++m_grains[g].pos;
		}

		dst[written] = sum;
	}

	return written;
}

} // namespace lmms
