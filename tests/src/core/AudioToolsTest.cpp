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

#include "AudioBuffer.h"
#include "AudioTools.h"
#include "Engine.h"
#include "Mixer.h"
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

	void wsolaTimeStretchFitToBarsAndPitchShiftKeepDuration()
	{
		// 1. WSOLA time-stretch 1.5x on 440 Hz sine: duration scales 1.5x, pitch stays ~440 Hz
		auto a4 = makeSineBuffer(440.0f, 0.7f, 24000, 48000);
		auto stretched = AudioTools::timeStretch(*a4, 1.5);
		QCOMPARE(static_cast<int>(stretched->size()), 36000);
		const PitchEstimate pStretched = AudioTools::estimatePitch(*stretched);
		QVERIFY(pStretched.valid);
		QVERIFY2(std::abs(pStretched.frequencyHz - 440.0f) < 10.0f,
			qPrintable(QStringLiteral("Stretched pitch drifted: %1 Hz").arg(pStretched.frequencyHz)));

		// 2. Fit to exact musical bar length (2 bars @ 120 BPM in 4/4 = 4.0 seconds @ 48 kHz = 192000 frames)
		auto fit = AudioTools::fitToBars(*a4, 1.0, 120.0, 4, 4);
		QCOMPARE(static_cast<int>(fit->size()), 96000);

		// 3. Pitch-shift +12 semitones while preserving exact frame count (220 Hz -> ~440 Hz)
		auto a3 = makeSineBuffer(220.0f, 0.7f, 24000, 48000);
		auto shifted = AudioTools::pitchShiftPreserveDuration(*a3, 12.0f);
		QCOMPARE(shifted->size(), a3->size());
		const PitchEstimate pShifted = AudioTools::estimatePitch(*shifted, 2000, 22000);
		QVERIFY(pShifted.valid);
		QVERIFY2(std::abs(pShifted.frequencyHz - 440.0f) < 15.0f,
			qPrintable(QStringLiteral("Pitch-shifted freq=%1 Hz").arg(pShifted.frequencyHz)));
	}

	void mixerStripPanStereoSeparationPhaseSwapAndXml()
	{
		Mixer* mixer = Engine::mixer();
		QVERIFY(mixer != nullptr);
		const int chIdx = mixer->createChannel();
		MixerChannel* ch = mixer->mixerChannel(chIdx);
		QVERIFY(ch != nullptr);

		const f_cnt_t fpp = Engine::audioEngine()->framesPerPeriod();
		auto feedAndProcess = [&](float l, float r) {
			mixer->prepareMasterMix();
			AudioBuffer ab(fpp);
			ab.allocateInterleavedBuffer();
			auto frames = ab.interleavedBuffer().asSampleFrames();
			for (f_cnt_t i = 0; i < fpp; ++i) { frames[i] = SampleFrame{l, r}; }
			toPlanar(ab.interleavedBuffer(), ab.groupBuffers(0));
			ab.updateSilenceFlags(0b11);
			mixer->mixToChannel(ab, chIdx, false);
			std::vector<SampleFrame> out(static_cast<size_t>(fpp), SampleFrame{0.0f, 0.0f});
			mixer->masterMix(out.data());
			return out[0];
		};

		// 1. Stereo Separation = -100% merges to mono (0.8, 0.2 -> 0.5, 0.5)
		ch->m_stereoWidthModel.setValue(-100.0f);
		auto sMono = feedAndProcess(0.8f, 0.2f);
		QVERIFY(std::abs(sMono[0] - 0.5f) < 1e-4f);
		QVERIFY(std::abs(sMono[1] - 0.5f) < 1e-4f);
		QVERIFY(ch->stereoCorrelation() > 0.99f);

		// 2. Hard left pan (-100%) silences right channel, preserves left
		ch->m_stereoWidthModel.setValue(0.0f);
		ch->m_panModel.setValue(-100.0f);
		auto sLeft = feedAndProcess(0.6f, 0.4f);
		QVERIFY(std::abs(sLeft[0] - 0.6f) < 1e-4f);
		QVERIFY(std::abs(sLeft[1]) < 1e-4f);

		// 3. Swap L/R + Invert Polarity
		ch->m_panModel.setValue(0.0f);
		ch->m_swapStereoModel.setValue(true);
		ch->m_invertPhaseModel.setValue(true);
		auto sInvSwap = feedAndProcess(0.3f, 0.7f);
		QVERIFY(std::abs(sInvSwap[0] - (-0.7f)) < 1e-4f);
		QVERIFY(std::abs(sInvSwap[1] - (-0.3f)) < 1e-4f);

		// 4. XML save & reload round-trip
		ch->m_panModel.setValue(35.0f);
		ch->m_stereoWidthModel.setValue(-50.0f);
		QDomDocument doc;
		QDomElement elem = doc.createElement("mixer");
		mixer->saveSettings(doc, elem);
		mixer->clear();
		mixer->loadSettings(elem);

		MixerChannel* reloaded = mixer->mixerChannel(chIdx);
		QVERIFY(reloaded != nullptr);
		QVERIFY(std::abs(reloaded->m_panModel.value() - 35.0f) < 0.01f);
		QVERIFY(std::abs(reloaded->m_stereoWidthModel.value() - (-50.0f)) < 0.01f);
		QCOMPARE(reloaded->m_invertPhaseModel.value(), true);
		QCOMPARE(reloaded->m_swapStereoModel.value(), true);
	}

	void detectTransientsAndAutoSliceClip()
	{
		// Build a 1.0s @ 48 kHz buffer with 4 crisp percussive hits (beat 1 near start + 3 internal beats)
		constexpr int sr = 48000;
		constexpr int total = sr;
		std::vector<SampleFrame> frames(total, SampleFrame{0.0f, 0.0f});
		const std::array<int, 4> hitStarts = {600, 12600, 24600, 36600};
		for (int start : hitStarts)
		{
			for (int i = 0; i < 4000 && start + i < total; ++i)
			{
				const float env = std::exp(-static_cast<float>(i) / 450.0f);
				const float sig = 0.85f * env * std::sin(2.0f * std::numbers::pi_v<float> * 1200.0f * i / static_cast<float>(sr));
				frames[static_cast<size_t>(start + i)] = SampleFrame{sig, sig};
			}
		}

		auto buf = std::make_shared<const SampleBuffer>(std::move(frames), sr);
		const auto markers = AudioTools::detectTransients(*buf, 0.5f, 80.0f);
		QVERIFY2(markers.size() == 4, qPrintable(QStringLiteral("Expected 4 transients, got %1").arg(markers.size())));
		for (size_t i = 0; i < 4; ++i)
		{
			const int diff = std::abs(static_cast<int>(markers[i]) - hitStarts[i]);
			QVERIFY2(diff < 700, qPrintable(QStringLiteral("Transient %1 off by %2 frames").arg(i).arg(diff)));
		}

		// Auto-slice a SampleClip on a SampleTrack -> creates 4 clips!
		Song* song = Engine::getSong();
		auto* track = dynamic_cast<SampleTrack*>(Track::create(Track::Type::Sample, song));
		QVERIFY(track != nullptr);
		auto* clip = dynamic_cast<SampleClip*>(track->createClip(TimePos(0)));
		QVERIFY(clip != nullptr);
		clip->setSampleBuffer(buf);

		const int slices = AudioTools::sliceAtTransients(clip, 0.5f, 80.0f);
		QCOMPARE(slices, 4);
		QCOMPARE(track->numOfClips(), 4);
	}

	void autoCrossfadeAndSwipeComping()
	{
		Song* song = Engine::getSong();
		song->setTempo(120);
		auto* track = dynamic_cast<SampleTrack*>(Track::create(Track::Type::Sample, song));
		QVERIFY(track != nullptr);
		QVERIFY(track->autoCrossfadeEnabled());

		// 1. Overlapping clips on Lane 0 automatically get matching equal-power crossfades
		constexpr int sr = 48000;
		auto bufA = makeSineBuffer(220.0f, 0.6f, sr * 2, sr); // 2s = 1 bar @ 120 BPM
		auto bufB = makeSineBuffer(330.0f, 0.6f, sr * 2, sr);

		auto* clipA = dynamic_cast<SampleClip*>(track->createClip(TimePos(0)));
		clipA->setSampleBuffer(bufA);
		clipA->setAutoResize(false);
		clipA->changeLength(TimePos(DefaultTicksPerBar));

		// Place clipB starting at 3/4 bar (overlap = 1/4 bar = 48 ticks = 500 ms @ 120 BPM)
		auto* clipB = dynamic_cast<SampleClip*>(track->createClip(TimePos(DefaultTicksPerBar * 3 / 4)));
		clipB->setSampleBuffer(bufB);
		clipB->setAutoResize(false);
		clipB->changeLength(TimePos(DefaultTicksPerBar));
		track->updateAutoCrossfades();

		QVERIFY2(std::abs(clipA->autoCrossfadeOutMs() - 500.0f) < 10.0f,
			qPrintable(QStringLiteral("Expected ~500ms xfOut, got %1").arg(clipA->autoCrossfadeOutMs())));
		QVERIFY2(std::abs(clipB->autoCrossfadeInMs() - 500.0f) < 10.0f,
			qPrintable(QStringLiteral("Expected ~500ms xfIn, got %1").arg(clipB->autoCrossfadeInMs())));

		// Disabling auto-crossfade clears automatic fades cleanly
		track->setAutoCrossfadeEnabled(false);
		QCOMPARE(clipA->autoCrossfadeOutMs(), 0.0f);
		QCOMPARE(clipB->autoCrossfadeInMs(), 0.0f);

		// 2. Take Lanes + Swipe Comping: Take 1 (220 Hz) & Take 2 (440 Hz) -> swipe-comp into Lane 0!
		auto* compTrack = dynamic_cast<SampleTrack*>(Track::create(Track::Type::Sample, song));
		QVERIFY(compTrack != nullptr);
		auto take1Buf = makeSineBuffer(220.0f, 0.5f, sr * 2, sr);
		auto take2Buf = makeSineBuffer(440.0f, 0.5f, sr * 2, sr);

		auto* t1 = dynamic_cast<SampleClip*>(compTrack->createClip(TimePos(0)));
		t1->setSampleBuffer(take1Buf);
		t1->setTakeLane(1);
		t1->setAutoResize(false);
		t1->changeLength(TimePos(DefaultTicksPerBar));

		auto* t2 = dynamic_cast<SampleClip*>(compTrack->createClip(TimePos(0)));
		t2->setSampleBuffer(take2Buf);
		t2->setTakeLane(2);
		t2->setAutoResize(false);
		t2->changeLength(TimePos(DefaultTicksPerBar));
		QCOMPARE(compTrack->numTakeLanes(), 2);

		// Swipe-comp first half of bar from Take 1, second half from Take 2 -> Lane 0 gets 2 crossfaded clips!
		SampleClip* c1 = compTrack->compRegionFromTake(1, TimePos(0), TimePos(DefaultTicksPerBar / 2), 6);
		QVERIFY(c1 != nullptr);
		QCOMPARE(c1->takeLane(), 0);

		SampleClip* c2 = compTrack->compRegionFromTake(2, TimePos(DefaultTicksPerBar / 2), TimePos(DefaultTicksPerBar), 6);
		QVERIFY(c2 != nullptr);
		QCOMPARE(c2->takeLane(), 0);
		// Automatic crossfade must engage across the 6-tick comp splice boundary!
		QVERIFY2(c2->autoCrossfadeInMs() > 10.0f,
			qPrintable(QStringLiteral("Expected comp splice auto-crossfade, got %1 ms").arg(c2->autoCrossfadeInMs())));
	}

	void auditRegressionsMidClipFadePitchTailAndTakeLanes()
	{
		// 1. Mid-clip seek must NOT re-trigger a clip's Fade-In!
		constexpr int sr = 48000;
		auto flatBuf = std::make_shared<SampleBuffer>(std::vector<SampleFrame>(sr, SampleFrame{0.8f, 0.8f}), sr); // 1.0s constant amplitude
		Sample sample(flatBuf);
		sample.setFadeInFrames(sr / 5);  // 200 ms fade-in (9600 frames)
		sample.setFadeStartFrame(0);     // Clip origin is frame 0
		sample.setStartFrame(sr / 2);    // Seek to 500 ms (well past the 200 ms fade-in!)
		sample.setEndFrame(sr);

		Sample::PlaybackState st;
		std::vector<SampleFrame> out(512, SampleFrame{0.0f, 0.0f});
		QVERIFY(sample.play(out.data(), &st, out.size()));
		// First rendered samples after mid-clip seek must be near full 0.8 amplitude, NOT faded in from 0!
		QVERIFY2(out[32][0] > 0.7f,
			qPrintable(QStringLiteral("Mid-clip seek erroneously re-triggered fade-in (got %1)").arg(out[32][0])));

		// 2. pitchShiftPreserveDuration must flush Sinc FIR latency so the tail is not zero-padded
		auto sine = makeSineBuffer(440.0f, 0.7f, sr / 2, sr);
		auto down = AudioTools::pitchShiftPreserveDuration(*sine, -5.0f);
		auto up = AudioTools::pitchShiftPreserveDuration(*sine, 5.0f);
		QCOMPARE(down->size(), sine->size());
		QCOMPARE(up->size(), sine->size());

		float downTailPeak = 0.0f;
		float upTailPeak = 0.0f;
		for (size_t i = down->size() - 64; i < down->size(); ++i)
		{
			downTailPeak = std::max(downTailPeak, std::abs(down->data()[i][0]));
			upTailPeak = std::max(upTailPeak, std::abs(up->data()[i][0]));
		}
		QVERIFY2(downTailPeak > 0.05f, qPrintable(QStringLiteral("Pitch-down tail truncated to %1").arg(downTailPeak)));
		QVERIFY2(upTailPeak > 0.05f, qPrintable(QStringLiteral("Pitch-up tail truncated to %1").arg(upTailPeak)));

		// 3. Uncomped multi-take track plays ONLY the latest take lane (not stacking all takes simultaneously)
		Song* song = Engine::getSong();
		auto* track = dynamic_cast<SampleTrack*>(Track::create(Track::Type::Sample, song));
		QVERIFY(track != nullptr);
		auto* take1 = dynamic_cast<SampleClip*>(track->createClip(TimePos(0)));
		take1->setSampleBuffer(flatBuf);
		take1->setTakeLane(1);
		take1->setAutoResize(false);
		take1->changeLength(TimePos(DefaultTicksPerBar));

		auto* take2 = dynamic_cast<SampleClip*>(track->createClip(TimePos(0)));
		take2->setSampleBuffer(flatBuf);
		take2->setTakeLane(2);
		take2->setAutoResize(false);
		take2->changeLength(TimePos(DefaultTicksPerBar));

		track->play(TimePos(0), 256, 0, -1);
		QVERIFY(!take1->isPlaying());
		QVERIFY(take2->isPlaying());
		track->updateClips();
	}

	void realtimeElasticWarpAndIndependentPitch()
	{
		constexpr int sr = 48000;
		// 1.0 second 440 Hz stereo sine wave
		auto sine440 = makeSineBuffer(440.0f, 0.7f, sr, sr);

		// 1. Tempo-only stretch (1.25x faster -> 0.8s output) while keeping pitch at 440 Hz
		{
			RealtimeStretcher stretcher;
			stretcher.configure(sr, sr, WarpMode::Tonal);
			stretcher.reset(0.0);
			std::vector<SampleFrame> rendered;
			std::vector<SampleFrame> block(256);
			while (!stretcher.isFinished() && rendered.size() < static_cast<size_t>(sr * 2))
			{
				const f_cnt_t n = stretcher.process(
					sine440->data(), static_cast<f_cnt_t>(sine440->size()),
					0, static_cast<f_cnt_t>(sine440->size()), false,
					block.data(), 256, 1.25, 1.0);
				if (n <= 0) { break; }
				rendered.insert(rendered.end(), block.begin(), block.begin() + n);
			}
			// Expected length ~ 48000 / 1.25 = 38400 frames (within one grain tolerance)
			QVERIFY2(std::abs(static_cast<int>(rendered.size()) - 38400) < 3000,
				qPrintable(QStringLiteral("Unexpected stretched length: %1").arg(rendered.size())));
			auto outBuf = std::make_shared<SampleBuffer>(std::move(rendered), sr);
			const PitchEstimate pe = AudioTools::estimatePitch(*outBuf, 4000, static_cast<f_cnt_t>(outBuf->size()) - 4000);
			QVERIFY(pe.valid);
			QVERIFY2(std::abs(pe.frequencyHz - 440.0f) < 12.0f,
				qPrintable(QStringLiteral("Tempo-only stretch shifted pitch to %1 Hz").arg(pe.frequencyHz)));
		}

		// 2. Pitch-only shift (+7 semitones -> ~659.25 Hz) while keeping 1.0s duration unchanged
		{
			RealtimeStretcher stretcher;
			stretcher.configure(sr, sr, WarpMode::Tonal);
			stretcher.reset(0.0);
			const double pitchRatio = std::pow(2.0, 7.0 / 12.0);
			std::vector<SampleFrame> rendered;
			std::vector<SampleFrame> block(256);
			while (!stretcher.isFinished() && rendered.size() < static_cast<size_t>(sr * 2))
			{
				const f_cnt_t n = stretcher.process(
					sine440->data(), static_cast<f_cnt_t>(sine440->size()),
					0, static_cast<f_cnt_t>(sine440->size()), false,
					block.data(), 256, 1.0, pitchRatio);
				if (n <= 0) { break; }
				rendered.insert(rendered.end(), block.begin(), block.begin() + n);
			}
			QVERIFY2(std::abs(static_cast<int>(rendered.size()) - sr) < 3000,
				qPrintable(QStringLiteral("Pitch-only shift altered duration to %1").arg(rendered.size())));
			auto outBuf = std::make_shared<SampleBuffer>(std::move(rendered), sr);
			const PitchEstimate pe = AudioTools::estimatePitch(*outBuf, 4000, static_cast<f_cnt_t>(outBuf->size()) - 4000);
			QVERIFY(pe.valid);
			QVERIFY2(std::abs(pe.frequencyHz - 659.25f) < 18.0f,
				qPrintable(QStringLiteral("Expected ~659.25 Hz (+7 st), got %1 Hz").arg(pe.frequencyHz)));
		}

		// 3. SampleClip musical bar length stays invariant when project BPM changes + XML round-trip
		Song* song = Engine::getSong();
		QVERIFY(song != nullptr);
		const int origTempo = song->getTempo();
		song->setTempo(120);

		auto* track = dynamic_cast<SampleTrack*>(Track::create(Track::Type::Sample, song));
		QVERIFY(track != nullptr);
		auto* clip = dynamic_cast<SampleClip*>(track->createClip(TimePos(0)));
		QVERIFY(clip != nullptr);
		// 2.0 seconds at 120 BPM = exact 1 bar (4 beats = 192 ticks)
		auto barBuf = makeSineBuffer(330.0f, 0.5f, sr * 2, sr);
		clip->setSampleBuffer(barBuf);
		clip->setSourceBpm(120.0f);
		clip->setWarpMode(WarpMode::Tonal);
		clip->setPitchSemitones(-2.0f);

		const int warpedLen120 = clip->sampleLength().getTicks();
		QCOMPARE(warpedLen120, DefaultTicksPerBar);

		// Change project tempo to 150 BPM -> warped clip musical length MUST remain 1 bar (192 ticks)!
		song->setTempo(150);
		QCOMPARE(clip->sampleLength().getTicks(), DefaultTicksPerBar);

		// XML save/load round-trip preserves warp_mode and source_bpm
		QDomDocument doc;
		QDomElement el = doc.createElement("sampleclip");
		clip->saveSettings(doc, el);
		QCOMPARE(el.attribute("warp_mode").toInt(), static_cast<int>(WarpMode::Tonal));
		QCOMPARE(el.attribute("source_bpm").toFloat(), 120.0f);

		auto* restored = dynamic_cast<SampleClip*>(track->createClip(TimePos(DefaultTicksPerBar)));
		QVERIFY(restored != nullptr);
		restored->loadSettings(el);
		QCOMPARE(restored->warpMode(), WarpMode::Tonal);
		QVERIFY(std::abs(restored->sourceBpm() - 120.0f) < 0.05f);

		// 4. Piecewise Warp Markers: tighten first half (0..48000 -> 1.0 beat instead of 2.0) and stretch second half (48000..96000 -> 3.0 beats)
		std::vector<WarpMarker> markers = {
			WarpMarker{0, 0.0},
			WarpMarker{sr, 1.0},
			WarpMarker{sr * 2, 4.0}
		};
		clip->setWarpMarkers(markers);
		QCOMPARE(clip->warpMarkers().size(), size_t{3});
		// Beat 1.0 (48 ticks) maps to frame 48000; Beat 2.5 (120 ticks) maps to frame 72000!
		QVERIFY(std::abs(clip->sourceFrameForTick(48.0) - static_cast<double>(sr)) < 2.0);
		QVERIFY(std::abs(clip->sourceFrameForTick(120.0) - static_cast<double>(sr * 3 / 2)) < 2.0);
		// Total clip length still 4 beats = 1 bar (192 ticks)
		QCOMPARE(clip->sampleLength().getTicks(), DefaultTicksPerBar);

		// Local tempo ratio in segment 0 (0..48000 -> 1.0 beat at 120 BPM) must be 2.0x faster!
		RealtimeStretcher pieceSt;
		pieceSt.configure(sr, sr, WarpMode::Tonal);
		pieceSt.setWarpMarkers(markers.data(), markers.size());
		const double ratioSeg0 = pieceSt.localTempoRatioForSourceFrame(sr * 0.5, 1.0, 120.0);
		const double ratioSeg1 = pieceSt.localTempoRatioForSourceFrame(sr * 1.5, 1.0, 120.0);
		QVERIFY2(std::abs(ratioSeg0 - 2.0) < 1e-3, qPrintable(QString("ratioSeg0=%1").arg(ratioSeg0)));
		QVERIFY2(std::abs(ratioSeg1 - (2.0 / 3.0)) < 1e-3, qPrintable(QString("ratioSeg1=%1").arg(ratioSeg1)));

		// XML round-trip of warp_markers attribute
		QDomDocument doc2;
		QDomElement el2 = doc2.createElement("sampleclip");
		clip->saveSettings(doc2, el2);
		QVERIFY(!el2.attribute("warp_markers").isEmpty());
		auto* restored2 = dynamic_cast<SampleClip*>(track->createClip(TimePos(DefaultTicksPerBar * 2)));
		QVERIFY(restored2 != nullptr);
		restored2->loadSettings(el2);
		QCOMPARE(restored2->warpMarkers().size(), size_t{3});
		QCOMPARE(restored2->warpMarkers()[1].sourceFrame, f_cnt_t{sr});
		QVERIFY(std::abs(restored2->warpMarkers()[1].beatPos - 1.0) < 1e-3);

		song->setTempo(origTempo);
	}
};

QTEST_GUILESS_MAIN(AudioToolsTest)
#include "AudioToolsTest.moc"
