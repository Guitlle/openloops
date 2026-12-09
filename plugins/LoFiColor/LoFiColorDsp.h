/*
 * LoFiColorDsp.h - RT-safe Retro Texture / Lo-Fi Multi-FX DSP (RC-20 / Vinyl / VHS / Bitcrush)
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

#ifndef OPENLOOPS_LOFI_COLOR_DSP_H
#define OPENLOOPS_LOFI_COLOR_DSP_H

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <numbers>

#include "SampleFrame.h"

namespace lmms
{

enum class LoFiPreset : int
{
	VinylDusty = 0,
	VhsCassette = 1,
	Retro8Bit = 2,
	LoFiKeys = 3,
	RadioPhone = 4
};

struct LoFiColorParams
{
	// 1. Wobble (Tape Wow + Flutter)
	float wobbleAmount = 0.25f;   // 0..1
	float wobbleRateHz = 1.4f;    // 0.2..8.0 Hz
	float flutterAmount = 0.20f;  // 0..1 fast tape flutter

	// 2. Noise (Vinyl crackle + tape hiss)
	float noiseAmount = 0.18f;    // 0..1
	bool noiseFollow = true;      // Gate/follow input signal envelope so noise ducks in silence

	// 3. Digital Crush (Bit depth + Sample rate decimation)
	float bitDepth = 16.0f;       // 2..16 bits (16 = bypass quantization)
	float downsample = 1.0f;      // 1..32x sample-rate reduction (1 = off)

	// 4. Analog Drive / Saturation
	float drive = 0.20f;          // 0..1 warm asymmetric tube/tape drive

	// 5. Tone / Filter + Short Stereo Space
	float hpFreqHz = 40.0f;       // 20..2000 Hz
	float lpFreqHz = 14000.0f;    // 800..20000 Hz
	float space = 0.15f;          // 0..1 short vintage stereo slap/room ambience

	// Global
	float mix = 1.0f;             // 0..1 dry/wet
	float outputGainDb = 0.0f;    // -18..+12 dB
};

inline LoFiColorParams loFiPresetParams(LoFiPreset preset) noexcept
{
	LoFiColorParams p;
	switch (preset)
	{
	case LoFiPreset::VinylDusty:
		p.wobbleAmount = 0.28f; p.wobbleRateHz = 1.1f; p.flutterAmount = 0.15f;
		p.noiseAmount = 0.30f; p.noiseFollow = true;
		p.bitDepth = 16.0f; p.downsample = 1.0f;
		p.drive = 0.25f; p.hpFreqHz = 65.0f; p.lpFreqHz = 10500.0f; p.space = 0.18f;
		break;
	case LoFiPreset::VhsCassette:
		p.wobbleAmount = 0.55f; p.wobbleRateHz = 0.85f; p.flutterAmount = 0.45f;
		p.noiseAmount = 0.24f; p.noiseFollow = true;
		p.bitDepth = 12.0f; p.downsample = 1.5f;
		p.drive = 0.42f; p.hpFreqHz = 95.0f; p.lpFreqHz = 6800.0f; p.space = 0.25f;
		break;
	case LoFiPreset::Retro8Bit:
		p.wobbleAmount = 0.0f; p.wobbleRateHz = 1.0f; p.flutterAmount = 0.0f;
		p.noiseAmount = 0.04f; p.noiseFollow = true;
		p.bitDepth = 6.0f; p.downsample = 6.0f;
		p.drive = 0.15f; p.hpFreqHz = 50.0f; p.lpFreqHz = 11000.0f; p.space = 0.05f;
		break;
	case LoFiPreset::LoFiKeys:
		p.wobbleAmount = 0.38f; p.wobbleRateHz = 1.6f; p.flutterAmount = 0.22f;
		p.noiseAmount = 0.15f; p.noiseFollow = true;
		p.bitDepth = 11.0f; p.downsample = 2.0f;
		p.drive = 0.30f; p.hpFreqHz = 120.0f; p.lpFreqHz = 5200.0f; p.space = 0.35f;
		break;
	case LoFiPreset::RadioPhone:
		p.wobbleAmount = 0.10f; p.wobbleRateHz = 2.0f; p.flutterAmount = 0.12f;
		p.noiseAmount = 0.20f; p.noiseFollow = true;
		p.bitDepth = 9.0f; p.downsample = 3.0f;
		p.drive = 0.55f; p.hpFreqHz = 420.0f; p.lpFreqHz = 3100.0f; p.space = 0.0f;
		break;
	}
	return p;
}

//! Lightweight 2nd-order Butterworth HP/LP stereo biquad filter.
class LoFiBiquad
{
public:
	void configure(bool highPass, double freqHz, double sampleRate) noexcept
	{
		const double sr = std::max(8000.0, sampleRate);
		const double fc = std::clamp(freqHz, 20.0, sr * 0.45);
		if (highPass == m_hp && std::abs(fc - m_fc) < 0.5 && std::abs(sr - m_sr) < 1.0)
		{
			return;
		}
		m_hp = highPass;
		m_fc = fc;
		m_sr = sr;

		const double w0 = 2.0 * std::numbers::pi * fc / sr;
		const double c = std::cos(w0);
		const double alpha = std::sin(w0) / std::numbers::sqrt2;
		const double a0 = 1.0 + alpha;
		if (highPass)
		{
			m_b0 = ((1.0 + c) * 0.5) / a0;
			m_b1 = -(1.0 + c) / a0;
			m_b2 = ((1.0 + c) * 0.5) / a0;
		}
		else
		{
			m_b0 = ((1.0 - c) * 0.5) / a0;
			m_b1 = (1.0 - c) / a0;
			m_b2 = ((1.0 - c) * 0.5) / a0;
		}
		m_a1 = (-2.0 * c) / a0;
		m_a2 = (1.0 - alpha) / a0;
	}

	void reset() noexcept { m_z1.fill(0.0); m_z2.fill(0.0); }

	void process(float& l, float& r) noexcept
	{
		float* ptrs[2] = {&l, &r};
		for (int ch = 0; ch < 2; ++ch)
		{
			const double x = static_cast<double>(*ptrs[ch]);
			const double y = m_b0 * x + m_z1[static_cast<size_t>(ch)];
			m_z1[static_cast<size_t>(ch)] = m_b1 * x - m_a1 * y + m_z2[static_cast<size_t>(ch)];
			m_z2[static_cast<size_t>(ch)] = m_b2 * x - m_a2 * y;
			*ptrs[ch] = static_cast<float>(y);
		}
	}

private:
	bool m_hp = false;
	double m_fc = -1.0;
	double m_sr = -1.0;
	double m_b0 = 1.0, m_b1 = 0.0, m_b2 = 0.0, m_a1 = 0.0, m_a2 = 0.0;
	std::array<double, 2> m_z1{0.0, 0.0};
	std::array<double, 2> m_z2{0.0, 0.0};
};

class LoFiColorDsp
{
public:
	static constexpr int kWobbleBufSize = 4096; // ~85 ms @ 48 kHz
	static constexpr int kWobbleMask = kWobbleBufSize - 1;
	static constexpr int kSpaceBufSize = 8192;  // ~170 ms @ 48 kHz
	static constexpr int kSpaceMask = kSpaceBufSize - 1;

	LoFiColorDsp() { reset(); }

	void reset() noexcept
	{
		m_wobbleL.fill(0.0f);
		m_wobbleR.fill(0.0f);
		m_wobbleWrite = 0;
		m_spaceL.fill(0.0f);
		m_spaceR.fill(0.0f);
		m_spaceWrite = 0;
		m_wowPhase = 0.0f;
		m_flutterPhase = 0.0f;
		m_holdCount = 0.0f;
		m_holdL = m_holdR = 0.0f;
		m_envFollow = 0.0f;
		m_hissLpL = m_hissLpR = 0.0f;
		m_crackleEnvL = m_crackleEnvR = 0.0f;
		m_dcX.fill(0.0f);
		m_dcY.fill(0.0f);
		m_hp.reset();
		m_lp.reset();
		m_rng = 0x9E3779B9u;
		m_visWobble.store(0.0f, std::memory_order_relaxed);
		m_visNoise.store(0.0f, std::memory_order_relaxed);
	}

	void processBlock(SampleFrame* buf, int frames, float sampleRate, const LoFiColorParams& p) noexcept
	{
		if (!buf || frames <= 0) { return; }

		const float sr = std::max(8000.0f, sampleRate);
		const bool useHp = p.hpFreqHz > 22.0f;
		const bool useLp = p.lpFreqHz < 19500.0f;
		if (useHp) { m_hp.configure(true, p.hpFreqHz, sr); }
		if (useLp) { m_lp.configure(false, p.lpFreqHz, sr); }

		const float wobble = std::clamp(p.wobbleAmount, 0.0f, 1.0f);
		const float flutter = std::clamp(p.flutterAmount, 0.0f, 1.0f);
		const float wowInc = std::clamp(p.wobbleRateHz, 0.2f, 8.0f) / sr;
		const float flutterInc = 11.7f / sr; // ~11.7 Hz tape capstan flutter

		const float noiseAmt = std::clamp(p.noiseAmount, 0.0f, 1.0f);
		const float envAtk = 1.0f - std::exp(-1.0f / (0.008f * sr));
		const float envRel = 1.0f - std::exp(-1.0f / (0.180f * sr));
		const float hissAlpha = 1.0f - std::exp(-2.0f * std::numbers::pi_v<float> * 5500.0f / sr);
		const float crackleDecay = std::exp(-1.0f / (0.0012f * sr));

		const float bits = std::clamp(p.bitDepth, 2.0f, 16.0f);
		const bool useBitCrush = bits < 15.9f;
		const float quantLevels = std::pow(2.0f, bits - 1.0f);
		const float dsFactor = std::clamp(p.downsample, 1.0f, 32.0f);

		const float drive = std::clamp(p.drive, 0.0f, 1.0f);
		const float dcR = std::exp(-2.0f * std::numbers::pi_v<float> * 12.0f / sr);
		const float spaceAmt = std::clamp(p.space, 0.0f, 1.0f);
		const float wet = std::clamp(p.mix, 0.0f, 1.0f);
		const float dry = 1.0f - wet;
		const float outGain = std::pow(10.0f, std::clamp(p.outputGainDb, -18.0f, 12.0f) / 20.0f);

		constexpr float kTwoPi = 2.0f * std::numbers::pi_v<float>;
		float lastWobble = 0.0f;
		float blockNoisePeak = 0.0f;

		for (int i = 0; i < frames; ++i)
		{
			float dryL = buf[i][0];
			float dryR = buf[i][1];
			if (!std::isfinite(dryL)) { dryL = 0.0f; }
			if (!std::isfinite(dryR)) { dryR = 0.0f; }

			float l = dryL;
			float r = dryR;

			// Track input envelope for signal-following noise
			const float inAbs = std::max(std::abs(dryL), std::abs(dryR));
			m_envFollow += (inAbs - m_envFollow) * ((inAbs > m_envFollow) ? envAtk : envRel);

			// 1. Wobble (Tape Wow + Flutter via cubic-interpolated micro-delay)
			m_wobbleL[static_cast<size_t>(m_wobbleWrite)] = l;
			m_wobbleR[static_cast<size_t>(m_wobbleWrite)] = r;
			const float wowL = std::sin(kTwoPi * m_wowPhase);
			const float wowR = std::sin(kTwoPi * (m_wowPhase + 0.12f)); // subtle stereo tape azimuth drift
			const float flutL = std::sin(kTwoPi * m_flutterPhase);
			const float flutR = std::sin(kTwoPi * (m_flutterPhase + 0.27f));
			lastWobble = wobble * wowL + 0.35f * flutter * flutL;

			if (wobble > 1e-4f || flutter > 1e-4f)
			{
				const float baseDelay = 0.008f * sr; // 8 ms center
				const float dL = baseDelay + (0.0055f * wobble * wowL + 0.0009f * flutter * flutL) * sr;
				const float dR = baseDelay + (0.0055f * wobble * wowR + 0.0009f * flutter * flutR) * sr;
				l = readCubic(m_wobbleL, m_wobbleWrite, kWobbleMask, dL);
				r = readCubic(m_wobbleR, m_wobbleWrite, kWobbleMask, dR);
			}
			m_wobbleWrite = (m_wobbleWrite + 1) & kWobbleMask;

			// 2. Digital Crush (Sample-rate decimator + Bit depth quantizer)
			if (dsFactor > 1.01f)
			{
				m_holdCount += 1.0f;
				if (m_holdCount >= dsFactor)
				{
					m_holdCount -= dsFactor;
					m_holdL = l;
					m_holdR = r;
				}
				l = m_holdL;
				r = m_holdR;
			}
			if (useBitCrush)
			{
				l = std::round(l * quantLevels) / quantLevels;
				r = std::round(r * quantLevels) / quantLevels;
			}

			// 3. Vinyl / Tape Noise (hiss + sparse dust pops)
			if (noiseAmt > 1e-4f)
			{
				const float rndL = nextRandBipolar();
				const float rndR = nextRandBipolar();
				m_hissLpL += hissAlpha * (rndL - m_hissLpL);
				m_hissLpR += hissAlpha * (rndR - m_hissLpR);

				// Sparse vinyl crackle impulses (~6–18 pops/sec depending on noiseAmt)
				const float popProb = (0.00012f + 0.00035f * noiseAmt);
				if (nextRandUnit() < popProb)
				{
					const float popAmp = (0.35f + 0.65f * nextRandUnit()) * (nextRandUnit() > 0.5f ? 1.0f : -1.0f);
					if (nextRandUnit() > 0.5f) { m_crackleEnvL += popAmp; }
					else { m_crackleEnvR += popAmp; }
				}
				m_crackleEnvL *= crackleDecay;
				m_crackleEnvR *= crackleDecay;

				const float gate = p.noiseFollow ? std::clamp(m_envFollow * 4.5f, 0.0f, 1.0f) : 1.0f;
				const float nL = (m_hissLpL * 0.035f + m_crackleEnvL * 0.14f) * noiseAmt * gate;
				const float nR = (m_hissLpR * 0.035f + m_crackleEnvR * 0.14f) * noiseAmt * gate;
				l += nL;
				r += nR;
				blockNoisePeak = std::max(blockNoisePeak, std::max(std::abs(nL), std::abs(nR)));
			}

			// 4. Warm Analog Tube/Tape Drive + DC Blocker
			if (drive > 1e-4f)
			{
				const float pre = 1.0f + drive * 6.5f;
				const float bias = 0.08f * drive;
				auto sat = [pre, bias](float x) noexcept {
					const float y = std::tanh((x + bias) * pre) - std::tanh(bias * pre);
					return y / std::tanh(pre);
				};
				const float sL = sat(l);
				const float sR = sat(r);
				const float dcL = sL - m_dcX[0] + dcR * m_dcY[0];
				const float dcR_ = sR - m_dcX[1] + dcR * m_dcY[1];
				m_dcX[0] = sL; m_dcY[0] = dcL;
				m_dcX[1] = sR; m_dcY[1] = dcR_;
				l = dcL;
				r = dcR_;
			}

			// 5. Tone Bandpass Filter (Cassette / Telephone / Warm Roll-off)
			if (useHp) { m_hp.process(l, r); }
			if (useLp) { m_lp.process(l, r); }

			// 6. Short Vintage Stereo Slap / Room Space
			m_spaceL[static_cast<size_t>(m_spaceWrite)] = l;
			m_spaceR[static_cast<size_t>(m_spaceWrite)] = r;
			if (spaceAmt > 1e-4f)
			{
				const int t1 = (m_spaceWrite - static_cast<int>(0.019f * sr)) & kSpaceMask;
				const int t2 = (m_spaceWrite - static_cast<int>(0.037f * sr)) & kSpaceMask;
				const int t3 = (m_spaceWrite - static_cast<int>(0.061f * sr)) & kSpaceMask;
				const float spL = 0.45f * m_spaceR[static_cast<size_t>(t1)]
					- 0.30f * m_spaceL[static_cast<size_t>(t2)]
					+ 0.20f * m_spaceR[static_cast<size_t>(t3)];
				const float spR = 0.45f * m_spaceL[static_cast<size_t>(t1)]
					- 0.30f * m_spaceR[static_cast<size_t>(t2)]
					+ 0.20f * m_spaceL[static_cast<size_t>(t3)];
				l += spL * (spaceAmt * 0.55f);
				r += spR * (spaceAmt * 0.55f);
			}
			m_spaceWrite = (m_spaceWrite + 1) & kSpaceMask;

			buf[i][0] = (dry * dryL + wet * l) * outGain;
			buf[i][1] = (dry * dryR + wet * r) * outGain;

			m_wowPhase += wowInc;
			if (m_wowPhase >= 1.0f) { m_wowPhase -= 1.0f; }
			m_flutterPhase += flutterInc;
			if (m_flutterPhase >= 1.0f) { m_flutterPhase -= 1.0f; }
		}

		m_visWobble.store(lastWobble, std::memory_order_relaxed);
		const float prevN = m_visNoise.load(std::memory_order_relaxed);
		m_visNoise.store(std::max(blockNoisePeak, prevN * 0.85f), std::memory_order_relaxed);
	}

	float visualWobble() const noexcept { return m_visWobble.load(std::memory_order_relaxed); }
	float visualNoise() const noexcept { return m_visNoise.load(std::memory_order_relaxed); }

private:
	uint32_t nextU32() noexcept
	{
		uint32_t x = m_rng;
		x ^= x << 13;
		x ^= x >> 17;
		x ^= x << 5;
		m_rng = x;
		return x;
	}
	float nextRandUnit() noexcept { return static_cast<float>(nextU32() & 0xFFFFFFu) / 16777216.0f; }
	float nextRandBipolar() noexcept { return nextRandUnit() * 2.0f - 1.0f; }

	template<size_t N>
	static float readCubic(const std::array<float, N>& ring, int writePos, int mask, float delaySamples) noexcept
	{
		const float clamped = std::clamp(delaySamples, 1.0f, static_cast<float>(N - 4));
		const int idxInt = static_cast<int>(clamped);
		const float frac = clamped - static_cast<float>(idxInt);

		const int base = (writePos - idxInt) & mask;
		const float xm1 = ring[static_cast<size_t>((base + 1) & mask)];
		const float x0  = ring[static_cast<size_t>(base)];
		const float x1  = ring[static_cast<size_t>((base - 1) & mask)];
		const float x2  = ring[static_cast<size_t>((base - 2) & mask)];

		const float c0 = x0;
		const float c1 = 0.5f * (x1 - xm1);
		const float c2 = xm1 - 2.5f * x0 + 2.0f * x1 - 0.5f * x2;
		const float c3 = 0.5f * (x2 - xm1) + 1.5f * (x0 - x1);
		return ((c3 * frac + c2) * frac + c1) * frac + c0;
	}

	std::array<float, kWobbleBufSize> m_wobbleL{};
	std::array<float, kWobbleBufSize> m_wobbleR{};
	int m_wobbleWrite = 0;

	std::array<float, kSpaceBufSize> m_spaceL{};
	std::array<float, kSpaceBufSize> m_spaceR{};
	int m_spaceWrite = 0;

	float m_wowPhase = 0.0f;
	float m_flutterPhase = 0.0f;
	float m_holdCount = 0.0f;
	float m_holdL = 0.0f;
	float m_holdR = 0.0f;
	float m_envFollow = 0.0f;
	float m_hissLpL = 0.0f;
	float m_hissLpR = 0.0f;
	float m_crackleEnvL = 0.0f;
	float m_crackleEnvR = 0.0f;
	std::array<float, 2> m_dcX{0.0f, 0.0f};
	std::array<float, 2> m_dcY{0.0f, 0.0f};
	LoFiBiquad m_hp;
	LoFiBiquad m_lp;
	uint32_t m_rng = 0x9E3779B9u;

	std::atomic<float> m_visWobble{0.0f};
	std::atomic<float> m_visNoise{0.0f};
};

} // namespace lmms

#endif // OPENLOOPS_LOFI_COLOR_DSP_H
