/*
 * DeEsserDsp.h - RT-safe Zero-Latency Split-Band / Wide-Band Vocal De-Esser DSP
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

#ifndef OPENLOOPS_DEESSER_DSP_H
#define OPENLOOPS_DEESSER_DSP_H

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <numbers>

#include "SampleFrame.h"

namespace lmms
{

enum class DeEsserMode : int
{
	SplitBand = 0,  // Attenuates only the targeted BP sibilant band (cleanest vocal sound)
	SplitHigh = 1,  // Attenuates all high-frequency air/sibilance above frequency (HP split)
	WideBand = 2    // Classic full-band gain reduction triggered by the sibilant sidechain
};

class StereoDeEsserDsp
{
public:
	struct Params
	{
		float frequencyHz = 6500.0f;  // 2000..12000 Hz
		float bandwidthQ = 2.0f;      // 0.7..6.0 (detector & split-band Q)
		float thresholdDb = -24.0f;   // -60..0 dBFS
		float maxRangeDb = 12.0f;     // 0..24 dB maximum attenuation
		float releaseMs = 45.0f;      // 10..250 ms
		DeEsserMode mode = DeEsserMode::SplitBand;
		bool listen = false;          // Solo the sibilance detection band for frequency sweeping
		float mix = 1.0f;             // 0..1
	};

	StereoDeEsserDsp() = default;

	void reset() noexcept
	{
		for (auto& st : m_svf)
		{
			st = SvfState{};
		}
		m_envDb = -120.0f;
		m_grDb = 0.0f;
		m_lastGrDb.store(0.0f, std::memory_order_relaxed);
		m_lastSibDb.store(-120.0f, std::memory_order_relaxed);
	}

	void processBlock(SampleFrame* buf, int frames, double sampleRate, const Params& p) noexcept
	{
		if (!buf || frames <= 0 || sampleRate <= 0.0) { return; }

		const float sr = static_cast<float>(sampleRate);
		const float maxFreq = std::min(12000.0f, sr * 0.44f);
		const float freq = std::clamp(p.frequencyHz, 2000.0f, maxFreq);
		const float q = std::clamp(p.bandwidthQ, 0.7f, 6.0f);
		const float threshDb = std::clamp(p.thresholdDb, -60.0f, 0.0f);
		const float maxRange = std::clamp(p.maxRangeDb, 0.0f, 24.0f);
		const float relSec = std::clamp(p.releaseMs, 10.0f, 250.0f) * 0.001f;
		const float mix = std::clamp(p.mix, 0.0f, 1.0f);

		// Cytomic ZDF SVF coefficients: v0 == hp + k*bp + lp (exact unity-gain reconstruction!)
		const float g = std::tan(std::numbers::pi_v<float> * freq / sr);
		const float k = 1.0f / q;
		const float a1 = 1.0f / (1.0f + g * (g + k));
		const float a2 = g * a1;
		const float a3 = g * a2;

		// Fast vocal sibilance detector (0.5 ms attack, user releaseMs)
		const float attCoeff = std::exp(-1.0f / std::max(1.0f, 0.0005f * sr));
		const float relCoeff = std::exp(-1.0f / std::max(1.0f, relSec * sr));
		const float grAttCoeff = std::exp(-1.0f / std::max(1.0f, 0.0006f * sr));
		const float grRelCoeff = std::exp(-1.0f / std::max(1.0f, relSec * sr));

		constexpr float kKneeDb = 3.0f;
		constexpr float kSlope = 0.85f; // ~6.7:1 effective de-essing compression ratio above threshold

		float blockMaxGr = 0.0f;
		float blockPeakSib = 0.0f;

		for (int i = 0; i < frames; ++i)
		{
			const float inL = std::isfinite(buf[i][0]) ? buf[i][0] : 0.0f;
			const float inR = std::isfinite(buf[i][1]) ? buf[i][1] : 0.0f;

			// Exact ZDF SVF decomposition: in == hp + (k * bp) + lp
			const auto [sibL, hpL] = runSvf(m_svf[0], inL, k, a1, a2, a3);
			const auto [sibR, hpR] = runSvf(m_svf[1], inR, k, a1, a2, a3);

			const float bandL = (p.mode == DeEsserMode::SplitHigh) ? hpL : sibL;
			const float bandR = (p.mode == DeEsserMode::SplitHigh) ? hpR : sibR;

			const float detPeak = std::max(std::abs(bandL), std::abs(bandR));
			blockPeakSib = std::max(blockPeakSib, detPeak);
			const float detDb = linToDb(detPeak);

			const float envCoeff = (detDb > m_envDb) ? attCoeff : relCoeff;
			m_envDb = detDb + envCoeff * (m_envDb - detDb);

			// Soft-knee gain reduction computation capped by maxRangeDb
			float targetGrDb = 0.0f;
			const float overDb = m_envDb - threshDb;
			if (overDb > -0.5f * kKneeDb && maxRange > 0.0f)
			{
				if (overDb >= 0.5f * kKneeDb)
				{
					targetGrDb = overDb * kSlope;
				}
				else
				{
					const float x = overDb + 0.5f * kKneeDb;
					targetGrDb = kSlope * (x * x) / (2.0f * kKneeDb);
				}
				targetGrDb = std::clamp(targetGrDb, 0.0f, maxRange);
			}

			const float grCoeff = (targetGrDb > m_grDb) ? grAttCoeff : grRelCoeff;
			m_grDb = targetGrDb + grCoeff * (m_grDb - targetGrDb);
			if (m_grDb < 1e-4f) { m_grDb = 0.0f; }

			blockMaxGr = std::max(blockMaxGr, m_grDb);

			if (p.listen)
			{
				buf[i][0] = bandL;
				buf[i][1] = bandR;
				continue;
			}

			const float gain = dbToLin(-m_grDb);
			float wetL = inL;
			float wetR = inR;

			if (p.mode == DeEsserMode::WideBand)
			{
				wetL = inL * gain;
				wetR = inR * gain;
			}
			else
			{
				// Bit-transparent split-band subtraction: when gain == 1.0, wet == in identically!
				const float cut = 1.0f - gain;
				wetL = inL - bandL * cut;
				wetR = inR - bandR * cut;
			}

			buf[i][0] = (1.0f - mix) * inL + mix * wetL;
			buf[i][1] = (1.0f - mix) * inR + mix * wetR;
		}

		m_lastGrDb.store(blockMaxGr, std::memory_order_relaxed);
		m_lastSibDb.store(linToDb(blockPeakSib), std::memory_order_relaxed);
	}

	float gainReductionDb() const noexcept { return m_lastGrDb.load(std::memory_order_relaxed); }
	float sibilanceLevelDb() const noexcept { return m_lastSibDb.load(std::memory_order_relaxed); }

private:
	struct SvfState
	{
		float ic1eq = 0.0f;
		float ic2eq = 0.0f;
	};

	struct SvfBandOut
	{
		float bandPassNormalized; // k * v1 (unity peak at center frequency, sums cleanly with hp + lp == v0)
		float highPass;           // v0 - k*v1 - v2
	};

	static SvfBandOut runSvf(SvfState& st, float v0, float k, float a1, float a2, float a3) noexcept
	{
		const float v3 = v0 - st.ic2eq;
		const float v1 = a1 * st.ic1eq + a2 * v3;
		const float v2 = st.ic2eq + a2 * st.ic1eq + a3 * v3;
		st.ic1eq = 2.0f * v1 - st.ic1eq;
		st.ic2eq = 2.0f * v2 - st.ic2eq;
		if (std::abs(st.ic1eq) < 1e-18f) { st.ic1eq = 0.0f; }
		if (std::abs(st.ic2eq) < 1e-18f) { st.ic2eq = 0.0f; }

		const float bpNorm = k * v1;
		const float hp = v0 - bpNorm - v2;
		return {bpNorm, hp};
	}

	static float dbToLin(float db) noexcept { return std::pow(10.0f, db / 20.0f); }
	static float linToDb(float amp) noexcept { return amp > 1e-6f ? 20.0f * std::log10(amp) : -120.0f; }

	std::array<SvfState, 2> m_svf{};
	float m_envDb = -120.0f;
	float m_grDb = 0.0f;
	std::atomic<float> m_lastGrDb{0.0f};
	std::atomic<float> m_lastSibDb{-120.0f};
};

} // namespace lmms

#endif // OPENLOOPS_DEESSER_DSP_H
