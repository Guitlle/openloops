/*
 * ModulationTest.cpp - DSP stability/stereo/modulation verification, XML round-trip, and GUI tests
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

#include "../../../plugins/Modulation/ModulationDsp.h"

using namespace lmms;

class ModulationTest : public QObject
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

	void allFourModesProduceStableStereoOutput()
	{
		constexpr float sr = 48000.0f;
		constexpr int frames = 4096;

		for (int m = 0; m <= 3; ++m)
		{
			ModulationDsp dsp;
			ModulationParams p;
			p.mode = static_cast<ModulationMode>(m);
			p.rateHz = 1.5f;
			p.depth = 0.7f;
			p.feedback = 0.65f;
			p.stereoPhase = 0.5f;
			p.mix = 0.75f;

			std::vector<SampleFrame> buf(frames);
			for (int i = 0; i < frames; ++i)
			{
				const float s = 0.5f * std::sin(2.0f * std::numbers::pi_v<float> * 330.0f * i / sr);
				buf[static_cast<size_t>(i)] = SampleFrame{s, s};
			}

			dsp.processBlock(buf.data(), frames, p, sr);

			double sideEnergy = 0.0;
			float maxAbs = 0.0f;
			for (int i = frames / 2; i < frames; ++i)
			{
				const float l = buf[static_cast<size_t>(i)][0];
				const float r = buf[static_cast<size_t>(i)][1];
				QVERIFY(std::isfinite(l) && std::isfinite(r));
				maxAbs = std::max(maxAbs, std::max(std::abs(l), std::abs(r)));
				const double side = 0.5 * (l - r);
				sideEnergy += side * side;
			}
			QVERIFY2(maxAbs > 0.05f && maxAbs < 4.0f,
				qPrintable(QString("Mode %1 peak out of range: %2").arg(m).arg(maxAbs)));
			QVERIFY2(sideEnergy > 1e-4,
				qPrintable(QString("Mode %1 should generate stereo width from mono input").arg(m)));
		}
	}

	void pluginInstantiateXmlRoundTripAndView()
	{
		std::unique_ptr<Effect> fx(Effect::instantiate("modulation", nullptr, nullptr));
		QVERIFY2(fx != nullptr, "Failed to instantiate modulation plugin");
		QCOMPARE(QString::fromLatin1(fx->descriptor()->name), QString("modulation"));

		std::unique_ptr<gui::EffectControlDialog> view(fx->controls()->createView());
		QVERIFY(view != nullptr);
		view->resize(560, 290);
		view->grab();

		AudioBuffer audio(256);
		audio.allocateInterleavedBuffer();
		auto interleaved = audio.interleavedBuffer().asSampleFrames();
		for (int i = 0; i < 256; ++i)
		{
			const float s = 0.5f * std::sin(0.08f * static_cast<float>(i));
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

QTEST_MAIN(ModulationTest)
#include "ModulationTest.moc"
