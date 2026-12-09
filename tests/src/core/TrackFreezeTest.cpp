/*
 * TrackFreezeTest.cpp - End-to-end test for non-destructive Track Freeze / Bounce-in-Place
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
#include <filesystem>
#include <vector>

#include <sndfile.h>

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QTest>

#include "ClapManager.h"
#include "Engine.h"
#include "Instrument.h"
#include "InstrumentTrack.h"
#include "MidiClip.h"
#include "Mixer.h"
#include "Note.h"
#include "PathUtil.h"
#include "Plugin.h"
#include "PluginFactory.h"
#include "SampleClip.h"
#include "SampleTrack.h"
#include "Song.h"
#include "Track.h"
#include "TrackFreezer.h"

using namespace lmms;

class TrackFreezeTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		qputenv("OPENLOOPS_DISABLE_RPC", "1");
		QDir::addSearchPath("plugins", QCoreApplication::applicationDirPath() + "/../plugins");
		Engine::init(true);
		QVERIFY(Engine::getSong() != nullptr);
		QVERIFY(Engine::getClapManager() != nullptr);

		const QString pluginDir = QCoreApplication::applicationDirPath() + "/clap_test_plugins";
		Engine::getClapManager()->scanDirectory(pluginDir);
		getPluginFactory()->discoverPlugins();
		QVERIFY(Engine::getClapManager()->getPluginInfo("org.openloops.test.sine_synth") != nullptr);
	}

	void cleanupTestCase()
	{
		Engine::destroy();
	}

	void freezeAndUnfreezeClapTrack()
	{
		Song* song = Engine::getSong();
		song->setTempo(120);

		// Create an InstrumentTrack with our real CLAP sine_synth
		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		QVERIFY(track != nullptr);

		Plugin::Descriptor::SubPluginFeatures::Key key;
		key.name = "org.openloops.test.sine_synth";
		key.attributes["id"] = "org.openloops.test.sine_synth";
		Instrument* inst = track->loadInstrument("clapinstrument", &key);
		QVERIFY2(inst != nullptr, "Failed to load CLAP sine_synth instrument");
		QCOMPARE(inst->nodeName(), QString("clapinstrument"));
		track->setName("Lead Synth");

		// Route to a dedicated mixer channel to verify both includeMixerFx modes
		const int chIdx = Engine::mixer()->createChannel();
		track->mixerChannelModel()->setValue(chIdx);

		// Add a 1-bar MidiClip with a C4 half-note
		auto* clip = dynamic_cast<MidiClip*>(track->createClip(TimePos(0)));
		QVERIFY(clip != nullptr);
		clip->addNote(Note(TimePos(DefaultTicksPerBar / 2), TimePos(0), 60, 100), false);
		clip->updateLength();

		// Add a second unrelated track that starts unmuted, to verify mute states are restored
		auto* otherTrack = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		QVERIFY(otherTrack != nullptr);
		otherTrack->setName("Other Track");
		otherTrack->setMuted(false);

		QVERIFY(!TrackFreezer::isFrozen(track));

		QTemporaryDir tmpDir;
		QVERIFY(tmpDir.isValid());

		// 1. Freeze (includeMixerFx = true -> companion routes to Master channel 0)
		TrackFreezer::FreezeOptions opts;
		opts.outputDir = tmpDir.path();
		opts.tailSeconds = 0.25f;
		opts.bars = 1;
		opts.includeMixerFx = true;

		const auto res = TrackFreezer::freezeTrack(track, opts);
		QVERIFY2(res.ok, qPrintable(res.error));
		QVERIFY(res.renderedFrames > 0);
		QVERIFY2(res.peakAmplitude > 0.05f,
			qPrintable(QString("Expected audible CLAP audio, got peak=%1").arg(res.peakAmplitude)));
		QCOMPARE(res.frozenTrackName, QString("Lead Synth [Frozen]"));
		QCOMPARE(res.mixerChannel, 0);
		QVERIFY(QFileInfo::exists(res.wavPath));

		// Verify WAV file via libsndfile
		SF_INFO sfInfo{};
		SNDFILE* sf = sf_open(res.wavPath.toUtf8().constData(), SFM_READ, &sfInfo);
		QVERIFY2(sf != nullptr, "Failed to open frozen WAV via libsndfile");
		QCOMPARE(sfInfo.channels, 2);
		QCOMPARE(sfInfo.samplerate, static_cast<int>(res.sampleRate));
		QCOMPARE(static_cast<int>(sfInfo.frames), res.renderedFrames);
		std::vector<float> samples(static_cast<size_t>(sfInfo.frames) * 2, 0.0f);
		const sf_count_t readFrames = sf_readf_float(sf, samples.data(), sfInfo.frames);
		sf_close(sf);
		QCOMPARE(static_cast<int>(readFrames), res.renderedFrames);

		float wavPeak = 0.0f;
		for (float s : samples) { wavPeak = std::max(wavPeak, std::abs(s)); }
		QVERIFY2(wavPeak > 0.05f, "Frozen WAV file should contain non-silent audio");

		// Verify track states after freeze
		QVERIFY(TrackFreezer::isFrozen(track));
		QVERIFY(track->isMuted());
		QVERIFY(!otherTrack->isMuted());

		SampleTrack* frozenTrack = TrackFreezer::findFrozenTrack(track);
		QVERIFY(frozenTrack != nullptr);
		QCOMPARE(frozenTrack->mixerChannelModel()->value(), 0);
		QVERIFY(!frozenTrack->isMuted());
		QCOMPARE(frozenTrack->numOfClips(), 1);

		auto* sc = dynamic_cast<SampleClip*>(frozenTrack->getClip(0));
		QVERIFY(sc != nullptr);
		QCOMPARE(QFileInfo(PathUtil::toAbsolute(sc->sampleFile())).canonicalFilePath(),
			QFileInfo(res.wavPath).canonicalFilePath());

		// 2. Re-freeze with includeMixerFx = false -> companion routes to original mixer channel chIdx
		opts.includeMixerFx = false;
		const auto res2 = TrackFreezer::freezeTrack(track, opts);
		QVERIFY2(res2.ok, qPrintable(res2.error));
		QCOMPARE(res2.mixerChannel, chIdx);
		QCOMPARE(frozenTrack->mixerChannelModel()->value(), chIdx);
		QCOMPARE(frozenTrack->numOfClips(), 1);
		QVERIFY(res2.peakAmplitude > 0.05f);

		// 3. Unfreeze (with removeAudioFile = true)
		QVERIFY(TrackFreezer::unfreezeTrack(track, true));
		QVERIFY(!TrackFreezer::isFrozen(track));
		QVERIFY(TrackFreezer::findFrozenTrack(track) == nullptr);
		QVERIFY(!track->isMuted());
		QVERIFY(!QFileInfo::exists(res2.wavPath));

		// 4. Consolidate range [bar 0, 1 bar) to a new SampleTrack WAV clip
		TrackFreezer::ConsolidateOptions cOpts;
		cOpts.startBar = 0;
		cOpts.bars = 1;
		cOpts.tailSeconds = 0.25f;
		cOpts.outputDir = tmpDir.path();
		cOpts.trackName = QStringLiteral("Consolidated Mix");
		cOpts.muteSourceTracks = true;

		const auto cRes = TrackFreezer::consolidateRange(cOpts);
		QVERIFY2(cRes.ok, qPrintable(cRes.error));
		QVERIFY(QFileInfo::exists(cRes.wavPath));
		QVERIFY(cRes.renderedFrames > 0);
		QVERIFY(cRes.peakAmplitude > 0.05f);
		QVERIFY(track->isMuted());
	}
};

QTEST_MAIN(TrackFreezeTest)
#include "TrackFreezeTest.moc"
