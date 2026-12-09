/*
 * AudioTools.h - Offline audio DSP, analysis, and WAV utilities (Mini-Edison core)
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

#ifndef OPENLOOPS_AUDIO_TOOLS_H
#define OPENLOOPS_AUDIO_TOOLS_H

#include <QString>
#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <numbers>
#include <vector>

#include "LmmsTypes.h"
#include "lmms_export.h"

namespace lmms
{

class SampleBuffer;
class SampleClip;

enum class FadeCurve : int
{
	Linear = 0,
	Smooth = 1,      // Half-cosine S-curve
	Exponential = 2  // Quadratic power curve
};

enum class DeclickMode : int
{
	None = 0,
	Transient = 1,   // 2 ms
	Generic = 2,     // 5 ms
	Smooth = 3       // 15 ms
};

inline float declickDurationMs(DeclickMode mode) noexcept
{
	switch (mode)
	{
	case DeclickMode::Transient: return 2.0f;
	case DeclickMode::Generic:   return 5.0f;
	case DeclickMode::Smooth:    return 15.0f;
	case DeclickMode::None:
	default:                     return 0.0f;
	}
}

inline float evaluateFadeCurve(float t, FadeCurve curve) noexcept
{
	t = std::clamp(t, 0.0f, 1.0f);
	switch (curve)
	{
	case FadeCurve::Smooth:
		return 0.5f - 0.5f * std::cos(t * std::numbers::pi_v<float>);
	case FadeCurve::Exponential:
		return t * t;
	case FadeCurve::Linear:
	default:
		return t;
	}
}

struct AudioStats
{
	float peakLeft = 0.0f;
	float peakRight = 0.0f;
	float peakAmplitude = 0.0f;
	float peakDb = -120.0f;
	float rmsLeft = 0.0f;
	float rmsRight = 0.0f;
	float rmsDb = -120.0f;
	float dcOffsetLeft = 0.0f;
	float dcOffsetRight = 0.0f;
	double durationSeconds = 0.0;
	f_cnt_t numFrames = 0;
	sample_rate_t sampleRate = 44100;
};

struct PitchEstimate
{
	bool valid = false;
	float frequencyHz = 0.0f;
	float confidence = 0.0f;
	int midiNote = -1;
	float centsOffset = 0.0f;
	QString noteName;
};

class LMMS_EXPORT AudioTools
{
public:
	static constexpr f_cnt_t kEndOfBuffer = std::numeric_limits<f_cnt_t>::max();

	static float dbToLinear(float db) noexcept;
	static float linearToDb(float amp) noexcept;

	//! Compute Peak, RMS, DC offset, and duration stats across the buffer (or a subrange).
	static AudioStats analyze(const SampleBuffer& buf, f_cnt_t startFrame = 0, f_cnt_t endFrame = kEndOfBuffer);

	//! YIN autocorrelation fundamental frequency detector (useful for tuning 808s, bass, vocals, guitars).
	static PitchEstimate estimatePitch(const SampleBuffer& buf, f_cnt_t startFrame = 0, f_cnt_t endFrame = kEndOfBuffer);

	//! Onset-envelope autocorrelation BPM estimator (60..200 BPM). Returns 0.0f if indeterminable.
	static float estimateBpm(const SampleBuffer& buf);

	//! Find nearest zero-crossing frame within [frame - searchRadius, frame + searchRadius].
	static f_cnt_t findZeroCrossing(const SampleBuffer& buf, f_cnt_t frame, f_cnt_t searchRadius = 512);

	//! Format a MIDI note number (0..127) to e.g. "A4", "C#3".
	static QString midiNoteToName(int midiNote);

	// ---- Non-mutating DSP operations returning a fresh SampleBuffer ----
	static std::shared_ptr<const SampleBuffer> normalize(
		const SampleBuffer& buf, float targetDb = -0.1f, f_cnt_t startFrame = 0, f_cnt_t endFrame = kEndOfBuffer);

	static std::shared_ptr<const SampleBuffer> removeDcOffset(
		const SampleBuffer& buf, f_cnt_t startFrame = 0, f_cnt_t endFrame = kEndOfBuffer);

	static std::shared_ptr<const SampleBuffer> applyGainDb(
		const SampleBuffer& buf, float gainDb, f_cnt_t startFrame = 0, f_cnt_t endFrame = kEndOfBuffer);

	static std::shared_ptr<const SampleBuffer> reverse(
		const SampleBuffer& buf, f_cnt_t startFrame = 0, f_cnt_t endFrame = kEndOfBuffer);

	static std::shared_ptr<const SampleBuffer> crop(
		const SampleBuffer& buf, f_cnt_t startFrame, f_cnt_t endFrame);

	static std::shared_ptr<const SampleBuffer> silenceRegion(
		const SampleBuffer& buf, f_cnt_t startFrame, f_cnt_t endFrame);

	static std::shared_ptr<const SampleBuffer> trimSilence(
		const SampleBuffer& buf, float thresholdDb = -60.0f, f_cnt_t padFrames = 64);

	static std::shared_ptr<const SampleBuffer> applyFade(
		const SampleBuffer& buf, f_cnt_t startFrame, f_cnt_t endFrame,
		bool fadeOut, FadeCurve curve = FadeCurve::Smooth);

	static std::shared_ptr<const SampleBuffer> invertPolarity(
		const SampleBuffer& buf, f_cnt_t startFrame = 0, f_cnt_t endFrame = kEndOfBuffer);

	static std::shared_ptr<const SampleBuffer> swapStereo(
		const SampleBuffer& buf, f_cnt_t startFrame = 0, f_cnt_t endFrame = kEndOfBuffer);

	static std::shared_ptr<const SampleBuffer> monoSum(
		const SampleBuffer& buf, f_cnt_t startFrame = 0, f_cnt_t endFrame = kEndOfBuffer);

	//! Pitch-independent WSOLA time-stretching (stretchRatio > 1.0 = longer/slower, < 1.0 = shorter/faster).
	static std::shared_ptr<const SampleBuffer> timeStretch(
		const SampleBuffer& buf, double stretchRatio);

	//! Time-stretch buffer to an exact target frame count while preserving pitch.
	static std::shared_ptr<const SampleBuffer> fitToFrames(
		const SampleBuffer& buf, f_cnt_t targetFrames);

	//! Time-stretch buffer to fit an exact musical bar length at the given BPM and time signature.
	static std::shared_ptr<const SampleBuffer> fitToBars(
		const SampleBuffer& buf, double bars, double bpm, int timeSigNum = 4, int timeSigDen = 4);

	//! Time-stretch buffer from sourceBpm to targetBpm while preserving pitch.
	static std::shared_ptr<const SampleBuffer> fitToTempo(
		const SampleBuffer& buf, double sourceBpm, double targetBpm);

	//! Pitch-shift by semitones (-24..+24) while preserving clip duration (WSOLA + Sinc resample).
	static std::shared_ptr<const SampleBuffer> pitchShiftPreserveDuration(
		const SampleBuffer& buf, float semitones);

	//! Detect percussive / musical transient onset frame indices (sensitivity 0.0..1.0, minGapMs >= 15).
	static std::vector<f_cnt_t> detectTransients(
		const SampleBuffer& buf, float sensitivity = 0.5f, float minGapMs = 60.0f);

	//! Split a SampleClip on its SampleTrack into zero-crossing-aligned slices at detected transients.
	//! Returns the total number of clips produced (1 if no internal transients were found).
	static int sliceAtTransients(SampleClip* clip, float sensitivity = 0.5f, float minGapMs = 60.0f);

	//! Write a SampleBuffer to a 32-bit float stereo WAV file via libsndfile.
	static bool writeWavFile(const SampleBuffer& buf, const QString& filePath, QString* errorOut = nullptr);
};

} // namespace lmms

#endif // OPENLOOPS_AUDIO_TOOLS_H
