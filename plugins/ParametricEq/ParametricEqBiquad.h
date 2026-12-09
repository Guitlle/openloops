/*
 * ParametricEqBiquad.h - Exact RBJ stereo biquad DSP, response math, and lock-free spectrum tap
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
	BandPass = 6
};

inline bool eqBandUsesGain(EqBandType type) noexcept
{
	return type == EqBandType::Bell
		|| type == EqBandType::LowShelf
		|| type == EqBandType::HighShelf;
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
 * Compute normalized RBJ Audio EQ Cookbook biquad coefficients.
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
 * Exact complex transfer-function magnitude |H(e^{j*w})| in dB for 1 or 2 cascaded biquad stages.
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
	return 10.0 * std::log10(magSq) * static_cast<double>(std::clamp(stages, 1, 2));
}

/**
 * Real-time safe stereo biquad band (Transposed Direct Form II) supporting 12 or 24 dB/oct
 * (1 or 2 cascaded stages) with denormal protection and smooth per-block parameter updates.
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
	}

	void configure(
		bool enabled,
		EqBandType type,
		double sampleRate,
		double freqHz,
		double gainDb,
		double q,
		int stages) noexcept
	{
		m_enabled = enabled;
		const int clampedStages = std::clamp(stages, 1, 2);
		const bool paramsChanged = (type != m_type)
			|| (std::abs(sampleRate - m_sampleRate) > 1e-6)
			|| (std::abs(freqHz - m_freqHz) > 1e-4)
			|| (std::abs(gainDb - m_gainDb) > 1e-4)
			|| (std::abs(q - m_q) > 1e-4)
			|| (clampedStages != m_stagesCount);

		if (paramsChanged)
		{
			if (type != m_type || clampedStages != m_stagesCount || std::abs(sampleRate - m_sampleRate) > 1e-6)
			{
				reset();
			}
			m_type = type;
			m_sampleRate = sampleRate;
			m_freqHz = freqHz;
			m_gainDb = gainDb;
			m_q = q;
			m_stagesCount = clampedStages;
			// Split gain evenly across stages for 24 dB/oct shelf/bell, keep full slope for cuts.
			const double stageGain = (clampedStages == 2 && eqBandUsesGain(type)) ? (gainDb * 0.5) : gainDb;
			m_coeffs = computeBiquadCoeffs(type, sampleRate, freqHz, stageGain, q);
		}
	}

	void processBlock(SampleFrame* buf, int frames) noexcept
	{
		if (!m_enabled || frames <= 0) { return; }

		const double b0 = m_coeffs.b0;
		const double b1 = m_coeffs.b1;
		const double b2 = m_coeffs.b2;
		const double a1 = m_coeffs.a1;
		const double a2 = m_coeffs.a2;

		for (int s = 0; s < m_stagesCount; ++s)
		{
			StageState& st = m_stages[static_cast<size_t>(s)];
			double z1L = st.z1L, z2L = st.z2L;
			double z1R = st.z1R, z2R = st.z2R;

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

			// Flush denormals once per block
			st.z1L = (std::abs(z1L) < 1e-20) ? 0.0 : z1L;
			st.z2L = (std::abs(z2L) < 1e-20) ? 0.0 : z2L;
			st.z1R = (std::abs(z1R) < 1e-20) ? 0.0 : z1R;
			st.z2R = (std::abs(z2R) < 1e-20) ? 0.0 : z2R;
		}
	}

	const BiquadCoeffs& coeffs() const noexcept { return m_coeffs; }
	int stagesCount() const noexcept { return m_stagesCount; }
	bool isEnabled() const noexcept { return m_enabled; }

private:
	struct StageState
	{
		double z1L = 0.0, z2L = 0.0;
		double z1R = 0.0, z2R = 0.0;
	};

	bool m_enabled = false;
	EqBandType m_type = EqBandType::Bell;
	double m_sampleRate = 0.0;
	double m_freqHz = 1000.0;
	double m_gainDb = 0.0;
	double m_q = 1.0;
	int m_stagesCount = 1;
	BiquadCoeffs m_coeffs{};
	std::array<StageState, 2> m_stages{};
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
