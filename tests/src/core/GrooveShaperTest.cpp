/*
 * GrooveShaperTest.cpp - Volume ducking, Half-Time pitch shift, Aux 3/4 trigger, XML, and GUI tests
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

#include "../../../plugins/GrooveShaper/GrooveShaperDsp.h"

using namespace lmms;

class GrooveShaperTest : public QObject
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

	void sidechainPumpDucksBeatStartAndRecovers()
	{
		constexpr float sr = 48000.0f;
		constexpr float bpm = 120.0f; // 1 beat = 0.5s = 24000 samples
		constexpr int frames = 24000;

		GrooveShaperDsp dsp;
		GrooveShaperParams p;
		p.rate = GrooveRate::QuarterBeat;
		p.timeMode = TimeShaperMode::Off;
		p.volumeDepth = 1.0f;
		p.smoothMs = 2.0f;
		p.nodes = volumePresetNodes(VolumePreset::SidechainPump);

		std::vector<SampleFrame> buf(frames, SampleFrame{1.0f, 1.0f});
		dsp.processBlock(buf.data(), frames, p, sr, bpm);

		// Early in the beat (after smoothing settles, ~5% into beat): strongly ducked (< 0.25)
		const float earlyVal = std::abs(buf[1200][0]);
		// Later in the beat (~75% into beat): recovered near unity (> 0.90)
		const float lateVal = std::abs(buf[18000][0]);
		QVERIFY2(earlyVal < 0.25f, qPrintable(QString("Expected early duck < 0.25, got %1").arg(earlyVal)));
		QVERIFY2(lateVal > 0.90f, qPrintable(QString("Expected late recovery > 0.90, got %1").arg(lateVal)));
	}

	void halfTimeDropsFrequencyByOneOctave()
	{
		constexpr float sr = 48000.0f;
		constexpr float bpm = 120.0f;
		constexpr int frames = 48000; // 1.0 s (half of a 1-bar 2.0 s cycle)

		GrooveShaperDsp dsp;
		GrooveShaperParams p;
		p.rate = GrooveRate::OneBar;
		p.timeMode = TimeShaperMode::HalfTime;
		p.volumeDepth = 0.0f; // disable volume ducking to isolate Half-Time pitch
		p.timeMix = 1.0f;
		p.nodes = volumePresetNodes(VolumePreset::Flat);

		// Feed 400 Hz sine -> Half-Time (0.5x speed) should output 200 Hz!
		std::vector<SampleFrame> buf(frames);
		for (int i = 0; i < frames; ++i)
		{
			const float s = std::sin(2.0f * std::numbers::pi_v<float> * 400.0f * i / sr);
			buf[static_cast<size_t>(i)] = SampleFrame{s, s};
		}
		dsp.processBlock(buf.data(), frames, p, sr, bpm);

		// Measure zero-crossings in middle half [12000..36000] (0.5s duration -> 200Hz = ~200 crossings)
		int crossings = 0;
		for (int i = 12001; i < 36000; ++i)
		{
			if ((buf[static_cast<size_t>(i - 1)][0] <= 0.0f && buf[static_cast<size_t>(i)][0] > 0.0f) ||
			    (buf[static_cast<size_t>(i - 1)][0] >= 0.0f && buf[static_cast<size_t>(i)][0] < 0.0f))
			{
				++crossings;
			}
		}
		const double estHz = static_cast<double>(crossings) / (2.0 * 0.5); // 2 crossings per cycle over 0.5s
		QVERIFY2(std::abs(estHz - 200.0) < 10.0,
			qPrintable(QString("Expected Half-Time ~200 Hz from 400 Hz input, got %1 Hz").arg(estHz)));
	}

	void allTimeModesAreFiniteAndAuxSidechainTriggers()
	{
		constexpr float sr = 48000.0f;
		constexpr int frames = 4096;

		for (int m = 0; m <= 5; ++m)
		{
			GrooveShaperDsp dsp;
			GrooveShaperParams p;
			p.rate = GrooveRate::QuarterBeat;
			p.timeMode = static_cast<TimeShaperMode>(m);
			p.sidechainTrigger = true;
			p.nodes = volumePresetNodes(VolumePreset::TightDuck);

			std::vector<SampleFrame> buf(frames, SampleFrame{0.6f, -0.6f});
			std::vector<float> scL(frames, 0.0f);
			std::vector<float> scR(frames, 0.0f);
			// Fire sidechain kick impulse at sample 2000
			for (int k = 0; k < 64; ++k) { scL[2000 + k] = 0.9f; scR[2000 + k] = 0.9f; }

			dsp.processBlock(buf.data(), frames, p, sr, 120.0f, scL.data(), scR.data());
			for (const auto& sf : buf)
			{
				QVERIFY(std::isfinite(sf[0]) && std::isfinite(sf[1]));
			}
			// Shortly after impulse at 2000, tight duck should dip amplitude
			if (m == 0)
			{
				QVERIFY2(std::abs(buf[2400][0]) < 0.2f,
					qPrintable(QString("Expected Aux 3/4 trigger duck < 0.2, got %1").arg(std::abs(buf[2400][0]))));
			}
		}
	}

	void customTimeShapeLinearAndStepModes()
	{
		constexpr float sr = 48000.0f;
		constexpr float bpm = 120.0f;
		constexpr int frames = 48000; // 1.0 s (half of a 1-bar 2.0 s cycle)

		// 1. Custom linear Half-Time ramp sampled from HalfTime preset drops 400 Hz -> 200 Hz
		{
			GrooveShaperDsp dsp;
			GrooveShaperParams p;
			p.rate = GrooveRate::OneBar;
			p.timeMode = TimeShaperMode::Custom;
			p.timeStepMode = false;
			p.volumeDepth = 0.0f;
			p.timeMix = 1.0f;
			p.nodes = volumePresetNodes(VolumePreset::Flat);
			p.timeNodes = sampleTimePresetNodes(TimeShaperMode::HalfTime);

			std::vector<SampleFrame> buf(frames);
			for (int i = 0; i < frames; ++i)
			{
				const float s = std::sin(2.0f * std::numbers::pi_v<float> * 400.0f * i / sr);
				buf[static_cast<size_t>(i)] = SampleFrame{s, s};
			}
			dsp.processBlock(buf.data(), frames, p, sr, bpm);

			int crossings = 0;
			for (int i = 12001; i < 36000; ++i)
			{
				if ((buf[static_cast<size_t>(i - 1)][0] <= 0.0f && buf[static_cast<size_t>(i)][0] > 0.0f) ||
				    (buf[static_cast<size_t>(i - 1)][0] >= 0.0f && buf[static_cast<size_t>(i)][0] < 0.0f))
				{
					++crossings;
				}
			}
			const double estHz = static_cast<double>(crossings) / (2.0 * 0.5);
			QVERIFY2(std::abs(estHz - 200.0) < 10.0,
				qPrintable(QString("Expected Custom linear Half-Time ~200 Hz, got %1 Hz").arg(estHz)));
		}

		// 2. Custom linear Reverse ramp reaches full 2.0-cycle delay without wraparound chirp
		{
			const auto revNodes = sampleTimePresetNodes(TimeShaperMode::Reverse);
			QVERIFY(revNodes[0] < 0.01f);
			QVERIFY(revNodes[GrooveShaperParams::kNumTimeNodes - 1] > 1.95f);

			GrooveShaperParams p;
			p.timeMode = TimeShaperMode::Custom;
			p.timeStepMode = false;
			p.timeNodes = revNodes;
			QVERIFY(evalTimeDelayCycles(p, 0.5f) > 0.95f && evalTimeDelayCycles(p, 0.5f) < 1.05f);
			QVERIFY(evalTimeDelayCycles(p, 0.99f) > 1.90f);
		}

		// 3. Custom Step (Stutter) mode holds flat delay across each 1/16th step
		{
			GrooveShaperParams p;
			p.timeMode = TimeShaperMode::Custom;
			p.timeStepMode = true;
			p.timeNodes = sampleTimePresetNodes(TimeShaperMode::Stutter8);
			// Step 2 (phase 2/16 = 0.125 .. 3/16 = 0.1875) should hold constant delay 0.125
			const float dA = evalTimeDelayCycles(p, 0.13f);
			const float dB = evalTimeDelayCycles(p, 0.18f);
			QVERIFY(std::abs(dA - 0.125f) < 1e-4f);
			QVERIFY(std::abs(dB - 0.125f) < 1e-4f);

			GrooveShaperDsp dsp;
			std::vector<SampleFrame> buf(4096, SampleFrame{0.5f, -0.5f});
			dsp.processBlock(buf.data(), 4096, p, sr, bpm);
			for (const auto& sf : buf)
			{
				QVERIFY(std::isfinite(sf[0]) && std::isfinite(sf[1]));
			}
		}
	}

	void pluginInstantiateXmlRoundTripAndView()
	{
		std::unique_ptr<Effect> fx(Effect::instantiate("grooveshaper", nullptr, nullptr));
		QVERIFY2(fx != nullptr, "Failed to instantiate grooveshaper plugin");
		QCOMPARE(QString::fromLatin1(fx->descriptor()->name), QString("grooveshaper"));

		std::unique_ptr<gui::EffectControlDialog> view(fx->controls()->createView());
		QVERIFY(view != nullptr);
		view->resize(640, 360);
		view->grab();

		AudioBuffer audio(256);
		audio.addGroup(2); // Aux 3/4 sidechain bus
		audio.allocateInterleavedBuffer();
		auto interleaved = audio.interleavedBuffer().asSampleFrames();
		for (int i = 0; i < 256; ++i)
		{
			interleaved[i] = SampleFrame{0.5f, 0.5f};
		}
		toPlanar(audio.interleavedBuffer(), audio.groupBuffers(0));
		audio.updateAllSilenceFlags();
		QVERIFY(fx->processAudioBuffer(audio));

		QDomDocument doc("openloops-test");
		QDomElement root = doc.createElement("fx");
		doc.appendChild(root);
		QDomElement saved = fx->controls()->saveState(doc, root);
		// Verify custom time attributes persist through XML round-trip
		saved.setAttribute(QStringLiteral("time_mode"), QStringLiteral("6"));
		saved.setAttribute(QStringLiteral("time_step_mode"), QStringLiteral("1"));
		saved.setAttribute(QStringLiteral("time_node4"), QStringLiteral("0.75"));
		fx->controls()->restoreState(saved);

		QDomDocument doc2("openloops-test-2");
		QDomElement root2 = doc2.createElement("fx");
		doc2.appendChild(root2);
		const QDomElement saved2 = fx->controls()->saveState(doc2, root2);
		QCOMPARE(saved2.attribute(QStringLiteral("time_mode")), QStringLiteral("6"));
		QCOMPARE(saved2.attribute(QStringLiteral("time_step_mode")), QStringLiteral("1"));
		QVERIFY(std::abs(saved2.attribute(QStringLiteral("time_node4")).toFloat() - 0.75f) < 0.02f);
	}
};

QTEST_MAIN(GrooveShaperTest)
#include "GrooveShaperTest.moc"
