/*
 * Ps1SpuDsp.h - Authentic RT-safe PlayStation 1 SPU (CXD2922Q) character processor:
 *               Variable-rate 4-point Gaussian interpolation, 4-bit predictive ADPCM grit,
 *               22.05 kHz half-rate SPU hardware reverb (Room/Studio/Hall/Space Echo/Delay),
 *               and optional PS1 inverted-phase surround widening.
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

#ifndef LMMS_PS1_SPU_DSP_H
#define LMMS_PS1_SPU_DSP_H

#include "SampleFrame.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace lmms
{

enum class Ps1SpuSpaceMode : int
{
	Off = 0,
	Room = 1,
	Studio = 2,
	Hall = 3,
	SpaceEcho = 4,
	Delay = 5
};

class Ps1SpuDsp
{
public:
	struct Params
	{
		float clockHz = 22050.0f;       // 8000 .. 44100 Hz SPU clock rate
		float adpcmGrit = 0.35f;        // 0.0 .. 1.0 (4-bit predictive ADPCM haze)
		Ps1SpuSpaceMode spaceMode = Ps1SpuSpaceMode::Studio;
		float spaceMix = 0.28f;         // 0.0 .. 1.0 wet reverb mix
		float spaceDecay = 0.48f;       // 0.0 .. 1.0 reverb feedback/tail
		bool phaseWide = false;         // Classic PS1 surround phase-invert on wet R
		float outputGainDb = 0.0f;      // -12 .. +12 dB
	};

	Ps1SpuDsp()
	{
		reset();
	}

	void reset() noexcept
	{
		m_phase = 0.0f;
		m_histL.fill(0.0f);
		m_histR.fill(0.0f);
		m_aaL = 0.0f;
		m_aaR = 0.0f;
		m_adpcmPrevL = 0.0f;
		m_adpcmPrevR = 0.0f;
		m_adpcmEnvL = 0.05f;
		m_adpcmEnvR = 0.05f;

		m_halfToggle = false;
		m_revInPrevL = 0.0f;
		m_revInPrevR = 0.0f;
		m_revOutPrevL = 0.0f;
		m_revOutPrevR = 0.0f;
		m_revOutCurrL = 0.0f;
		m_revOutCurrR = 0.0f;
		m_revLpL = 0.0f;
		m_revLpR = 0.0f;

		for (auto& c : m_combL) { c.reset(); }
		for (auto& c : m_combR) { c.reset(); }
		for (auto& a : m_apL) { a.reset(); }
		for (auto& a : m_apR) { a.reset(); }
		m_delayLineL.reset();
		m_delayLineR.reset();
	}

	float processBlock(SampleFrame* buf, int frames, float hostSampleRate, const Params& p) noexcept
	{
		if (!buf || frames <= 0) { return 0.0f; }

		const float sr = std::max(8000.0f, hostSampleRate);
		const float targetHz = std::clamp(p.clockHz, 8000.0f, sr);
		const float rateStep = std::clamp(targetHz / sr, 0.05f, 1.0f);
		const float aaCoeff = std::clamp(0.85f * rateStep, 0.04f, 1.0f);
		const float grit = std::clamp(p.adpcmGrit, 0.0f, 1.0f);
		const float mix = (p.spaceMode == Ps1SpuSpaceMode::Off) ? 0.0f : std::clamp(p.spaceMix, 0.0f, 1.0f);
		const float decay = std::clamp(p.spaceDecay, 0.0f, 0.98f);
		const float outGain = std::pow(10.0f, std::clamp(p.outputGainDb, -12.0f, 12.0f) * 0.05f);

		// Configure 22.05 kHz half-rate SPU reverb delay tap lengths based on mode
		const ModeSpec spec = modeSpec(p.spaceMode, sr * 0.5f);
		const float fb = std::clamp(spec.baseFeedback + decay * spec.decaySpan, 0.05f, 0.94f);
		const float damp = spec.dampCoeff;

		float peakOut = 0.0f;

		for (int i = 0; i < frames; ++i)
		{
			float inL = std::isfinite(buf[i][0]) ? buf[i][0] : 0.0f;
			float inR = std::isfinite(buf[i][1]) ? buf[i][1] : 0.0f;

			// 1. Pre-LP anti-alias + Variable-Rate SPU Clock with 4-Point Gaussian Interpolation
			float spuL = inL;
			float spuR = inR;
			if (rateStep < 0.995f)
			{
				m_aaL += aaCoeff * (inL - m_aaL);
				m_aaR += aaCoeff * (inR - m_aaR);

				m_phase += rateStep;
				while (m_phase >= 1.0f)
				{
					m_phase -= 1.0f;
					m_histL[0] = m_histL[1];
					m_histL[1] = m_histL[2];
					m_histL[2] = m_histL[3];
					m_histL[3] = m_aaL;

					m_histR[0] = m_histR[1];
					m_histR[1] = m_histR[2];
					m_histR[2] = m_histR[3];
					m_histR[3] = m_aaR;
				}
				spuL = gaussianInterp4(m_histL[0], m_histL[1], m_histL[2], m_histL[3], m_phase);
				spuR = gaussianInterp4(m_histR[0], m_histR[1], m_histR[2], m_histR[3], m_phase);
			}

			// 2. 4-bit Predictive ADPCM Grit ("Velvet Haze")
			if (grit > 0.001f)
			{
				const float qL = processAdpcmChannel(spuL, m_adpcmPrevL, m_adpcmEnvL);
				const float qR = processAdpcmChannel(spuR, m_adpcmPrevR, m_adpcmEnvR);
				spuL = spuL + grit * (qL - spuL);
				spuR = spuR + grit * (qR - spuR);
			}

			// 3. Authentic 22.05 kHz Half-Rate SPU Hardware Reverb
			float wetL = 0.0f;
			float wetR = 0.0f;
			if (mix > 0.001f || m_revActiveEnergy > 1e-6f)
			{
				const float avgInL = 0.5f * (spuL + m_revInPrevL);
				const float avgInR = 0.5f * (spuR + m_revInPrevR);
				m_revInPrevL = spuL;
				m_revInPrevR = spuR;

				m_halfToggle = !m_halfToggle;
				if (m_halfToggle)
				{
					m_revOutPrevL = m_revOutCurrL;
					m_revOutPrevR = m_revOutCurrR;

					float rL = 0.0f;
					float rR = 0.0f;
					if (p.spaceMode == Ps1SpuSpaceMode::Delay)
					{
						const float dL = m_delayLineL.read(spec.combL[0]);
						const float dR = m_delayLineR.read(spec.combR[0]);
						m_revLpL += damp * (dL - m_revLpL);
						m_revLpR += damp * (dR - m_revLpR);
						// Cross-coupled dark dub echo
						m_delayLineL.write(flushDenormal(avgInL + m_revLpR * fb));
						m_delayLineR.write(flushDenormal(avgInR + m_revLpL * fb));
						rL = m_revLpL;
						rR = m_revLpR;
					}
					else
					{
						// 4 parallel combs per side with subtle cross-channel coupling
						float sumL = 0.0f;
						float sumR = 0.0f;
						const float inMixL = avgInL + 0.18f * avgInR;
						const float inMixR = avgInR + 0.18f * avgInL;
						for (int c = 0; c < 4; ++c)
						{
							sumL += m_combL[static_cast<size_t>(c)].process(inMixL, spec.combL[static_cast<size_t>(c)], fb, damp);
							sumR += m_combR[static_cast<size_t>(c)].process(inMixR, spec.combR[static_cast<size_t>(c)], fb, damp);
						}
						rL = sumL * 0.28f;
						rR = sumR * 0.28f;

						// 2 series Schroeder all-pass diffusers
						for (int a = 0; a < 2; ++a)
						{
							rL = m_apL[static_cast<size_t>(a)].process(rL, spec.apL[static_cast<size_t>(a)], 0.55f);
							rR = m_apR[static_cast<size_t>(a)].process(rR, spec.apR[static_cast<size_t>(a)], 0.55f);
						}

						// Subtle 14-bit SPU integer truncation grain on the reverb tail
						rL = std::round(rL * 4096.0f) * (1.0f / 4096.0f);
						rR = std::round(rR * 4096.0f) * (1.0f / 4096.0f);
					}

					m_revOutCurrL = flushDenormal(rL);
					m_revOutCurrR = flushDenormal(rR);
					m_revActiveEnergy = 0.995f * m_revActiveEnergy + 0.005f * (std::abs(m_revOutCurrL) + std::abs(m_revOutCurrR));
				}

				wetL = m_halfToggle ? m_revOutCurrL : 0.5f * (m_revOutPrevL + m_revOutCurrL);
				wetR = m_halfToggle ? m_revOutCurrR : 0.5f * (m_revOutPrevR + m_revOutCurrR);
			}

			if (p.phaseWide)
			{
				wetR = -wetR;
			}

			const float outL = (spuL * (1.0f - 0.35f * mix) + wetL * mix) * outGain;
			const float outR = (spuR * (1.0f - 0.35f * mix) + wetR * mix) * outGain;

			buf[i][0] = std::clamp(outL, -4.0f, 4.0f);
			buf[i][1] = std::clamp(outR, -4.0f, 4.0f);
			peakOut = std::max(peakOut, std::max(std::abs(buf[i][0]), std::abs(buf[i][1])));
		}

		return peakOut;
	}

private:
	static constexpr size_t kMaxDelay = 16384; // > 740 ms at 22.05 kHz
	static constexpr size_t kDelayMask = kMaxDelay - 1;

	struct SimpleDelay
	{
		std::array<float, kMaxDelay> buf{};
		size_t writePos = 0;

		void reset() noexcept
		{
			buf.fill(0.0f);
			writePos = 0;
		}
		float read(size_t delaySamples) const noexcept
		{
			const size_t d = std::clamp<size_t>(delaySamples, 1, kMaxDelay - 2);
			return buf[(writePos - d) & kDelayMask];
		}
		void write(float x) noexcept
		{
			buf[writePos] = x;
			writePos = (writePos + 1) & kDelayMask;
		}
	};

	struct DampedComb
	{
		static constexpr size_t kCap = 4096;
		static constexpr size_t kMask = kCap - 1;
		std::array<float, kCap> buf{};
		size_t pos = 0;
		float lp = 0.0f;

		void reset() noexcept
		{
			buf.fill(0.0f);
			pos = 0;
			lp = 0.0f;
		}
		float process(float in, size_t delaySamples, float fb, float damp) noexcept
		{
			const size_t d = std::clamp<size_t>(delaySamples, 1, kCap - 2);
			const float out = buf[(pos - d) & kMask];
			lp = flushDenormal(lp + damp * (out - lp));
			buf[pos] = flushDenormal(in + lp * fb);
			pos = (pos + 1) & kMask;
			return out;
		}
	};

	struct AllPass
	{
		static constexpr size_t kCap = 1024;
		static constexpr size_t kMask = kCap - 1;
		std::array<float, kCap> buf{};
		size_t pos = 0;

		void reset() noexcept
		{
			buf.fill(0.0f);
			pos = 0;
		}
		float process(float in, size_t delaySamples, float g) noexcept
		{
			const size_t d = std::clamp<size_t>(delaySamples, 1, kCap - 2);
			const float delayed = buf[(pos - d) & kMask];
			const float v = flushDenormal(in + delayed * g);
			buf[pos] = v;
			pos = (pos + 1) & kMask;
			return delayed - g * v;
		}
	};

	struct ModeSpec
	{
		std::array<size_t, 4> combL{541, 673, 821, 977};
		std::array<size_t, 4> combR{563, 701, 853, 1009};
		std::array<size_t, 2> apL{131, 211};
		std::array<size_t, 2> apR{149, 229};
		float baseFeedback = 0.35f;
		float decaySpan = 0.45f;
		float dampCoeff = 0.42f;
	};

	static ModeSpec modeSpec(Ps1SpuSpaceMode mode, float halfSr) noexcept
	{
		const float scale = std::clamp(halfSr / 22050.0f, 0.5f, 4.0f);
		auto sc = [scale](int base) -> size_t {
			return static_cast<size_t>(std::max(16, static_cast<int>(std::lround(base * scale))));
		};

		ModeSpec s;
		switch (mode)
		{
			case Ps1SpuSpaceMode::Room:
				s.combL = {sc(311), sc(389), sc(463), sc(547)};
				s.combR = {sc(331), sc(409), sc(487), sc(569)};
				s.apL = {sc(89), sc(137)};
				s.apR = {sc(97), sc(149)};
				s.baseFeedback = 0.28f;
				s.decaySpan = 0.46f;
				s.dampCoeff = 0.52f;
				break;
			case Ps1SpuSpaceMode::Studio:
				s.combL = {sc(461), sc(577), sc(709), sc(839)};
				s.combR = {sc(487), sc(601), sc(733), sc(863)};
				s.apL = {sc(113), sc(179)};
				s.apR = {sc(127), sc(193)};
				s.baseFeedback = 0.36f;
				s.decaySpan = 0.48f;
				s.dampCoeff = 0.44f;
				break;
			case Ps1SpuSpaceMode::Hall:
				s.combL = {sc(811), sc(1019), sc(1237), sc(1483)};
				s.combR = {sc(839), sc(1051), sc(1277), sc(1523)};
				s.apL = {sc(191), sc(307)};
				s.apR = {sc(211), sc(331)};
				s.baseFeedback = 0.46f;
				s.decaySpan = 0.44f;
				s.dampCoeff = 0.36f;
				break;
			case Ps1SpuSpaceMode::SpaceEcho:
				s.combL = {sc(1103), sc(1451), sc(1877), sc(2311)};
				s.combR = {sc(1151), sc(1511), sc(1931), sc(2377)};
				s.apL = {sc(251), sc(389)};
				s.apR = {sc(271), sc(419)};
				s.baseFeedback = 0.52f;
				s.decaySpan = 0.40f;
				s.dampCoeff = 0.28f;
				break;
			case Ps1SpuSpaceMode::Delay:
				s.combL = {sc(5512), sc(5512), sc(5512), sc(5512)}; // ~250 ms at 22.05 kHz
				s.combR = {sc(8268), sc(8268), sc(8268), sc(8268)}; // ~375 ms dotted-8th feel
				s.baseFeedback = 0.20f;
				s.decaySpan = 0.65f;
				s.dampCoeff = 0.35f;
				break;
			case Ps1SpuSpaceMode::Off:
			default:
				break;
		}
		return s;
	}

	static inline float flushDenormal(float x) noexcept
	{
		return (std::abs(x) < 1e-18f) ? 0.0f : x;
	}

	// Authentic 4-tap Gaussian interpolation (silky PS1 SPU high-end roll-off)
	static inline float gaussianInterp4(float y0, float y1, float y2, float y3, float frac) noexcept
	{
		const float d0 = frac + 1.0f;
		const float d1 = frac;
		const float d2 = 1.0f - frac;
		const float d3 = 2.0f - frac;
		const float w0 = std::exp(-2.4f * d0 * d0);
		const float w1 = std::exp(-2.4f * d1 * d1);
		const float w2 = std::exp(-2.4f * d2 * d2);
		const float w3 = std::exp(-2.4f * d3 * d3);
		const float inv = 1.0f / (w0 + w1 + w2 + w3);
		return (w0 * y0 + w1 * y1 + w2 * y2 + w3 * y3) * inv;
	}

	// 4-bit block-envelope predictive ADPCM model
	static inline float processAdpcmChannel(float x, float& prev, float& env) noexcept
	{
		const float absX = std::abs(x);
		// Fast attack / slower block release envelope (mimics 28-sample ADPCM shift factor)
		env = (absX > env) ? (env + 0.25f * (absX - env)) : (env + 0.008f * (absX - env));
		const float scale = std::max(0.015f, env * 1.15f);
		const float pred = 0.62f * prev;
		const float diff = x - pred;
		// Quantize residual to 4-bit signed (-8..+7)
		const float step = scale / 7.5f;
		const float qDiff = std::clamp(std::round(diff / step), -8.0f, 7.0f) * step;
		const float recon = std::clamp(pred + qDiff, -1.5f, 1.5f);
		prev = flushDenormal(recon);
		return recon;
	}

	float m_phase = 0.0f;
	std::array<float, 4> m_histL{};
	std::array<float, 4> m_histR{};
	float m_aaL = 0.0f;
	float m_aaR = 0.0f;
	float m_adpcmPrevL = 0.0f;
	float m_adpcmPrevR = 0.0f;
	float m_adpcmEnvL = 0.05f;
	float m_adpcmEnvR = 0.05f;

	bool m_halfToggle = false;
	float m_revInPrevL = 0.0f;
	float m_revInPrevR = 0.0f;
	float m_revOutPrevL = 0.0f;
	float m_revOutPrevR = 0.0f;
	float m_revOutCurrL = 0.0f;
	float m_revOutCurrR = 0.0f;
	float m_revLpL = 0.0f;
	float m_revLpR = 0.0f;
	float m_revActiveEnergy = 0.0f;

	std::array<DampedComb, 4> m_combL{};
	std::array<DampedComb, 4> m_combR{};
	std::array<AllPass, 2> m_apL{};
	std::array<AllPass, 2> m_apR{};
	SimpleDelay m_delayLineL{};
	SimpleDelay m_delayLineR{};
};

} // namespace lmms

#endif // LMMS_PS1_SPU_DSP_H
