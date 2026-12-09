/*
 * NoiseGateDsp.h - RT-safe Noise Gate & Downward Expander DSP (with External Sidechain)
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

#ifndef OPENLOOPS_NOISE_GATE_DSP_H
#define OPENLOOPS_NOISE_GATE_DSP_H

#include <algorithm>
#include <atomic>
#include <cmath>
#include <numbers>

#include "SampleFrame.h"

namespace lmms
{

enum class GateState : int
{
	Closed = 0,
	Hold = 1,
	Open = 2
};

class StereoNoiseGateDsp
{
public:
	struct Params
	{
		float thresholdDb = -36.0f;  // -80..0 dBFS (open threshold)
		float hysteresisDb = 4.0f;   // 0..12 dB (close threshold = threshold - hysteresis)
		float floorDb = -60.0f;      // -80..0 dB (maximum attenuation / range)
		float ratio = 20.0f;         // 1.0..20.0 (>= 18.0 acts as hard gate)
		float attackMs = 1.0f;       // 0.1..50 ms
		float holdMs = 40.0f;        // 0..500 ms
		float releaseMs = 120.0f;    // 10..1000 ms
		float scHpfHz = 80.0f;       // 20..500 Hz (<= 22 Hz bypassed)
		float mix = 1.0f;            // 0..1
	};

	StereoNoiseGateDsp() = default;

	void reset() noexcept
	{
		m_gain = 1.0f;
		m_holdRemaining = 0;
		m_isOpen = false;
		m_scPrevInL = m_scPrevInR = 0.0f;
		m_scPrevOutL = m_scPrevOutR = 0.0f;
		m_grDb.store(0.0f, std::memory_order_relaxed);
		m_state.store(static_cast<int>(GateState::Closed), std::memory_order_relaxed);
	}

	void processBlock(
		SampleFrame* buf,
		const SampleFrame* sidechain,
		int frames,
		double sampleRate,
		const Params& p) noexcept
	{
		if (!buf || frames <= 0 || sampleRate <= 0.0) { return; }

		const float sr = static_cast<float>(sampleRate);
		const float openDb = std::clamp(p.thresholdDb, -80.0f, 0.0f);
		const float hystDb = std::clamp(p.hysteresisDb, 0.0f, 12.0f);
		const float closeDb = openDb - hystDb;
		const float floorDb = std::clamp(p.floorDb, -80.0f, 0.0f);
		const float floorLin = dbToLin(floorDb);
		const float ratio = std::clamp(p.ratio, 1.0f, 20.0f);
		const bool hardGate = ratio >= 18.0f;
		const float mix = std::clamp(p.mix, 0.0f, 1.0f);

		const float attSec = std::clamp(p.attackMs, 0.1f, 50.0f) * 0.001f;
		const float relSec = std::clamp(p.releaseMs, 10.0f, 1000.0f) * 0.001f;
		const float attCoeff = std::exp(-1.0f / std::max(1.0f, attSec * sr));
		const float relCoeff = std::exp(-1.0f / std::max(1.0f, relSec * sr));
		const int holdSamples = static_cast<int>(std::lround(std::clamp(p.holdMs, 0.0f, 500.0f) * 0.001f * sr));

		const bool useHpf = p.scHpfHz > 22.0f;
		const float hpfFc = std::clamp(p.scHpfHz, 20.0f, 500.0f);
		const float rc = 1.0f / (2.0f * std::numbers::pi_v<float> * hpfFc);
		const float dt = 1.0f / sr;
		const float hpfAlpha = rc / (rc + dt);

		float maxGrDb = 0.0f;
		GateState lastState = GateState::Closed;

		for (int i = 0; i < frames; ++i)
		{
			const float inL = std::isfinite(buf[i][0]) ? buf[i][0] : 0.0f;
			const float inR = std::isfinite(buf[i][1]) ? buf[i][1] : 0.0f;

			float detL = sidechain ? (std::isfinite(sidechain[i][0]) ? sidechain[i][0] : 0.0f) : inL;
			float detR = sidechain ? (std::isfinite(sidechain[i][1]) ? sidechain[i][1] : 0.0f) : inR;

			if (useHpf)
			{
				const float yL = hpfAlpha * (m_scPrevOutL + detL - m_scPrevInL);
				const float yR = hpfAlpha * (m_scPrevOutR + detR - m_scPrevInR);
				m_scPrevInL = detL;
				m_scPrevInR = detR;
				m_scPrevOutL = std::abs(yL) > 1e-18f ? yL : 0.0f;
				m_scPrevOutR = std::abs(yR) > 1e-18f ? yR : 0.0f;
				detL = m_scPrevOutL;
				detR = m_scPrevOutR;
			}

			const float peak = std::max(std::abs(detL), std::abs(detR));
			const float levelDb = linToDb(peak);

			if (levelDb >= openDb)
			{
				m_isOpen = true;
				m_holdRemaining = holdSamples;
				lastState = GateState::Open;
			}
			else if (m_isOpen)
			{
				if (levelDb >= closeDb)
				{
					m_holdRemaining = holdSamples;
					lastState = GateState::Open;
				}
				else if (m_holdRemaining > 0)
				{
					--m_holdRemaining;
					lastState = GateState::Hold;
				}
				else
				{
					m_isOpen = false;
					lastState = GateState::Closed;
				}
			}
			else
			{
				lastState = GateState::Closed;
			}

			float targetGain = 1.0f;
			if (!m_isOpen)
			{
				if (hardGate)
				{
					targetGain = floorLin;
				}
				else
				{
					const float underDb = std::max(0.0f, closeDb - levelDb);
					const float attenDb = std::min(-floorDb, underDb * (ratio - 1.0f));
					targetGain = dbToLin(-attenDb);
				}
			}

			const float coeff = (targetGain > m_gain) ? attCoeff : relCoeff;
			m_gain = targetGain + coeff * (m_gain - targetGain);
			if (m_gain < 1e-6f) { m_gain = 0.0f; }

			const float effGain = (1.0f - mix) + mix * m_gain;
			buf[i][0] = inL * effGain;
			buf[i][1] = inR * effGain;

			const float gr = std::max(0.0f, -linToDb(std::max(effGain, 1e-6f)));
			if (gr > maxGrDb) { maxGrDb = gr; }
		}

		m_grDb.store(maxGrDb, std::memory_order_relaxed);
		m_state.store(static_cast<int>(lastState), std::memory_order_relaxed);
	}

	float gainReductionDb() const noexcept { return m_grDb.load(std::memory_order_relaxed); }
	GateState gateState() const noexcept { return static_cast<GateState>(m_state.load(std::memory_order_relaxed)); }

private:
	static float dbToLin(float db) noexcept { return std::pow(10.0f, db / 20.0f); }
	static float linToDb(float amp) noexcept { return amp > 1e-6f ? 20.0f * std::log10(amp) : -120.0f; }

	float m_gain = 1.0f;
	int m_holdRemaining = 0;
	bool m_isOpen = false;
	float m_scPrevInL = 0.0f;
	float m_scPrevInR = 0.0f;
	float m_scPrevOutL = 0.0f;
	float m_scPrevOutR = 0.0f;

	std::atomic<float> m_grDb{0.0f};
	std::atomic<int> m_state{static_cast<int>(GateState::Closed)};
};

} // namespace lmms

#endif // OPENLOOPS_NOISE_GATE_DSP_H
