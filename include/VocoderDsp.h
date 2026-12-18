/*
 * VocoderDsp.h - Shared RT-safe 32-Band Channel Vocoder DSP Engine
 *                Supports Live Mic / Aux 3-4 Sidechain / Track->Sidechain / Internal Pitch-Tracked Carrier,
 *                Spectral Freeze, Formant Shift, Sibilance Clarity, Stereo Band Spread, & Paintable Band EQ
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

#ifndef OPENLOOPS_VOCODER_DSP_H
#define OPENLOOPS_VOCODER_DSP_H

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <numbers>

#include "LmmsCommonMacros.h"
#include "SampleFrame.h"

namespace lmms
{

enum class VocoderRoutingMode : int
{
	LiveMicToTrack = 0,
	SidechainToTrack = 1,
	TrackToSidechain = 2,
	InternalCarrier = 3
};

enum class VocoderCarrierWave : int
{
	SuperSaw = 0,
	Pulse = 1,
	ChordPad = 2,
	WhisperNoise = 3
};

enum class VocoderPitchMode : int
{
	AutoTrack = 0,
	FixedChord = 1
};

enum class VocoderChordType : int
{
	Unison = 0,
	OctaveFifth = 1,
	Major = 2,
	Minor = 3,
	Maj7 = 4,
	Min7 = 5,
	Sus4 = 6,
	Maj9 = 7,
	Min9 = 8
};

class VocoderDsp
{
public:
	static constexpr int kMaxBands = 32;
	static constexpr int kYinWin = 512;    // 32 ms @ ~16 kHz decimated rate
	static constexpr int kYinMaxLag = 256; // ~62.5 Hz @ ~16 kHz across all host SRs (44.1..192 kHz)
	static constexpr int kYinHop = 128;    // ~8 ms hop @ ~16 kHz

	static float sampleBandEqDb(const float* bandEqDb, int band, int numBands) noexcept LMMS_NONBLOCKING
	{
		if (!bandEqDb || numBands <= 0) { return 0.0f; }
		const int b = std::clamp(band, 0, numBands - 1);
		const int s0 = (b * kMaxBands) / numBands;
		const int s1 = std::min(kMaxBands, std::max(s0 + 1, ((b + 1) * kMaxBands) / numBands));
		float sum = 0.0f;
		int count = 0;
		for (int k = s0; k < s1; ++k)
		{
			const float raw = bandEqDb[k];
			sum += std::isfinite(raw) ? std::clamp(raw, -24.0f, 12.0f) : 0.0f;
			++count;
		}
		return (count > 0) ? (sum / static_cast<float>(count)) : 0.0f;
	}

	struct Params
	{
		int numBands = 16; // 8, 16, 24, or 32
		VocoderRoutingMode routingMode = VocoderRoutingMode::LiveMicToTrack;
		float formantShiftSemitones = 0.0f; // -12 .. +12
		float bandwidthQ = 1.6f;            // 0.5 .. 4.0 multiplier on natural band Q
		float attackMs = 8.0f;              // 1 .. 80 ms
		float releaseMs = 60.0f;            // 5 .. 500 ms
		float sibilanceAmount = 0.25f;      // 0 .. 1
		float stereoSpread = 0.35f;         // 0 .. 1
		float driveDb = 0.0f;               // 0 .. 18 dB
		float outputGainDb = 0.0f;          // -12 .. +12 dB
		float mix = 1.0f;                   // 0 .. 1
		bool freeze = false;

		// Built-in carrier parameters (active in InternalCarrier mode)
		VocoderCarrierWave carrierWave = VocoderCarrierWave::SuperSaw;
		VocoderPitchMode pitchMode = VocoderPitchMode::AutoTrack;
		int rootKey = 0; // 0=C .. 11=B
		VocoderChordType chordType = VocoderChordType::Major;
		float carrierDetune = 0.35f; // 0 .. 1
		int scaleType = 1;           // 0=Chromatic, 1=Major, 2=Minor, 3=Pentatonic, 4=Dorian

		// Optional 32-band paintable EQ gains (dB in -24..+12), nullptr = flat 0 dB
		const float* bandEqDb = nullptr;
	};

	VocoderDsp() { reset(); }

	void reset() noexcept LMMS_NONBLOCKING
	{
		for (int b = 0; b < kMaxBands; ++b)
		{
			m_modFilters[static_cast<size_t>(b)] = SvfBp2{};
			m_carFiltersL[static_cast<size_t>(b)] = SvfBp2{};
			m_carFiltersR[static_cast<size_t>(b)] = SvfBp2{};
			m_bandEnv[static_cast<size_t>(b)] = 0.0f;
			m_carEnv[static_cast<size_t>(b)] = 0.0f;
			m_modLevels[static_cast<size_t>(b)].store(0.0f, std::memory_order_relaxed);
			m_outLevels[static_cast<size_t>(b)].store(0.0f, std::memory_order_relaxed);
			m_bandCenterHz[static_cast<size_t>(b)].store(1000.0f, std::memory_order_relaxed);
		}
		m_cachedSr = 0.0;
		m_cachedBands = 0;
		m_cachedBw = -1.0f;
		m_cachedBlockSr = 0.0;
		m_cachedAtkMs = -1.0f;
		m_cachedRelMs = -1.0f;
		m_hfState = 0.0f;
		m_lfState = 0.0f;
		m_hfEnv = 0.0f;
		m_lfEnv = 0.0f;
		m_lastModIn = 0.0f;
		m_modPreEmphPrev = 0.0f;
		m_modAgcEnv = 0.0f;
		m_smoothAgcGain = 1.0f;
		m_carBrightLpL = 0.0f;
		m_carBrightLpR = 0.0f;
		m_yinLpState = 0.0f;
		m_yinDecimCounter = 0;
		m_yinRing.fill(0.0f);
		m_yinWindow.fill(0.0f);
		m_yinCmnd.fill(0.0f);
		m_yinWrite = 0;
		m_yinHop = 0;
		m_trackedMidiNote = 48.0f;
		m_smoothCarrierBaseHz = midiToHz(48.0f);
		m_targetCarrierBaseHz = m_smoothCarrierBaseHz;
		m_hasTrackedPitch = false;
		m_carrierPhases.fill(0.0);
		m_rng = 0x51A7F00Du;
		m_smoothInit = false;
		m_smoothMix = 1.0f;
		m_smoothOutGain = 1.0f;
		m_smoothDrive = 1.0f;
		m_smoothBandShift = 0.0f;
		m_smoothSibAmt = 0.25f;
		m_smoothFreezeSib = 1.0f;
		m_detectedPitchHz.store(0.0f, std::memory_order_relaxed);
		m_modInputPeak.store(0.0f, std::memory_order_relaxed);
		m_sibilanceActivity.store(0.0f, std::memory_order_relaxed);
		m_activeBands.store(16, std::memory_order_relaxed);
	}

	void processBlock(SampleFrame* trackBuf, const SampleFrame* auxBuf, int frames,
		double sampleRate, const Params& p) noexcept LMMS_NONBLOCKING
	{
		if (!trackBuf || frames <= 0) { return; }

		const double sr = (sampleRate >= 8000.0 && std::isfinite(sampleRate)) ? sampleRate : 44100.0;
		const float srF = static_cast<float>(sr);
		const int bands = sanitizeBandCount(p.numBands);
		const float bwQ = std::clamp(std::isfinite(p.bandwidthQ) ? p.bandwidthQ : 1.0f, 0.5f, 4.0f);
		updateFilterCoefficients(sr, bands, bwQ);
		updateBlockRateCoefficients(sr, p.attackMs, p.releaseMs);

		const float mixTarget = std::clamp(std::isfinite(p.mix) ? p.mix : 1.0f, 0.0f, 1.0f);
		const float sibTarget = std::clamp(std::isfinite(p.sibilanceAmount) ? p.sibilanceAmount : 0.35f, 0.0f, 1.0f);
		const float driveTarget = std::pow(10.0f, std::clamp(std::isfinite(p.driveDb) ? p.driveDb : 0.0f, 0.0f, 18.0f) / 20.0f);
		const float outGainTarget = std::pow(10.0f, std::clamp(std::isfinite(p.outputGainDb) ? p.outputGainDb : 0.0f, -12.0f, 12.0f) / 20.0f);
		const float totalSemitones = std::max(12.0f, 12.0f * std::log2(m_fMax / m_fMin));
		const float formantClamped = std::clamp(std::isfinite(p.formantShiftSemitones) ? p.formantShiftSemitones : 0.0f, -12.0f, 12.0f);
		const float bandShiftTarget = formantClamped * static_cast<float>(std::max(1, bands - 1)) / totalSemitones;
		const float freezeSibTarget = p.freeze ? 0.0f : 1.0f;

		if (!m_smoothInit)
		{
			m_smoothInit = true;
			m_smoothMix = mixTarget;
			m_smoothOutGain = outGainTarget;
			m_smoothDrive = driveTarget;
			m_smoothBandShift = bandShiftTarget;
			m_smoothSibAmt = sibTarget;
			m_smoothFreezeSib = freezeSibTarget;
		}

		// Quick idle check so silent tracks / unvoiced passages don't burn 96x 4th-order SVFs
		float inputTrackPeak = 0.0f;
		float inputAuxPeak = 0.0f;
		for (int i = 0; i < frames; ++i)
		{
			const float tl = trackBuf[i][0];
			const float tr = trackBuf[i][1];
			if (std::isfinite(tl)) { inputTrackPeak = std::max(inputTrackPeak, std::abs(tl)); }
			if (std::isfinite(tr)) { inputTrackPeak = std::max(inputTrackPeak, std::abs(tr)); }
		}
		if (auxBuf)
		{
			for (int i = 0; i < frames; ++i)
			{
				const float al = auxBuf[i][0];
				const float ar = auxBuf[i][1];
				if (std::isfinite(al)) { inputAuxPeak = std::max(inputAuxPeak, std::abs(al)); }
				if (std::isfinite(ar)) { inputAuxPeak = std::max(inputAuxPeak, std::abs(ar)); }
			}
		}

		float maxBandEnv = 0.0f;
		for (int b = 0; b < bands; ++b)
		{
			maxBandEnv = std::max(maxBandEnv, m_bandEnv[static_cast<size_t>(b)]);
		}

		const float meterDecay = std::exp(-static_cast<float>(frames) / (0.045f * srF));
		const float meterAttackBlend = 1.0f - meterDecay;

		if (!p.freeze && inputTrackPeak < 1e-6f && inputAuxPeak < 1e-6f
			&& maxBandEnv < 1e-6f && m_modAgcEnv < 1e-6f && m_hfEnv < 1e-6f)
		{
			// Completely silent: advance smoothers, decay UI meters, clear output, skip filterbank!
			m_smoothMix = mixTarget;
			m_smoothOutGain = outGainTarget;
			m_smoothDrive = driveTarget;
			m_smoothBandShift = bandShiftTarget;
			m_smoothSibAmt = sibTarget;
			m_smoothFreezeSib = freezeSibTarget;
			m_smoothAgcGain = 1.0f;

			for (int i = 0; i < frames; ++i)
			{
				trackBuf[i][0] = 0.0f;
				trackBuf[i][1] = 0.0f;
			}
			for (int b = 0; b < kMaxBands; ++b)
			{
				const size_t idx = static_cast<size_t>(b);
				const float prevMod = m_modLevels[idx].load(std::memory_order_relaxed);
				const float prevOut = m_outLevels[idx].load(std::memory_order_relaxed);
				const float nextMod = (prevMod > 1e-4f) ? (prevMod * meterDecay) : 0.0f;
				const float nextOut = (prevOut > 1e-4f) ? (prevOut * meterDecay) : 0.0f;
				m_modLevels[idx].store(nextMod, std::memory_order_relaxed);
				m_outLevels[idx].store(nextOut, std::memory_order_relaxed);
			}
			m_activeBands.store(bands, std::memory_order_relaxed);
			m_modInputPeak.store(0.0f, std::memory_order_relaxed);
			m_sibilanceActivity.store(0.0f, std::memory_order_relaxed);
			if (p.routingMode != VocoderRoutingMode::InternalCarrier)
			{
				m_detectedPitchHz.store(0.0f, std::memory_order_relaxed);
			}
			return;
		}

		const float spread = std::clamp(std::isfinite(p.stereoSpread) ? p.stereoSpread : 0.35f, 0.0f, 1.0f);
		// Flat-summing alternating-polarity bank calibrated with carrier spectral leveling
		const float bandComp = 2.2f * std::sqrt(static_cast<float>(bands) / 16.0f);

		std::array<float, kMaxBands> eqLin{};
		std::array<float, kMaxBands> panL{};
		std::array<float, kMaxBands> panR{};
		std::array<float, kMaxBands> bandOutPeak{};
		std::array<float, kMaxBands> bandModPeak{};

		for (int b = 0; b < bands; ++b)
		{
			const size_t idx = static_cast<size_t>(b);
			const float db = sampleBandEqDb(p.bandEqDb, b, bands);
			eqLin[idx] = std::pow(10.0f, db / 20.0f);

			const float pan = ((b & 1) ? 1.0f : -1.0f) * spread * 0.72f;
			panL[idx] = 1.0f - std::max(0.0f, pan);
			panR[idx] = 1.0f + std::min(0.0f, pan);
		}

		// Precompute chord frequency multipliers once per block (zero std::pow inside sample loop!)
		std::array<int, 5> chordIntervals{};
		const int chordVoices = buildChordIntervals(p.chordType, chordIntervals);
		std::array<float, 5> chordMuls{};
		for (int v = 0; v < chordVoices; ++v)
		{
			chordMuls[static_cast<size_t>(v)] = std::pow(2.0f, static_cast<float>(chordIntervals[static_cast<size_t>(v)]) / 12.0f);
		}
		const float detuneRatio = std::clamp(p.carrierDetune, 0.0f, 1.0f) * 0.018f;
		const float fixedRootHz = midiToHz(static_cast<float>(48 + std::clamp(p.rootKey, 0, 11)));
		if (p.routingMode == VocoderRoutingMode::InternalCarrier)
		{
			if (p.pitchMode == VocoderPitchMode::FixedChord)
			{
				m_targetCarrierBaseHz = fixedRootHz;
			}
			else if (!m_hasTrackedPitch)
			{
				m_targetCarrierBaseHz = fixedRootHz;
			}
		}

		const float atkCoeff = m_atkCoeff;
		const float relCoeff = m_relCoeff;
		const float agcAtkCoeff = m_agcAtkCoeff;
		const float agcRelCoeff = m_agcRelCoeff;
		const float agcGainSmooth = m_agcGainSmooth;
		const float carAtkCoeff = m_carAtkCoeff;
		const float carRelCoeff = m_carRelCoeff;
		const float hfCutCoeff = m_hfCutCoeff;
		const float lfCutCoeff = m_lfCutCoeff;
		const float sibEnvCoeff = m_sibEnvCoeff;
		const float preEmphCoeff = m_preEmphCoeff;
		const float carBrightCoeff = m_carBrightCoeff;
		const float paramSmooth = m_paramSmoothCoeff;
		const float pitchSmooth = m_pitchSmoothCoeff;
		const int yinDecim = m_yinDecimFactor;
		const float yinLpCoeff = m_yinLpCoeff;
		const double yinSr = sr / static_cast<double>(yinDecim);

		float blockModPeak = 0.0f;
		float blockSibPeak = 0.0f;

		for (int i = 0; i < frames; ++i)
		{
			m_smoothMix += paramSmooth * (mixTarget - m_smoothMix);
			m_smoothOutGain += paramSmooth * (outGainTarget - m_smoothOutGain);
			m_smoothDrive += paramSmooth * (driveTarget - m_smoothDrive);
			m_smoothBandShift += paramSmooth * (bandShiftTarget - m_smoothBandShift);
			m_smoothSibAmt += paramSmooth * (sibTarget - m_smoothSibAmt);
			m_smoothFreezeSib += paramSmooth * (freezeSibTarget - m_smoothFreezeSib);

			const float trkL = std::isfinite(trackBuf[i][0]) ? trackBuf[i][0] : 0.0f;
			const float trkR = std::isfinite(trackBuf[i][1]) ? trackBuf[i][1] : 0.0f;
			const float auxL = (auxBuf && std::isfinite(auxBuf[i][0])) ? auxBuf[i][0] : 0.0f;
			const float auxR = (auxBuf && std::isfinite(auxBuf[i][1])) ? auxBuf[i][1] : 0.0f;

			float modL = 0.0f;
			float modR = 0.0f;
			float carL = 0.0f;
			float carR = 0.0f;

			switch (p.routingMode)
			{
				case VocoderRoutingMode::SidechainToTrack:
				case VocoderRoutingMode::LiveMicToTrack:
					modL = auxL;
					modR = auxR;
					carL = trkL;
					carR = trkR;
					break;
				case VocoderRoutingMode::TrackToSidechain:
					modL = trkL;
					modR = trkR;
					carL = auxL;
					carR = auxR;
					break;
				case VocoderRoutingMode::InternalCarrier:
					modL = trkL;
					modR = trkR;
					break;
			}

			const float modMono = 0.5f * (modL + modR);
			blockModPeak = std::max(blockModPeak, std::abs(modMono));

			// Feed decimated ~16 kHz YIN ring buffer whenever AutoTrack is active
			if (p.routingMode == VocoderRoutingMode::InternalCarrier)
			{
				if (p.pitchMode == VocoderPitchMode::AutoTrack)
				{
					m_yinLpState = flushDenormal(m_yinLpState + yinLpCoeff * (modMono - m_yinLpState));
					++m_yinDecimCounter;
					if (m_yinDecimCounter >= yinDecim)
					{
						m_yinDecimCounter = 0;
						m_yinRing[static_cast<size_t>(m_yinWrite)] = m_yinLpState;
						m_yinWrite = (m_yinWrite + 1) & (kYinWin - 1);
						++m_yinHop;
						if (m_yinHop >= kYinHop)
						{
							m_yinHop = 0;
							analyzeYinPitch(yinSr, p.scaleType, p.rootKey);
						}
					}
				}
				m_smoothCarrierBaseHz += pitchSmooth * (m_targetCarrierBaseHz - m_smoothCarrierBaseHz);
				synthesizeInternalCarrier(m_smoothCarrierBaseHz, chordMuls, chordVoices,
					p.carrierWave, detuneRatio, srF, carL, carR);
			}

			// 0. SR-invariant Vocal Pre-Emphasis + Soft-Knee Smoothed Modulator AGC
			const float preRaw = modMono - preEmphCoeff * m_modPreEmphPrev;
			m_modPreEmphPrev = flushDenormal(modMono);
			const float preAbs = std::abs(preRaw);
			const float agcCoeff = (preAbs > m_modAgcEnv) ? agcAtkCoeff : agcRelCoeff;
			m_modAgcEnv = flushDenormal(m_modAgcEnv + agcCoeff * (preAbs - m_modAgcEnv));
			const float agcGate = std::clamp((m_modAgcEnv - 0.0005f) * (1.0f / 0.0045f), 0.0f, 1.0f);
			const float rawAgcGain = std::clamp(0.45f / std::max(0.045f, m_modAgcEnv), 0.7f, 10.0f);
			const float targetAgcGain = 1.0f + agcGate * (rawAgcGain - 1.0f);
			m_smoothAgcGain += agcGainSmooth * (targetAgcGain - m_smoothAgcGain);
			const float preMod = preRaw * m_smoothAgcGain;

			// SR-invariant carrier harmonic brightening (1-pole high shelf ~2.5 kHz)
			m_carBrightLpL = flushDenormal(m_carBrightLpL + carBrightCoeff * (carL - m_carBrightLpL));
			m_carBrightLpR = flushDenormal(m_carBrightLpR + carBrightCoeff * (carR - m_carBrightLpR));
			const float brightCarL = carL + 0.65f * (carL - m_carBrightLpL);
			const float brightCarR = carR + 0.65f * (carR - m_carBrightLpR);

			// 1. Modulator Analysis Filter Bank + Envelope Follower
			for (int b = 0; b < bands; ++b)
			{
				const size_t idx = static_cast<size_t>(b);
				const float bp = tickSvfBp2(m_modFilters[idx], m_bandCoeffs[idx], preMod);
				if (!p.freeze)
				{
					const float envTarget = std::min(6.0f, std::abs(bp) * 2.8f);
					const float c = (envTarget > m_bandEnv[idx]) ? atkCoeff : relCoeff;
					m_bandEnv[idx] = flushDenormal(m_bandEnv[idx] + c * (envTarget - m_bandEnv[idx]));
				}
				bandModPeak[idx] = std::max(bandModPeak[idx], m_bandEnv[idx]);
			}

			// 2. Unvoiced / Sibilance Detector (1-pole 4.5 kHz HPF vs 1 kHz LPF)
			const float hp = hfCutCoeff * (m_hfState + modMono - m_lastModIn);
			m_hfState = flushDenormal(hp);
			m_lastModIn = modMono;
			m_lfState = flushDenormal(m_lfState + lfCutCoeff * (modMono - m_lfState));
			m_hfEnv = flushDenormal(m_hfEnv + sibEnvCoeff * (std::abs(hp) - m_hfEnv));
			m_lfEnv = flushDenormal(m_lfEnv + sibEnvCoeff * (std::abs(m_lfState) - m_lfEnv));
			const float unvoicedRatio = std::clamp((m_hfEnv / (m_lfEnv + 1e-4f) - 0.65f) * 0.9f, 0.0f, 1.0f);
			blockSibPeak = std::max(blockSibPeak, unvoicedRatio);

			// 3. Synthesis Bank with Alternating Band Polarity (+1/-1 eliminates 180-deg comb notches!),
			//    Per-Band Carrier Spectral Leveling ("Enhance"), Formant Shift, Paintable EQ, & Stereo Spread
			float wetL = 0.0f;
			float wetR = 0.0f;
			for (int b = 0; b < bands; ++b)
			{
				const size_t idx = static_cast<size_t>(b);
				const float srcPos = static_cast<float>(b) - m_smoothBandShift;
				const float modAmp = sampleInterpolatedEnv(srcPos, bands) * eqLin[idx];
				const float cL = tickSvfBp2(m_carFiltersL[idx], m_bandCoeffs[idx], brightCarL);
				const float cR = tickSvfBp2(m_carFiltersR[idx], m_bandCoeffs[idx], brightCarR);
				const float cAbs = 0.5f * (std::abs(cL) + std::abs(cR));
				const float cCoeff = (cAbs > m_carEnv[idx]) ? carAtkCoeff : carRelCoeff;
				m_carEnv[idx] = flushDenormal(m_carEnv[idx] + cCoeff * (cAbs - m_carEnv[idx]));
				const float carEnhance = std::clamp(0.18f / (m_carEnv[idx] + 0.020f), 0.55f, 5.0f);
				const float polarity = (b & 1) ? -1.0f : 1.0f;
				const float outL = cL * carEnhance * modAmp * panL[idx];
				const float outR = cR * carEnhance * modAmp * panR[idx];
				wetL += polarity * outL;
				wetR += polarity * outR;
				bandOutPeak[idx] = std::max(bandOutPeak[idx], 0.5f * (std::abs(outL) + std::abs(outR)) * bandComp);
			}

			wetL *= bandComp;
			wetR *= bandComp;

			// 4. Add Crisp Unvoiced Sibilance Clarity ("S", "T", "CH", "F" consonants) with click-free freeze fade
			if (m_smoothFreezeSib > 1e-4f && m_smoothSibAmt > 0.001f && unvoicedRatio > 0.01f)
			{
				const float sibGain = unvoicedRatio * m_smoothSibAmt * m_smoothFreezeSib
					* 1.45f * std::min(2.5f, m_smoothAgcGain * 0.5f);
				if (p.routingMode == VocoderRoutingMode::InternalCarrier)
				{
					const float nL = hp * 0.80f + fastRandSigned() * (m_hfEnv * 0.30f);
					const float nR = hp * 0.80f + fastRandSigned() * (m_hfEnv * 0.30f);
					wetL += nL * sibGain;
					wetR += nR * sibGain;
				}
				else
				{
					wetL += hp * sibGain;
					wetR += hp * sibGain;
				}
			}

			// 5. Drive Saturation + Output Gain + Soft Safety Limiter + Dry/Wet Blend (fast Padé tanh)
			if (m_smoothDrive > 1.005f)
			{
				wetL = fastTanh(wetL * m_smoothDrive);
				wetR = fastTanh(wetR * m_smoothDrive);
			}
			wetL *= m_smoothOutGain;
			wetR *= m_smoothOutGain;
			if (std::abs(wetL) > 0.95f) { wetL = 0.95f * fastTanh(wetL * (1.0f / 0.95f)); }
			if (std::abs(wetR) > 0.95f) { wetR = 0.95f * fastTanh(wetR * (1.0f / 0.95f)); }

			const float finalL = trkL * (1.0f - m_smoothMix) + wetL * m_smoothMix;
			const float finalR = trkR * (1.0f - m_smoothMix) + wetR * m_smoothMix;
			trackBuf[i][0] = std::isfinite(finalL) ? std::clamp(finalL, -4.0f, 4.0f) : 0.0f;
			trackBuf[i][1] = std::isfinite(finalR) ? std::clamp(finalR, -4.0f, 4.0f) : 0.0f;
		}

		// Update UI meter atomics cleanly (time-based decay invariant across buffer sizes & sample rates)
		for (int b = 0; b < kMaxBands; ++b)
		{
			const size_t idx = static_cast<size_t>(b);
			const float targetMod = (b < bands) ? std::clamp(bandModPeak[idx] * 1.4f, 0.0f, 1.0f) : 0.0f;
			const float targetOut = (b < bands) ? std::clamp(bandOutPeak[idx] * 1.4f, 0.0f, 1.0f) : 0.0f;
			const float prevMod = m_modLevels[idx].load(std::memory_order_relaxed);
			const float prevOut = m_outLevels[idx].load(std::memory_order_relaxed);
			m_modLevels[idx].store(targetMod > prevMod ? targetMod : prevMod * meterDecay + targetMod * meterAttackBlend, std::memory_order_relaxed);
			m_outLevels[idx].store(targetOut > prevOut ? targetOut : prevOut * meterDecay + targetOut * meterAttackBlend, std::memory_order_relaxed);
		}
		m_activeBands.store(bands, std::memory_order_relaxed);
		m_modInputPeak.store(std::clamp(blockModPeak, 0.0f, 1.0f), std::memory_order_relaxed);
		m_sibilanceActivity.store(std::clamp(blockSibPeak, 0.0f, 1.0f), std::memory_order_relaxed);
		if (p.routingMode == VocoderRoutingMode::InternalCarrier)
		{
			if (p.pitchMode == VocoderPitchMode::FixedChord)
			{
				m_detectedPitchHz.store(fixedRootHz, std::memory_order_relaxed);
			}
			else
			{
				m_detectedPitchHz.store(m_hasTrackedPitch ? m_smoothCarrierBaseHz : 0.0f, std::memory_order_relaxed);
			}
		}
		else
		{
			m_detectedPitchHz.store(0.0f, std::memory_order_relaxed);
		}
	}

	// ---- Lock-free UI telemetry ----
	int activeBands() const noexcept { return m_activeBands.load(std::memory_order_relaxed); }
	float modBandLevel(int band) const noexcept
	{
		if (band < 0 || band >= kMaxBands) { return 0.0f; }
		return m_modLevels[static_cast<size_t>(band)].load(std::memory_order_relaxed);
	}
	float outBandLevel(int band) const noexcept
	{
		if (band < 0 || band >= kMaxBands) { return 0.0f; }
		return m_outLevels[static_cast<size_t>(band)].load(std::memory_order_relaxed);
	}
	float bandCenterHz(int band) const noexcept
	{
		if (band < 0 || band >= kMaxBands) { return 1000.0f; }
		return m_bandCenterHz[static_cast<size_t>(band)].load(std::memory_order_relaxed);
	}
	float detectedPitchHz() const noexcept { return m_detectedPitchHz.load(std::memory_order_relaxed); }
	float modInputPeak() const noexcept { return m_modInputPeak.load(std::memory_order_relaxed); }
	float sibilanceActivity() const noexcept { return m_sibilanceActivity.load(std::memory_order_relaxed); }

	static int sanitizeBandCount(int raw) noexcept
	{
		if (raw <= 12) { return 8; }
		if (raw <= 20) { return 16; }
		if (raw <= 28) { return 24; }
		return 32;
	}

private:
	struct BandCoeffs
	{
		float a1 = 0.0f;
		float a2 = 0.0f;
		float a3 = 0.0f;
		float k = 0.25f;
	};

	struct SvfBp2
	{
		float ic1_1 = 0.0f;
		float ic2_1 = 0.0f;
		float ic1_2 = 0.0f;
		float ic2_2 = 0.0f;
	};

	static inline float flushDenormal(float x) noexcept
	{
		return (std::abs(x) < 1e-20f) ? 0.0f : x;
	}

	static inline float fastTanh(float x) noexcept
	{
		if (x >= 3.0f) { return 1.0f; }
		if (x <= -3.0f) { return -1.0f; }
		const float x2 = x * x;
		return x * (27.0f + x2) / (27.0f + 9.0f * x2);
	}

	static inline float tickStage(float& ic1eq, float& ic2eq, const BandCoeffs& c, float in) noexcept
	{
		const float v3 = in - ic2eq;
		const float v1 = c.a1 * ic1eq + c.a2 * v3;
		const float v2 = ic2eq + c.a2 * ic1eq + c.a3 * v3;
		ic1eq = flushDenormal(std::clamp(2.0f * v1 - ic1eq, -16.0f, 16.0f));
		ic2eq = flushDenormal(std::clamp(2.0f * v2 - ic2eq, -16.0f, 16.0f));
		return c.k * v1; // unity peak bandpass output
	}

	static inline float tickSvfBp2(SvfBp2& st, const BandCoeffs& c, float in) noexcept
	{
		const float s1 = tickStage(st.ic1_1, st.ic2_1, c, in);
		return tickStage(st.ic1_2, st.ic2_2, c, s1);
	}

	static inline float midiToHz(float midi) noexcept
	{
		return 440.0f * std::pow(2.0f, (midi - 69.0f) / 12.0f);
	}

	inline float fastRandSigned() noexcept
	{
		m_rng = m_rng * 1664525u + 1013904223u;
		return (static_cast<float>((m_rng >> 8) & 0xFFFFu) / 32767.5f) - 1.0f;
	}

	float sampleInterpolatedEnv(float srcIdx, int bands) const noexcept
	{
		if (srcIdx < -1.0f || srcIdx > static_cast<float>(bands)) { return 0.0f; }
		if (srcIdx < 0.0f)
		{
			return m_bandEnv[0] * (1.0f + srcIdx);
		}
		if (srcIdx >= static_cast<float>(bands - 1))
		{
			const float frac = srcIdx - static_cast<float>(bands - 1);
			return m_bandEnv[static_cast<size_t>(bands - 1)] * std::max(0.0f, 1.0f - frac);
		}
		const int i0 = static_cast<int>(srcIdx);
		const int i1 = std::min(bands - 1, i0 + 1);
		const float t = srcIdx - static_cast<float>(i0);
		return m_bandEnv[static_cast<size_t>(i0)] * (1.0f - t) + m_bandEnv[static_cast<size_t>(i1)] * t;
	}

	void updateBlockRateCoefficients(double sr, float attackMs, float releaseMs) noexcept
	{
		const float atkClamped = std::clamp(std::isfinite(attackMs) ? attackMs : 8.0f, 1.0f, 80.0f);
		const float relClamped = std::clamp(std::isfinite(releaseMs) ? releaseMs : 60.0f, 5.0f, 500.0f);
		const float srF = static_cast<float>(sr);

		if (std::abs(sr - m_cachedBlockSr) > 1e-3)
		{
			m_cachedBlockSr = sr;
			m_cachedAtkMs = -1.0f;
			m_cachedRelMs = -1.0f;
			m_agcAtkCoeff = 1.0f - std::exp(-1.0f / std::max(1.0f, srF * 0.008f));
			m_agcRelCoeff = 1.0f - std::exp(-1.0f / std::max(1.0f, srF * 0.160f));
			m_agcGainSmooth = 1.0f - std::exp(-1.0f / std::max(1.0f, srF * 0.004f));
			m_carAtkCoeff = 1.0f - std::exp(-1.0f / std::max(1.0f, srF * 0.018f));
			m_carRelCoeff = 1.0f - std::exp(-1.0f / std::max(1.0f, srF * 0.090f));
			m_hfCutCoeff = std::exp(-2.0f * std::numbers::pi_v<float> * std::min(4500.0f, srF * 0.35f) / srF);
			m_lfCutCoeff = 1.0f - std::exp(-2.0f * std::numbers::pi_v<float> * std::min(1000.0f, srF * 0.25f) / srF);
			m_sibEnvCoeff = 1.0f - std::exp(-1.0f / std::max(1.0f, srF * 0.006f));
			m_preEmphCoeff = std::exp(-2.0f * std::numbers::pi_v<float> * std::min(970.0f, srF * 0.25f) / srF);
			m_carBrightCoeff = 1.0f - std::exp(-2.0f * std::numbers::pi_v<float> * std::min(2500.0f, srF * 0.35f) / srF);
			m_paramSmoothCoeff = 1.0f - std::exp(-1.0f / std::max(1.0f, srF * 0.005f));
			m_pitchSmoothCoeff = 1.0f - std::exp(-1.0f / std::max(1.0f, srF * 0.014f));
			m_yinDecimFactor = std::max(1, static_cast<int>(std::lround(sr / 16000.0)));
			m_yinLpCoeff = 1.0f - std::exp(-2.0f * std::numbers::pi_v<float> * std::min(1500.0f, srF * 0.25f) / srF);
		}
		if (std::abs(atkClamped - m_cachedAtkMs) > 1e-4f)
		{
			m_cachedAtkMs = atkClamped;
			m_atkCoeff = 1.0f - std::exp(-1.0f / std::max(1.0f, srF * atkClamped * 0.001f));
		}
		if (std::abs(relClamped - m_cachedRelMs) > 1e-4f)
		{
			m_cachedRelMs = relClamped;
			m_relCoeff = 1.0f - std::exp(-1.0f / std::max(1.0f, srF * relClamped * 0.001f));
		}
	}

	void updateFilterCoefficients(double sr, int bands, float bwMul) noexcept
	{
		if (std::abs(sr - m_cachedSr) < 1e-3 && bands == m_cachedBands && std::abs(bwMul - m_cachedBw) < 1e-4f)
		{
			return;
		}
		const bool bandsChanged = (m_cachedBands != 0 && bands != m_cachedBands);
		m_cachedSr = sr;
		m_cachedBands = bands;
		m_cachedBw = bwMul;
		m_fMin = 80.0f;
		m_fMax = std::min(10000.0f, static_cast<float>(0.42 * sr));
		const float ratio = std::pow(m_fMax / m_fMin, 1.0f / static_cast<float>(std::max(1, bands - 1)));
		const float sqrtR = std::sqrt(ratio);
		// Optimal 4th-order (cascaded SVF) crossover Q for flat sum (~1.8 dB ripple) with alternating polarity
		const float baseQ = 0.82f / std::max(0.06f, sqrtR - 1.0f / sqrtR);
		const float q = std::clamp(baseQ * bwMul, 1.1f, 24.0f);
		const float k = 1.0f / q;

		for (int b = 0; b < bands; ++b)
		{
			const float fc = std::min(m_fMax, m_fMin * std::pow(ratio, static_cast<float>(b)));
			const float g = std::tan(std::numbers::pi_v<float> * fc / static_cast<float>(sr));
			const float a1 = 1.0f / (1.0f + g * (g + k));
			const float a2 = g * a1;
			const float a3 = g * a2;
			m_bandCoeffs[static_cast<size_t>(b)] = BandCoeffs{a1, a2, a3, k};
			m_bandCenterHz[static_cast<size_t>(b)].store(fc, std::memory_order_relaxed);
		}
		if (bandsChanged)
		{
			for (int b = 0; b < kMaxBands; ++b)
			{
				const size_t idx = static_cast<size_t>(b);
				m_modFilters[idx] = SvfBp2{};
				m_carFiltersL[idx] = SvfBp2{};
				m_carFiltersR[idx] = SvfBp2{};
				if (b >= bands)
				{
					m_bandEnv[idx] = 0.0f;
					m_carEnv[idx] = 0.0f;
				}
			}
		}
	}

	static int buildChordIntervals(VocoderChordType type, std::array<int, 5>& out) noexcept
	{
		switch (type)
		{
			case VocoderChordType::Unison:      out = {0, 0, 0, 0, 0}; return 1;
			case VocoderChordType::OctaveFifth: out = {0, 7, 12, 0, 0}; return 3;
			case VocoderChordType::Major:       out = {0, 4, 7, 12, 0}; return 4;
			case VocoderChordType::Minor:       out = {0, 3, 7, 12, 0}; return 4;
			case VocoderChordType::Maj7:        out = {0, 4, 7, 11, 0}; return 4;
			case VocoderChordType::Min7:        out = {0, 3, 7, 10, 0}; return 4;
			case VocoderChordType::Sus4:        out = {0, 5, 7, 12, 0}; return 4;
			case VocoderChordType::Maj9:        out = {0, 4, 7, 11, 14}; return 5;
			case VocoderChordType::Min9:        out = {0, 3, 7, 10, 14}; return 5;
		}
		out = {0, 4, 7, 12, 0};
		return 4;
	}

	static int snapMidiToScale(int midi, int scaleType, int rootKey) noexcept
	{
		if (scaleType <= 0) { return std::clamp(midi, 24, 96); }
		static constexpr int kMajorMask = (1 << 0) | (1 << 2) | (1 << 4) | (1 << 5) | (1 << 7) | (1 << 9) | (1 << 11);
		static constexpr int kMinorMask = (1 << 0) | (1 << 2) | (1 << 3) | (1 << 5) | (1 << 7) | (1 << 8) | (1 << 10);
		static constexpr int kPentaMask = (1 << 0) | (1 << 2) | (1 << 4) | (1 << 7) | (1 << 9);
		static constexpr int kDorianMask = (1 << 0) | (1 << 2) | (1 << 3) | (1 << 5) | (1 << 7) | (1 << 9) | (1 << 10);
		const int mask = (scaleType == 1) ? kMajorMask
			: (scaleType == 2) ? kMinorMask
			: (scaleType == 3) ? kPentaMask : kDorianMask;

		int best = midi;
		int bestDist = 12;
		for (int offset = -4; offset <= 4; ++offset)
		{
			const int cand = midi + offset;
			const int pc = ((cand - rootKey) % 12 + 12) % 12;
			if ((mask & (1 << pc)) != 0 && std::abs(offset) < bestDist)
			{
				bestDist = std::abs(offset);
				best = cand;
			}
		}
		return std::clamp(best, 24, 96);
	}

	void analyzeYinPitch(double yinSr, int scaleType, int rootKey) noexcept
	{
		float sumSq = 0.0f;
		for (int i = 0; i < kYinWin; ++i)
		{
			const float s = m_yinRing[static_cast<size_t>((m_yinWrite + i) & (kYinWin - 1))];
			m_yinWindow[static_cast<size_t>(i)] = s;
			sumSq += s * s;
		}
		const float rms = std::sqrt(sumSq / static_cast<float>(kYinWin));
		if (rms < 0.008f)
		{
			// Hold last tracked pitch across brief pauses/consonants so Internal Carrier doesn't jump to C3
			return;
		}

		const int minLag = std::max(10, static_cast<int>(yinSr / 950.0));
		const int maxLag = std::min(kYinMaxLag - 1, static_cast<int>(yinSr / 65.0));
		const int halfWin = kYinWin / 2;

		m_yinCmnd[0] = 1.0f;
		float runningSum = 0.0f;
		for (int tau = 1; tau <= maxLag; ++tau)
		{
			float d = 0.0f;
			for (int j = 0; j < halfWin; ++j)
			{
				const float delta = m_yinWindow[static_cast<size_t>(j)] - m_yinWindow[static_cast<size_t>(j + tau)];
				d += delta * delta;
			}
			runningSum += d;
			m_yinCmnd[static_cast<size_t>(tau)] = runningSum > 1e-12f
				? (d * static_cast<float>(tau) / runningSum)
				: 1.0f;
		}

		int bestTau = -1;
		for (int tau = minLag; tau < maxLag; ++tau)
		{
			if (m_yinCmnd[static_cast<size_t>(tau)] < 0.16f)
			{
				while (tau + 1 < maxLag && m_yinCmnd[static_cast<size_t>(tau + 1)] < m_yinCmnd[static_cast<size_t>(tau)])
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
				if (m_yinCmnd[static_cast<size_t>(tau)] < minVal)
				{
					minVal = m_yinCmnd[static_cast<size_t>(tau)];
					bestTau = tau;
				}
			}
		}

		if (bestTau <= 0) { return; }

		// Parabolic refinement
		float refinedTau = static_cast<float>(bestTau);
		if (bestTau > 1 && bestTau + 1 <= maxLag)
		{
			const float s0 = m_yinCmnd[static_cast<size_t>(bestTau - 1)];
			const float s1 = m_yinCmnd[static_cast<size_t>(bestTau)];
			const float s2 = m_yinCmnd[static_cast<size_t>(bestTau + 1)];
			const float denom = 2.0f * (2.0f * s1 - s2 - s0);
			if (std::abs(denom) > 1e-6f)
			{
				refinedTau += std::clamp((s2 - s0) / denom, -0.5f, 0.5f);
			}
		}

		const float hz = static_cast<float>(yinSr) / std::max(1.0f, refinedTau);
		if (hz < 65.0f || hz > 950.0f) { return; }

		const int rawMidi = static_cast<int>(std::lround(69.0f + 12.0f * std::log2(hz / 440.0f)));
		const int snappedMidi = snapMidiToScale(rawMidi, scaleType, std::clamp(rootKey, 0, 11));
		if (!m_hasTrackedPitch)
		{
			m_trackedMidiNote = static_cast<float>(snappedMidi);
			m_hasTrackedPitch = true;
			m_targetCarrierBaseHz = midiToHz(m_trackedMidiNote);
			m_smoothCarrierBaseHz = m_targetCarrierBaseHz;
		}
		else
		{
			m_trackedMidiNote += 0.45f * (static_cast<float>(snappedMidi) - m_trackedMidiNote);
			m_targetCarrierBaseHz = midiToHz(m_trackedMidiNote);
		}
	}

	void synthesizeInternalCarrier(float baseHz, const std::array<float, 5>& chordMuls, int voiceCount,
		VocoderCarrierWave wave, float detuneRatio, float srF, float& outL, float& outR) noexcept
	{
		if (wave == VocoderCarrierWave::WhisperNoise)
		{
			outL = fastRandSigned() * 0.45f;
			outR = fastRandSigned() * 0.45f;
			return;
		}

		float sumL = 0.0f;
		float sumR = 0.0f;
		const float invSr = 1.0f / srF;
		const float maxFreq = srF * 0.42f;
		const float norm = 1.0f / static_cast<float>(std::max(1, voiceCount));

		for (int v = 0; v < voiceCount; ++v)
		{
			const float freq = std::clamp(baseHz * chordMuls[static_cast<size_t>(v)], 30.0f, maxFreq);
			const size_t baseSlot = static_cast<size_t>(v * 3);

			if (wave == VocoderCarrierWave::SuperSaw)
			{
				const float dts[3] = {1.0f - detuneRatio, 1.0f, 1.0f + detuneRatio};
				for (int u = 0; u < 3; ++u)
				{
					double& ph = m_carrierPhases[baseSlot + static_cast<size_t>(u)];
					ph += static_cast<double>(freq * dts[u] * invSr);
					if (ph >= 1.0) { ph -= std::floor(ph); }
					const float saw = 2.0f * static_cast<float>(ph) - 1.0f;
					if (u == 0) { sumL += saw * 0.55f; }
					else if (u == 2) { sumR += saw * 0.55f; }
					else { sumL += saw * 0.4f; sumR += saw * 0.4f; }
				}
			}
			else if (wave == VocoderCarrierWave::Pulse)
			{
				double& ph = m_carrierPhases[baseSlot];
				ph += static_cast<double>(freq * invSr);
				if (ph >= 1.0) { ph -= std::floor(ph); }
				const float s = (ph < 0.25) ? 0.8f : -0.8f;
				sumL += s;
				sumR += s;
			}
			else // ChordPad: saw + sub octave pulse
			{
				double& ph0 = m_carrierPhases[baseSlot];
				double& ph1 = m_carrierPhases[baseSlot + 1];
				ph0 += static_cast<double>(freq * invSr);
				ph1 += static_cast<double>(freq * 0.5f * invSr);
				if (ph0 >= 1.0) { ph0 -= std::floor(ph0); }
				if (ph1 >= 1.0) { ph1 -= std::floor(ph1); }
				const float s = (2.0f * static_cast<float>(ph0) - 1.0f) * 0.6f + ((ph1 < 0.5) ? 0.4f : -0.4f);
				sumL += s;
				sumR += s;
			}
		}
		// Mix small touch of unvoiced high texture into harmonic carrier so high bands stay excited
		const float buzz = fastRandSigned() * 0.04f;
		outL = sumL * norm * 0.65f + buzz;
		outR = sumR * norm * 0.65f - buzz;
	}

	double m_cachedSr = 0.0;
	int m_cachedBands = 0;
	float m_cachedBw = -1.0f;
	float m_fMin = 80.0f;
	float m_fMax = 10000.0f;

	double m_cachedBlockSr = 0.0;
	float m_cachedAtkMs = -1.0f;
	float m_cachedRelMs = -1.0f;
	float m_atkCoeff = 0.005f;
	float m_relCoeff = 0.0005f;
	float m_agcAtkCoeff = 0.003f;
	float m_agcRelCoeff = 0.0002f;
	float m_agcGainSmooth = 0.005f;
	float m_carAtkCoeff = 0.001f;
	float m_carRelCoeff = 0.0003f;
	float m_hfCutCoeff = 0.55f;
	float m_lfCutCoeff = 0.12f;
	float m_sibEnvCoeff = 0.004f;
	float m_preEmphCoeff = 0.88f;
	float m_carBrightCoeff = 0.28f;
	float m_paramSmoothCoeff = 0.004f;
	float m_pitchSmoothCoeff = 0.0015f;
	int m_yinDecimFactor = 3;
	float m_yinLpCoeff = 0.18f;

	std::array<BandCoeffs, kMaxBands> m_bandCoeffs{};
	std::array<SvfBp2, kMaxBands> m_modFilters{};
	std::array<SvfBp2, kMaxBands> m_carFiltersL{};
	std::array<SvfBp2, kMaxBands> m_carFiltersR{};
	std::array<float, kMaxBands> m_bandEnv{};
	std::array<float, kMaxBands> m_carEnv{};

	float m_hfState = 0.0f;
	float m_lfState = 0.0f;
	float m_hfEnv = 0.0f;
	float m_lfEnv = 0.0f;
	float m_lastModIn = 0.0f;
	float m_modPreEmphPrev = 0.0f;
	float m_modAgcEnv = 0.0f;
	float m_smoothAgcGain = 1.0f;
	float m_carBrightLpL = 0.0f;
	float m_carBrightLpR = 0.0f;

	bool m_smoothInit = false;
	float m_smoothMix = 1.0f;
	float m_smoothOutGain = 1.0f;
	float m_smoothDrive = 1.0f;
	float m_smoothBandShift = 0.0f;
	float m_smoothSibAmt = 0.25f;
	float m_smoothFreezeSib = 1.0f;

	// Decimated pitch tracking & internal carrier state (zero allocations)
	float m_yinLpState = 0.0f;
	int m_yinDecimCounter = 0;
	std::array<float, kYinWin> m_yinRing{};
	std::array<float, kYinWin> m_yinWindow{};
	std::array<float, kYinMaxLag> m_yinCmnd{};
	int m_yinWrite = 0;
	int m_yinHop = 0;
	float m_trackedMidiNote = 48.0f;
	float m_smoothCarrierBaseHz = 130.8128f;
	float m_targetCarrierBaseHz = 130.8128f;
	bool m_hasTrackedPitch = false;
	std::array<double, 15> m_carrierPhases{};
	uint32_t m_rng = 0x51A7F00Du;

	// UI lock-free telemetry
	std::array<std::atomic<float>, kMaxBands> m_modLevels{};
	std::array<std::atomic<float>, kMaxBands> m_outLevels{};
	std::array<std::atomic<float>, kMaxBands> m_bandCenterHz{};
	std::atomic<float> m_detectedPitchHz{0.0f};
	std::atomic<float> m_modInputPeak{0.0f};
	std::atomic<float> m_sibilanceActivity{0.0f};
	std::atomic<int> m_activeBands{16};
};

} // namespace lmms

#endif // OPENLOOPS_VOCODER_DSP_H
