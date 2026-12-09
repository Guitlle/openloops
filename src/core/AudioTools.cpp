/*
 * AudioTools.cpp - Offline audio DSP, analysis, and WAV utilities (Mini-Edison core)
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

#include "AudioTools.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <vector>

#include <QDir>
#include <QFileInfo>
#include <sndfile.h>

#include "AudioResampler.h"
#include "Engine.h"
#include "SampleBuffer.h"
#include "SampleClip.h"
#include "SampleTrack.h"
#include "Song.h"

namespace lmms
{

namespace
{

constexpr float kMinDb = -120.0f;
constexpr float kMinLinear = 1e-6f;

std::pair<f_cnt_t, f_cnt_t> clampRange(f_cnt_t totalFrames, f_cnt_t startFrame, f_cnt_t endFrame) noexcept
{
	if (totalFrames == 0) { return {0, 0}; }
	f_cnt_t s = std::min<f_cnt_t>(startFrame, totalFrames);
	f_cnt_t e = (endFrame == AudioTools::kEndOfBuffer || endFrame > totalFrames) ? totalFrames : endFrame;
	if (e < s) { std::swap(s, e); }
	return {s, e};
}

} // namespace

float AudioTools::dbToLinear(float db) noexcept
{
	if (db <= kMinDb) { return 0.0f; }
	return std::pow(10.0f, db / 20.0f);
}

float AudioTools::linearToDb(float amp) noexcept
{
	const float a = std::abs(amp);
	if (a <= kMinLinear) { return kMinDb; }
	return 20.0f * std::log10(a);
}

QString AudioTools::midiNoteToName(int midiNote)
{
	static constexpr std::array<const char*, 12> kNames = {
		"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"
	};
	if (midiNote < 0 || midiNote > 127) { return QStringLiteral("--"); }
	const int noteIdx = midiNote % 12;
	const int octave = (midiNote / 12) - 1;
	return QStringLiteral("%1%2").arg(QLatin1String(kNames[static_cast<size_t>(noteIdx)])).arg(octave);
}

AudioStats AudioTools::analyze(const SampleBuffer& buf, f_cnt_t startFrame, f_cnt_t endFrame)
{
	AudioStats stats;
	stats.sampleRate = buf.sampleRate() > 0 ? buf.sampleRate() : 44100;
	const auto total = static_cast<f_cnt_t>(buf.size());
	const auto [s, e] = clampRange(total, startFrame, endFrame);
	const f_cnt_t count = e - s;
	stats.numFrames = count;
	stats.durationSeconds = count > 0 ? static_cast<double>(count) / static_cast<double>(stats.sampleRate) : 0.0;
	if (count <= 0) { return stats; }

	double sumSqL = 0.0;
	double sumSqR = 0.0;
	double sumL = 0.0;
	double sumR = 0.0;
	float peakL = 0.0f;
	float peakR = 0.0f;

	const SampleFrame* data = buf.data();
	for (f_cnt_t i = s; i < e; ++i)
	{
		const float l = data[i][0];
		const float r = data[i][1];
		peakL = std::max(peakL, std::abs(l));
		peakR = std::max(peakR, std::abs(r));
		sumSqL += static_cast<double>(l) * static_cast<double>(l);
		sumSqR += static_cast<double>(r) * static_cast<double>(r);
		sumL += static_cast<double>(l);
		sumR += static_cast<double>(r);
	}

	const double inv = 1.0 / static_cast<double>(count);
	stats.peakLeft = peakL;
	stats.peakRight = peakR;
	stats.peakAmplitude = std::max(peakL, peakR);
	stats.peakDb = linearToDb(stats.peakAmplitude);
	stats.rmsLeft = static_cast<float>(std::sqrt(sumSqL * inv));
	stats.rmsRight = static_cast<float>(std::sqrt(sumSqR * inv));
	stats.rmsDb = linearToDb(std::sqrt(0.5f * (stats.rmsLeft * stats.rmsLeft + stats.rmsRight * stats.rmsRight)));
	stats.dcOffsetLeft = static_cast<float>(sumL * inv);
	stats.dcOffsetRight = static_cast<float>(sumR * inv);
	return stats;
}

PitchEstimate AudioTools::estimatePitch(const SampleBuffer& buf, f_cnt_t startFrame, f_cnt_t endFrame)
{
	PitchEstimate est;
	const auto total = static_cast<f_cnt_t>(buf.size());
	const auto [s, e] = clampRange(total, startFrame, endFrame);
	const f_cnt_t rangeLen = e - s;
	const int sr = buf.sampleRate() > 0 ? buf.sampleRate() : 44100;

	// Use up to 4096 frames centered around the loudest section for reliable pitch estimation.
	constexpr int kWindowSize = 4096;
	if (rangeLen < 512) { return est; }

	const int winLen = std::min<int>(kWindowSize, static_cast<int>(rangeLen));
	// Pick window with highest energy if the region is longer than kWindowSize.
	f_cnt_t bestStart = s;
	if (rangeLen > static_cast<f_cnt_t>(winLen))
	{
		double bestEnergy = -1.0;
		const f_cnt_t step = std::max<f_cnt_t>(1, (rangeLen - static_cast<f_cnt_t>(winLen)) / 8);
		for (f_cnt_t pos = s; pos + static_cast<f_cnt_t>(winLen) <= e; pos += step)
		{
			double energy = 0.0;
			for (int i = 0; i < winLen; i += 4)
			{
				const float m = 0.5f * (buf.data()[pos + i][0] + buf.data()[pos + i][1]);
				energy += static_cast<double>(m) * static_cast<double>(m);
			}
			if (energy > bestEnergy)
			{
				bestEnergy = energy;
				bestStart = pos;
			}
		}
	}

	std::vector<float> mono(static_cast<size_t>(winLen));
	double mean = 0.0;
	double energy = 0.0;
	for (int i = 0; i < winLen; ++i)
	{
		const float m = 0.5f * (buf.data()[bestStart + i][0] + buf.data()[bestStart + i][1]);
		mono[static_cast<size_t>(i)] = m;
		mean += m;
	}
	mean /= static_cast<double>(winLen);
	for (int i = 0; i < winLen; ++i)
	{
		mono[static_cast<size_t>(i)] -= static_cast<float>(mean);
		energy += static_cast<double>(mono[static_cast<size_t>(i)]) * static_cast<double>(mono[static_cast<size_t>(i)]);
	}
	// Reject silence / near-silence
	if (std::sqrt(energy / static_cast<double>(winLen)) < 1e-4) { return est; }

	// YIN difference function & cumulative mean normalized difference (CMNDF)
	const int minTau = std::max(2, sr / 2000);           // <= 2000 Hz
	const int maxTau = std::min(winLen / 2, sr / 30);    // >= 30 Hz
	if (maxTau <= minTau + 2) { return est; }

	const int halfLen = winLen / 2;
	std::vector<double> diff(static_cast<size_t>(maxTau + 1), 0.0);
	std::vector<double> cmndf(static_cast<size_t>(maxTau + 1), 1.0);

	double runningSum = 0.0;
	for (int tau = 1; tau <= maxTau; ++tau)
	{
		double sum = 0.0;
		for (int j = 0; j < halfLen; ++j)
		{
			const double d = static_cast<double>(mono[static_cast<size_t>(j)])
				- static_cast<double>(mono[static_cast<size_t>(j + tau)]);
			sum += d * d;
		}
		diff[static_cast<size_t>(tau)] = sum;
		runningSum += sum;
		cmndf[static_cast<size_t>(tau)] = (runningSum > 1e-12) ? (sum * static_cast<double>(tau) / runningSum) : 1.0;
	}

	// Find first dip below threshold (0.15), or global minimum if none below threshold.
	constexpr double kYinThreshold = 0.15;
	int tauEstimate = -1;
	for (int tau = minTau; tau < maxTau; ++tau)
	{
		if (cmndf[static_cast<size_t>(tau)] < kYinThreshold)
		{
			while (tau + 1 < maxTau && cmndf[static_cast<size_t>(tau + 1)] < cmndf[static_cast<size_t>(tau)])
			{
				++tau;
			}
			tauEstimate = tau;
			break;
		}
	}

	if (tauEstimate < 0)
	{
		double minVal = std::numeric_limits<double>::max();
		for (int tau = minTau; tau < maxTau; ++tau)
		{
			if (cmndf[static_cast<size_t>(tau)] < minVal)
			{
				minVal = cmndf[static_cast<size_t>(tau)];
				tauEstimate = tau;
			}
		}
	}

	if (tauEstimate <= minTau || tauEstimate >= maxTau) { return est; }

	const double minCmndf = cmndf[static_cast<size_t>(tauEstimate)];
	if (minCmndf > 0.35) { return est; }

	// Parabolic interpolation around tauEstimate for sub-sample precision
	double refinedTau = static_cast<double>(tauEstimate);
	const double s0 = cmndf[static_cast<size_t>(tauEstimate - 1)];
	const double s1 = cmndf[static_cast<size_t>(tauEstimate)];
	const double s2 = cmndf[static_cast<size_t>(tauEstimate + 1)];
	const double denom = 2.0 * (s0 - 2.0 * s1 + s2);
	if (std::abs(denom) > 1e-12)
	{
		refinedTau += (s0 - s2) / denom;
	}
	if (refinedTau <= 0.0) { return est; }

	const double freq = static_cast<double>(sr) / refinedTau;
	const double exactMidi = 69.0 + 12.0 * std::log2(freq / 440.0);
	const int nearestMidi = static_cast<int>(std::lround(exactMidi));
	const double cents = (exactMidi - static_cast<double>(nearestMidi)) * 100.0;

	est.valid = true;
	est.frequencyHz = static_cast<float>(freq);
	est.confidence = static_cast<float>(std::clamp(1.0 - minCmndf, 0.0, 1.0));
	est.midiNote = std::clamp(nearestMidi, 0, 127);
	est.centsOffset = static_cast<float>(cents);
	est.noteName = midiNoteToName(est.midiNote);
	return est;
}

float AudioTools::estimateBpm(const SampleBuffer& buf)
{
	const int sr = buf.sampleRate() > 0 ? buf.sampleRate() : 44100;
	const auto total = static_cast<f_cnt_t>(buf.size());
	// Need at least ~1.5 seconds of audio for BPM estimation
	if (total < static_cast<f_cnt_t>(sr) * 3 / 2) { return 0.0f; }

	// Compute half-wave rectified energy flux envelope with ~10ms hop
	const int hopSize = std::max(128, sr / 100);
	const int numHops = static_cast<int>(total / hopSize);
	if (numHops < 64) { return 0.0f; }

	std::vector<float> energy(static_cast<size_t>(numHops), 0.0f);
	const SampleFrame* data = buf.data();
	for (int h = 0; h < numHops; ++h)
	{
		double sum = 0.0;
		const f_cnt_t base = static_cast<f_cnt_t>(h) * hopSize;
		for (int i = 0; i < hopSize; ++i)
		{
			const float m = 0.5f * (data[base + i][0] + data[base + i][1]);
			sum += static_cast<double>(m) * static_cast<double>(m);
		}
		energy[static_cast<size_t>(h)] = static_cast<float>(std::sqrt(sum / static_cast<double>(hopSize)));
	}

	std::vector<float> onset(static_cast<size_t>(numHops), 0.0f);
	double onsetEnergy = 0.0;
	for (int h = 1; h < numHops; ++h)
	{
		const float diff = energy[static_cast<size_t>(h)] - energy[static_cast<size_t>(h - 1)];
		onset[static_cast<size_t>(h)] = diff > 0.0f ? diff : 0.0f;
		onsetEnergy += static_cast<double>(onset[static_cast<size_t>(h)]);
	}
	if (onsetEnergy < 1e-4) { return 0.0f; }

	const double hopRate = static_cast<double>(sr) / static_cast<double>(hopSize);
	const int minLag = std::max(1, static_cast<int>(std::floor(hopRate * 60.0 / 200.0)));
	const int maxLag = std::min(numHops / 2, static_cast<int>(std::ceil(hopRate * 60.0 / 60.0)));
	if (maxLag <= minLag) { return 0.0f; }

	int bestLag = minLag;
	double bestScore = -1.0;
	for (int lag = minLag; lag <= maxLag; ++lag)
	{
		double corr = 0.0;
		const int count = numHops - lag;
		for (int i = 0; i < count; ++i)
		{
			corr += static_cast<double>(onset[static_cast<size_t>(i)])
				* static_cast<double>(onset[static_cast<size_t>(i + lag)]);
		}
		corr /= static_cast<double>(count);
		// Slight musical preference toward 90..150 BPM to avoid half/double-time ambiguity
		const double bpm = 60.0 * hopRate / static_cast<double>(lag);
		const double weight = 1.0 - 0.15 * std::abs(bpm - 120.0) / 80.0;
		const double score = corr * weight;
		if (score > bestScore)
		{
			bestScore = score;
			bestLag = lag;
		}
	}

	if (bestScore <= 1e-8) { return 0.0f; }
	return static_cast<float>(60.0 * hopRate / static_cast<double>(bestLag));
}

f_cnt_t AudioTools::findZeroCrossing(const SampleBuffer& buf, f_cnt_t frame, f_cnt_t searchRadius)
{
	const auto total = static_cast<f_cnt_t>(buf.size());
	if (total <= 1) { return 0; }
	frame = std::clamp<f_cnt_t>(frame, 0, total - 1);
	if (searchRadius <= 0) { return frame; }

	const SampleFrame* data = buf.data();
	auto monoAt = [data](f_cnt_t idx) noexcept -> float {
		return 0.5f * (data[idx][0] + data[idx][1]);
	};

	f_cnt_t bestFrame = frame;
	float bestAbs = std::abs(monoAt(frame));

	for (f_cnt_t dist = 0; dist <= searchRadius; ++dist)
	{
		for (int dir : {-1, 1})
		{
			if (dist == 0 && dir == 1) { continue; }
			if (dir == -1 && dist > frame) { continue; }
			const f_cnt_t idx = (dir == -1) ? (frame - dist) : (frame + dist);
			if (idx == 0 || idx >= total) { continue; }
			const float prev = monoAt(idx - 1);
			const float curr = monoAt(idx);
			if ((prev <= 0.0f && curr >= 0.0f) || (prev >= 0.0f && curr <= 0.0f))
			{
				return std::abs(prev) < std::abs(curr) ? (idx - 1) : idx;
			}
			const float a = std::abs(curr);
			if (a < bestAbs)
			{
				bestAbs = a;
				bestFrame = idx;
			}
		}
	}
	return bestFrame;
}

std::shared_ptr<const SampleBuffer> AudioTools::normalize(
	const SampleBuffer& buf, float targetDb, f_cnt_t startFrame, f_cnt_t endFrame)
{
	const auto total = static_cast<f_cnt_t>(buf.size());
	const auto [s, e] = clampRange(total, startFrame, endFrame);
	std::vector<SampleFrame> out(buf.begin(), buf.end());
	if (e <= s) { return std::make_shared<const SampleBuffer>(std::move(out), buf.sampleRate()); }

	float peak = 0.0f;
	for (f_cnt_t i = s; i < e; ++i)
	{
		peak = std::max(peak, std::max(std::abs(out[i][0]), std::abs(out[i][1])));
	}
	if (peak <= kMinLinear)
	{
		return std::make_shared<const SampleBuffer>(std::move(out), buf.sampleRate());
	}

	const float targetAmp = dbToLinear(std::clamp(targetDb, -60.0f, 0.0f));
	const float gain = targetAmp / peak;
	for (f_cnt_t i = s; i < e; ++i)
	{
		out[i][0] *= gain;
		out[i][1] *= gain;
	}
	return std::make_shared<const SampleBuffer>(std::move(out), buf.sampleRate());
}

std::shared_ptr<const SampleBuffer> AudioTools::removeDcOffset(
	const SampleBuffer& buf, f_cnt_t startFrame, f_cnt_t endFrame)
{
	const auto total = static_cast<f_cnt_t>(buf.size());
	const auto [s, e] = clampRange(total, startFrame, endFrame);
	std::vector<SampleFrame> out(buf.begin(), buf.end());
	if (e <= s) { return std::make_shared<const SampleBuffer>(std::move(out), buf.sampleRate()); }

	double sumL = 0.0;
	double sumR = 0.0;
	for (f_cnt_t i = s; i < e; ++i)
	{
		sumL += out[i][0];
		sumR += out[i][1];
	}
	const float dcL = static_cast<float>(sumL / static_cast<double>(e - s));
	const float dcR = static_cast<float>(sumR / static_cast<double>(e - s));
	for (f_cnt_t i = s; i < e; ++i)
	{
		out[i][0] -= dcL;
		out[i][1] -= dcR;
	}
	return std::make_shared<const SampleBuffer>(std::move(out), buf.sampleRate());
}

std::shared_ptr<const SampleBuffer> AudioTools::applyGainDb(
	const SampleBuffer& buf, float gainDb, f_cnt_t startFrame, f_cnt_t endFrame)
{
	const auto total = static_cast<f_cnt_t>(buf.size());
	const auto [s, e] = clampRange(total, startFrame, endFrame);
	std::vector<SampleFrame> out(buf.begin(), buf.end());
	const float gain = dbToLinear(gainDb);
	for (f_cnt_t i = s; i < e; ++i)
	{
		out[i][0] *= gain;
		out[i][1] *= gain;
	}
	return std::make_shared<const SampleBuffer>(std::move(out), buf.sampleRate());
}

std::shared_ptr<const SampleBuffer> AudioTools::reverse(
	const SampleBuffer& buf, f_cnt_t startFrame, f_cnt_t endFrame)
{
	const auto total = static_cast<f_cnt_t>(buf.size());
	const auto [s, e] = clampRange(total, startFrame, endFrame);
	std::vector<SampleFrame> out(buf.begin(), buf.end());
	if (e > s + 1)
	{
		std::reverse(out.begin() + s, out.begin() + e);
	}
	return std::make_shared<const SampleBuffer>(std::move(out), buf.sampleRate());
}

std::shared_ptr<const SampleBuffer> AudioTools::crop(
	const SampleBuffer& buf, f_cnt_t startFrame, f_cnt_t endFrame)
{
	const auto total = static_cast<f_cnt_t>(buf.size());
	const auto [s, e] = clampRange(total, startFrame, endFrame);
	if (e <= s)
	{
		return std::make_shared<const SampleBuffer>(std::vector<SampleFrame>{}, buf.sampleRate());
	}
	std::vector<SampleFrame> out(buf.begin() + s, buf.begin() + e);
	return std::make_shared<const SampleBuffer>(std::move(out), buf.sampleRate());
}

std::shared_ptr<const SampleBuffer> AudioTools::silenceRegion(
	const SampleBuffer& buf, f_cnt_t startFrame, f_cnt_t endFrame)
{
	const auto total = static_cast<f_cnt_t>(buf.size());
	const auto [s, e] = clampRange(total, startFrame, endFrame);
	std::vector<SampleFrame> out(buf.begin(), buf.end());
	for (f_cnt_t i = s; i < e; ++i)
	{
		out[i] = SampleFrame{0.0f, 0.0f};
	}
	return std::make_shared<const SampleBuffer>(std::move(out), buf.sampleRate());
}

std::shared_ptr<const SampleBuffer> AudioTools::trimSilence(
	const SampleBuffer& buf, float thresholdDb, f_cnt_t padFrames)
{
	const auto total = static_cast<f_cnt_t>(buf.size());
	if (total <= 0)
	{
		return std::make_shared<const SampleBuffer>(std::vector<SampleFrame>{}, buf.sampleRate());
	}
	const float thresh = dbToLinear(thresholdDb);
	const SampleFrame* data = buf.data();

	f_cnt_t firstNonSilent = 0;
	while (firstNonSilent < total
		&& std::abs(data[firstNonSilent][0]) < thresh
		&& std::abs(data[firstNonSilent][1]) < thresh)
	{
		++firstNonSilent;
	}

	if (firstNonSilent >= total)
	{
		// Entire buffer is silent; keep minimal 1-frame buffer to avoid empty crashes.
		std::vector<SampleFrame> minimal(1, SampleFrame{0.0f, 0.0f});
		return std::make_shared<const SampleBuffer>(std::move(minimal), buf.sampleRate());
	}

	f_cnt_t lastNonSilent = total - 1;
	while (lastNonSilent > firstNonSilent
		&& std::abs(data[lastNonSilent][0]) < thresh
		&& std::abs(data[lastNonSilent][1]) < thresh)
	{
		--lastNonSilent;
	}

	const f_cnt_t s = (firstNonSilent > padFrames) ? (firstNonSilent - padFrames) : 0;
	const f_cnt_t e = std::min<f_cnt_t>(total, lastNonSilent + 1 + padFrames);
	return crop(buf, s, e);
}

std::shared_ptr<const SampleBuffer> AudioTools::applyFade(
	const SampleBuffer& buf, f_cnt_t startFrame, f_cnt_t endFrame,
	bool fadeOut, FadeCurve curve)
{
	const auto total = static_cast<f_cnt_t>(buf.size());
	const auto [s, e] = clampRange(total, startFrame, endFrame);
	std::vector<SampleFrame> out(buf.begin(), buf.end());
	const f_cnt_t len = e - s;
	if (len <= 0) { return std::make_shared<const SampleBuffer>(std::move(out), buf.sampleRate()); }

	const float denom = len > 1 ? static_cast<float>(len - 1) : 1.0f;
	for (f_cnt_t i = 0; i < len; ++i)
	{
		const float pos = static_cast<float>(i) / denom;
		const float t = fadeOut ? (1.0f - pos) : pos;
		const float g = evaluateFadeCurve(t, curve);
		out[s + i][0] *= g;
		out[s + i][1] *= g;
	}
	return std::make_shared<const SampleBuffer>(std::move(out), buf.sampleRate());
}

std::shared_ptr<const SampleBuffer> AudioTools::invertPolarity(
	const SampleBuffer& buf, f_cnt_t startFrame, f_cnt_t endFrame)
{
	const auto total = static_cast<f_cnt_t>(buf.size());
	const auto [s, e] = clampRange(total, startFrame, endFrame);
	std::vector<SampleFrame> out(buf.begin(), buf.end());
	for (f_cnt_t i = s; i < e; ++i)
	{
		out[i][0] = -out[i][0];
		out[i][1] = -out[i][1];
	}
	return std::make_shared<const SampleBuffer>(std::move(out), buf.sampleRate());
}

std::shared_ptr<const SampleBuffer> AudioTools::swapStereo(
	const SampleBuffer& buf, f_cnt_t startFrame, f_cnt_t endFrame)
{
	const auto total = static_cast<f_cnt_t>(buf.size());
	const auto [s, e] = clampRange(total, startFrame, endFrame);
	std::vector<SampleFrame> out(buf.begin(), buf.end());
	for (f_cnt_t i = s; i < e; ++i)
	{
		std::swap(out[i][0], out[i][1]);
	}
	return std::make_shared<const SampleBuffer>(std::move(out), buf.sampleRate());
}

std::shared_ptr<const SampleBuffer> AudioTools::monoSum(
	const SampleBuffer& buf, f_cnt_t startFrame, f_cnt_t endFrame)
{
	const auto total = static_cast<f_cnt_t>(buf.size());
	const auto [s, e] = clampRange(total, startFrame, endFrame);
	std::vector<SampleFrame> out(buf.begin(), buf.end());
	for (f_cnt_t i = s; i < e; ++i)
	{
		const float m = 0.5f * (out[i][0] + out[i][1]);
		out[i][0] = m;
		out[i][1] = m;
	}
	return std::make_shared<const SampleBuffer>(std::move(out), buf.sampleRate());
}

std::shared_ptr<const SampleBuffer> AudioTools::timeStretch(
	const SampleBuffer& buf, double stretchRatio)
{
	const size_t inLen = buf.size();
	const int sr = buf.sampleRate() > 0 ? buf.sampleRate() : 44100;
	if (inLen == 0)
	{
		return std::make_shared<const SampleBuffer>(std::vector<SampleFrame>{}, sr);
	}

	const double ratio = std::clamp(stretchRatio, 0.25, 4.0);
	if (std::abs(ratio - 1.0) < 1e-4 || inLen < 64)
	{
		std::vector<SampleFrame> copy(buf.begin(), buf.end());
		return std::make_shared<const SampleBuffer>(std::move(copy), sr);
	}

	const size_t outLen = std::max<size_t>(1, static_cast<size_t>(std::llround(static_cast<double>(inLen) * ratio)));

	// WSOLA parameters: ~32 ms Hann window, 50% synthesis hop (exact constant overlap-add unity sum)
	size_t winSize = static_cast<size_t>(std::lround(0.032 * static_cast<double>(sr)));
	winSize = std::clamp<size_t>(winSize, 128, 2048);
	if (winSize > inLen) { winSize = inLen; }
	winSize &= ~size_t{1}; // enforce even window size
	if (winSize < 16)
	{
		std::vector<SampleFrame> copy(buf.begin(), buf.end());
		return std::make_shared<const SampleBuffer>(std::move(copy), sr);
	}

	const size_t hopS = winSize / 2;
	const int searchDelta = static_cast<int>(std::max<size_t>(16, std::min<size_t>(hopS / 2, static_cast<size_t>(sr / 100))));

	std::vector<float> hann(winSize);
	for (size_t i = 0; i < winSize; ++i)
	{
		hann[i] = 0.5f * (1.0f - std::cos(2.0f * std::numbers::pi_v<float> * static_cast<float>(i) / static_cast<float>(winSize)));
	}

	const SampleFrame* inData = buf.data();
	auto monoAt = [inData, inLen](size_t idx) noexcept -> float {
		if (idx >= inLen) { return 0.0f; }
		return 0.5f * (inData[idx][0] + inData[idx][1]);
	};

	std::vector<SampleFrame> out(outLen, SampleFrame{0.0f, 0.0f});
	std::vector<float> weightSum(outLen, 0.0f);

	// Place first grain at frame 0
	const size_t firstCopy = std::min(winSize, std::min(inLen, outLen));
	for (size_t i = 0; i < firstCopy; ++i)
	{
		const float w = hann[i];
		out[i][0] += inData[i][0] * w;
		out[i][1] += inData[i][1] * w;
		weightSum[i] += w;
	}

	size_t prevSrcPos = 0;
	for (size_t outPos = hopS; outPos < outLen; outPos += hopS)
	{
		const size_t maxK = std::min(winSize, outLen - outPos);
		const size_t maxSrcStart = (inLen > maxK) ? (inLen - maxK) : 0;
		const int idealSrc = static_cast<int>(std::llround(static_cast<double>(outPos) / ratio));
		const size_t naturalCont = prevSrcPos + hopS;

		// Search around idealSrc for highest normalized cross-correlation with naturalCont
		int bestSrc = std::clamp(idealSrc, 0, static_cast<int>(maxSrcStart));
		if (naturalCont + hopS < inLen)
		{
			const int minCand = std::max(0, idealSrc - searchDelta);
			const int maxCand = std::min(static_cast<int>(std::min(maxSrcStart, inLen - hopS)), idealSrc + searchDelta);
			if (maxCand >= minCand)
			{
				const size_t corrLen = std::min<size_t>(hopS, 256);
				const size_t stride = std::max<size_t>(1, hopS / corrLen);

				double refEnergy = 0.0;
				for (size_t i = 0; i < hopS; i += stride)
				{
					const double r = monoAt(naturalCont + i);
					refEnergy += r * r;
				}

				if (refEnergy > 1e-10)
				{
					double bestScore = -2.0;
					for (int cand = minCand; cand <= maxCand; ++cand)
					{
						double dot = 0.0;
						double candEnergy = 0.0;
						for (size_t i = 0; i < hopS; i += stride)
						{
							const double a = monoAt(naturalCont + i);
							const double b = monoAt(static_cast<size_t>(cand) + i);
							dot += a * b;
							candEnergy += b * b;
						}
						const double denom = std::sqrt(refEnergy * candEnergy);
						const double score = denom > 1e-10 ? (dot / denom) : 0.0;
						if (score > bestScore)
						{
							bestScore = score;
							bestSrc = cand;
						}
					}
				}
			}
		}

		const size_t srcPos = static_cast<size_t>(std::max(0, bestSrc));
		for (size_t k = 0; k < maxK; ++k)
		{
			const size_t sIdx = srcPos + k;
			if (sIdx >= inLen) { break; }
			const float w = hann[k];
			out[outPos + k][0] += inData[sIdx][0] * w;
			out[outPos + k][1] += inData[sIdx][1] * w;
			weightSum[outPos + k] += w;
		}
		prevSrcPos = srcPos;
	}

	// Normalize overlap-add boundary edges cleanly
	for (size_t i = 0; i < outLen; ++i)
	{
		if (weightSum[i] > 1e-4f)
		{
			const float inv = 1.0f / weightSum[i];
			out[i][0] *= inv;
			out[i][1] *= inv;
		}
	}

	return std::make_shared<const SampleBuffer>(std::move(out), sr);
}

std::shared_ptr<const SampleBuffer> AudioTools::fitToFrames(
	const SampleBuffer& buf, f_cnt_t targetFrames)
{
	if (buf.empty() || targetFrames == 0)
	{
		return std::make_shared<const SampleBuffer>(std::vector<SampleFrame>{}, buf.sampleRate());
	}
	const double ratio = static_cast<double>(targetFrames) / static_cast<double>(buf.size());
	auto stretched = timeStretch(buf, ratio);
	if (stretched->size() == targetFrames)
	{
		return stretched;
	}
	// Exact frame count match (pad or trim by 1-2 rounding frames if needed)
	std::vector<SampleFrame> exact(static_cast<size_t>(targetFrames), SampleFrame{0.0f, 0.0f});
	const size_t copyCount = std::min<size_t>(stretched->size(), exact.size());
	std::copy_n(stretched->data(), copyCount, exact.data());
	return std::make_shared<const SampleBuffer>(std::move(exact), buf.sampleRate());
}

std::shared_ptr<const SampleBuffer> AudioTools::fitToBars(
	const SampleBuffer& buf, double bars, double bpm, int timeSigNum, int timeSigDen)
{
	const int sr = buf.sampleRate() > 0 ? buf.sampleRate() : 44100;
	const double safeBpm = std::clamp(bpm, 20.0, 400.0);
	const double safeBars = std::clamp(bars, 0.0625, 64.0);
	const double quarterNotesPerBar = static_cast<double>(std::max(1, timeSigNum)) * (4.0 / static_cast<double>(std::max(1, timeSigDen)));
	const double seconds = safeBars * quarterNotesPerBar * (60.0 / safeBpm);
	const f_cnt_t targetFrames = static_cast<f_cnt_t>(std::max<double>(1.0, std::llround(seconds * static_cast<double>(sr))));
	return fitToFrames(buf, targetFrames);
}

std::shared_ptr<const SampleBuffer> AudioTools::fitToTempo(
	const SampleBuffer& buf, double sourceBpm, double targetBpm)
{
	if (buf.empty() || sourceBpm <= 1.0 || targetBpm <= 1.0)
	{
		std::vector<SampleFrame> copy(buf.begin(), buf.end());
		return std::make_shared<const SampleBuffer>(std::move(copy), buf.sampleRate());
	}
	const double stretchRatio = sourceBpm / targetBpm;
	return timeStretch(buf, stretchRatio);
}

std::shared_ptr<const SampleBuffer> AudioTools::pitchShiftPreserveDuration(
	const SampleBuffer& buf, float semitones)
{
	const int sr = buf.sampleRate() > 0 ? buf.sampleRate() : 44100;
	if (buf.empty() || std::abs(semitones) < 1e-3f)
	{
		std::vector<SampleFrame> copy(buf.begin(), buf.end());
		return std::make_shared<const SampleBuffer>(std::move(copy), sr);
	}

	const float clampedSt = std::clamp(semitones, -24.0f, 24.0f);
	const double pitchFactor = std::pow(2.0, static_cast<double>(clampedSt) / 12.0);
	const size_t targetFrames = buf.size();

	// Step 1: Time-stretch by pitchFactor (preserves original pitch, scales length by pitchFactor)
	auto stretched = timeStretch(buf, pitchFactor);
	if (!stretched || stretched->empty())
	{
		return stretched;
	}

	// Step 2: Resample by 1 / pitchFactor using high-quality Sinc resampler to shift pitch & restore exact length
	AudioResampler resampler(AudioResampler::Mode::SincBest, 2);
	const double resampleRatio = 1.0 / pitchFactor;
	resampler.setRatio(resampleRatio);

	std::vector<SampleFrame> out(targetFrames, SampleFrame{0.0f, 0.0f});
	size_t inOffset = 0;
	size_t outOffset = 0;

	while (outOffset < targetFrames && inOffset < stretched->size())
	{
		const size_t inRem = stretched->size() - inOffset;
		const size_t outRem = targetFrames - outOffset;
		const auto [used, gen] = resampler.process(
			{const_cast<float*>(&stretched->data()[inOffset][0]), 2, static_cast<f_cnt_t>(inRem)},
			{&out[outOffset][0], 2, static_cast<f_cnt_t>(outRem)});
		inOffset += used;
		outOffset += gen;
		if (used == 0 && gen == 0) { break; }
	}

	// Flush internal Sinc FIR filter latency so the final frames are never dropped/truncated
	if (outOffset < targetFrames)
	{
		std::array<SampleFrame, 512> zeroPad{};
		for (int guard = 0; outOffset < targetFrames && guard < 16; ++guard)
		{
			const size_t outRem = targetFrames - outOffset;
			const auto [used, gen] = resampler.process(
				{&zeroPad[0][0], 2, static_cast<f_cnt_t>(zeroPad.size())},
				{&out[outOffset][0], 2, static_cast<f_cnt_t>(outRem)});
			outOffset += gen;
			if (used == 0 && gen == 0) { break; }
		}
	}

	return std::make_shared<const SampleBuffer>(std::move(out), sr);
}

std::vector<f_cnt_t> AudioTools::detectTransients(
	const SampleBuffer& buf, float sensitivity, float minGapMs)
{
	std::vector<f_cnt_t> markers;
	const size_t n = buf.size();
	const int sr = buf.sampleRate() > 0 ? buf.sampleRate() : 44100;
	if (n < 256) { return markers; }

	const float sens = std::clamp(sensitivity, 0.0f, 1.0f);
	const size_t hop = std::max<size_t>(64, static_cast<size_t>(std::lround(0.005 * static_cast<double>(sr)))); // 5 ms
	const size_t win = hop * 2; // 10 ms
	if (n <= win) { return markers; }

	const size_t numHops = (n - win) / hop + 1;
	if (numHops < 4) { return markers; }

	std::vector<float> energy(numHops, 0.0f);
	const SampleFrame* data = buf.data();
	float prev = 0.0f;

	for (size_t h = 0; h < numHops; ++h)
	{
		const size_t base = h * hop;
		double sumSq = 0.0;
		for (size_t i = 0; i < win; ++i)
		{
			const float m = 0.5f * (data[base + i][0] + data[base + i][1]);
			// High-frequency pre-emphasis sharpens percussive & plucked attacks
			const float hp = m - 0.85f * prev;
			prev = m;
			sumSq += static_cast<double>(hp) * static_cast<double>(hp)
				+ 0.25 * static_cast<double>(m) * static_cast<double>(m);
		}
		const double rms = std::sqrt(sumSq / static_cast<double>(win));
		energy[h] = static_cast<float>(std::log1p(12.0 * rms));
	}

	// Half-wave rectified positive spectral/energy novelty
	std::vector<float> flux(numHops, 0.0f);
	float maxFlux = 0.0f;
	for (size_t h = 1; h < numHops; ++h)
	{
		const float d = std::max(0.0f, energy[h] - energy[h - 1]);
		flux[h] = d;
		if (d > maxFlux) { maxFlux = d; }
	}
	if (maxFlux < 1e-4f) { return markers; }

	// Adaptive threshold multiplier: sensitivity 0 -> strict (3.2x local mean), 1 -> sensitive (1.35x)
	const float mult = 3.2f - sens * 1.85f;
	const float floorThresh = maxFlux * (0.14f - sens * 0.10f);
	const size_t minGapFrames = static_cast<size_t>(
		std::max(15.0f, minGapMs) * 0.001f * static_cast<float>(sr));
	const size_t localRadius = 10; // ±50 ms

	for (size_t h = 1; h + 1 < numHops; ++h)
	{
		const float v = flux[h];
		if (v < floorThresh) { continue; }
		if (v < flux[h - 1] || v <= flux[h + 1]) { continue; }

		const size_t lo = h > localRadius ? (h - localRadius) : 0;
		const size_t hi = std::min(numHops, h + localRadius + 1);
		double mean = 0.0;
		for (size_t k = lo; k < hi; ++k) { mean += flux[k]; }
		mean /= static_cast<double>(hi - lo);

		if (v >= static_cast<float>(mean) * mult)
		{
			// Back-track slightly toward attack start and snap to nearest zero crossing
			const size_t rawFrame = h * hop;
			const size_t backFrame = rawFrame > (hop / 2) ? (rawFrame - hop / 2) : 0;
			const f_cnt_t snapped = findZeroCrossing(buf, static_cast<f_cnt_t>(backFrame), static_cast<f_cnt_t>(hop));
			if (markers.empty() || snapped >= markers.back() + static_cast<f_cnt_t>(minGapFrames))
			{
				markers.push_back(snapped);
			}
		}
	}

	return markers;
}

int AudioTools::sliceAtTransients(SampleClip* clip, float sensitivity, float minGapMs)
{
	if (!clip) { return 0; }
	auto* track = dynamic_cast<SampleTrack*>(clip->getTrack());
	if (!track) { return 0; }

	const SampleBuffer& buf = clip->sample().buffer();
	const f_cnt_t totalFrames = static_cast<f_cnt_t>(buf.size());
	if (totalFrames < 512) { return 1; }

	const auto detected = detectTransients(buf, sensitivity, minGapMs);
	const f_cnt_t minEdgeFrames = static_cast<f_cnt_t>(std::max<int>(64, buf.sampleRate() / 50)); // 20 ms from edges

	std::vector<f_cnt_t> cuts;
	cuts.push_back(0);
	for (f_cnt_t t : detected)
	{
		if (t >= minEdgeFrames && t + minEdgeFrames < totalFrames)
		{
			if (cuts.empty() || t > cuts.back() + minEdgeFrames)
			{
				cuts.push_back(t);
			}
		}
	}
	cuts.push_back(totalFrames);

	const int numSlices = static_cast<int>(cuts.size()) - 1;
	if (numSlices <= 1) { return 1; }

	// Snapshot original clip properties before replacing
	const tick_t baseTick = clip->startPosition().getTicks();
	const float gainDb = clip->gainDb();
	const float pitchSt = clip->pitchSemitones();
	const int takeLane = clip->takeLane();
	const bool invPhase = clip->invertPhase();
	const bool swapLR = clip->swapStereo();
	const bool mono = clip->monoSum();
	const DeclickMode declick = (clip->declickMode() == DeclickMode::None)
		? DeclickMode::Transient
		: clip->declickMode();
	const auto color = clip->color();
	const QString baseName = !clip->getName().isEmpty() ? clip->getName() : clip->name();
	const double freqRatio = static_cast<double>(clip->sample().frequency()) / static_cast<double>(DefaultBaseFreq);
	const double framesPerTick = std::max(1.0, static_cast<double>(Engine::framesPerTick(buf.sampleRate())));

	// Pre-slice buffers
	std::vector<std::shared_ptr<const SampleBuffer>> sliceBuffers;
	sliceBuffers.reserve(static_cast<size_t>(numSlices));
	for (int i = 0; i < numSlices; ++i)
	{
		sliceBuffers.push_back(crop(buf, cuts[static_cast<size_t>(i)], cuts[static_cast<size_t>(i + 1)]));
	}

	{
		const auto guard = Engine::audioEngine()->requestChangesGuard();

		// Keep slice 0 inside the original clip (preserves view identity/selection) and spawn slices 1..N-1
		clip->setSampleBuffer(sliceBuffers[0]);
		clip->setGainDb(gainDb);
		clip->setPitchSemitones(pitchSt);
		clip->setDeclickMode(declick);
		clip->setAutoResize(true);
		clip->updateLength();

		for (int i = 1; i < numSlices; ++i)
		{
			const tick_t offsetTicks = static_cast<tick_t>(
				std::llround((static_cast<double>(cuts[static_cast<size_t>(i)]) * freqRatio) / framesPerTick));
			auto* sliceClip = dynamic_cast<SampleClip*>(track->createClip(TimePos(baseTick + offsetTicks)));
			if (!sliceClip) { continue; }
			sliceClip->setSampleBuffer(sliceBuffers[static_cast<size_t>(i)]);
			sliceClip->setTakeLane(takeLane);
			sliceClip->setGainDb(gainDb);
			sliceClip->setPitchSemitones(pitchSt);
			sliceClip->setDeclickMode(declick);
			sliceClip->setInvertPhase(invPhase);
			sliceClip->setSwapStereo(swapLR);
			sliceClip->setMonoSum(mono);
			if (color) { sliceClip->setColor(color); }
			if (!baseName.isEmpty())
			{
				const QString label = QStringLiteral("%1 #%2").arg(baseName).arg(i + 1);
				sliceClip->setName(label);
				static_cast<Clip*>(sliceClip)->setName(label);
			}
			sliceClip->setAutoResize(true);
			sliceClip->updateLength();
		}
	}

	if (Song* song = Engine::getSong())
	{
		song->setModified();
	}

	return numSlices;
}

bool AudioTools::writeWavFile(const SampleBuffer& buf, const QString& filePath, QString* errorOut)
{
	if (filePath.isEmpty())
	{
		if (errorOut) { *errorOut = QStringLiteral("Empty output path"); }
		return false;
	}

	const QFileInfo fi(filePath);
	if (!fi.dir().exists() && !QDir().mkpath(fi.dir().absolutePath()))
	{
		if (errorOut) { *errorOut = QStringLiteral("Failed to create output directory"); }
		return false;
	}

	SF_INFO sfInfo{};
	sfInfo.samplerate = buf.sampleRate() > 0 ? buf.sampleRate() : 44100;
	sfInfo.channels = 2;
	sfInfo.format = SF_FORMAT_WAV | SF_FORMAT_FLOAT;

	const QByteArray encoded = QFile::encodeName(filePath);
	SNDFILE* sf = sf_open(encoded.constData(), SFM_WRITE, &sfInfo);
	if (!sf)
	{
		if (errorOut)
		{
			*errorOut = QStringLiteral("Failed to open WAV for writing: %1").arg(QLatin1String(sf_strerror(nullptr)));
		}
		return false;
	}

	bool ok = true;
	if (!buf.empty())
	{
		const sf_count_t totalFrames = static_cast<sf_count_t>(buf.size());
		const sf_count_t written = sf_writef_float(sf, reinterpret_cast<const float*>(buf.data()), totalFrames);
		if (written != totalFrames)
		{
			ok = false;
			if (errorOut) { *errorOut = QStringLiteral("Incomplete WAV write"); }
		}
	}
	sf_write_sync(sf);
	sf_close(sf);
	return ok;
}

} // namespace lmms
