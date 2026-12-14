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

void RealtimeStretcher::setWarpMarkers(const WarpMarker* markers, size_t count) noexcept
{
	m_warpMarkerCount = 0;
	if (!markers || count == 0) { return; }

	const size_t n = std::min(count, kMaxWarpMarkers);
	for (size_t i = 0; i < n; ++i)
	{
		if (m_warpMarkerCount > 0)
		{
			const WarpMarker& prev = m_warpMarkers[m_warpMarkerCount - 1];
			if (markers[i].sourceFrame <= prev.sourceFrame || markers[i].beatPos <= prev.beatPos + 1e-6)
			{
				continue;
			}
		}
		m_warpMarkers[m_warpMarkerCount++] = markers[i];
	}
}

void RealtimeStretcher::reset(double startSourceFrame) noexcept
{
	m_idealSrcPos = startSourceFrame;
	m_exactSrcPos = startSourceFrame;
	m_grains[0] = Grain{};
	m_grains[1] = Grain{};
	m_initialized = false;
	m_finished = false;
}

double RealtimeStretcher::localTempoRatioForSourceFrame(
	double srcFrame, double defaultTempoRatio, double projectBpm) const noexcept
{
	if (m_warpMarkerCount < 2 || m_srcRate == 0 || projectBpm <= 0.0)
	{
		return defaultTempoRatio;
	}

	if (srcFrame < static_cast<double>(m_warpMarkers[0].sourceFrame)
		|| srcFrame >= static_cast<double>(m_warpMarkers[m_warpMarkerCount - 1].sourceFrame))
	{
		return defaultTempoRatio;
	}

	for (size_t i = 0; i + 1 < m_warpMarkerCount; ++i)
	{
		const double s0 = static_cast<double>(m_warpMarkers[i].sourceFrame);
		const double s1 = static_cast<double>(m_warpMarkers[i + 1].sourceFrame);
		if (srcFrame >= s0 && srcFrame < s1)
		{
			const double dSrc = s1 - s0;
			const double dBeat = m_warpMarkers[i + 1].beatPos - m_warpMarkers[i].beatPos;
			if (dSrc > 1.0 && dBeat > 1e-6)
			{
				const double framesPerBeat = dSrc / dBeat;
				const double beatsPerSec = projectBpm / 60.0;
				const double ratio = (framesPerBeat * beatsPerSec) / static_cast<double>(m_srcRate);
				return std::clamp(ratio, 0.125, 8.0);
			}
			break;
		}
	}
	return defaultTempoRatio;
}

double RealtimeStretcher::mapBeatToSourceFrame(
	double beat, const WarpMarker* markers, size_t count,
	double sourceBpm, sample_rate_t srcRate) noexcept
{
	const double sr = srcRate > 0 ? static_cast<double>(srcRate) : 44100.0;
	const double bpm = std::clamp(sourceBpm, 20.0, 300.0);
	const double defaultFramesPerBeat = (sr * 60.0) / bpm;

	if (!markers || count == 0)
	{
		return beat * defaultFramesPerBeat;
	}
	if (count == 1)
	{
		return static_cast<double>(markers[0].sourceFrame) + (beat - markers[0].beatPos) * defaultFramesPerBeat;
	}
	if (beat <= markers[0].beatPos)
	{
		return static_cast<double>(markers[0].sourceFrame) + (beat - markers[0].beatPos) * defaultFramesPerBeat;
	}
	for (size_t i = 0; i + 1 < count; ++i)
	{
		if (beat <= markers[i + 1].beatPos)
		{
			const double dBeat = markers[i + 1].beatPos - markers[i].beatPos;
			const double dSrc = static_cast<double>(markers[i + 1].sourceFrame - markers[i].sourceFrame);
			const double t = dBeat > 1e-9 ? ((beat - markers[i].beatPos) / dBeat) : 0.0;
			return static_cast<double>(markers[i].sourceFrame) + t * dSrc;
		}
	}
	const WarpMarker& last = markers[count - 1];
	return static_cast<double>(last.sourceFrame) + (beat - last.beatPos) * defaultFramesPerBeat;
}

double RealtimeStretcher::mapSourceFrameToBeat(
	double srcFrame, const WarpMarker* markers, size_t count,
	double sourceBpm, sample_rate_t srcRate) noexcept
{
	const double sr = srcRate > 0 ? static_cast<double>(srcRate) : 44100.0;
	const double bpm = std::clamp(sourceBpm, 20.0, 300.0);
	const double defaultBeatsPerFrame = bpm / (sr * 60.0);

	if (!markers || count == 0)
	{
		return srcFrame * defaultBeatsPerFrame;
	}
	if (count == 1)
	{
		return markers[0].beatPos + (srcFrame - static_cast<double>(markers[0].sourceFrame)) * defaultBeatsPerFrame;
	}
	if (srcFrame <= static_cast<double>(markers[0].sourceFrame))
	{
		return markers[0].beatPos + (srcFrame - static_cast<double>(markers[0].sourceFrame)) * defaultBeatsPerFrame;
	}
	for (size_t i = 0; i + 1 < count; ++i)
	{
		const double s0 = static_cast<double>(markers[i].sourceFrame);
		const double s1 = static_cast<double>(markers[i + 1].sourceFrame);
		if (srcFrame <= s1)
		{
			const double dSrc = s1 - s0;
			const double dBeat = markers[i + 1].beatPos - markers[i].beatPos;
			const double t = dSrc > 1e-9 ? ((srcFrame - s0) / dSrc) : 0.0;
			return markers[i].beatPos + t * dBeat;
		}
	}
	const WarpMarker& last = markers[count - 1];
	return last.beatPos + (srcFrame - static_cast<double>(last.sourceFrame)) * defaultBeatsPerFrame;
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
	double pitchRatio,
	double projectBpm) noexcept
{
	if (!srcData || !dst || numFrames <= 0 || totalSrcFrames <= 0 || regionEnd <= regionStart)
	{
		m_finished = true;
		return 0;
	}

	tempoRatio = std::clamp(tempoRatio, 0.125, 8.0);
	pitchRatio = std::clamp(pitchRatio, 0.25, 4.0);

	const double srRatio = static_cast<double>(m_srcRate) / static_cast<double>(m_outRate);

	// Re-Pitch mode: pure Hermite resampling at localTempoRatio * pitchRatio (zero WSOLA overhead)
	if (m_mode == WarpMode::RePitch)
	{
		if (!m_initialized)
		{
			if (m_idealSrcPos < static_cast<double>(regionStart))
			{
				m_idealSrcPos = static_cast<double>(regionStart);
			}
			m_exactSrcPos = m_idealSrcPos;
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
			const double localTempo = localTempoRatioForSourceFrame(m_idealSrcPos, tempoRatio, projectBpm);
			dst[written] = sampleHermite(srcData, totalSrcFrames, regionStart, regionEnd, reversed, m_idealSrcPos);
			m_idealSrcPos += localTempo * pitchRatio * srRatio;
			m_exactSrcPos = m_idealSrcPos;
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
		m_exactSrcPos = m_idealSrcPos;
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
		const double localTempoNow = localTempoRatioForSourceFrame(m_exactSrcPos, tempoRatio, projectBpm);

		// Relaunch any grain that finished its full Hann cycle
		for (int g = 0; g < 2; ++g)
		{
			if (m_grains[g].pos >= m_grainLen)
			{
				const double hopTempo = localTempoRatioForSourceFrame(m_idealSrcPos, tempoRatio, projectBpm);
				m_idealSrcPos += static_cast<double>(m_hopOut) * hopTempo * srRatio;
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
		m_exactSrcPos += localTempoNow * srRatio;
	}

	return written;
}

} // namespace lmms
