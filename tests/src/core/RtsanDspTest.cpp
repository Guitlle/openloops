/*
 * RtsanDspTest.cpp - Real-time safety verification suite for pure-DSP engines
 *                    under Clang 20 RealtimeSanitizer (-DWANT_RTSAN=ON)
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

#include <QtTest>

#include <array>
#include <cmath>
#include <numbers>

#include "LmmsCommonMacros.h"
#include "RealtimeStretcher.h"
#include "SampleFrame.h"

#include "plugins/AutoFilter/AutoFilterDsp.h"
#include "plugins/ChorusFlanger/ChorusFlangerDsp.h"
#include "plugins/DeEsser/DeEsserDsp.h"
#include "plugins/DrumRack/DrumRackDsp.h"
#include "plugins/GrooveShaper/GrooveShaperDsp.h"
#include "plugins/Limiter/LimiterDsp.h"
#include "plugins/LoFiColor/LoFiColorDsp.h"
#include "plugins/MultiSampler/MultiSamplerDsp.h"
#include "plugins/NoiseGate/NoiseGateDsp.h"
#include "plugins/SoftClipper/SoftClipperDsp.h"
#include "plugins/StereoStage/StereoStageDsp.h"
#include "plugins/StereoUtility/StereoUtilityDsp.h"
#include "plugins/TransientShaper/TransientShaperDsp.h"
#include "plugins/Tuner/TunerDsp.h"
#include "plugins/WaveForge/WaveForgeDsp.h"
#include "VocoderDsp.h"

using namespace lmms;

namespace
{

constexpr int kBlockSize = 256;
constexpr int kNumBlocks = 16;
constexpr double kSampleRate = 48000.0;

void fillTestSignal(SampleFrame* buf, int frames, int blockIdx) noexcept LMMS_NONBLOCKING
{
	const float basePhase = static_cast<float>(blockIdx * frames);
	for (int i = 0; i < frames; ++i)
	{
		const float t = (basePhase + static_cast<float>(i)) / static_cast<float>(kSampleRate);
		const float sL = 0.45f * std::sin(2.0f * std::numbers::pi_v<float> * 220.0f * t)
			+ 0.25f * std::sin(2.0f * std::numbers::pi_v<float> * 5500.0f * t);
		const float sR = 0.45f * std::sin(2.0f * std::numbers::pi_v<float> * 330.0f * t)
			+ 0.25f * std::sin(2.0f * std::numbers::pi_v<float> * 6200.0f * t);
		buf[i] = SampleFrame(sL, sR);
	}
}

bool allFinite(const SampleFrame* buf, int frames) noexcept LMMS_NONBLOCKING
{
	for (int i = 0; i < frames; ++i)
	{
		if (!std::isfinite(buf[i][0]) || !std::isfinite(buf[i][1]))
		{
			return false;
		}
	}
	return true;
}

bool runAutoFilterRt(StereoAutoFilterDsp& dsp, SampleFrame* buf) noexcept LMMS_NONBLOCKING
{
	StereoAutoFilterDsp::Params p{};
	p.cutoffHz = 1200.0f;
	p.resonance = 0.55f;
	p.lfoRateHz = 2.5f;
	p.lfoDepth = 0.5f;
	p.envDepth = 0.4f;
	for (int b = 0; b < kNumBlocks; ++b)
	{
		fillTestSignal(buf, kBlockSize, b);
		dsp.processBlock(buf, kBlockSize, kSampleRate, p);
		if (!allFinite(buf, kBlockSize)) { return false; }
	}
	return true;
}

bool runChorusFlangerRt(StereoChorusFlangerDsp& dsp, SampleFrame* buf) noexcept LMMS_NONBLOCKING
{
	StereoChorusFlangerDsp::Params p{};
	p.rateHz = 1.2f;
	p.depth = 0.6f;
	p.feedback = 0.35f;
	p.stereoSpreadDeg = 120.0f;
	p.mix = 0.5f;
	for (int b = 0; b < kNumBlocks; ++b)
	{
		fillTestSignal(buf, kBlockSize, b);
		dsp.processBlock(buf, kBlockSize, kSampleRate, p);
		if (!allFinite(buf, kBlockSize)) { return false; }
	}
	return true;
}

bool runDeEsserRt(StereoDeEsserDsp& dsp, SampleFrame* buf) noexcept LMMS_NONBLOCKING
{
	StereoDeEsserDsp::Params p{};
	p.mode = DeEsserMode::SplitBand;
	p.bandwidthQ = 2.0f;
	p.thresholdDb = -20.0f;
	p.maxRangeDb = 12.0f;
	for (int b = 0; b < kNumBlocks; ++b)
	{
		fillTestSignal(buf, kBlockSize, b);
		dsp.processBlock(buf, kBlockSize, kSampleRate, p);
		if (!allFinite(buf, kBlockSize)) { return false; }
	}
	return true;
}

bool runGrooveShaperRt(GrooveShaperDsp& dsp, SampleFrame* buf) noexcept LMMS_NONBLOCKING
{
	GrooveShaperParams p{};
	p.timeMode = TimeShaperMode::HalfTime;
	for (int b = 0; b < kNumBlocks; ++b)
	{
		fillTestSignal(buf, kBlockSize, b);
		dsp.processBlock(buf, kBlockSize, p, static_cast<float>(kSampleRate), 128.0f);
		if (!allFinite(buf, kBlockSize)) { return false; }
	}
	return true;
}

bool runLimiterRt(StereoLimiterDsp& dsp, SampleFrame* buf) noexcept LMMS_NONBLOCKING
{
	StereoLimiterDsp::Params p{};
	p.inputGainDb = 6.0f;
	p.ceilingDb = -0.3f;
	p.releaseMs = 80.0f;
	p.lookaheadMs = 2.0f;
	p.truePeak = true;
	for (int b = 0; b < kNumBlocks; ++b)
	{
		fillTestSignal(buf, kBlockSize, b);
		dsp.processBlock(buf, kBlockSize, kSampleRate, p);
		if (!allFinite(buf, kBlockSize)) { return false; }
	}
	return true;
}

bool runLoFiColorRt(LoFiColorDsp& dsp, SampleFrame* buf) noexcept LMMS_NONBLOCKING
{
	LoFiColorParams p{};
	p.wobbleRateHz = 1.5f;
	p.bitDepth = 10.0f;
	p.drive = 0.4f;
	p.mix = 0.8f;
	for (int b = 0; b < kNumBlocks; ++b)
	{
		fillTestSignal(buf, kBlockSize, b);
		dsp.processBlock(buf, kBlockSize, static_cast<float>(kSampleRate), p);
		if (!allFinite(buf, kBlockSize)) { return false; }
	}
	return true;
}

bool runMultiSamplerRt(MultiSamplerDsp& dsp, const MultiSamplerPatch& patch, SampleFrame* buf) noexcept LMMS_NONBLOCKING
{
	MultiSamplerDsp::Params p{};
	p.patch = &patch;
	p.velCurve = VelocityCurve::Punchy;
	p.humanize = 0.25f;
	p.punch = 0.35f;
	p.room = 0.30f;
	p.width = 1.15f;
	p.filterCutoffHz = 12000.0f;
	p.filterReso = 0.15f;
	p.midiMap = buildDrumMidiMap(DrumMidiMap::GmRoland);

	dsp.setPatchDefaults(&patch);
	dsp.setCc(64, 127, p);
	dsp.noteOn(1u, 60, 110, 0.0f, p);
	dsp.noteOn(2u, 46, 105, -0.2f, p);
	for (int b = 0; b < kNumBlocks; ++b)
	{
		if (b == 3) { dsp.noteOff(1u, p); }
		if (b == 4) { dsp.setCc(4, 110, p); }
		if (b == 6) { dsp.noteOn(3u, 42, 95, -0.2f, p); }
		if (b == 8) { dsp.setCc(64, 0, p); }
		if (b == 10) { dsp.polyAftertouch(60, 127, p); }
		dsp.render(buf, kBlockSize, kSampleRate, p);
		if (!allFinite(buf, kBlockSize)) { return false; }
	}
	return true;
}

bool runNoiseGateRt(StereoNoiseGateDsp& dsp, SampleFrame* buf) noexcept LMMS_NONBLOCKING
{
	StereoNoiseGateDsp::Params p{};
	p.thresholdDb = -24.0f;
	p.hysteresisDb = 3.0f;
	p.attackMs = 2.0f;
	p.holdMs = 20.0f;
	p.releaseMs = 100.0f;
	p.floorDb = -40.0f;
	p.ratio = 4.0f;
	for (int b = 0; b < kNumBlocks; ++b)
	{
		fillTestSignal(buf, kBlockSize, b);
		dsp.processBlock(buf, nullptr, kBlockSize, kSampleRate, p);
		if (!allFinite(buf, kBlockSize)) { return false; }
	}
	return true;
}

bool runSoftClipperRt(SoftClipperDsp& dsp, SampleFrame* buf) noexcept LMMS_NONBLOCKING
{
	SoftClipperParams p{};
	p.curve = ClipCurve::Cubic;
	p.driveDb = 6.0f;
	p.ceilingDb = -0.5f;
	p.mix = 1.0f;
	for (int b = 0; b < kNumBlocks; ++b)
	{
		fillTestSignal(buf, kBlockSize, b);
		dsp.processBlock(buf, kBlockSize, p, static_cast<float>(kSampleRate));
		if (!allFinite(buf, kBlockSize)) { return false; }
	}
	return true;
}

bool runStereoUtilityRt(StereoUtilityDsp& dsp, SampleFrame* buf) noexcept LMMS_NONBLOCKING
{
	StereoUtilityDsp::Params p{};
	p.gainDb = 1.5f;
	p.pan = 0.1f;
	p.monoBassHz = 120.0f;
	for (int b = 0; b < kNumBlocks; ++b)
	{
		fillTestSignal(buf, kBlockSize, b);
		dsp.processBlock(buf, kBlockSize, kSampleRate, p);
		if (!allFinite(buf, kBlockSize)) { return false; }
	}
	return true;
}

bool runStereoStageRt(StereoStageDsp& dsp, SampleFrame* buf) noexcept LMMS_NONBLOCKING
{
	StereoStageDsp::Params p{};
	p.bandWidth = {0.0f, 95.0f, 125.0f, 150.0f};
	p.bandPan = {0.0f, -15.0f, 15.0f, 0.0f};
	p.stageX = 45.0f;
	p.stageDepth = 55.0f;
	p.stereoizerAmount = 70.0f;
	p.stereoizerTone = 60.0f;
	for (int b = 0; b < kNumBlocks; ++b)
	{
		p.stereoizerMode = static_cast<StereoizerMode>(b % 4);
		p.listenMode = static_cast<StereoStageListenMode>((b / 4) % 4);
		fillTestSignal(buf, kBlockSize, b);
		dsp.processBlock(buf, kBlockSize, kSampleRate, p);
		if (!allFinite(buf, kBlockSize)) { return false; }
	}
	return true;
}

bool runTransientShaperRt(StereoTransientShaperDsp& dsp, SampleFrame* buf) noexcept LMMS_NONBLOCKING
{
	StereoTransientShaperDsp::Params p{};
	for (int b = 0; b < kNumBlocks; ++b)
	{
		fillTestSignal(buf, kBlockSize, b);
		dsp.processBlock(buf, kBlockSize, kSampleRate, p);
		if (!allFinite(buf, kBlockSize)) { return false; }
	}
	return true;
}

bool runTunerRt(StereoTunerDsp& dsp, SampleFrame* buf) noexcept LMMS_NONBLOCKING
{
	StereoTunerDsp::Params p{};
	p.muteOutput = false;
	for (int b = 0; b < kNumBlocks; ++b)
	{
		fillTestSignal(buf, kBlockSize, b);
		dsp.processBlock(buf, kBlockSize, kSampleRate, p);
		if (!allFinite(buf, kBlockSize)) { return false; }
	}
	return true;
}

bool runDrumRackRt(DrumRackDsp& dsp, const SampleFrame* padSample, int padFrames, SampleFrame* buf) noexcept LMMS_NONBLOCKING
{
	DrumRackDsp::SampleView view{};
	view.data = padSample;
	view.numFrames = padFrames;
	view.sampleRate = static_cast<float>(kSampleRate);

	DrumRackDsp::PadParams params{};
	params.chokeGroup = 1;

	dsp.triggerPad(0, 0.9f, 0.0f, 0, view, params, static_cast<float>(kSampleRate));
	for (int b = 0; b < kNumBlocks; ++b)
	{
		for (int i = 0; i < kBlockSize; ++i) { buf[i] = SampleFrame(0.0f, 0.0f); }
		if (b == 4)
		{
			dsp.triggerPad(1, 0.8f, 0.0f, 16, view, params, static_cast<float>(kSampleRate));
		}
		dsp.render(buf, kBlockSize, 1.0f);
		if (!allFinite(buf, kBlockSize)) { return false; }
	}
	return true;
}

bool runVocoderRt(VocoderDsp& dsp, SampleFrame* buf, SampleFrame* aux) noexcept LMMS_NONBLOCKING
{
	std::array<float, VocoderDsp::kMaxBands> eq{};
	for (size_t i = 0; i < eq.size(); ++i)
	{
		eq[i] = (i % 2 == 0) ? 2.0f : -2.0f;
	}

	VocoderDsp::Params params;
	params.numBands = 24;
	params.routingMode = VocoderRoutingMode::SidechainToTrack;
	params.formantShiftSemitones = 5.0f;
	params.bandwidthQ = 1.8f;
	params.attackMs = 6.0f;
	params.releaseMs = 55.0f;
	params.sibilanceAmount = 0.4f;
	params.stereoSpread = 0.6f;
	params.driveDb = 3.0f;
	params.outputGainDb = 0.0f;
	params.mix = 1.0f;
	params.freeze = false;
	params.bandEqDb = eq.data();

	for (int block = 0; block < kNumBlocks; ++block)
	{
		fillTestSignal(buf, kBlockSize, block);
		fillTestSignal(aux, kBlockSize, block + 3);
		if (block >= 4 && block < 8)
		{
			params.routingMode = VocoderRoutingMode::InternalCarrier;
			params.pitchMode = VocoderPitchMode::AutoTrack;
			params.carrierWave = VocoderCarrierWave::SuperSaw;
		}
		else if (block >= 8 && block < 12)
		{
			params.freeze = true;
		}
		else
		{
			params.routingMode = VocoderRoutingMode::SidechainToTrack;
			params.freeze = false;
		}
		dsp.processBlock(buf, aux, kBlockSize, kSampleRate, params);
		if (!allFinite(buf, kBlockSize)) { return false; }
	}
	return true;
}

bool runWaveForgeRt(
	WaveForgeDsp& dsp,
	const WaveForgeWavetableBank& bankA,
	const WaveForgeWavetableBank& bankB,
	const WaveForgeGranularSample& granSample,
	const WaveForgeSeqCurve& seqCurve,
	SampleFrame* buf) noexcept LMMS_NONBLOCKING
{
	WaveForgeDsp::Params p;
	p.bankA = &bankA;
	p.bankB = &bankB;
	p.granularA = &granSample;
	p.granularB = &granSample;
	p.oscAPos = 0.4f;
	p.oscBPos = 0.65f;
	p.oscAWarpMode = WaveForgeWarpMode::Asym;
	p.oscAWarpAmt = 0.45f;
	p.oscBWarpMode = WaveForgeWarpMode::Quantize;
	p.oscBWarpAmt = 0.35f;
	p.oscAUnison = 8;
	p.oscBUnison = 4;
	p.oscABlend = 0.8f;
	p.oscAPhaseRand = 0.0f;
	p.subBypassFilter = true;
	p.noiseLevel = 0.35f;
	p.noiseMode = WaveForgeNoiseMode::Transient;
	p.morphX = 0.35f;
	p.morphY = 0.65f;
	p.morphMode = WaveForgeMorphMode::Vector4Corner;
	p.wseqEnabled = true;
	p.wseqCurveMode = false;
	p.wseqSteps = 8;
	p.wseqRateIdx = 5;
	p.wseqGlide = 0.3f;
	p.wseqCurve = &seqCurve;
	p.filterMode = WaveForgeFilterMode::CombPos;
	p.filterCutoffHz = 320.0f;
	p.filterRes = 0.78f;
	p.filterDriveDb = 7.0f;
	p.filterDriveMode = WaveForgeDriveMode::Fold;
	p.filterDrivePost = true;
	p.ampCurve = 0.4f;
	p.modCurve = 0.5f;
	p.env3Curve = 0.75f;
	p.lfo[0] = {WaveForgeLfoShape::SampleHold, true, 3.0f, 6, true};
	p.lfo[1] = {WaveForgeLfoShape::Triangle, false, 0.8f, 2, false};
	p.modMatrix[0] = {WaveForgeModSource::Lfo1, WaveForgeModDest::FilterCutoff, 0.45f};
	p.modMatrix[1] = {WaveForgeModSource::Env3, WaveForgeModDest::PitchAll, 0.25f};
	p.modMatrix[2] = {WaveForgeModSource::Lfo2, WaveForgeModDest::UnisonDetune, 0.35f};
	p.modMatrix[3] = {WaveForgeModSource::Velocity, WaveForgeModDest::MorphX, 0.30f};
	p.modMatrix[4] = {WaveForgeModSource::Macro1, WaveForgeModDest::FilterDrive, 0.65f};
	p.macros = {0.6f, 0.3f, 0.8f, 0.2f};
	p.voiceMode = WaveForgeVoiceMode::Legato;
	p.glideMs = 65.0f;
	p.glideAlways = true;

	dsp.setUnisonPhaseRandom(0.0f, 0.5f);
	dsp.setVoiceConfig(WaveForgeVoiceMode::Legato, 65.0f, true);
	dsp.noteOn(1, 220.0f, 0.9f, -0.2f);
	dsp.noteOn(2, 277.18f, 0.85f, 0.2f);
	dsp.noteOn(3, 329.63f, 0.8f, 0.0f);
	for (int block = 0; block < kNumBlocks; ++block)
	{
		if (block == 4) { dsp.noteOff(3); } // Last-note-priority legato return
		if (block == 6) { dsp.setVoiceFrequency(2, 246.94f); p.pitchBendSemis = 2.0f; }
		if (block == 10) { dsp.noteOff(1); dsp.noteOff(2); p.pitchBendSemis = 0.0f; }
		if (block == 11) { dsp.noteOn(4, 196.0f, 0.92f, 0.0f); }
		p.oscAEngine = (block < 4) ? WaveForgeOscEngine::Wavetable
			: ((block < 9) ? WaveForgeOscEngine::Granular : WaveForgeOscEngine::Sampler);
		p.oscBEngine = (block < 2) ? WaveForgeOscEngine::Wavetable
			: ((block < 7) ? WaveForgeOscEngine::Granular : WaveForgeOscEngine::Sampler);
		if (block == 8)
		{
			// Exercise WT OSC A FM B->A modulated by SMP OSC B under RTSan
			p.oscAEngine = WaveForgeOscEngine::Wavetable;
			p.oscAWarpMode = WaveForgeWarpMode::FmBtoA;
		}
		p.oscASampleStart = 0.18f;
		p.oscASampleEnd = 0.76f;
		p.oscASampleGainDb = 15.0f;
		p.oscBSampleStart = 0.25f;
		p.oscBSampleEnd = 0.85f;
		p.oscBSampleGainDb = 9.0f;
		if (block == 5) { dsp.startPreview(0, true); }
		if (block == 9) { dsp.stopPreview(); }
		p.oscAGranMode = static_cast<WaveForgeGranularMode>(block % 6);
		p.oscBGranMode = static_cast<WaveForgeGranularMode>((block + 3) % 6);
		p.oscASamplerMode = static_cast<WaveForgeSamplerMode>(block % 5);
		p.oscBSamplerMode = static_cast<WaveForgeSamplerMode>((block + 2) % 5);
		p.wseqCurveMode = (block >= 8);
		p.filterMode = (block < 4) ? WaveForgeFilterMode::Lp24
			: ((block < 8) ? WaveForgeFilterMode::Formant
			: ((block < 12) ? WaveForgeFilterMode::CombPos : WaveForgeFilterMode::CombNeg));
		p.noiseMode = (block < 8) ? WaveForgeNoiseMode::Transient : WaveForgeNoiseMode::Pink;
		dsp.render(buf, kBlockSize, kSampleRate, 128.0, p);
		if (!allFinite(buf, kBlockSize)) { return false; }
	}
	return true;
}

} // namespace

class RtsanDspTest : public QObject
{
	Q_OBJECT

private slots:
	void testAllPureDspEnginesAreRealTimeSafe()
	{
		std::array<SampleFrame, kBlockSize> buf{};
		std::array<SampleFrame, 1024> drumSample{};
		fillTestSignal(drumSample.data(), static_cast<int>(drumSample.size()), 0);

		{
			StereoAutoFilterDsp dsp;
			dsp.reset();
			QVERIFY(runAutoFilterRt(dsp, buf.data()));
		}
		{
			StereoChorusFlangerDsp dsp;
			dsp.reset();
			QVERIFY(runChorusFlangerRt(dsp, buf.data()));
		}
		{
			StereoDeEsserDsp dsp;
			dsp.reset();
			QVERIFY(runDeEsserRt(dsp, buf.data()));
		}
		{
			GrooveShaperDsp dsp;
			dsp.reset();
			QVERIFY(runGrooveShaperRt(dsp, buf.data()));
		}
		{
			StereoLimiterDsp dsp;
			dsp.reset();
			QVERIFY(runLimiterRt(dsp, buf.data()));
		}
		{
			LoFiColorDsp dsp;
			dsp.reset();
			QVERIFY(runLoFiColorRt(dsp, buf.data()));
		}
		{
			MultiSamplerPatch msPatch;
			msPatch.isDrumKit = true;
			msPatch.defaultCc.fill(0);
			msPatch.defaultCc[7] = 127;
			msPatch.defaultCc[10] = 64;
			auto msSample = std::make_shared<MultiSamplerSample>();
			msSample->numFrames = static_cast<int>(drumSample.size());
			msSample->sampleRate = kSampleRate;
			msSample->pcm.resize(drumSample.size() * 2);
			for (size_t i = 0; i < drumSample.size(); ++i)
			{
				msSample->pcm[i * 2] = static_cast<int16_t>(std::clamp(drumSample[i][0], -1.0f, 1.0f) * 32767.0f);
				msSample->pcm[i * 2 + 1] = static_cast<int16_t>(std::clamp(drumSample[i][1], -1.0f, 1.0f) * 32767.0f);
			}
			msPatch.samples.push_back(std::move(msSample));
			MultiSamplerRegion rLoop;
			rLoop.sampleIndex = 0;
			rLoop.lokey = 60; rLoop.hikey = 60; rLoop.pitchKeycenter = 60;
			rLoop.loopMode = SfzLoopMode::LoopContinuous;
			rLoop.loopStart = 128; rLoop.loopEnd = 900;
			msPatch.regions.push_back(rLoop);
			MultiSamplerRegion rOpenHat;
			rOpenHat.sampleIndex = 0;
			rOpenHat.lokey = 46; rOpenHat.hikey = 46; rOpenHat.pitchKeycenter = 46;
			rOpenHat.loopMode = SfzLoopMode::OneShot; rOpenHat.group = 2; rOpenHat.offBy = 1;
			msPatch.regions.push_back(rOpenHat);
			MultiSamplerRegion rClosedHat;
			rClosedHat.sampleIndex = 0;
			rClosedHat.lokey = 42; rClosedHat.hikey = 42; rClosedHat.pitchKeycenter = 42;
			rClosedHat.loopMode = SfzLoopMode::OneShot; rClosedHat.group = 1; rClosedHat.offBy = 1;
			msPatch.regions.push_back(rClosedHat);

			auto dsp = std::make_unique<MultiSamplerDsp>();
			dsp->reset();
			QVERIFY(runMultiSamplerRt(*dsp, msPatch, buf.data()));
		}
		{
			StereoNoiseGateDsp dsp;
			dsp.reset();
			QVERIFY(runNoiseGateRt(dsp, buf.data()));
		}
		{
			SoftClipperDsp dsp;
			dsp.reset();
			QVERIFY(runSoftClipperRt(dsp, buf.data()));
		}
		{
			StereoUtilityDsp dsp;
			dsp.reset();
			QVERIFY(runStereoUtilityRt(dsp, buf.data()));
		}
		{
			StereoStageDsp dsp;
			dsp.reset();
			QVERIFY(runStereoStageRt(dsp, buf.data()));
		}
		{
			StereoTransientShaperDsp dsp;
			dsp.reset();
			QVERIFY(runTransientShaperRt(dsp, buf.data()));
		}
		{
			StereoTunerDsp dsp;
			dsp.reset();
			QVERIFY(runTunerRt(dsp, buf.data()));
		}
		{
			DrumRackDsp dsp;
			dsp.reset();
			QVERIFY(runDrumRackRt(dsp, drumSample.data(), static_cast<int>(drumSample.size()), buf.data()));
		}
		{
			RealtimeStretcher stretcher;
			auto runStretcher = [](RealtimeStretcher& st, const SampleFrame* src, f_cnt_t srcLen, SampleFrame* out) noexcept LMMS_NONBLOCKING -> bool {
				const WarpMarker markers[3] = {
					WarpMarker{0, 0.0},
					WarpMarker{srcLen / 2, 1.5},
					WarpMarker{srcLen, 4.0}
				};
				st.configure(static_cast<sample_rate_t>(kSampleRate), static_cast<sample_rate_t>(kSampleRate), WarpMode::Tonal);
				st.setWarpMarkers(markers, 3);
				st.reset(0.0);
				for (int b = 0; b < kNumBlocks; ++b)
				{
					const f_cnt_t n = st.process(src, srcLen, 0, srcLen, false, out, kBlockSize, 1.15, 0.8909, 128.0);
					if (n > 0 && !allFinite(out, n)) { return false; }
				}
				return true;
			};
			QVERIFY(runStretcher(stretcher, drumSample.data(), static_cast<f_cnt_t>(drumSample.size()), buf.data()));
		}
		{
			VocoderDsp vocoder;
			SampleFrame trackBuf[kBlockSize]{};
			SampleFrame auxBuf[kBlockSize]{};
			QVERIFY(runVocoderRt(vocoder, trackBuf, auxBuf));
		}
		{
			auto bankA = std::make_unique<WaveForgeWavetableBank>();
			auto bankB = std::make_unique<WaveForgeWavetableBank>();
			WaveForgeTableBuilder::buildFactoryBank(2, *bankA);
			WaveForgeTableBuilder::buildFactoryBank(4, *bankB);
			auto granSample = std::make_unique<WaveForgeGranularSample>();
			WaveForgeTableBuilder::buildDefaultGranularSample(*granSample, kSampleRate);
			const WaveForgeSeqCurve seqCurve = WaveForgeSeqCurve::makePreset(4);
			WaveForgeDsp wf;
			SampleFrame outBuf[kBlockSize]{};
			QVERIFY(runWaveForgeRt(wf, *bankA, *bankB, *granSample, seqCurve, outBuf));
		}
	}
};

QTEST_MAIN(RtsanDspTest)
#include "RtsanDspTest.moc"
