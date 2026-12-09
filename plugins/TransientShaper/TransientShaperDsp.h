/*
 * TransientShaperDsp.h - RT-safe Dual-Envelope Transient Processor DSP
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

#ifndef OPENLOOPS_TRANSIENT_SHAPER_DSP_H
#define OPENLOOPS_TRANSIENT_SHAPER_DSP_H

#include <algorithm>
#include <atomic>
#include <cmath>

#include "SampleFrame.h"

namespace lmms
{

class StereoTransientShaperDsp
{
public:
	struct Params
	{
		float attackPct = 0.0f;       // -100..+100% (punch or soften attacks)
		float sustainPct = 0.0f;      // -100..+100% (tighten or boost tail/body)
		float speedMs = 12.0f;        // 2..40 ms (attack transient window)
		float releaseMs = 160.0f;     // 30..500 ms (sustain release window)
		float outputGainDb = 0.0f;    // -12..+12 dB
		bool softClip = true;         // Protect output peaks when boosting transients
		float mix = 1.0f;             // 0..1
	};

	StereoTransientShaperDsp() = default;

	void reset() noexcept
	{
		m_fastEnv = 0.0f;
		m_slowEnv = 0.0f;
		m_tailEnv = 0.0f;
		m_smoothGainDb = 0.0f;
		m_lastGainDb.store(0.0f, std::memory_order_relaxed);
	}

	void processBlock(SampleFrame* buf, int frames, double sampleRate, const Params& p) noexcept
	{
		if (!buf || frames <= 0 || sampleRate <= 0.0) { return; }

		const float sr = static_cast<float>(sampleRate);
		const float attNorm = std::clamp(p.attackPct, -100.0f, 100.0f) * 0.01f;
		const float susNorm = std::clamp(p.sustainPct, -100.0f, 100.0f) * 0.01f;
		const float speedSec = std::clamp(p.speedMs, 2.0f, 40.0f) * 0.001f;
		const float relSec = std::clamp(p.releaseMs, 30.0f, 500.0f) * 0.001f;
		const float outLin = dbToLin(std::clamp(p.outputGainDb, -12.0f, 12.0f));
		const float mix = std::clamp(p.mix, 0.0f, 1.0f);

		// Fast envelope: 0.4 ms attack, speedMs release
		const float fastAtt = std::exp(-1.0f / std::max(1.0f, 0.0004f * sr));
		const float fastRel = std::exp(-1.0f / std::max(1.0f, speedSec * sr));

		// Slow reference envelope: speedMs*1.6 attack, releaseMs release
		const float slowAtt = std::exp(-1.0f / std::max(1.0f, speedSec * 1.6f * sr));
		const float slowRel = std::exp(-1.0f / std::max(1.0f, relSec * sr));

		// Sustain tail envelope: tracks decaying body
		const float tailAtt = std::exp(-1.0f / std::max(1.0f, speedSec * 2.5f * sr));
		const float tailRel = std::exp(-1.0f / std::max(1.0f, relSec * 2.2f * sr));

		// Smooth gain modulation (1.5 ms) to avoid zipper/click distortion
		const float gainSmooth = std::exp(-1.0f / std::max(1.0f, 0.0015f * sr));

		float peakGainDb = 0.0f;

		for (int i = 0; i < frames; ++i)
		{
			const float inL = std::isfinite(buf[i][0]) ? buf[i][0] : 0.0f;
			const float inR = std::isfinite(buf[i][1]) ? buf[i][1] : 0.0f;
			const float det = std::max(std::abs(inL), std::abs(inR));

			m_fastEnv = det + ((det > m_fastEnv) ? fastAtt : fastRel) * (m_fastEnv - det);
			m_slowEnv = det + ((det > m_slowEnv) ? slowAtt : slowRel) * (m_slowEnv - det);
			m_tailEnv = det + ((det > m_tailEnv) ? tailAtt : tailRel) * (m_tailEnv - det);

			if (m_fastEnv < 1e-12f) { m_fastEnv = 0.0f; }
			if (m_slowEnv < 1e-12f) { m_slowEnv = 0.0f; }
			if (m_tailEnv < 1e-12f) { m_tailEnv = 0.0f; }

			float targetDb = 0.0f;
			if (m_fastEnv > 1e-4f || m_slowEnv > 1e-4f)
			{
				const float fastDb = linToDb(std::max(m_fastEnv, 1e-5f));
				const float slowDb = linToDb(std::max(m_slowEnv, 1e-5f));
				const float tailDb = linToDb(std::max(m_tailEnv, 1e-5f));

				// Transient excess: positive when fast peak rises ahead of slow envelope
				const float transDiff = std::clamp(fastDb - slowDb, 0.0f, 15.0f);
				const float attackGainDb = attNorm * transDiff * 1.1f;

				// Sustain weight: active during body/decay when not on an attack spike
				const float sustainActivity = std::clamp(1.0f - (transDiff / 4.5f), 0.0f, 1.0f);
				const float bodyWeight = std::clamp((tailDb + 60.0f) / 30.0f, 0.0f, 1.0f);
				const float sustainGainDb = susNorm * 14.0f * sustainActivity * bodyWeight;

				targetDb = std::clamp(attackGainDb + sustainGainDb, -24.0f, 18.0f);
			}

			m_smoothGainDb = targetDb + gainSmooth * (m_smoothGainDb - targetDb);
			if (std::abs(m_smoothGainDb) > std::abs(peakGainDb))
			{
				peakGainDb = m_smoothGainDb;
			}

			const float modLin = dbToLin(m_smoothGainDb) * outLin;
			float wetL = inL * modLin;
			float wetR = inR * modLin;

			if (p.softClip)
			{
				wetL = softClipSample(wetL);
				wetR = softClipSample(wetR);
			}

			buf[i][0] = (1.0f - mix) * inL + mix * wetL;
			buf[i][1] = (1.0f - mix) * inR + mix * wetR;
		}

		m_lastGainDb.store(peakGainDb, std::memory_order_relaxed);
	}

	float lastGainDb() const noexcept { return m_lastGainDb.load(std::memory_order_relaxed); }

private:
	static float dbToLin(float db) noexcept { return std::pow(10.0f, db / 20.0f); }
	static float linToDb(float amp) noexcept { return amp > 1e-6f ? 20.0f * std::log10(amp) : -120.0f; }

	static float softClipSample(float x) noexcept
	{
		// Transparent below 0.85, smooth tanh knee approaching 1.0
		const float ax = std::abs(x);
		if (ax <= 0.85f) { return x; }
		const float sign = x >= 0.0f ? 1.0f : -1.0f;
		return sign * (0.85f + 0.15f * std::tanh((ax - 0.85f) / 0.15f));
	}

	float m_fastEnv = 0.0f;
	float m_slowEnv = 0.0f;
	float m_tailEnv = 0.0f;
	float m_smoothGainDb = 0.0f;
	std::atomic<float> m_lastGainDb{0.0f};
};

} // namespace lmms

#endif // OPENLOOPS_TRANSIENT_SHAPER_DSP_H
