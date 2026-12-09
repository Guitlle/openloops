/*
 * AudioToolsTest.cpp - Offline audio DSP, pitch/BPM analysis, and SampleClip non-destructive tool tests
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
#include <numbers>
#include <vector>

#include <QDomDocument>
#include <QTemporaryDir>
#include <QTest>

#include "AudioTools.h"
#include "Engine.h"
#include "Sample.h"
#include "SampleBuffer.h"
#include "SampleClip.h"
#include "SampleTrack.h"
#include "Song.h"

using namespace lmms;

namespace
{

std::shared_ptr<const SampleBuffer> makeSineBuffer(float freqHz, float amp, int frames, int sr = 48000, float dc = 0.0f)
{
	std::vector<SampleFrame> data(static_cast<size_t>(frames));
	for (int i = 0; i < frames; ++i)
	{
		const float s = dc + amp * std::sin(2.0f * std::numbers::pi_v<float> * freqHz * i / static_cast<float>(sr));
		data[static_cast<size_t>(i)] = SampleFrame{s, s * 0.5f};
	}
	return std::make_shared<const SampleBuffer>(std::move(data), sr);
}

} // namespace

class AudioToolsTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		qputenv("OPENLOOPS_DISABLE_RPC", "1");
		Engine::init(true);
	}

	void cleanupTestCase()
	{
		Engine::destroy();
	}

	void analyzeNormalizeDcOffsetAndTrim()
	{
		auto buf = makeSineBuffer(440.0f, 0.25f, 4800, 48000, 0.1f);
		const AudioStats st = AudioTools::analyze(*buf);
		QVERIFY(std::abs(st.dcOffsetLeft - 0.1f) < 0.01f);
		QVERIFY(std::abs(st.peakLeft - 0.35f) < 0.01f);

		auto noDc = AudioTools::removeDcOffset(*buf);
		const AudioStats stNoDc = AudioTools::analyze(*noDc);
		QVERIFY(std::abs(stNoDc.dcOffsetLeft) < 1e-3f);
		QVERIFY(std::abs(stNoDc.dcOffsetRight) < 1e-3f);

		auto normed = AudioTools::normalize(*noDc, -1.0f);
		const AudioStats stNorm = AudioTools::analyze(*normed);
		QVERIFY(std::abs(stNorm.peakDb - (-1.0f)) < 0.05f);

		// Silence trimming
		std::vector<SampleFrame> padded(2000, SampleFrame{0.0f, 0.0f});
		for (int i = 500; i < 1200; ++i)
		{
			padded[static_cast<size_t>(i)] = SampleFrame{0.5f, 0.5f};
		}
		SampleBuffer paddedBuf(std::move(padded), 48000);
		auto trimmed = AudioTools::trimSilence(paddedBuf, -40.0f, 10);
		QCOMPARE(static_cast<int>(trimmed->size()), 720);
	}

	void fadeReverseCropSilenceAndUtilityOps()
	{
		std::vector<SampleFrame> ones(1000, SampleFrame{0.8f, 0.2f});
		SampleBuffer buf(std::move(ones), 48000);

		auto fadedIn = AudioTools::applyFade(buf, 0, 200, false, FadeCurve::Smooth);
		QVERIFY(std::abs(fadedIn->data()[0][0]) < 1e-5f);
		QVERIFY(std::abs(fadedIn->data()[199][0] - 0.8f) < 1e-4f);
		QVERIFY(std::abs(fadedIn->data()[100][0] - 0.4f) < 0.02f);

		auto fadedOut = AudioTools::applyFade(buf, 800, 1000, true, FadeCurve::Linear);
		QVERIFY(std::abs(fadedOut->data()[800][0] - 0.8f) < 1e-4f);
		QVERIFY(std::abs(fadedOut->data()[999][0]) < 1e-5f);

		auto silenced = AudioTools::silenceRegion(buf, 100, 200);
		QCOMPARE(silenced->data()[150][0], 0.0f);
		QCOMPARE(silenced->data()[99][0], 0.8f);

		auto cropped = AudioTools::crop(buf, 200, 500);
		QCOMPARE(static_cast<int>(cropped->size()), 300);

		auto swapped = AudioTools::swapStereo(buf);
		QCOMPARE(swapped->data()[0][0], 0.2f);
		QCOMPARE(swapped->data()[0][1], 0.8f);

		auto inv = AudioTools::invertPolarity(buf);
		QCOMPARE(inv->data()[0][0], -0.8f);
		QCOMPARE(inv->data()[0][1], -0.2f);

		auto mono = AudioTools::monoSum(buf);
		QVERIFY(std::abs(mono->data()[0][0] - 0.5f) < 1e-5f);
		QVERIFY(std::abs(mono->data()[0][1] - 0.5f) < 1e-5f);
	}

	void pitchAndBpmDetectionAndWavRoundTrip()
	{
		// Pitch detection on 440 Hz (A4) and 110 Hz (A2)
		auto a4 = makeSineBuffer(440.0f, 0.8f, 8192, 48000);
		const PitchEstimate pA4 = AudioTools::estimatePitch(*a4);
		QVERIFY(pA4.valid);
		QCOMPARE(pA4.midiNote, 69);
		QCOMPARE(pA4.noteName, QStringLiteral("A4"));
		QVERIFY(std::abs(pA4.frequencyHz - 440.0f) < 1.5f);

		auto a2 = makeSineBuffer(110.0f, 0.8f, 8192, 48000);
		const PitchEstimate pA2 = AudioTools::estimatePitch(*a2);
		QVERIFY(pA2.valid);
		QCOMPARE(pA2.midiNote, 45);
		QCOMPARE(pA2.noteName, QStringLiteral("A2"));
		QVERIFY(std::abs(pA2.frequencyHz - 110.0f) < 1.0f);

		// Synthetic 120 BPM kick pulse train (4 seconds @ 48 kHz = 8 beats)
		const int sr = 48000;
		std::vector<SampleFrame> beats(static_cast<size_t>(sr * 4), SampleFrame{0.0f, 0.0f});
		const int beatFrames = sr / 2; // 0.5s = 120 BPM
		for (int b = 0; b < 8; ++b)
		{
			const int start = b * beatFrames;
			for (int i = 0; i < 2000 && start + i < static_cast<int>(beats.size()); ++i)
			{
				const float env = std::exp(-static_cast<float>(i) / 400.0f);
				const float s = env * std::sin(2.0f * std::numbers::pi_v<float> * 80.0f * i / sr);
				beats[static_cast<size_t>(start + i)] = SampleFrame{s, s};
			}
		}
		SampleBuffer beatBuf(std::move(beats), sr);
		const float bpm = AudioTools::estimateBpm(beatBuf);
		QVERIFY2(std::abs(bpm - 120.0f) < 3.0f, qPrintable(QStringLiteral("Estimated BPM=%1").arg(bpm)));

		// WAV export + decode round-trip
		QTemporaryDir tmp;
		QVERIFY(tmp.isValid());
		const QString wavPath = tmp.filePath(QStringLiteral("roundtrip.wav"));
		QString err;
		QVERIFY2(AudioTools::writeWavFile(*a4, wavPath, &err), qPrintable(err));
		auto decoded = SampleBuffer::fromFile(wavPath);
		QCOMPARE(decoded->size(), a4->size());
		QVERIFY(std::abs(decoded->data()[500][0] - a4->data()[500][0]) < 1e-4f);
	}

	void sampleClipNonDestructivePlaybackAndXmlPersistence()
	{
		Song* song = Engine::getSong();
		auto* track = dynamic_cast<SampleTrack*>(Track::create(Track::Type::Sample, song));
		QVERIFY(track != nullptr);

		auto* clip = dynamic_cast<SampleClip*>(track->createClip(TimePos(0)));
		QVERIFY(clip != nullptr);

		const int sr = static_cast<int>(Engine::audioEngine()->outputSampleRate());
		std::vector<SampleFrame> constant(2048, SampleFrame{0.5f, 0.25f});
		clip->setSampleBuffer(std::make_shared<const SampleBuffer>(std::move(constant), sr));

		clip->setGainDb(-6.0206f); // ~0.5x
		clip->setFadeInMs(2.0f);
		clip->setFadeOutMs(2.0f);
		clip->setDeclickMode(DeclickMode::Generic);
		clip->setInvertPhase(true);
		clip->setSwapStereo(true);

		// Render first block via Sample::play and verify fade-in starts near 0, then settles to inverted+swapped+gained!
		std::vector<SampleFrame> out(512, SampleFrame{0.0f, 0.0f});
		Sample::PlaybackState state;
		clip->sample().play(out.data(), &state, out.size());

		QVERIFY(std::abs(out[0][0]) < 0.02f); // fade-in starts at 0
		// After ~5 ms declick (at 44.1/48 kHz ~240 frames), signal should be ~ -0.125 (L from R=0.25) and -0.25 (R from L=0.5)
		QVERIFY(std::abs(out[400][0] - (-0.125f)) < 0.02f);
		QVERIFY(std::abs(out[400][1] - (-0.25f)) < 0.02f);

		// Save and reload via XML
		QDomDocument doc;
		QDomElement elem = doc.createElement("sampleclip");
		clip->saveSettings(doc, elem);

		auto* loaded = dynamic_cast<SampleClip*>(track->createClip(TimePos(DefaultTicksPerBar)));
		loaded->loadSettings(elem);
		QVERIFY(std::abs(loaded->gainDb() - clip->gainDb()) < 0.01f);
		QVERIFY(std::abs(loaded->fadeInMs() - 2.0f) < 0.05f);
		QVERIFY(std::abs(loaded->fadeOutMs() - 2.0f) < 0.05f);
		QCOMPARE(loaded->declickMode(), DeclickMode::Generic);
		QCOMPARE(loaded->invertPhase(), true);
		QCOMPARE(loaded->swapStereo(), true);
	}
};

QTEST_GUILESS_MAIN(AudioToolsTest)
#include "AudioToolsTest.moc"
