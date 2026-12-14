/*
 * RealtimeStretcher.h - RT-safe, zero-allocation WSOLA real-time elastic time/pitch stretcher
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

#ifndef OPENLOOPS_REALTIME_STRETCHER_H
#define OPENLOOPS_REALTIME_STRETCHER_H

#include <array>
#include <cstddef>
#include <cstdint>

#include "LmmsCommonMacros.h"
#include "LmmsTypes.h"
#include "SampleFrame.h"
#include "lmms_export.h"

namespace lmms
{

enum class WarpMode : int
{
	Off = 0,     //!< No tempo sync (classic playback / resampling pitch)
	RePitch = 1, //!< Tempo sync by classic vinyl/tape speed+pitch resampling
	Beats = 2,   //!< Real-time WSOLA (24 ms Hann window) preserving drum/percussion transients
	Tonal = 3    //!< Real-time WSOLA (48 ms Hann window) smooth phase-coherent backing/vocal stretch
};

struct WarpMarker
{
	f_cnt_t sourceFrame = 0; //!< Anchored frame inside the source SampleBuffer
	double beatPos = 0.0;    //!< Target musical beat position (0.0 = clip start, 4.0 = Bar 2)

	bool operator==(const WarpMarker& o) const noexcept
	{
		return sourceFrame == o.sourceFrame && (beatPos - o.beatPos > -1e-6 && beatPos - o.beatPos < 1e-6);
	}
};

/**
 * Lock-free, zero-allocation real-time WSOLA overlap-add elastic audio engine.
 * Reads directly from an immutable SampleBuffer in memory, enabling zero-latency
 * playback, sample-accurate seeking, live tempo tracking, piecewise warp markers,
 * and independent pitch shifting.
 */
class LMMS_EXPORT RealtimeStretcher
{
public:
	static constexpr size_t kMaxWarpMarkers = 64;

	RealtimeStretcher() noexcept = default;

	//! Configure sample rates and warp mode (call on init or when mode/rate changes; no heap allocs).
	void configure(sample_rate_t srcRate, sample_rate_t outRate, WarpMode mode) noexcept LMMS_NONBLOCKING;

	//! Copy up to kMaxWarpMarkers sorted, strictly monotonic warp markers into fixed internal storage.
	void setWarpMarkers(const WarpMarker* markers, size_t count) noexcept LMMS_NONBLOCKING;

	//! Reset/seek playback cursor to a source frame offset within [startFrame, endFrame).
	void reset(double startSourceFrame = 0.0) noexcept LMMS_NONBLOCKING;

	//! Compute the local tempo ratio at `srcFrame` taking piecewise warp markers into account.
	//! Falls back to `defaultTempoRatio` outside marker spans or when fewer than 2 markers are set.
	double localTempoRatioForSourceFrame(
		double srcFrame, double defaultTempoRatio, double projectBpm) const noexcept LMMS_NONBLOCKING;

	//! Map a musical beat position to a source sample frame using piecewise warp markers + fallback sourceBpm.
	static double mapBeatToSourceFrame(
		double beat, const WarpMarker* markers, size_t count,
		double sourceBpm, sample_rate_t srcRate) noexcept LMMS_NONBLOCKING;

	//! Map a source sample frame to a musical beat position using piecewise warp markers + fallback sourceBpm.
	static double mapSourceFrameToBeat(
		double srcFrame, const WarpMarker* markers, size_t count,
		double sourceBpm, sample_rate_t srcRate) noexcept LMMS_NONBLOCKING;

	//! Render up to `numFrames` warped stereo frames into `dst`.
	//! @param tempoRatio  projectBpm / sourceBpm (>1 = faster/shorter, <1 = slower/longer)
	//! @param pitchRatio  2^(pitchSemitones / 12.0) (>1 = higher pitch, <1 = lower pitch)
	//! @param projectBpm  current project BPM (used for piecewise warp marker segments)
	//! @returns number of output frames written (fewer than numFrames only when end of region is reached)
	f_cnt_t process(
		const SampleFrame* srcData,
		f_cnt_t totalSrcFrames,
		f_cnt_t regionStart,
		f_cnt_t regionEnd,
		bool reversed,
		SampleFrame* dst,
		f_cnt_t numFrames,
		double tempoRatio,
		double pitchRatio,
		double projectBpm = 120.0) noexcept LMMS_NONBLOCKING;

	double currentSourceFrame() const noexcept { return m_exactSrcPos; }
	bool isFinished() const noexcept { return m_finished; }
	WarpMode mode() const noexcept { return m_mode; }
	size_t warpMarkerCount() const noexcept { return m_warpMarkerCount; }

private:
	struct Grain
	{
		double srcStart = 0.0;
		double srcStep = 1.0;
		int pos = 0; // [0 .. m_grainLen - 1]
		bool active = false;
	};

	static SampleFrame sampleHermite(
		const SampleFrame* srcData, f_cnt_t totalSrcFrames,
		f_cnt_t regionStart, f_cnt_t regionEnd, bool reversed,
		double logicalFrame) noexcept LMMS_NONBLOCKING;

	double findBestWsolaOffset(
		const SampleFrame* srcData, f_cnt_t totalSrcFrames,
		f_cnt_t regionStart, f_cnt_t regionEnd, bool reversed,
		double refSrcPos, double targetSrcPos, double srcStep) const noexcept LMMS_NONBLOCKING;

	sample_rate_t m_srcRate = 44100;
	sample_rate_t m_outRate = 44100;
	WarpMode m_mode = WarpMode::Tonal;

	int m_grainLen = 2048;    // Always even, in output samples
	int m_hopOut = 1024;      // m_grainLen / 2
	int m_searchRadius = 512; // In source samples

	Grain m_grains[2]{};
	double m_idealSrcPos = 0.0;
	double m_exactSrcPos = 0.0;
	bool m_initialized = false;
	bool m_finished = false;

	std::array<WarpMarker, kMaxWarpMarkers> m_warpMarkers{};
	size_t m_warpMarkerCount = 0;
};

} // namespace lmms

#endif // OPENLOOPS_REALTIME_STRETCHER_H
