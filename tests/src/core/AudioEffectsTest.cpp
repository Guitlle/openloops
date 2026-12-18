/*
 * AudioEffectsTest.cpp - DSP and plugin tests for Limiter and StereoUtility stock audio tools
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

#include <cmath>
#include <memory>
#include <numbers>
#include <vector>

#include <QCoreApplication>
#include <QDir>
#include <QDomDocument>
#include <QTest>

#include "AudioBuffer.h"
#include "ConfigManager.h"
#include "Effect.h"
#include "EffectControls.h"
#include "Engine.h"
#include "PluginFactory.h"
#include "SampleFrame.h"

#include "../../../plugins/AutoFilter/AutoFilterDsp.h"
#include "../../../plugins/ChorusFlanger/ChorusFlangerDsp.h"
#include "../../../plugins/DeEsser/DeEsserDsp.h"
#include "../../../plugins/Limiter/LimiterDsp.h"
#include "../../../plugins/NoiseGate/NoiseGateDsp.h"
#include "../../../plugins/StereoStage/StereoStageDsp.h"
#include "../../../plugins/StereoUtility/StereoUtilityDsp.h"
#include "../../../plugins/TransientShaper/TransientShaperDsp.h"
#include "../../../plugins/Tuner/TunerDsp.h"
#include "VocoderDsp.h"

using namespace lmms;

class AudioEffectsTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		qputenv("OPENLOOPS_DISABLE_RPC", "1");
		QDir::addSearchPath("plugins", QCoreApplication::applicationDirPath() + "/../plugins");
		Engine::init(true);
		getPluginFactory()->discoverPlugins();
	}

	void cleanupTestCase()
	{
		Engine::destroy();
	}

	void limiterBrickwallAndSoftClipEnforceCeiling()
	{
		constexpr double sr = 48000.0;
		constexpr int frames = 2048;

		// Brickwall mode: +12 dB drive into -1.0 dB ceiling must NEVER exceed ceiling
		StereoLimiterDsp lim;
		StereoLimiterDsp::Params p;
		p.inputGainDb = 12.0f;
		p.ceilingDb = -1.0f;
		p.releaseMs = 50.0f;
		p.lookaheadMs = 2.0f;
		p.mode = LimiterMode::Brickwall;

		const float ceilingAmp = std::pow(10.0f, p.ceilingDb / 20.0f);
		std::vector<SampleFrame> buf(frames);
		for (int i = 0; i < frames; ++i)
		{
			const float s = std::sin(2.0f * std::numbers::pi_v<float> * 440.0f * i / static_cast<float>(sr));
			buf[static_cast<size_t>(i)] = SampleFrame{s, s};
		}

		lim.processBlock(buf.data(), frames, sr, p);

		float maxOut = 0.0f;
		for (const auto& f : buf)
		{
			QVERIFY(std::isfinite(f[0]) && std::isfinite(f[1]));
			maxOut = std::max(maxOut, std::max(std::abs(f[0]), std::abs(f[1])));
		}
		QVERIFY2(maxOut <= ceilingAmp + 1e-4f, qPrintable(QStringLiteral("maxOut=%1 ceil=%2").arg(maxOut).arg(ceilingAmp)));
		QVERIFY(lim.gainReductionDb() > 6.0f);

		// Soft Clip mode: smooth tanh bounding below ceiling
		p.mode = LimiterMode::SoftClip;
		for (int i = 0; i < frames; ++i)
		{
			const float s = 2.5f * std::sin(2.0f * std::numbers::pi_v<float> * 220.0f * i / static_cast<float>(sr));
			buf[static_cast<size_t>(i)] = SampleFrame{s, -s};
		}
		lim.processBlock(buf.data(), frames, sr, p);
		for (const auto& f : buf)
		{
			QVERIFY(std::abs(f[0]) <= ceilingAmp + 1e-4f);
			QVERIFY(std::abs(f[1]) <= ceilingAmp + 1e-4f);
		}
	}

	void stereoUtilityWidthMonoBassAndPhase()
	{
		constexpr double sr = 48000.0;
		constexpr int frames = 4096;

		StereoUtilityDsp util;
		StereoUtilityDsp::Params p;

		// 1. Width = 0% collapses out-of-phase stereo to mono (L == R)
		p.widthPercent = 0.0f;
		std::vector<SampleFrame> buf(frames);
		for (int i = 0; i < frames; ++i)
		{
			buf[static_cast<size_t>(i)] = SampleFrame{0.8f, 0.2f};
		}
		util.processBlock(buf.data(), frames, sr, p);
		QVERIFY(std::abs(buf[100][0] - 0.5f) < 1e-4f);
		QVERIFY(std::abs(buf[100][1] - 0.5f) < 1e-4f);
		QVERIFY(util.correlation() > 0.99f);

		// 2. Mono-bass crossover at 200 Hz attenuates 50 Hz side signal while passing 2 kHz side signal
		util.reset();
		p = StereoUtilityDsp::Params{};
		p.monoBassHz = 200.0f;

		// Low frequency pure side signal (L = +s, R = -s)
		for (int i = 0; i < frames; ++i)
		{
			const float s = std::sin(2.0f * std::numbers::pi_v<float> * 50.0f * i / static_cast<float>(sr));
			buf[static_cast<size_t>(i)] = SampleFrame{s, -s};
		}
		util.processBlock(buf.data(), frames, sr, p);
		double lowSideEnergy = 0.0;
		for (int i = 2048; i < frames; ++i)
		{
			const float side = 0.5f * (buf[static_cast<size_t>(i)][0] - buf[static_cast<size_t>(i)][1]);
			lowSideEnergy += side * side;
		}
		const double lowSideRms = std::sqrt(lowSideEnergy / (frames - 2048));
		QVERIFY2(lowSideRms < 0.08, qPrintable(QStringLiteral("50 Hz side RMS too high: %1").arg(lowSideRms)));

		// High frequency pure side signal (2 kHz)
		util.reset();
		for (int i = 0; i < frames; ++i)
		{
			const float s = std::sin(2.0f * std::numbers::pi_v<float> * 2000.0f * i / static_cast<float>(sr));
			buf[static_cast<size_t>(i)] = SampleFrame{s, -s};
		}
		util.processBlock(buf.data(), frames, sr, p);
		double highSideEnergy = 0.0;
		for (int i = 2048; i < frames; ++i)
		{
			const float side = 0.5f * (buf[static_cast<size_t>(i)][0] - buf[static_cast<size_t>(i)][1]);
			highSideEnergy += side * side;
		}
		const double highSideRms = std::sqrt(highSideEnergy / (frames - 2048));
		QVERIFY2(highSideRms > 0.65, qPrintable(QStringLiteral("2 kHz side RMS too low: %1").arg(highSideRms)));

		// 3. Swap L/R + Invert L
		p = StereoUtilityDsp::Params{};
		p.swapLR = true;
		p.invertLeft = true;
		buf[0] = SampleFrame{0.3f, 0.7f};
		util.processBlock(buf.data(), 1, sr, p);
		QVERIFY(std::abs(buf[0][0] - (-0.7f)) < 1e-4f);
		QVERIFY(std::abs(buf[0][1] - 0.3f) < 1e-4f);
	}

	void instantiateLimiterAndStereoUtilityPlugins()
	{
		std::unique_ptr<Effect> lim(Effect::instantiate("limiter", nullptr, nullptr));
		QVERIFY(lim != nullptr);
		QVERIFY(lim->isOkay());
		// Default Brickwall 2 ms lookahead should report > 0 PDC latency samples
		QVERIFY(lim->latencySamples() > 0);

		std::unique_ptr<Effect> util(Effect::instantiate("stereoutility", nullptr, nullptr));
		QVERIFY(util != nullptr);
		QVERIFY(util->isOkay());
		QCOMPARE(util->latencySamples(), f_cnt_t{0});

		std::unique_ptr<Effect> flt(Effect::instantiate("autofilter", nullptr, nullptr));
		QVERIFY(flt != nullptr);
		QVERIFY(flt->isOkay());

		std::unique_ptr<Effect> mod(Effect::instantiate("chorusflanger", nullptr, nullptr));
		QVERIFY(mod != nullptr);
		QVERIFY(mod->isOkay());

		std::unique_ptr<Effect> gate(Effect::instantiate("noisegate", nullptr, nullptr));
		QVERIFY(gate != nullptr);
		QVERIFY(gate->isOkay());

		std::unique_ptr<Effect> ts(Effect::instantiate("transientshaper", nullptr, nullptr));
		QVERIFY(ts != nullptr);
		QVERIFY(ts->isOkay());

		std::unique_ptr<Effect> tuner(Effect::instantiate("tuner", nullptr, nullptr));
		QVERIFY(tuner != nullptr);
		QVERIFY(tuner->isOkay());
		QCOMPARE(tuner->latencySamples(), f_cnt_t{0});
	}

	void autoFilterSvfStopbandAndModulation()
	{
		constexpr double sr = 48000.0;
		constexpr int frames = 4096;

		auto measureRms = [&](AutoFilterType type, float cutoffHz, float toneHz) -> double {
			StereoAutoFilterDsp flt;
			StereoAutoFilterDsp::Params p;
			p.type = type;
			p.cutoffHz = cutoffHz;
			p.resonance = 0.2f;
			std::vector<SampleFrame> buf(frames);
			for (int i = 0; i < frames; ++i)
			{
				const float s = std::sin(2.0f * std::numbers::pi_v<float> * toneHz * i / static_cast<float>(sr));
				buf[static_cast<size_t>(i)] = SampleFrame{s, s};
			}
			flt.processBlock(buf.data(), frames, sr, p);
			double sumSq = 0.0;
			for (int i = 1024; i < frames; ++i)
			{
				const float v = buf[static_cast<size_t>(i)][0];
				if (!std::isfinite(v)) { return -1.0; }
				sumSq += static_cast<double>(v) * static_cast<double>(v);
			}
			return std::sqrt(sumSq / (frames - 1024));
		};

		const double lpPass = measureRms(AutoFilterType::LowPass24, 500.0f, 150.0f);
		const double lpStop = measureRms(AutoFilterType::LowPass24, 500.0f, 5000.0f);
		QVERIFY(lpPass > 0.6);
		QVERIFY2(lpStop >= 0.0 && lpStop < 0.02, qPrintable(QStringLiteral("LP24 stopband too loud: %1").arg(lpStop)));

		const double hpPass = measureRms(AutoFilterType::HighPass24, 2000.0f, 8000.0f);
		const double hpStop = measureRms(AutoFilterType::HighPass24, 2000.0f, 150.0f);
		QVERIFY(hpPass > 0.6);
		QVERIFY2(hpStop >= 0.0 && hpStop < 0.02, qPrintable(QStringLiteral("HP24 stopband too loud: %1").arg(hpStop)));

		// Envelope follower + LFO modulation stays finite and moves effective cutoff
		StereoAutoFilterDsp modFlt;
		StereoAutoFilterDsp::Params mp;
		mp.cutoffHz = 500.0f;
		mp.envDepth = 0.8f;
		mp.lfoRateHz = 4.0f;
		mp.lfoDepth = 0.5f;
		mp.driveDb = 6.0f;
		std::vector<SampleFrame> buf(2048, SampleFrame{0.6f, 0.6f});
		modFlt.processBlock(buf.data(), 2048, sr, mp);
		QVERIFY(std::isfinite(modFlt.effectiveCutoffHz()));
		QVERIFY(modFlt.effectiveCutoffHz() > 550.0f);
	}

	void chorusFlangerPhaserStereoAndStability()
	{
		constexpr double sr = 48000.0;
		constexpr int frames = 4096;

		for (ModulationMode mode : {
			ModulationMode::Chorus,
			ModulationMode::Flanger,
			ModulationMode::Phaser,
			ModulationMode::Dimension})
		{
			StereoChorusFlangerDsp dsp;
			StereoChorusFlangerDsp::Params p;
			p.mode = mode;
			p.rateHz = 1.5f;
			p.depth = 0.7f;
			p.feedback = 0.5f;
			p.stereoSpreadDeg = 120.0f;
			p.mix = 0.6f;

			std::vector<SampleFrame> buf(frames);
			for (int i = 0; i < frames; ++i)
			{
				const float s = 0.5f * std::sin(2.0f * std::numbers::pi_v<float> * 330.0f * i / static_cast<float>(sr));
				buf[static_cast<size_t>(i)] = SampleFrame{s, s};
			}
			dsp.processBlock(buf.data(), frames, sr, p);

			double diffEnergy = 0.0;
			for (int i = 1024; i < frames; ++i)
			{
				QVERIFY(std::isfinite(buf[static_cast<size_t>(i)][0]));
				QVERIFY(std::isfinite(buf[static_cast<size_t>(i)][1]));
				const double d = buf[static_cast<size_t>(i)][0] - buf[static_cast<size_t>(i)][1];
				diffEnergy += d * d;
			}
			// Stereo spread on mono input must generate real L/R stereo width!
			QVERIFY2(diffEnergy > 1e-3, qPrintable(QStringLiteral("Mode %1 produced no stereo width").arg(static_cast<int>(mode))));
		}
	}

	void noiseGateHysteresisAndExternalSidechain()
	{
		constexpr double sr = 48000.0;
		StereoNoiseGateDsp gate;
		StereoNoiseGateDsp::Params p;
		p.thresholdDb = -20.0f; // 0.1 linear
		p.hysteresisDb = 6.0f;  // closes below -26 dB (~0.05)
		p.floorDb = -60.0f;
		p.ratio = 20.0f;        // hard gate
		p.attackMs = 0.5f;
		p.holdMs = 0.0f;
		p.releaseMs = 15.0f;
		p.scHpfHz = 20.0f;      // bypassed

		// 1. Quiet noise floor (-40 dB = 0.01) stays gated closed
		std::vector<SampleFrame> quiet(4096, SampleFrame{0.01f, 0.01f});
		gate.processBlock(quiet.data(), nullptr, 4096, sr, p);
		QCOMPARE(gate.gateState(), GateState::Closed);
		QVERIFY2(std::abs(quiet.back()[0]) < 0.0002f, qPrintable(QStringLiteral("Gate leak: %1").arg(quiet.back()[0])));

		// 2. Loud burst (-6 dB = 0.5) opens gate cleanly
		std::vector<SampleFrame> loud(2048, SampleFrame{0.5f, 0.5f});
		gate.processBlock(loud.data(), nullptr, 2048, sr, p);
		QCOMPARE(gate.gateState(), GateState::Open);
		QVERIFY(std::abs(loud.back()[0] - 0.5f) < 0.02f);

		// 3. Hysteresis zone (-23 dB = 0.07, between -26 dB close and -20 dB open) keeps gate OPEN!
		std::vector<SampleFrame> hyst(2048, SampleFrame{0.07f, 0.07f});
		gate.processBlock(hyst.data(), nullptr, 2048, sr, p);
		QCOMPARE(gate.gateState(), GateState::Open);

		// 4. External sidechain (Aux 3/4): silent sidechain closes gate even on loud main pad!
		std::vector<SampleFrame> pad(4096, SampleFrame{0.5f, 0.5f});
		std::vector<SampleFrame> scSilent(4096, SampleFrame{0.0f, 0.0f});
		gate.processBlock(pad.data(), scSilent.data(), 4096, sr, p);
		QCOMPARE(gate.gateState(), GateState::Closed);
		QVERIFY(std::abs(pad.back()[0]) < 0.005f);

		// Loud sidechain trigger re-opens the pad
		std::vector<SampleFrame> pad2(2048, SampleFrame{0.5f, 0.5f});
		std::vector<SampleFrame> scTrig(2048, SampleFrame{0.6f, 0.6f});
		gate.processBlock(pad2.data(), scTrig.data(), 2048, sr, p);
		QCOMPARE(gate.gateState(), GateState::Open);
		QVERIFY(std::abs(pad2.back()[0] - 0.5f) < 0.02f);
	}

	void transientShaperAttackAndSustain()
	{
		constexpr double sr = 48000.0;
		constexpr int total = 12000; // 250 ms percussive hit + tail

		auto makeDrumHit = [&]() {
			std::vector<SampleFrame> buf(total, SampleFrame{0.0f, 0.0f});
			for (int i = 0; i < total; ++i)
			{
				// Leading silence (20 ms) -> sharp attack + long 200 ms decaying tail
				if (i >= 960)
				{
					const float t = static_cast<float>(i - 960);
					const float env = 0.35f * std::exp(-t / 4800.0f);
					const float s = env * std::sin(2.0f * std::numbers::pi_v<float> * 220.0f * t / static_cast<float>(sr));
					buf[static_cast<size_t>(i)] = SampleFrame{s, s};
				}
			}
			return buf;
		};

		auto rmsRange = [](const std::vector<SampleFrame>& b, int s, int e) {
			double sum = 0.0;
			for (int i = s; i < e; ++i) { sum += b[static_cast<size_t>(i)][0] * b[static_cast<size_t>(i)][0]; }
			return std::sqrt(sum / (e - s));
		};

		const auto dry = makeDrumHit();
		const double dryAttackRms = rmsRange(dry, 960, 1600);
		const double dryTailRms = rmsRange(dry, 4000, 9000);

		// 1. Positive Attack (+80%) punches attack transient clearly above dry
		auto boosted = dry;
		StereoTransientShaperDsp tsBoost;
		StereoTransientShaperDsp::Params pb;
		pb.attackPct = 80.0f;
		pb.sustainPct = 0.0f;
		pb.softClip = true;
		tsBoost.processBlock(boosted.data(), total, sr, pb);
		const double boostAttackRms = rmsRange(boosted, 960, 1600);
		QVERIFY2(boostAttackRms > dryAttackRms * 1.25,
			qPrintable(QStringLiteral("Attack boost too weak: dry=%1 boosted=%2").arg(dryAttackRms).arg(boostAttackRms)));
		for (const auto& f : boosted)
		{
			QVERIFY(std::isfinite(f[0]) && std::abs(f[0]) <= 1.001f);
		}

		// 2. Negative Sustain (-80%) tightens/reduces tail energy clearly below dry
		auto tight = dry;
		StereoTransientShaperDsp tsTight;
		StereoTransientShaperDsp::Params pt;
		pt.attackPct = 0.0f;
		pt.sustainPct = -80.0f;
		tsTight.processBlock(tight.data(), total, sr, pt);
		const double tightTailRms = rmsRange(tight, 4000, 9000);
		QVERIFY2(tightTailRms < dryTailRms * 0.70,
			qPrintable(QStringLiteral("Sustain cut too weak: dry=%1 tight=%2").arg(dryTailRms).arg(tightTailRms)));
	}

	void limiterLufsMeterAndMonoCompatibleWidener()
	{
		constexpr double sr = 48000.0;

		// 1. ITU-R BS.1770 LUFS calibration: -20 dBFS (0.1 amp) 1 kHz stereo sine -> ~ -20 LUFS
		StereoLimiterDsp lim;
		lim.setup(sr);
		StereoLimiterDsp::Params lp;
		lp.inputGainDb = 0.0f;
		lp.ceilingDb = 0.0f;
		lp.truePeak = false;
		std::vector<SampleFrame> lbuf(48000);
		for (int i = 0; i < 48000; ++i)
		{
			const float s = 0.1f * std::sin(2.0f * std::numbers::pi_v<float> * 1000.0f * i / static_cast<float>(sr));
			lbuf[static_cast<size_t>(i)] = SampleFrame{s, s};
		}
		lim.processBlock(lbuf.data(), 48000, sr, lp);
		const float mLufs = lim.loudnessMeter().momentaryLufs();
		QVERIFY2(mLufs > -22.5f && mLufs < -18.0f,
			qPrintable(QStringLiteral("Expected ~ -20 LUFS, got %1").arg(mLufs)));

		// 2. StereoUtility mono-compatible allpass widener preserves mono sum (L+R)/2
		StereoUtilityDsp util;
		StereoUtilityDsp::Params up;
		up.widenerPercent = 100.0f;
		std::vector<SampleFrame> wbuf(2048);
		std::vector<float> orig(2048);
		for (int i = 0; i < 2048; ++i)
		{
			const float s = 0.5f * std::sin(2.0f * std::numbers::pi_v<float> * 600.0f * i / static_cast<float>(sr));
			orig[static_cast<size_t>(i)] = s;
			wbuf[static_cast<size_t>(i)] = SampleFrame{s, s};
		}
		util.processBlock(wbuf.data(), 2048, sr, up);

		double maxMonoErr = 0.0;
		double maxSide = 0.0;
		for (int i = 512; i < 2048; ++i)
		{
			const double mid = 0.5 * (wbuf[static_cast<size_t>(i)][0] + wbuf[static_cast<size_t>(i)][1]);
			const double side = 0.5 * (wbuf[static_cast<size_t>(i)][0] - wbuf[static_cast<size_t>(i)][1]);
			maxMonoErr = std::max(maxMonoErr, std::abs(mid - orig[static_cast<size_t>(i)]));
			maxSide = std::max(maxSide, std::abs(side));
		}
		QVERIFY2(maxMonoErr < 1e-4, qPrintable(QStringLiteral("Widener altered mono sum by %1").arg(maxMonoErr)));
		QVERIFY2(maxSide > 0.1, qPrintable(QStringLiteral("Widener produced insufficient side (%1)").arg(maxSide)));
	}

	void tunerPitchDetectionReferenceAndMute()
	{
		constexpr double sr = 48000.0;
		constexpr int frames = 4096;

		auto makeTone = [&](float hz, float amp = 0.5f) {
			std::vector<SampleFrame> b(frames);
			for (int i = 0; i < frames; ++i)
			{
				const float s = amp * std::sin(2.0f * std::numbers::pi_v<float> * hz * i / static_cast<float>(sr));
				b[static_cast<size_t>(i)] = SampleFrame{s, s};
			}
			return b;
		};

		StereoTunerDsp tuner;
		StereoTunerDsp::Params p;
		p.referenceA4Hz = 440.0f;
		p.gateDb = -45.0f;
		p.muteOutput = false;

		// 1. A4 = 440 Hz -> MIDI 69, within +-2 cents, pass-through audio untouched
		auto a4 = makeTone(440.0f);
		const float origSample = a4[100][0];
		tuner.processBlock(a4.data(), frames, sr, p);
		QVERIFY(tuner.hasValidPitch());
		QCOMPARE(tuner.detectedMidiNote(), 69);
		QVERIFY2(std::abs(tuner.centsOffset()) < 2.0f, qPrintable(QStringLiteral("A4 cents=%1").arg(tuner.centsOffset())));
		QVERIFY(std::abs(a4[100][0] - origSample) < 1e-6f);

		// 2. Low Guitar E2 = 82.407 Hz -> MIDI 40, within +-3 cents
		tuner.reset();
		auto e2 = makeTone(82.407f);
		tuner.processBlock(e2.data(), frames, sr, p);
		QVERIFY(tuner.hasValidPitch());
		QCOMPARE(tuner.detectedMidiNote(), 40);
		QVERIFY2(std::abs(tuner.centsOffset()) < 3.0f, qPrintable(QStringLiteral("E2 cents=%1").arg(tuner.centsOffset())));

		// 3. A4 = 432 Hz reference calibration + silent mute mode
		tuner.reset();
		p.referenceA4Hz = 432.0f;
		p.muteOutput = true;
		auto a432 = makeTone(432.0f);
		tuner.processBlock(a432.data(), frames, sr, p);
		QVERIFY(tuner.hasValidPitch());
		QCOMPARE(tuner.detectedMidiNote(), 69);
		QVERIFY2(std::abs(tuner.centsOffset()) < 2.0f, qPrintable(QStringLiteral("A432 cents=%1").arg(tuner.centsOffset())));
		QCOMPARE(a432[500][0], 0.0f);
		QCOMPARE(a432[500][1], 0.0f);
	}

	void tunerSilentMuteNeverAutoQuitsAndNoiseGateAuxSidechain()
	{
		// Explicitly enable Effect auto-quit so this test catches any ContinueIfNotQuiet regression
		const QString prevAutoQuit = ConfigManager::inst()->value("ui", "disableautoquit", "1");
		ConfigManager::inst()->setValue("ui", "disableautoquit", "0");

		// 1. TunerEffect with muteOutput=true must NOT auto-quit even after >1s of zeroed output
		std::unique_ptr<Effect> tuner(Effect::instantiate("tuner", nullptr, nullptr));
		QVERIFY(tuner != nullptr);
		QVERIFY(tuner->autoQuitEnabled());
		tuner->autoQuitModel()->setValue(100.0f); // Fast 100 ms auto-quit window so any bug triggers immediately

		// Enable mute_out via XML settings restore (same path as saved project/UI)
		QDomDocument doc;
		QDomElement elem = doc.createElement("tunercontrols");
		elem.setAttribute("ref_a4", "440");
		elem.setAttribute("gate_db", "-45");
		elem.setAttribute("mute_out", "1");
		tuner->controls()->restoreState(elem);

		constexpr f_cnt_t fpp = 256;
		AudioBuffer ab(fpp, 2);
		ab.allocateInterleavedBuffer();
		const double sr = static_cast<double>(Engine::audioEngine()->outputSampleRate());

		// Run 200 blocks (~1.06s @ 48 kHz >> 100 ms auto-quit) of 440 Hz tone
		int phaseIdx = 0;
		bool stillRunning = false;
		for (int b = 0; b < 200; ++b)
		{
			auto frames = ab.interleavedBuffer().asSampleFrames();
			for (f_cnt_t i = 0; i < fpp; ++i, ++phaseIdx)
			{
				const float s = 0.5f * std::sin(2.0f * std::numbers::pi_v<float> * 440.0f * phaseIdx / static_cast<float>(sr));
				frames[i] = SampleFrame{s, s};
			}
			toPlanar(ab.interleavedBuffer(), ab.groupBuffers(0));
			ab.updateAllSilenceFlags();
			stillRunning = tuner->processAudioBuffer(ab);
		}
		QVERIFY2(tuner->isAwake() && stillRunning, "TunerEffect erroneously auto-quit during silent tuning mute mode!");
		QCOMPARE(ab.interleavedBuffer().asSampleFrames()[10][0], 0.0f);

		// 2. NoiseGateEffect with external Aux 3/4 sidechain stays awake across long closed periods without RT resize
		std::unique_ptr<Effect> gate(Effect::instantiate("noisegate", nullptr, nullptr));
		QVERIFY(gate != nullptr);
		QVERIFY(gate->autoQuitEnabled());
		gate->autoQuitModel()->setValue(100.0f);

		QDomElement gateElem = doc.createElement("noisegatecontrols");
		gateElem.setAttribute("threshold", "-20");
		gateElem.setAttribute("floor", "-80");
		gateElem.setAttribute("ext_sidechain", "1");
		gate->controls()->restoreState(gateElem);

		AudioBuffer scAb(fpp, 4, 2, std::pmr::get_default_resource(), [](group_cnt_t, AudioBuffer::ChannelGroup&) -> ch_cnt_t { return 2; });
		scAb.allocateInterleavedBuffer();
		bool gateRunning = false;
		for (int b = 0; b < 200; ++b)
		{
			auto frames = scAb.interleavedBuffer().asSampleFrames();
			auto scGrp = scAb.groupBuffers(1);
			for (f_cnt_t i = 0; i < fpp; ++i)
			{
				frames[i] = SampleFrame{0.4f, 0.4f};
				scGrp.buffer(0)[i] = 0.0f;
				scGrp.buffer(1)[i] = 0.0f;
			}
			toPlanar(scAb.interleavedBuffer(), scAb.groupBuffers(0));
			scAb.updateAllSilenceFlags();
			gateRunning = gate->processAudioBuffer(scAb);
		}
		ConfigManager::inst()->setValue("ui", "disableautoquit", prevAutoQuit);
		QVERIFY2(gate->isAwake() && gateRunning, "NoiseGateEffect erroneously auto-quit while closed under Aux 3/4 external sidechain!");
	}

	void deEsserSplitBandSuppressionTransparencyAndListen()
	{
		// 1. Plugin instantiation & zero latency
		std::unique_ptr<Effect> fx(Effect::instantiate("deesser", nullptr, nullptr));
		QVERIFY(fx != nullptr);
		QVERIFY(fx->isOkay());
		QCOMPARE(fx->latencySamples(), f_cnt_t{0});

		constexpr double sr = 48000.0;
		constexpr int frames = 4096;
		StereoDeEsserDsp deesser;
		StereoDeEsserDsp::Params p;
		p.frequencyHz = 7000.0f;
		p.bandwidthQ = 2.5f;
		p.thresholdDb = -24.0f;
		p.maxRangeDb = 16.0f;
		p.releaseMs = 40.0f;
		p.mode = DeEsserMode::SplitBand;
		p.listen = false;

		// 2. Bit-transparent when sibilance is below threshold (low vocal fundamental at 250 Hz)
		std::vector<SampleFrame> lowVocal(frames);
		std::vector<SampleFrame> origLow(frames);
		for (int i = 0; i < frames; ++i)
		{
			const float s = 0.5f * std::sin(2.0f * std::numbers::pi_v<float> * 250.0f * i / static_cast<float>(sr));
			lowVocal[static_cast<size_t>(i)] = SampleFrame{s, s};
			origLow[static_cast<size_t>(i)] = SampleFrame{s, s};
		}
		deesser.processBlock(lowVocal.data(), frames, sr, p);
		float maxLowErr = 0.0f;
		for (int i = 512; i < frames; ++i)
		{
			maxLowErr = std::max(maxLowErr, std::abs(lowVocal[static_cast<size_t>(i)][0] - origLow[static_cast<size_t>(i)][0]));
		}
		QVERIFY2(maxLowErr < 1e-4f, qPrintable(QStringLiteral("DeEsser altered low vocal fundamental by %1").arg(maxLowErr)));

		// 3. Split-Band heavily attenuates 7 kHz sibilant burst (> 8 dB) while preserving 250 Hz fundamental (< 0.5 dB change)
		deesser.reset();
		std::vector<SampleFrame> mixBuf(frames);
		for (int i = 0; i < frames; ++i)
		{
			const float low = 0.35f * std::sin(2.0f * std::numbers::pi_v<float> * 250.0f * i / static_cast<float>(sr));
			const float sib = 0.50f * std::sin(2.0f * std::numbers::pi_v<float> * 7000.0f * i / static_cast<float>(sr));
			mixBuf[static_cast<size_t>(i)] = SampleFrame{low + sib, low + sib};
		}
		deesser.processBlock(mixBuf.data(), frames, sr, p);
		QVERIFY2(deesser.gainReductionDb() > 8.0f,
			qPrintable(QStringLiteral("Expected > 8 dB sibilance GR, got %1 dB").arg(deesser.gainReductionDb())));

		// Measure 250 Hz and 7000 Hz amplitudes via Goertzel/DFT projection over steady-state tail
		auto measureToneAmp = [&](float hz) -> double {
			double re = 0.0, im = 0.0;
			const int start = 1024;
			const int count = frames - start;
			for (int i = start; i < frames; ++i)
			{
				const double ang = 2.0 * std::numbers::pi * static_cast<double>(hz) * i / sr;
				const double s = mixBuf[static_cast<size_t>(i)][0];
				re += s * std::cos(ang);
				im += s * std::sin(ang);
			}
			return 2.0 * std::hypot(re, im) / static_cast<double>(count);
		};
		const double out250 = measureToneAmp(250.0f);
		const double out7k = measureToneAmp(7000.0f);
		QVERIFY2(std::abs(out250 - 0.35) < 0.03,
			qPrintable(QStringLiteral("Split-Band damaged 250 Hz fundamental: got %1 vs 0.35").arg(out250)));
		QVERIFY2(out7k < 0.20,
			qPrintable(QStringLiteral("Split-Band failed to tame 7 kHz sibilance: got %1 vs 0.50").arg(out7k)));

		// 4. Listen mode solos the sibilance band (passes 7 kHz, strongly rejects 250 Hz)
		deesser.reset();
		p.listen = true;
		for (int i = 0; i < frames; ++i)
		{
			const float low = 0.35f * std::sin(2.0f * std::numbers::pi_v<float> * 250.0f * i / static_cast<float>(sr));
			const float sib = 0.50f * std::sin(2.0f * std::numbers::pi_v<float> * 7000.0f * i / static_cast<float>(sr));
			mixBuf[static_cast<size_t>(i)] = SampleFrame{low + sib, low + sib};
		}
		deesser.processBlock(mixBuf.data(), frames, sr, p);
		const double listen250 = measureToneAmp(250.0f);
		const double listen7k = measureToneAmp(7000.0f);
		QVERIFY2(listen7k > 0.40 && listen250 < 0.03,
			qPrintable(QStringLiteral("Listen mode isolation failed: 7k=%1, 250=%2").arg(listen7k).arg(listen250)));
	}

	void vocoderBandsFormantFreezeSidechainAndInternalCarrier()
	{
		// 1. Instantiate plugin & verify zero latency + XML persistence
		std::unique_ptr<Effect> fx(Effect::instantiate("vocoder", nullptr, nullptr));
		QVERIFY(fx != nullptr);
		QVERIFY(fx->isOkay());
		QCOMPARE(fx->latencySamples(), f_cnt_t{0});

		QDomDocument doc("vocoder-test");
		QDomElement effectParent = doc.createElement("effect");
		QDomElement el = fx->controls()->saveState(doc, effectParent);
		QCOMPARE(el.tagName(), QStringLiteral("vocodercontrols"));
		QVERIFY(el.hasAttribute("formant"));
		QVERIFY(el.hasAttribute("band_eq_0"));
		QVERIFY(el.hasAttribute("band_eq_31"));
		fx->controls()->restoreState(el);

		constexpr double sr = 48000.0;
		constexpr int frames = 8192;

		auto measureToneAmp = [&](const std::vector<SampleFrame>& buf, float hz) -> double {
			double re = 0.0, im = 0.0;
			const int start = 2048;
			const int count = frames - start;
			for (int i = start; i < frames; ++i)
			{
				const double ang = 2.0 * std::numbers::pi * static_cast<double>(hz) * i / sr;
				const double s = buf[static_cast<size_t>(i)][0];
				re += s * std::cos(ang);
				im += s * std::sin(ang);
			}
			return 2.0 * std::hypot(re, im) / static_cast<double>(count);
		};

		// 2. Spectral Envelope Transfer: 500 Hz modulator passes 500 Hz carrier & rejects 4000 Hz carrier
		VocoderDsp voc;
		VocoderDsp::Params p;
		p.numBands = 16;
		p.routingMode = VocoderRoutingMode::SidechainToTrack;
		p.formantShiftSemitones = 0.0f;
		p.bandwidthQ = 2.0f;
		p.attackMs = 4.0f;
		p.releaseMs = 40.0f;
		p.sibilanceAmount = 0.0f;
		p.stereoSpread = 0.0f;
		p.mix = 1.0f;

		std::vector<SampleFrame> carrier(frames);
		std::vector<SampleFrame> mod500(frames);
		for (int i = 0; i < frames; ++i)
		{
			const float c = 0.45f * std::sin(2.0f * std::numbers::pi_v<float> * 500.0f * i / static_cast<float>(sr))
				+ 0.45f * std::sin(2.0f * std::numbers::pi_v<float> * 4000.0f * i / static_cast<float>(sr));
			const float m = 0.55f * std::sin(2.0f * std::numbers::pi_v<float> * 500.0f * i / static_cast<float>(sr));
			carrier[static_cast<size_t>(i)] = SampleFrame{c, c};
			mod500[static_cast<size_t>(i)] = SampleFrame{m, m};
		}
		voc.processBlock(carrier.data(), mod500.data(), frames, sr, p);
		const double amp500 = measureToneAmp(carrier, 500.0f);
		const double amp4k = measureToneAmp(carrier, 4000.0f);
		QVERIFY2(amp500 > 0.10 && amp4k < amp500 * 0.25,
			qPrintable(QStringLiteral("Spectral transfer failed: 500Hz=%1, 4kHz=%2").arg(amp500).arg(amp4k)));

		// 3. Formant Shift (+12 st): 500 Hz modulator excites 1000 Hz carrier band strongly
		voc.reset();
		p.formantShiftSemitones = 12.0f;
		for (int i = 0; i < frames; ++i)
		{
			const float c = 0.45f * std::sin(2.0f * std::numbers::pi_v<float> * 500.0f * i / static_cast<float>(sr))
				+ 0.45f * std::sin(2.0f * std::numbers::pi_v<float> * 1000.0f * i / static_cast<float>(sr));
			carrier[static_cast<size_t>(i)] = SampleFrame{c, c};
		}
		voc.processBlock(carrier.data(), mod500.data(), frames, sr, p);
		const double shifted500 = measureToneAmp(carrier, 500.0f);
		const double shifted1k = measureToneAmp(carrier, 1000.0f);
		QVERIFY2(shifted1k > shifted500 * 2.0,
			qPrintable(QStringLiteral("Formant shift +12 failed: 1kHz=%1 vs 500Hz=%2").arg(shifted1k).arg(shifted500)));

		// 4. Spectral Freeze holds spectrum when modulator drops to complete silence
		voc.reset();
		p.formantShiftSemitones = 0.0f;
		for (int i = 0; i < 4096; ++i)
		{
			const float c = 0.45f * std::sin(2.0f * std::numbers::pi_v<float> * 500.0f * i / static_cast<float>(sr));
			carrier[static_cast<size_t>(i)] = SampleFrame{c, c};
		}
		voc.processBlock(carrier.data(), mod500.data(), 4096, sr, p);
		p.freeze = true;
		std::vector<SampleFrame> silence(2048, SampleFrame{0.0f, 0.0f});
		std::vector<SampleFrame> carFreeze(2048);
		for (int i = 0; i < 2048; ++i)
		{
			const float c = 0.45f * std::sin(2.0f * std::numbers::pi_v<float> * 500.0f * i / static_cast<float>(sr));
			carFreeze[static_cast<size_t>(i)] = SampleFrame{c, c};
		}
		voc.processBlock(carFreeze.data(), silence.data(), 2048, sr, p);
		float freezePeak = 0.0f;
		for (const auto& f : carFreeze) { freezePeak = std::max(freezePeak, std::abs(f[0])); }
		QVERIFY2(freezePeak > 0.08f, qPrintable(QStringLiteral("Freeze did not hold output: peak=%1").arg(freezePeak)));

		// 5. Internal Carrier + YIN Pitch Tracking (220 Hz vocal input)
		voc.reset();
		p.freeze = false;
		p.routingMode = VocoderRoutingMode::InternalCarrier;
		p.pitchMode = VocoderPitchMode::AutoTrack;
		p.carrierWave = VocoderCarrierWave::SuperSaw;
		p.stereoSpread = 0.6f;
		p.sibilanceAmount = 0.3f;
		std::vector<SampleFrame> vocalBuf(frames);
		for (int i = 0; i < frames; ++i)
		{
			const float v = 0.6f * std::sin(2.0f * std::numbers::pi_v<float> * 220.0f * i / static_cast<float>(sr));
			vocalBuf[static_cast<size_t>(i)] = SampleFrame{v, v};
		}
		voc.processBlock(vocalBuf.data(), nullptr, frames, sr, p);
		float intPeak = 0.0f;
		for (const auto& f : vocalBuf)
		{
			QVERIFY(std::isfinite(f[0]) && std::isfinite(f[1]));
			intPeak = std::max(intPeak, std::max(std::abs(f[0]), std::abs(f[1])));
		}
		QVERIFY2(intPeak > 0.03f, qPrintable(QStringLiteral("InternalCarrier produced silent output: peak=%1").arg(intPeak)));
		QVERIFY2(voc.detectedPitchHz() > 190.0f && voc.detectedPitchHz() < 250.0f,
			qPrintable(QStringLiteral("Expected YIN pitch ~220 Hz, got %1 Hz").arg(voc.detectedPitchHz())));

		// 6. End-to-end 2-group AudioBuffer Aux 3/4 sidechain processing via Effect plugin
		el.setAttribute("routing_mode", "1");
		el.setAttribute("sibilance", "0");
		fx->controls()->restoreState(el);

		AudioBuffer ab(512, 4, 2, std::pmr::get_default_resource(), [](group_cnt_t, AudioBuffer::ChannelGroup&) -> ch_cnt_t { return 2; });
		ab.allocateInterleavedBuffer();
		float scPeak = 0.0f;
		for (int blk = 0; blk < 4; ++blk)
		{
			auto mainInterleaved = ab.interleavedBuffer().asSampleFrames();
			auto scGrp = ab.groupBuffers(1);
			for (f_cnt_t f = 0; f < 512; ++f)
			{
				const float phase = 2.0f * std::numbers::pi_v<float> * 500.0f * static_cast<float>(blk * 512 + f) / static_cast<float>(sr);
				const float c = 0.5f * std::sin(phase);
				const float m = 0.55f * std::sin(phase);
				mainInterleaved[f] = SampleFrame{c, c};
				scGrp.buffer(0)[f] = m;
				scGrp.buffer(1)[f] = m;
			}
			toPlanar(ab.interleavedBuffer(), ab.groupBuffers(0));
			ab.updateAllSilenceFlags();
			fx->processAudioBuffer(ab);

			const auto mainOut = ab.groupBuffers(0);
			for (f_cnt_t f = 0; f < 512; ++f)
			{
				const float l = mainOut.buffer(0)[f];
				const float r = mainOut.buffer(1)[f];
				QVERIFY(std::isfinite(l) && std::isfinite(r));
				if (blk == 3)
				{
					scPeak = std::max(scPeak, std::max(std::abs(l), std::abs(r)));
				}
			}
		}
		QVERIFY2(scPeak > 0.05f, qPrintable(QStringLiteral("Aux 3/4 Effect sidechain produced near-silent output: %1").arg(scPeak)));

		// 7. Stability sweep over 8/16/24/32 bands with painted EQ extremes & drive
		std::array<float, VocoderDsp::kMaxBands> extEq{};
		for (int b = 0; b < VocoderDsp::kMaxBands; ++b) { extEq[static_cast<size_t>(b)] = (b & 1) ? 12.0f : -24.0f; }
		p.bandEqDb = extEq.data();
		p.driveDb = 18.0f;
		p.stereoSpread = 1.0f;
		for (int nb : {8, 16, 24, 32})
		{
			voc.reset();
			p.numBands = nb;
			p.routingMode = VocoderRoutingMode::SidechainToTrack;
			std::vector<SampleFrame> testCar(512, SampleFrame{0.7f, -0.7f});
			std::vector<SampleFrame> testMod(512, SampleFrame{0.5f, 0.5f});
			voc.processBlock(testCar.data(), testMod.data(), 512, sr, p);
			for (const auto& f : testCar)
			{
				QVERIFY(std::isfinite(f[0]) && std::isfinite(f[1]));
			}
		}

		// 8. Alternating-polarity crossover flatness & quiet -20 dBFS speech AGC lift
		voc.reset();
		VocoderDsp::Params flatP;
		flatP.numBands = 16;
		flatP.routingMode = VocoderRoutingMode::SidechainToTrack;
		flatP.bandwidthQ = 1.0f;
		flatP.attackMs = 4.0f;
		flatP.releaseMs = 35.0f;
		flatP.sibilanceAmount = 0.0f;
		flatP.stereoSpread = 0.0f;
		flatP.mix = 1.0f;
		// Prime band centers then compare band-6 center against geometric midpoint between band 6 and band 7
		std::vector<SampleFrame> dummy(64, SampleFrame{0.0f, 0.0f});
		voc.processBlock(dummy.data(), dummy.data(), 64, sr, flatP);
		const float centerHz = voc.bandCenterHz(6);
		const float midHz = std::sqrt(centerHz * voc.bandCenterHz(7));
		std::vector<SampleFrame> midCar(frames);
		std::vector<SampleFrame> quietMod(frames);
		for (int i = 0; i < frames; ++i)
		{
			const float c = 0.45f * std::sin(2.0f * std::numbers::pi_v<float> * centerHz * i / static_cast<float>(sr));
			const float m = 0.10f * std::sin(2.0f * std::numbers::pi_v<float> * centerHz * i / static_cast<float>(sr));
			midCar[static_cast<size_t>(i)] = SampleFrame{c, c};
			quietMod[static_cast<size_t>(i)] = SampleFrame{m, m};
		}
		voc.processBlock(midCar.data(), quietMod.data(), frames, sr, flatP);
		const double centerAmp = measureToneAmp(midCar, centerHz);

		voc.reset();
		for (int i = 0; i < frames; ++i)
		{
			const float c = 0.45f * std::sin(2.0f * std::numbers::pi_v<float> * midHz * i / static_cast<float>(sr));
			// Quiet -20 dBFS (0.10 peak) speech-level modulator at the exact crossover midpoint
			const float m = 0.10f * std::sin(2.0f * std::numbers::pi_v<float> * midHz * i / static_cast<float>(sr));
			midCar[static_cast<size_t>(i)] = SampleFrame{c, c};
			quietMod[static_cast<size_t>(i)] = SampleFrame{m, m};
		}
		voc.processBlock(midCar.data(), quietMod.data(), frames, sr, flatP);
		const double crossAmp = measureToneAmp(midCar, midHz);
		QVERIFY2(crossAmp > 0.14 && crossAmp > centerAmp * 0.55,
			qPrintable(QStringLiteral("Comb notch or weak AGC at crossover %1 Hz: cross=%2, center(%3 Hz)=%4")
				.arg(midHz).arg(crossAmp).arg(centerHz).arg(centerAmp)));

		// 9. 5-voice Jazz Chords (Maj9 & Min9) in InternalCarrier ChordPad + SuperSaw mode
		for (VocoderChordType ct : {VocoderChordType::Maj9, VocoderChordType::Min9})
		{
			voc.reset();
			VocoderDsp::Params jp;
			jp.numBands = 32;
			jp.routingMode = VocoderRoutingMode::InternalCarrier;
			jp.pitchMode = VocoderPitchMode::AutoTrack;
			jp.carrierWave = VocoderCarrierWave::ChordPad;
			jp.chordType = ct;
			jp.carrierDetune = 0.38f;
			jp.stereoSpread = 0.8f;
			jp.sibilanceAmount = 0.45f;
			jp.mix = 1.0f;

			std::vector<SampleFrame> jBuf(4096);
			for (int i = 0; i < 4096; ++i)
			{
				const float v = 0.55f * std::sin(2.0f * std::numbers::pi_v<float> * 261.63f * i / static_cast<float>(sr));
				jBuf[static_cast<size_t>(i)] = SampleFrame{v, v};
			}
			voc.processBlock(jBuf.data(), nullptr, 4096, sr, jp);
			float jPeak = 0.0f;
			for (const auto& f : jBuf)
			{
				QVERIFY(std::isfinite(f[0]) && std::isfinite(f[1]));
				jPeak = std::max(jPeak, std::max(std::abs(f[0]), std::abs(f[1])));
			}
			QVERIFY2(jPeak > 0.04f, qPrintable(QStringLiteral("Jazz chord %1 silent: peak=%2").arg(static_cast<int>(ct)).arg(jPeak)));
		}
	}

	void stereoStageMultibandStereoizersAndStagePanner()
	{
		constexpr double sr = 48000.0;

		// 1. 4-Band Phase-Coherent LR4 Crossover Flatness (< 0.05 dB ripple across all crossovers!)
		{
			constexpr int frames = 16384;
			const std::array<float, 7> testFreqs = {50.0f, 140.0f, 500.0f, 1200.0f, 3000.0f, 6000.0f, 12000.0f};
			for (float hz : testFreqs)
			{
				StereoStageDsp dsp;
				StereoStageDsp::Params p; // Default: all bands 100%, stereoizer Off, Stage (0, 0)
				std::vector<SampleFrame> buf(frames);
				for (int i = 0; i < frames; ++i)
				{
					const float s = 0.5f * std::sin(2.0f * std::numbers::pi_v<float> * hz * i / static_cast<float>(sr));
					buf[static_cast<size_t>(i)] = SampleFrame{s, s};
				}
				dsp.processBlock(buf.data(), frames, sr, p);

				// Measure steady-state RMS over second half
				double sumSq = 0.0;
				constexpr int start = frames / 2;
				for (int i = start; i < frames; ++i)
				{
					sumSq += static_cast<double>(buf[static_cast<size_t>(i)][0]) * buf[static_cast<size_t>(i)][0];
				}
				const double rmsOut = std::sqrt(sumSq / static_cast<double>(frames - start));
				const double rmsIn = 0.5 / std::numbers::sqrt2;
				const double diffDb = 20.0 * std::log10(std::max(rmsOut, 1e-12) / rmsIn);
				QVERIFY2(std::abs(diffDb) < 0.05,
					qPrintable(QStringLiteral("LR4 flatness error at %1 Hz: %2 dB").arg(hz).arg(diffDb)));
			}
		}

		// 2. Per-Band Mono-Sub & Band Solo Isolation
		{
			constexpr int frames = 12000;
			StereoStageDsp dsp;
			StereoStageDsp::Params p;
			p.xover1Hz = 140.0f;
			p.xover2Hz = 1200.0f;
			p.xover3Hz = 6000.0f;
			p.bandWidth = {0.0f, 100.0f, 100.0f, 100.0f}; // Mono Sub

			// Out-of-phase 60 Hz (Sub) -> should collapse to near silence
			std::vector<SampleFrame> subBuf(frames);
			for (int i = 0; i < frames; ++i)
			{
				const float s = 0.5f * std::sin(2.0f * std::numbers::pi_v<float> * 60.0f * i / static_cast<float>(sr));
				subBuf[static_cast<size_t>(i)] = SampleFrame{s, -s};
			}
			dsp.processBlock(subBuf.data(), frames, sr, p);
			double subSideSq = 0.0;
			for (int i = frames / 2; i < frames; ++i)
			{
				const double side = 0.5 * (subBuf[static_cast<size_t>(i)][0] - subBuf[static_cast<size_t>(i)][1]);
				subSideSq += side * side;
			}
			const double subSideRms = std::sqrt(subSideSq / static_cast<double>(frames / 2));
			QVERIFY2(subSideRms < 0.02, qPrintable(QStringLiteral("Mono-Sub leaked 60 Hz side: %1").arg(subSideRms)));

			// Out-of-phase 3000 Hz (High-Mid) -> must remain full stereo!
			dsp.reset();
			std::vector<SampleFrame> hiBuf(frames);
			for (int i = 0; i < frames; ++i)
			{
				const float s = 0.5f * std::sin(2.0f * std::numbers::pi_v<float> * 3000.0f * i / static_cast<float>(sr));
				hiBuf[static_cast<size_t>(i)] = SampleFrame{s, -s};
			}
			dsp.processBlock(hiBuf.data(), frames, sr, p);
			double hiSideSq = 0.0;
			for (int i = frames / 2; i < frames; ++i)
			{
				const double side = 0.5 * (hiBuf[static_cast<size_t>(i)][0] - hiBuf[static_cast<size_t>(i)][1]);
				hiSideSq += side * side;
			}
			const double hiSideRms = std::sqrt(hiSideSq / static_cast<double>(frames / 2));
			QVERIFY2(hiSideRms > 0.30, qPrintable(QStringLiteral("High-Mid side lost: %1").arg(hiSideRms)));

			// Band Solo on Sub (band 0) attenuates 3000 Hz by > 30 dB
			dsp.reset();
			p.bandWidth = {100.0f, 100.0f, 100.0f, 100.0f};
			p.bandSolo = {true, false, false, false};
			for (int i = 0; i < frames; ++i)
			{
				const float s = 0.5f * std::sin(2.0f * std::numbers::pi_v<float> * 3000.0f * i / static_cast<float>(sr));
				hiBuf[static_cast<size_t>(i)] = SampleFrame{s, s};
			}
			dsp.processBlock(hiBuf.data(), frames, sr, p);
			double soloLeak = 0.0;
			for (int i = frames / 2; i < frames; ++i)
			{
				soloLeak = std::max(soloLeak, static_cast<double>(std::abs(hiBuf[static_cast<size_t>(i)][0])));
			}
			QVERIFY2(soloLeak < 0.01, qPrintable(QStringLiteral("Sub Solo leaked 3000 Hz: %1").arg(soloLeak)));
		}

		// 3. Spectral Stereoizer: 100% Mono-Compatible Widening
		{
			constexpr int frames = 8192;
			StereoStageDsp refDsp;
			StereoStageDsp specDsp;
			StereoStageDsp::Params refP;
			StereoStageDsp::Params specP;
			specP.stereoizerMode = StereoizerMode::Spectral;
			specP.stereoizerAmount = 100.0f;
			specP.stereoizerTone = 60.0f;

			std::vector<SampleFrame> refBuf(frames);
			std::vector<SampleFrame> specBuf(frames);
			for (int i = 0; i < frames; ++i)
			{
				const float t = static_cast<float>(i) / static_cast<float>(sr);
				const float s = 0.25f * std::sin(2.0f * std::numbers::pi_v<float> * 440.0f * t)
					+ 0.20f * std::sin(2.0f * std::numbers::pi_v<float> * 1320.0f * t)
					+ 0.15f * std::sin(2.0f * std::numbers::pi_v<float> * 3500.0f * t);
				refBuf[static_cast<size_t>(i)] = SampleFrame{s, s};
				specBuf[static_cast<size_t>(i)] = SampleFrame{s, s};
			}
			refDsp.processBlock(refBuf.data(), frames, sr, refP);
			specDsp.processBlock(specBuf.data(), frames, sr, specP);

			double maxMonoDiff = 0.0;
			double sideSq = 0.0;
			double midSq = 0.0;
			for (int i = 2048; i < frames; ++i)
			{
				const double refMid = 0.5 * (refBuf[static_cast<size_t>(i)][0] + refBuf[static_cast<size_t>(i)][1]);
				const double specMid = 0.5 * (specBuf[static_cast<size_t>(i)][0] + specBuf[static_cast<size_t>(i)][1]);
				const double specSide = 0.5 * (specBuf[static_cast<size_t>(i)][0] - specBuf[static_cast<size_t>(i)][1]);
				maxMonoDiff = std::max(maxMonoDiff, std::abs(specMid - refMid));
				midSq += specMid * specMid;
				sideSq += specSide * specSide;
			}
			QVERIFY2(maxMonoDiff < 1e-4, qPrintable(QStringLiteral("Spectral stereoizer altered mono sum by %1").arg(maxMonoDiff)));
			QVERIFY2(std::sqrt(sideSq) > std::sqrt(midSq) * 0.20,
				qPrintable(QStringLiteral("Spectral stereoizer side too weak: side=%1 mid=%2").arg(std::sqrt(sideSq)).arg(std::sqrt(midSq))));
		}

		// 4. Micro-Pitch Stereoizer (H3000 / MicroShift style)
		{
			constexpr int frames = 12000;
			StereoStageDsp dsp;
			StereoStageDsp::Params p;
			p.stereoizerMode = StereoizerMode::MicroPitch;
			p.stereoizerAmount = 75.0f;
			p.stereoizerTone = 60.0f;

			std::vector<SampleFrame> buf(frames);
			for (int i = 0; i < frames; ++i)
			{
				const float s = 0.45f * std::sin(2.0f * std::numbers::pi_v<float> * 550.0f * i / static_cast<float>(sr));
				buf[static_cast<size_t>(i)] = SampleFrame{s, s};
			}
			dsp.processBlock(buf.data(), frames, sr, p);

			double sideSq = 0.0;
			double midSq = 0.0;
			for (int i = 4096; i < frames; ++i)
			{
				QVERIFY(std::isfinite(buf[static_cast<size_t>(i)][0]) && std::isfinite(buf[static_cast<size_t>(i)][1]));
				const double m = 0.5 * (buf[static_cast<size_t>(i)][0] + buf[static_cast<size_t>(i)][1]);
				const double sd = 0.5 * (buf[static_cast<size_t>(i)][0] - buf[static_cast<size_t>(i)][1]);
				midSq += m * m;
				sideSq += sd * sd;
			}
			QVERIFY2(std::sqrt(sideSq) > std::sqrt(midSq) * 0.12,
				qPrintable(QStringLiteral("MicroPitch side too weak: side=%1 mid=%2").arg(std::sqrt(sideSq)).arg(std::sqrt(midSq))));
		}

		// 5. Transient-Safe Sustain Widener: preserves punch during attack, widens sustain tail
		{
			constexpr int frames = 16000;
			StereoStageDsp dsp;
			StereoStageDsp::Params p;
			p.stereoizerMode = StereoizerMode::Sustain;
			p.stereoizerAmount = 100.0f;
			p.stereoizerTone = 85.0f;

			// Quiet silence -> sharp loud percussive burst (samples 4000..4480) -> steady sustain tail (4800..15000)
			std::vector<SampleFrame> buf(frames, SampleFrame{0.0f, 0.0f});
			for (int i = 4000; i < frames; ++i)
			{
				const float env = (i < 4350) ? 0.90f : 0.25f;
				const float s = env * std::sin(2.0f * std::numbers::pi_v<float> * 600.0f * i / static_cast<float>(sr));
				buf[static_cast<size_t>(i)] = SampleFrame{s, s};
			}
			dsp.processBlock(buf.data(), frames, sr, p);
			QVERIFY2(dsp.transientActivity() > 0.25f,
				qPrintable(QStringLiteral("Expected transient detector trigger, got %1").arg(dsp.transientActivity())));

			auto sideToMidRatio = [&](int a, int b) {
				double m2 = 0.0, s2 = 0.0;
				for (int i = a; i < b; ++i)
				{
					const double m = 0.5 * (buf[static_cast<size_t>(i)][0] + buf[static_cast<size_t>(i)][1]);
					const double sd = 0.5 * (buf[static_cast<size_t>(i)][0] - buf[static_cast<size_t>(i)][1]);
					m2 += m * m;
					s2 += sd * sd;
				}
				return std::sqrt(s2 / std::max(m2, 1e-12));
			};
			const double attackRatio = sideToMidRatio(4060, 4340);
			const double sustainRatio = sideToMidRatio(9000, 15000);
			QVERIFY2(sustainRatio > attackRatio * 1.4,
				qPrintable(QStringLiteral("Sustain widener failed to protect attack: attackRatio=%1 sustainRatio=%2")
					.arg(attackRatio).arg(sustainRatio)));
		}

		// 6. 2D Psychoacoustic Stage Panner: ILD + Head-Shadow LPF + Depth Early Reflections
		{
			constexpr int frames = 8192;
			StereoStageDsp dsp;
			StereoStageDsp::Params p;
			p.stageX = 100.0f; // Hard Right -> Left ear gets ITD delay + ILD attenuation + Head-Shadow LPF
			p.stageDepth = 0.0f;

			// Prime smoothing with 8 kHz high-frequency tone
			std::vector<SampleFrame> hiBuf(frames);
			for (int i = 0; i < frames; ++i)
			{
				const float s = 0.5f * std::sin(2.0f * std::numbers::pi_v<float> * 8000.0f * i / static_cast<float>(sr));
				hiBuf[static_cast<size_t>(i)] = SampleFrame{s, s};
			}
			dsp.processBlock(hiBuf.data(), frames, sr, p);
			double hiL = 0.0, hiR = 0.0;
			for (int i = 4096; i < frames; ++i)
			{
				hiL += hiBuf[static_cast<size_t>(i)][0] * hiBuf[static_cast<size_t>(i)][0];
				hiR += hiBuf[static_cast<size_t>(i)][1] * hiBuf[static_cast<size_t>(i)][1];
			}
			const double hiFarRatio = std::sqrt(hiL / std::max(hiR, 1e-12));

			// Compare against 200 Hz low-frequency tone: head shadow must attenuate 8 kHz far ear MORE than 200 Hz!
			dsp.reset();
			std::vector<SampleFrame> loBuf(frames);
			for (int i = 0; i < frames; ++i)
			{
				const float s = 0.5f * std::sin(2.0f * std::numbers::pi_v<float> * 200.0f * i / static_cast<float>(sr));
				loBuf[static_cast<size_t>(i)] = SampleFrame{s, s};
			}
			dsp.processBlock(loBuf.data(), frames, sr, p);
			double loL = 0.0, loR = 0.0;
			for (int i = 4096; i < frames; ++i)
			{
				loL += loBuf[static_cast<size_t>(i)][0] * loBuf[static_cast<size_t>(i)][0];
				loR += loBuf[static_cast<size_t>(i)][1] * loBuf[static_cast<size_t>(i)][1];
			}
			const double loFarRatio = std::sqrt(loL / std::max(loR, 1e-12));
			QVERIFY2(hiFarRatio < loFarRatio * 0.65,
				qPrintable(QStringLiteral("Head-shadow LPF not attenuating far ear highs: hiRatio=%1 loRatio=%2")
					.arg(hiFarRatio).arg(loFarRatio)));

			// Depth early reflections: impulse at sample 2000 should produce reflection tail between 2200..3600
			dsp.reset();
			p.stageX = 0.0f;
			p.stageDepth = 85.0f;
			std::vector<SampleFrame> impBuf(4096, SampleFrame{0.0f, 0.0f});
			impBuf[2000] = SampleFrame{1.0f, 1.0f};
			dsp.processBlock(impBuf.data(), 4096, sr, p);
			double erEnergy = 0.0;
			for (int i = 2200; i < 3600; ++i)
			{
				erEnergy += impBuf[static_cast<size_t>(i)][0] * impBuf[static_cast<size_t>(i)][0]
					+ impBuf[static_cast<size_t>(i)][1] * impBuf[static_cast<size_t>(i)][1];
			}
			QVERIFY2(erEnergy > 1e-3, qPrintable(QStringLiteral("Stage Depth produced no early reflections: %1").arg(erEnergy)));
		}

		// 7. Plugin discovery, instantiation, XML save/restore & vectorscope telemetry
		{
			std::unique_ptr<Effect> fx(Effect::instantiate("stereostage", nullptr, nullptr));
			QVERIFY2(fx != nullptr, "Failed to instantiate stereostage plugin");
			QVERIFY(fx->controls() != nullptr);

			QDomDocument doc;
			QDomElement root = doc.createElement("stereostagecontrols");
			root.setAttribute("stereoizer_mode", "1");
			root.setAttribute("stereoizer_amount", "75");
			root.setAttribute("width0", "0");
			root.setAttribute("width3", "155");
			root.setAttribute("stage_x", "-45");
			root.setAttribute("stage_depth", "40");
			fx->controls()->restoreState(root);

			QDomElement savedParent = doc.createElement("wrapper");
			const QDomElement saved = fx->controls()->saveState(doc, savedParent);
			QCOMPARE(saved.attribute("stereoizer_mode"), QStringLiteral("1"));
			QCOMPARE(saved.attribute("width0"), QStringLiteral("0"));
			QCOMPARE(saved.attribute("width3"), QStringLiteral("155"));
			QCOMPARE(saved.attribute("stage_x"), QStringLiteral("-45"));
			QCOMPARE(saved.attribute("stage_depth"), QStringLiteral("40"));

			AudioBuffer ab(512, 2);
			ab.allocateInterleavedBuffer();
			auto sf = ab.interleavedBuffer().asSampleFrames();
			for (f_cnt_t i = 0; i < 512; ++i)
			{
				const float s = 0.4f * std::sin(2.0f * std::numbers::pi_v<float> * 440.0f * i / static_cast<float>(sr));
				sf[i] = SampleFrame{s, s};
			}
			toPlanar(ab.interleavedBuffer(), ab.groupBuffers(0));
			ab.updateAllSilenceFlags();
			fx->processAudioBuffer(ab);
			auto outSf = ab.interleavedBuffer().asSampleFrames();
			for (f_cnt_t i = 0; i < 512; ++i)
			{
				QVERIFY(std::isfinite(outSf[i][0]) && std::isfinite(outSf[i][1]));
			}
		}
	}

	void liveHardening192kHzVocoderAndStereoStage()
	{
		// 1. Vocoder decimated YIN pitch tracking @ 192 kHz down to 110 Hz (A2)
		{
			constexpr double sr = 192000.0;
			VocoderDsp voc;
			VocoderDsp::Params p{};
			p.routingMode = VocoderRoutingMode::InternalCarrier;
			p.pitchMode = VocoderPitchMode::AutoTrack;
			p.scaleType = 0; // Chromatic
			p.numBands = 16;
			p.mix = 1.0f;

			// Feed 0.25 s of 110 Hz sine @ 192 kHz (48000 samples)
			std::vector<SampleFrame> buf(1024);
			for (int blk = 0; blk < 48; ++blk)
			{
				for (int i = 0; i < 1024; ++i)
				{
					const double t = static_cast<double>(blk * 1024 + i) / sr;
					const float s = 0.5f * std::sin(2.0 * std::numbers::pi * 110.0 * t);
					buf[static_cast<size_t>(i)] = SampleFrame{s, s};
				}
				voc.processBlock(buf.data(), nullptr, 1024, sr, p);
				for (const auto& f : buf) { QVERIFY(std::isfinite(f[0]) && std::isfinite(f[1])); }
			}
			const float trackedHz = voc.detectedPitchHz();
			QVERIFY2(trackedHz >= 102.0f && trackedHz <= 118.0f,
				qPrintable(QStringLiteral("Vocoder 192 kHz YIN failed on 110 Hz: got %1 Hz").arg(trackedHz)));

			// Silent fast-path clears output & decays meters cleanly
			std::fill(buf.begin(), buf.end(), SampleFrame{0.0f, 0.0f});
			for (int blk = 0; blk < 120; ++blk)
			{
				voc.processBlock(buf.data(), nullptr, 1024, sr, p);
			}
			QVERIFY2(voc.modInputPeak() < 1e-4f, "Vocoder silent idle peak did not clear");
		}

		// 2. StereoStage @ 192 kHz: MicroPitch + Stage Depth 24.7 ms ER (~4742 samples > old 4096 buf!)
		{
			constexpr double sr = 192000.0;
			StereoStageDsp dsp;
			StereoStageDsp::Params p{};
			p.stereoizerMode = StereoizerMode::MicroPitch;
			p.stereoizerAmount = 70.0f;
			p.stageX = -75.0f;
			p.stageDepth = 90.0f;

			// Impulse at sample 1000; 24.7 ms ER arrives at ~5742 samples!
			std::vector<SampleFrame> buf(8192, SampleFrame{0.0f, 0.0f});
			buf[1000] = SampleFrame{1.0f, 1.0f};
			dsp.processBlock(buf.data(), static_cast<int>(buf.size()), sr, p);

			double lateErEnergy = 0.0;
			for (size_t i = 5200; i < 6200; ++i)
			{
				QVERIFY(std::isfinite(buf[i][0]) && std::isfinite(buf[i][1]));
				lateErEnergy += static_cast<double>(buf[i][0]) * buf[i][0]
					+ static_cast<double>(buf[i][1]) * buf[i][1];
			}
			QVERIFY2(lateErEnergy > 1e-4,
				qPrintable(QStringLiteral("StereoStage 192 kHz late ER tap missing/wrapped: energy=%1").arg(lateErEnergy)));

			std::array<float, 128> scL{};
			std::array<float, 128> scR{};
			dsp.copyScopeSamples(scL.data(), scR.data(), 128);
			for (int i = 0; i < 128; ++i)
			{
				QVERIFY(std::isfinite(scL[static_cast<size_t>(i)]) && std::isfinite(scR[static_cast<size_t>(i)]));
			}
		}
	}
};

QTEST_GUILESS_MAIN(AudioEffectsTest)
#include "AudioEffectsTest.moc"
