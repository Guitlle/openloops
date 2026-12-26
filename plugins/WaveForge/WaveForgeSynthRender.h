/*
 * WaveForgeSynthRender.h - Block-level polyphonic/mono/legato synthesis, modulation matrix,
 *                          wave sequencer & ZDF filter render loop for WaveForgeDsp
 *
 * Copyright (c) 2026 OpenLoops Studio Contributors
 */

#ifndef OPENLOOPS_WAVEFORGE_SYNTH_RENDER_H
#define OPENLOOPS_WAVEFORGE_SYNTH_RENDER_H

namespace lmms
{

inline void WaveForgeDsp::render(
	SampleFrame* outBuf,
	int frames,
	double sampleRate,
	double bpm,
	const Params& p) noexcept LMMS_NONBLOCKING
{
	if (!outBuf || frames <= 0) { return; }

	const double sr = (sampleRate >= 8000.0 && std::isfinite(sampleRate)) ? sampleRate : 44100.0;
	const float srF = static_cast<float>(sr);
	const float invSr = 1.0f / srF;
	const double safeBpm = (bpm >= 20.0 && bpm <= 400.0 && std::isfinite(bpm)) ? bpm : 120.0;

	m_phaseRandA = std::clamp(std::isfinite(p.oscAPhaseRand) ? p.oscAPhaseRand : 0.85f, 0.0f, 1.0f);
	m_phaseRandB = std::clamp(std::isfinite(p.oscBPhaseRand) ? p.oscBPhaseRand : 0.85f, 0.0f, 1.0f);
	m_voiceMode = p.voiceMode;
	m_glideMs = std::clamp(std::isfinite(p.glideMs) ? p.glideMs : 0.0f, 0.0f, 1000.0f);
	m_glideAlways = p.glideAlways;

	for (int i = 0; i < frames; ++i)
	{
		outBuf[i] = SampleFrame{0.0f, 0.0f};
	}

	// Compute Wave Sequencer & LFO phase rates (tiny arithmetic)
	static constexpr double kRateStepsPerBeat[7] = {
		0.25, 0.5, 1.0, 2.0, 3.0, 4.0, 8.0
	};
	const int seqLen = std::clamp(p.wseqSteps, 2, kSeqMaxSteps);
	const int rateIdx = std::clamp(p.wseqRateIdx, 0, 6);
	const double seqIncPerSample = (safeBpm / 60.0) * kRateStepsPerBeat[rateIdx] / sr;

	static constexpr double kLfoSyncCyclesPerBeat[9] = {
		0.25, 0.5, 1.0, 1.5, 2.0, 3.0, 4.0, 6.0, 8.0
	};
	std::array<float, 2> lfoInc{};
	for (int l = 0; l < 2; ++l)
	{
		const auto& lp = p.lfo[static_cast<size_t>(l)];
		double hz = std::clamp(std::isfinite(lp.rateHz) ? static_cast<double>(lp.rateHz) : 2.0, 0.05, 30.0);
		if (lp.sync)
		{
			const int sIdx = std::clamp(lp.rateSyncIdx, 0, 8);
			hz = (safeBpm / 60.0) * kLfoSyncCyclesPerBeat[sIdx];
		}
		lfoInc[static_cast<size_t>(l)] = static_cast<float>(hz / sr);
	}
	const float minLfoInc = static_cast<float>(0.02 / sr);
	const float maxLfoInc = static_cast<float>(80.0 / sr);

	// Count active voices BEFORE computing unison tables / envelope coeffs / pow/exp!
	int activeCount = 0;
	for (const auto& v : m_voices)
	{
		if (v.active) { ++activeCount; }
	}
	m_activeVoices.store(activeCount, std::memory_order_relaxed);

	const float baseMx = std::clamp(std::isfinite(p.morphX) ? p.morphX : 0.5f, 0.0f, 1.0f);
	const float baseMy = std::clamp(std::isfinite(p.morphY) ? p.morphY : 0.5f, 0.0f, 1.0f);
	const MorphOffsets baseMorph = evalMorphOffsets(baseMx, baseMy, p.morphMode);
	const float targetPitchBend = std::clamp(std::isfinite(p.pitchBendSemis) ? p.pitchBendSemis : 0.0f, -48.0f, 48.0f);
	const float targetBaseCutHz = std::clamp(std::isfinite(p.filterCutoffHz) ? p.filterCutoffHz : 6500.0f, 20.0f, 20000.0f);
	const float targetBaseCutLog = std::log2(targetBaseCutHz);
	const float targetBaseRes = std::clamp(std::isfinite(p.filterRes) ? p.filterRes : 0.2f, 0.0f, 0.97f);
	const float targetMasterLin = std::pow(10.0f, std::clamp(p.masterGainDb, -24.0f, 12.0f) / 20.0f) * 0.42f;
	const float targetModWheel = std::clamp(std::isfinite(p.modWheel) ? p.modWheel : 0.0f, 0.0f, 1.0f);
	const float targetAftertouch = std::clamp(std::isfinite(p.aftertouch) ? p.aftertouch : 0.0f, 0.0f, 1.0f);
	std::array<float, kMacroCount> targetMacros{};
	for (int k = 0; k < kMacroCount; ++k)
	{
		targetMacros[static_cast<size_t>(k)] = std::clamp(
			std::isfinite(p.macros[static_cast<size_t>(k)]) ? p.macros[static_cast<size_t>(k)] : 0.0f,
			0.0f, 1.0f);
	}
	const float peakDecay = std::exp(-static_cast<float>(frames) / (0.12f * srF));

	// Fast zero-CPU idle path: advance free-running LFOs & Wave Sequencer and snap smoothers
	if (activeCount == 0)
	{
		m_smoothMacros = targetMacros;
		m_smoothPitchBend = targetPitchBend;
		m_smoothModWheel = targetModWheel;
		m_smoothAftertouch = targetAftertouch;
		m_smoothMasterLin = targetMasterLin;
		m_smoothCutLog = targetBaseCutLog;
		m_smoothRes = targetBaseRes;
		m_smoothInit = true;
		m_lastFilterMode = p.filterMode;

		for (int l = 0; l < 2; ++l)
		{
			const float fp = m_freeLfoPhase[static_cast<size_t>(l)] + lfoInc[static_cast<size_t>(l)] * static_cast<float>(frames);
			m_freeLfoPhase[static_cast<size_t>(l)] = fp - std::floor(fp);
		}
		if (p.wseqEnabled)
		{
			m_seqPhase = std::fmod(m_seqPhase + seqIncPerSample * static_cast<double>(frames), static_cast<double>(seqLen));
			m_activeSeqStep.store(static_cast<int>(m_seqPhase) % seqLen, std::memory_order_relaxed);
			const float phaseNorm = std::clamp(
				static_cast<float>(m_seqPhase / static_cast<double>(seqLen)), 0.0f, 1.0f);
			m_activeSeqPhaseNorm.store(phaseNorm, std::memory_order_relaxed);
			if (p.wseqCurveMode && p.wseqCurve)
			{
				m_seqCurveSmooth = p.wseqCurve->evaluate(phaseNorm);
				m_seqCurveSmoothInit = true;
			}
		}
		m_livePosA.store(std::clamp(p.oscAPos + baseMorph.posAOff, 0.0f, 1.0f), std::memory_order_relaxed);
		m_livePosB.store(std::clamp(p.oscBPos + baseMorph.posBOff, 0.0f, 1.0f), std::memory_order_relaxed);
		for (int g = 0; g < kVisGrains; ++g)
		{
			m_visGrainEnvA[static_cast<size_t>(g)].store(0.0f, std::memory_order_relaxed);
			m_visGrainEnvB[static_cast<size_t>(g)].store(0.0f, std::memory_order_relaxed);
		}
		m_visSamplerPosA.store(-1.0f, std::memory_order_relaxed);
		m_visSamplerPosB.store(-1.0f, std::memory_order_relaxed);
		const float previewPeak = renderPreviewSlice(outBuf, frames, sr, p, targetMasterLin);
		const float decayed = std::max(previewPeak, m_outputPeak.load(std::memory_order_relaxed) * peakDecay);
		m_outputPeak.store(decayed < 1e-5f ? 0.0f : decayed, std::memory_order_relaxed);
		return;
	}

	if (!m_smoothInit)
	{
		m_smoothMacros = targetMacros;
		m_smoothPitchBend = targetPitchBend;
		m_smoothModWheel = targetModWheel;
		m_smoothAftertouch = targetAftertouch;
		m_smoothMasterLin = targetMasterLin;
		m_smoothCutLog = targetBaseCutLog;
		m_smoothRes = targetBaseRes;
		m_smoothInit = true;
	}

	// Clear stale voice filter states cleanly when switching filter topology mid-note
	if (p.filterMode != m_lastFilterMode)
	{
		m_lastFilterMode = p.filterMode;
		for (auto& v : m_voices)
		{
			v.svfL1.reset();
			v.svfL2.reset();
			v.svfR1.reset();
			v.svfR2.reset();
			if (v.combDirty)
			{
				v.combL.fill(0.0f);
				v.combR.fill(0.0f);
				v.combWrite = 0;
				v.combLpL = 0.0f;
				v.combLpR = 0.0f;
				v.combDirty = false;
			}
		}
	}

	const float seqGlide = std::clamp(std::isfinite(p.wseqGlide) ? p.wseqGlide : 0.25f, 0.0f, 1.0f);
	const double invSeqLen = 1.0 / static_cast<double>(seqLen);
	const float seqCurveSmoothCoeff = (seqGlide > 0.005f)
		? (1.0f - std::exp(-1.0f / std::max(1.0f, (seqGlide * seqGlide * 0.055f) * srF)))
		: 1.0f;

	// Pack active Mod Matrix slots so unused slots have zero per-sample overhead
	ModSlot activeMods[kModMatrixSlots]{};
	int activeModCount = 0;
	bool hasMorphMod = false;
	bool hasDetuneMod = false;
	bool hasLfoRateMod[2] = {false, false};
	for (int m = 0; m < kModMatrixSlots; ++m)
	{
		const auto& slot = p.modMatrix[static_cast<size_t>(m)];
		if (slot.source != WaveForgeModSource::None
			&& slot.dest != WaveForgeModDest::None
			&& std::isfinite(slot.amount)
			&& std::abs(slot.amount) > 0.001f)
		{
			activeMods[activeModCount] = ModSlot{slot.source, slot.dest, std::clamp(slot.amount, -1.0f, 1.0f)};
			if (slot.dest == WaveForgeModDest::MorphX || slot.dest == WaveForgeModDest::MorphY)
			{
				hasMorphMod = true;
			}
			if (slot.dest == WaveForgeModDest::UnisonDetune)
			{
				hasDetuneMod = true;
			}
			if (slot.dest == WaveForgeModDest::Lfo1Rate) { hasLfoRateMod[0] = true; }
			if (slot.dest == WaveForgeModDest::Lfo2Rate) { hasLfoRateMod[1] = true; }
			++activeModCount;
		}
	}

	// Precompute unison voice detune ratios, blend weights, and stereo pan weights
	const int uniA = std::clamp(p.oscAUnison, 1, kMaxUnison);
	const int uniB = std::clamp(p.oscBUnison, 1, kMaxUnison);
	std::array<float, kMaxUnison> detRatioA{};
	std::array<float, kMaxUnison> uniPanLA{};
	std::array<float, kMaxUnison> uniPanRA{};
	std::array<float, kMaxUnison> detRatioB{};
	std::array<float, kMaxUnison> uniPanLB{};
	std::array<float, kMaxUnison> uniPanRB{};
	buildUnisonTable(uniA, p.oscADetune, p.oscASpread, p.oscABlend, detRatioA, uniPanLA, uniPanRA);
	buildUnisonTable(uniB, p.oscBDetune, p.oscBSpread, p.oscBBlend, detRatioB, uniPanLB, uniPanRB);

	const float smpPitchA = (p.oscAEngine != WaveForgeOscEngine::Wavetable && std::isfinite(p.oscASamplePitch))
		? std::clamp(p.oscASamplePitch, -24.0f, 24.0f) : 0.0f;
	const float smpPitchB = (p.oscBEngine != WaveForgeOscEngine::Wavetable && std::isfinite(p.oscBSamplePitch))
		? std::clamp(p.oscBSamplePitch, -24.0f, 24.0f) : 0.0f;
	const float octSemiA = static_cast<float>(std::clamp(p.oscAOctave, -2, 2) * 12 + std::clamp(p.oscASemi, -12, 12)) + smpPitchA;
	const float octSemiB = static_cast<float>(std::clamp(p.oscBOctave, -2, 2) * 12 + std::clamp(p.oscBSemi, -12, 12)) + smpPitchB;
	const float basePitchMulA = std::exp2(octSemiA / 12.0f);
	const float basePitchMulB = std::exp2(octSemiB / 12.0f);
	const float subMul = (p.subOctave <= -2) ? 0.25f : 0.5f;

	const float ctrlSmooth = 1.0f - std::exp(-1.0f / std::max(1.0f, 0.006f * srF));
	const float fastKillStep = 1.0f / std::max(1.0f, 0.0025f * srF);
	const float combDampAlpha = 1.0f - std::exp(-2.0f * std::numbers::pi_v<float> * 9000.0f / srF);
	const float coloredNoiseAlpha = 1.0f - std::exp(-2.0f * std::numbers::pi_v<float> * 2000.0f / srF);
	const float glideSec = m_glideMs * 0.001f;
	const float glideCoeff = (glideSec > 0.0005f)
		? (1.0f - std::exp(-1.0f / std::max(1.0f, (glideSec * 0.22f) * srF)))
		: 1.0f;

	const float baseDriveDb = std::clamp(std::isfinite(p.filterDriveDb) ? p.filterDriveDb : 0.0f, 0.0f, 18.0f);
	const float baseDriveLin = std::pow(10.0f, baseDriveDb / 20.0f);
	const float baseDriveInvNorm = (p.filterDriveMode == WaveForgeDriveMode::Tube)
		? (1.0f / std::pow(baseDriveLin, 0.48f))
		: (1.0f / std::sqrt(baseDriveLin));

	// Precompute per-sample envelope increments & rational curve tension parameters (zero pow per sample!)
	const EnvCoeffs ampC = makeEnvCoeffs(p.ampAttackSec, p.ampDecaySec, p.ampSustain, p.ampReleaseSec, p.ampCurve, srF);
	const EnvCoeffs modC = makeEnvCoeffs(p.modAttackSec, p.modDecaySec, p.modSustain, p.modReleaseSec, p.modCurve, srF);
	const EnvCoeffs env3C = makeEnvCoeffs(p.env3AttackSec, p.env3DecaySec, p.env3Sustain, p.env3ReleaseSec, p.env3Curve, srF);

	const WaveForgeTransientSample* transSrc = (p.transientSample && p.transientSample->length > 0)
		? p.transientSample
		: &m_defaultTransient;
	const double transStep = (transSrc->sampleRate > 1000.0) ? (transSrc->sampleRate / sr) : 1.0;

	float blockPeak = 0.0f;
	float lastLivePosA = p.oscAPos;
	float lastLivePosB = p.oscBPos;
	int lastStep = 0;
	float lastPhaseNorm = 0.0f;

	for (int i = 0; i < frames; ++i)
	{
		// Smooth Macro knobs, Pitch Bend, MIDI CC1/AT, Master Gain & Filter Cutoff/Res (zero zipper noise)
		for (int k = 0; k < kMacroCount; ++k)
		{
			m_smoothMacros[static_cast<size_t>(k)] +=
				(targetMacros[static_cast<size_t>(k)] - m_smoothMacros[static_cast<size_t>(k)]) * ctrlSmooth;
		}
		m_smoothPitchBend += (targetPitchBend - m_smoothPitchBend) * ctrlSmooth;
		m_smoothModWheel += (targetModWheel - m_smoothModWheel) * ctrlSmooth;
		m_smoothAftertouch += (targetAftertouch - m_smoothAftertouch) * ctrlSmooth;
		m_smoothMasterLin += (targetMasterLin - m_smoothMasterLin) * ctrlSmooth;
		m_smoothCutLog += (targetBaseCutLog - m_smoothCutLog) * ctrlSmooth;
		m_smoothRes += (targetBaseRes - m_smoothRes) * ctrlSmooth;

		const float bendMul = (std::abs(m_smoothPitchBend) > 1e-4f)
			? std::exp2(m_smoothPitchBend / 12.0f)
			: 1.0f;
		const float pitchMulA = basePitchMulA * bendMul;
		const float pitchMulB = basePitchMulB * bendMul;

		// Advance global free-running LFO phases
		for (int l = 0; l < 2; ++l)
		{
			float fp = m_freeLfoPhase[static_cast<size_t>(l)] + lfoInc[static_cast<size_t>(l)];
			if (fp >= 1.0f) { fp -= std::floor(fp); }
			m_freeLfoPhase[static_cast<size_t>(l)] = fp;
		}

		// Evaluate Wave Sequencer at sample i (Bars mode or Breakpoint Curve MSEG mode)
		float seqWaveVal = 0.0f;
		float seqPitchMul = 1.0f;
		if (p.wseqEnabled)
		{
			const int s0 = static_cast<int>(m_seqPhase) % seqLen;
			lastStep = s0;
			const float phaseNorm = std::clamp(static_cast<float>(m_seqPhase * invSeqLen), 0.0f, 1.0f);
			lastPhaseNorm = phaseNorm;

			if (p.wseqCurveMode && p.wseqCurve)
			{
				const float rawVal = p.wseqCurve->evaluate(phaseNorm);
				if (!m_seqCurveSmoothInit || seqCurveSmoothCoeff >= 0.9999f)
				{
					m_seqCurveSmooth = rawVal;
					m_seqCurveSmoothInit = true;
				}
				else
				{
					m_seqCurveSmooth += (rawVal - m_seqCurveSmooth) * seqCurveSmoothCoeff;
				}
				seqWaveVal = m_seqCurveSmooth;
				seqPitchMul = 1.0f;
			}
			else
			{
				const int s1 = (s0 + 1) % seqLen;
				const float frac = static_cast<float>(m_seqPhase - std::floor(m_seqPhase));

				float xfade = 0.0f;
				if (seqGlide > 0.005f)
				{
					const float startX = 1.0f - seqGlide;
					if (frac > startX)
					{
						xfade = (frac - startX) / std::max(0.001f, seqGlide);
					}
				}
				const float w0 = std::clamp(p.wseqWave[static_cast<size_t>(s0)], 0.0f, 1.0f);
				const float w1 = std::clamp(p.wseqWave[static_cast<size_t>(s1)], 0.0f, 1.0f);
				seqWaveVal = w0 + (w1 - w0) * xfade;

				const float p0 = std::clamp(p.wseqPitch[static_cast<size_t>(s0)], -12.0f, 12.0f);
				const float p1 = std::clamp(p.wseqPitch[static_cast<size_t>(s1)], -12.0f, 12.0f);
				const float semi = p0 + (p1 - p0) * (seqGlide > 0.5f ? xfade : 0.0f);
				if (std::abs(semi) > 0.01f)
				{
					seqPitchMul = std::exp2(semi / 12.0f);
				}
			}

			m_seqPhase += seqIncPerSample;
			if (m_seqPhase >= static_cast<double>(seqLen))
			{
				m_seqPhase -= static_cast<double>(seqLen);
			}
		}

		float mixL = 0.0f;
		float mixR = 0.0f;

		for (auto& v : m_voices)
		{
			if (!v.active) { continue; }

			// Smooth exponential (log2) portamento pitch glide
			if (std::abs(v.currentLog2Freq - v.targetLog2Freq) > 1e-5f)
			{
				if (glideCoeff >= 0.9999f)
				{
					v.currentLog2Freq = v.targetLog2Freq;
					v.baseFreqHz = v.targetFreqHz;
				}
				else
				{
					v.currentLog2Freq += (v.targetLog2Freq - v.currentLog2Freq) * glideCoeff;
					v.baseFreqHz = std::exp2(v.currentLog2Freq);
				}
			}

			// Fast de-click fadeout for CC120 All Sound Off / Poly->Mono handoff
			if (v.fastKill)
			{
				v.ampEnv.level -= fastKillStep;
				if (v.ampEnv.level <= 0.0f)
				{
					v.ampEnv.level = 0.0f;
					v.active = false;
					v.fastKill = false;
					continue;
				}
			}
			else
			{
				// Step 3 per-voice curved ADSR envelopes
				stepEnv(v.ampEnv, ampC);
				if (v.ampEnv.stage == EnvStage::Release && v.ampEnv.level < 1e-4f)
				{
					v.ampEnv.level = 0.0f;
					v.active = false;
					continue;
				}
				stepEnv(v.modEnv, modC);
				stepEnv(v.env3, env3C);
			}

			// Step 2 per-voice LFOs (retrig or free-running; rate-modulated LFOs step per-voice)
			float lfoVal[2] = {0.0f, 0.0f};
			for (int l = 0; l < 2; ++l)
			{
				const auto& lp = p.lfo[static_cast<size_t>(l)];
				auto& ls = v.lfo[static_cast<size_t>(l)];
				float ph = 0.0f;
				bool wrapped = false;
				if (lp.retrigger || hasLfoRateMod[l])
				{
					float effInc = lfoInc[static_cast<size_t>(l)];
					if (hasLfoRateMod[l])
					{
						effInc = std::clamp(
							effInc * std::exp2(std::clamp(ls.rateModOct, -4.0f, 4.0f)),
							minLfoInc, maxLfoInc);
					}
					ls.phase += effInc;
					if (ls.phase >= 1.0f)
					{
						ls.phase -= std::floor(ls.phase);
						wrapped = true;
					}
					ph = ls.phase;
				}
				else
				{
					ph = m_freeLfoPhase[static_cast<size_t>(l)] + ls.freeOffset;
					if (ph >= 1.0f) { ph -= 1.0f; }
					if (ph < ls.lastFreeWrap) { wrapped = true; }
					ls.lastFreeWrap = ph;
				}
				if (wrapped && lp.shape == WaveForgeLfoShape::SampleHold)
				{
					ls.shVal = nextRand01() * 2.0f - 1.0f;
				}
				lfoVal[l] = evalLfoWave(ph, lp.shape, ls.shVal);
			}

			// Evaluate Per-Voice Mod Matrix (active slots only)
			float mOscAPos = 0.0f, mOscBPos = 0.0f;
			float mOscAWarp = 0.0f, mOscBWarp = 0.0f;
			float mPitchSemi = 0.0f, mPitchASemi = 0.0f, mPitchBSemi = 0.0f;
			float mCutOct = 0.0f, mRes = 0.0f, mDriveDb = 0.0f;
			float mDetune = 0.0f, mMorphX = 0.0f, mMorphY = 0.0f;
			float mPan = 0.0f, mLevel = 0.0f, mNoise = 0.0f, mSub = 0.0f;
			float mLfo1RateOct = 0.0f, mLfo2RateOct = 0.0f;

			// Fast keytrack octave offset from C4 (log2(261.6256) = 8.031384f; zero std::log2 per sample!)
			const float voiceKeyOct = v.currentLog2Freq - 8.031384f;

			if (activeModCount > 0)
			{
				const float keyNorm = std::clamp(voiceKeyOct * 0.25f, -1.0f, 1.0f);
				for (int m = 0; m < activeModCount; ++m)
				{
					float srcVal = 0.0f;
					switch (activeMods[m].source)
					{
						case WaveForgeModSource::None:       srcVal = 0.0f; break;
						case WaveForgeModSource::Env1:       srcVal = v.ampEnv.level; break;
						case WaveForgeModSource::Env2:       srcVal = v.modEnv.level; break;
						case WaveForgeModSource::Env3:       srcVal = v.env3.level; break;
						case WaveForgeModSource::Lfo1:       srcVal = lfoVal[0]; break;
						case WaveForgeModSource::Lfo2:       srcVal = lfoVal[1]; break;
						case WaveForgeModSource::Velocity:   srcVal = v.velocity; break;
						case WaveForgeModSource::Keytrack:   srcVal = keyNorm; break;
						case WaveForgeModSource::ModWheel:   srcVal = m_smoothModWheel; break;
						case WaveForgeModSource::Aftertouch: srcVal = m_smoothAftertouch; break;
						case WaveForgeModSource::Macro1:     srcVal = m_smoothMacros[0]; break;
						case WaveForgeModSource::Macro2:     srcVal = m_smoothMacros[1]; break;
						case WaveForgeModSource::Macro3:     srcVal = m_smoothMacros[2]; break;
						case WaveForgeModSource::Macro4:         srcVal = m_smoothMacros[3]; break;
						case WaveForgeModSource::ModWheelLfo1:   srcVal = m_smoothModWheel * lfoVal[0]; break;
						case WaveForgeModSource::AftertouchLfo1: srcVal = m_smoothAftertouch * lfoVal[0]; break;
					}
					const float delta = srcVal * activeMods[m].amount;
					switch (activeMods[m].dest)
					{
						case WaveForgeModDest::None:         break;
						case WaveForgeModDest::OscAPos:      mOscAPos += delta; break;
						case WaveForgeModDest::OscBPos:      mOscBPos += delta; break;
						case WaveForgeModDest::OscAWarp:     mOscAWarp += delta; break;
						case WaveForgeModDest::OscBWarp:     mOscBWarp += delta; break;
						case WaveForgeModDest::PitchAll:     mPitchSemi += delta * 24.0f; break;
						case WaveForgeModDest::OscAPitch:    mPitchASemi += delta * 24.0f; break;
						case WaveForgeModDest::OscBPitch:    mPitchBSemi += delta * 24.0f; break;
						case WaveForgeModDest::FilterCutoff: mCutOct += delta * 5.0f; break;
						case WaveForgeModDest::FilterRes:    mRes += delta * 0.65f; break;
						case WaveForgeModDest::FilterDrive:  mDriveDb += delta * 14.0f; break;
						case WaveForgeModDest::UnisonDetune: mDetune += delta; break;
						case WaveForgeModDest::MorphX:       mMorphX += delta * 0.5f; break;
						case WaveForgeModDest::MorphY:       mMorphY += delta * 0.5f; break;
						case WaveForgeModDest::VoicePan:     mPan += delta; break;
						case WaveForgeModDest::VoiceLevel:   mLevel += delta; break;
						case WaveForgeModDest::NoiseLevel:   mNoise += delta; break;
						case WaveForgeModDest::SubLevel:     mSub += delta; break;
						case WaveForgeModDest::Lfo1Rate:     mLfo1RateOct += delta * 4.0f; break;
						case WaveForgeModDest::Lfo2Rate:     mLfo2RateOct += delta * 4.0f; break;
					}
				}
			}
			v.lfo[0].rateModOct = mLfo1RateOct;
			v.lfo[1].rateModOct = mLfo2RateOct;

			const MorphOffsets morph = hasMorphMod
				? evalMorphOffsets(std::clamp(baseMx + mMorphX, 0.0f, 1.0f),
					std::clamp(baseMy + mMorphY, 0.0f, 1.0f), p.morphMode)
				: baseMorph;

			// Resolve effective wavetable positions + warp + filter offset
			float posA = p.oscAPos + morph.posAOff + v.modEnv.level * p.modToPosA * 0.7f + mOscAPos;
			float posB = p.oscBPos + morph.posBOff + mOscBPos;
			float seqCutOct = 0.0f;
			if (p.wseqEnabled)
			{
				switch (p.wseqTarget)
				{
					case WaveForgeSeqTarget::OscABPos:
						posA = seqWaveVal + mOscAPos;
						posB = seqWaveVal + mOscBPos;
						break;
					case WaveForgeSeqTarget::OscAPos:
						posA = seqWaveVal + mOscAPos;
						break;
					case WaveForgeSeqTarget::MorphX:
						posA = p.oscAPos + (seqWaveVal - 0.5f) * 0.8f + mOscAPos;
						posB = p.oscBPos - (seqWaveVal - 0.5f) * 0.5f + mOscBPos;
						break;
					case WaveForgeSeqTarget::FilterCutoff:
						seqCutOct = (seqWaveVal - 0.5f) * 5.0f;
						break;
				}
			}
			posA = std::clamp(posA, 0.0f, 1.0f);
			posB = std::clamp(posB, 0.0f, 1.0f);
			lastLivePosA = posA;
			lastLivePosB = posB;

			const float warpA = std::clamp(p.oscAWarpAmt + morph.warpOff + mOscAWarp, 0.0f, 1.0f);
			const float warpB = std::clamp(p.oscBWarpAmt + morph.warpOff * 0.6f + mOscBWarp, 0.0f, 1.0f);

			const float voicePitchMul = (std::abs(mPitchSemi) > 1e-4f)
				? std::exp2(std::clamp(mPitchSemi, -48.0f, 48.0f) / 12.0f)
				: 1.0f;
			const float modPitchAMul = (std::abs(mPitchASemi) > 1e-4f)
				? std::exp2(std::clamp(mPitchASemi, -48.0f, 48.0f) / 12.0f)
				: 1.0f;
			const float modPitchBMul = (std::abs(mPitchBSemi) > 1e-4f)
				? std::exp2(std::clamp(mPitchBSemi, -48.0f, 48.0f) / 12.0f)
				: 1.0f;
			const float detScale = hasDetuneMod ? std::clamp(1.0f + mDetune * 1.5f, 0.0f, 3.0f) : 1.0f;

			// Render OSC B first (needed if OSC A uses FM B->A or RM B->A)
			float bL = 0.0f;
			float bR = 0.0f;
			float bMono = 0.0f;
			const bool bIsGran = (p.oscBEngine == WaveForgeOscEngine::Granular);
			const bool bIsSmp = (p.oscBEngine == WaveForgeOscEngine::Sampler);
			const bool bHasSrc = (bIsGran || bIsSmp) ? true : (p.bankB != nullptr);
			const bool needB = bHasSrc && (p.oscBLevel > 0.001f
				|| p.oscAWarpMode == WaveForgeWarpMode::FmBtoA
				|| p.oscAWarpMode == WaveForgeWarpMode::RmBtoA);
			if (needB)
			{
				const float freqB = v.baseFreqHz * pitchMulB * seqPitchMul * voicePitchMul * modPitchBMul;
				if (bIsGran)
				{
					const WaveForgeGranularSample& gSrcB = (p.granularB && !p.granularB->frames.empty())
						? *p.granularB : m_defaultGranular;
					const float sprayB = std::clamp(p.oscBDetune * detScale, 0.0f, 1.0f);
					if (isSpectralGranularMode(p.oscBGranMode))
					{
						renderSpectralGranularOsc(
							v.specB, gSrcB, freqB, posB, warpB,
							uniB, sprayB, p.oscBSpread, p.oscBPhaseRand,
							p.oscBSampleStart, p.oscBSampleEnd, p.oscBSampleGainDb, p.oscBGrainEdge,
							p.oscBGranMode, p.oscBSpec, sr, bL, bR);
					}
					else
					{
						renderGranularOsc(
							v.grainsB, v.grainSpawnTimerB, gSrcB, freqB, posB, warpB,
							uniB, sprayB, p.oscBSpread, p.oscBPhaseRand,
							p.oscBSampleStart, p.oscBSampleEnd, p.oscBSampleGainDb, p.oscBGrainEdge,
							p.oscBGranMode, sr, bL, bR);
					}
					bMono = 0.5f * (bL + bR);
				}
				else if (bIsSmp)
				{
					const WaveForgeGranularSample& sSrcB = (p.granularB && !p.granularB->frames.empty())
						? *p.granularB : m_defaultGranular;
					renderSamplerOsc(
						v.samplerB, sSrcB, freqB, posB, warpB, uniB,
						detRatioB, uniPanLB, uniPanRB, detScale, hasDetuneMod,
						p.oscBDetune, p.oscBPhaseRand,
						p.oscBSampleStart, p.oscBSampleEnd, p.oscBSampleGainDb,
						p.oscBSamplerMode, sr, bL, bR);
					bMono = 0.5f * (bL + bR);
				}
				else
				{
					for (int u = 0; u < uniB; ++u)
					{
						const float dr = hasDetuneMod
							? (1.0f + (detRatioB[static_cast<size_t>(u)] - 1.0f) * detScale)
							: detRatioB[static_cast<size_t>(u)];
						const float uf = freqB * dr;
						const float inc = uf * invSr;
						float ph = v.phaseB[static_cast<size_t>(u)];
						const float s = evalOscSample(*p.bankB, ph, inc, posB, p.oscBWarpMode, warpB, 0.0f);
						ph += inc;
						if (ph >= 1.0f) { ph -= std::floor(ph); }
						v.phaseB[static_cast<size_t>(u)] = ph;

						bL += s * uniPanLB[static_cast<size_t>(u)];
						bR += s * uniPanRB[static_cast<size_t>(u)];
						bMono += s;
					}
					bMono /= static_cast<float>(uniB);
				}
			}

			// Render OSC A
			float aL = 0.0f;
			float aR = 0.0f;
			const bool aIsGran = (p.oscAEngine == WaveForgeOscEngine::Granular);
			const bool aIsSmp = (p.oscAEngine == WaveForgeOscEngine::Sampler);
			const bool aHasSrc = (aIsGran || aIsSmp) ? true : (p.bankA != nullptr);
			if (aHasSrc && p.oscALevel > 0.001f)
			{
				const float freqA = v.baseFreqHz * pitchMulA * seqPitchMul * voicePitchMul * modPitchAMul;
				if (aIsGran)
				{
					const WaveForgeGranularSample& gSrcA = (p.granularA && !p.granularA->frames.empty())
						? *p.granularA : m_defaultGranular;
					const float sprayA = std::clamp(p.oscADetune * detScale, 0.0f, 1.0f);
					if (isSpectralGranularMode(p.oscAGranMode))
					{
						renderSpectralGranularOsc(
							v.specA, gSrcA, freqA, posA, warpA,
							uniA, sprayA, p.oscASpread, p.oscAPhaseRand,
							p.oscASampleStart, p.oscASampleEnd, p.oscASampleGainDb, p.oscAGrainEdge,
							p.oscAGranMode, p.oscASpec, sr, aL, aR);
					}
					else
					{
						renderGranularOsc(
							v.grainsA, v.grainSpawnTimerA, gSrcA, freqA, posA, warpA,
							uniA, sprayA, p.oscASpread, p.oscAPhaseRand,
							p.oscASampleStart, p.oscASampleEnd, p.oscASampleGainDb, p.oscAGrainEdge,
							p.oscAGranMode, sr, aL, aR);
					}
				}
				else if (aIsSmp)
				{
					const WaveForgeGranularSample& sSrcA = (p.granularA && !p.granularA->frames.empty())
						? *p.granularA : m_defaultGranular;
					renderSamplerOsc(
						v.samplerA, sSrcA, freqA, posA, warpA, uniA,
						detRatioA, uniPanLA, uniPanRA, detScale, hasDetuneMod,
						p.oscADetune, p.oscAPhaseRand,
						p.oscASampleStart, p.oscASampleEnd, p.oscASampleGainDb,
						p.oscASamplerMode, sr, aL, aR);
				}
				else
				{
					for (int u = 0; u < uniA; ++u)
					{
						const float dr = hasDetuneMod
							? (1.0f + (detRatioA[static_cast<size_t>(u)] - 1.0f) * detScale)
							: detRatioA[static_cast<size_t>(u)];
						const float uf = freqA * dr;
						const float inc = uf * invSr;
						float ph = v.phaseA[static_cast<size_t>(u)];
						const float s = evalOscSample(*p.bankA, ph, inc, posA, p.oscAWarpMode, warpA, bMono);
						ph += inc;
						if (ph >= 1.0f) { ph -= std::floor(ph); }
						v.phaseA[static_cast<size_t>(u)] = ph;

						aL += s * uniPanLA[static_cast<size_t>(u)];
						aR += s * uniPanRA[static_cast<size_t>(u)];
					}
				}
			}

			// Sub Oscillator (clean phase-locked sine, tracks pitch bend too)
			float subSample = 0.0f;
			const float effSubLvl = std::clamp(p.subLevel + mSub, 0.0f, 1.5f);
			if (effSubLvl > 0.001f)
			{
				const float subInc = v.baseFreqHz * subMul * bendMul * seqPitchMul * voicePitchMul * invSr;
				subSample = std::sin(v.subPhase * 2.0f * std::numbers::pi_v<float>) * effSubLvl * morph.subScale;
				v.subPhase += subInc;
				if (v.subPhase >= 1.0f) { v.subPhase -= std::floor(v.subPhase); }
			}

			// Noise / Attack Transient Layer (Colored / White / Pink / One-Shot Transient)
			float noiseSample = 0.0f;
			const float effNoiseLvl = std::clamp(p.noiseLevel + mNoise, 0.0f, 1.5f);
			if (effNoiseLvl > 0.001f)
			{
				switch (p.noiseMode)
				{
					case WaveForgeNoiseMode::Colored:
					{
						const float white = nextRand01() * 2.0f - 1.0f;
						v.noiseLp += coloredNoiseAlpha * (white - v.noiseLp);
						if (std::abs(v.noiseLp) < 1e-20f) { v.noiseLp = 0.0f; }
						noiseSample = v.noiseLp * effNoiseLvl * 0.45f;
						break;
					}
					case WaveForgeNoiseMode::White:
					{
						const float white = nextRand01() * 2.0f - 1.0f;
						noiseSample = white * effNoiseLvl * 0.35f;
						break;
					}
					case WaveForgeNoiseMode::Pink:
					{
						// Lightweight Paul Kellet 3-stage pinking filter
						const float white = nextRand01() * 2.0f - 1.0f;
						v.pink0 = 0.99765f * v.pink0 + white * 0.0990460f;
						v.pink1 = 0.96300f * v.pink1 + white * 0.2965164f;
						v.pink2 = 0.57000f * v.pink2 + white * 1.0526913f;
						const float pink = (v.pink0 + v.pink1 + v.pink2 + white * 0.1848f) * 0.16f;
						noiseSample = pink * effNoiseLvl * 0.48f;
						break;
					}
					case WaveForgeNoiseMode::Transient:
					{
						const int tIdx = static_cast<int>(v.transientPos);
						if (tIdx >= 0 && tIdx < transSrc->length)
						{
							const int tNext = std::min(tIdx + 1, transSrc->length - 1);
							const float frac = static_cast<float>(v.transientPos - static_cast<double>(tIdx));
							const float ts = transSrc->data[static_cast<size_t>(tIdx)]
								+ (transSrc->data[static_cast<size_t>(tNext)] - transSrc->data[static_cast<size_t>(tIdx)]) * frac;
							noiseSample = ts * effNoiseLvl * 0.85f;
							v.transientPos += transStep;
						}
						break;
					}
				}
			}

			// Route each source to Filter Bus vs Direct (Filter Bypass) Bus
			float filtL = 0.0f, filtR = 0.0f;
			float dirL = 0.0f, dirR = 0.0f;

			const float scaledAL = aL * p.oscALevel * morph.gainA;
			const float scaledAR = aR * p.oscALevel * morph.gainA;
			if (p.oscABypassFilter) { dirL += scaledAL; dirR += scaledAR; }
			else { filtL += scaledAL; filtR += scaledAR; }

			const float scaledBL = bL * p.oscBLevel * morph.gainB;
			const float scaledBR = bR * p.oscBLevel * morph.gainB;
			if (p.oscBBypassFilter) { dirL += scaledBL; dirR += scaledBR; }
			else { filtL += scaledBL; filtR += scaledBR; }

			if (p.subBypassFilter) { dirL += subSample; dirR += subSample; }
			else { filtL += subSample; filtR += subSample; }

			if (p.noiseBypassFilter) { dirL += noiseSample; dirR += noiseSample; }
			else { filtL += noiseSample; filtR += noiseSample; }

			// ZDF / Formant / Comb Filter + Pre/Post Soft/Tube/Fold Drive
			const float keyOct = voiceKeyOct * p.filterKeytrack;
			const float envOct = v.modEnv.level * p.filterEnvAmt * 5.5f;
			const float effCutHz = std::clamp(
				std::exp2(m_smoothCutLog + keyOct + envOct + morph.cutOct + seqCutOct + mCutOct),
				24.0f,
				srF * 0.44f);
			const float effRes = std::clamp(m_smoothRes + mRes, 0.0f, 0.97f);

			const bool hasDriveMod = (std::abs(mDriveDb) > 0.05f);
			const float effDriveLin = hasDriveMod
				? std::pow(10.0f, std::clamp(baseDriveDb + mDriveDb, 0.0f, 24.0f) / 20.0f)
				: baseDriveLin;
			const float effDriveInvNorm = hasDriveMod
				? ((p.filterDriveMode == WaveForgeDriveMode::Tube)
					? (1.0f / std::pow(effDriveLin, 0.48f))
					: (1.0f / std::sqrt(effDriveLin)))
				: baseDriveInvNorm;

			if (!p.filterDrivePost && effDriveLin > 1.01f)
			{
				filtL = applyDrive(filtL, effDriveLin, effDriveInvNorm, p.filterDriveMode);
				filtR = applyDrive(filtR, effDriveLin, effDriveInvNorm, p.filterDriveMode);
			}

			processVoiceFilter(v, filtL, filtR, effCutHz, effRes, srF, combDampAlpha, p.filterMode);

			if (p.filterDrivePost && effDriveLin > 1.01f)
			{
				filtL = applyDrive(filtL, effDriveLin, effDriveInvNorm, p.filterDriveMode);
				filtR = applyDrive(filtR, effDriveLin, effDriveInvNorm, p.filterDriveMode);
			}

			const float sigL = filtL + dirL;
			const float sigR = filtR + dirR;

			const float gain = v.ampEnv.level * v.velocity * std::clamp(1.0f + mLevel, 0.0f, 2.0f);
			const float effPan = std::clamp(v.pan + mPan, -1.0f, 1.0f);
			const float pL = (effPan > 0.0f) ? (1.0f - effPan * 0.5f) : 1.0f;
			const float pR = (effPan < 0.0f) ? (1.0f + effPan * 0.5f) : 1.0f;
			mixL += sigL * gain * pL;
			mixR += sigR * gain * pR;
		}

		// Master gain & gentle safety saturation
		float outL = mixL * m_smoothMasterLin;
		float outR = mixR * m_smoothMasterLin;
		if (std::abs(outL) > 0.92f) { outL = 0.92f * fastTanh(outL * (1.0f / 0.92f)); }
		if (std::abs(outR) > 0.92f) { outR = 0.92f * fastTanh(outR * (1.0f / 0.92f)); }
		if (!std::isfinite(outL)) { outL = 0.0f; }
		if (!std::isfinite(outR)) { outR = 0.0f; }

		outBuf[i][0] = outL;
		outBuf[i][1] = outR;

		blockPeak = std::max(blockPeak, std::max(std::abs(outL), std::abs(outR)));

		// Decimated oscilloscope trace for UI
		if ((i & 3) == 0)
		{
			m_scope[static_cast<size_t>(m_scopeWrite)].store(0.5f * (outL + outR), std::memory_order_relaxed);
			m_scopeWrite = (m_scopeWrite + 1) & (kScopeSize - 1);
		}
	}

	// Mix lock-free sample slice preview on top of active voices if auditioning
	blockPeak = std::max(blockPeak, renderPreviewSlice(outBuf, frames, sr, p, m_smoothMasterLin));

	// Recount active voices after release tails finish & capture newest voice's grain cloud / sampler cursor for UI
	int remaining = 0;
	const Voice* newest = nullptr;
	for (const auto& v : m_voices)
	{
		if (v.active)
		{
			++remaining;
			if (!newest || v.age > newest->age) { newest = &v; }
		}
	}
	m_activeVoices.store(remaining, std::memory_order_relaxed);
	if (p.wseqEnabled)
	{
		m_activeSeqStep.store(lastStep, std::memory_order_relaxed);
		m_activeSeqPhaseNorm.store(lastPhaseNorm, std::memory_order_relaxed);
	}
	m_livePosA.store(lastLivePosA, std::memory_order_relaxed);
	m_livePosB.store(lastLivePosB, std::memory_order_relaxed);

	auto publishGrains = [](const auto& pool, const WaveForgeGranularSample* src,
		std::array<std::atomic<float>, kVisGrains>& posOut,
		std::array<std::atomic<float>, kVisGrains>& envOut,
		bool enabled) noexcept LMMS_NONBLOCKING
	{
		if (!enabled || !src || src->frames.size() < 2)
		{
			for (int g = 0; g < kVisGrains; ++g)
			{
				envOut[static_cast<size_t>(g)].store(0.0f, std::memory_order_relaxed);
			}
			return;
		}
		const double invMax = 1.0 / static_cast<double>(src->frames.size() - 1);
		int outIdx = 0;
		for (int i = 0; i < kMaxGrainsPerOsc && outIdx < kVisGrains; ++i)
		{
			const auto& gr = pool[static_cast<size_t>(i)];
			if (!gr.active) { continue; }
			const float pn = std::clamp(static_cast<float>(gr.samplePos * invMax), 0.0f, 1.0f);
			const float ep = std::clamp(gr.envPhase, 0.0f, 1.0f);
			const float envVal = std::sin(ep * std::numbers::pi_v<float>);
			posOut[static_cast<size_t>(outIdx)].store(pn, std::memory_order_relaxed);
			envOut[static_cast<size_t>(outIdx)].store(envVal, std::memory_order_relaxed);
			++outIdx;
		}
		while (outIdx < kVisGrains)
		{
			envOut[static_cast<size_t>(outIdx++)].store(0.0f, std::memory_order_relaxed);
		}
	};
	auto publishSamplerPos = [](const SamplerState& st, const WaveForgeGranularSample* src,
		std::atomic<float>& outPos, bool enabled) noexcept LMMS_NONBLOCKING
	{
		if (!enabled || !src || src->frames.size() < 2 || !st.initialized || st.stopped)
		{
			outPos.store(-1.0f, std::memory_order_relaxed);
			return;
		}
		const double invMax = 1.0 / static_cast<double>(src->frames.size() - 1);
		outPos.store(std::clamp(static_cast<float>(st.pos[0] * invMax), 0.0f, 1.0f), std::memory_order_relaxed);
	};
	if (newest)
	{
		const WaveForgeGranularSample* gA = (p.granularA && !p.granularA->frames.empty()) ? p.granularA : &m_defaultGranular;
		const WaveForgeGranularSample* gB = (p.granularB && !p.granularB->frames.empty()) ? p.granularB : &m_defaultGranular;
		publishGrains(newest->grainsA, gA, m_visGrainPosA, m_visGrainEnvA, p.oscAEngine == WaveForgeOscEngine::Granular);
		publishGrains(newest->grainsB, gB, m_visGrainPosB, m_visGrainEnvB, p.oscBEngine == WaveForgeOscEngine::Granular);
		publishSamplerPos(newest->samplerA, gA, m_visSamplerPosA, p.oscAEngine == WaveForgeOscEngine::Sampler);
		publishSamplerPos(newest->samplerB, gB, m_visSamplerPosB, p.oscBEngine == WaveForgeOscEngine::Sampler);
	}
	else
	{
		for (int g = 0; g < kVisGrains; ++g)
		{
			m_visGrainEnvA[static_cast<size_t>(g)].store(0.0f, std::memory_order_relaxed);
			m_visGrainEnvB[static_cast<size_t>(g)].store(0.0f, std::memory_order_relaxed);
		}
		m_visSamplerPosA.store(-1.0f, std::memory_order_relaxed);
		m_visSamplerPosB.store(-1.0f, std::memory_order_relaxed);
	}

	const float prevPeak = m_outputPeak.load(std::memory_order_relaxed);
	m_outputPeak.store(std::max(blockPeak, prevPeak * peakDecay), std::memory_order_relaxed);
}

} // namespace lmms

#endif // OPENLOOPS_WAVEFORGE_SYNTH_RENDER_H
