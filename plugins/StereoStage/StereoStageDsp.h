/*
 * StereoStageDsp.h - RT-safe Flagship Multiband Imager, Modern Stereoizer & 2D Psychoacoustic Stage DSP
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

#ifndef OPENLOOPS_STEREO_STAGE_DSP_H
#define OPENLOOPS_STEREO_STAGE_DSP_H

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <numbers>

#include "SampleFrame.h"

namespace lmms
{

enum class StereoizerMode : int
{
	Off = 0,
	Spectral = 1,    // Complementary alternating-band spread (100% mono-compatible)
	MicroPitch = 2,  // Dual crossfaded micro-pitch detuner (H3000 / MicroShift style)
	Sustain = 3      // Transient-safe sustain widener (keeps punch centered, widens tails)
};

enum class StereoStageListenMode : int
{
	Stereo = 0,
	Mono = 1,
	SideOnly = 2,
	MidOnly = 3
};

class StereoStageDsp
{
public:
	static constexpr int kNumBands = 4;
	static constexpr int kScopeSize = 512;
	static constexpr int kScopeMask = kScopeSize - 1;
	static constexpr int kNumSpectralBands = 6;
	static constexpr int kPitchBufSize = 16384; // Supports 13 ms pre-delay + 23 ms window up to 192 kHz
	static constexpr int kPitchBufMask = kPitchBufSize - 1;
	static constexpr int kStageBufSize = 8192;  // Supports 24.7 ms ER taps up to 192 kHz
	static constexpr int kStageBufMask = kStageBufSize - 1;

	struct Params
	{
		// Stage A: Modern Stereoizer
		StereoizerMode stereoizerMode = StereoizerMode::Off;
		float stereoizerAmount = 0.0f;    // 0 .. 100 %
		float stereoizerTone = 50.0f;     // 0 .. 100 % (Q / Detune cents / Transient guard)

		// Stage B: 4-Band Linkwitz-Riley 24 dB/oct Multiband Imager
		float xover1Hz = 140.0f;          // Sub / Low-Mid (40 .. 400 Hz)
		float xover2Hz = 1200.0f;         // Low-Mid / High-Mid (400 .. 3500 Hz)
		float xover3Hz = 6000.0f;         // High-Mid / Air (2500 .. 12000 Hz)
		std::array<float, kNumBands> bandWidth = {100.0f, 100.0f, 100.0f, 100.0f}; // 0 .. 200 %
		std::array<float, kNumBands> bandPan = {0.0f, 0.0f, 0.0f, 0.0f};           // -100 .. +100 %
		std::array<bool, kNumBands> bandSolo = {false, false, false, false};

		// Stage C: 2D Psychoacoustic Stage Panner
		float stageX = 0.0f;              // -100 (L) .. 0 (Center) .. +100 (R) %
		float stageDepth = 0.0f;          // 0 (Front/Dry) .. 100 (Deep Room) %

		// Stage D: Output & Audition
		float outputGainDb = 0.0f;        // -24 .. +12 dB
		StereoStageListenMode listenMode = StereoStageListenMode::Stereo;
	};

	StereoStageDsp() noexcept { reset(); }

	void reset() noexcept
	{
		for (auto& ch : m_xover)
		{
			ch.reset();
		}
		resetStereoizerState();

		m_stageBufL.fill(0.0f);
		m_stageBufR.fill(0.0f);
		m_stageWriteIdx = 0;
		m_shadowLState = 0.0f;
		m_shadowRState = 0.0f;
		m_airLState = 0.0f;
		m_airRState = 0.0f;
		m_erLpfL = 0.0f;
		m_erLpfR = 0.0f;

		m_smoothInit = false;
		m_smoothStageX = 0.0f;
		m_smoothStageDepth = 0.0f;
		m_smoothStereoAmt = 0.0f;
		m_smoothOutGain = 1.0f;
		m_smoothShadowAlpha = 1.0f;
		m_smoothAirAlpha = 1.0f;
		m_smoothMidWeight = 1.0f;
		m_smoothSideWeight = 1.0f;
		m_smoothWidth = {1.0f, 1.0f, 1.0f, 1.0f};
		m_smoothPanL = {1.0f, 1.0f, 1.0f, 1.0f};
		m_smoothPanR = {1.0f, 1.0f, 1.0f, 1.0f};
		m_smoothBandGain = {1.0f, 1.0f, 1.0f, 1.0f};
		m_lastStereoizerMode = StereoizerMode::Off;

		m_lastSr = -1.0;
		m_lastX1 = -1.0;
		m_lastX2 = -1.0;
		m_lastX3 = -1.0;
		m_lastSpectralQ = -1.0;
		m_lastSpectralSr = -1.0;
		m_lastBlockSr = -1.0;

		clearTelemetry();
	}

	void clearTelemetry() noexcept
	{
		for (int i = 0; i < kScopeSize; ++i)
		{
			m_scopeL[static_cast<size_t>(i)].store(0.0f, std::memory_order_relaxed);
			m_scopeR[static_cast<size_t>(i)].store(0.0f, std::memory_order_relaxed);
		}
		m_scopeWriteIdx.store(0u, std::memory_order_release);
		m_correlation.store(1.0f, std::memory_order_relaxed);
		m_peakL.store(0.0f, std::memory_order_relaxed);
		m_peakR.store(0.0f, std::memory_order_relaxed);
		m_transientActivity.store(0.0f, std::memory_order_relaxed);
		for (int b = 0; b < kNumBands; ++b)
		{
			m_bandCorr[b].store(1.0f, std::memory_order_relaxed);
			m_bandRms[b].store(0.0f, std::memory_order_relaxed);
		}
	}

	void processBlock(SampleFrame* buf, int frames, double sampleRate, const Params& p) noexcept
	{
		if (!buf || frames <= 0) { return; }

		const double sr = (sampleRate > 8000.0 && std::isfinite(sampleRate)) ? sampleRate : 44100.0;
		const float srf = static_cast<float>(sr);

		// Ordered crossover frequencies with safe guard spacing (valid even at 8 kHz)
		const double nyqLimit = std::min(14000.0, sr * 0.42);
		const double f1Max = std::min(400.0, nyqLimit / (1.35 * 1.35));
		const double f1 = std::clamp(static_cast<double>(p.xover1Hz), 40.0, std::max(40.0, f1Max));
		const double f2Min = std::max(f1 * 1.35, 300.0);
		const double f2Max = std::max(f2Min, std::min(3800.0, nyqLimit / 1.35));
		const double f2 = std::clamp(static_cast<double>(p.xover2Hz), f2Min, f2Max);
		const double f3Min = std::max(f2 * 1.35, std::min(2000.0, nyqLimit));
		const double f3 = std::clamp(static_cast<double>(p.xover3Hz), f3Min, std::max(f3Min, nyqLimit));
		updateCrossoverCoeffs(f1, f2, f3, sr);
		updateSampleRateCoeffs(sr);

		if (p.stereoizerMode != m_lastStereoizerMode)
		{
			resetStereoizerState();
			m_lastStereoizerMode = p.stereoizerMode;
		}

		const float tone = std::clamp(p.stereoizerTone, 0.0f, 100.0f) * 0.01f;
		const float targetStereoAmt = std::clamp(p.stereoizerAmount, 0.0f, 100.0f) * 0.01f;
		if (p.stereoizerMode == StereoizerMode::Spectral)
		{
			const double q = 1.0 + static_cast<double>(tone) * 2.0;
			updateSpectralCoeffs(q, sr);
		}

		const float targetStageX = std::clamp(p.stageX, -100.0f, 100.0f) * 0.01f;
		const float targetStageDepth = std::clamp(p.stageDepth, 0.0f, 100.0f) * 0.01f;
		const float targetOutGain = std::pow(10.0f, std::clamp(p.outputGainDb, -24.0f, 12.0f) / 20.0f);

		// Block-rate Stage C head-shadow & air-absorption filter alphas (smoothly approach 1.0 at 0 -> click-free!)
		const float targetAbsX = std::abs(targetStageX);
		const float rawShadowCut = 20000.0f * std::pow(2600.0f / 20000.0f, targetAbsX);
		const float rawShadowAlpha = 1.0f - std::exp(-2.0f * std::numbers::pi_v<float> * std::min(rawShadowCut, srf * 0.42f) / srf);
		const float targetShadowAlpha = rawShadowAlpha + (1.0f - rawShadowAlpha) * std::max(0.0f, 1.0f - targetAbsX * 10.0f);

		const float rawAirCut = 20000.0f * std::pow(4800.0f / 20000.0f, targetStageDepth);
		const float rawAirAlpha = 1.0f - std::exp(-2.0f * std::numbers::pi_v<float> * std::min(rawAirCut, srf * 0.42f) / srf);
		const float targetAirAlpha = rawAirAlpha + (1.0f - rawAirAlpha) * std::max(0.0f, 1.0f - targetStageDepth * 10.0f);

		// Block-rate per-band width, constant-power pan gains (zero per-sample sin/cos!), and solo gains
		std::array<float, kNumBands> targetWidth{};
		std::array<float, kNumBands> targetPanL{};
		std::array<float, kNumBands> targetPanR{};
		std::array<float, kNumBands> targetBandGain{};
		bool anySolo = false;
		for (int b = 0; b < kNumBands; ++b)
		{
			if (p.bandSolo[b]) { anySolo = true; }
		}
		for (int b = 0; b < kNumBands; ++b)
		{
			targetWidth[b] = std::clamp(p.bandWidth[b], 0.0f, 200.0f) * 0.01f;
			const float bp = std::clamp(p.bandPan[b], -100.0f, 100.0f) * 0.01f;
			if (std::abs(bp) > 1e-4f)
			{
				const float angle = (bp + 1.0f) * 0.25f * std::numbers::pi_v<float>;
				targetPanL[b] = std::cos(angle) * std::numbers::sqrt2_v<float>;
				targetPanR[b] = std::sin(angle) * std::numbers::sqrt2_v<float>;
			}
			else
			{
				targetPanL[b] = 1.0f;
				targetPanR[b] = 1.0f;
			}
			targetBandGain[b] = (!anySolo || p.bandSolo[b]) ? 1.0f : 0.0f;
		}

		// Block-rate Listen Mode M/S weights (click-free audition toggling)
		float targetMidW = 1.0f;
		float targetSideW = 1.0f;
		switch (p.listenMode)
		{
		case StereoStageListenMode::Mono:
		case StereoStageListenMode::MidOnly:
			targetMidW = 1.0f;
			targetSideW = 0.0f;
			break;
		case StereoStageListenMode::SideOnly:
			targetMidW = 0.0f;
			targetSideW = 1.0f;
			break;
		case StereoStageListenMode::Stereo:
		default:
			targetMidW = 1.0f;
			targetSideW = 1.0f;
			break;
		}

		if (!m_smoothInit)
		{
			m_smoothInit = true;
			m_smoothStereoAmt = targetStereoAmt;
			m_smoothStageX = targetStageX;
			m_smoothStageDepth = targetStageDepth;
			m_smoothOutGain = targetOutGain;
			m_smoothShadowAlpha = targetShadowAlpha;
			m_smoothAirAlpha = targetAirAlpha;
			m_smoothMidWeight = targetMidW;
			m_smoothSideWeight = targetSideW;
			m_smoothWidth = targetWidth;
			m_smoothPanL = targetPanL;
			m_smoothPanR = targetPanR;
			m_smoothBandGain = targetBandGain;
		}

		// MicroPitch block constants (SR-scaled ~23 ms grain window)
		const float pitchWindow = m_pitchWindow;
		const float detuneCents = 4.0f + tone * 14.0f; // 4 .. 18 cents
		const float ratioL = std::pow(2.0f, detuneCents / 1200.0f);
		const float ratioR = std::pow(2.0f, -detuneCents / 1200.0f);
		const float dPhaseL = (1.0f - ratioL) / pitchWindow;
		const float dPhaseR = (1.0f - ratioR) / pitchWindow;
		const float preDelayL = m_preDelayL;
		const float preDelayR = m_preDelayR;
		const float pitchHpCoeff = m_pitchHpCoeff;

		// Cached SR-invariant constants
		const float smoothAlpha = m_smoothAlpha;
		const float fastSwitchAlpha = m_fastSwitchAlpha;
		const float fastAtk = m_fastAtk;
		const float fastRel = m_fastRel;
		const float slowAtk = m_slowAtk;
		const float slowRel = m_slowRel;
		const float sustAlpha = m_sustAlpha;
		const float transSens = 1.4f + tone * 2.6f;
		const float erLpfCoeff = m_erLpfCoeff;
		const auto& erTapL = m_erTapL;
		const auto& erTapR = m_erTapR;
		const float spectralHpCoeff = m_spectralHpCoeff;
		const float maxItdSamples = m_maxItdSamples;
		const auto& apCoeffs = m_apCoeffs;

		// Telemetry accumulators
		double sumLR = 0.0;
		double sumL2 = 0.0;
		double sumR2 = 0.0;
		float peakL = 0.0f;
		float peakR = 0.0f;
		float maxTransient = 0.0f;
		std::array<double, kNumBands> bSumLR{};
		std::array<double, kNumBands> bSumL2{};
		std::array<double, kNumBands> bSumR2{};

		uint32_t scopeIdx = m_scopeWriteIdx.load(std::memory_order_relaxed);
		const int scopeDecimMask = (sr > 128000.0) ? 3 : ((sr > 64000.0) ? 1 : 0);

		for (int i = 0; i < frames; ++i)
		{
			float l = buf[i][0];
			float r = buf[i][1];
			if (!std::isfinite(l)) { l = 0.0f; }
			if (!std::isfinite(r)) { r = 0.0f; }

			// Smooth real-time controls
			m_smoothStereoAmt += smoothAlpha * (targetStereoAmt - m_smoothStereoAmt);
			m_smoothStageX += smoothAlpha * (targetStageX - m_smoothStageX);
			m_smoothStageDepth += smoothAlpha * (targetStageDepth - m_smoothStageDepth);
			m_smoothOutGain += smoothAlpha * (targetOutGain - m_smoothOutGain);
			m_smoothShadowAlpha += smoothAlpha * (targetShadowAlpha - m_smoothShadowAlpha);
			m_smoothAirAlpha += smoothAlpha * (targetAirAlpha - m_smoothAirAlpha);
			m_smoothMidWeight += fastSwitchAlpha * (targetMidW - m_smoothMidWeight);
			m_smoothSideWeight += fastSwitchAlpha * (targetSideW - m_smoothSideWeight);
			for (int b = 0; b < kNumBands; ++b)
			{
				m_smoothWidth[b] += smoothAlpha * (targetWidth[b] - m_smoothWidth[b]);
				m_smoothPanL[b] += smoothAlpha * (targetPanL[b] - m_smoothPanL[b]);
				m_smoothPanR[b] += smoothAlpha * (targetPanR[b] - m_smoothPanR[b]);
				m_smoothBandGain[b] += fastSwitchAlpha * (targetBandGain[b] - m_smoothBandGain[b]);
			}

			// =================================================================
			// STAGE A: Modern Stereoizer Engine
			// =================================================================
			const float sAmt = m_smoothStereoAmt;
			if (p.stereoizerMode == StereoizerMode::Spectral && sAmt > 1e-4f)
			{
				const float mid = 0.5f * (l + r);
				float side = 0.5f * (l - r);

				// Complementary alternating bandpass comb injected ONLY into Side:
				// (L + R) / 2 = mid -> 100% mathematically mono-compatible!
				double comb = 0.0;
				const double dm = static_cast<double>(mid);
				for (int k = 0; k < kNumSpectralBands; ++k)
				{
					const double y = m_spectralBp[k].process(dm);
					comb += ((k & 1) == 0) ? y : -y;
				}

				// Gentle high-passed SR-invariant allpass phase dispersion for pure tonal sources
				m_spectralHpState = flushDenormal(spectralHpCoeff * m_spectralHpState + (1.0f - spectralHpCoeff) * mid);
				float hpMid = mid - m_spectralHpState;
				for (int s = 0; s < 2; ++s)
				{
					const float a = apCoeffs[s];
					const float y = -a * hpMid + m_spectralApZ[s];
					m_spectralApZ[s] = flushDenormal(hpMid + a * y);
					hpMid = y;
				}

				const float delta = static_cast<float>(comb) * 0.72f + hpMid * (0.28f * (0.35f + 0.65f * tone));
				side += delta * (sAmt * 0.92f);

				l = mid + side;
				r = mid - side;
			}
			else if (p.stereoizerMode == StereoizerMode::MicroPitch && sAmt > 1e-4f)
			{
				// High-pass input to pitch shifters so sub-bass stays phase-locked
				m_pitchHpL = flushDenormal(pitchHpCoeff * m_pitchHpL + (1.0f - pitchHpCoeff) * l);
				m_pitchHpR = flushDenormal(pitchHpCoeff * m_pitchHpR + (1.0f - pitchHpCoeff) * r);
				const float inL = l - m_pitchHpL;
				const float inR = r - m_pitchHpR;

				m_pitchBufL[m_pitchWriteIdx] = inL;
				m_pitchBufR[m_pitchWriteIdx] = inR;

				// Dual overlapping COLA Hermite-windowed read heads per channel (exact sum=1, zero std::sin!)
				auto sampleShifter = [&](const std::array<float, kPitchBufSize>& ring, float phase, float baseDelay) noexcept -> float {
					const float p0 = phase;
					float p1 = phase + 0.5f;
					if (p1 >= 1.0f) { p1 -= 1.0f; }

					const float d0 = baseDelay + p0 * pitchWindow;
					const float d1 = baseDelay + p1 * pitchWindow;

					const float s0 = readRingLinear(ring, m_pitchWriteIdx, d0, kPitchBufMask);
					const float s1 = readRingLinear(ring, m_pitchWriteIdx, d1, kPitchBufMask);

					const float t = (p0 < 0.5f) ? (2.0f * p0) : (2.0f * (1.0f - p0));
					const float w0 = t * t * (3.0f - 2.0f * t);
					const float w1 = 1.0f - w0;
					return s0 * w0 + s1 * w1;
				};

				const float wetL = sampleShifter(m_pitchBufL, m_pitchPhaseL, preDelayL);
				const float wetR = sampleShifter(m_pitchBufR, m_pitchPhaseR, preDelayR);

				m_pitchPhaseL += dPhaseL;
				if (m_pitchPhaseL < 0.0f) { m_pitchPhaseL += 1.0f; }
				else if (m_pitchPhaseL >= 1.0f) { m_pitchPhaseL -= 1.0f; }

				m_pitchPhaseR += dPhaseR;
				if (m_pitchPhaseR < 0.0f) { m_pitchPhaseR += 1.0f; }
				else if (m_pitchPhaseR >= 1.0f) { m_pitchPhaseR -= 1.0f; }

				m_pitchWriteIdx = (m_pitchWriteIdx + 1) & kPitchBufMask;

				const float dryGain = 1.0f - sAmt * 0.18f;
				const float wetGain = sAmt * 0.68f;
				l = l * dryGain + wetL * wetGain;
				r = r * dryGain + wetR * wetGain;
			}
			else if (p.stereoizerMode == StereoizerMode::Sustain && sAmt > 1e-4f)
			{
				const float mid = 0.5f * (l + r);
				float side = 0.5f * (l - r);

				const float envIn = 0.5f * (std::abs(l) + std::abs(r));
				m_envFast = flushDenormal(m_envFast + ((envIn > m_envFast) ? fastAtk : fastRel) * (envIn - m_envFast));
				m_envSlow = flushDenormal(m_envSlow + ((envIn > m_envSlow) ? slowAtk : slowRel) * (envIn - m_envSlow));

				const float trans = std::clamp((m_envFast - m_envSlow) / (m_envFast + 1e-4f) * transSens, 0.0f, 1.0f);
				const float targetSust = 1.0f - trans;
				m_sustainSmooth += sustAlpha * (targetSust - m_sustainSmooth);
				maxTransient = std::max(maxTransient, 1.0f - m_sustainSmooth);

				// 4-stage SR-invariant allpass decorrelated Mid injected into Side ONLY during sustain
				float d = mid;
				for (size_t s = 0; s < apCoeffs.size(); ++s)
				{
					const float a = apCoeffs[s];
					const float y = -a * d + m_sustainApZ[s];
					m_sustainApZ[s] = flushDenormal(d + a * y);
					d = y;
				}

				const float sust = m_sustainSmooth;
				const float transClamp = 1.0f - 0.35f * sAmt * (1.0f - sust);
				side = side * (transClamp + 0.70f * sAmt * sust) + d * (0.55f * sAmt * sust);

				l = mid + side;
				r = mid - side;
			}

			// =================================================================
			// STAGE B: 4-Band Phase-Coherent Linkwitz-Riley 24 dB/oct Imager
			// =================================================================
			std::array<float, kNumBands> bandL{};
			std::array<float, kNumBands> bandR{};
			m_xover[0].split(static_cast<double>(l), bandL);
			m_xover[1].split(static_cast<double>(r), bandR);

			float sumL = 0.0f;
			float sumR = 0.0f;

			for (int b = 0; b < kNumBands; ++b)
			{
				const float bl = bandL[b];
				const float br = bandR[b];

				const float mid = 0.5f * (bl + br);
				const float side = 0.5f * (bl - br) * m_smoothWidth[b];

				const float outL = (mid + side) * m_smoothPanL[b];
				const float outR = (mid - side) * m_smoothPanR[b];

				bSumLR[b] += static_cast<double>(outL) * static_cast<double>(outR);
				bSumL2[b] += static_cast<double>(outL) * static_cast<double>(outL);
				bSumR2[b] += static_cast<double>(outR) * static_cast<double>(outR);

				const float bg = m_smoothBandGain[b];
				sumL += outL * bg;
				sumR += outR * bg;
			}

			l = sumL;
			r = sumR;

			// =================================================================
			// STAGE C: 2D Psychoacoustic Stage Panner (ITD + Head Shadow + Depth)
			// =================================================================
			m_stageBufL[m_stageWriteIdx] = l;
			m_stageBufR[m_stageWriteIdx] = r;

			const float sx = m_smoothStageX;
			const float sd = m_smoothStageDepth;
			if (std::abs(sx) > 1e-4f || sd > 1e-4f)
			{
				const float absX = std::abs(sx);
				const float delayL = (sx > 0.0f) ? (absX * maxItdSamples) : 0.0f;
				const float delayR = (sx < 0.0f) ? (absX * maxItdSamples) : 0.0f;

				float pL = (delayL > 1e-4f)
					? readRingLinear(m_stageBufL, m_stageWriteIdx, delayL, kStageBufMask)
					: l;
				float pR = (delayR > 1e-4f)
					? readRingLinear(m_stageBufR, m_stageWriteIdx, delayR, kStageBufMask)
					: r;

				// Click-free Acoustic Head-Shadow LPF on far ear (smoothed block-rate alpha -> 1.0 at sx==0)
				m_shadowLState = flushDenormal(m_shadowLState + m_smoothShadowAlpha * (pL - m_shadowLState));
				m_shadowRState = flushDenormal(m_shadowRState + m_smoothShadowAlpha * (pR - m_shadowRState));

				if (sx > 0.0f)
				{
					pL = m_shadowLState * (1.0f - 0.38f * absX);
					pR *= (1.0f + 0.08f * absX);
				}
				else if (sx < 0.0f)
				{
					pR = m_shadowRState * (1.0f - 0.38f * absX);
					pL *= (1.0f + 0.08f * absX);
				}

				// Depth: Air absorption LPF + subtle early reflection acoustic stage
				if (sd > 1e-4f)
				{
					m_airLState = flushDenormal(m_airLState + m_smoothAirAlpha * (pL - m_airLState));
					m_airRState = flushDenormal(m_airRState + m_smoothAirAlpha * (pR - m_airRState));

					const float directGain = 1.0f - 0.30f * sd;
					const float erRawL =
						0.34f * readRingLinear(m_stageBufL, m_stageWriteIdx, erTapL[0], kStageBufMask)
						- 0.28f * readRingLinear(m_stageBufR, m_stageWriteIdx, erTapL[1], kStageBufMask)
						+ 0.22f * readRingLinear(m_stageBufL, m_stageWriteIdx, erTapL[2], kStageBufMask)
						- 0.16f * readRingLinear(m_stageBufR, m_stageWriteIdx, erTapL[3], kStageBufMask);

					const float erRawR =
						0.34f * readRingLinear(m_stageBufR, m_stageWriteIdx, erTapR[0], kStageBufMask)
						- 0.28f * readRingLinear(m_stageBufL, m_stageWriteIdx, erTapR[1], kStageBufMask)
						+ 0.22f * readRingLinear(m_stageBufR, m_stageWriteIdx, erTapR[2], kStageBufMask)
						- 0.16f * readRingLinear(m_stageBufL, m_stageWriteIdx, erTapR[3], kStageBufMask);

					m_erLpfL = flushDenormal(m_erLpfL + erLpfCoeff * (erRawL - m_erLpfL));
					m_erLpfR = flushDenormal(m_erLpfR + erLpfCoeff * (erRawR - m_erLpfR));

					const float erMix = 0.42f * sd;
					pL = m_airLState * directGain + m_erLpfL * erMix;
					pR = m_airRState * directGain + m_erLpfR * erMix;
				}
				else
				{
					m_airLState = pL;
					m_airRState = pR;
				}

				l = pL;
				r = pR;
			}
			else
			{
				m_shadowLState = l;
				m_shadowRState = r;
				m_airLState = l;
				m_airRState = r;
			}

			m_stageWriteIdx = (m_stageWriteIdx + 1) & kStageBufMask;

			// =================================================================
			// STAGE D: Smoothed Listen Mode (M/S Audition) & Output Gain
			// =================================================================
			if (m_smoothMidWeight < 0.9999f || m_smoothSideWeight < 0.9999f)
			{
				const float m = 0.5f * (l + r) * m_smoothMidWeight;
				const float s = 0.5f * (l - r) * m_smoothSideWeight;
				l = m + s;
				r = m - s;
			}

			l *= m_smoothOutGain;
			r *= m_smoothOutGain;
			if (!std::isfinite(l)) { l = 0.0f; }
			if (!std::isfinite(r)) { r = 0.0f; }

			buf[i][0] = l;
			buf[i][1] = r;

			// Master telemetry + Lock-free atomic Vectorscope ring buffer
			sumLR += static_cast<double>(l) * static_cast<double>(r);
			sumL2 += static_cast<double>(l) * static_cast<double>(l);
			sumR2 += static_cast<double>(r) * static_cast<double>(r);
			peakL = std::max(peakL, std::abs(l));
			peakR = std::max(peakR, std::abs(r));

			if ((i & scopeDecimMask) == 0)
			{
				const uint32_t slot = scopeIdx & static_cast<uint32_t>(kScopeMask);
				m_scopeL[slot].store(l, std::memory_order_relaxed);
				m_scopeR[slot].store(r, std::memory_order_relaxed);
				++scopeIdx;
			}
		}

		m_scopeWriteIdx.store(scopeIdx, std::memory_order_release);

		const double denom = std::sqrt(sumL2 * sumR2);
		const float corr = (denom > 1e-12) ? static_cast<float>(std::clamp(sumLR / denom, -1.0, 1.0)) : 1.0f;
		m_correlation.store(corr, std::memory_order_relaxed);
		m_peakL.store(peakL, std::memory_order_relaxed);
		m_peakR.store(peakR, std::memory_order_relaxed);
		m_transientActivity.store(maxTransient, std::memory_order_relaxed);

		const double invFrames = 1.0 / static_cast<double>(frames);
		for (int b = 0; b < kNumBands; ++b)
		{
			const double bd = std::sqrt(bSumL2[b] * bSumR2[b]);
			const float bc = (bd > 1e-12) ? static_cast<float>(std::clamp(bSumLR[b] / bd, -1.0, 1.0)) : 1.0f;
			const float rms = static_cast<float>(std::sqrt(0.5 * (bSumL2[b] + bSumR2[b]) * invFrames));
			m_bandCorr[b].store(bc, std::memory_order_relaxed);
			m_bandRms[b].store(rms, std::memory_order_relaxed);
		}
	}

	// Lock-free telemetry accessors for UI thread
	float correlation() const noexcept { return m_correlation.load(std::memory_order_relaxed); }
	float peakLeft() const noexcept { return m_peakL.load(std::memory_order_relaxed); }
	float peakRight() const noexcept { return m_peakR.load(std::memory_order_relaxed); }
	float transientActivity() const noexcept { return m_transientActivity.load(std::memory_order_relaxed); }
	float bandCorrelation(int band) const noexcept
	{
		return (band >= 0 && band < kNumBands) ? m_bandCorr[band].load(std::memory_order_relaxed) : 1.0f;
	}
	float bandRms(int band) const noexcept
	{
		return (band >= 0 && band < kNumBands) ? m_bandRms[band].load(std::memory_order_relaxed) : 0.0f;
	}

	// Copy the latest `count` (<= kScopeSize) L/R pairs into caller arrays for Polar Vectorscope
	void copyScopeSamples(float* outL, float* outR, int count) const noexcept
	{
		if (!outL || !outR || count <= 0) { return; }
		const int n = std::min(count, kScopeSize);
		const uint32_t end = m_scopeWriteIdx.load(std::memory_order_acquire);
		const uint32_t start = end - static_cast<uint32_t>(n);
		for (int i = 0; i < n; ++i)
		{
			const uint32_t slot = (start + static_cast<uint32_t>(i)) & static_cast<uint32_t>(kScopeMask);
			outL[i] = m_scopeL[slot].load(std::memory_order_relaxed);
			outR[i] = m_scopeR[slot].load(std::memory_order_relaxed);
		}
	}

private:
	static inline float flushDenormal(float x) noexcept
	{
		return (!std::isfinite(x) || std::abs(x) < 1e-18f) ? 0.0f : x;
	}

	struct BiquadD
	{
		double b0 = 1.0, b1 = 0.0, b2 = 0.0;
		double a1 = 0.0, a2 = 0.0;
		double z1 = 0.0, z2 = 0.0;

		void reset() noexcept { z1 = z2 = 0.0; }

		void setCoeffs(double nb0, double nb1, double nb2, double na1, double na2) noexcept
		{
			b0 = nb0; b1 = nb1; b2 = nb2; a1 = na1; a2 = na2;
		}

		double process(double x) noexcept
		{
			const double y = b0 * x + z1;
			z1 = b1 * x - a1 * y + z2;
			z2 = b2 * x - a2 * y;
			if (!std::isfinite(z1) || std::abs(z1) < 1e-25) { z1 = 0.0; }
			if (!std::isfinite(z2) || std::abs(z2) < 1e-25) { z2 = 0.0; }
			return y;
		}
	};

	struct LinkwitzRiley4Channel
	{
		// Stage 1: f2 split (LP4 + HP4)
		BiquadD f2Lp1, f2Lp2;
		BiquadD f2Hp1, f2Hp2;
		// Phase alignment allpasses (AP2 at f3 for low half, AP2 at f1 for high half)
		BiquadD apF3;
		BiquadD apF1;
		// Stage 2a: f1 split of low half (Sub + Low-Mid)
		BiquadD f1Lp1, f1Lp2;
		BiquadD f1Hp1, f1Hp2;
		// Stage 2b: f3 split of high half (High-Mid + Air)
		BiquadD f3Lp1, f3Lp2;
		BiquadD f3Hp1, f3Hp2;

		void reset() noexcept
		{
			f2Lp1.reset(); f2Lp2.reset(); f2Hp1.reset(); f2Hp2.reset();
			apF3.reset(); apF1.reset();
			f1Lp1.reset(); f1Lp2.reset(); f1Hp1.reset(); f1Hp2.reset();
			f3Lp1.reset(); f3Lp2.reset(); f3Hp1.reset(); f3Hp2.reset();
		}

		void split(double x, std::array<float, kNumBands>& out) noexcept
		{
			const double lowHalf = f2Lp2.process(f2Lp1.process(x));
			const double highHalf = f2Hp2.process(f2Hp1.process(x));

			const double lowAligned = apF3.process(lowHalf);
			const double highAligned = apF1.process(highHalf);

			out[0] = static_cast<float>(f1Lp2.process(f1Lp1.process(lowAligned)));
			out[1] = static_cast<float>(f1Hp2.process(f1Hp1.process(lowAligned)));
			out[2] = static_cast<float>(f3Lp2.process(f3Lp1.process(highAligned)));
			out[3] = static_cast<float>(f3Hp2.process(f3Hp1.process(highAligned)));
		}
	};

	void resetStereoizerState() noexcept
	{
		for (auto& bp : m_spectralBp)
		{
			bp.reset();
		}
		m_spectralApZ.fill(0.0f);
		m_spectralHpState = 0.0f;

		m_pitchBufL.fill(0.0f);
		m_pitchBufR.fill(0.0f);
		m_pitchWriteIdx = 0;
		m_pitchPhaseL = 0.0f;
		m_pitchPhaseR = 0.37f;
		m_pitchHpL = 0.0f;
		m_pitchHpR = 0.0f;

		m_envFast = 0.0f;
		m_envSlow = 0.0f;
		m_sustainSmooth = 1.0f;
		m_sustainApZ.fill(0.0f);
	}

	static void calcButterworthLP(double freqHz, double sr, BiquadD& dst) noexcept
	{
		const double w0 = 2.0 * std::numbers::pi * freqHz / sr;
		const double cosW0 = std::cos(w0);
		const double alpha = std::sin(w0) / std::numbers::sqrt2;
		const double a0 = 1.0 + alpha;
		const double b0 = ((1.0 - cosW0) * 0.5) / a0;
		const double b1 = (1.0 - cosW0) / a0;
		const double b2 = b0;
		const double a1 = (-2.0 * cosW0) / a0;
		const double a2 = (1.0 - alpha) / a0;
		dst.setCoeffs(b0, b1, b2, a1, a2);
	}

	static void calcButterworthHP(double freqHz, double sr, BiquadD& dst) noexcept
	{
		const double w0 = 2.0 * std::numbers::pi * freqHz / sr;
		const double cosW0 = std::cos(w0);
		const double alpha = std::sin(w0) / std::numbers::sqrt2;
		const double a0 = 1.0 + alpha;
		const double b0 = ((1.0 + cosW0) * 0.5) / a0;
		const double b1 = (-(1.0 + cosW0)) / a0;
		const double b2 = b0;
		const double a1 = (-2.0 * cosW0) / a0;
		const double a2 = (1.0 - alpha) / a0;
		dst.setCoeffs(b0, b1, b2, a1, a2);
	}

	static void calcButterworthAP2(double freqHz, double sr, BiquadD& dst) noexcept
	{
		const double w0 = 2.0 * std::numbers::pi * freqHz / sr;
		const double cosW0 = std::cos(w0);
		const double alpha = std::sin(w0) / std::numbers::sqrt2;
		const double a0 = 1.0 + alpha;
		const double b0 = (1.0 - alpha) / a0;
		const double b1 = (-2.0 * cosW0) / a0;
		const double b2 = 1.0; // (1 + alpha) / (1 + alpha)
		const double a1 = b1;
		const double a2 = b0;
		dst.setCoeffs(b0, b1, b2, a1, a2);
	}

	static void calcBandpass(double freqHz, double q, double sr, BiquadD& dst) noexcept
	{
		const double clampedF = std::clamp(freqHz, 20.0, sr * 0.45);
		const double w0 = 2.0 * std::numbers::pi * clampedF / sr;
		const double cosW0 = std::cos(w0);
		const double alpha = std::sin(w0) / (2.0 * std::max(0.25, q));
		const double a0 = 1.0 + alpha;
		const double b0 = alpha / a0;
		const double b1 = 0.0;
		const double b2 = -alpha / a0;
		const double a1 = (-2.0 * cosW0) / a0;
		const double a2 = (1.0 - alpha) / a0;
		dst.setCoeffs(b0, b1, b2, a1, a2);
	}

	template <size_t N>
	static float readRingLinear(const std::array<float, N>& ring, int writeIdx, float delaySamples, int mask) noexcept
	{
		const float clamped = std::clamp(delaySamples, 0.0f, static_cast<float>(N - 2));
		const int dInt = static_cast<int>(clamped);
		const float frac = clamped - static_cast<float>(dInt);
		const int idx0 = (writeIdx - dInt) & mask;
		const int idx1 = (idx0 - 1) & mask;
		return ring[idx0] + frac * (ring[idx1] - ring[idx0]);
	}

	void updateSampleRateCoeffs(double sr) noexcept
	{
		if (std::abs(sr - m_lastBlockSr) < 1e-3) { return; }
		m_lastBlockSr = sr;
		const float srf = static_cast<float>(sr);

		m_smoothAlpha = 1.0f - std::exp(-1.0f / std::max(1.0f, 0.012f * srf));
		m_fastSwitchAlpha = 1.0f - std::exp(-1.0f / std::max(1.0f, 0.006f * srf));
		m_pitchWindow = std::max(256.0f, 0.023f * srf);
		m_preDelayL = 0.007f * srf;
		m_preDelayR = 0.013f * srf;
		m_pitchHpCoeff = std::exp(-2.0f * std::numbers::pi_v<float> * 160.0f / srf);
		m_fastAtk = 1.0f - std::exp(-1.0f / std::max(1.0f, 0.0012f * srf));
		m_fastRel = 1.0f - std::exp(-1.0f / std::max(1.0f, 0.014f * srf));
		m_slowAtk = 1.0f - std::exp(-1.0f / std::max(1.0f, 0.024f * srf));
		m_slowRel = 1.0f - std::exp(-1.0f / std::max(1.0f, 0.160f * srf));
		m_sustAlpha = 1.0f - std::exp(-1.0f / std::max(1.0f, 0.004f * srf));
		m_erLpfCoeff = 1.0f - std::exp(-2.0f * std::numbers::pi_v<float> * std::min(4500.0f, srf * 0.35f) / srf);
		m_erTapL = {0.0043f * srf, 0.0097f * srf, 0.0151f * srf, 0.0218f * srf};
		m_erTapR = {0.0059f * srf, 0.0113f * srf, 0.0179f * srf, 0.0247f * srf};
		m_spectralHpCoeff = std::exp(-2.0f * std::numbers::pi_v<float> * 240.0f / srf);
		m_maxItdSamples = 0.00065f * srf;

		// Bilinear-warped 1st-order allpass coeffs from fixed acoustic corner Hz (SR-invariant phase spread)
		static constexpr std::array<double, 4> kApCornerHz = {480.0, 1250.0, 2900.0, 6400.0};
		static constexpr std::array<float, 4> kApSigns = {1.0f, -1.0f, 1.0f, -1.0f};
		for (size_t s = 0; s < 4; ++s)
		{
			const double fc = std::min(kApCornerHz[s], sr * 0.42);
			const double t = std::tan(std::numbers::pi * fc / sr);
			const float a = static_cast<float>(std::clamp((1.0 - t) / (1.0 + t), 0.10, 0.96));
			m_apCoeffs[s] = kApSigns[s] * a;
		}
	}

	void updateCrossoverCoeffs(double f1, double f2, double f3, double sr) noexcept
	{
		if (std::abs(sr - m_lastSr) < 1e-3 &&
			std::abs(f1 - m_lastX1) < 1e-2 &&
			std::abs(f2 - m_lastX2) < 1e-2 &&
			std::abs(f3 - m_lastX3) < 1e-2)
		{
			return;
		}
		m_lastSr = sr;
		m_lastX1 = f1;
		m_lastX2 = f2;
		m_lastX3 = f3;

		for (auto& ch : m_xover)
		{
			calcButterworthLP(f1, sr, ch.f1Lp1);
			calcButterworthLP(f1, sr, ch.f1Lp2);
			calcButterworthHP(f1, sr, ch.f1Hp1);
			calcButterworthHP(f1, sr, ch.f1Hp2);
			calcButterworthAP2(f1, sr, ch.apF1);

			calcButterworthLP(f2, sr, ch.f2Lp1);
			calcButterworthLP(f2, sr, ch.f2Lp2);
			calcButterworthHP(f2, sr, ch.f2Hp1);
			calcButterworthHP(f2, sr, ch.f2Hp2);

			calcButterworthLP(f3, sr, ch.f3Lp1);
			calcButterworthLP(f3, sr, ch.f3Lp2);
			calcButterworthHP(f3, sr, ch.f3Hp1);
			calcButterworthHP(f3, sr, ch.f3Hp2);
			calcButterworthAP2(f3, sr, ch.apF3);
		}
	}

	void updateSpectralCoeffs(double q, double sr) noexcept
	{
		if (std::abs(q - m_lastSpectralQ) < 1e-3 && std::abs(sr - m_lastSpectralSr) < 1e-3)
		{
			return;
		}
		m_lastSpectralQ = q;
		m_lastSpectralSr = sr;
		static constexpr std::array<double, kNumSpectralBands> kCenters = {
			260.0, 520.0, 1040.0, 2080.0, 4160.0, 8320.0
		};
		for (int k = 0; k < kNumSpectralBands; ++k)
		{
			calcBandpass(kCenters[k], q, sr, m_spectralBp[k]);
		}
	}

	// Stage A state
	std::array<BiquadD, kNumSpectralBands> m_spectralBp{};
	std::array<float, 2> m_spectralApZ{};
	float m_spectralHpState = 0.0f;

	std::array<float, kPitchBufSize> m_pitchBufL{};
	std::array<float, kPitchBufSize> m_pitchBufR{};
	int m_pitchWriteIdx = 0;
	float m_pitchPhaseL = 0.0f;
	float m_pitchPhaseR = 0.37f;
	float m_pitchHpL = 0.0f;
	float m_pitchHpR = 0.0f;

	float m_envFast = 0.0f;
	float m_envSlow = 0.0f;
	float m_sustainSmooth = 1.0f;
	std::array<float, 4> m_sustainApZ{};

	// Stage B state (2 channels: L, R)
	std::array<LinkwitzRiley4Channel, 2> m_xover{};

	// Stage C state (2D Psychoacoustic Stage Panner)
	std::array<float, kStageBufSize> m_stageBufL{};
	std::array<float, kStageBufSize> m_stageBufR{};
	int m_stageWriteIdx = 0;
	float m_shadowLState = 0.0f;
	float m_shadowRState = 0.0f;
	float m_airLState = 0.0f;
	float m_airRState = 0.0f;
	float m_erLpfL = 0.0f;
	float m_erLpfR = 0.0f;

	// Smoothed parameters
	bool m_smoothInit = false;
	StereoizerMode m_lastStereoizerMode = StereoizerMode::Off;
	float m_smoothStereoAmt = 0.0f;
	float m_smoothStageX = 0.0f;
	float m_smoothStageDepth = 0.0f;
	float m_smoothOutGain = 1.0f;
	float m_smoothShadowAlpha = 1.0f;
	float m_smoothAirAlpha = 1.0f;
	float m_smoothMidWeight = 1.0f;
	float m_smoothSideWeight = 1.0f;
	std::array<float, kNumBands> m_smoothWidth = {1.0f, 1.0f, 1.0f, 1.0f};
	std::array<float, kNumBands> m_smoothPanL = {1.0f, 1.0f, 1.0f, 1.0f};
	std::array<float, kNumBands> m_smoothPanR = {1.0f, 1.0f, 1.0f, 1.0f};
	std::array<float, kNumBands> m_smoothBandGain = {1.0f, 1.0f, 1.0f, 1.0f};

	// Cached SR-dependent constants
	double m_lastSr = -1.0;
	double m_lastX1 = -1.0;
	double m_lastX2 = -1.0;
	double m_lastX3 = -1.0;
	double m_lastSpectralQ = -1.0;
	double m_lastSpectralSr = -1.0;
	double m_lastBlockSr = -1.0;
	float m_smoothAlpha = 0.002f;
	float m_fastSwitchAlpha = 0.004f;
	float m_pitchWindow = 1024.0f;
	float m_preDelayL = 308.0f;
	float m_preDelayR = 573.0f;
	float m_pitchHpCoeff = 0.97f;
	float m_fastAtk = 0.02f;
	float m_fastRel = 0.002f;
	float m_slowAtk = 0.001f;
	float m_slowRel = 0.00014f;
	float m_sustAlpha = 0.005f;
	float m_erLpfCoeff = 0.45f;
	std::array<float, 4> m_erTapL = {190.0f, 428.0f, 666.0f, 961.0f};
	std::array<float, 4> m_erTapR = {260.0f, 498.0f, 789.0f, 1089.0f};
	float m_spectralHpCoeff = 0.96f;
	float m_maxItdSamples = 29.0f;
	std::array<float, 4> m_apCoeffs = {0.93f, -0.83f, 0.65f, -0.35f};

	// Lock-free atomic UI telemetry
	std::array<std::atomic<float>, kScopeSize> m_scopeL{};
	std::array<std::atomic<float>, kScopeSize> m_scopeR{};
	std::atomic<uint32_t> m_scopeWriteIdx{0u};
	std::atomic<float> m_correlation{1.0f};
	std::atomic<float> m_peakL{0.0f};
	std::atomic<float> m_peakR{0.0f};
	std::atomic<float> m_transientActivity{0.0f};
	std::array<std::atomic<float>, kNumBands> m_bandCorr{};
	std::array<std::atomic<float>, kNumBands> m_bandRms{};
};

} // namespace lmms

#endif // OPENLOOPS_STEREO_STAGE_DSP_H
