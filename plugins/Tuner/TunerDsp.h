/*
 * TunerDsp.h - RT-safe Zero-Latency YIN Chromatic Pitch Tuner DSP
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

#ifndef OPENLOOPS_TUNER_DSP_H
#define OPENLOOPS_TUNER_DSP_H

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>

#include "SampleFrame.h"

namespace lmms
{

class StereoTunerDsp
{
public:
	static constexpr int kWindowSize = 2048;
	static constexpr int kMaxLag = 1024; // down to ~43 Hz @ 44.1 kHz / ~47 Hz @ 48 kHz
	static constexpr int kHopSize = 512;

	struct Params
	{
		float referenceA4Hz = 440.0f; // 415..466 Hz
		float gateDb = -45.0f;        // -60..-12 dBFS
		bool muteOutput = false;      // Silent tuning mode
	};

	StereoTunerDsp() = default;

	void reset() noexcept
	{
		m_ring.fill(0.0f);
		m_window.fill(0.0f);
		m_diff.fill(0.0f);
		m_cmnd.fill(0.0f);
		m_writeIdx = 0;
		m_hopCounter = 0;
		m_smoothCents = 0.0f;
		m_detectedHz.store(0.0f, std::memory_order_relaxed);
		m_midiNote.store(-1, std::memory_order_relaxed);
		m_cents.store(0.0f, std::memory_order_relaxed);
		m_confidence.store(0.0f, std::memory_order_relaxed);
		m_levelDb.store(-120.0f, std::memory_order_relaxed);
		m_valid.store(false, std::memory_order_relaxed);
	}

	void processBlock(SampleFrame* buf, int frames, double sampleRate, const Params& p) noexcept
	{
		if (!buf || frames <= 0 || sampleRate <= 0.0) { return; }

		const float refA4 = std::clamp(p.referenceA4Hz, 415.0f, 466.0f);
		const float gateLin = std::pow(10.0f, std::clamp(p.gateDb, -60.0f, -12.0f) / 20.0f);

		float blockPeak = 0.0f;
		for (int i = 0; i < frames; ++i)
		{
			const float l = std::isfinite(buf[i][0]) ? buf[i][0] : 0.0f;
			const float r = std::isfinite(buf[i][1]) ? buf[i][1] : 0.0f;
			const float mono = 0.5f * (l + r);
			blockPeak = std::max(blockPeak, std::max(std::abs(l), std::abs(r)));

			m_ring[static_cast<size_t>(m_writeIdx)] = mono;
			m_writeIdx = (m_writeIdx + 1) & (kWindowSize - 1);
			++m_hopCounter;

			if (m_hopCounter >= kHopSize)
			{
				m_hopCounter = 0;
				analyzeWindow(sampleRate, refA4, gateLin);
			}

			if (p.muteOutput)
			{
				buf[i][0] = 0.0f;
				buf[i][1] = 0.0f;
			}
		}

		const float db = blockPeak > 1e-6f ? 20.0f * std::log10(blockPeak) : -120.0f;
		m_levelDb.store(db, std::memory_order_relaxed);
	}

	float detectedHz() const noexcept { return m_detectedHz.load(std::memory_order_relaxed); }
	int detectedMidiNote() const noexcept { return m_midiNote.load(std::memory_order_relaxed); }
	float centsOffset() const noexcept { return m_cents.load(std::memory_order_relaxed); }
	float confidence() const noexcept { return m_confidence.load(std::memory_order_relaxed); }
	float inputLevelDb() const noexcept { return m_levelDb.load(std::memory_order_relaxed); }
	bool hasValidPitch() const noexcept { return m_valid.load(std::memory_order_relaxed); }

private:
	void analyzeWindow(double sampleRate, float refA4, float gateLin) noexcept
	{
		// Copy chronological window from circular buffer & compute RMS
		double sumSq = 0.0;
		for (int i = 0; i < kWindowSize; ++i)
		{
			const float s = m_ring[static_cast<size_t>((m_writeIdx + i) & (kWindowSize - 1))];
			m_window[static_cast<size_t>(i)] = s;
			sumSq += static_cast<double>(s) * static_cast<double>(s);
		}
		const float rms = static_cast<float>(std::sqrt(sumSq / static_cast<double>(kWindowSize)));
		if (rms < gateLin)
		{
			m_valid.store(false, std::memory_order_relaxed);
			m_confidence.store(0.0f, std::memory_order_relaxed);
			return;
		}

		const int minLag = std::max(16, static_cast<int>(sampleRate / 1200.0));
		const int maxLag = std::min(kMaxLag - 1, static_cast<int>(sampleRate / 40.0));
		const int halfWin = kWindowSize / 2;

		m_diff[0] = 0.0f;
		m_cmnd[0] = 1.0f;
		double runningSum = 0.0;

		for (int tau = 1; tau <= maxLag; ++tau)
		{
			double d = 0.0;
			for (int j = 0; j < halfWin; ++j)
			{
				const float delta = m_window[static_cast<size_t>(j)] - m_window[static_cast<size_t>(j + tau)];
				d += static_cast<double>(delta) * static_cast<double>(delta);
			}
			m_diff[static_cast<size_t>(tau)] = static_cast<float>(d);
			runningSum += d;
			m_cmnd[static_cast<size_t>(tau)] = runningSum > 1e-12
				? static_cast<float>(d * static_cast<double>(tau) / runningSum)
				: 1.0f;
		}

		// YIN threshold dip search (strict first dip < 0.15, fallback global min < 0.25)
		int bestTau = -1;
		for (int tau = minLag; tau < maxLag; ++tau)
		{
			if (m_cmnd[static_cast<size_t>(tau)] < 0.15f)
			{
				while (tau + 1 < maxLag && m_cmnd[static_cast<size_t>(tau + 1)] < m_cmnd[static_cast<size_t>(tau)])
				{
					++tau;
				}
				bestTau = tau;
				break;
			}
		}

		if (bestTau < 0)
		{
			float minVal = 0.25f;
			for (int tau = minLag; tau < maxLag; ++tau)
			{
				if (m_cmnd[static_cast<size_t>(tau)] < minVal)
				{
					minVal = m_cmnd[static_cast<size_t>(tau)];
					bestTau = tau;
				}
			}
		}

		if (bestTau <= 0)
		{
			m_valid.store(false, std::memory_order_relaxed);
			m_confidence.store(0.0f, std::memory_order_relaxed);
			return;
		}

		// Parabolic interpolation around bestTau for sub-cent precision
		double betterTau = static_cast<double>(bestTau);
		if (bestTau > 1 && bestTau + 1 <= maxLag)
		{
			const double s0 = m_cmnd[static_cast<size_t>(bestTau - 1)];
			const double s1 = m_cmnd[static_cast<size_t>(bestTau)];
			const double s2 = m_cmnd[static_cast<size_t>(bestTau + 1)];
			const double denom = 2.0 * (s0 - 2.0 * s1 + s2);
			if (std::abs(denom) > 1e-12)
			{
				betterTau += std::clamp((s0 - s2) / denom, -0.5, 0.5);
			}
		}

		const float freqHz = static_cast<float>(sampleRate / std::max(1.0, betterTau));
		const double midiFloat = 69.0 + 12.0 * std::log2(static_cast<double>(freqHz) / static_cast<double>(refA4));
		const int midiNote = std::clamp(static_cast<int>(std::lround(midiFloat)), 0, 127);
		const float rawCents = static_cast<float>((midiFloat - static_cast<double>(midiNote)) * 100.0);
		const float conf = std::clamp(1.0f - m_cmnd[static_cast<size_t>(bestTau)], 0.0f, 1.0f);

		// Smooth cents only when staying on same note for rock-steady needle
		if (m_valid.load(std::memory_order_relaxed) && m_midiNote.load(std::memory_order_relaxed) == midiNote)
		{
			m_smoothCents = 0.65f * m_smoothCents + 0.35f * rawCents;
		}
		else
		{
			m_smoothCents = rawCents;
		}

		m_detectedHz.store(freqHz, std::memory_order_relaxed);
		m_midiNote.store(midiNote, std::memory_order_relaxed);
		m_cents.store(std::clamp(m_smoothCents, -50.0f, 50.0f), std::memory_order_relaxed);
		m_confidence.store(conf, std::memory_order_relaxed);
		m_valid.store(true, std::memory_order_relaxed);
	}

	std::array<float, kWindowSize> m_ring{};
	std::array<float, kWindowSize> m_window{};
	std::array<float, kMaxLag> m_diff{};
	std::array<float, kMaxLag> m_cmnd{};
	int m_writeIdx = 0;
	int m_hopCounter = 0;
	float m_smoothCents = 0.0f;

	std::atomic<float> m_detectedHz{0.0f};
	std::atomic<int> m_midiNote{-1};
	std::atomic<float> m_cents{0.0f};
	std::atomic<float> m_confidence{0.0f};
	std::atomic<float> m_levelDb{-120.0f};
	std::atomic<bool> m_valid{false};
};

} // namespace lmms

#endif // OPENLOOPS_TUNER_DSP_H
