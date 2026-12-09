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

#include "SampleBuffer.h"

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
