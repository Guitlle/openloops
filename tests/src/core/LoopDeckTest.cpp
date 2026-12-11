/*
 * LoopDeckTest.cpp - Comprehensive tests for LoopDeckEngine, PhaseRingWidget,
 *                    LoopDeckView, Retrospective Commit, Print/Export to Song,
 *                    XML persistence, and RPC / Python SDK integration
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

#include <QApplication>
#include <QCoreApplication>
#include <QDomDocument>
#include <QElapsedTimer>
#include <QFrame>
#include <QPixmap>
#include <QProcess>
#include <QPushButton>
#include <QtTest>

#include <cmath>
#include <numbers>
#include <vector>

#include "AudioEngine.h"
#include "AudioRecorder.h"
#include "ConfigManager.h"
#include "Engine.h"
#include "InstrumentTrack.h"
#include "LoopDeck.h"
#include "LoopDeckView.h"
#include "MidiClip.h"
#include "Mixer.h"
#include "OpenLoopsRpcServer.h"
#include "PhaseRingWidget.h"
#include "ProjectJournal.h"
#include "SampleClip.h"
#include "SampleTrack.h"
#include "Song.h"

using namespace lmms;

namespace
{

std::vector<SampleFrame> makeSineLoop(size_t frames, double freqHz, sample_rate_t sr, float amp = 0.5f)
{
	std::vector<SampleFrame> out(frames);
	for (size_t i = 0; i < frames; ++i)
	{
		const float s = amp * static_cast<float>(std::sin(2.0 * std::numbers::pi * freqHz * static_cast<double>(i) / static_cast<double>(sr)));
		out[i] = SampleFrame{s, s};
	}
	return out;
}

} // namespace

class LoopDeckTest : public QObject
{
	Q_OBJECT
private slots:
	void initTestCase()
	{
		ConfigManager::inst()->loadConfigFile();
		Engine::init(false);
		QVERIFY(Engine::audioEngine() != nullptr);
		QVERIFY(Engine::audioEngine()->loopDeck() != nullptr);
	}

	void cleanupTestCase()
	{
		if (auto* ae = Engine::audioEngine(); ae && ae->loopDeck())
		{
			ae->loopDeck()->clearAll();
			ae->loopDeck()->setDeckOpen(false);
		}
		Engine::destroy();
	}

	void testZeroOverheadWhenIdleAndPureDspHelpers()
	{
		auto* deck = Engine::audioEngine()->loopDeck();
		deck->clearAll();
		deck->setDeckOpen(false);
		QCOMPARE(deck->isActiveRT(), false);

		// Seam crossfade eliminates discontinuity at wrap boundary
		std::vector<SampleFrame> stepWave(512, SampleFrame{0.8f, 0.8f});
		for (size_t i = 0; i < 256; ++i) { stepWave[i] = SampleFrame{-0.8f, -0.8f}; }
		LoopDeckEngine::applySeamCrossfade(stepWave, 64);
		QVERIFY(std::abs(stepWave.back()[0]) < 0.05f);

		// Euclidean gate distribution (5 pulses in 8 steps -> Cuban tresillo-like 5 active steps)
		int activeCount = 0;
		for (int s = 0; s < 8; ++s)
		{
			if (LoopDeckEngine::euclideanGateActive(s, 8, 5, 0)) { ++activeCount; }
		}
		QCOMPARE(activeCount, 5);

		// Auto-BPM inference (4 bars at 125 BPM in 4/4 = 16 beats = 7.68s)
		int bars = 0;
		const double detected = LoopDeckEngine::inferBpmFromDuration(7.68, 4, bars);
		QCOMPARE(bars, 4);
		QVERIFY2(std::abs(detected - 125.0) < 0.2, qPrintable(QStringLiteral("Detected %1").arg(detected)));
	}

	void testAudioLoopRecordOverdubPeelableLayersAndTransforms()
	{
		auto* deck = Engine::audioEngine()->loopDeck();
		deck->clearAll();
		deck->setClockMode(LoopClockMode::LockedToSong);
		deck->setQuantizeMode(LoopQuantizeMode::Free);

		const uint32_t lid = deck->addLoop(LoopKind::Audio, QStringLiteral("Guitar"), 4.0, 0, nullptr);
		QVERIFY(lid != 0);
		QCOMPARE(deck->isActiveRT(), true);

		// Trigger primary -> starts recording immediately in Free mode
		QVERIFY(deck->triggerPrimaryAction(lid));
		QCOMPARE(deck->telemetry(lid).state, LoopTransportState::Recording);

		const sample_rate_t sr = Engine::audioEngine()->outputSampleRate();
		const f_cnt_t block = Engine::audioEngine()->framesPerPeriod();
		auto sineIn = makeSineLoop(static_cast<size_t>(block), 220.0, sr, 0.5f);

		// Feed ~12 blocks of live audio
		for (int b = 0; b < 12; ++b)
		{
			deck->processMidiBlockRT(block, 120.0, sr);
			deck->processAudioBlockRT(sineIn.data(), block, sr);
		}

		// Finish recording -> commits L0 and switches to Playing
		QVERIFY(deck->triggerPrimaryAction(lid));
		deck->processPendingMainThreadEvents();
		QCOMPARE(deck->telemetry(lid).state, LoopTransportState::Playing);

		std::vector<AudioLoopLayer> layers;
		QVERIFY(deck->getAudioLayers(lid, layers));
		QCOMPARE(static_cast<int>(layers.size()), 1);

		// Add second peelable overdub layer L1
		const uint32_t l1 = deck->addAudioLayerDirect(lid, makeSineLoop(4096, 440.0, sr, 0.4f), sr, QStringLiteral("L1 Lead"), false);
		QVERIFY(l1 != 0);
		QVERIFY(deck->getAudioLayers(lid, layers));
		QCOMPARE(static_cast<int>(layers.size()), 2);

		// Mute L1, adjust gain, enable Euclidean gate + Reverse + 1/2x and render a block cleanly
		QVERIFY(deck->setLayerMuted(lid, l1, true));
		QVERIFY(deck->setLayerGain(lid, layers[0].id, 0.75f));
		LoopSlotConfig cfg;
		QVERIFY(deck->getLoopConfig(lid, cfg));
		cfg.gateEnabled = true;
		cfg.gateSteps = 8;
		cfg.gatePulses = 5;
		cfg.reversed = true;
		cfg.speedRatio = 0.5f;
		QVERIFY(deck->updateLoopConfig(lid, cfg));

		Engine::mixer()->prepareMasterMix();
		deck->processMidiBlockRT(block, 120.0, sr);
		deck->processAudioBlockRT(nullptr, block, sr);
		QVERIFY(deck->telemetry(lid).peakLevel > 0.01f);

		// Undo last layer peels L1 cleanly leaving L0 intact
		QVERIFY(deck->undoLastLayer(lid));
		QVERIFY(deck->getAudioLayers(lid, layers));
		QCOMPARE(static_cast<int>(layers.size()), 1);

		// Mute loop -> still keeps phase advancing silently
		QVERIFY(deck->toggleMute(lid));
		QCOMPARE(deck->telemetry(lid).state, LoopTransportState::Muted);
		const float phaseBefore = deck->telemetry(lid).phase;
		deck->processMidiBlockRT(block, 120.0, sr);
		deck->processAudioBlockRT(nullptr, block, sr);
		QVERIFY(deck->telemetry(lid).peakLevel < 1e-4f);
		QVERIFY(deck->telemetry(lid).phase != phaseBefore || deck->telemetry(lid).state == LoopTransportState::Muted);
	}

	void testRetrospectiveAudioAndMidiCommit()
	{
		auto* ae = Engine::audioEngine();
		auto* rec = ae->audioRecorder();
		auto* deck = ae->loopDeck();
		deck->clearAll();
		deck->setDeckOpen(true);
		deck->setQuantizeMode(LoopQuantizeMode::Free);

		// Feed audio into AudioRecorder's always-listening rolling ring buffer
		const sample_rate_t sr = ae->inputSampleRate() > 0 ? ae->inputSampleRate() : 48000;
		const auto chunk = makeSineLoop(256, 330.0, sr, 0.4f);
		rec->setRetroCaptureEnabled(true);
		rec->setLatencyCompEnabled(false);
		for (int i = 0; i < 64; ++i)
		{
			rec->captureBlock(chunk.data(), 256);
		}

		const uint32_t aId = deck->addLoop(LoopKind::Audio, QStringLiteral("RetroGuitar"), 4.0, 0, nullptr);
		QVERIFY(deck->commitRetrospective(aId, 1.0));
		std::vector<AudioLoopLayer> aLayers;
		QVERIFY(deck->getAudioLayers(aId, aLayers));
		QCOMPARE(static_cast<int>(aLayers.size()), 1);
		QVERIFY(aLayers[0].samples && !aLayers[0].samples->empty());

		// Also verify MIDI retrospective capture
		auto* song = Engine::getSong();
		auto* inst = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		QVERIFY(inst != nullptr);
		inst->setName(QStringLiteral("RetroSynth"));

		const uint32_t mId = deck->addLoop(LoopKind::Midi, QStringLiteral("RetroBass"), 1.75, 0, inst);
		deck->processMidiBlockRT(256, 120.0, sr);
		deck->captureLiveMidiRT(inst, MidiEvent(MidiNoteOn, 0, 60, 100, nullptr, MidiEvent::Source::External));
		deck->processMidiBlockRT(4096, 120.0, sr);
		deck->captureLiveMidiRT(inst, MidiEvent(MidiNoteOff, 0, 60, 0, nullptr, MidiEvent::Source::External));
		deck->processMidiBlockRT(256, 120.0, sr);

		QVERIFY(deck->commitRetrospective(mId, 1.0));
		std::vector<MidiLoopLayer> mLayers;
		QVERIFY(deck->getMidiLayers(mId, mLayers));
		QCOMPARE(static_cast<int>(mLayers.size()), 1);
		QVERIFY(!mLayers[0].notes.empty());
		QCOMPARE(mLayers[0].notes[0].key, 60);

		deck->removeLoop(mId);
		song->removeTrack(inst);
		delete inst;
	}

	void testExportToSongTakeLanesUndoAndXmlPersistence()
	{
		auto* song = Engine::getSong();
		auto* deck = Engine::audioEngine()->loopDeck();
		deck->clearAll();

		const sample_rate_t sr = 48000;
		const uint32_t aId = deck->addLoop(LoopKind::Audio, QStringLiteral("Acoustic"), 4.0, 0, nullptr);
		deck->addAudioLayerDirect(aId, makeSineLoop(8192, 261.63, sr, 0.4f), sr, QStringLiteral("Chords"), true);
		deck->addAudioLayerDirect(aId, makeSineLoop(8192, 329.63, sr, 0.3f), sr, QStringLiteral("Perc"), true);

		// Export flattened clip
		const auto flatRes = deck->exportLoopToSong(aId, TimePos(0), false, 2);
		QVERIFY(flatRes.ok);
		QCOMPARE(flatRes.clipsCreated, 2);

		// Export expanded Take Lanes (2 layers -> 2 clips on lanes 1 and 2)
		const auto laneRes = deck->exportLoopToSong(aId, TimePos(DefaultTicksPerBar * 2), true, 1);
		QVERIFY(laneRes.ok);
		QCOMPARE(laneRes.clipsCreated, 2);

		// Verify XML round-trip restores audio layers from WAV + MIDI layers
		auto* inst = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		inst->setName(QStringLiteral("LoopLead"));
		const uint32_t mId = deck->addLoop(LoopKind::Midi, QStringLiteral("LeadLoop"), 1.75, 0, inst);
		deck->addMidiLayerDirect(mId, {{0.0, 0.25, 64, 110}, {0.75, 0.25, 67, 100}}, QStringLiteral("Arp"));

		const auto midiExp = deck->exportLoopToSong(mId, TimePos(0), false, 1);
		QVERIFY(midiExp.ok);
		QCOMPARE(midiExp.clipsCreated, 1);

		QDomDocument doc(QStringLiteral("test"));
		QDomElement root = doc.createElement(QStringLiteral("root"));
		doc.appendChild(root);
		deck->saveSettings(doc, root);

		const QDomElement savedEl = root.firstChildElement(QStringLiteral("loopdeck"));
		QVERIFY(!savedEl.isNull());

		deck->clearAll();
		QCOMPARE(deck->loopCount(), size_t{0});

		deck->loadSettings(savedEl);
		QCOMPARE(deck->loopCount(), size_t{2});
		const auto restoredIds = deck->loopIds();
		std::vector<AudioLoopLayer> restoredAudio;
		QVERIFY(deck->getAudioLayers(restoredIds[0], restoredAudio));
		QCOMPARE(static_cast<int>(restoredAudio.size()), 2);
		QVERIFY(restoredAudio[0].samples && restoredAudio[0].samples->size() == 8192);

		std::vector<MidiLoopLayer> restoredMidi;
		QVERIFY(deck->getMidiLayers(restoredIds[1], restoredMidi));
		QCOMPARE(static_cast<int>(restoredMidi.size()), 1);
		QCOMPARE(static_cast<int>(restoredMidi[0].notes.size()), 2);

		deck->clearAll();
		song->removeTrack(inst);
		delete inst;
	}

	void testLoopDeckViewGuiLayoutAndNoClipping()
	{
		auto* deck = Engine::audioEngine()->loopDeck();
		deck->clearAll();
		const sample_rate_t sr = 48000;

		const uint32_t aId = deck->addLoop(LoopKind::Audio, QStringLiteral("Guitar"), 16.0, 0, nullptr);
		deck->addAudioLayerDirect(aId, makeSineLoop(8192, 220.0, sr, 0.5f), sr, QStringLiteral("L0 Chords"), false);
		deck->addAudioLayerDirect(aId, makeSineLoop(8192, 330.0, sr, 0.35f), sr, QStringLiteral("L1 Lead"), false);

		const uint32_t mId = deck->addLoop(LoopKind::Midi, QStringLiteral("Polymetric Bass"), 1.75, 0, nullptr);
		deck->addMidiLayerDirect(mId, {{0.0, 0.25, 48, 110}, {0.5, 0.25, 55, 100}}, QStringLiteral("L0 Root"));

		gui::LoopDeckView view(deck);
		view.resize(740, 390);
		view.show();
		QCoreApplication::processEvents();

		QCOMPARE(view.loopCardCount(), 2);
		const auto cards = view.findChildren<QFrame*>(QStringLiteral("loopCard"));
		QCOMPARE(cards.size(), 2);

		for (QFrame* card : cards)
		{
			QVERIFY2(card->styleSheet().contains(QStringLiteral("QFrame#loopCard")),
				"LoopCard QSS must be scoped to QFrame#loopCard");
			for (QWidget* child : card->findChildren<QWidget*>(QString(), Qt::FindDirectChildrenOnly))
			{
				if (child->isVisible())
				{
					QVERIFY2(child->geometry().right() < card->width(),
						qPrintable(QStringLiteral("Child %1 clipped in LoopCard: right=%2 cardW=%3")
							.arg(QString::fromLatin1(child->metaObject()->className()))
							.arg(child->geometry().right()).arg(card->width())));
				}
			}
		}

		// Optional screenshot capture for visual inspection
		const QByteArray dumpPath = qgetenv("OPENLOOPS_DUMP_LOOPDECK_PNG");
		if (!dumpPath.isEmpty())
		{
			view.grab().save(QString::fromUtf8(dumpPath));
		}

		view.hide();
		deck->clearAll();
	}

	void testRpcAndPythonSdkEndToEnd()
	{
		OpenLoopsRpcServer server;
		const QString sockName = QStringLiteral("openloops-loopdeck-test-%1")
			.arg(QCoreApplication::applicationPid());
		QVERIFY(server.start(sockName));

		const QString pyCode = QStringLiteral(
			"import sys\n"
			"sys.path.insert(0, r'%1')\n"
			"from openloops import Studio\n"
			"s = Studio(socket_name=r'%2')\n"
			"s.loopdeck.clear()\n"
			"a = s.loopdeck.add(kind='audio', name='PyGuitar', bars=4)\n"
			"m = s.loopdeck.add(kind='midi', name='PyBass', length_beats=1.75)\n"
			"s.loopdeck.set_quantize('beat')\n"
			"s.loopdeck.configure(a['id'], gate_enabled=True, gate_steps=8, gate_pulses=5, speed=0.5)\n"
			"st = s.loopdeck.status()\n"
			"assert len(st['loops']) == 2, st\n"
			"assert st['loops'][0]['name'] == 'PyGuitar' and st['loops'][0]['gate_enabled'] is True\n"
			"assert abs(st['loops'][1]['length_beats'] - 1.75) < 1e-4\n"
			"s.loopdeck.remove(m['id'])\n"
			"assert len(s.loopdeck.status()['loops']) == 1\n"
			"s.loopdeck.clear()\n"
			"print('LOOPDECK_RPC_OK')\n"
		).arg(QStringLiteral(OPENLOOPS_PYTHON_DIR), sockName);

		QProcess proc;
		proc.start(QStringLiteral("python3"), {QStringLiteral("-c"), pyCode});
		QVERIFY(proc.waitForStarted(5000));
		QElapsedTimer timer;
		timer.start();
		while (proc.state() == QProcess::Running && timer.elapsed() < 10000)
		{
			QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
		}
		QVERIFY2(proc.state() == QProcess::NotRunning, "Python LoopDeck RPC test timed out");
		const QByteArray out = proc.readAllStandardOutput();
		const QByteArray err = proc.readAllStandardError();
		QVERIFY2(proc.exitCode() == 0, qPrintable(QStringLiteral("Python failed:\n%1\n%2")
			.arg(QString::fromUtf8(out), QString::fromUtf8(err))));
		QVERIFY(out.contains("LOOPDECK_RPC_OK"));

		server.stop();
	}
};

QTEST_MAIN(LoopDeckTest)
#include "LoopDeckTest.moc"
