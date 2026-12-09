/*
 * LimiterTest.cpp - Brickwall ceiling, PDC latency reporting, LUFS accuracy, XML, and GUI tests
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
#include "EffectControlDialog.h"
#include "EffectControls.h"
#include "Engine.h"
#include "PluginFactory.h"
#include "SampleFrame.h"

#include "../../../plugins/Limiter/LimiterDsp.h"

using namespace lmms;

class LimiterTest : public QObject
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

	void brickwallEnforcesCeilingAndReportsLookaheadLatency()
	{
		constexpr float sr = 48000.0f;
		constexpr int frames = 8192;
		LimiterDsp dsp;
		dsp.setup(sr);
		QVERIFY2(dsp.lookaheadSamples() >= 100 && dsp.lookaheadSamples() <= 200,
			qPrintable(QString("Unexpected lookahead samples: %1").arg(dsp.lookaheadSamples())));

		LimiterParams p;
		p.gainDb = 16.0f;
		p.ceilingDb = -3.0f;
		p.releaseMs = 80.0f;
		p.truePeak = true;
		p.autoRelease = true;

		const float ceilLin = std::pow(10.0f, p.ceilingDb / 20.0f);
		std::vector<SampleFrame> buf(frames);
		for (int i = 0; i < frames; ++i)
		{
			const float s = 0.8f * std::sin(2.0f * std::numbers::pi_v<float> * 440.0f * i / sr);
			buf[static_cast<size_t>(i)] = SampleFrame{s, s};
		}

		dsp.processBlock(buf.data(), frames, p, sr);

		float maxOut = 0.0f;
		for (const auto& sf : buf)
		{
			QVERIFY(std::isfinite(sf[0]) && std::isfinite(sf[1]));
			maxOut = std::max(maxOut, std::max(std::abs(sf[0]), std::abs(sf[1])));
		}
		QVERIFY2(maxOut <= ceilLin * 1.001f,
			qPrintable(QString("Limiter exceeded ceiling: maxOut=%1 ceil=%2").arg(maxOut).arg(ceilLin)));
		QVERIFY(dsp.gainReductionDb() < -6.0f);
	}

	void lufsMeterCalibratedFor1kHzStereoSine()
	{
		// ITU-R BS.1770-4 reference: 0 dBFS stereo 1 kHz sine -> ~ -0.691 + 10*log10(0.5 + 0.5) ≈ -0.69 LUFS
		// For a -20 dBFS amplitude (peak = 0.1) stereo 1 kHz sine -> ~ -20.69 LUFS (plus tiny shelf gain at 1 kHz ≈ +0.7 dB -> ~ -20.0 LUFS)
		constexpr float sr = 48000.0f;
		constexpr int frames = 48000; // 1.0 s (> 400ms momentary window)
		LimiterDsp dsp;
		dsp.setup(sr);

		LimiterParams p;
		p.gainDb = 0.0f;
		p.ceilingDb = 0.0f;
		p.truePeak = false;

		std::vector<SampleFrame> buf(frames);
		for (int i = 0; i < frames; ++i)
		{
			const float s = 0.1f * std::sin(2.0f * std::numbers::pi_v<float> * 1000.0f * i / sr);
			buf[static_cast<size_t>(i)] = SampleFrame{s, s};
		}
		dsp.processBlock(buf.data(), frames, p, sr);

		const float mLufs = dsp.loudnessMeter().momentaryLufs();
		QVERIFY2(mLufs > -22.5f && mLufs < -18.0f,
			qPrintable(QString("Expected -20 dBFS 1kHz stereo sine near -20 LUFS, got %1").arg(mLufs)));
		QVERIFY(dsp.loudnessMeter().integratedLufs() > -23.0f);
	}

	void pluginInstantiatePdcXmlAndView()
	{
		std::unique_ptr<Effect> fx(Effect::instantiate("limiter", nullptr, nullptr));
		QVERIFY2(fx != nullptr, "Failed to instantiate limiter plugin");
		QCOMPARE(QString::fromLatin1(fx->descriptor()->name), QString("limiter"));
		QVERIFY2(fx->latencySamples() > 0, "Limiter must report lookahead latency to DAG PDC");

		std::unique_ptr<gui::EffectControlDialog> view(fx->controls()->createView());
		QVERIFY(view != nullptr);
		view->resize(640, 320);
		view->grab();

		AudioBuffer audio(256);
		audio.allocateInterleavedBuffer();
		auto interleaved = audio.interleavedBuffer().asSampleFrames();
		for (int i = 0; i < 256; ++i)
		{
			const float s = 0.9f * std::sin(0.1f * static_cast<float>(i));
			interleaved[i] = SampleFrame{s, s};
		}
		toPlanar(audio.interleavedBuffer(), audio.groupBuffers(0));
		audio.updateAllSilenceFlags();
		QVERIFY(fx->processAudioBuffer(audio));

		QDomDocument doc("openloops-test");
		QDomElement root = doc.createElement("fx");
		doc.appendChild(root);
		const QDomElement saved = fx->controls()->saveState(doc, root);
		fx->controls()->restoreState(saved);
		QVERIFY(!doc.toString().isEmpty());
	}
};

QTEST_MAIN(LimiterTest)
#include "LimiterTest.moc"
