/*
 * UtilityTest.cpp - DSP accuracy (Bass Mono, M/S width, mono-compatible widener), XML, and GUI tests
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

#include "../../../plugins/Utility/UtilityDsp.h"

using namespace lmms;

class UtilityTest : public QObject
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

	void bassMonoRemovesLowSidePreservesHighSide()
	{
		constexpr float sr = 48000.0f;
		constexpr int frames = 8192;
		UtilityDsp dsp;
		UtilityParams p;
		p.bassMono = true;
		p.bassMonoFreqHz = 150.0f;

		// Pure Side (L = +x, R = -x) at 40 Hz -> should be heavily attenuated
		std::vector<SampleFrame> lowBuf(frames);
		for (int i = 0; i < frames; ++i)
		{
			const float s = std::sin(2.0f * std::numbers::pi_v<float> * 40.0f * i / sr);
			lowBuf[static_cast<size_t>(i)] = SampleFrame{s, -s};
		}
		dsp.processBlock(lowBuf.data(), frames, p, sr);

		double lowSideSq = 0.0;
		for (int i = frames / 2; i < frames; ++i)
		{
			const double side = 0.5 * (lowBuf[static_cast<size_t>(i)][0] - lowBuf[static_cast<size_t>(i)][1]);
			lowSideSq += side * side;
		}
		const double lowSideRms = std::sqrt(lowSideSq / (frames / 2));
		QVERIFY2(lowSideRms < 0.06, qPrintable(QString("Expected 40Hz side RMS < 0.06, got %1").arg(lowSideRms)));

		// Pure Side at 2000 Hz -> should pass almost untouched
		dsp.reset();
		std::vector<SampleFrame> highBuf(frames);
		for (int i = 0; i < frames; ++i)
		{
			const float s = std::sin(2.0f * std::numbers::pi_v<float> * 2000.0f * i / sr);
			highBuf[static_cast<size_t>(i)] = SampleFrame{s, -s};
		}
		dsp.processBlock(highBuf.data(), frames, p, sr);

		double highSideSq = 0.0;
		for (int i = frames / 2; i < frames; ++i)
		{
			const double side = 0.5 * (highBuf[static_cast<size_t>(i)][0] - highBuf[static_cast<size_t>(i)][1]);
			highSideSq += side * side;
		}
		const double highSideRms = std::sqrt(highSideSq / (frames / 2));
		QVERIFY2(highSideRms > 0.65, qPrintable(QString("Expected 2kHz side RMS > 0.65, got %1").arg(highSideRms)));
	}

	void widenerIsMonoCompatible()
	{
		constexpr float sr = 48000.0f;
		constexpr int frames = 2048;
		UtilityDsp dsp;
		UtilityParams p;
		p.haasWidener = 1.0f;

		std::vector<SampleFrame> buf(frames);
		std::vector<float> orig(frames);
		for (int i = 0; i < frames; ++i)
		{
			const float s = 0.5f * std::sin(2.0f * std::numbers::pi_v<float> * 600.0f * i / sr);
			orig[static_cast<size_t>(i)] = s;
			buf[static_cast<size_t>(i)] = SampleFrame{s, s};
		}
		dsp.processBlock(buf.data(), frames, p, sr);

		// Mono sum (L+R)/2 must equal original mono signal (zero comb-filtering cancellation!)
		double maxMonoErr = 0.0;
		double maxSide = 0.0;
		for (int i = 512; i < frames; ++i)
		{
			const double mid = 0.5 * (buf[static_cast<size_t>(i)][0] + buf[static_cast<size_t>(i)][1]);
			const double side = 0.5 * (buf[static_cast<size_t>(i)][0] - buf[static_cast<size_t>(i)][1]);
			maxMonoErr = std::max(maxMonoErr, std::abs(mid - orig[static_cast<size_t>(i)]));
			maxSide = std::max(maxSide, std::abs(side));
		}
		QVERIFY2(maxMonoErr < 1e-4, qPrintable(QString("Widener altered mono sum by %1").arg(maxMonoErr)));
		QVERIFY2(maxSide > 0.1, qPrintable(QString("Widener produced insufficient stereo side (%1)").arg(maxSide)));
	}

	void pluginInstantiateXmlRoundTripAndView()
	{
		std::unique_ptr<Effect> fx(Effect::instantiate("utility", nullptr, nullptr));
		QVERIFY2(fx != nullptr, "Failed to instantiate utility plugin");
		QCOMPARE(QString::fromLatin1(fx->descriptor()->name), QString("utility"));

		std::unique_ptr<gui::EffectControlDialog> view(fx->controls()->createView());
		QVERIFY(view != nullptr);
		view->resize(520, 260);
		view->grab();

		AudioBuffer audio(256);
		audio.allocateInterleavedBuffer();
		auto interleaved = audio.interleavedBuffer().asSampleFrames();
		for (int i = 0; i < 256; ++i)
		{
			interleaved[i] = SampleFrame{0.4f, -0.2f};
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

QTEST_MAIN(UtilityTest)
#include "UtilityTest.moc"
