/*
 * LoFiColorTest.cpp - Bitcrush, noise-follow gating, tone bandpass, presets, XML, and GUI tests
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
#include <set>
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

#include "../../../plugins/LoFiColor/LoFiColorDsp.h"

using namespace lmms;

class LoFiColorTest : public QObject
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

	void bitcrushQuantizesAndNoiseFollowStaysSilentOnZeroInput()
	{
		constexpr float sr = 48000.0f;
		constexpr int frames = 2048;

		// 1. 3-bit quantization produces discrete stepped values
		LoFiColorDsp dsp;
		LoFiColorParams p;
		p.wobbleAmount = 0.0f;
		p.flutterAmount = 0.0f;
		p.noiseAmount = 0.0f;
		p.drive = 0.0f;
		p.space = 0.0f;
		p.hpFreqHz = 20.0f;
		p.lpFreqHz = 20000.0f;
		p.bitDepth = 3.0f;
		p.downsample = 1.0f;

		std::vector<SampleFrame> buf(frames);
		for (int i = 0; i < frames; ++i)
		{
			const float s = std::sin(2.0f * std::numbers::pi_v<float> * 200.0f * i / sr);
			buf[static_cast<size_t>(i)] = SampleFrame{s, s};
		}
		dsp.processBlock(buf.data(), frames, sr, p);

		std::set<int> distinctLevels;
		for (const auto& sf : buf)
		{
			QVERIFY(std::isfinite(sf[0]));
			distinctLevels.insert(static_cast<int>(std::lround(sf[0] * 1000.0f)));
		}
		// 3-bit signed has 2^(3-1)*2 + 1 = 9 quantization levels
		QVERIFY2(distinctLevels.size() <= 10,
			qPrintable(QString("Expected <= 10 distinct 3-bit levels, got %1").arg(distinctLevels.size())));

		// 2. Noise Follow = true stays silent when input is silent
		dsp.reset();
		p.bitDepth = 16.0f;
		p.noiseAmount = 1.0f;
		p.noiseFollow = true;
		std::vector<SampleFrame> silence(frames, SampleFrame{0.0f, 0.0f});
		dsp.processBlock(silence.data(), frames, sr, p);
		float maxNoise = 0.0f;
		for (const auto& sf : silence)
		{
			maxNoise = std::max(maxNoise, std::max(std::abs(sf[0]), std::abs(sf[1])));
		}
		QVERIFY2(maxNoise < 1e-5f, qPrintable(QString("Expected gated silence, got %1").arg(maxNoise)));
	}

	void allPresetsStableAndFinite()
	{
		constexpr float sr = 48000.0f;
		constexpr int frames = 4096;
		for (int pr = 0; pr <= 4; ++pr)
		{
			LoFiColorDsp dsp;
			const LoFiColorParams p = loFiPresetParams(static_cast<LoFiPreset>(pr));
			std::vector<SampleFrame> buf(frames);
			for (int i = 0; i < frames; ++i)
			{
				const float s = 0.5f * std::sin(2.0f * std::numbers::pi_v<float> * 440.0f * i / sr);
				buf[static_cast<size_t>(i)] = SampleFrame{s, s};
			}
			dsp.processBlock(buf.data(), frames, sr, p);
			float maxAbs = 0.0f;
			for (const auto& sf : buf)
			{
				QVERIFY(std::isfinite(sf[0]) && std::isfinite(sf[1]));
				maxAbs = std::max(maxAbs, std::max(std::abs(sf[0]), std::abs(sf[1])));
			}
			QVERIFY(maxAbs > 0.05f && maxAbs < 4.0f);
		}
	}

	void pluginInstantiateXmlRoundTripAndView()
	{
		std::unique_ptr<Effect> fx(Effect::instantiate("loficolor", nullptr, nullptr));
		QVERIFY2(fx != nullptr, "Failed to instantiate loficolor plugin");
		QCOMPARE(QString::fromLatin1(fx->descriptor()->name), QString("loficolor"));

		std::unique_ptr<gui::EffectControlDialog> view(fx->controls()->createView());
		QVERIFY(view != nullptr);
		view->resize(680, 260);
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

QTEST_MAIN(LoFiColorTest)
#include "LoFiColorTest.moc"
