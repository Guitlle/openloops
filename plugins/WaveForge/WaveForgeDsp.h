/*
 * WaveForgeDsp.h - RT-safe Dual-Oscillator Wavetable Synthesizer Engine
 *                  Band-limited mipmapped wavetables, 8 Phase/Spectral Warp modes,
 *                  Stereo Unison, 2D Morph Pad, 8-Step Tempo-Synced Wave Sequencer,
 *                  ZDF Multi-Mode/Formant Filter, and Audio-to-Wavetable Forge.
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

#ifndef OPENLOOPS_WAVEFORGE_DSP_H
#define OPENLOOPS_WAVEFORGE_DSP_H

#include "WaveForgeTypes.h"
#include "WaveForgeBuilders.h"

namespace lmms
{

// ============================================================================
// Pure RT-safe Polyphonic / Mono / Legato Wavetable Synth DSP Engine
// ============================================================================
class WaveForgeDsp
{
public:
	static constexpr int kMaxVoices = 16;
	static constexpr int kMaxUnison = 8;
	static constexpr int kSeqMaxSteps = 8;
	static constexpr int kScopeSize = 64;
	static constexpr int kModMatrixSlots = 8;
	static constexpr int kHarmonicCount = 32;
	static constexpr int kCombMaxDelay = 8192;
	static constexpr int kMacroCount = 4;
	static constexpr int kMaxGrainsPerOsc = 12;
	static constexpr int kHannTableSize = 256;
	static constexpr int kVisGrains = 8;

	struct LfoParams
	{
		WaveForgeLfoShape shape = WaveForgeLfoShape::Sine;
		bool sync = true;
		float rateHz = 2.0f;       // 0.05..30 Hz
		int rateSyncIdx = 3;       // 0=1/1, 1=1/2, 2=1/4, 3=1/4T, 4=1/8, 5=1/8T, 6=1/16, 7=1/16T, 8=1/32
		bool retrigger = true;
	};

	struct ModSlot
	{
		WaveForgeModSource source = WaveForgeModSource::None;
		WaveForgeModDest dest = WaveForgeModDest::None;
		float amount = 0.0f;       // -1..+1
	};

	struct Params
	{
		// Oscillator A
		WaveForgeOscEngine oscAEngine = WaveForgeOscEngine::Wavetable;
		WaveForgeGranularMode oscAGranMode = WaveForgeGranularMode::Smooth;
		WaveForgeSamplerMode oscASamplerMode = WaveForgeSamplerMode::OneShot;
		const WaveForgeWavetableBank* bankA = nullptr;
		const WaveForgeGranularSample* granularA = nullptr;
		float oscAPos = 0.2f;       // 0..1 (WT frame, Granular center, or Sampler start/scrub pos)
		WaveForgeWarpMode oscAWarpMode = WaveForgeWarpMode::Off;
		float oscAWarpAmt = 0.0f;   // 0..1 (WT warp, Granular grain size, or Sampler window length)
		int oscAOctave = 0;         // -2..+2
		int oscASemi = 0;           // -12..+12
		int oscAUnison = 1;         // 1..8 (WT/Sampler unison or Granular density)
		float oscADetune = 0.25f;   // 0..1 (WT detune, Granular spray, or Sampler loop xfade)
		float oscASpread = 0.65f;   // 0..1
		float oscABlend = 0.75f;    // 0..1 (center vs side voices)
		float oscAPhaseRand = 0.85f;// 0..1 (WT phase rand, Granular jitter, or Sampler tape inertia)
		bool oscABypassFilter = false;
		float oscALevel = 0.85f;    // 0..2
		float oscASampleStart = 0.0f;  // 0..1 (GRN & SMP slice start)
		float oscASampleEnd = 1.0f;    // 0..1 (GRN & SMP slice end)
		float oscASampleGainDb = 0.0f; // -18..+24 dB (GRN & SMP slice gain trim)
		float oscASamplePitch = 0.0f;  // -24..+24 st (GRN & SMP pitch & fine tune)
		float oscAGrainEdge = 0.0f;    // 0..1 (GRN Tukey grain window hardness: 0=Hann, 1=Flat-Top)
		WaveForgeSpectralParams oscASpec{};

		// Oscillator B
		WaveForgeOscEngine oscBEngine = WaveForgeOscEngine::Wavetable;
		WaveForgeGranularMode oscBGranMode = WaveForgeGranularMode::Smooth;
		WaveForgeSamplerMode oscBSamplerMode = WaveForgeSamplerMode::OneShot;
		const WaveForgeWavetableBank* bankB = nullptr;
		const WaveForgeGranularSample* granularB = nullptr;
		float oscBPos = 0.5f;       // 0..1 (WT frame, Granular center, or Sampler start/scrub pos)
		WaveForgeWarpMode oscBWarpMode = WaveForgeWarpMode::Off;
		float oscBWarpAmt = 0.0f;   // 0..1 (WT warp, Granular grain size, or Sampler window length)
		int oscBOctave = 0;         // -2..+2
		int oscBSemi = 0;           // -12..+12
		int oscBUnison = 1;         // 1..8 (WT/Sampler unison or Granular density)
		float oscBDetune = 0.25f;   // 0..1 (WT detune, Granular spray, or Sampler loop xfade)
		float oscBSpread = 0.65f;   // 0..1
		float oscBBlend = 0.75f;    // 0..1
		float oscBPhaseRand = 0.85f;// 0..1 (WT phase rand, Granular jitter, or Sampler tape inertia)
		bool oscBBypassFilter = false;
		float oscBLevel = 0.45f;    // 0..2
		float oscBSampleStart = 0.0f;  // 0..1 (GRN & SMP slice start)
		float oscBSampleEnd = 1.0f;    // 0..1 (GRN & SMP slice end)
		float oscBSampleGainDb = 0.0f; // -18..+24 dB (GRN & SMP slice gain trim)
		float oscBSamplePitch = 0.0f;  // -24..+24 st (GRN & SMP pitch & fine tune)
		float oscBGrainEdge = 0.0f;    // 0..1 (GRN Tukey grain window hardness: 0=Hann, 1=Flat-Top)
		WaveForgeSpectralParams oscBSpec{};

		// Sub & Noise / Attack Transient
		float subLevel = 0.2f;      // 0..1
		int subOctave = -1;         // -2..-1
		bool subBypassFilter = false;
		float noiseLevel = 0.0f;    // 0..1
		WaveForgeNoiseMode noiseMode = WaveForgeNoiseMode::Colored;
		bool noiseBypassFilter = false;
		const WaveForgeTransientSample* transientSample = nullptr;

		// 2D Morph Pad (automatable & ModulatorRack-targetable)
		float morphX = 0.5f;        // 0..1
		float morphY = 0.5f;        // 0..1
		WaveForgeMorphMode morphMode = WaveForgeMorphMode::Vector4Corner;

		// Tempo-Synced 8-Step Wave Sequencer (Bars or Breakpoint Curve MSEG mode)
		bool wseqEnabled = false;
		bool wseqCurveMode = false;
		int wseqSteps = 8;          // 2..8
		int wseqRateIdx = 3;        // 0=1/1, 1=1/2, 2=1/4, 3=1/8, 4=1/8T, 5=1/16, 6=1/32
		float wseqGlide = 0.25f;    // 0..1
		WaveForgeSeqTarget wseqTarget = WaveForgeSeqTarget::OscABPos;
		std::array<float, kSeqMaxSteps> wseqWave = {0.1f, 0.35f, 0.7f, 0.45f, 0.9f, 0.6f, 0.25f, 0.8f};
		std::array<float, kSeqMaxSteps> wseqPitch = {0.0f, 0.0f, 7.0f, 0.0f, 12.0f, 7.0f, 0.0f, 5.0f};
		const WaveForgeSeqCurve* wseqCurve = nullptr;

		// ZDF Multi-Mode / Formant / Comb Filter & Drive
		WaveForgeFilterMode filterMode = WaveForgeFilterMode::Lp24;
		float filterCutoffHz = 6500.0f; // 20..20000
		float filterRes = 0.2f;         // 0..1
		float filterDriveDb = 0.0f;     // 0..18
		WaveForgeDriveMode filterDriveMode = WaveForgeDriveMode::Soft;
		bool filterDrivePost = false;
		float filterKeytrack = 0.35f;   // 0..1
		float filterEnvAmt = 0.35f;     // -1..+1

		// Amp Envelope (ENV 1)
		float ampAttackSec = 0.008f;
		float ampDecaySec = 0.35f;
		float ampSustain = 0.78f;
		float ampReleaseSec = 0.25f;
		float ampCurve = 0.0f;      // -1..+1

		// Mod/Filter Envelope (ENV 2)
		float modAttackSec = 0.005f;
		float modDecaySec = 0.45f;
		float modSustain = 0.25f;
		float modReleaseSec = 0.30f;
		float modCurve = 0.0f;      // -1..+1
		float modToPosA = 0.0f;     // -1..+1

		// Aux Per-Voice Envelope (ENV 3)
		float env3AttackSec = 0.002f;
		float env3DecaySec = 0.18f;
		float env3Sustain = 0.0f;
		float env3ReleaseSec = 0.15f;
		float env3Curve = 0.35f;    // -1..+1

		// 2 Per-Voice LFOs
		std::array<LfoParams, 2> lfo{};

		// 8-Slot Per-Voice Modulation Matrix
		std::array<ModSlot, kModMatrixSlots> modMatrix{};

		// 4 Named Performance Macros (0..1)
		std::array<float, kMacroCount> macros{0.0f, 0.0f, 0.0f, 0.0f};

		// Voice Mode & Portamento Glide
		WaveForgeVoiceMode voiceMode = WaveForgeVoiceMode::Poly;
		float glideMs = 0.0f;       // 0..1000 ms
		bool glideAlways = false;   // false = legato-only glide, true = always glide

		// Expressive MIDI performance state
		float modWheel = 0.0f;      // 0..1
		float aftertouch = 0.0f;    // 0..1

		// Master
		float masterGainDb = 0.0f;  // -24..+12
		float pitchBendSemis = 0.0f;
	};

	WaveForgeDsp() noexcept
	{
		for (int i = 0; i < kHannTableSize; ++i)
		{
			const float ph = (static_cast<float>(i) / static_cast<float>(kHannTableSize)) * 2.0f * std::numbers::pi_v<float>;
			m_hannTable[static_cast<size_t>(i)] = 0.5f * (1.0f - std::cos(ph));
		}
		m_hannTable[static_cast<size_t>(kHannTableSize)] = 0.0f;
		WaveForgeTableBuilder::buildDefaultTransient(m_defaultTransient, 44100.0);
		WaveForgeTableBuilder::buildDefaultGranularSample(m_defaultGranular, 44100.0);
		reset();
	}

	void reset() noexcept LMMS_NONBLOCKING
	{
		for (auto& v : m_voices) { v = Voice{}; }
		for (auto& h : m_heldStack) { h = HeldNote{}; }
		m_heldCount = 0;
		m_lastPlayedFreqHz = 0.0f;
		m_voiceMode = WaveForgeVoiceMode::Poly;
		m_glideMs = 0.0f;
		m_glideAlways = false;
		m_smoothMacros = {0.0f, 0.0f, 0.0f, 0.0f};
		m_smoothPitchBend = 0.0f;
		m_smoothModWheel = 0.0f;
		m_smoothAftertouch = 0.0f;
		m_smoothMasterLin = 0.42f;
		m_smoothCutLog = 12.666f;
		m_smoothRes = 0.2f;
		m_smoothInit = false;
		m_lastFilterMode = WaveForgeFilterMode::Lp24;
		m_seqPhase = 0.0;
		m_seqCurveSmooth = 0.5f;
		m_seqCurveSmoothInit = false;
		m_freeLfoPhase = {0.0f, 0.25f};
		m_phaseRandA = 0.85f;
		m_phaseRandB = 0.85f;
		m_voiceAgeCounter = 0;
		m_rng = 0x7A41C39Du;
		m_scopeWrite = 0;
		m_rtPreviewActive = false;
		m_rtPreviewSlot = 0;
		m_rtPreviewFramePos = 0.0;
		m_rtPreviewAge = 0;
		m_rtPreviewAckSeq.store(m_previewReqSeq.load(std::memory_order_relaxed), std::memory_order_relaxed);
		m_previewPlaying.store(false, std::memory_order_relaxed);
		m_previewPlayingSlot.store(-1, std::memory_order_relaxed);
		m_visPreviewPos.store(-1.0f, std::memory_order_relaxed);
		m_activeVoices.store(0, std::memory_order_relaxed);
		m_activeSeqStep.store(0, std::memory_order_relaxed);
		m_activeSeqPhaseNorm.store(0.0f, std::memory_order_relaxed);
		m_livePosA.store(0.2f, std::memory_order_relaxed);
		m_livePosB.store(0.5f, std::memory_order_relaxed);
		m_outputPeak.store(0.0f, std::memory_order_relaxed);
		for (auto& s : m_scope) { s.store(0.0f, std::memory_order_relaxed); }
		for (int g = 0; g < kVisGrains; ++g)
		{
			m_visGrainPosA[static_cast<size_t>(g)].store(0.0f, std::memory_order_relaxed);
			m_visGrainEnvA[static_cast<size_t>(g)].store(0.0f, std::memory_order_relaxed);
			m_visGrainPosB[static_cast<size_t>(g)].store(0.0f, std::memory_order_relaxed);
			m_visGrainEnvB[static_cast<size_t>(g)].store(0.0f, std::memory_order_relaxed);
		}
		m_visSamplerPosA.store(-1.0f, std::memory_order_relaxed);
		m_visSamplerPosB.store(-1.0f, std::memory_order_relaxed);
	}

	void setUnisonPhaseRandom(float phaseRandA, float phaseRandB) noexcept LMMS_NONBLOCKING
	{
		m_phaseRandA = std::clamp(std::isfinite(phaseRandA) ? phaseRandA : 0.85f, 0.0f, 1.0f);
		m_phaseRandB = std::clamp(std::isfinite(phaseRandB) ? phaseRandB : 0.85f, 0.0f, 1.0f);
	}

	void setVoiceConfig(WaveForgeVoiceMode mode, float glideMs, bool glideAlways) noexcept LMMS_NONBLOCKING
	{
		m_voiceMode = mode;
		m_glideMs = std::clamp(std::isfinite(glideMs) ? glideMs : 0.0f, 0.0f, 1000.0f);
		m_glideAlways = glideAlways;
	}

	void noteOn(uint32_t tag, float freqHz, float velocity, float pan) noexcept LMMS_NONBLOCKING
	{
		if (freqHz <= 1.0f || !std::isfinite(freqHz)) { return; }

		const float targetHz = std::clamp(freqHz, 12.0f, 18000.0f);
		const float vel = std::clamp(std::isfinite(velocity) ? velocity : 0.8f, 0.01f, 1.0f);
		const float pn = std::clamp(std::isfinite(pan) ? pan : 0.0f, -1.0f, 1.0f);
		const bool hadHeldNotes = (m_heldCount > 0);
		const float prevFreqHz = m_lastPlayedFreqHz;

		// Push onto fixed-capacity last-note-priority stack
		pushHeldNote(tag, targetHz, vel, pn);
		m_lastPlayedFreqHz = targetHz;

		if (m_voiceMode == WaveForgeVoiceMode::Mono || m_voiceMode == WaveForgeVoiceMode::Legato)
		{
			// Smoothly fade out any stray poly voices (slots 1..kMaxVoices-1) without clicking
			for (int i = 1; i < kMaxVoices; ++i)
			{
				if (m_voices[static_cast<size_t>(i)].active)
				{
					m_voices[static_cast<size_t>(i)].fastKill = true;
				}
			}

			Voice& v = m_voices[0];
			const bool voiceCurrentlyHeld = v.active && !v.fastKill && v.ampEnv.stage != EnvStage::Release && hadHeldNotes;
			const bool shouldGlide = (m_glideMs > 0.5f)
				&& (prevFreqHz > 1.0f)
				&& (m_glideAlways || voiceCurrentlyHeld);

			if (m_voiceMode == WaveForgeVoiceMode::Legato && voiceCurrentlyHeld)
			{
				// True Legato: keep oscillator phases & envelopes running; smoothly glide pitch
				v.tag = tag;
				v.velocity = vel;
				v.pan = pn;
				v.targetFreqHz = targetHz;
				v.targetLog2Freq = std::log2(targetHz);
				if (!shouldGlide)
				{
					v.baseFreqHz = targetHz;
					v.currentLog2Freq = v.targetLog2Freq;
				}
				return;
			}

			// Fresh attack or Mono retrigger (preserve current ampEnv level if already active to prevent zero-step click!)
			const float startHz = shouldGlide
				? (v.active ? v.baseFreqHz : prevFreqHz)
				: targetHz;
			initFreshVoice(v, 0, tag, startHz, targetHz, vel, pn, v.active);
			return;
		}

		// Polyphonic voice allocation: find free slot or steal quietest/releasing voice
		int slot = -1;
		for (int i = 0; i < kMaxVoices; ++i)
		{
			if (!m_voices[static_cast<size_t>(i)].active)
			{
				slot = i;
				break;
			}
		}
		if (slot < 0)
		{
			float bestScore = 1e9f;
			for (int i = 0; i < kMaxVoices; ++i)
			{
				const auto& v = m_voices[static_cast<size_t>(i)];
				const float score = (v.ampEnv.stage == EnvStage::Release || v.fastKill ? 0.0f : 10.0f) + v.ampEnv.level;
				if (score < bestScore)
				{
					bestScore = score;
					slot = i;
				}
			}
		}
		if (slot < 0) { slot = 0; }

		const bool polyGlide = (m_glideMs > 0.5f) && (prevFreqHz > 1.0f) && (m_glideAlways || hadHeldNotes);
		const float startHz = polyGlide ? prevFreqHz : targetHz;
		initFreshVoice(m_voices[static_cast<size_t>(slot)], slot, tag, startHz, targetHz, vel, pn, false);
	}

	void noteOff(uint32_t tag) noexcept LMMS_NONBLOCKING
	{
		removeHeldNote(tag);

		if (m_voiceMode == WaveForgeVoiceMode::Mono || m_voiceMode == WaveForgeVoiceMode::Legato)
		{
			Voice& v = m_voices[0];
			if (!v.active) { return; }

			// Releasing a non-top background held key must NOT disturb or retrigger the currently sounding note!
			if (v.tag != tag && m_heldCount > 0)
			{
				return;
			}

			if (m_heldCount > 0)
			{
				// Last-note priority: glide back to the most recent still-held key!
				const HeldNote& top = m_heldStack[static_cast<size_t>(m_heldCount - 1)];
				const bool shouldGlide = (m_glideMs > 0.5f);
				v.tag = top.tag;
				v.velocity = top.velocity;
				v.pan = top.pan;
				v.targetFreqHz = top.freqHz;
				v.targetLog2Freq = std::log2(top.freqHz);
				m_lastPlayedFreqHz = top.freqHz;
				if (!shouldGlide)
				{
					v.baseFreqHz = top.freqHz;
					v.currentLog2Freq = v.targetLog2Freq;
				}
				if (m_voiceMode == WaveForgeVoiceMode::Mono)
				{
					v.ampEnv.trigger();
					v.modEnv.trigger();
					v.env3.trigger();
				}
			}
			else if (v.ampEnv.stage != EnvStage::Release)
			{
				v.ampEnv.release();
				v.modEnv.release();
				v.env3.release();
			}
			return;
		}

		for (auto& v : m_voices)
		{
			if (v.active && v.tag == tag && v.ampEnv.stage != EnvStage::Release)
			{
				v.ampEnv.release();
				v.modEnv.release();
				v.env3.release();
			}
		}
	}

	void setVoiceFrequency(uint32_t tag, float freqHz) noexcept LMMS_NONBLOCKING
	{
		if (freqHz <= 1.0f || !std::isfinite(freqHz)) { return; }
		const float clamped = std::clamp(freqHz, 12.0f, 18000.0f);
		for (int i = 0; i < m_heldCount; ++i)
		{
			if (m_heldStack[static_cast<size_t>(i)].tag == tag)
			{
				m_heldStack[static_cast<size_t>(i)].freqHz = clamped;
			}
		}
		for (auto& v : m_voices)
		{
			if (v.active && v.tag == tag)
			{
				v.targetFreqHz = clamped;
				v.targetLog2Freq = std::log2(clamped);
				if (m_glideMs <= 0.5f)
				{
					v.baseFreqHz = clamped;
					v.currentLog2Freq = v.targetLog2Freq;
				}
			}
		}
	}

	void allNotesOff() noexcept LMMS_NONBLOCKING
	{
		m_heldCount = 0;
		for (auto& v : m_voices)
		{
			if (v.active)
			{
				v.ampEnv.release();
				v.modEnv.release();
				v.env3.release();
			}
		}
	}

	void allSoundOff() noexcept LMMS_NONBLOCKING
	{
		m_heldCount = 0;
		for (auto& v : m_voices)
		{
			if (v.active)
			{
				v.fastKill = true;
			}
		}
	}

	void render(
		SampleFrame* outBuf,
		int frames,
		double sampleRate,
		double bpm,
		const Params& p) noexcept LMMS_NONBLOCKING;

	// Lock-free Sample Slice Audition / Preview controls (GUI thread -> RT thread)
	void startPreview(int oscSlot, bool loop) noexcept LMMS_NONBLOCKING
	{
		const int s = std::clamp(oscSlot, 0, 1);
		m_previewLoop.store(loop, std::memory_order_relaxed);
		m_previewReqSlot.store(s, std::memory_order_relaxed);
		m_previewPlayingSlot.store(s, std::memory_order_relaxed);
		m_previewPlaying.store(true, std::memory_order_relaxed);
		m_previewReqSeq.fetch_add(1u, std::memory_order_release);
	}
	void stopPreview() noexcept LMMS_NONBLOCKING
	{
		m_previewReqSlot.store(-1, std::memory_order_relaxed);
		m_previewPlaying.store(false, std::memory_order_relaxed);
		m_previewPlayingSlot.store(-1, std::memory_order_relaxed);
		m_visPreviewPos.store(-1.0f, std::memory_order_relaxed);
		m_previewReqSeq.fetch_add(1u, std::memory_order_release);
	}
	void setPreviewLoop(bool loop) noexcept LMMS_NONBLOCKING
	{
		m_previewLoop.store(loop, std::memory_order_relaxed);
	}
	bool isPreviewPlaying() const noexcept { return m_previewPlaying.load(std::memory_order_relaxed); }
	int previewOscSlot() const noexcept { return m_previewPlayingSlot.load(std::memory_order_relaxed); }
	float visPreviewPos() const noexcept { return m_visPreviewPos.load(std::memory_order_relaxed); }
	bool hasPendingOrActivePreview() const noexcept
	{
		return m_previewPlaying.load(std::memory_order_relaxed)
			|| (m_previewReqSeq.load(std::memory_order_acquire) != m_rtPreviewAckSeq.load(std::memory_order_relaxed));
	}

	// Lock-free UI telemetry accessors
	int activeVoices() const noexcept { return m_activeVoices.load(std::memory_order_relaxed); }
	int activeSeqStep() const noexcept { return m_activeSeqStep.load(std::memory_order_relaxed); }
	float activeSeqPhaseNorm() const noexcept { return m_activeSeqPhaseNorm.load(std::memory_order_relaxed); }
	float livePosA() const noexcept { return m_livePosA.load(std::memory_order_relaxed); }
	float livePosB() const noexcept { return m_livePosB.load(std::memory_order_relaxed); }
	float outputPeak() const noexcept { return m_outputPeak.load(std::memory_order_relaxed); }
	float visSamplerPos(int oscSlot) const noexcept
	{
		return (oscSlot == 0)
			? m_visSamplerPosA.load(std::memory_order_relaxed)
			: m_visSamplerPosB.load(std::memory_order_relaxed);
	}
	float visGrainPos(int oscSlot, int idx) const noexcept
	{
		if (idx < 0 || idx >= kVisGrains) { return 0.0f; }
		return (oscSlot == 0)
			? m_visGrainPosA[static_cast<size_t>(idx)].load(std::memory_order_relaxed)
			: m_visGrainPosB[static_cast<size_t>(idx)].load(std::memory_order_relaxed);
	}
	float visGrainEnv(int oscSlot, int idx) const noexcept
	{
		if (idx < 0 || idx >= kVisGrains) { return 0.0f; }
		return (oscSlot == 0)
			? m_visGrainEnvA[static_cast<size_t>(idx)].load(std::memory_order_relaxed)
			: m_visGrainEnvB[static_cast<size_t>(idx)].load(std::memory_order_relaxed);
	}
	float scopeSample(int idx) const noexcept
	{
		return m_scope[static_cast<size_t>(idx & (kScopeSize - 1))].load(std::memory_order_relaxed);
	}
	float voiceFrequency(int slot) const noexcept
	{
		if (slot < 0 || slot >= kMaxVoices) { return 0.0f; }
		return m_voices[static_cast<size_t>(slot)].active ? m_voices[static_cast<size_t>(slot)].baseFreqHz : 0.0f;
	}

private:
	enum class EnvStage : int { Attack = 0, Decay = 1, Release = 2 };

	struct EnvCoeffs
	{
		float atkInc = 0.01f;
		float decInc = 0.001f;
		float sustain = 0.7f;
		float relInc = 0.001f;
		float atkK = 0.3f;
		bool atkConvex = false;
		float decK = 3.0f;
	};

	struct EnvState
	{
		EnvStage stage = EnvStage::Release;
		float pos = 0.0f;
		float startVal = 0.0f;
		float level = 0.0f;

		void trigger() noexcept LMMS_NONBLOCKING
		{
			stage = EnvStage::Attack;
			pos = 0.0f;
			startVal = level;
		}
		void release() noexcept LMMS_NONBLOCKING
		{
			stage = EnvStage::Release;
			pos = 0.0f;
			startVal = level;
		}
	};

	struct LfoState
	{
		float phase = 0.0f;
		float freeOffset = 0.0f;
		float shVal = 0.0f;
		float lastFreeWrap = 0.0f;
		float rateModOct = 0.0f;
	};

	struct MorphOffsets
	{
		float posAOff = 0.0f;
		float posBOff = 0.0f;
		float gainA = 1.0f;
		float gainB = 1.0f;
		float subScale = 1.0f;
		float warpOff = 0.0f;
		float cutOct = 0.0f;
	};

	struct Svf2
	{
		float ic1 = 0.0f;
		float ic2 = 0.0f;

		void reset() noexcept LMMS_NONBLOCKING
		{
			ic1 = 0.0f;
			ic2 = 0.0f;
		}

		void step(float x, float g, float k, float& lp, float& bp, float& hp) noexcept LMMS_NONBLOCKING
		{
			const float a1 = 1.0f / (1.0f + g * (g + k));
			const float a2 = g * a1;
			const float a3 = g * a2;
			const float v3 = x - ic2;
			const float v1 = a1 * ic1 + a2 * v3;
			const float v2 = ic2 + a2 * ic1 + a3 * v3;
			ic1 = 2.0f * v1 - ic1;
			ic2 = 2.0f * v2 - ic2;
			if (!std::isfinite(ic1) || std::abs(ic1) > 1e4f || std::abs(ic1) < 1e-20f) { ic1 = 0.0f; }
			if (!std::isfinite(ic2) || std::abs(ic2) > 1e4f || std::abs(ic2) < 1e-20f) { ic2 = 0.0f; }
			lp = v2;
			bp = v1;
			hp = x - k * v1 - v2;
		}
	};

	struct HeldNote
	{
		uint32_t tag = 0;
		float freqHz = 220.0f;
		float velocity = 0.8f;
		float pan = 0.0f;
	};

	struct Grain
	{
		bool active = false;
		double samplePos = 0.0;
		double sampleStep = 1.0;
		float envPhase = 0.0f;
		float envInc = 0.001f;
		float panL = 1.0f;
		float panR = 1.0f;
		float gain = 1.0f;
	};

	struct SamplerState
	{
		bool initialized = false;
		bool stopped = false;
		int ageSamples = 0;
		float startLatch = 0.0f;
		std::array<bool, kMaxUnison> voiceStopped{};
		std::array<bool, kMaxUnison> loopWrapped{};
		std::array<double, kMaxUnison> pos{};
		std::array<double, kMaxUnison> dir{1.0, 1.0, 1.0, 1.0, 1.0, 1.0, 1.0, 1.0};
		std::array<double, kMaxUnison> scrubVel{};
	};

	struct SpectralState
	{
		static constexpr int kPartials = WaveForgeGranularSample::kSpecPartials;
		bool initialized = false;
		int updateCounter = 0;
		uint32_t rng = 0x517cc1b7u;
		std::array<float, kPartials> phase{};
		std::array<float, kPartials> curFreqHz{};
		std::array<float, kPartials> tgtFreqHz{};
		std::array<float, kPartials> curAmp{};
		std::array<float, kPartials> tgtAmp{};
		std::array<float, kPartials> panL{};
		std::array<float, kPartials> panR{};
		std::array<float, kPartials> gate{};
		std::array<float, kPartials> driftHz{};
	};

	struct Voice
	{
		bool active = false;
		bool fastKill = false;
		uint32_t tag = 0;
		uint64_t age = 0;
		float baseFreqHz = 220.0f;
		float targetFreqHz = 220.0f;
		float currentLog2Freq = 7.78136f;
		float targetLog2Freq = 7.78136f;
		float velocity = 0.8f;
		float pan = 0.0f;

		std::array<float, kMaxUnison> phaseA{};
		std::array<float, kMaxUnison> phaseB{};
		std::array<Grain, kMaxGrainsPerOsc> grainsA{};
		std::array<Grain, kMaxGrainsPerOsc> grainsB{};
		float grainSpawnTimerA = 0.0f;
		float grainSpawnTimerB = 0.0f;
		SamplerState samplerA{};
		SamplerState samplerB{};
		SpectralState specA{};
		SpectralState specB{};
		float subPhase = 0.0f;
		float noiseLp = 0.0f;
		float pink0 = 0.0f;
		float pink1 = 0.0f;
		float pink2 = 0.0f;
		double transientPos = 0.0;

		EnvState ampEnv{};
		EnvState modEnv{};
		EnvState env3{};
		std::array<LfoState, 2> lfo{};

		Svf2 svfL1{}, svfL2{};
		Svf2 svfR1{}, svfR2{};

		// Per-voice fixed-size Comb filter delay lines (zero allocations)
		std::array<float, kCombMaxDelay> combL{};
		std::array<float, kCombMaxDelay> combR{};
		int combWrite = 0;
		float combLpL = 0.0f;
		float combLpR = 0.0f;
		bool combDirty = false;
	};

	static EnvCoeffs makeEnvCoeffs(
		float atkSec, float decSec, float sustain, float relSec, float curve, float srF) noexcept LMMS_NONBLOCKING
	{
		EnvCoeffs c;
		c.atkInc = 1.0f / std::max(1.0f, srF * std::clamp(atkSec, 0.001f, 5.0f));
		c.decInc = 1.0f / std::max(1.0f, srF * std::clamp(decSec, 0.005f, 8.0f));
		c.sustain = std::clamp(sustain, 0.0f, 1.0f);
		c.relInc = 1.0f / std::max(1.0f, srF * std::clamp(relSec, 0.005f, 10.0f));
		const float cv = std::clamp(std::isfinite(curve) ? curve : 0.0f, -1.0f, 1.0f);
		// Decay/Release curve: cv=0 -> smooth exponential (k=3), cv=+1 -> snappy pluck (k=12), cv=-1 -> linear-ish (k=0.25)
		c.decK = 3.0f * std::pow(4.0f, cv);
		// Attack curve: cv<0 -> fast punchy concave rise, cv>0 -> slow convex swell
		c.atkConvex = (cv > 0.05f);
		c.atkK = std::abs(cv) * 4.5f;
		return c;
	}

	static inline float rationalCurve(float t, float k) noexcept LMMS_NONBLOCKING
	{
		return (t * (1.0f + k)) / (1.0f + k * t);
	}

	static inline void stepEnv(EnvState& e, const EnvCoeffs& c) noexcept LMMS_NONBLOCKING
	{
		switch (e.stage)
		{
			case EnvStage::Attack:
			{
				e.pos += c.atkInc;
				if (e.pos >= 1.0f)
				{
					e.level = 1.0f;
					e.stage = EnvStage::Decay;
					e.pos = 0.0f;
					e.startVal = 1.0f;
				}
				else
				{
					const float shaped = c.atkConvex
						? (1.0f - rationalCurve(1.0f - e.pos, c.atkK))
						: rationalCurve(e.pos, c.atkK);
					e.level = e.startVal + (1.0f - e.startVal) * shaped;
				}
				break;
			}
			case EnvStage::Decay:
			{
				if (e.pos < 1.0f)
				{
					e.pos = std::min(1.0f, e.pos + c.decInc);
					const float shaped = rationalCurve(e.pos, c.decK);
					e.level = c.sustain + (e.startVal - c.sustain) * (1.0f - shaped);
				}
				else
				{
					e.level = c.sustain;
				}
				break;
			}
			case EnvStage::Release:
			{
				e.pos = std::min(1.0f, e.pos + c.relInc);
				const float shaped = rationalCurve(e.pos, c.decK);
				e.level = e.startVal * (1.0f - shaped);
				break;
			}
		}
	}

	static inline float evalLfoWave(float ph, WaveForgeLfoShape shape, float shVal) noexcept LMMS_NONBLOCKING
	{
		switch (shape)
		{
			case WaveForgeLfoShape::Sine:
				return std::sin(ph * 2.0f * std::numbers::pi_v<float>);
			case WaveForgeLfoShape::Triangle:
				return 1.0f - 4.0f * std::abs(ph - 0.5f);
			case WaveForgeLfoShape::SawUp:
				return 2.0f * ph - 1.0f;
			case WaveForgeLfoShape::SawDown:
				return 1.0f - 2.0f * ph;
			case WaveForgeLfoShape::Square:
				return (ph < 0.5f) ? 1.0f : -1.0f;
			case WaveForgeLfoShape::SampleHold:
				return shVal;
		}
		return 0.0f;
	}

	static inline MorphOffsets evalMorphOffsets(float mx, float my, WaveForgeMorphMode mode) noexcept LMMS_NONBLOCKING
	{
		MorphOffsets m;
		switch (mode)
		{
			case WaveForgeMorphMode::Vector4Corner:
			{
				const float dx = (mx - 0.5f) * 2.0f;
				const float dy = (my - 0.5f) * 2.0f;
				m.posAOff = dx * 0.35f - dy * 0.30f;
				m.posBOff = -dx * 0.25f - dy * 0.35f;
				m.gainA = std::clamp(1.0f - std::max(0.0f, dx) * 0.65f, 0.25f, 1.25f);
				m.gainB = std::clamp(1.0f + std::min(0.0f, dx) * 0.65f + std::max(0.0f, dx) * 0.35f, 0.25f, 1.35f);
				m.subScale = std::clamp(1.0f + dy * 0.65f, 0.3f, 1.65f);
				m.warpOff = std::max(0.0f, dx * 0.3f - dy * 0.25f);
				m.cutOct = -dy * 1.8f;
				break;
			}
			case WaveForgeMorphMode::WaveAxWaveB:
				m.posAOff = (mx - 0.5f);
				m.posBOff = (0.5f - my);
				break;
			case WaveForgeMorphMode::WarpXFilter:
				m.warpOff = (mx - 0.5f) * 0.9f;
				m.cutOct = (0.5f - my) * 5.0f;
				break;
		}
		return m;
	}

	static inline float fastTanh(float x) noexcept LMMS_NONBLOCKING
	{
		const float xc = std::clamp(x, -3.0f, 3.0f);
		const float x2 = xc * xc;
		return xc * (27.0f + x2) / (27.0f + 9.0f * x2);
	}

	static inline int fastCeilLog2Positive(float ratio) noexcept LMMS_NONBLOCKING
	{
		if (ratio <= 1.0f) { return 0; }
		const uint32_t bits = std::bit_cast<uint32_t>(ratio);
		const int exp = static_cast<int>((bits >> 23) & 0xFFu) - 127;
		const bool hasFrac = (bits & 0x007FFFFFu) != 0u;
		return exp + (hasFrac ? 1 : 0);
	}

	static inline float applyDrive(float x, float driveLin, float invNorm, WaveForgeDriveMode mode) noexcept LMMS_NONBLOCKING
	{
		switch (mode)
		{
			case WaveForgeDriveMode::Soft:
				return fastTanh(x * driveLin) * invNorm;
			case WaveForgeDriveMode::Tube:
			{
				// Asymmetric warm triode saturation (adds rich 2nd harmonics)
				const float d = x * driveLin;
				const float shaped = (d >= 0.0f) ? fastTanh(d * 1.18f) : fastTanh(d * 0.82f);
				return shaped * invNorm;
			}
			case WaveForgeDriveMode::Fold:
			{
				// Aggressive wavefolder for Tearout / Riddim / Acid grit
				return std::sin(std::clamp(x * driveLin * 1.15f, -18.0f, 18.0f)) * 0.92f;
			}
		}
		return x;
	}

	static void buildUnisonTable(
		int count, float detune, float spread, float blend,
		std::array<float, kMaxUnison>& detRatio,
		std::array<float, kMaxUnison>& panL,
		std::array<float, kMaxUnison>& panR) noexcept LMMS_NONBLOCKING
	{
		const float detSemi = std::clamp(detune, 0.0f, 1.0f) * 0.55f; // up to +-55 cents
		const float sp = std::clamp(spread, 0.0f, 1.0f);
		const float bl = std::clamp(std::isfinite(blend) ? blend : 0.75f, 0.0f, 1.0f);
		if (count <= 1)
		{
			detRatio[0] = 1.0f;
			panL[0] = 1.0f;
			panR[0] = 1.0f;
			return;
		}
		float energySq = 0.0f;
		std::array<float, kMaxUnison> weights{};
		for (int u = 0; u < count; ++u)
		{
			const float norm = (2.0f * static_cast<float>(u) / static_cast<float>(count - 1)) - 1.0f; // -1..+1
			detRatio[static_cast<size_t>(u)] = std::pow(2.0f, (norm * detSemi) / 12.0f);
			// Blend controls outer detuned voices vs center voice weight
			const float edge = std::abs(norm);
			const float w = (1.0f - edge * (1.0f - bl)) * 0.85f + 0.15f * bl;
			weights[static_cast<size_t>(u)] = w;
			energySq += w * w;
		}
		const float invNorm = 1.0f / std::sqrt(std::max(0.1f, energySq));
		for (int u = 0; u < count; ++u)
		{
			const float norm = (2.0f * static_cast<float>(u) / static_cast<float>(count - 1)) - 1.0f;
			const float p = norm * sp;
			const float w = weights[static_cast<size_t>(u)] * invNorm;
			panL[static_cast<size_t>(u)] = std::cos((p + 1.0f) * 0.25f * std::numbers::pi_v<float>) * 1.41421356f * w;
			panR[static_cast<size_t>(u)] = std::sin((p + 1.0f) * 0.25f * std::numbers::pi_v<float>) * 1.41421356f * w;
		}
	}

	static float sampleBankMip(
		const WaveForgeWavetableBank& bank, float phase01, float phaseInc, float framePos01) noexcept LMMS_NONBLOCKING
	{
		const float maxHarmonics = 0.45f / std::max(1e-6f, phaseInc);
		int mip = 0;
		if (maxHarmonics < 255.0f)
		{
			const float ratio = 256.0f / std::max(1.0f, maxHarmonics);
			mip = std::clamp(fastCeilLog2Positive(ratio), 0, WaveForgeWavetableBank::kNumMips - 1);
		}

		const float fScaled = std::clamp(framePos01, 0.0f, 1.0f) * static_cast<float>(WaveForgeWavetableBank::kNumFrames - 1);
		const int f0 = std::clamp(static_cast<int>(fScaled), 0, WaveForgeWavetableBank::kNumFrames - 1);
		const int f1 = std::min(f0 + 1, WaveForgeWavetableBank::kNumFrames - 1);
		const float fFrac = fScaled - static_cast<float>(f0);

		const float pWrap = phase01 - std::floor(phase01);
		const float idxF = pWrap * static_cast<float>(WaveForgeWavetableBank::kTableSize);
		const int i0 = static_cast<int>(idxF) & WaveForgeWavetableBank::kTableMask;
		const float sFrac = idxF - std::floor(idxF);

		const auto& tbl0 = bank.mips[static_cast<size_t>(f0)][static_cast<size_t>(mip)];
		const float v0 = tbl0[static_cast<size_t>(i0)] + (tbl0[static_cast<size_t>(i0 + 1)] - tbl0[static_cast<size_t>(i0)]) * sFrac;

		if (f1 == f0 || fFrac < 1e-4f) { return v0; }
		const auto& tbl1 = bank.mips[static_cast<size_t>(f1)][static_cast<size_t>(mip)];
		const float v1 = tbl1[static_cast<size_t>(i0)] + (tbl1[static_cast<size_t>(i0 + 1)] - tbl1[static_cast<size_t>(i0)]) * sFrac;
		return v0 + (v1 - v0) * fFrac;
	}

	static float evalOscSample(
		const WaveForgeWavetableBank& bank,
		float phase,
		float phaseInc,
		float pos01,
		WaveForgeWarpMode mode,
		float warpAmt,
		float oscBMod) noexcept LMMS_NONBLOCKING
	{
		const float amt = std::clamp(warpAmt, 0.0f, 1.0f);
		float wp = phase;
		float effInc = phaseInc;
		float envWindow = 1.0f;

		switch (mode)
		{
			case WaveForgeWarpMode::Off:
				break;
			case WaveForgeWarpMode::Pwm:
			{
				const float split = 0.5f - amt * 0.42f;
				wp = (phase < split)
					? (0.5f * phase / std::max(0.02f, split))
					: (0.5f + 0.5f * (phase - split) / std::max(0.02f, 1.0f - split));
				effInc *= (1.0f + amt * 2.5f);
				break;
			}
			case WaveForgeWarpMode::Bend:
			{
				const float k = 1.0f + amt * 3.0f;
				wp = std::pow(std::clamp(phase, 0.0f, 1.0f), k);
				effInc *= k;
				break;
			}
			case WaveForgeWarpMode::Sync:
			{
				const float ratio = 1.0f + amt * 4.5f;
				const float prod = phase * ratio;
				wp = prod - std::floor(prod);
				effInc *= ratio;
				envWindow = std::min(1.0f, std::min(phase * 16.0f, (1.0f - phase) * 16.0f));
				break;
			}
			case WaveForgeWarpMode::Formant:
			{
				const float ratio = 1.0f + amt * 5.0f;
				const float prod = phase * ratio;
				wp = prod - std::floor(prod);
				effInc *= ratio;
				envWindow = 0.5f - 0.5f * std::cos(phase * 2.0f * std::numbers::pi_v<float>);
				break;
			}
			case WaveForgeWarpMode::FmBtoA:
			{
				wp = phase + oscBMod * amt * 0.45f;
				effInc *= (1.0f + amt * 2.0f);
				break;
			}
			case WaveForgeWarpMode::Asym:
			{
				// Asymmetric phase skew: compresses one half-cycle and expands the other
				const float skew = amt * 0.38f;
				wp = phase + skew * std::sin(phase * 2.0f * std::numbers::pi_v<float>) * 0.35f;
				wp = std::clamp(wp - std::floor(wp), 0.0f, 0.9999f);
				effInc *= (1.0f + amt * 2.2f);
				break;
			}
			case WaveForgeWarpMode::Quantize:
			{
				// Phase staircase quantization (32 -> 4 steps for chiptune / riddim digital grit)
				const float steps = std::max(4.0f, 36.0f - amt * 32.0f);
				wp = std::floor(phase * steps) / steps;
				effInc *= (1.0f + amt * 1.5f);
				break;
			}
			case WaveForgeWarpMode::Fold:
			case WaveForgeWarpMode::RmBtoA:
				break;
		}

		float s = sampleBankMip(bank, wp, effInc, pos01) * envWindow;
		if (mode == WaveForgeWarpMode::Fold && amt > 0.001f)
		{
			const float gain = 1.0f + amt * 4.2f;
			s = std::sin(s * gain);
		}
		else if (mode == WaveForgeWarpMode::RmBtoA && amt > 0.001f)
		{
			const float ring = s * oscBMod;
			s = s * (1.0f - amt) + ring * amt * 1.35f;
		}
		else if (mode == WaveForgeWarpMode::Quantize && amt > 0.02f)
		{
			const float levels = std::max(3.0f, 24.0f - amt * 20.0f);
			s = std::round(s * levels) / levels;
		}
		return s;
	}

	static void processVoiceFilter(
		Voice& v, float& l, float& r, float cutHz, float res01, float srF, float combDampAlpha, WaveForgeFilterMode mode) noexcept LMMS_NONBLOCKING
	{
		if (mode == WaveForgeFilterMode::CombPos || mode == WaveForgeFilterMode::CombNeg)
		{
			v.combDirty = true;
			// Comb- (negative feedback) resonates at odd harmonics of sr / (2 * delay),
			// so halve the delay length to keep Comb- tuned in exact unison with Comb+ and CUTOFF.
			const float delayScale = (mode == WaveForgeFilterMode::CombNeg) ? 0.5f : 1.0f;
			const float delaySamples = std::clamp(
				(srF * delayScale) / std::max(24.0f, cutHz),
				2.0f,
				static_cast<float>(kCombMaxDelay - 3));
			const int dInt = static_cast<int>(delaySamples);
			const float dFrac = delaySamples - static_cast<float>(dInt);
			const int mask = kCombMaxDelay - 1;
			const int r0 = (v.combWrite - dInt) & mask;
			const int r1 = (r0 - 1) & mask;

			const float delL = v.combL[static_cast<size_t>(r0)]
				+ (v.combL[static_cast<size_t>(r1)] - v.combL[static_cast<size_t>(r0)]) * dFrac;
			const float delR = v.combR[static_cast<size_t>(r0)]
				+ (v.combR[static_cast<size_t>(r1)] - v.combR[static_cast<size_t>(r0)]) * dFrac;

			// Sample-rate-invariant HF damping inside feedback loop (~9 kHz)
			v.combLpL += combDampAlpha * (delL - v.combLpL);
			v.combLpR += combDampAlpha * (delR - v.combLpR);
			if (std::abs(v.combLpL) < 1e-18f) { v.combLpL = 0.0f; }
			if (std::abs(v.combLpR) < 1e-18f) { v.combLpR = 0.0f; }

			const float fbSign = (mode == WaveForgeFilterMode::CombPos) ? 1.0f : -1.0f;
			const float fb = fbSign * std::clamp(0.25f + res01 * 0.70f, 0.25f, 0.94f);
			const float inL = fastTanh((l + v.combLpL * fb) * 0.92f) * (1.0f / 0.92f);
			const float inR = fastTanh((r + v.combLpR * fb) * 0.92f) * (1.0f / 0.92f);

			v.combL[static_cast<size_t>(v.combWrite)] = std::isfinite(inL) ? inL : 0.0f;
			v.combR[static_cast<size_t>(v.combWrite)] = std::isfinite(inR) ? inR : 0.0f;
			v.combWrite = (v.combWrite + 1) & mask;

			l = inL * 0.72f;
			r = inR * 0.72f;
			return;
		}

		if (mode == WaveForgeFilterMode::Formant)
		{
			const float g1 = std::tan(std::numbers::pi_v<float> * std::clamp(cutHz * 0.55f, 120.0f, srF * 0.42f) / srF);
			const float g2 = std::tan(std::numbers::pi_v<float> * std::clamp(cutHz * 1.65f, 300.0f, srF * 0.44f) / srF);
			const float kf = 0.55f - 0.35f * res01;
			float lp1 = 0.0f, bp1 = 0.0f, hp1 = 0.0f;
			float lp2 = 0.0f, bp2 = 0.0f, hp2 = 0.0f;
			v.svfL1.step(l, g1, kf, lp1, bp1, hp1);
			v.svfL2.step(l, g2, kf, lp2, bp2, hp2);
			l = (bp1 * 0.85f + bp2 * 0.65f) * 1.35f;

			v.svfR1.step(r, g1, kf, lp1, bp1, hp1);
			v.svfR2.step(r, g2, kf, lp2, bp2, hp2);
			r = (bp1 * 0.85f + bp2 * 0.65f) * 1.35f;
			return;
		}

		const float g = std::tan(std::numbers::pi_v<float> * std::clamp(cutHz, 24.0f, srF * 0.44f) / srF);
		const float k = (mode == WaveForgeFilterMode::Bp12)
			? std::max(0.04f, 2.0f - 2.06f * res01)
			: (2.0f - 1.92f * res01);

		float lpL = 0.0f, bpL = 0.0f, hpL = 0.0f;
		float lpR = 0.0f, bpR = 0.0f, hpR = 0.0f;
		v.svfL1.step(l, g, k, lpL, bpL, hpL);
		v.svfR1.step(r, g, k, lpR, bpR, hpR);

		switch (mode)
		{
			case WaveForgeFilterMode::Lp12:
				l = lpL; r = lpR;
				break;
			case WaveForgeFilterMode::Lp24:
			{
				const float k2 = 2.0f - 1.55f * res01;
				v.svfL2.step(lpL, g, k2, lpL, bpL, hpL);
				v.svfR2.step(lpR, g, k2, lpR, bpR, hpR);
				l = lpL; r = lpR;
				break;
			}
			case WaveForgeFilterMode::Hp12:
				l = hpL; r = hpR;
				break;
			case WaveForgeFilterMode::Hp24:
			{
				const float k2 = 2.0f - 1.55f * res01;
				v.svfL2.step(hpL, g, k2, lpL, bpL, hpL);
				v.svfR2.step(hpR, g, k2, lpR, bpR, hpR);
				l = hpL; r = hpR;
				break;
			}
			case WaveForgeFilterMode::Bp12:
			{
				// Keep high-Q bandpass noise RMS level while allowing sharp pitched whistling
				const float bpNorm = std::min(1.0f, 0.35f + 0.65f * std::sqrt(k));
				l = bpL * bpNorm;
				r = bpR * bpNorm;
				break;
			}
			case WaveForgeFilterMode::Notch:
				l = lpL + hpL; r = lpR + hpR;
				break;
			case WaveForgeFilterMode::Formant:
			case WaveForgeFilterMode::CombPos:
			case WaveForgeFilterMode::CombNeg:
				break;
		}
	}

	void pushHeldNote(uint32_t tag, float freqHz, float velocity, float pan) noexcept LMMS_NONBLOCKING
	{
		// Remove existing entry for same tag if any
		removeHeldNote(tag);
		if (m_heldCount >= kMaxVoices)
		{
			for (int i = 1; i < kMaxVoices; ++i)
			{
				m_heldStack[static_cast<size_t>(i - 1)] = m_heldStack[static_cast<size_t>(i)];
			}
			m_heldCount = kMaxVoices - 1;
		}
		m_heldStack[static_cast<size_t>(m_heldCount++)] = HeldNote{tag, freqHz, velocity, pan};
	}

	void removeHeldNote(uint32_t tag) noexcept LMMS_NONBLOCKING
	{
		for (int i = 0; i < m_heldCount; ++i)
		{
			if (m_heldStack[static_cast<size_t>(i)].tag == tag)
			{
				for (int j = i + 1; j < m_heldCount; ++j)
				{
					m_heldStack[static_cast<size_t>(j - 1)] = m_heldStack[static_cast<size_t>(j)];
				}
				--m_heldCount;
				return;
			}
		}
	}

	void initFreshVoice(
		Voice& v, int slot, uint32_t tag, float startHz, float targetHz, float vel, float pan, bool preserveEnvLevel = false) noexcept LMMS_NONBLOCKING
	{
		// Avoid zero-filling 64 KB comb arrays on every NoteOn; only clear comb buffers if dirty!
		const float prevAmpLevel = (preserveEnvLevel && v.active) ? v.ampEnv.level : 0.0f;
		const float prevModLevel = (preserveEnvLevel && v.active) ? v.modEnv.level : 0.0f;
		const float prevEnv3Level = (preserveEnvLevel && v.active) ? v.env3.level : 0.0f;

		v.active = true;
		v.fastKill = false;
		v.tag = tag;
		v.age = ++m_voiceAgeCounter;
		v.baseFreqHz = std::clamp(startHz, 12.0f, 18000.0f);
		v.targetFreqHz = std::clamp(targetHz, 12.0f, 18000.0f);
		v.currentLog2Freq = std::log2(v.baseFreqHz);
		v.targetLog2Freq = std::log2(v.targetFreqHz);
		v.velocity = vel;
		v.pan = pan;

		v.noiseLp = 0.0f;
		v.pink0 = 0.0f;
		v.pink1 = 0.0f;
		v.pink2 = 0.0f;

		if (!preserveEnvLevel)
		{
			v.svfL1.reset();
			v.svfL2.reset();
			v.svfR1.reset();
			v.svfR2.reset();
		}
		if (v.combDirty)
		{
			v.combL.fill(0.0f);
			v.combR.fill(0.0f);
			v.combWrite = 0;
			v.combLpL = 0.0f;
			v.combLpR = 0.0f;
			v.combDirty = false;
		}

		v.ampEnv.level = prevAmpLevel;
		v.modEnv.level = prevModLevel;
		v.env3.level = prevEnv3Level;
		v.ampEnv.trigger();
		v.modEnv.trigger();
		v.env3.trigger();

		// Initialize per-voice LFOs (retrig starts at 0; free picks up running phase + tiny voice offset)
		for (int l = 0; l < 2; ++l)
		{
			v.lfo[static_cast<size_t>(l)].phase = 0.0f;
			v.lfo[static_cast<size_t>(l)].freeOffset = std::fmod(static_cast<float>(slot) * 0.073f, 1.0f);
			v.lfo[static_cast<size_t>(l)].shVal = nextRand01() * 2.0f - 1.0f;
			v.lfo[static_cast<size_t>(l)].lastFreeWrap = m_freeLfoPhase[static_cast<size_t>(l)];
			v.lfo[static_cast<size_t>(l)].rateModOct = 0.0f;
		}

		// Initialize unison phases according to Phase Random (0% = punchy phase-locked bass)
		if (!preserveEnvLevel)
		{
			for (int u = 0; u < kMaxUnison; ++u)
			{
				v.phaseA[static_cast<size_t>(u)] = (u == 0 && m_phaseRandA < 0.99f)
					? 0.0f
					: (nextRand01() * m_phaseRandA);
				v.phaseB[static_cast<size_t>(u)] = (u == 0 && m_phaseRandB < 0.99f)
					? 0.0f
					: (nextRand01() * m_phaseRandB);
			}
			for (auto& g : v.grainsA) { g = Grain{}; }
			for (auto& g : v.grainsB) { g = Grain{}; }
			v.grainSpawnTimerA = 0.0f;
			v.grainSpawnTimerB = 0.0f;
			v.subPhase = 0.0f;
		}
		v.samplerA = SamplerState{};
		v.samplerB = SamplerState{};
		v.specA = SpectralState{};
		v.specB = SpectralState{};
		v.specA.rng = 0x517cc1b7u ^ (v.tag * 2654435761u);
		v.specB.rng = 0x9e3779b9u ^ (v.tag * 2246822519u);
		v.transientPos = 0.0;
	}

	static inline SampleFrame sampleHermite(const std::vector<SampleFrame>& frames, double idx) noexcept LMMS_NONBLOCKING
	{
		const int n = static_cast<int>(frames.size());
		if (n <= 0) { return SampleFrame(0.0f, 0.0f); }
		if (n == 1) { return frames[0]; }
		const double clamped = std::clamp(idx, 0.0, static_cast<double>(n - 1));
		const int i1 = std::clamp(static_cast<int>(clamped), 0, n - 1);
		const float t = static_cast<float>(clamped - static_cast<double>(i1));
		const int i0 = std::max(0, i1 - 1);
		const int i2 = std::min(n - 1, i1 + 1);
		const int i3 = std::min(n - 1, i1 + 2);

		const auto& f0 = frames[static_cast<size_t>(i0)];
		const auto& f1 = frames[static_cast<size_t>(i1)];
		const auto& f2 = frames[static_cast<size_t>(i2)];
		const auto& f3 = frames[static_cast<size_t>(i3)];

		auto evalCh = [t](float y0, float y1, float y2, float y3) noexcept -> float {
			const float c0 = y1;
			const float c1 = 0.5f * (y2 - y0);
			const float c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3;
			const float c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
			return ((c3 * t + c2) * t + c1) * t + c0;
		};
		return SampleFrame(evalCh(f0[0], f1[0], f2[0], f3[0]), evalCh(f0[1], f1[1], f2[1], f3[1]));
	}

	static inline void sanitizeSampleRegion(
		size_t numFrames,
		float trimStart01,
		float trimEnd01,
		double& regStart,
		double& regEnd,
		double& regSpan) noexcept LMMS_NONBLOCKING
	{
		const double maxIdx = (numFrames > 1) ? static_cast<double>(numFrames - 1) : 0.0;
		const float rawS = std::isfinite(trimStart01) ? trimStart01 : 0.0f;
		const float rawE = std::isfinite(trimEnd01) ? trimEnd01 : 1.0f;
		if (rawS <= 0.0f && rawE >= 1.0f)
		{
			regStart = 0.0;
			regEnd = maxIdx;
			regSpan = std::max(1.0, maxIdx);
			return;
		}
		const float s0 = std::clamp(rawS, 0.0f, 0.995f);
		const float e0 = std::clamp(rawE, s0 + 0.005f, 1.0f);
		regStart = std::clamp(static_cast<double>(s0) * maxIdx, 0.0, std::max(0.0, maxIdx - 1.0));
		regEnd = std::clamp(std::max(regStart + 1.0, static_cast<double>(e0) * maxIdx), regStart, maxIdx);
		regSpan = std::max(1.0, regEnd - regStart);
	}

	static inline float sampleGainDbToLinear(float gainDb) noexcept LMMS_NONBLOCKING
	{
		if (!std::isfinite(gainDb) || std::abs(gainDb) < 1e-3f) { return 1.0f; }
		return std::pow(10.0f, std::clamp(gainDb, -18.0f, 24.0f) * 0.05f);
	}

	static float fastSin01(float phase01) noexcept LMMS_NONBLOCKING
	{
		static constexpr int kLutSize = 256;
		static const std::array<float, kLutSize + 1> kLut = []() {
			std::array<float, kLutSize + 1> t{};
			constexpr float kTwoPi = 2.0f * std::numbers::pi_v<float>;
			for (int i = 0; i <= kLutSize; ++i)
			{
				t[static_cast<size_t>(i)] = std::sin(kTwoPi * static_cast<float>(i) / static_cast<float>(kLutSize));
			}
			return t;
		}();
		float p = phase01 - std::floor(phase01);
		const float fIdx = p * static_cast<float>(kLutSize);
		const int i0 = static_cast<int>(fIdx) & (kLutSize - 1);
		const float frac = fIdx - static_cast<float>(i0);
		return kLut[static_cast<size_t>(i0)] + frac * (kLut[static_cast<size_t>(i0 + 1)] - kLut[static_cast<size_t>(i0)]);
	}

	static float specRand01(uint32_t& state) noexcept LMMS_NONBLOCKING
	{
		state = state * 1664525u + 1013904223u;
		return static_cast<float>((state >> 8) & 0x00FFFFFFu) * (1.0f / 16777216.0f);
	}

	void renderSamplerOsc(
		SamplerState& st,
		const WaveForgeGranularSample& sample,
		float freqHz,
		float pos01,
		float lenNorm,
		int unison,
		const std::array<float, kMaxUnison>& detRatio,
		const std::array<float, kMaxUnison>& panL,
		const std::array<float, kMaxUnison>& panR,
		float detScale,
		bool hasDetuneMod,
		float xfadeNorm,
		float tapeNorm,
		float trimStart01,
		float trimEnd01,
		float sampleGainDb,
		WaveForgeSamplerMode mode,
		double sr,
		float& outL,
		float& outR) noexcept LMMS_NONBLOCKING;

	void renderSpectralGranularOsc(
		SpectralState& st,
		const WaveForgeGranularSample& sample,
		float freqHz,
		float pos01,
		float sizeNorm,
		int density,
		float spray,
		float spread,
		float pitchJitter,
		float trimStart01,
		float trimEnd01,
		float sampleGainDb,
		float grainEdge,
		WaveForgeGranularMode mode,
		const WaveForgeSpectralParams& sp,
		double sr,
		float& outL,
		float& outR) noexcept LMMS_NONBLOCKING;

	void renderGranularOsc(
		std::array<Grain, kMaxGrainsPerOsc>& pool,
		float& spawnTimer,
		const WaveForgeGranularSample& sample,
		float freqHz,
		float pos01,
		float sizeNorm,
		int density,
		float spray,
		float spread,
		float pitchJitter,
		float trimStart01,
		float trimEnd01,
		float sampleGainDb,
		float grainEdge,
		WaveForgeGranularMode mode,
		double sr,
		float& outL,
		float& outR) noexcept LMMS_NONBLOCKING;

	float renderPreviewSlice(
		SampleFrame* outBuf,
		int frames,
		double sr,
		const Params& p,
		float masterLin) noexcept LMMS_NONBLOCKING;

	float nextRand01() noexcept LMMS_NONBLOCKING
	{
		uint32_t x = m_rng ? m_rng : 0x7A41C39Du;
		x ^= x << 13;
		x ^= x >> 17;
		x ^= x << 5;
		m_rng = x;
		return static_cast<float>(x & 0x00FFFFFFu) / static_cast<float>(0x01000000u);
	}

	std::array<Voice, kMaxVoices> m_voices{};
	std::array<HeldNote, kMaxVoices> m_heldStack{};
	int m_heldCount = 0;
	float m_lastPlayedFreqHz = 0.0f;
	WaveForgeVoiceMode m_voiceMode = WaveForgeVoiceMode::Poly;
	float m_glideMs = 0.0f;
	bool m_glideAlways = false;
	std::array<float, kMacroCount> m_smoothMacros{0.0f, 0.0f, 0.0f, 0.0f};
	float m_smoothPitchBend = 0.0f;
	float m_smoothModWheel = 0.0f;
	float m_smoothAftertouch = 0.0f;
	float m_smoothMasterLin = 0.42f;
	float m_smoothCutLog = 12.666f; // log2(6500)
	float m_smoothRes = 0.2f;
	bool m_smoothInit = false;
	WaveForgeFilterMode m_lastFilterMode = WaveForgeFilterMode::Lp24;

	std::array<float, kHannTableSize + 1> m_hannTable{};
	WaveForgeTransientSample m_defaultTransient{};
	WaveForgeGranularSample m_defaultGranular{};
	double m_seqPhase = 0.0;
	float m_seqCurveSmooth = 0.5f;
	bool m_seqCurveSmoothInit = false;
	std::array<float, 2> m_freeLfoPhase{0.0f, 0.25f};
	float m_phaseRandA = 0.85f;
	float m_phaseRandB = 0.85f;
	uint64_t m_voiceAgeCounter = 0;
	uint32_t m_rng = 0x7A41C39Du;
	int m_scopeWrite = 0;

	// Lock-free Sample Slice Preview / Audition state
	std::atomic<uint32_t> m_previewReqSeq{0};
	std::atomic<uint32_t> m_rtPreviewAckSeq{0};
	std::atomic<int> m_previewReqSlot{-1};
	std::atomic<bool> m_previewLoop{false};
	std::atomic<bool> m_previewPlaying{false};
	std::atomic<int> m_previewPlayingSlot{-1};
	std::atomic<float> m_visPreviewPos{-1.0f};
	bool m_rtPreviewActive = false;
	int m_rtPreviewSlot = 0;
	double m_rtPreviewFramePos = 0.0;
	uint64_t m_rtPreviewAge = 0;

	std::atomic<int> m_activeVoices{0};
	std::atomic<int> m_activeSeqStep{0};
	std::atomic<float> m_activeSeqPhaseNorm{0.0f};
	std::atomic<float> m_livePosA{0.2f};
	std::atomic<float> m_livePosB{0.5f};
	std::atomic<float> m_outputPeak{0.0f};
	std::array<std::atomic<float>, kScopeSize> m_scope{};
	std::array<std::atomic<float>, kVisGrains> m_visGrainPosA{};
	std::array<std::atomic<float>, kVisGrains> m_visGrainEnvA{};
	std::array<std::atomic<float>, kVisGrains> m_visGrainPosB{};
	std::array<std::atomic<float>, kVisGrains> m_visGrainEnvB{};
	std::atomic<float> m_visSamplerPosA{-1.0f};
	std::atomic<float> m_visSamplerPosB{-1.0f};
};

} // namespace lmms

#include "WaveForgeSynthRender.h"
#include "WaveForgeGranularSampler.h"

#endif // OPENLOOPS_WAVEFORGE_DSP_H
