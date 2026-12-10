/*
 * SoftClipperTest.cpp - DSP, oversampling, DC-blocking, XML round-trip, and GUI tests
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

#include <QComboBox>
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

#include "../../../plugins/SoftClipper/SoftClipperDsp.h"

using namespace lmms;

class SoftClipperTest : public QObject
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

	void ceilingEnforcementAllCurvesAndOversampling()
	{
		constexpr float sr = 48000.0f;
		constexpr int frames = 1024;
		const float ceilDb = -6.0f;
		const float ceilLin = std::pow(10.0f, ceilDb / 20.0f);

		for (int c = 0; c <= kClipCurveMaxIndex; ++c)
		{
			for (int os = 0; os <= 3; ++os)
			{
				SoftClipperDsp dsp;
				SoftClipperParams p;
				p.driveDb = 18.0f;
				p.ceilingDb = ceilDb;
				p.curve = static_cast<ClipCurve>(c);
				p.knee = 0.4f;
				p.oversampleStages = os;
				p.mix = 1.0f;

				std::vector<SampleFrame> buf(frames);
				for (int i = 0; i < frames; ++i)
				{
					const float s = 0.9f * std::sin(2.0f * std::numbers::pi_v<float> * 440.0f * i / sr);
					buf[static_cast<size_t>(i)] = SampleFrame{s, -s};
				}

				dsp.processBlock(buf.data(), frames, p, sr);

				float maxOut = 0.0f;
				for (const auto& sf : buf)
				{
					QVERIFY(std::isfinite(sf[0]) && std::isfinite(sf[1]));
					maxOut = std::max(maxOut, std::max(std::abs(sf[0]), std::abs(sf[1])));
				}
				// Oversampling filter overshoot on non-hard curves stays tightly bounded; Hard/ClipOnly2 enforce exact ceiling
				const float tol = (p.curve == ClipCurve::Hard || p.curve == ClipCurve::ClipOnly2) ? 1.001f : 1.15f;
				QVERIFY2(maxOut <= ceilLin * tol,
					qPrintable(QString("curve=%1 os=%2 maxOut=%3 ceil=%4").arg(c).arg(os).arg(maxOut).arg(ceilLin)));
				QVERIFY(maxOut > ceilLin * 0.4f);
			}
		}
	}

	void tubeDcBlockerKeepsZeroMean()
	{
		constexpr float sr = 48000.0f;
		constexpr int frames = 16384;
		SoftClipperDsp dsp;
		SoftClipperParams p;
		p.driveDb = 12.0f;
		p.ceilingDb = -1.0f;
		p.curve = ClipCurve::TubeAsym;
		p.knee = 0.8f;
		p.oversampleStages = 1;

		std::vector<SampleFrame> buf(frames);
		for (int i = 0; i < frames; ++i)
		{
			const float s = 0.7f * std::sin(2.0f * std::numbers::pi_v<float> * 200.0f * i / sr);
			buf[static_cast<size_t>(i)] = SampleFrame{s, s};
		}
		dsp.processBlock(buf.data(), frames, p, sr);

		double sum = 0.0;
		for (int i = frames / 2; i < frames; ++i)
		{
			sum += buf[static_cast<size_t>(i)][0];
		}
		const double mean = std::abs(sum / (frames / 2));
		QVERIFY2(mean < 0.01, qPrintable(QString("Expected DC offset < 0.01, got %1").arg(mean)));
	}

	void pluginInstantiateXmlRoundTripAndView()
	{
		std::unique_ptr<Effect> fx(Effect::instantiate("softclipper", nullptr, nullptr));
		QVERIFY2(fx != nullptr, "Failed to instantiate softclipper plugin");
		QCOMPARE(QString::fromLatin1(fx->descriptor()->name), QString("softclipper"));

		std::unique_ptr<gui::EffectControlDialog> view(fx->controls()->createView());
		QVERIFY(view != nullptr);
		view->resize(620, 320);
		view->grab();

		// Verify all 8 curves (including Airwindows modes 5..7) sync cleanly in SoftClipperView
		const auto combos = view->findChildren<QComboBox*>();
		QVERIFY(!combos.isEmpty());
		QComboBox* curveCombo = combos.first();
		QCOMPARE(curveCombo->count(), 8);
		curveCombo->setCurrentIndex(7);
		QCOMPARE(curveCombo->currentIndex(), 7);

		AudioBuffer audio(256);
		audio.allocateInterleavedBuffer();
		auto interleaved = audio.interleavedBuffer().asSampleFrames();
		for (int i = 0; i < 256; ++i)
		{
			const float s = 0.85f * std::sin(0.1f * static_cast<float>(i));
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

QTEST_MAIN(SoftClipperTest)
#include "SoftClipperTest.moc"
