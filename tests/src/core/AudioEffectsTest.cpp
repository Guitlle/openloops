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
#include "Effect.h"
#include "EffectControls.h"
#include "Engine.h"
#include "PluginFactory.h"
#include "SampleFrame.h"

#include "../../../plugins/AutoFilter/AutoFilterDsp.h"
#include "../../../plugins/ChorusFlanger/ChorusFlangerDsp.h"
#include "../../../plugins/Limiter/LimiterDsp.h"
#include "../../../plugins/StereoUtility/StereoUtilityDsp.h"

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
};

QTEST_GUILESS_MAIN(AudioEffectsTest)
#include "AudioEffectsTest.moc"
