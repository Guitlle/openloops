/*
 * ParametricEqBiquad.h - Exact RBJ stereo/M-S biquad DSP, Dynamic EQ detector, response math,
 *                        musical pitch helpers, and lock-free spectrum tap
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

#ifndef OPENLOOPS_PARAMETRIC_EQ_BIQUAD_H
#define OPENLOOPS_PARAMETRIC_EQ_BIQUAD_H

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <complex>
#include <cstdint>
#include <numbers>

#include "SampleFrame.h"

namespace lmms
{

enum class EqBandType : int
{
	Bell = 0,
	LowShelf = 1,
	HighShelf = 2,
	HighPass = 3,
	LowPass = 4,
	Notch = 5,
	BandPass = 6,
	TiltShelf = 7
};

constexpr int kEqBandTypeCount = 8;

enum class EqStereoMode : int
{
	Stereo = 0,
	Mid = 1,
	Side = 2,
	Left = 3,
	Right = 4
};

constexpr int kEqStereoModeCount = 5;

enum class EqDynamicSpeed : int
{
	Fast = 0,   // ~5 ms attack / 50 ms release
	Medium = 1, // ~15 ms attack / 120 ms release
	Slow = 2    // ~40 ms attack / 280 ms release
};

inline bool eqBandUsesGain(EqBandType type) noexcept
{
	return type == EqBandType::Bell
		|| type == EqBandType::LowShelf
		|| type == EqBandType::HighShelf
		|| type == EqBandType::TiltShelf;
}

inline int slopeIndexToStages(int slopeIdx) noexcept
{
	return std::clamp(slopeIdx + 1, 1, 4);
}

inline double freqToMidiNote(double freqHz) noexcept
{
	const double hz = std::clamp(freqHz, 8.0, 24000.0);
	return 69.0 + 12.0 * std::log2(hz / 440.0);
}

inline double midiNoteToFreq(double midiNote) noexcept
{
	return 440.0 * std::pow(2.0, (midiNote - 69.0) / 12.0);
}

inline double snapFreqToSemitone(double freqHz) noexcept
{
	const double snapped = midiNoteToFreq(std::round(freqToMidiNote(freqHz)));
	return std::clamp(snapped, 20.0, 20000.0);
}

struct BiquadCoeffs
{
	double b0 = 1.0;
	double b1 = 0.0;
	double b2 = 0.0;
	double a1 = 0.0;
	double a2 = 0.0;
};

/**
 * Compute normalized RBJ Audio EQ Cookbook biquad coefficients for a single 2nd-order section.
 */
inline BiquadCoeffs computeBiquadCoeffs(
	EqBandType type,
	double sampleRate,
	double freqHz,
	double gainDb,
	double q) noexcept
{
	const double sr = std::max(8000.0, sampleRate);
	const double fc = std::clamp(freqHz, 10.0, sr * 0.49);
	const double Q = std::clamp(q, 0.1, 18.0);
	const double dB = std::clamp(gainDb, -24.0, 24.0);

	const double w0 = 2.0 * std::numbers::pi * fc / sr;
	const double cosW0 = std::cos(w0);
	const double sinW0 = std::sin(w0);
	const double alpha = sinW0 / (2.0 * Q);
	const double A = std::pow(10.0, dB / 40.0);

	double b0 = 1.0, b1 = 0.0, b2 = 0.0;
	double a0 = 1.0, a1 = 0.0, a2 = 0.0;

	switch (type)
	{
	case EqBandType::Bell:
	case EqBandType::TiltShelf: // TiltShelf uses cascaded LowShelf + HighShelf via computeBandStages
		b0 = 1.0 + alpha * A;
		b1 = -2.0 * cosW0;
		b2 = 1.0 - alpha * A;
		a0 = 1.0 + alpha / A;
		a1 = -2.0 * cosW0;
		a2 = 1.0 - alpha / A;
		break;

	case EqBandType::LowShelf:
	{
		const double twoSqrtAAlpha = 2.0 * std::sqrt(A) * alpha;
		b0 = A * ((A + 1.0) - (A - 1.0) * cosW0 + twoSqrtAAlpha);
		b1 = 2.0 * A * ((A - 1.0) - (A + 1.0) * cosW0);
		b2 = A * ((A + 1.0) - (A - 1.0) * cosW0 - twoSqrtAAlpha);
		a0 = (A + 1.0) + (A - 1.0) * cosW0 + twoSqrtAAlpha;
		a1 = -2.0 * ((A - 1.0) + (A + 1.0) * cosW0);
		a2 = (A + 1.0) + (A - 1.0) * cosW0 - twoSqrtAAlpha;
		break;
	}

	case EqBandType::HighShelf:
	{
		const double twoSqrtAAlpha = 2.0 * std::sqrt(A) * alpha;
		b0 = A * ((A + 1.0) + (A - 1.0) * cosW0 + twoSqrtAAlpha);
		b1 = -2.0 * A * ((A - 1.0) + (A + 1.0) * cosW0);
		b2 = A * ((A + 1.0) + (A - 1.0) * cosW0 - twoSqrtAAlpha);
		a0 = (A + 1.0) - (A - 1.0) * cosW0 + twoSqrtAAlpha;
		a1 = 2.0 * ((A - 1.0) - (A + 1.0) * cosW0);
		a2 = (A + 1.0) - (A - 1.0) * cosW0 - twoSqrtAAlpha;
		break;
	}

	case EqBandType::HighPass:
		b0 = (1.0 + cosW0) * 0.5;
		b1 = -(1.0 + cosW0);
		b2 = (1.0 + cosW0) * 0.5;
		a0 = 1.0 + alpha;
		a1 = -2.0 * cosW0;
		a2 = 1.0 - alpha;
		break;

	case EqBandType::LowPass:
		b0 = (1.0 - cosW0) * 0.5;
		b1 = 1.0 - cosW0;
		b2 = (1.0 - cosW0) * 0.5;
		a0 = 1.0 + alpha;
		a1 = -2.0 * cosW0;
		a2 = 1.0 - alpha;
		break;

	case EqBandType::Notch:
		b0 = 1.0;
		b1 = -2.0 * cosW0;
		b2 = 1.0;
		a0 = 1.0 + alpha;
		a1 = -2.0 * cosW0;
		a2 = 1.0 - alpha;
		break;

	case EqBandType::BandPass:
		b0 = alpha;
		b1 = 0.0;
		b2 = -alpha;
		a0 = 1.0 + alpha;
		a1 = -2.0 * cosW0;
		a2 = 1.0 - alpha;
		break;
	}

	const double invA0 = (std::abs(a0) > 1e-18) ? (1.0 / a0) : 1.0;
	return {b0 * invA0, b1 * invA0, b2 * invA0, a1 * invA0, a2 * invA0};
}

/**
 * Compute per-stage biquad coefficients for 1..4 cascaded stages (12/24/36/48 dB/oct) or TiltShelf.
 */
struct BandStageSet
{
	std::array<BiquadCoeffs, 4> stages{};
	int count = 1;
};

inline BandStageSet computeBandStages(
	EqBandType type,
	double sampleRate,
	double freqHz,
	double gainDb,
	double q,
	int stages) noexcept
{
	BandStageSet out{};
	if (type == EqBandType::TiltShelf)
	{
		// Exact symmetrical Tilt Shelf: LowShelf(-gain/2) + HighShelf(+gain/2) around pivot freqHz
		const double tiltQ = std::clamp(q, 0.25, 1.5);
		const double halfGain = std::clamp(gainDb, -24.0, 24.0) * 0.5;
		out.count = 2;
		out.stages[0] = computeBiquadCoeffs(EqBandType::LowShelf, sampleRate, freqHz, -halfGain, tiltQ);
		out.stages[1] = computeBiquadCoeffs(EqBandType::HighShelf, sampleRate, freqHz, halfGain, tiltQ);
		return out;
	}

	const int count = std::clamp(stages, 1, 4);
	out.count = count;

	if (eqBandUsesGain(type))
	{
		const double stageGain = std::clamp(gainDb, -24.0, 24.0) / static_cast<double>(count);
		const BiquadCoeffs c = computeBiquadCoeffs(type, sampleRate, freqHz, stageGain, q);
		for (int s = 0; s < count; ++s)
		{
			out.stages[static_cast<size_t>(s)] = c;
		}
		return out;
	}

	// Cut / Notch / BandPass filters: stage 0 honors user Q, extra HP/LP stages use Butterworth Q=0.7071
	// so 36/48 dB/oct cuts stay steep and controlled without runaway resonance blowups.
	const bool isCut = (type == EqBandType::HighPass || type == EqBandType::LowPass);
	out.stages[0] = computeBiquadCoeffs(type, sampleRate, freqHz, 0.0, q);
	const BiquadCoeffs extra = isCut
		? computeBiquadCoeffs(type, sampleRate, freqHz, 0.0, 0.70710678)
		: out.stages[0];
	for (int s = 1; s < count; ++s)
	{
		out.stages[static_cast<size_t>(s)] = extra;
	}
	return out;
}

/**
 * Exact complex transfer-function magnitude |H(e^{j*w})| in dB for 1..4 identical biquad stages.
 */
inline double biquadMagnitudeDb(
	const BiquadCoeffs& c,
	double freqHz,
	double sampleRate,
	int stages = 1) noexcept
{
	const double sr = std::max(8000.0, sampleRate);
	const double w = 2.0 * std::numbers::pi * std::clamp(freqHz, 1.0, sr * 0.499) / sr;
	const double cosW = std::cos(w);
	const double sinW = std::sin(w);
	const double cos2W = 2.0 * cosW * cosW - 1.0;
	const double sin2W = 2.0 * sinW * cosW;

	const double numRe = c.b0 + c.b1 * cosW + c.b2 * cos2W;
	const double numIm = -c.b1 * sinW - c.b2 * sin2W;
	const double denRe = 1.0 + c.a1 * cosW + c.a2 * cos2W;
	const double denIm = -c.a1 * sinW - c.a2 * sin2W;

	const double numSq = numRe * numRe + numIm * numIm;
	const double denSq = std::max(1e-24, denRe * denRe + denIm * denIm);
	const double magSq = std::max(1e-24, numSq / denSq);
	return 10.0 * std::log10(magSq) * static_cast<double>(std::clamp(stages, 1, 4));
}

/**
 * Exact combined magnitude (dB) across a BandStageSet (handles TiltShelf and multi-stage slopes).
 */
inline double bandStagesMagnitudeDb(
	const BandStageSet& set,
	double freqHz,
	double sampleRate) noexcept
{
	double sumDb = 0.0;
	for (int s = 0; s < set.count; ++s)
	{
		sumDb += biquadMagnitudeDb(set.stages[static_cast<size_t>(s)], freqHz, sampleRate, 1);
	}
	return sumDb;
}

/**
 * Real-time safe stereo/Mid-Side/L-R biquad band (Transposed Direct Form II) supporting:
 * - 12 / 24 / 36 / 48 dB/oct (1..4 cascaded stages) and Tilt Shelf
 * - Per-band Stereo / Mid / Side / Left / Right routing
 * - Per-band Dynamic EQ with dedicated bandpass/shelf sidechain detector and soft-knee envelope
 * - Zero RT allocations, zero locks, denormal protection, atomic live dynamic gain telemetry
 */
class StereoBiquadBand
{
public:
	void reset() noexcept
	{
		for (auto& st : m_stages)
		{
			st.z1L = st.z2L = st.z1R = st.z2R = 0.0;
		}
		m_detZ1 = m_detZ2 = 0.0;
		m_env = 0.0;
		m_currentDynDb = 0.0;
		m_liveDynGainDb.store(0.0f, std::memory_order_relaxed);
	}

	void configure(
		bool enabled,
		EqBandType type,
		double sampleRate,
		double freqHz,
		double gainDb,
		double q,
		int stages,
		EqStereoMode stereoMode = EqStereoMode::Stereo,
		double dynRangeDb = 0.0,
		double dynThresholdDb = -18.0,
		EqDynamicSpeed dynSpeed = EqDynamicSpeed::Medium) noexcept
	{
		m_enabled = enabled;
		const int clampedStages = std::clamp(stages, 1, 4);
		const double clampedDynRange = eqBandUsesGain(type) ? std::clamp(dynRangeDb, -18.0, 18.0) : 0.0;
		const double clampedDynThresh = std::clamp(dynThresholdDb, -60.0, 0.0);

		const bool structuralChanged = (type != m_type)
			|| (clampedStages != m_stagesCount)
			|| (stereoMode != m_stereoMode)
			|| (std::abs(sampleRate - m_sampleRate) > 1e-6);

		const bool detChanged = structuralChanged
			|| (std::abs(freqHz - m_freqHz) > 1e-4)
			|| (std::abs(q - m_q) > 1e-4)
			|| (dynSpeed != m_dynSpeed);

		const bool filterChanged = structuralChanged
			|| (std::abs(freqHz - m_freqHz) > 1e-4)
			|| (std::abs(gainDb - m_gainDb) > 1e-4)
			|| (std::abs(q - m_q) > 1e-4);

		if (structuralChanged)
		{
			reset();
		}

		m_type = type;
		m_sampleRate = std::max(8000.0, sampleRate);
		m_freqHz = freqHz;
		m_gainDb = gainDb;
		m_q = q;
		m_stagesCount = clampedStages;
		m_stereoMode = stereoMode;
		m_dynRangeDb = clampedDynRange;
		m_dynThresholdDb = clampedDynThresh;
		m_dynSpeed = dynSpeed;

		if (std::abs(m_dynRangeDb) <= 1e-3)
		{
			m_currentDynDb = 0.0;
			m_env = 0.0;
			m_liveDynGainDb.store(0.0f, std::memory_order_relaxed);
		}

		if (detChanged)
		{
			updateDetectorSettings();
		}

		if (filterChanged || structuralChanged)
		{
			const double effGain = std::clamp(m_gainDb + m_currentDynDb, -24.0, 24.0);
			m_stageSet = computeBandStages(m_type, m_sampleRate, m_freqHz, effGain, m_q, m_stagesCount);
			m_lastAppliedEffGain = effGain;
		}
	}

	void processBlock(SampleFrame* buf, int frames) noexcept
	{
		if (!m_enabled || !buf || frames <= 0)
		{
			m_liveDynGainDb.store(0.0f, std::memory_order_relaxed);
			return;
		}

		const bool dynActive = eqBandUsesGain(m_type) && std::abs(m_dynRangeDb) > 1e-3;
		if (!dynActive)
		{
			processSubBlock(buf, frames);
			return;
		}

		// Dynamic EQ: process in small 32-sample sub-blocks so attack/release modulation is silky smooth
		constexpr int kSubBlock = 32;
		int offset = 0;
		while (offset < frames)
		{
			const int chunk = std::min(kSubBlock, frames - offset);
			SampleFrame* sub = buf + offset;

			// 1. Run sidechain detector on this band's routed channel(s)
			const double db0 = m_detCoeffs.b0;
			const double db1 = m_detCoeffs.b1;
			const double db2 = m_detCoeffs.b2;
			const double da1 = m_detCoeffs.a1;
			const double da2 = m_detCoeffs.a2;
			double z1 = m_detZ1;
			double z2 = m_detZ2;
			double env = m_env;

			for (int i = 0; i < chunk; ++i)
			{
				const double xL = static_cast<double>(sub[i][0]);
				const double xR = static_cast<double>(sub[i][1]);
				double detIn = 0.5 * (xL + xR);
				switch (m_stereoMode)
				{
				case EqStereoMode::Mid:
					detIn = 0.5 * (xL + xR);
					break;
				case EqStereoMode::Side:
					detIn = 0.5 * (xL - xR);
					break;
				case EqStereoMode::Left:
					detIn = xL;
					break;
				case EqStereoMode::Right:
					detIn = xR;
					break;
				case EqStereoMode::Stereo:
				default:
					detIn = 0.5 * (xL + xR);
					break;
				}

				const double detY = db0 * detIn + z1;
				z1 = db1 * detIn - da1 * detY + z2;
				z2 = db2 * detIn - da2 * detY;

				const double mag = std::abs(detY);
				const double coeff = (mag > env) ? m_envAtkCoeff : m_envRelCoeff;
				env = mag + coeff * (env - mag);
			}

			m_detZ1 = (std::abs(z1) < 1e-20) ? 0.0 : z1;
			m_detZ2 = (std::abs(z2) < 1e-20) ? 0.0 : z2;
			m_env = (env < 1e-12) ? 0.0 : env;

			// 2. Soft-knee gain computer (6 dB knee, full range reached at +12 dB above threshold)
			const double envDb = 20.0 * std::log10(std::max(1e-6, m_env));
			const double over = envDb - m_dynThresholdDb;
			constexpr double kKnee = 6.0;
			constexpr double kSpan = 12.0;
			double ratio = 0.0;
			if (over > -kKnee * 0.5)
			{
				if (over < kKnee * 0.5)
				{
					const double t = (over + kKnee * 0.5) / kKnee;
					const double effOver = 0.5 * kKnee * t * t;
					ratio = std::clamp(effOver / kSpan, 0.0, 1.0);
				}
				else
				{
					ratio = std::clamp(over / kSpan, 0.0, 1.0);
				}
			}

			m_currentDynDb = m_dynRangeDb * ratio;
			const double effGain = std::clamp(m_gainDb + m_currentDynDb, -24.0, 24.0);
			if (std::abs(effGain - m_lastAppliedEffGain) > 0.02)
			{
				m_stageSet = computeBandStages(m_type, m_sampleRate, m_freqHz, effGain, m_q, m_stagesCount);
				m_lastAppliedEffGain = effGain;
			}

			// 3. Apply dynamically modulated filter to this sub-block
			if (std::abs(effGain) > 1e-4)
			{
				processSubBlock(sub, chunk);
			}

			offset += chunk;
		}

		m_liveDynGainDb.store(static_cast<float>(m_currentDynDb), std::memory_order_relaxed);
	}

	const BiquadCoeffs& coeffs() const noexcept { return m_stageSet.stages[0]; }
	const BandStageSet& stageSet() const noexcept { return m_stageSet; }
	int stagesCount() const noexcept { return m_stageSet.count; }
	bool isEnabled() const noexcept { return m_enabled; }
	float liveDynamicGainDb() const noexcept { return m_liveDynGainDb.load(std::memory_order_relaxed); }

private:
	void updateDetectorSettings() noexcept
	{
		// Choose sidechain filter shape matching the EQ band type
		EqBandType detType = EqBandType::BandPass;
		double detQ = std::clamp(m_q, 0.5, 4.0);
		if (m_type == EqBandType::LowShelf)
		{
			detType = EqBandType::LowPass;
			detQ = 0.70710678;
		}
		else if (m_type == EqBandType::HighShelf || m_type == EqBandType::TiltShelf)
		{
			detType = EqBandType::HighPass;
			detQ = 0.70710678;
		}
		m_detCoeffs = computeBiquadCoeffs(detType, m_sampleRate, m_freqHz, 0.0, detQ);

		double atkSec = 0.015;
		double relSec = 0.120;
		switch (m_dynSpeed)
		{
		case EqDynamicSpeed::Fast:
			atkSec = 0.005;
			relSec = 0.050;
			break;
		case EqDynamicSpeed::Slow:
			atkSec = 0.040;
			relSec = 0.280;
			break;
		case EqDynamicSpeed::Medium:
		default:
			atkSec = 0.015;
			relSec = 0.120;
			break;
		}
		m_envAtkCoeff = std::exp(-1.0 / std::max(1.0, atkSec * m_sampleRate));
		m_envRelCoeff = std::exp(-1.0 / std::max(1.0, relSec * m_sampleRate));
	}

	void processSubBlock(SampleFrame* buf, int frames) noexcept
	{
		for (int s = 0; s < m_stageSet.count; ++s)
		{
			const BiquadCoeffs& c = m_stageSet.stages[static_cast<size_t>(s)];
			const double b0 = c.b0;
			const double b1 = c.b1;
			const double b2 = c.b2;
			const double a1 = c.a1;
			const double a2 = c.a2;

			StageState& st = m_stages[static_cast<size_t>(s)];
			double z1L = st.z1L, z2L = st.z2L;
			double z1R = st.z1R, z2R = st.z2R;

			switch (m_stereoMode)
			{
			case EqStereoMode::Stereo:
				for (int i = 0; i < frames; ++i)
				{
					const double xL = static_cast<double>(buf[i][0]);
					const double yL = b0 * xL + z1L;
					z1L = b1 * xL - a1 * yL + z2L;
					z2L = b2 * xL - a2 * yL;
					buf[i][0] = static_cast<float>(yL);

					const double xR = static_cast<double>(buf[i][1]);
					const double yR = b0 * xR + z1R;
					z1R = b1 * xR - a1 * yR + z2R;
					z2R = b2 * xR - a2 * yR;
					buf[i][1] = static_cast<float>(yR);
				}
				break;

			case EqStereoMode::Left:
				for (int i = 0; i < frames; ++i)
				{
					const double xL = static_cast<double>(buf[i][0]);
					const double yL = b0 * xL + z1L;
					z1L = b1 * xL - a1 * yL + z2L;
					z2L = b2 * xL - a2 * yL;
					buf[i][0] = static_cast<float>(yL);
				}
				break;

			case EqStereoMode::Right:
				for (int i = 0; i < frames; ++i)
				{
					const double xR = static_cast<double>(buf[i][1]);
					const double yR = b0 * xR + z1R;
					z1R = b1 * xR - a1 * yR + z2R;
					z2R = b2 * xR - a2 * yR;
					buf[i][1] = static_cast<float>(yR);
				}
				break;

			case EqStereoMode::Mid:
				for (int i = 0; i < frames; ++i)
				{
					const double xL = static_cast<double>(buf[i][0]);
					const double xR = static_cast<double>(buf[i][1]);
					const double mid = 0.5 * (xL + xR);
					const double side = 0.5 * (xL - xR);
					const double yM = b0 * mid + z1L;
					z1L = b1 * mid - a1 * yM + z2L;
					z2L = b2 * mid - a2 * yM;
					buf[i][0] = static_cast<float>(yM + side);
					buf[i][1] = static_cast<float>(yM - side);
				}
				break;

			case EqStereoMode::Side:
				for (int i = 0; i < frames; ++i)
				{
					const double xL = static_cast<double>(buf[i][0]);
					const double xR = static_cast<double>(buf[i][1]);
					const double mid = 0.5 * (xL + xR);
					const double side = 0.5 * (xL - xR);
					const double yS = b0 * side + z1R;
					z1R = b1 * side - a1 * yS + z2R;
					z2R = b2 * side - a2 * yS;
					buf[i][0] = static_cast<float>(mid + yS);
					buf[i][1] = static_cast<float>(mid - yS);
				}
				break;
			}

			// Flush denormals once per sub-block
			st.z1L = (std::abs(z1L) < 1e-20) ? 0.0 : z1L;
			st.z2L = (std::abs(z2L) < 1e-20) ? 0.0 : z2L;
			st.z1R = (std::abs(z1R) < 1e-20) ? 0.0 : z1R;
			st.z2R = (std::abs(z2R) < 1e-20) ? 0.0 : z2R;
		}
	}

	struct StageState
	{
		double z1L = 0.0, z2L = 0.0;
		double z1R = 0.0, z2R = 0.0;
	};

	bool m_enabled = false;
	EqBandType m_type = EqBandType::Bell;
	EqStereoMode m_stereoMode = EqStereoMode::Stereo;
	double m_sampleRate = 44100.0;
	double m_freqHz = 1000.0;
	double m_gainDb = 0.0;
	double m_q = 1.0;
	int m_stagesCount = 1;
	double m_dynRangeDb = 0.0;
	double m_dynThresholdDb = -18.0;
	EqDynamicSpeed m_dynSpeed = EqDynamicSpeed::Medium;
	double m_lastAppliedEffGain = 0.0;

	BandStageSet m_stageSet{};
	std::array<StageState, 4> m_stages{};

	// Sidechain dynamic detector state
	BiquadCoeffs m_detCoeffs{};
	double m_detZ1 = 0.0;
	double m_detZ2 = 0.0;
	double m_env = 0.0;
	double m_envAtkCoeff = 0.99;
	double m_envRelCoeff = 0.999;
	double m_currentDynDb = 0.0;
	std::atomic<float> m_liveDynGainDb{0.0f};
};

/**
 * Lock-free SPSC-style ring buffer for real-time audio spectrum tapping.
 * RT thread only writes mono samples and updates an atomic write cursor (0 allocations, 0 locks).
 * GUI thread snapshots the latest kFftSize samples and runs the FFT strictly off the audio thread.
 */
class LockFreeSpectrumTap
{
public:
	static constexpr uint32_t kRingSize = 2048;
	static constexpr uint32_t kRingMask = kRingSize - 1;
	static constexpr uint32_t kFftSize = 1024;
	static constexpr uint32_t kNumBins = kFftSize / 2;

	LockFreeSpectrumTap() noexcept
	{
		m_ring.fill(0.0f);
	}

	//! Called on RT audio thread: wait-free, allocation-free.
	void pushStereo(const SampleFrame* frames, int count) noexcept
	{
		if (!frames || count <= 0) { return; }
		uint32_t w = m_writePos.load(std::memory_order_relaxed);
		for (int i = 0; i < count; ++i)
		{
			m_ring[w & kRingMask] = 0.5f * (frames[i][0] + frames[i][1]);
			++w;
		}
		m_writePos.store(w, std::memory_order_release);
	}

	//! Called on GUI thread: snapshots latest kFftSize samples and computes Hann-windowed FFT magnitudes (dB).
	void computeMagnitudeDb(std::array<float, kNumBins>& outDb) const noexcept
	{
		const uint32_t w = m_writePos.load(std::memory_order_acquire);
		std::array<std::complex<double>, kFftSize> buf{};

		const double invNMinus1 = 1.0 / static_cast<double>(kFftSize - 1);
		for (uint32_t i = 0; i < kFftSize; ++i)
		{
			const uint32_t idx = (w - kFftSize + i) & kRingMask;
			const double hann = 0.5 * (1.0 - std::cos(2.0 * std::numbers::pi * static_cast<double>(i) * invNMinus1));
			buf[i] = std::complex<double>(static_cast<double>(m_ring[idx]) * hann, 0.0);
		}

		// In-place radix-2 Cooley-Tukey FFT
		for (uint32_t i = 1, j = 0; i < kFftSize; ++i)
		{
			uint32_t bit = kFftSize >> 1;
			for (; j & bit; bit >>= 1) { j ^= bit; }
			j ^= bit;
			if (i < j) { std::swap(buf[i], buf[j]); }
		}

		for (uint32_t len = 2; len <= kFftSize; len <<= 1)
		{
			const double ang = -2.0 * std::numbers::pi / static_cast<double>(len);
			const std::complex<double> wlen(std::cos(ang), std::sin(ang));
			for (uint32_t i = 0; i < kFftSize; i += len)
			{
				std::complex<double> cur(1.0, 0.0);
				const uint32_t half = len >> 1;
				for (uint32_t j = 0; j < half; ++j)
				{
					const auto u = buf[i + j];
					const auto v = buf[i + j + half] * cur;
					buf[i + j] = u + v;
					buf[i + j + half] = u - v;
					cur *= wlen;
				}
			}
		}

		// Normalize Hann window coherent gain (~0.5 * N/2) -> 4.0 / N
		const double scale = 4.0 / static_cast<double>(kFftSize);
		for (uint32_t k = 0; k < kNumBins; ++k)
		{
			const double mag = std::abs(buf[k]) * scale;
			const double db = 20.0 * std::log10(std::max(1e-6, mag));
			outDb[k] = static_cast<float>(std::clamp(db, -96.0, 12.0));
		}
	}

private:
	std::array<float, kRingSize> m_ring{};
	std::atomic<uint32_t> m_writePos{0};
};

} // namespace lmms

#endif // OPENLOOPS_PARAMETRIC_EQ_BIQUAD_H
