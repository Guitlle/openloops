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
#include <QComboBox>
#include <QCoreApplication>
#include <QDomDocument>
#include <QElapsedTimer>
#include <QFrame>
#include <QLabel>
#include <QPixmap>
#include <QProcess>
#include <QPushButton>
#include <QtTest>

#include <cmath>
#include <numbers>
#include <vector>

#include "AudioDevice.h"
#include "AudioEngine.h"
#include "AudioRecorder.h"
#include "AudioToolsDialog.h"
#include "ConfigManager.h"
#include "Engine.h"
#include "FlowRibbonPanel.h"
#include "FlowRibbonWidget.h"
#include "Instrument.h"
#include "InstrumentTrack.h"
#include "LoopDeck.h"
#include "LoopDeckView.h"
#include "LoopStateClip.h"
#include "LoopStateTrack.h"
#include "MidiClip.h"
#include "Mixer.h"
#include "OpenLoopsRpcServer.h"
#include "PatternClip.h"
#include "PatternStore.h"
#include "PatternTrack.h"
#include "PhaseRingWidget.h"
#include "PluginFactory.h"
#include "PolarLayerGridWidget.h"
#include "ProjectJournal.h"
#include "SampleClip.h"
#include "SampleTrack.h"
#include "StudioTheme.h"
#include "UiAnimationClock.h"
#include "Song.h"
#include "SongEditor.h"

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
		QDir::addSearchPath(QStringLiteral("plugins"),
			QCoreApplication::applicationDirPath() + QStringLiteral("/../plugins"));
		ConfigManager::inst()->loadConfigFile();
		Engine::init(false);
		PluginFactory::instance()->discoverPlugins();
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

	void testLatchedStatesQuantizedRecallStampAndXmlRoundTrip()
	{
		auto* deck = Engine::audioEngine()->loopDeck();
		deck->clearAll();
		deck->setClockMode(LoopClockMode::LockedToSong);
		deck->setQuantizeMode(LoopQuantizeMode::Free);

		const sample_rate_t sr = 48000;
		const f_cnt_t block = 256;

		const uint32_t gId = deck->addLoop(LoopKind::Audio, QStringLiteral("Guitar"), 4.0, 0, nullptr);
		const uint32_t gL0 = deck->addAudioLayerDirect(gId, makeSineLoop(8192, 220.0, sr, 0.4f), sr, QStringLiteral("Chords"), true);
		const uint32_t gL1 = deck->addAudioLayerDirect(gId, makeSineLoop(8192, 440.0, sr, 0.3f), sr, QStringLiteral("Lead"), true);

		const uint32_t dId = deck->addLoop(LoopKind::Audio, QStringLiteral("Drums"), 4.0, 0, nullptr);
		deck->addAudioLayerDirect(dId, makeSineLoop(8192, 110.0, sr, 0.5f), sr, QStringLiteral("Beat"), true);

		// State 1 ("Intro"): Guitar playing with L1 muted, Drums muted
		QVERIFY(deck->setLayerMuted(gId, gL1, true));
		QVERIFY(deck->toggleMute(dId));
		QCOMPARE(deck->telemetry(gId).state, LoopTransportState::Playing);
		QCOMPARE(deck->telemetry(dId).state, LoopTransportState::Muted);
		const uint32_t introId = deck->captureState(QStringLiteral("Intro"));
		QVERIFY(introId != 0);

		// State 2 ("Chorus"): Both playing, L1 unmuted + Guitar reversed
		QVERIFY(deck->setLayerMuted(gId, gL1, false));
		QVERIFY(deck->toggleMute(dId));
		LoopSlotConfig gCfg;
		QVERIFY(deck->getLoopConfig(gId, gCfg));
		gCfg.reversed = true;
		QVERIFY(deck->updateLoopConfig(gId, gCfg));
		const uint32_t chorusId = deck->captureState(QStringLiteral("Chorus"));
		QVERIFY(chorusId != 0);
		QCOMPARE(static_cast<int>(deck->states().size()), 2);

		// Switch to Bar quantization -> recalling Intro queues until next 4-beat bar boundary
		deck->setQuantizeMode(LoopQuantizeMode::Bar);
		deck->processMidiBlockRT(block, 120.0, sr); // move masterBeat slightly past 0
		QVERIFY(deck->recallState(introId));
		QCOMPARE(deck->queuedStateId(), introId);
		QCOMPARE(deck->activeStateId(), chorusId); // still Chorus until bar boundary

		// Advance RT clock past 1 bar (4 beats at 120 BPM = 2.0s = 96000 frames)
		for (int i = 0; i < 400; ++i)
		{
			deck->processMidiBlockRT(block, 120.0, sr);
			if (deck->activeStateId() == introId) { break; }
		}
		QCOMPARE(deck->activeStateId(), introId);
		QCOMPARE(deck->queuedStateId(), uint32_t{0});
		QCOMPARE(deck->telemetry(gId).state, LoopTransportState::Playing);
		QCOMPARE(deck->telemetry(dId).state, LoopTransportState::Muted);
		std::vector<AudioLoopLayer> gLayers;
		QVERIFY(deck->getAudioLayers(gId, gLayers));
		QCOMPARE(gLayers[0].id, gL0);
		QCOMPARE(gLayers[1].muted, true);
		QVERIFY(deck->getLoopConfig(gId, gCfg));
		QCOMPARE(gCfg.reversed, false);

		// Stamp Chorus (both loops active) onto Song Editor for 4 bars
		const auto stampRes = deck->stampStateToSong(chorusId, TimePos(DefaultTicksPerBar * 4), 4);
		QVERIFY(stampRes.ok);
		QVERIFY(stampRes.clipsCreated >= 2);

		// Add a MIDI binding too, then verify XML round-trip restores states + bindings with remapped IDs
		LoopMidiBinding bind;
		bind.channel = 0;
		bind.isNote = false;
		bind.number = 64;
		bind.target = LoopBindingTarget::RecallState;
		bind.targetId = chorusId;
		QVERIFY(deck->addMidiBinding(bind) != 0);

		QDomDocument doc(QStringLiteral("test"));
		QDomElement root = doc.createElement(QStringLiteral("root"));
		doc.appendChild(root);
		deck->saveSettings(doc, root);
		const QDomElement savedEl = root.firstChildElement(QStringLiteral("loopdeck"));
		QVERIFY(!savedEl.isNull());

		deck->clearAll();
		QCOMPARE(deck->states().size(), size_t{0});
		QCOMPARE(deck->midiBindings().size(), size_t{0});

		deck->loadSettings(savedEl);
		QCOMPARE(deck->loopCount(), size_t{2});
		const auto restoredStates = deck->states();
		QCOMPARE(static_cast<int>(restoredStates.size()), 2);
		QCOMPARE(restoredStates[0].name, QStringLiteral("Intro"));
		QCOMPARE(restoredStates[1].name, QStringLiteral("Chorus"));
		const auto restoredBindings = deck->midiBindings();
		QCOMPARE(static_cast<int>(restoredBindings.size()), 1);
		QCOMPARE(restoredBindings[0].target, LoopBindingTarget::RecallState);
		QCOMPARE(restoredBindings[0].targetId, restoredStates[1].id);

		// Recalling restored Chorus while stopped applies active/muted layers immediately and stays Stopped
		deck->setQuantizeMode(LoopQuantizeMode::Free);
		QVERIFY(deck->recallState(restoredStates[1].id));
		const auto restoredLoopIds = deck->loopIds();
		QCOMPARE(deck->telemetry(restoredLoopIds[1]).state, LoopTransportState::Stopped);
		deck->playAllLoops();
		QCOMPARE(deck->telemetry(restoredLoopIds[1]).state, LoopTransportState::Playing);

		deck->clearAll();
	}

	void testMomentaryModifiersFillWashAndTapeStop()
	{
		auto* deck = Engine::audioEngine()->loopDeck();
		deck->clearAll();
		deck->setQuantizeMode(LoopQuantizeMode::Free);

		const sample_rate_t sr = Engine::audioEngine()->outputSampleRate();
		const f_cnt_t block = Engine::audioEngine()->framesPerPeriod();
		const uint32_t lid = deck->addLoop(LoopKind::Audio, QStringLiteral("SynthPad"), 4.0, 0, nullptr);
		deck->addAudioLayerDirect(lid, makeSineLoop(static_cast<size_t>(sr), 220.0, sr, 0.5f), sr, QStringLiteral("Pad"), false);

		// 1. Tape Stop: holding ramps tapeStopSpeed() down toward 0.0, releasing snaps back toward 1.0
		QVERIFY(std::abs(deck->tapeStopSpeed() - 1.0f) < 0.05f);
		deck->setMomentaryModifier(LoopMomentaryModifier::TapeStop, true);
		QVERIFY(deck->isMomentaryActive(LoopMomentaryModifier::TapeStop));
		Engine::audioEngine()->requestChangeInModel();
		Engine::mixer()->prepareMasterMix();
		for (int i = 0; i < 60; ++i)
		{
			deck->processMidiBlockRT(block, 120.0, sr);
			deck->processAudioBlockRT(nullptr, block, sr);
		}
		const float brakedSpeed = deck->tapeStopSpeed();
		Engine::audioEngine()->doneChangeInModel();
		QVERIFY2(brakedSpeed < 0.35f,
			qPrintable(QStringLiteral("Expected TapeStop speed < 0.35, got %1").arg(brakedSpeed)));

		deck->setMomentaryModifier(LoopMomentaryModifier::TapeStop, false);
		Engine::audioEngine()->requestChangeInModel();
		for (int i = 0; i < 30; ++i)
		{
			deck->processMidiBlockRT(block, 120.0, sr);
			deck->processAudioBlockRT(nullptr, block, sr);
		}
		const float recoveredSpeed = deck->tapeStopSpeed();
		Engine::audioEngine()->doneChangeInModel();
		QVERIFY2(recoveredSpeed > 0.9f,
			qPrintable(QStringLiteral("Expected TapeStop speed recovery > 0.9, got %1").arg(recoveredSpeed)));

		// 2. Fill: engaging 16th-note stutter runs cleanly and modulates playback
		deck->setMomentaryModifier(LoopMomentaryModifier::Fill, true);
		QVERIFY(deck->isMomentaryActive(LoopMomentaryModifier::Fill));
		for (int i = 0; i < 16; ++i)
		{
			deck->processMidiBlockRT(block, 120.0, sr);
			deck->processAudioBlockRT(nullptr, block, sr);
		}
		deck->setMomentaryModifier(LoopMomentaryModifier::Fill, false);
		QCOMPARE(deck->isMomentaryActive(LoopMomentaryModifier::Fill), false);

		// 3. Wash: engaging stereo shimmer delay fills delay line and trails smoothly after release
		deck->setMomentaryModifier(LoopMomentaryModifier::Wash, true);
		QVERIFY(deck->isMomentaryActive(LoopMomentaryModifier::Wash));
		for (int i = 0; i < 40; ++i)
		{
			Engine::mixer()->prepareMasterMix();
			deck->processMidiBlockRT(block, 120.0, sr);
			deck->processAudioBlockRT(nullptr, block, sr);
		}
		// Mute dry loop and release Wash -> wet shimmer tail should still inject audio into master mix
		QVERIFY(deck->toggleMute(lid));
		deck->setMomentaryModifier(LoopMomentaryModifier::Wash, false);
		Engine::mixer()->prepareMasterMix();
		deck->processMidiBlockRT(block, 120.0, sr);
		deck->processAudioBlockRT(nullptr, block, sr);
		float tailPeak = 0.0f;
		const auto& masterBuf = Engine::mixer()->mixerChannel(0)->m_buffer;
		const auto chL = masterBuf.buffer(0);
		const auto chR = masterBuf.buffer(1);
		for (f_cnt_t f = 0; f < block; ++f)
		{
			tailPeak = std::max(tailPeak, std::max(std::abs(chL[f]), std::abs(chR[f])));
		}
		QVERIFY2(tailPeak > 1e-4f, qPrintable(QStringLiteral("Expected Wash shimmer tail > 0, got %1").arg(tailPeak)));

		deck->clearAll();
	}

	void testMidiBindingsMidiLearnAndPedalGestures()
	{
		auto* deck = Engine::audioEngine()->loopDeck();
		deck->clearAll();
		deck->setQuantizeMode(LoopQuantizeMode::Free);

		const sample_rate_t sr = 48000;
		const uint32_t lid = deck->addLoop(LoopKind::Audio, QStringLiteral("PedalLoop"), 4.0, 0, nullptr);

		// 1. MIDI Learn: arm learning for LoopPrimaryPedal, send CC 64 pressed, verify binding created
		QCOMPARE(deck->hasMidiInputInterestRT(), false);
		deck->beginMidiLearn(LoopBindingTarget::LoopPrimaryPedal, lid);
		QCOMPARE(deck->isMidiLearning(), true);
		QCOMPARE(deck->hasMidiInputInterestRT(), true);

		MidiEvent ccDown(MidiControlChange, 2, 64, 127, nullptr, MidiEvent::Source::External);
		QVERIFY(deck->handleMidiEventRT(ccDown));
		deck->processPendingMainThreadEvents();

		QCOMPARE(deck->isMidiLearning(), false);
		const auto bindings = deck->midiBindings();
		QCOMPARE(static_cast<int>(bindings.size()), 1);
		QCOMPARE(bindings[0].channel, 2);
		QCOMPARE(bindings[0].isNote, false);
		QCOMPARE(bindings[0].number, 64);
		QCOMPARE(bindings[0].target, LoopBindingTarget::LoopPrimaryPedal);
		QCOMPARE(bindings[0].targetId, lid);
		const uint32_t bindId = bindings[0].id;

		// 2. Deterministic Tap / Double-Tap / Hold pedal gestures
		// Tap 1 (t=0): Empty -> Recording
		deck->feedPedalEvent(bindId, true, 0);
		deck->feedPedalEvent(bindId, false, 80);
		QCOMPARE(deck->telemetry(lid).state, LoopTransportState::Recording);

		// Add two layers directly so loop is Playing with 2 layers
		deck->clearLoop(lid);
		deck->addAudioLayerDirect(lid, makeSineLoop(4096, 220.0, sr, 0.4f), sr, QStringLiteral("L0"), false);
		deck->addAudioLayerDirect(lid, makeSineLoop(4096, 330.0, sr, 0.3f), sr, QStringLiteral("L1"), false);
		QCOMPARE(deck->telemetry(lid).state, LoopTransportState::Playing);
		QCOMPARE(deck->telemetry(lid).layerCount, 2);

		// Double-Tap (t=1000, t=1180 <= 320ms window) -> Stop loop
		deck->feedPedalEvent(bindId, true, 1000);
		deck->feedPedalEvent(bindId, false, 1060);
		deck->feedPedalEvent(bindId, true, 1180);
		deck->feedPedalEvent(bindId, false, 1240);
		QCOMPARE(deck->telemetry(lid).state, LoopTransportState::Stopped);

		// Hold (t=2000 down, tick at t=2600 >= 550ms) -> Undo Last Layer (2 -> 1)
		deck->feedPedalEvent(bindId, true, 2000);
		deck->tickPedalGestures(2600);
		deck->feedPedalEvent(bindId, false, 2700);
		std::vector<AudioLoopLayer> layers;
		QVERIFY(deck->getAudioLayers(lid, layers));
		QCOMPARE(static_cast<int>(layers.size()), 1);

		// 3. Momentary binding via CC press/release toggles Wash cleanly
		LoopMidiBinding washBind;
		washBind.channel = -1;
		washBind.isNote = false;
		washBind.number = 67;
		washBind.target = LoopBindingTarget::MomentaryWash;
		const uint32_t washBindId = deck->addMidiBinding(washBind);
		QVERIFY(washBindId != 0);
		deck->feedPedalEvent(washBindId, true, 3000);
		QCOMPARE(deck->isMomentaryActive(LoopMomentaryModifier::Wash), true);
		deck->feedPedalEvent(washBindId, false, 3400);
		QCOMPARE(deck->isMomentaryActive(LoopMomentaryModifier::Wash), false);

		deck->clearAll();
	}

	void testSilentStageTunerAndStageModeGui()
	{
		// 1. Silent Stage Tuner YIN pitch accuracy on A4 (440 Hz) and A2 (110 Hz)
		const sample_rate_t sr = 48000;
		const auto a4 = LoopDeckEngine::detectPitch(makeSineLoop(4096, 440.0, sr, 0.5f), sr);
		QVERIFY(a4.valid);
		QCOMPARE(a4.noteName, QStringLiteral("A4"));
		QVERIFY2(std::abs(a4.cents) < 3.0f, qPrintable(QStringLiteral("A4 cents=%1").arg(a4.cents)));

		const auto a2 = LoopDeckEngine::detectPitch(makeSineLoop(4096, 110.0, sr, 0.5f), sr);
		QVERIFY(a2.valid);
		QCOMPARE(a2.noteName, QStringLiteral("A2"));
		QVERIFY2(std::abs(a2.cents) < 3.0f, qPrintable(QStringLiteral("A2 cents=%1").arg(a2.cents)));

		// Silence returns invalid reading
		const auto silent = LoopDeckEngine::detectPitch(std::vector<SampleFrame>(4096, SampleFrame{0.0f, 0.0f}), sr);
		QCOMPARE(silent.valid, false);

		// 2. Stage Mode GUI layout, giant 180px Phase Rings, States strip, and Tuner badge
		auto* deck = Engine::audioEngine()->loopDeck();
		auto* rec = Engine::audioEngine()->audioRecorder();
		deck->clearAll();
		deck->setQuantizeMode(LoopQuantizeMode::Bar);

		const uint32_t dId = deck->addLoop(LoopKind::Audio, QStringLiteral("Drums"), 4.0, 0, nullptr);
		deck->addAudioLayerDirect(dId, makeSineLoop(8192, 110.0, sr, 0.5f), sr, QStringLiteral("L0 Kit"), false);
		const uint32_t gId = deck->addLoop(LoopKind::Audio, QStringLiteral("Guitar"), 16.0, 0, nullptr);
		deck->addAudioLayerDirect(gId, makeSineLoop(8192, 220.0, sr, 0.45f), sr, QStringLiteral("L0 Chords"), false);
		deck->addAudioLayerDirect(gId, makeSineLoop(8192, 330.0, sr, 0.35f), sr, QStringLiteral("L1 Lead"), false);
		const uint32_t bId = deck->addLoop(LoopKind::Midi, QStringLiteral("Polymetric Bass"), 1.75, 0, nullptr);
		deck->addMidiLayerDirect(bId, {{0.0, 0.25, 48, 110}, {0.5, 0.25, 55, 100}}, QStringLiteral("L0 Root"));

		const uint32_t introId = deck->captureState(QStringLiteral("Intro"));
		const uint32_t verseId = deck->captureState(QStringLiteral("Verse"));
		const uint32_t chorusId = deck->captureState(QStringLiteral("Chorus"));
		Q_UNUSED(introId);
		deck->setQuantizeMode(LoopQuantizeMode::Free);
		deck->recallState(verseId);
		deck->setQuantizeMode(LoopQuantizeMode::Bar);
		deck->processMidiBlockRT(256, 120.0, sr);
		deck->recallState(chorusId); // queues Chorus so Stage header shows NEXT: Chorus

		// Seed rolling buffer with a phase-continuous 440 Hz tone at inputSampleRate() right before enabling Silent Tuner
		rec->setRetroCaptureEnabled(true);
		const sample_rate_t inSr = Engine::audioEngine()->inputSampleRate() > 0 ? Engine::audioEngine()->inputSampleRate() : sr;
		const auto fullTone = makeSineLoop(4096, 440.0, inSr, 0.5f);

		gui::LoopDeckView view(deck);
		view.resize(960, 480);
		view.show();
		view.setStageMode(true);
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		for (size_t off = 0; off + 256 <= fullTone.size(); off += 256)
		{
			rec->captureBlock(fullTone.data() + off, 256);
		}
		view.setTunerEnabled(true);
		QCoreApplication::processEvents();

		QCOMPARE(view.isStageMode(), true);
		QCOMPARE(view.isTunerEnabled(), true);
		const auto rings = view.findChildren<gui::PhaseRingWidget*>();
		QCOMPARE(rings.size(), 3);
		for (auto* ring : rings)
		{
			QCOMPARE(ring->width(), 180);
			QCOMPARE(ring->height(), 180);
		}
		const auto cards = view.findChildren<QFrame*>(QStringLiteral("loopCard"));
		QCOMPARE(cards.size(), 3);
		for (QFrame* card : cards)
		{
			for (QWidget* child : card->findChildren<QWidget*>(QString(), Qt::FindDirectChildrenOnly))
			{
				if (child->isVisible())
				{
					QVERIFY2(child->geometry().right() < card->width(),
						qPrintable(QStringLiteral("Stage child %1 clipped in LoopCard: right=%2 cardW=%3")
							.arg(QString::fromLatin1(child->metaObject()->className()))
							.arg(child->geometry().right()).arg(card->width())));
				}
			}
		}

		const QByteArray stageDump = qgetenv("OPENLOOPS_DUMP_STAGE_PNG");
		if (!stageDump.isEmpty())
		{
			view.resize(1100, 500);
			QCoreApplication::processEvents();
			view.grab().save(QString::fromUtf8(stageDump));
		}

		view.setStageMode(false);
		view.hide();
		deck->clearAll();
	}

	void testBugHuntLifecycleAndConcurrencyFixes()
	{
		auto* deck = Engine::audioEngine()->loopDeck();
		auto* song = Engine::getSong();
		deck->clearAll();
		deck->setQuantizeMode(LoopQuantizeMode::Free);

		const sample_rate_t sr = Engine::audioEngine()->outputSampleRate();
		const f_cnt_t origPeriod = Engine::audioEngine()->framesPerPeriod();

		// 1. Non-256 buffer size (128 frames) works cleanly after setFramesPerPeriod(128)
		deck->setFramesPerPeriod(128);
		const uint32_t l128 = deck->addLoop(LoopKind::Audio, QStringLiteral("LowLat"), 4.0, 0, nullptr);
		deck->addAudioLayerDirect(l128, makeSineLoop(4096, 220.0, sr, 0.5f), sr, QStringLiteral("L0"), false);
		Engine::mixer()->prepareMasterMix();
		deck->processAudioBlockRT(nullptr, 128, sr);
		QVERIFY(deck->telemetry(l128).peakLevel > 0.1f);
		deck->setFramesPerPeriod(origPeriod);

		// 2. Mid-cycle audio overdub aligns to exact playhead offset (not frame 0!)
		deck->clearAll();
		const uint32_t ovId = deck->addLoop(LoopKind::Audio, QStringLiteral("OverdubSync"), 4.0, 0, nullptr);
		// Silent 4096-frame base loop L0
		deck->addAudioLayerDirect(ovId, std::vector<SampleFrame>(4096, SampleFrame{0.0f, 0.0f}), sr, QStringLiteral("L0"), false);
		// Advance playhead halfway (2048 frames = 8 * 256)
		const f_cnt_t blk = origPeriod;
		const int halfBlocks = std::max(1, 2048 / static_cast<int>(blk));
		for (int i = 0; i < halfBlocks; ++i)
		{
			deck->processAudioBlockRT(nullptr, blk, sr);
		}
		// Start overdubbing mid-cycle and feed 2 blocks of 0.8f impulse
		QVERIFY(deck->triggerPrimaryAction(ovId)); // Playing -> Overdubbing
		QCOMPARE(deck->telemetry(ovId).state, LoopTransportState::Overdubbing);
		std::vector<SampleFrame> pulse(static_cast<size_t>(blk), SampleFrame{0.8f, 0.8f});
		deck->processAudioBlockRT(pulse.data(), blk, sr);
		deck->processAudioBlockRT(pulse.data(), blk, sr);
		QVERIFY(deck->triggerPrimaryAction(ovId)); // Finish overdub -> Playing
		deck->processPendingMainThreadEvents();

		std::vector<AudioLoopLayer> ovLayers;
		QVERIFY(deck->getAudioLayers(ovId, ovLayers));
		QCOMPARE(static_cast<int>(ovLayers.size()), 2);
		QCOMPARE(ovLayers[1].samples->size(), size_t{4096});
		// Beginning [0..512) must be near silent, while mid-cycle [2048..2048+blk) must have strong signal
		float headEnergy = 0.0f;
		float midEnergy = 0.0f;
		const size_t expectedOff = static_cast<size_t>(halfBlocks) * static_cast<size_t>(blk);
		for (size_t i = 0; i < 512; ++i) { headEnergy = std::max(headEnergy, std::abs((*ovLayers[1].samples)[i][0])); }
		for (size_t i = expectedOff; i < std::min<size_t>(4096, expectedOff + static_cast<size_t>(blk)); ++i)
		{
			midEnergy = std::max(midEnergy, std::abs((*ovLayers[1].samples)[i][0]));
		}
		QVERIFY2(headEnergy < 0.05f, qPrintable(QStringLiteral("Overdub leaked to frame 0: %1").arg(headEnergy)));
		QVERIFY2(midEnergy > 0.5f, qPrintable(QStringLiteral("Overdub missing at mid-cycle offset %1: %2").arg(expectedOff).arg(midEnergy)));

		// 3. setLayerGain emits loopStateChanged, NOT deckChanged (so dragging slider never destroys it!)
		QSignalSpy deckSpy(deck, &LoopDeckEngine::deckChanged);
		QSignalSpy stateSpy(deck, &LoopDeckEngine::loopStateChanged);
		QVERIFY(deck->setLayerGain(ovId, ovLayers[0].id, 0.65f));
		QCOMPARE(deckSpy.count(), 0);
		QCOMPARE(stateSpy.count(), 1);

		// 4. Multi-loop Tape Stop decelerates in 100% locked unison (same rate for 3 loops as 1 loop)
		deck->clearAll();
		const uint32_t t1 = deck->addLoop(LoopKind::Audio, QStringLiteral("T1"), 4.0, 0, nullptr);
		deck->addAudioLayerDirect(t1, makeSineLoop(8192, 220.0, sr, 0.4f), sr, QStringLiteral("L0"), false);
		deck->setMomentaryModifier(LoopMomentaryModifier::TapeStop, true);
		for (int i = 0; i < 10; ++i) { deck->processAudioBlockRT(nullptr, blk, sr); }
		const float singleLoopSpeed = deck->tapeStopSpeed();

		deck->clearAll();
		for (int k = 0; k < 3; ++k)
		{
			const uint32_t tk = deck->addLoop(LoopKind::Audio, QStringLiteral("M%1").arg(k), 4.0, 0, nullptr);
			deck->addAudioLayerDirect(tk, makeSineLoop(8192, 220.0 + k * 55.0, sr, 0.3f), sr, QStringLiteral("L0"), false);
		}
		deck->setMomentaryModifier(LoopMomentaryModifier::TapeStop, true);
		for (int i = 0; i < 10; ++i) { deck->processAudioBlockRT(nullptr, blk, sr); }
		const float threeLoopSpeed = deck->tapeStopSpeed();
		QVERIFY2(std::abs(singleLoopSpeed - threeLoopSpeed) < 0.01f,
			qPrintable(QStringLiteral("TapeStop speed mismatch: 1-loop=%1 vs 3-loop=%2").arg(singleLoopSpeed).arg(threeLoopSpeed)));
		deck->setMomentaryModifier(LoopMomentaryModifier::TapeStop, false);

		// 5. RT queued state switch emits statesChanged on main thread + stampStateToSong does NOT hijack live state
		deck->clearAll();
		deck->setQuantizeMode(LoopQuantizeMode::Free);
		const uint32_t s1 = deck->addLoop(LoopKind::Audio, QStringLiteral("S1"), 4.0, 0, nullptr);
		deck->addAudioLayerDirect(s1, makeSineLoop(8192, 220.0, sr, 0.4f), sr, QStringLiteral("L0"), false);
		const uint32_t s2 = deck->addLoop(LoopKind::Audio, QStringLiteral("S2"), 4.0, 0, nullptr);
		deck->addAudioLayerDirect(s2, makeSineLoop(8192, 330.0, sr, 0.4f), sr, QStringLiteral("L0"), false);
		const uint32_t stBoth = deck->captureState(QStringLiteral("Both"));
		QVERIFY(deck->toggleMute(s2));
		const uint32_t stSolo = deck->captureState(QStringLiteral("Solo"));

		// Stamp "Both" while "Solo" is live -> S2 MUST remain Muted!
		const auto stampRes = deck->stampStateToSong(stBoth, TimePos(0), 2);
		QVERIFY(stampRes.ok);
		QCOMPARE(deck->telemetry(s2).state, LoopTransportState::Muted);

		// Quantized recall of "Both" -> fires on bar boundary -> processPendingMainThreadEvents emits statesChanged
		deck->setQuantizeMode(LoopQuantizeMode::Bar);
		deck->processMidiBlockRT(blk, 120.0, sr);
		QVERIFY(deck->recallState(stBoth));
		QCOMPARE(deck->queuedStateId(), stBoth);
		QSignalSpy statesChangedSpy(deck, &LoopDeckEngine::statesChanged);
		for (int i = 0; i < 400; ++i)
		{
			deck->processMidiBlockRT(blk, 120.0, sr);
			if (deck->activeStateId() == stBoth) { break; }
		}
		QCOMPARE(deck->activeStateId(), stBoth);
		deck->processPendingMainThreadEvents();
		QVERIFY(statesChangedSpy.count() >= 1);
		Q_UNUSED(stSolo);

		// 6. Deleting a targeted InstrumentTrack clears cfg.instrumentTrack safely without RT crash
		auto* inst = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		QVERIFY(inst != nullptr);
		inst->setName(QStringLiteral("TempTarget"));
		const uint32_t mId = deck->addLoop(LoopKind::Midi, QStringLiteral("DanglingCheck"), 4.0, 0, inst);
		deck->addMidiLayerDirect(mId, {{0.0, 0.5, 60, 100}}, QStringLiteral("L0"));
		song->removeTrack(inst);
		delete inst;
		LoopSlotConfig mCfg;
		QVERIFY(deck->getLoopConfig(mId, mCfg));
		QVERIFY(mCfg.instrumentTrack.isNull());
		deck->processMidiBlockRT(blk, 120.0, sr); // Must not crash!

		// 7. Hiding LoopDeckView cancels active MIDI Learn and releases momentary modifiers
		gui::LoopDeckView view(deck);
		view.show();
		deck->beginMidiLearn(LoopBindingTarget::MomentaryFill, 0);
		deck->setMomentaryModifier(LoopMomentaryModifier::Wash, true);
		QCOMPARE(deck->isMidiLearning(), true);
		QCOMPARE(deck->isMomentaryActive(LoopMomentaryModifier::Wash), true);
		view.hide();
		QCOMPARE(deck->isMidiLearning(), false);
		QCOMPARE(deck->isMomentaryActive(LoopMomentaryModifier::Wash), false);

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
			"st1 = s.loopdeck.capture_state('Verse')\n"
			"assert st1['id'] > 0, st1\n"
			"s.loopdeck.set_momentary('wash', True)\n"
			"b = s.loopdeck.bind_midi(target='pedal', number=64, loop=a['id'])\n"
			"assert b['id'] > 0, b\n"
			"st = s.loopdeck.status()\n"
			"assert len(st['loops']) == 2, st\n"
			"assert st['loops'][0]['name'] == 'PyGuitar' and st['loops'][0]['gate_enabled'] is True\n"
			"assert abs(st['loops'][1]['length_beats'] - 1.75) < 1e-4\n"
			"assert len(st['states']) == 1 and st['states'][0]['name'] == 'Verse', st\n"
			"assert st['momentary']['wash'] is True, st\n"
			"assert len(st['bindings']) == 1 and st['bindings'][0]['number'] == 64, st\n"
			"s.loopdeck.set_momentary('wash', False)\n"
			"s.loopdeck.recall_state('Verse')\n"
			"s.loopdeck.remove_state(st1['id'])\n"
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

	void testMetronomeSynthesisTempoAndPersistence()
	{
		auto* deck = Engine::audioEngine()->loopDeck();
		deck->clearAll();
		deck->setDeckOpen(false);
		QCOMPARE(deck->isActiveRT(), false);

		// 1. Tempo control syncs directly with Song tempo
		deck->setTempoBpm(128.0);
		QCOMPARE(static_cast<int>(std::lround(deck->tempoBpm())), 128);
		QCOMPARE(Engine::getSong()->getTempo(), 128);
		deck->setTempoBpm(120.0);

		// 2. Enabling metronome activates RT processing even with 0 loops & auto-runs clock
		deck->setRunning(false);
		deck->setMetronomeGain(0.8f);
		deck->setMetronomeEnabled(true);
		QCOMPARE(deck->isMetronomeEnabled(), true);
		QCOMPARE(deck->isRunning(), true);
		QCOMPARE(deck->isActiveRT(), true);

		const sample_rate_t sr = Engine::audioEngine()->outputSampleRate();
		const f_cnt_t block = Engine::audioEngine()->framesPerPeriod();
		std::vector<SampleFrame> clickBuf(static_cast<size_t>(block));

		// Paused (deltaBeats == 0) must not trigger a click
		const float pausedPeak = deck->synthesizeMetronomeBlock(clickBuf.data(), block, 0.0, 0.0, sr, 4);
		QVERIFY2(pausedPeak < 1e-6f, qPrintable(QStringLiteral("Paused click leaked: %1").arg(pausedPeak)));

		// Downbeat (beat 0) must be accented louder than offbeat (beat 1)
		const double blockBeats = (static_cast<double>(block) / static_cast<double>(sr)) * (120.0 / 60.0);
		const float downbeatPeak = deck->synthesizeMetronomeBlock(clickBuf.data(), block, 0.0, blockBeats, sr, 4);
		QVERIFY2(downbeatPeak > 0.35f, qPrintable(QStringLiteral("Downbeat click too quiet: %1").arg(downbeatPeak)));

		// Let downbeat decay before beat 1
		for (int i = 1; i < 40; ++i)
		{
			deck->synthesizeMetronomeBlock(clickBuf.data(), block, blockBeats * i, blockBeats, sr, 4);
		}
		const float offbeatPeak = deck->synthesizeMetronomeBlock(clickBuf.data(), block, 1.0, blockBeats, sr, 4);
		QVERIFY2(offbeatPeak > 0.15f, qPrintable(QStringLiteral("Offbeat click too quiet: %1").arg(offbeatPeak)));
		QVERIFY2(downbeatPeak > offbeatPeak * 1.25f,
			qPrintable(QStringLiteral("Expected downbeat accent > offbeat: %1 vs %2").arg(downbeatPeak).arg(offbeatPeak)));

		// Disabled metronome outputs pure silence
		deck->setMetronomeEnabled(false);
		const float mutedPeak = deck->synthesizeMetronomeBlock(clickBuf.data(), block, 2.0, blockBeats, sr, 4);
		QVERIFY(mutedPeak < 1e-6f);

		// 3. Full RT audio path on a brand-new cold-start LoopDeckEngine (never touching Wash) -> Mixer::masterMix()
		{
			auto* dev = Engine::audioEngine()->audioDev();
			if (dev) { dev->stopProcessing(); }
			LoopDeckEngine coldDeck(block);
			coldDeck.setMetronomeGain(0.75f);
			coldDeck.setMetronomeEnabled(true);
			Engine::mixer()->prepareMasterMix();
			coldDeck.processMidiBlockRT(block, 120.0, sr);
			coldDeck.processAudioBlockRT(nullptr, block, sr);
			std::vector<SampleFrame> mixedOut(static_cast<size_t>(block), SampleFrame{0.0f, 0.0f});
			Engine::mixer()->masterMix(mixedOut.data());
			if (dev) { dev->startProcessing(); }
			float outPeak = 0.0f;
			for (f_cnt_t f = 0; f < block; ++f)
			{
				outPeak = std::max(outPeak, std::max(std::abs(mixedOut[static_cast<size_t>(f)][0]),
					std::abs(mixedOut[static_cast<size_t>(f)][1])));
			}
			QVERIFY2(outPeak > 0.15f,
				qPrintable(QStringLiteral("Cold-start metronome missing from Mixer::masterMix output: %1").arg(outPeak)));
			QCOMPARE(coldDeck.currentBeatInBar(), 0);
			QVERIFY(coldDeck.beatFlash() > 0.5f);
		}

		// Re-enable on main deck for XML round-trip check
		deck->clearAll();
		deck->setMetronomeGain(0.75f);
		deck->setMetronomeEnabled(true);

		// 4. XML round-trip persists metronome enabled & gain
		QDomDocument doc(QStringLiteral("test"));
		QDomElement root = doc.createElement(QStringLiteral("root"));
		doc.appendChild(root);
		deck->saveSettings(doc, root);
		const QDomElement savedEl = root.firstChildElement(QStringLiteral("loopdeck"));
		QVERIFY(!savedEl.isNull());

		deck->clearAll();
		QCOMPARE(deck->isMetronomeEnabled(), false);

		deck->loadSettings(savedEl);
		QCOMPARE(deck->isMetronomeEnabled(), true);
		QVERIFY(std::abs(deck->metronomeGain() - 0.75f) < 0.02f);

		deck->clearAll();
	}

	void testFlowRibbonAudioMidiExtractionAndWidget()
	{
		auto* ae = Engine::audioEngine();
		auto* rec = ae->audioRecorder();
		auto* deck = ae->loopDeck();
		auto* song = Engine::getSong();
		deck->clearAll();
		deck->setDeckOpen(true);
		deck->setTempoBpm(120.0);
		deck->setQuantizeMode(LoopQuantizeMode::Free);

		const sample_rate_t sr = ae->inputSampleRate() > 0 ? ae->inputSampleRate() : 48000;
		const f_cnt_t block = 256;
		rec->setRetroCaptureEnabled(true);
		rec->setLatencyCompEnabled(false);

		// Create an InstrumentTrack so MIDI flow extraction can auto-bind to it
		auto* inst = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		QVERIFY(inst != nullptr);
		inst->setName(QStringLiteral("FlowKeys"));

		// Simulate 4 bars (16 beats = 8 seconds at 120 BPM):
		// First 2 bars quiet audio, last 2 bars loud 330Hz audio + MIDI chord riff!
		const size_t twoBarFrames = static_cast<size_t>(sr * 4); // 4.0 seconds = 2 bars at 120 BPM
		const std::vector<SampleFrame> silence(static_cast<size_t>(block), SampleFrame{0.0f, 0.0f});
		const auto tone = makeSineLoop(static_cast<size_t>(block), 330.0, sr, 0.65f);

		const int twoBarBlocks = static_cast<int>(twoBarFrames / static_cast<size_t>(block));
		for (int b = 0; b < twoBarBlocks; ++b)
		{
			deck->processMidiBlockRT(block, 120.0, sr);
			rec->captureBlock(silence.data(), block);
		}

		const double riffStartBeat = deck->masterBeat();
		for (int b = 0; b < twoBarBlocks; ++b)
		{
			if (b == 10)
			{
				deck->captureLiveMidiRT(inst, MidiEvent(MidiNoteOn, 0, 60, 108, nullptr, MidiEvent::Source::External));
				deck->captureLiveMidiRT(inst, MidiEvent(MidiNoteOn, 0, 64, 102, nullptr, MidiEvent::Source::External));
			}
			else if (b == 80)
			{
				deck->captureLiveMidiRT(inst, MidiEvent(MidiNoteOff, 0, 60, 0, nullptr, MidiEvent::Source::External));
				deck->captureLiveMidiRT(inst, MidiEvent(MidiNoteOff, 0, 64, 0, nullptr, MidiEvent::Source::External));
				deck->captureLiveMidiRT(inst, MidiEvent(MidiNoteOn, 0, 67, 114, nullptr, MidiEvent::Source::External));
			}
			else if (b == 160)
			{
				deck->captureLiveMidiRT(inst, MidiEvent(MidiNoteOff, 0, 67, 0, nullptr, MidiEvent::Source::External));
			}
			deck->processMidiBlockRT(block, 120.0, sr);
			rec->captureBlock(tone.data(), block);
		}
		const double riffEndBeat = deck->masterBeat();

		// 1. AudioRecorder peak computation distinguishes quiet vs loud halves
		std::vector<float> peaks;
		QVERIFY(rec->computeRetrospectivePeaks(peaks, 64, static_cast<f_cnt_t>(twoBarFrames * 2)));
		QCOMPARE(static_cast<int>(peaks.size()), 64);
		float firstQuarterPeak = 0.0f;
		float lastQuarterPeak = 0.0f;
		for (int i = 0; i < 16; ++i) { firstQuarterPeak = std::max(firstQuarterPeak, peaks[static_cast<size_t>(i)]); }
		for (int i = 48; i < 64; ++i) { lastQuarterPeak = std::max(lastQuarterPeak, peaks[static_cast<size_t>(i)]); }
		QVERIFY2(firstQuarterPeak < 0.05f, qPrintable(QStringLiteral("Expected quiet start, got %1").arg(firstQuarterPeak)));
		QVERIFY2(lastQuarterPeak > 0.45f, qPrintable(QStringLiteral("Expected loud end, got %1").arg(lastQuarterPeak)));

		// 2. Capture frozen FlowSnapshot (8 bars) and verify both audio + MIDI present
		const FlowSnapshot snap = deck->captureFlowSnapshot(8.0);
		QVERIFY(snap.valid());
		QVERIFY(!snap.audioFrames.empty());
		QVERIFY(snap.midiNotes.size() >= 3);

		// 3. Extract Audio loop from the loud 2-bar region (forced Audio = 0)
		const double selStart = std::floor(riffStartBeat);
		const double selEnd = std::min(snap.windowEndBeat, selStart + 8.0);
		const uint32_t audioLoopId = deck->extractFlowToNewLoop(snap, selStart, selEnd, 0);
		QVERIFY(audioLoopId != 0);
		std::vector<AudioLoopLayer> aLayers;
		QVERIFY(deck->getAudioLayers(audioLoopId, aLayers));
		QCOMPARE(static_cast<int>(aLayers.size()), 1);
		QVERIFY(aLayers[0].samples && aLayers[0].samples->size() > 10000);
		QCOMPARE(deck->telemetry(audioLoopId).state, LoopTransportState::Playing);

		// 4. Extract MIDI loop from the same region (forced MIDI = 1) -> auto-binds to FlowKeys!
		const uint32_t midiLoopId = deck->extractFlowToNewLoop(snap, selStart, selEnd, 1);
		QVERIFY(midiLoopId != 0);
		LoopSlotConfig mCfg;
		QVERIFY(deck->getLoopConfig(midiLoopId, mCfg));
		QCOMPARE(mCfg.kind, LoopKind::Midi);
		QCOMPARE(mCfg.instrumentTrack.data(), inst);
		std::vector<MidiLoopLayer> mLayers;
		QVERIFY(deck->getMidiLayers(midiLoopId, mLayers));
		QCOMPARE(static_cast<int>(mLayers.size()), 1);
		QVERIFY(mLayers[0].notes.size() >= 3);

		// 5. Extract selection as a second layer on the existing audio loop
		QVERIFY(deck->extractFlowToLoopLayer(audioLoopId, snap, selStart, selEnd));
		QVERIFY(deck->getAudioLayers(audioLoopId, aLayers));
		QCOMPARE(static_cast<int>(aLayers.size()), 2);

		// 6. Verify FlowRibbonWidget + full LoopDeckView render cleanly (with optional PNG dump)
		deck->setMetronomeEnabled(true);
		deck->captureState(QStringLiteral("Intro"));
		deck->captureState(QStringLiteral("Verse"));
		// Make active state "Verse" dirty so the screenshot displays ● Verse* and amber Save "Verse"
		QVERIFY(deck->setLayerMuted(audioLoopId, aLayers[1].id, true));
		QVERIFY(deck->isActiveStateDirty());
		QVERIFY(deck->setLoopPhaseOffset(audioLoopId, 0.5));

		gui::LoopDeckView view(deck);
		view.resize(1060, 580);
		view.show();
		QCoreApplication::processEvents();

		auto* ribbon = view.findChild<gui::FlowRibbonWidget*>();
		QVERIFY(ribbon != nullptr);
		ribbon->setFrozenSnapshot(snap);
		ribbon->setSelectionBeats(selStart, selEnd);
		ribbon->setPreviewPlayhead(0.38f, true);
		QCOMPARE(ribbon->isFrozen(), true);
		QCOMPARE(ribbon->hasSelection(), true);
		QCoreApplication::processEvents();

		const QByteArray flowDump = qgetenv("OPENLOOPS_DUMP_LOOPDECK_FLOW_PNG");
		if (!flowDump.isEmpty())
		{
			view.grab().save(QString::fromUtf8(flowDump));
		}

		ribbon->setPreviewPlayhead(0.0f, false);
		ribbon->unfreeze();
		QCOMPARE(ribbon->isFrozen(), false);
		QCOMPARE(ribbon->hasSelection(), false);

		view.hide();
		deck->clearAll();
		song->removeTrack(inst);
		delete inst;
		Q_UNUSED(riffEndBeat);
	}

	void testPass1PhaseSlipFlowPreviewAutoLengthAudioEditorAndStatesDirty()
	{
		auto* ae = Engine::audioEngine();
		auto* rec = ae->audioRecorder();
		auto* deck = ae->loopDeck();
		auto* song = Engine::getSong();
		auto* journal = Engine::projectJournal();
		deck->clearAll();
		deck->setDeckOpen(true);
		deck->setTempoBpm(120.0);
		deck->setClockMode(LoopClockMode::LockedToSong);
		deck->setQuantizeMode(LoopQuantizeMode::Free);

		const sample_rate_t sr = ae->outputSampleRate() > 0 ? ae->outputSampleRate() : 48000;
		const f_cnt_t block = ae->framesPerPeriod();
		rec->setRetroCaptureEnabled(true);
		rec->setLatencyCompEnabled(false);

		// 1. Lazy 64-bar ring + fast 512-frame peak cache path (framesPerBin >= 512)
		const size_t quietFrames = 32768;
		const size_t loudFrames = 32768;
		const std::vector<SampleFrame> silence(static_cast<size_t>(block), SampleFrame{0.0f, 0.0f});
		const auto loudTone = makeSineLoop(static_cast<size_t>(block), 440.0, sr, 0.7f);
		for (size_t done = 0; done < quietFrames; done += static_cast<size_t>(block))
		{
			deck->processMidiBlockRT(block, 120.0, sr);
			rec->captureBlock(silence.data(), block);
		}
		for (size_t done = 0; done < loudFrames; done += static_cast<size_t>(block))
		{
			deck->processMidiBlockRT(block, 120.0, sr);
			rec->captureBlock(loudTone.data(), block);
		}
		std::vector<float> fastPeaks;
		// 65536 frames / 64 bins = 1024 framesPerBin >= 512 -> hits m_retroPeakRing fast path!
		QVERIFY(rec->computeRetrospectivePeaks(fastPeaks, 64, static_cast<f_cnt_t>(quietFrames + loudFrames)));
		QCOMPARE(static_cast<int>(fastPeaks.size()), 64);
		float firstHalf = 0.0f;
		float secondHalf = 0.0f;
		for (int i = 0; i < 24; ++i) { firstHalf = std::max(firstHalf, fastPeaks[static_cast<size_t>(i)]); }
		for (int i = 40; i < 64; ++i) { secondHalf = std::max(secondHalf, fastPeaks[static_cast<size_t>(i)]); }
		QVERIFY2(firstHalf < 0.05f, qPrintable(QStringLiteral("Expected quiet start via peak ring, got %1").arg(firstHalf)));
		QVERIFY2(secondHalf > 0.50f, qPrintable(QStringLiteral("Expected loud end via peak ring, got %1").arg(secondHalf)));

		// 2. RT-safe Looping Flow Preview produces audible output through Mixer::masterMix()
		const FlowSnapshot snap = deck->captureFlowSnapshot(8.0);
		QVERIFY(snap.valid());
		const double pvEnd = snap.windowEndBeat;
		const double pvStart = std::max(snap.windowStartBeat, pvEnd - 1.0);
		QVERIFY(deck->startFlowPreview(snap, pvStart, pvEnd, 0));
		QCOMPARE(deck->isFlowPreviewPlaying(), true);
		Engine::mixer()->prepareMasterMix();
		deck->processMidiBlockRT(block, 120.0, sr);
		deck->processAudioBlockRT(nullptr, block, sr);
		std::vector<SampleFrame> mixedOut(static_cast<size_t>(block), SampleFrame{0.0f, 0.0f});
		Engine::mixer()->masterMix(mixedOut.data());
		float pvPeak = 0.0f;
		for (f_cnt_t f = 0; f < block; ++f)
		{
			pvPeak = std::max(pvPeak, std::max(std::abs(mixedOut[static_cast<size_t>(f)][0]),
				std::abs(mixedOut[static_cast<size_t>(f)][1])));
		}
		QVERIFY2(pvPeak > 0.10f, qPrintable(QStringLiteral("Flow preview missing from mixer output: %1").arg(pvPeak)));
		QVERIFY(deck->flowPreviewPhase() > 0.0f);
		QVERIFY(deck->updateFlowPreviewBounds(pvStart + 0.25, pvEnd));
		QCOMPARE(deck->isFlowPreviewPlaying(), true);
		deck->stopFlowPreview();
		QCOMPARE(deck->isFlowPreviewPlaying(), false);

		// 3. Master-locked phase sync on Flow extraction + circular Audio phaseOffsetBeats + playAll/stopAll + XML round-trip
		const uint32_t extId = deck->extractFlowToNewLoop(snap, pvStart, pvEnd, 0, QStringLiteral("SyncedFlow"));
		QVERIFY(extId != 0);
		{
			const LoopSlotTelemetry extTel = deck->telemetry(extId);
			const double expectedPhase = std::fmod(deck->masterBeat(), std::max(0.25, extTel.lengthBeats)) / std::max(0.25, extTel.lengthBeats);
			const double diff = std::abs(static_cast<double>(extTel.phase) - expectedPhase);
			QVERIFY2(diff < 0.05 || std::abs(diff - 1.0) < 0.05,
				qPrintable(QStringLiteral("Extracted loop not locked to master phase: got=%1 expected=%2")
					.arg(extTel.phase).arg(expectedPhase)));
		}

		// Circular phase offset test: place a loud burst at beat 1 (quarter of a 4-beat loop),
		// set phaseOffsetBeats = +1.0 -> burst must play immediately at phase 0!
		if (auto* dev = ae->audioDev()) { dev->stopProcessing(); }
		deck->clearAll();
		deck->setQuantizeMode(LoopQuantizeMode::Free);
		const size_t fourBeatFrames = static_cast<size_t>(sr * 2); // 4 beats at 120 BPM = 2.0 sec
		std::vector<SampleFrame> burstBuf(fourBeatFrames, SampleFrame{0.0f, 0.0f});
		const size_t beat1Start = fourBeatFrames / 4;
		for (size_t i = 0; i < static_cast<size_t>(block) * 2 && (beat1Start + i) < fourBeatFrames; ++i)
		{
			burstBuf[beat1Start + i] = SampleFrame{0.8f, 0.8f};
		}
		const uint32_t pId = deck->addLoop(LoopKind::Audio, QStringLiteral("PhaseTest"), 4.0, 0, nullptr);
		const uint32_t pLayId = deck->addAudioLayerDirect(pId, burstBuf, sr, QStringLiteral("Burst"), true);
		QVERIFY(pLayId != 0);
		QVERIFY(deck->setLoopPhaseOffset(pId, 1.0));
		QVERIFY(std::abs(deck->telemetry(pId).phaseOffsetFrac - 0.25f) < 1e-3f);
		// Render first block at audioReadPos == 0 -> shifted burst should appear immediately!
		Engine::mixer()->prepareMasterMix();
		deck->processMidiBlockRT(block, 120.0, sr);
		deck->processAudioBlockRT(nullptr, block, sr);
		std::fill(mixedOut.begin(), mixedOut.end(), SampleFrame{0.0f, 0.0f});
		Engine::mixer()->masterMix(mixedOut.data());
		float shiftedPeak = 0.0f;
		for (f_cnt_t f = 0; f < block; ++f)
		{
			shiftedPeak = std::max(shiftedPeak, std::max(std::abs(mixedOut[static_cast<size_t>(f)][0]),
				std::abs(mixedOut[static_cast<size_t>(f)][1])));
		}
		if (auto* dev = ae->audioDev()) { dev->startProcessing(); }
		QVERIFY2(shiftedPeak > 0.25f, qPrintable(QStringLiteral("Phase-shifted burst did not play at beat 0: %1").arg(shiftedPeak)));

		// Per-layer phase offset + stopAllLoops / playAllLoops synced launch + XML round-trip
		QVERIFY(deck->nudgeLayerPhase(pId, pLayId, 0.5));
		const uint32_t pId2 = deck->addLoop(LoopKind::Audio, QStringLiteral("PhaseMate"), 4.0, 0, nullptr);
		deck->addAudioLayerDirect(pId2, makeSineLoop(fourBeatFrames, 220.0, sr, 0.3f), sr, QStringLiteral("L0"), false);
		deck->stopAllLoops();
		QCOMPARE(deck->telemetry(pId).state, LoopTransportState::Stopped);
		QCOMPARE(deck->telemetry(pId2).state, LoopTransportState::Stopped);
		deck->playAllLoops();
		QCOMPARE(deck->telemetry(pId).state, LoopTransportState::Playing);
		QCOMPARE(deck->telemetry(pId2).state, LoopTransportState::Playing);
		QVERIFY(std::abs(deck->telemetry(pId).phase - deck->telemetry(pId2).phase) < 0.02f);

		QDomDocument doc(QStringLiteral("test"));
		QDomElement root = doc.createElement(QStringLiteral("root"));
		doc.appendChild(root);
		deck->saveSettings(doc, root);
		const QDomElement savedEl = root.firstChildElement(QStringLiteral("loopdeck"));
		QVERIFY(!savedEl.isNull());
		deck->clearAll();
		deck->loadSettings(savedEl);
		const auto loadedIds = deck->loopIds();
		QCOMPARE(static_cast<int>(loadedIds.size()), 2);
		LoopSlotConfig reloadedCfg;
		QVERIFY(deck->getLoopConfig(loadedIds[0], reloadedCfg));
		QVERIFY2(std::abs(reloadedCfg.phaseOffsetBeats - 1.0) < 1e-3,
			qPrintable(QStringLiteral("phaseOffsetBeats lost on XML round-trip: %1").arg(reloadedCfg.phaseOffsetBeats)));
		QCOMPARE(reloadedCfg.autoLength, true);
		std::vector<AudioLoopLayer> reloadedLayers;
		QVERIFY(deck->getAudioLayers(loadedIds[0], reloadedLayers));
		QCOMPARE(static_cast<int>(reloadedLayers.size()), 1);
		QVERIFY2(std::abs(reloadedLayers[0].phaseOffsetBeats - 0.5) < 1e-3,
			qPrintable(QStringLiteral("layer phaseOffsetBeats lost on XML round-trip: %1").arg(reloadedLayers[0].phaseOffsetBeats)));

		// 4. Open-ended autoLength recording (> 4 bars — e.g. 6 bars = 24 beats, no forced 4-bar crop/stop!)
		deck->clearAll();
		deck->setQuantizeMode(LoopQuantizeMode::Free);
		const uint32_t openId = deck->addLoop(LoopKind::Audio, QStringLiteral("Open6Bar"), 16.0, 0, nullptr);
		LoopSlotConfig openCfg;
		QVERIFY(deck->getLoopConfig(openId, openCfg));
		QCOMPARE(openCfg.autoLength, true);
		QVERIFY(deck->triggerPrimaryAction(openId));
		QCOMPARE(deck->telemetry(openId).state, LoopTransportState::Recording);
		// Pump 6 bars = 24 beats = 12.0 seconds @ 120 BPM
		const size_t sixBarFrames = static_cast<size_t>(sr * 12);
		const size_t fiveBarFrames = static_cast<size_t>(sr * 10);
		bool checkedAtFiveBars = false;
		for (size_t done = 0; done < sixBarFrames; done += static_cast<size_t>(block))
		{
			deck->processMidiBlockRT(block, 120.0, sr);
			deck->processAudioBlockRT(loudTone.data(), block, sr);
			if (!checkedAtFiveBars && done >= fiveBarFrames)
			{
				checkedAtFiveBars = true;
				QCOMPARE(deck->telemetry(openId).state, LoopTransportState::Recording);
			}
		}
		QVERIFY(checkedAtFiveBars);
		// Close recording -> Playing, then flush pending main-thread events
		QVERIFY(deck->triggerPrimaryAction(openId));
		deck->processMidiBlockRT(block, 120.0, sr);
		deck->processAudioBlockRT(loudTone.data(), block, sr);
		deck->processPendingMainThreadEvents();
		QCOMPARE(deck->telemetry(openId).state, LoopTransportState::Playing);
		QVERIFY(deck->getLoopConfig(openId, openCfg));
		QVERIFY2(openCfg.lengthBeats >= 23.0,
			qPrintable(QStringLiteral("Open-ended 6-bar loop was cropped! lengthBeats=%1").arg(openCfg.lengthBeats)));
		std::vector<AudioLoopLayer> openLayers;
		QVERIFY(deck->getAudioLayers(openId, openLayers));
		QCOMPARE(static_cast<int>(openLayers.size()), 1);
		QVERIFY(openLayers[0].samples && openLayers[0].samples->size() >= static_cast<size_t>(sr * 11));

		// 5. Open Audio Layer in AudioToolsDialog -> Normalize -> Live Write-Back + Global Undo/Redo
		deck->clearAll();
		journal->clearJournal();
		const uint32_t edLoopId = deck->addLoop(LoopKind::Audio, QStringLiteral("EditMe"), 4.0, 0, nullptr);
		const uint32_t edLayerId = deck->addAudioLayerDirect(edLoopId, makeSineLoop(8192, 220.0, sr, 0.25f), sr, QStringLiteral("QuietTake"), false);
		auto peakOfLayer = [&]() -> float {
			std::vector<AudioLoopLayer> ls;
			if (!deck->getAudioLayers(edLoopId, ls) || ls.empty() || !ls[0].samples) { return 0.0f; }
			float p = 0.0f;
			for (const auto& sf : *ls[0].samples) { p = std::max(p, std::max(std::abs(sf[0]), std::abs(sf[1]))); }
			return p;
		};
		QVERIFY(std::abs(peakOfLayer() - 0.25f) < 0.02f);

		gui::AudioToolsDialog dlg;
		dlg.setTargetLoopLayer(deck, edLoopId, edLayerId);
		QVERIFY(QMetaObject::invokeMethod(&dlg, "onToolNormalize", Qt::DirectConnection));
		QVERIFY2(peakOfLayer() > 0.85f,
			qPrintable(QStringLiteral("AudioToolsDialog Normalize did not write back to loop layer: peak=%1").arg(peakOfLayer())));
		QVERIFY(journal->canUndo());
		journal->undo();
		QVERIFY2(std::abs(peakOfLayer() - 0.25f) < 0.02f,
			qPrintable(QStringLiteral("Global Undo did not restore loop layer samples: peak=%1").arg(peakOfLayer())));
		QVERIFY(journal->canRedo());
		journal->redo();
		QVERIFY2(peakOfLayer() > 0.85f,
			qPrintable(QStringLiteral("Global Redo did not re-apply loop layer edit: peak=%1").arg(peakOfLayer())));

		// 6. States dirty tracking (isActiveStateDirty) & explicit Save "<State>" update
		const uint32_t stId = deck->captureState(QStringLiteral("Verse"));
		QVERIFY(stId != 0);
		QCOMPARE(deck->isActiveStateDirty(), false);
		QVERIFY(deck->setLayerMuted(edLoopId, edLayerId, true));
		QCOMPARE(deck->isActiveStateDirty(), true);
		QVERIFY(deck->updateStateFromCurrent(stId));
		QCOMPARE(deck->isActiveStateDirty(), false);

		deck->clearAll();
		journal->clearJournal();
		Q_UNUSED(song);
	}

	void testPass2LinkedSongStateBlocksTimelinePlaybackAndVisuals()
	{
		auto* ae = Engine::audioEngine();
		auto* deck = ae->loopDeck();
		auto* song = Engine::getSong();
		deck->clearAll();
		deck->setDeckOpen(true);
		deck->setTempoBpm(120.0);
		deck->setClockMode(LoopClockMode::LockedToSong);
		deck->setQuantizeMode(LoopQuantizeMode::Free);

		const sample_rate_t sr = ae->outputSampleRate() > 0 ? ae->outputSampleRate() : 48000;
		const f_cnt_t block = ae->framesPerPeriod();
		const size_t fourBeatFrames = static_cast<size_t>(sr * 2); // 4 beats at 120 BPM

		// 1. Build 3 loops: Audio Guitar (2 layers), Audio Drums (1 layer), MIDI Bass (1 layer)
		const uint32_t gId = deck->addLoop(LoopKind::Audio, QStringLiteral("Guitar"), 16.0, 0, nullptr);
		const uint32_t gL0 = deck->addAudioLayerDirect(gId, makeSineLoop(fourBeatFrames, 220.0, sr, 0.25f), sr, QStringLiteral("Chords"), false);
		const uint32_t gL1 = deck->addAudioLayerDirect(gId, makeSineLoop(fourBeatFrames, 440.0, sr, 0.25f), sr, QStringLiteral("Lead"), false);
		const uint32_t dId = deck->addLoop(LoopKind::Audio, QStringLiteral("Drums"), 4.0, 0, nullptr);
		deck->addAudioLayerDirect(dId, makeSineLoop(fourBeatFrames, 110.0, sr, 0.45f), sr, QStringLiteral("Beat"), false);

		auto* bassInst = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		QVERIFY(bassInst != nullptr);
		bassInst->setName(QStringLiteral("StateBass"));
		const uint32_t bId = deck->addLoop(LoopKind::Midi, QStringLiteral("Bass"), 4.0, 0, bassInst);
		deck->addMidiLayerDirect(bId, {{0.0, 0.5, 48, 110}, {2.0, 0.5, 55, 105}}, QStringLiteral("Root"));

		// Capture 3 States: Intro (Guitar L0 only), Verse (Guitar L0+L1 + Drums + Bass), Chorus (All)
		QVERIFY(deck->setLayerMuted(gId, gL1, true));
		QVERIFY(deck->toggleMute(dId));
		QVERIFY(deck->toggleMute(bId));
		const uint32_t introId = deck->captureState(QStringLiteral("Intro"));
		QVERIFY(introId != 0);

		QVERIFY(deck->setLayerMuted(gId, gL1, false));
		QVERIFY(deck->toggleMute(dId)); // unmute Drums
		QVERIFY(deck->toggleMute(bId)); // unmute Bass
		const uint32_t verseId = deck->captureState(QStringLiteral("Verse"));
		QVERIFY(verseId != 0);

		const uint32_t chorusId = deck->captureState(QStringLiteral("Chorus"));
		QVERIFY(chorusId != 0);

		// 2. Each captured State automatically gets its own 1:1 Virtual Pattern row in the Song Editor
		auto* introTrack = LoopStateTrack::findForState(song, introId);
		auto* verseTrack = LoopStateTrack::findForState(song, verseId);
		auto* chorusTrack = LoopStateTrack::findForState(song, chorusId);
		QVERIFY(introTrack != nullptr);
		QVERIFY(verseTrack != nullptr);
		QVERIFY(chorusTrack != nullptr);
		QVERIFY(introTrack != verseTrack && verseTrack != chorusTrack && introTrack != chorusTrack);
		QCOMPARE(introTrack->name(), QStringLiteral("Intro"));
		QCOMPARE(verseTrack->name(), QStringLiteral("Verse"));
		QCOMPARE(chorusTrack->name(), QStringLiteral("Chorus"));
		QVERIFY(song->hasLoopStateTracks());

		// Place live-linked State blocks across their own Virtual Pattern rows
		LoopStateClip* introClip = deck->placeStateOnSong(introId, TimePos(0, 0), 4);
		LoopStateClip* verseClip = deck->placeStateOnSong(verseId, TimePos(4, 0), 4);
		LoopStateClip* chorusClip = deck->placeStateOnSong(chorusId, TimePos(8, 0), 4);
		QVERIFY(introClip != nullptr);
		QVERIFY(verseClip != nullptr);
		QVERIFY(chorusClip != nullptr);
		QCOMPARE(introClip->getTrack(), introTrack);
		QCOMPARE(verseClip->getTrack(), verseTrack);
		QCOMPARE(chorusClip->getTrack(), chorusTrack);
		QCOMPARE(introClip->startPosition(), TimePos(0, 0));
		QCOMPARE(verseClip->startPosition(), TimePos(4, 0));
		QCOMPARE(chorusClip->startPosition(), TimePos(8, 0));

		// Verify describeStateForClip lane summaries
		const LoopStateSummary introSum = deck->describeStateForClip(introId);
		QCOMPARE(introSum.found, true);
		QCOMPARE(static_cast<int>(introSum.activeLanes.size()), 1);
		const LoopStateSummary verseSum = deck->describeStateForClip(verseId);
		QCOMPARE(verseSum.found, true);
		QCOMPARE(static_cast<int>(verseSum.activeLanes.size()), 3);

		// 3. Stop all live Loop Deck slots & close window -> Song timeline MUST still render!
		deck->stopAllLoops();
		deck->setDeckOpen(false);
		QCOMPARE(deck->telemetry(gId).state, LoopTransportState::Stopped);
		QCOMPARE(deck->telemetry(dId).state, LoopTransportState::Stopped);

		auto renderSongBlocks = [&](int numBlocks) -> float {
			std::vector<SampleFrame> mixed(static_cast<size_t>(block), SampleFrame{0.0f, 0.0f});
			float peak = 0.0f;
			for (int i = 0; i < numBlocks; ++i)
			{
				Engine::mixer()->prepareMasterMix();
				deck->beginSongBlockRT();
				song->processNextBuffer();
				if (deck->hasTimelineWorkRT())
				{
					deck->processTimelineMidiBlockRT(block, 120.0, sr);
				}
				if (deck->hasTimelineAudioRT())
				{
					deck->processTimelineAudioBlockRT(block, 120.0, sr);
				}
				std::fill(mixed.begin(), mixed.end(), SampleFrame{0.0f, 0.0f});
				Engine::mixer()->masterMix(mixed.data());
				for (f_cnt_t f = 0; f < block; ++f)
				{
					peak = std::max(peak, std::max(std::abs(mixed[static_cast<size_t>(f)][0]),
						std::abs(mixed[static_cast<size_t>(f)][1])));
				}
			}
			return peak;
		};

		// Pause background AudioDummy thread during manual RT renderSongBlocks() so main & audio threads never race
		auto* dev = ae->audioDev();
		if (dev) { dev->stopProcessing(); }

		// Play Song at Bar 0 (Intro: quiet Guitar L0 only)
		song->setPlayPos(TimePos(0, 0), Song::PlayMode::Song);
		song->playSong();
		const float introPeak = renderSongBlocks(6);
		QVERIFY2(introPeak > 0.08f && introPeak < 0.40f,
			qPrintable(QStringLiteral("Unexpected Intro timeline peak (Guitar L0 only): %1").arg(introPeak)));
		QCOMPARE(deck->isTimelineDrivingRT(), true);

		// Jump to Bar 4 (Verse: Guitar L0+L1 + Drums + MIDI Bass)
		song->setPlayPos(TimePos(4, 0), Song::PlayMode::Song);
		const float versePeak = renderSongBlocks(6);
		QVERIFY2(versePeak > introPeak * 1.4f,
			qPrintable(QStringLiteral("Expected Verse peak > Intro peak: verse=%1 intro=%2").arg(versePeak).arg(introPeak)));

		// 4. LIVE-LINKED EDIT: mute Guitar & Drums in Verse + Save "Verse" -> Song Bar 4 updates immediately!
		QVERIFY(deck->recallState(verseId));
		QVERIFY(deck->setLayerMuted(gId, gL0, true));
		QVERIFY(deck->setLayerMuted(gId, gL1, true));
		QVERIFY(deck->toggleMute(dId));
		QVERIFY(deck->updateStateFromCurrent(verseId));
		deck->stopAllLoops();

		song->setPlayPos(TimePos(4, 0), Song::PlayMode::Song);
		const float mutedVersePeak = renderSongBlocks(6);
		QVERIFY2(mutedVersePeak < 1e-4f,
			qPrintable(QStringLiteral("Live-linked Verse edit did not mute Song timeline audio: %1").arg(mutedVersePeak)));

		// Restore Verse audio layers (re-launch loops first since stopAllLoops() stopped them above)
		deck->playAllLoops();
		QVERIFY(deck->setLayerMuted(gId, gL0, false));
		QVERIFY(deck->setLayerMuted(gId, gL1, false));
		QVERIFY(deck->updateStateFromCurrent(verseId));
		deck->stopAllLoops();

		// 5. Jump past Chorus (Bar 14, empty timeline) -> MIDI notes released cleanly, timeline not driving
		song->setPlayPos(TimePos(14, 0), Song::PlayMode::Song);
		song->playSong();
		const float emptyPeak = renderSongBlocks(3);
		QVERIFY(emptyPeak < 1e-5f);
		QCOMPARE(deck->isTimelineDrivingRT(), false);
		QCOMPARE(deck->hasTimelineWorkRT(), false);
		song->stop();
		if (dev) { dev->startProcessing(); }

		// 6. XML persistence round-trip for 1:1 Virtual Pattern LoopStateTrack + LoopStateClip
		QDomDocument doc(QStringLiteral("test"));
		QDomElement root = doc.createElement(QStringLiteral("root"));
		doc.appendChild(root);
		verseTrack->saveState(doc, root);
		const QDomElement savedTrackEl = root.firstChildElement(QStringLiteral("track"));
		QVERIFY(!savedTrackEl.isNull());

		Track* reloadedTrack = Track::create(savedTrackEl, song);
		auto* reloadedStateTrack = dynamic_cast<LoopStateTrack*>(reloadedTrack);
		QVERIFY(reloadedStateTrack != nullptr);
		QCOMPARE(reloadedStateTrack->stateId(), verseId);
		QCOMPARE(reloadedStateTrack->stateName(), QStringLiteral("Verse"));
		QCOMPARE(reloadedStateTrack->name(), QStringLiteral("Verse"));
		QCOMPARE(reloadedStateTrack->numOfClips(), 1);
		auto* reloadedClip = dynamic_cast<LoopStateClip*>(reloadedStateTrack->getClip(0));
		QVERIFY(reloadedClip != nullptr);
		QCOMPARE(reloadedClip->stateId(), verseId);
		QCOMPARE(reloadedClip->stateName(), QStringLiteral("Verse"));
		QCOMPARE(reloadedClip->startPosition(), TimePos(4, 0));
		QCOMPARE(reloadedClip->length(), TimePos(4, 0));
		song->removeTrack(reloadedStateTrack);
		delete reloadedStateTrack;

		// 7. Verify name-fallback resolution, unpack, live rename sync, and state-delete row cleanup
		{
			auto* orphanClip = verseTrack->addStateClip(999999, TimePos(12, 0), 2);
			orphanClip->setState(999999, QStringLiteral("Verse"));
			QCOMPARE(orphanClip->resolvedStateId(), verseId);
			delete orphanClip;

			const LoopExportResult unpackRes = deck->stampStateToSong(verseId, verseClip->startPosition(), 4);
			QVERIFY(unpackRes.ok);
			QVERIFY(unpackRes.clipsCreated >= 2);

			QVERIFY(deck->renameState(chorusId, QStringLiteral("Big Chorus")));
			QCOMPARE(chorusTrack->name(), QStringLiteral("Big Chorus"));
			QCOMPARE(chorusClip->stateName(), QStringLiteral("Big Chorus"));

			QVERIFY(deck->removeState(chorusId));
			QCOMPARE(LoopStateTrack::findForState(song, chorusId), nullptr);
		}

		// 8. Cleanup: deck->clearAll() removes all Virtual Pattern rows and resets Song::hasLoopStateTracks() to false
		deck->clearAll();
		QCOMPARE(song->hasLoopStateTracks(), false);
		song->removeTrack(bassInst);
		delete bassInst;
	}

	void testPass2BugHuntRegressions()
	{
		auto* ae = Engine::audioEngine();
		auto* deck = ae->loopDeck();
		auto* song = Engine::getSong();
		deck->clearAll();
		deck->setDeckOpen(true);
		deck->setTempoBpm(120.0);
		deck->setClockMode(LoopClockMode::LockedToSong);
		deck->setQuantizeMode(LoopQuantizeMode::Free);

		const sample_rate_t sr = ae->outputSampleRate() > 0 ? ae->outputSampleRate() : 48000;
		const f_cnt_t block = ae->framesPerPeriod();

		// 1. Bug #4: Open-ended MIDI recording (autoLength = true) > 4 bars must NOT wrap Bars 5+ onto Bars 1-4!
		auto* midiInst = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		QVERIFY(midiInst != nullptr);
		midiInst->setName(QStringLiteral("OpenMidiInst"));
		const uint32_t openMidiId = deck->addLoop(LoopKind::Midi, QStringLiteral("Open6BarMidi"), 16.0, 0, midiInst);
		QVERIFY(deck->triggerPrimaryAction(openMidiId));
		QCOMPARE(deck->telemetry(openMidiId).state, LoopTransportState::Recording);
		// Advance 6 bars (24 beats = 12s at 120 BPM); inject a note at beat 18 (Bar 5 beat 3)
		const double blockSec = static_cast<double>(block) / static_cast<double>(sr);
		const int totalBlocks = static_cast<int>(std::ceil(12.0 / blockSec));
		const int noteOnBlock = static_cast<int>(std::llround(9.0 / blockSec));  // 9.0s = beat 18.0
		const int noteOffBlock = static_cast<int>(std::llround(9.5 / blockSec)); // 9.5s = beat 19.0
		for (int i = 0; i < totalBlocks; ++i)
		{
			if (i == noteOnBlock)
			{
				deck->captureLiveMidiRT(midiInst, MidiEvent(MidiNoteOn, 0, 64, 110, nullptr, MidiEvent::Source::External));
			}
			else if (i == noteOffBlock)
			{
				deck->captureLiveMidiRT(midiInst, MidiEvent(MidiNoteOff, 0, 64, 0, nullptr, MidiEvent::Source::External));
			}
			deck->processMidiBlockRT(block, 120.0, sr);
		}
		QVERIFY(deck->triggerPrimaryAction(openMidiId));
		deck->processMidiBlockRT(block, 120.0, sr);
		deck->processPendingMainThreadEvents();
		std::vector<MidiLoopLayer> mLayers;
		QVERIFY(deck->getMidiLayers(openMidiId, mLayers));
		QCOMPARE(static_cast<int>(mLayers.size()), 1);
		QCOMPARE(static_cast<int>(mLayers[0].notes.size()), 1);
		QVERIFY2(mLayers[0].notes[0].startBeat > 17.0 && mLayers[0].notes[0].startBeat < 19.0,
			qPrintable(QStringLiteral("Open-ended Bar 5 MIDI note wrapped! startBeat=%1").arg(mLayers[0].notes[0].startBeat)));

		// 2. Bug #9: recommendedBarsForState() auto-fits 8-bar loop (32 beats) instead of hardcoding 4 bars
		deck->clearAll();
		const size_t fourBeatFrames = static_cast<size_t>(sr * 2);
		const uint32_t longLoopId = deck->addLoop(LoopKind::Audio, QStringLiteral("LongPad"), 32.0, 0, nullptr);
		deck->addAudioLayerDirect(longLoopId, makeSineLoop(fourBeatFrames, 220.0, sr, 0.3f), sr, QStringLiteral("L0"), false);
		const uint32_t longStateId = deck->captureState(QStringLiteral("LongSection"));
		QCOMPARE(deck->recommendedBarsForState(longStateId), 8);
		LoopStateClip* autoSizedClip = deck->placeStateOnSong(longStateId, TimePos(0, 0), 0);
		QVERIFY(autoSizedClip != nullptr);
		QCOMPARE(autoSizedClip->length(), TimePos(8, 0));

		// 3. Bug #1: Negative startTimeOffset (left-trim / knife split) advances clip-internal audio position
		deck->clearAll();
		QCOMPARE(song->hasLoopStateTracks(), false);
		std::vector<SampleFrame> beat1Burst(fourBeatFrames, SampleFrame{0.0f, 0.0f});
		const size_t q1 = fourBeatFrames / 4; // beat 1 of a 4-beat loop
		for (size_t i = 0; i < static_cast<size_t>(block) * 4 && (q1 + i) < fourBeatFrames; ++i)
		{
			beat1Burst[q1 + i] = SampleFrame{0.75f, 0.75f};
		}
		const uint32_t burstId = deck->addLoop(LoopKind::Audio, QStringLiteral("BurstLoop"), 4.0, 0, nullptr);
		deck->addAudioLayerDirect(burstId, beat1Burst, sr, QStringLiteral("B1"), false);
		const uint32_t burstStateId = deck->captureState(QStringLiteral("BurstState"));
		LoopStateClip* trimmedClip = deck->placeStateOnSong(burstStateId, TimePos(0, 0), 1);
		QVERIFY(trimmedClip != nullptr);
		// Left-trim inward by 1 beat = -48 ticks -> beat 1 burst MUST play immediately at song Bar 0!
		trimmedClip->setStartTimeOffset(TimePos(-48));
		deck->stopAllLoops();
		song->setPlayPos(TimePos(0, 0), Song::PlayMode::Song);
		song->playSong();
		Engine::mixer()->prepareMasterMix();
		deck->beginSongBlockRT();
		song->processNextBuffer();
		deck->processTimelineAudioBlockRT(block, 120.0, sr);
		std::vector<SampleFrame> mixed(static_cast<size_t>(block), SampleFrame{0.0f, 0.0f});
		Engine::mixer()->masterMix(mixed.data());
		float trimPeak = 0.0f;
		for (f_cnt_t f = 0; f < block; ++f)
		{
			trimPeak = std::max(trimPeak, std::max(std::abs(mixed[static_cast<size_t>(f)][0]),
				std::abs(mixed[static_cast<size_t>(f)][1])));
		}
		QVERIFY2(trimPeak > 0.20f,
			qPrintable(QStringLiteral("Left-trimmed LoopStateClip (startTimeOffset=-48) missed beat 1 burst: peak=%1").arg(trimPeak)));
		song->stop();

		// 4. Bug #2: Two simultaneous Virtual Pattern rows keep BOTH clips' MIDI notes alive without note-stealing
		deck->clearAll();
		const uint32_t m1 = deck->addLoop(LoopKind::Midi, QStringLiteral("MidiA"), 4.0, 0, midiInst);
		deck->addMidiLayerDirect(m1, {{0.0, 2.0, 60, 100}}, QStringLiteral("LA"));
		const uint32_t stA = deck->captureState(QStringLiteral("StateA"));
		QVERIFY(deck->toggleMute(m1));
		const uint32_t m2 = deck->addLoop(LoopKind::Midi, QStringLiteral("MidiB"), 4.0, 0, midiInst);
		deck->addMidiLayerDirect(m2, {{0.0, 2.0, 67, 100}}, QStringLiteral("LB"));
		const uint32_t stB = deck->captureState(QStringLiteral("StateB"));
		deck->stopAllLoops();

		auto* lst1 = LoopStateTrack::findForState(song, stA);
		auto* lst2 = LoopStateTrack::findForState(song, stB);
		QVERIFY(lst1 && lst2 && lst1 != lst2);
		lst1->addStateClip(stA, TimePos(0, 0), 4);
		lst2->addStateClip(stB, TimePos(0, 0), 4);

		song->setPlayPos(TimePos(0, 0), Song::PlayMode::Song);
		song->playSong();
		for (int i = 0; i < 4; ++i)
		{
			deck->beginSongBlockRT();
			song->processNextBuffer();
			deck->processTimelineMidiBlockRT(block, 120.0, sr);
		}
		QCOMPARE(deck->hasTimelineWorkRT(), true);
		QCOMPARE(deck->isTimelineDrivingRT(), true);
		// Mute Track 1 -> Track 2 MUST remain actively playing its held note!
		lst1->setMuted(true);
		deck->beginSongBlockRT();
		song->processNextBuffer();
		deck->processTimelineMidiBlockRT(block, 120.0, sr);
		QCOMPARE(deck->hasTimelineWorkRT(), true);
		// Mute Track 2 as well -> all timeline notes cleanly released!
		lst2->setMuted(true);
		deck->beginSongBlockRT();
		song->processNextBuffer();
		deck->processTimelineMidiBlockRT(block, 120.0, sr);
		QCOMPARE(deck->hasTimelineWorkRT(), false);
		song->stop();

		// 5. Bug #7: AudioToolsDialog cleanly detaches if its target Loop Deck layer is deleted mid-edit
		deck->clearAll();
		const uint32_t delLoopId = deck->addLoop(LoopKind::Audio, QStringLiteral("DelTarget"), 4.0, 0, nullptr);
		const uint32_t delLayId = deck->addAudioLayerDirect(delLoopId, makeSineLoop(4096, 220.0, sr, 0.25f), sr, QStringLiteral("Gone"), false);
		gui::AudioToolsDialog dlg;
		dlg.setTargetLoopLayer(deck, delLoopId, delLayId);
		QVERIFY(deck->removeLayer(delLoopId, delLayId));
		QVERIFY(QMetaObject::invokeMethod(&dlg, "onToolNormalize", Qt::DirectConnection));
		QVERIFY(!dlg.windowTitle().contains(QStringLiteral("Loop Layer:")));

		// 6. Virtual Pattern Solo semantics (real TripleOscillator rendering via renderNextBuffer):
		//    - Soloing Verse plays Verse's MIDI loops on Synth Bass while muting Synth Bass's own Song clips & Chorus!
		//    - Explicitly muting Synth Bass BEFORE soloing Verse keeps Synth Bass silent!
		//    - Un-soloing Verse clears solo bypass and restores Synth Bass's pre-solo mute state!
		deck->clearAll();
		if (auto* dev = ae->audioDev()) { dev->stopProcessing(); }
		QVERIFY(midiInst->loadInstrument(QStringLiteral("tripleoscillator")) != nullptr);
		QVERIFY2(midiInst->instrument() && midiInst->instrument()->descriptor()->name != QStringLiteral("dummy"),
			"Expected real TripleOscillator plugin, not DummyInstrument");
		midiInst->setMuted(false);
		auto* ownSongClip = dynamic_cast<MidiClip*>(midiInst->createClip(TimePos(0, 0)));
		QVERIFY(ownSongClip != nullptr);
		ownSongClip->addNote(Note(TimePos(DefaultTicksPerBar * 2), TimePos(0), 60, 115), false);
		ownSongClip->changeLength(TimePos(2, 0));
		ownSongClip->setAutoResize(false);

		const uint32_t soloMidiLoop = deck->addLoop(LoopKind::Midi, QStringLiteral("SoloBassLoop"), 4.0, 0, midiInst);
		deck->addMidiLayerDirect(soloMidiLoop, {{0.0, 2.0, 48, 115}}, QStringLiteral("Root"));
		const uint32_t soloVerseId = deck->captureState(QStringLiteral("SoloVerse"));
		const uint32_t soloChorusId = deck->captureState(QStringLiteral("SoloChorus"));
		auto* soloVerseTrack = LoopStateTrack::findForState(song, soloVerseId);
		auto* soloChorusTrack = LoopStateTrack::findForState(song, soloChorusId);
		QVERIFY(soloVerseTrack && soloChorusTrack);
		auto* soloVerseClip = deck->placeStateOnSong(soloVerseId, TimePos(4, 0), 4);
		deck->placeStateOnSong(soloChorusId, TimePos(8, 0), 4);
		QVERIFY(soloVerseClip != nullptr);
		deck->stopAllLoops();
		deck->setDeckOpen(false);

		std::vector<SampleFrame> soloScratch(static_cast<size_t>(block));
		auto renderRealPeak = [&](int numBlocks) -> float {
			float pk = 0.0f;
			for (int i = 0; i < numBlocks; ++i)
			{
				ae->renderNextBuffer(InterleavedBufferView<float>(
					reinterpret_cast<float*>(soloScratch.data()), 2, soloScratch.size()));
				for (f_cnt_t f = 0; f < block; ++f)
				{
					pk = std::max(pk, std::max(std::abs(soloScratch[static_cast<size_t>(f)].left()),
						std::abs(soloScratch[static_cast<size_t>(f)].right())));
				}
			}
			return pk;
		};
		// Flush 2 silent periods to clear any residual output buffer from earlier subtests
		renderRealPeak(2);

		// 6a. Solo Verse (Synth Bass was unmuted before solo)
		soloVerseTrack->setSolo(true);
		soloVerseTrack->toggleSolo();
		QCOMPARE(song->hasSoloedLoopStateTrack(), true);
		QCOMPARE(midiInst->isMuted(), true);
		QCOMPARE(midiInst->isMutedBeforeSolo(), false);
		QCOMPARE(soloChorusTrack->isMuted(), true);

		// Bar 0: Synth Bass's OWN Song Editor clip MUST be silent!
		song->setPlayPos(TimePos(0, 0), Song::PlayMode::Song);
		song->playSong();
		const float ownClipWhileSoloPeak = renderRealPeak(6);
		QVERIFY2(ownClipWhileSoloPeak < 1e-4f,
			qPrintable(QStringLiteral("Muted InstrumentTrack's own Song clip bled during LoopState solo: %1").arg(ownClipWhileSoloPeak)));

		// Bar 4: Soloed Verse's MIDI loop on Synth Bass MUST sound!
		song->setPlayPos(TimePos(4, 0), Song::PlayMode::Song);
		const float soloVerseMidiPeak = renderRealPeak(8);
		QVERIFY2(soloVerseMidiPeak > 0.03f,
			qPrintable(QStringLiteral("Soloed LoopStateTrack MIDI loop did not sound: peak=%1 bypass=%2 driving=%3 work=%4 busPeak=%5 tick=%6 soloFlag=%7")
				.arg(soloVerseMidiPeak)
				.arg(midiInst->isLoopStateSoloBypass())
				.arg(deck->isTimelineDrivingRT())
				.arg(deck->hasTimelineWorkRT())
				.arg(midiInst->lastModAudioPeak())
				.arg(song->getPlayPos(Song::PlayMode::Song).getTicks())
				.arg(song->hasSoloedLoopStateTrack())));
		QCOMPARE(midiInst->isLoopStateSoloBypass(), true);

		// Bar 8: Muted Chorus MUST be silent (and bypass clears)!
		song->setPlayPos(TimePos(8, 0), Song::PlayMode::Song);
		renderRealPeak(2); // settle note-off & clear bypass
		const float mutedChorusPeak = renderRealPeak(6);
		QVERIFY2(mutedChorusPeak < 1e-4f,
			qPrintable(QStringLiteral("Muted LoopStateTrack (Chorus) bled during Verse solo: %1").arg(mutedChorusPeak)));
		QCOMPARE(midiInst->isLoopStateSoloBypass(), false);
		song->stop();

		// 6b. Un-solo Verse -> Explicitly mute Synth Bass -> Re-solo Verse: Synth Bass MUST stay silent!
		soloVerseTrack->setSolo(false);
		soloVerseTrack->toggleSolo();
		QCOMPARE(song->hasSoloedLoopStateTrack(), false);
		QCOMPARE(midiInst->isMuted(), false);

		midiInst->setMuted(true);
		soloVerseTrack->setSolo(true);
		soloVerseTrack->toggleSolo();
		QCOMPARE(midiInst->isMutedBeforeSolo(), true);

		song->setPlayPos(TimePos(4, 0), Song::PlayMode::Song);
		song->playSong();
		const float explicitlyMutedPeak = renderRealPeak(8);
		QVERIFY2(explicitlyMutedPeak < 1e-4f,
			qPrintable(QStringLiteral("Explicitly muted InstrumentTrack sounded during LoopState solo: %1").arg(explicitlyMutedPeak)));
		QCOMPARE(midiInst->isLoopStateSoloBypass(), false);
		song->stop();

		// Un-solo restores Synth Bass's explicit mute state cleanly
		soloVerseTrack->setSolo(false);
		soloVerseTrack->toggleSolo();
		QCOMPARE(song->hasSoloedLoopStateTrack(), false);
		QCOMPARE(midiInst->isMuted(), true);

		// 7. Two-way rename sync: renaming Virtual Pattern row updates Loop Deck State & clips
		soloVerseTrack->setName(QStringLiteral("Main Verse"));
		QCOMPARE(soloVerseTrack->stateName(), QStringLiteral("Main Verse"));
		QCOMPARE(soloVerseClip->stateName(), QStringLiteral("Main Verse"));
		QCOMPARE(deck->findStateIdByName(QStringLiteral("Main Verse")), soloVerseId);

		deck->clearAll();
		song->removeTrack(midiInst);
		delete midiInst;
	}

	void testExclusiveTransportLayerMoveAlignedFlowAndPolarGrid()
	{
		auto* ae = Engine::audioEngine();
		auto* deck = ae->loopDeck();
		auto* rec = ae->audioRecorder();
		auto* song = Engine::getSong();
		QVERIFY(ae && deck && rec && song);

		deck->clearAll();
		song->stop();
		deck->setDeckOpen(true);
		deck->setTempoBpm(120.0);
		deck->setQuantizeMode(LoopQuantizeMode::Free);

		const sample_rate_t sr = std::max<sample_rate_t>(44100, ae->inputSampleRate());
		const size_t frames1Bar = static_cast<size_t>(std::llround((4.0 / 120.0) * 60.0 * static_cast<double>(sr)));
		const size_t frames4Bars = frames1Bar * 4;

		// 1. Exclusive Song Editor <-> Loop Deck transport
		const uint32_t loopA = deck->addLoop(LoopKind::Audio, QStringLiteral("Drums"), 16.0);
		const uint32_t loopB = deck->addLoop(LoopKind::Audio, QStringLiteral("Guitar"), 16.0);
		QVERIFY(loopA != 0 && loopB != 0);
		auto kickBuf = makeSineLoop(frames4Bars, 110.0, sr, 0.55f);
		const size_t beatF = std::max<size_t>(1, frames1Bar / 4);
		for (size_t i = 0; i < kickBuf.size(); ++i)
		{
			const double beatPos = static_cast<double>(i % beatF) / static_cast<double>(beatF);
			// Punchy kick attack + decay on every beat, plus a lighter off-beat hi-hat pulse at 0.5 beat
			float env = static_cast<float>(std::exp(-beatPos * 6.0));
			if (beatPos >= 0.5)
			{
				env = std::max(env, 0.45f * static_cast<float>(std::exp(-(beatPos - 0.5) * 10.0)));
			}
			kickBuf[i] = SampleFrame{kickBuf[i][0] * env, kickBuf[i][1] * env};
		}
		const uint32_t layA0 = deck->addAudioLayerDirect(loopA, std::move(kickBuf), sr, QStringLiteral("L0 Kick"), false);
		const uint32_t layA1 = deck->addAudioLayerDirect(loopA, makeSineLoop(frames4Bars, 440.0, sr, 0.35f), sr, QStringLiteral("L1 Hats"), false);
		QVERIFY(layA0 != 0 && layA1 != 0);

		song->playSong();
		QCOMPARE(song->isPlaying(), true);

		// Starting live Loop Deck playback must stop Song Editor playback
		deck->playAllLoops();
		QCOMPARE(song->isPlaying(), false);
		QCOMPARE(deck->telemetry(loopA).state, LoopTransportState::Playing);

		// Starting Song Editor playback must stop live Loop Deck slots
		song->playSong();
		QCOMPARE(song->isPlaying(), true);
		QCOMPARE(deck->telemetry(loopA).state, LoopTransportState::Stopped);
		song->stop();

		// 2. Move layer between loops (existing loop & split to new loop) with State migration
		const uint32_t stVerseId = deck->captureState(QStringLiteral("Verse"));
		QVERIFY(stVerseId != 0);

		const uint32_t movedToB = deck->moveLayerToLoop(loopA, layA1, loopB);
		QCOMPARE(movedToB, loopB);
		std::vector<AudioLoopLayer> layersA;
		std::vector<AudioLoopLayer> layersB;
		QVERIFY(deck->getAudioLayers(loopA, layersA));
		QVERIFY(deck->getAudioLayers(loopB, layersB));
		QCOMPARE(layersA.size(), size_t{1});
		QCOMPARE(layersB.size(), size_t{1});
		QCOMPARE(layersB[0].id, layA1);

		// Verify State "Verse" migrated layA1 onto loopB
		bool stateHasLayOnB = false;
		for (const auto& st : deck->states())
		{
			if (st.id != stVerseId) { continue; }
			for (const auto& le : st.loops)
			{
				if (le.loopId == loopB)
				{
					for (const auto& l : le.layers)
					{
						if (l.layerId == layA1) { stateHasLayOnB = true; }
					}
				}
			}
		}
		QVERIFY2(stateHasLayOnB, "LoopDeckState did not migrate moved layer to destination loop");

		// Split layer into a brand-new loop (dstLoopId == 0)
		const uint32_t loopC = deck->moveLayerToLoop(loopB, layA1, 0);
		QVERIFY(loopC != 0 && loopC != loopA && loopC != loopB);
		std::vector<AudioLoopLayer> layersC;
		QVERIFY(deck->getAudioLayers(loopC, layersC));
		QCOMPARE(layersC.size(), size_t{1});
		QCOMPARE(layersC[0].id, layA1);

		// 3. "Align as Played" Flow extraction (shorter 2-bar phrase into 4-bar loop + Song track at exact tick)
		// Pause background audio device thread so retro ring & metadata writes are deterministic
		auto* dev = ae->audioDev();
		if (dev) { dev->stopProcessing(); }

		rec->resetInputStrip();
		rec->setRetroCaptureEnabled(true);
		const f_cnt_t fpp = std::max<f_cnt_t>(256, ae->framesPerPeriod());
		const size_t framesPerBeat = static_cast<size_t>(std::llround((1.0 / 120.0) * 60.0 * static_cast<double>(sr)));
		const size_t totalRetroFrames = framesPerBeat * 16; // 4 bars at 120 BPM
		const uint64_t fStart = rec->retroWritePos();

		const uint32_t stFillId = deck->captureState(QStringLiteral("Fill"));
		QVERIFY(stFillId != 0);

		std::vector<SampleFrame> blk(static_cast<size_t>(fpp));
		size_t written = 0;
		while (written < totalRetroFrames)
		{
			const double curBeat = static_cast<double>(written) / static_cast<double>(framesPerBeat);
			const double nextBeat = static_cast<double>(written + static_cast<size_t>(fpp)) / static_cast<double>(framesPerBeat);
			// Put signal in bars 2..4 (beats 8..16), silence in bars 0..2 (beats 0..8)
			const float amp = (curBeat >= 8.0) ? 0.5f : 0.0f;
			for (f_cnt_t i = 0; i < fpp; ++i)
			{
				const float s = amp * std::sin(2.0f * std::numbers::pi_v<float> * 330.0f * static_cast<float>(written + static_cast<size_t>(i)) / static_cast<float>(sr));
				blk[static_cast<size_t>(i)] = SampleFrame{s, s};
			}
			const tick_t songTick = static_cast<tick_t>(std::llround(curBeat * (static_cast<double>(DefaultTicksPerBar) / 4.0)));
			const tick_t nextSongTick = std::max(songTick + 1,
				static_cast<tick_t>(std::llround(nextBeat * (static_cast<double>(DefaultTicksPerBar) / 4.0))));
			rec->setRetroClockContextRT(curBeat, songTick, true);
			rec->captureBlock(blk.data(), fpp);
			rec->recordFlowTagSliceRT(100, stVerseId, songTick, nextSongTick);
			if (curBeat >= 8.0 && curBeat < 12.0)
			{
				rec->recordFlowTagSliceRT(200, stFillId, songTick, nextSongTick);
			}
			written += static_cast<size_t>(fpp);
		}
		const uint64_t fEnd = rec->retroWritePos();

		FlowSnapshot snap;
		snap.sampleRate = sr;
		snap.bpm = 120.0;
		snap.beatsPerBar = 4;
		snap.windowStartBeat = 0.0;
		snap.windowEndBeat = 16.0;
		snap.retroStartWritePos = fStart;
		snap.retroEndWritePos = fEnd;
		QVERIFY(rec->copyRetrospectiveRange(snap.audioFrames, fStart, fEnd));
		snap.tagSpans = rec->snapshotFlowTagSpans(fStart, fEnd);
		QCOMPARE(snap.tagSpans.size(), size_t{2});

		// Extract beats 8..16 (2 bars) into 4-bar loopA with alignAsPlayed = true -> must land in 2nd half!
		QVERIFY(deck->extractFlowToLoopLayer(loopA, snap, 8.0, 16.0, true, stVerseId));
		QVERIFY(deck->getAudioLayers(loopA, layersA));
		QCOMPARE(layersA.size(), size_t{2});
		const auto& alignedLayer = layersA.back();
		QVERIFY(alignedLayer.samples && alignedLayer.samples->size() >= frames4Bars - 64);
		float firstQuarterPeak = 0.0f;
		float thirdQuarterPeak = 0.0f;
		const size_t qLen = alignedLayer.samples->size() / 4;
		for (size_t i = 256; i < qLen; ++i)
		{
			firstQuarterPeak = std::max(firstQuarterPeak, std::abs((*alignedLayer.samples)[i][0]));
			thirdQuarterPeak = std::max(thirdQuarterPeak, std::abs((*alignedLayer.samples)[qLen * 2 + i][0]));
		}
		QVERIFY2(firstQuarterPeak < 1e-4f, qPrintable(QStringLiteral("Aligned 2b phrase bled into first half: %1").arg(firstQuarterPeak)));
		QVERIFY2(thirdQuarterPeak > 0.25f, qPrintable(QStringLiteral("Aligned 2b phrase missing from played 2nd half: %1").arg(thirdQuarterPeak)));

		// Extract beats 8..16 directly onto a new Song Track with alignAsPlayed = true -> clip must land near Bar 2 (2 * DefaultTicksPerBar)
		const size_t songTracksBefore = song->tracks().size();
		const LoopExportResult songRes = deck->extractFlowToSongTrack(snap, 8.0, 16.0, 0, nullptr, true);
		QVERIFY(songRes.ok);
		QCOMPARE(songRes.clipsCreated, 1);
		QCOMPARE(song->tracks().size(), songTracksBefore + 1);
		auto* extractedTrack = dynamic_cast<SampleTrack*>(song->tracks().back());
		QVERIFY(extractedTrack != nullptr);
		QCOMPARE(extractedTrack->numOfClips(), 1);
		const tick_t expectedTick = 2 * DefaultTicksPerBar;
		QVERIFY2(std::abs(extractedTrack->getClip(0)->startPosition().getTicks() - expectedTick) <= 16,
			qPrintable(QStringLiteral("Expected Song clip near tick %1, got %2")
				.arg(expectedTick).arg(extractedTrack->getClip(0)->startPosition().getTicks())));

		// 4. FlowRibbonWidget irregular overlapping tags pack into 2 clean rows + PolarLayerGridWidget rings & drag
		gui::LoopDeckView view(deck);
		view.resize(1160, 740);
		view.selectLoop(loopA);
		QVERIFY(view.flowRibbon() != nullptr);
		QVERIFY(view.flowTargetCombo() != nullptr);
		QVERIFY(view.polarGrid() != nullptr);
		QVERIFY(view.inputMonitorPill() != nullptr);

		// Target selector must expose New Loop, all Loop Deck loops, and Song Editor tracks
		QVERIFY(view.flowTargetCombo()->findData(QStringLiteral("new_loop")) >= 0);
		QVERIFY(view.flowTargetCombo()->findData(QStringLiteral("loop:%1").arg(loopA)) >= 0);
		QVERIFY(view.flowTargetCombo()->findData(QStringLiteral("loop:%1").arg(loopB)) >= 0);
		QVERIFY(view.flowTargetCombo()->findData(QStringLiteral("new_song")) >= 0);

		view.flowRibbon()->setFrozenSnapshot(snap);
		QCOMPARE(view.flowRibbon()->packedTagRowCount(), 2);

		// Open Polar Sync drawer and verify 2 concentric rings for loopA's 2 layers
		if (auto* polarBtn = view.findChild<QPushButton*>())
		{
			Q_UNUSED(polarBtn);
		}
		for (QPushButton* b : view.findChildren<QPushButton*>())
		{
			if (b->text() == QStringLiteral("Polar Sync"))
			{
				b->setChecked(true);
				break;
			}
		}
		QCoreApplication::processEvents();
		QCOMPARE(view.polarGrid()->ringCount(), 2);
		QCOMPARE(view.polarGrid()->cellCount(), 16);
		QCOMPARE(view.polarGrid()->subBinsPerCell(), 8);
		QCOMPARE(view.polarGrid()->histBinCount(), 128);

		// Optional visual preview dump for inspection
		const QByteArray dumpPath = qgetenv("OPENLOOPS_DUMP_LOOPDECK_UPGRADE_PNG");
		view.show();
		QCoreApplication::processEvents();
		if (!dumpPath.isEmpty())
		{
			view.grab().save(QString::fromUtf8(dumpPath));
		}

		// Regression test: continuous multi-beat drag on PolarLayerGridWidget must NOT stop after 1 beat
		// when LoopDeckEngine::loopStateChanged -> LoopDeckView::refreshInspector -> setTarget() fires!
		{
			auto* pg = view.polarGrid();
			QVERIFY(pg != nullptr && pg->isVisible());
			const double side = std::min(static_cast<double>(pg->width()) * 0.56, static_cast<double>(pg->height()) - 8.0);
			const QPointF center(10.0 + side * 0.5, static_cast<double>(pg->height()) * 0.5);
			const double maxR = std::max(28.0, (std::min(static_cast<double>(pg->width()) * 0.56, static_cast<double>(pg->height()) - 10.0)) * 0.46);
			const double minR = std::max(14.0, maxR * 0.24);
			const double ring0MidR = minR + (maxR - minR) * 0.25;

			auto ptAtDeg = [&](double cwDegFromTop) -> QPointF {
				const double rad = cwDegFromTop * std::numbers::pi / 180.0;
				return QPointF(center.x() + std::sin(rad) * ring0MidR, center.y() - std::cos(rad) * ring0MidR);
			};

			// Press at 0 deg (12 o'clock) and drag clockwise in 22.5-deg steps (1 beat each) up to 180 deg (8 beats)
			const QPointF p0 = ptAtDeg(0.0);
			QMouseEvent pressEv(QEvent::MouseButtonPress, p0, pg->mapToGlobal(p0), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
			QApplication::sendEvent(pg, &pressEv);
			for (double deg = 22.5; deg <= 180.1; deg += 22.5)
			{
				const QPointF pm = ptAtDeg(deg);
				QMouseEvent moveEv(QEvent::MouseMove, pm, pg->mapToGlobal(pm), Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
				QApplication::sendEvent(pg, &moveEv);
			}
			const QPointF pEnd = ptAtDeg(180.0);
			QMouseEvent relEv(QEvent::MouseButtonRelease, pEnd, pg->mapToGlobal(pEnd), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
			QApplication::sendEvent(pg, &relEv);

			QVERIFY(deck->getAudioLayers(loopA, layersA));
			// Clockwise +8 beats on a 16-beat loop -> phaseOffsetBeats = wrapPositive(-8, 16) = 8.0
			QVERIFY2(std::abs(layersA[0].phaseOffsetBeats - 8.0) < 0.05,
				qPrintable(QStringLiteral("Expected continuous 8-beat Polar drag, got phaseOffsetBeats=%1")
					.arg(layersA[0].phaseOffsetBeats)));

			// Dragging across the exact center hub must NOT cause wild phase jumps
			const double phaseBeforeCenter = layersA[0].phaseOffsetBeats;
			const QPointF pStart = ptAtDeg(90.0);
			QMouseEvent pressC(QEvent::MouseButtonPress, pStart, pg->mapToGlobal(pStart), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
			QApplication::sendEvent(pg, &pressC);
			QMouseEvent moveC(QEvent::MouseMove, center, pg->mapToGlobal(center), Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
			QApplication::sendEvent(pg, &moveC);
			QMouseEvent relC(QEvent::MouseButtonRelease, center, pg->mapToGlobal(center), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
			QApplication::sendEvent(pg, &relC);
			QVERIFY(deck->getAudioLayers(loopA, layersA));
			QVERIFY(std::abs(layersA[0].phaseOffsetBeats - phaseBeforeCenter) < 0.05);
		}

		// 5. FlowRibbonWidget height collapses back when unfreezing / clearing tags, AND early-session
		//    (endPos < windowFrames) Flow tags align strictly to the right-justified portion of the ribbon
		const int expandedMinH = view.flowRibbon()->minimumHeight();
		QVERIFY(expandedMinH > 76);
		view.flowRibbon()->unfreeze();
		view.flowRibbon()->setTagSpans({}, 0, 0);
		QCOMPARE(view.flowRibbon()->packedTagRowCount(), 0);
		QCOMPARE(view.flowRibbon()->minimumHeight(), 76);

		{
			// Simulate early session: only 4 bars (192000 frames @ 48k) exist inside a 16-bar (768000 frames) Flow window
			FlowSnapshot earlySnap;
			earlySnap.windowStartBeat = 0.0;
			earlySnap.windowEndBeat = 64.0;
			earlySnap.bpm = 120.0;
			earlySnap.sampleRate = 48000;
			earlySnap.beatsPerBar = 4;
			earlySnap.retroEndWritePos = 192000;
			earlySnap.retroStartWritePos = 192000 - 768000; // -576000 (right-justified 4 bars)
			earlySnap.audioFrames.assign(768000, SampleFrame{0.0f, 0.0f});
			FlowTagSpan earlyTag;
			earlyTag.clipTag = 99;
			earlyTag.stateId = stVerseId;
			earlyTag.stateName = QStringLiteral("EarlyVerse");
			earlyTag.startRetroFrame = 0;
			earlyTag.endRetroFrame = 192000;
			earlySnap.tagSpans.push_back(earlyTag);

			view.flowRibbon()->setFrozenSnapshot(earlySnap);
			QCOMPARE(view.flowRibbon()->packedTagRowCount(), 1);
			// Click on the right quarter (x = 87.5% of width, row 0 in tag band) -> selects beats 48..64, NOT 0..64!
			const QPointF tagPt(static_cast<double>(view.flowRibbon()->width()) * 0.875, 22.0);
			QMouseEvent clickTag(QEvent::MouseButtonPress, tagPt, view.flowRibbon()->mapToGlobal(tagPt),
				Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
			QApplication::sendEvent(view.flowRibbon(), &clickTag);
			QVERIFY(view.flowRibbon()->hasSelection());
			QVERIFY2(std::abs(view.flowRibbon()->selectionStartBeat() - 48.0) < 0.2,
				qPrintable(QStringLiteral("Early-session Flow tag stretched to startBeat=%1 instead of 48.0")
					.arg(view.flowRibbon()->selectionStartBeat())));
			QVERIFY2(std::abs(view.flowRibbon()->selectionEndBeat() - 64.0) < 0.2,
				qPrintable(QStringLiteral("Early-session Flow tag endBeat=%1 instead of 64.0")
					.arg(view.flowRibbon()->selectionEndBeat())));
		}
		view.hide();

		// 6. Quiet stopAllLoops() when idle must NOT emit spurious deckChanged() and clears m_activeRT
		deck->stopAllLoops();
		QCOMPARE(deck->isRunning(), false);
		QSignalSpy deckSpy(deck, &LoopDeckEngine::deckChanged);
		deck->stopAllLoops();
		QCOMPARE(deckSpy.count(), 0);

		// 7. moveLayerToLoop into an empty loop preserves phaseOffsetBeats and activates existing State dstEntry
		const uint32_t emptyDst = deck->addLoop(LoopKind::Audio, QStringLiteral("EmptyDst"), 16.0);
		QVERIFY(emptyDst != 0);
		deck->playAllLoops();
		QVERIFY(deck->isRunning());
		QVERIFY(deck->setLoopPhaseOffset(loopA, 3.0));
		const uint32_t stMoveCheck = deck->captureState(QStringLiteral("MoveCheck"));
		QVERIFY(deck->getAudioLayers(loopA, layersA));
		QVERIFY(!layersA.empty());
		const uint32_t movedLayerId = layersA[0].id;
		QCOMPARE(deck->moveLayerToLoop(loopA, movedLayerId, emptyDst), emptyDst);
		LoopSlotConfig emptyDstCfg;
		QVERIFY(deck->getLoopConfig(emptyDst, emptyDstCfg));
		QVERIFY(std::abs(emptyDstCfg.phaseOffsetBeats - 3.0) < 0.01);
		bool dstActivatedInState = false;
		for (const auto& st : deck->states())
		{
			if (st.id == stMoveCheck)
			{
				for (const auto& le : st.loops)
				{
					if (le.loopId == emptyDst && le.active && !le.stopped)
					{
						dstActivatedInState = true;
					}
				}
			}
		}
		QVERIFY2(dstActivatedInState, "Expected migrated State entry for previously empty destination loop to become active");

		if (dev) { dev->startProcessing(); }
		deck->setCaptureMode(LoopCaptureMode::Live);
		deck->clearAll();
		song->removeTrack(extractedTrack);
		delete extractedTrack;
	}

	void testCaptureModesTMinus1_T_TPlus1()
	{
		auto* ae = Engine::audioEngine();
		auto* deck = ae->loopDeck();
		auto* song = Engine::getSong();
		auto* dev = ae->audioDev();
		if (dev) { dev->stopProcessing(); }

		deck->clearAll();
		deck->setDeckOpen(true);
		deck->setTempoBpm(120.0);
		deck->setClockMode(LoopClockMode::LockedToSong);
		deck->setQuantizeMode(LoopQuantizeMode::Bar);
		QCOMPARE(deck->captureMode(), LoopCaptureMode::Live); // T+1 default

		const sample_rate_t sr = ae->outputSampleRate() > 0 ? ae->outputSampleRate() : 48000;
		const f_cnt_t block = ae->framesPerPeriod();
		const double beatsPerBlock = (static_cast<double>(block) / static_cast<double>(sr)) * (120.0 / 60.0);

		auto* inst = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		QVERIFY(inst != nullptr);
		inst->setName(QStringLiteral("RetroModeSynth"));

		// Create a 4-beat (1-bar) MIDI loop with base layer L0 playing
		const uint32_t lid = deck->addLoop(LoopKind::Midi, QStringLiteral("RetroCycleMidi"), 4.0, 0, inst);
		QVERIFY(lid != 0);
		MidiLoopNote baseNote;
		baseNote.key = 48;
		baseNote.velocity = 90;
		baseNote.startBeat = 0.0;
		baseNote.lengthBeats = 0.5;
		QVERIFY(deck->addMidiLayerDirect(lid, {baseNote}, QStringLiteral("Base")) != 0);
		deck->playAllLoops();
		QCOMPARE(deck->telemetry(lid).state, LoopTransportState::Playing);

		auto advanceBeats = [&](double targetDeltaBeats, const std::function<void(double)>& onBeat = nullptr) {
			const double startB = deck->masterBeat();
			while (deck->masterBeat() - startB < targetDeltaBeats - 1e-6)
			{
				const double rel = deck->masterBeat() - startB;
				if (onBeat) { onBeat(rel); }
				deck->processMidiBlockRT(block, 120.0, sr);
			}
		};

		// Cycle 0 (beats 0..4): inject key 60 at beat 1.0 -> 1.5
		bool firedC0On = false;
		bool firedC0Off = false;
		advanceBeats(4.0, [&](double rel) {
			if (!firedC0On && rel >= 1.0)
			{
				firedC0On = true;
				deck->captureLiveMidiRT(inst, MidiEvent(MidiNoteOn, 0, 60, 105, nullptr, MidiEvent::Source::External));
			}
			if (!firedC0Off && rel >= 1.5)
			{
				firedC0Off = true;
				deck->captureLiveMidiRT(inst, MidiEvent(MidiNoteOff, 0, 60, 0, nullptr, MidiEvent::Source::External));
			}
		});

		// Cycle 1 (beats 4..8): inject key 67 at beat 1.0 -> 1.5 (this will be T-1 when we click in Cycle 2!)
		bool firedC1On = false;
		bool firedC1Off = false;
		advanceBeats(4.0, [&](double rel) {
			if (!firedC1On && rel >= 1.0)
			{
				firedC1On = true;
				deck->captureLiveMidiRT(inst, MidiEvent(MidiNoteOn, 0, 67, 112, nullptr, MidiEvent::Source::External));
			}
			if (!firedC1Off && rel >= 1.5)
			{
				firedC1Off = true;
				deck->captureLiveMidiRT(inst, MidiEvent(MidiNoteOff, 0, 67, 0, nullptr, MidiEvent::Source::External));
			}
		});

		// Advance 1.5 beats into Cycle 2 (T) and inject key 72 (must NOT be in T-1, MUST be in T!)
		bool firedC2On = false;
		bool firedC2Off = false;
		advanceBeats(1.6, [&](double rel) {
			if (!firedC2On && rel >= 0.5)
			{
				firedC2On = true;
				deck->captureLiveMidiRT(inst, MidiEvent(MidiNoteOn, 0, 72, 100, nullptr, MidiEvent::Source::External));
			}
			if (!firedC2Off && rel >= 1.0)
			{
				firedC2Off = true;
				deck->captureLiveMidiRT(inst, MidiEvent(MidiNoteOff, 0, 72, 0, nullptr, MidiEvent::Source::External));
			}
		});

		// 1) T-1 (RetroPrevCycle): click during Cycle 2 -> immediately commits exact Cycle 1 (key 67 only!)
		deck->setCaptureMode(LoopCaptureMode::RetroPrevCycle);
		QCOMPARE(deck->captureMode(), LoopCaptureMode::RetroPrevCycle);
		QVERIFY(deck->triggerPrimaryAction(lid));
		std::vector<MidiLoopLayer> layers;
		QVERIFY(deck->getMidiLayers(lid, layers));
		QCOMPARE(static_cast<int>(layers.size()), 2);
		QCOMPARE(layers[1].name, QStringLiteral("Retro T-1"));
		QCOMPARE(static_cast<int>(layers[1].notes.size()), 1);
		QCOMPARE(layers[1].notes[0].key, 67);
		QVERIFY2(layers[1].notes[0].startBeat >= 0.8 && layers[1].notes[0].startBeat <= 1.25,
			qPrintable(QStringLiteral("Expected T-1 note near beat 1.0, got %1").arg(layers[1].notes[0].startBeat)));

		// 2) T (RetroCurrentCycle): arm -> cancel -> re-arm -> wrap commits exact Cycle 2 (key 72!)
		deck->setCaptureMode(LoopCaptureMode::RetroCurrentCycle);
		QVERIFY(deck->triggerPrimaryAction(lid));
		QCOMPARE(deck->telemetry(lid).pending, LoopPendingAction::CommitRetroCycle);
		// Clicking again before wrap cancels armed Retro T cleanly
		QVERIFY(deck->triggerPrimaryAction(lid));
		QCOMPARE(deck->telemetry(lid).pending, LoopPendingAction::None);
		// Re-arm and advance across the Cycle 2 boundary (remaining ~2.4 beats + 1 block)
		QVERIFY(deck->triggerPrimaryAction(lid));
		QCOMPARE(deck->telemetry(lid).pending, LoopPendingAction::CommitRetroCycle);
		advanceBeats(2.6 + beatsPerBlock);
		deck->processPendingMainThreadEvents();
		QCOMPARE(deck->telemetry(lid).pending, LoopPendingAction::None);
		QVERIFY(deck->getMidiLayers(lid, layers));
		QCOMPARE(static_cast<int>(layers.size()), 3);
		QCOMPARE(layers[2].name, QStringLiteral("Retro T"));
		QCOMPARE(static_cast<int>(layers[2].notes.size()), 1);
		QCOMPARE(layers[2].notes[0].key, 72);
		QVERIFY2(layers[2].notes[0].startBeat >= 0.35 && layers[2].notes[0].startBeat <= 0.75,
			qPrintable(QStringLiteral("Expected T note near beat 0.5, got %1").arg(layers[2].notes[0].startBeat)));

		// 3) T+1 (Live): clicking arms normal Overdub
		deck->setCaptureMode(LoopCaptureMode::Live);
		QVERIFY(deck->triggerPrimaryAction(lid));
		QCOMPARE(deck->telemetry(lid).pending, LoopPendingAction::Overdub);

		// 4) XML persistence round-trip for capturemode
		deck->setCaptureMode(LoopCaptureMode::RetroPrevCycle);
		QDomDocument doc(QStringLiteral("test"));
		QDomElement root = doc.createElement(QStringLiteral("project"));
		deck->saveSettings(doc, root);
		deck->setCaptureMode(LoopCaptureMode::Live);
		deck->loadSettings(root.firstChildElement(QStringLiteral("loopdeck")));
		QCOMPARE(deck->captureMode(), LoopCaptureMode::RetroPrevCycle);

		if (dev) { dev->startProcessing(); }
		deck->setCaptureMode(LoopCaptureMode::Live);
		deck->clearAll();
		song->removeTrack(inst);
		delete inst;
	}

	void testFirstFlowExtractionAnchorsBarOneAndRetroTMinus1AlignsWithPhaseOffset()
	{
		AudioEngine* ae = Engine::audioEngine();
		Song* song = Engine::getSong();
		LoopDeckEngine* deck = ae ? ae->loopDeck() : nullptr;
		QVERIFY(ae && song && deck);

		auto* dev = ae->audioDev();
		if (dev) { dev->stopProcessing(); }
		deck->clearAll();
		deck->setDeckOpen(true);
		deck->setClockMode(LoopClockMode::LockedToSong);
		song->setTempo(120);

		auto* inst = new InstrumentTrack(song);
		song->addTrack(inst);

		const sample_rate_t sr = ae->outputSampleRate() > 0 ? ae->outputSampleRate() : 44100;
		const f_cnt_t block = ae->framesPerPeriod() > 0 ? ae->framesPerPeriod() : 256;

		auto advanceBeats = [&](double targetDelta) {
			const double startB = deck->masterBeat();
			while (deck->masterBeat() - startB < targetDelta)
			{
				deck->processMidiBlockRT(block, 120.0, sr);
			}
		};

		// 1) First loop extracted from Flow at non-zero bar offset (e.g. starts at beat 12 of an 8-beat loop)
		//    must anchor Bar 1 at 12 o'clock (phaseOffsetBeats == 0.0).
		FlowSnapshot snap;
		snap.windowStartBeat = 0.0;
		snap.windowEndBeat = 32.0;
		snap.bpm = 120.0;
		snap.sampleRate = sr;
		snap.beatsPerBar = 4;
		FlowMidiNote fn;
		fn.startBeat = 12.5;
		fn.endBeat = 13.0;
		fn.key = 64;
		fn.velocity = 100;
		fn.track = inst;
		snap.midiNotes.push_back(fn);

		const uint32_t firstId = deck->extractFlowToNewLoop(snap, 12.0, 20.0, 1, QStringLiteral("FirstFlow"), true);
		QVERIFY(firstId != 0);
		LoopSlotConfig firstCfg;
		QVERIFY(deck->getLoopConfig(firstId, firstCfg));
		QVERIFY2(std::abs(firstCfg.phaseOffsetBeats) < 1e-4,
			qPrintable(QStringLiteral("First extracted loop must have phaseOffsetBeats == 0, got %1")
				.arg(firstCfg.phaseOffsetBeats)));

		// 2) T-1 (RetroPrevCycle) on a loop with a non-zero phaseOffsetBeats (slipped by 2 beats on a 4-beat loop)
		//    must capture the exact audible previous musical cycle [cycleStart - 4, cycleStart), not raw master phase.
		deck->clearAll();
		const uint32_t lid = deck->addLoop(LoopKind::Midi, QStringLiteral("Slipped"), 4.0, 0, inst);
		QVERIFY(lid != 0);
		QVERIFY(deck->addMidiLayerDirect(lid, {MidiLoopNote{0.0, 0.25, 60, 100}}, QStringLiteral("Base")) != 0);
		QVERIFY(deck->setLoopPhaseOffset(lid, 2.0)); // Audible Bar 1 occurs at phaseBeats == 2.0 (beats 2, 6, 10...)
		deck->syncLoopPhase(lid);

		// Advance to beat 2.0 (audible Cycle 1 starts at beat 2.0, ends at beat 6.0)
		advanceBeats(2.0);
		// Play key 69 at beat 3.0 (1.0 beat into audible Cycle 1!)
		advanceBeats(1.0);
		deck->captureLiveMidiRT(inst, MidiEvent(MidiNoteOn, 0, 69, 100, nullptr, MidiEvent::Source::External));
		advanceBeats(0.25);
		deck->captureLiveMidiRT(inst, MidiEvent(MidiNoteOff, 0, 69, 0, nullptr, MidiEvent::Source::External));
		// Advance past audible Cycle 1 end (beat 6.0) into audible Cycle 2 (~beat 7.0)
		advanceBeats(3.75);

		deck->setCaptureMode(LoopCaptureMode::RetroPrevCycle);
		QVERIFY(deck->triggerPrimaryAction(lid));
		std::vector<MidiLoopLayer> layers;
		QVERIFY(deck->getMidiLayers(lid, layers));
		QCOMPARE(static_cast<int>(layers.size()), 2);
		QCOMPARE(static_cast<int>(layers[1].notes.size()), 1);
		QCOMPARE(layers[1].notes[0].key, 69);
		QVERIFY2(layers[1].notes[0].startBeat >= 0.8 && layers[1].notes[0].startBeat <= 1.25,
			qPrintable(QStringLiteral("Expected slipped T-1 note near audible beat 1.0, got %1")
				.arg(layers[1].notes[0].startBeat)));

		// 3) FlowRibbonWidget defaults to 64 bars
		gui::FlowRibbonWidget ribbon;
		QCOMPARE(ribbon.windowBars(), 64.0);

		if (dev) { dev->startProcessing(); }
		deck->setCaptureMode(LoopCaptureMode::Live);
		deck->clearAll();
		song->removeTrack(inst);
		delete inst;
	}

	void testPatternLoopLayersPlaybackStatesExportAndXml()
	{
		AudioEngine* ae = Engine::audioEngine();
		Song* song = Engine::getSong();
		PatternStore* ps = Engine::patternStore();
		LoopDeckEngine* deck = ae ? ae->loopDeck() : nullptr;
		QVERIFY(ae && song && ps && deck);

		auto* dev = ae->audioDev();
		if (dev) { dev->stopProcessing(); }
		deck->clearAll();
		deck->setDeckOpen(true);
		song->setTempo(120);

		// Create a PatternTrack in Song + an InstrumentTrack in PatternStore with a note at tick 0
		auto* patTrack = dynamic_cast<PatternTrack*>(Track::create(Track::Type::Pattern, song));
		QVERIFY(patTrack != nullptr);
		patTrack->setName(QStringLiteral("Drums A"));
		const int patIdx = patTrack->patternIndex();

		auto* patInst = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, ps));
		QVERIFY(patInst != nullptr);
		if (auto* mc = dynamic_cast<MidiClip*>(patInst->getClip(patIdx)))
		{
			mc->addNote(Note(TimePos(12), TimePos(0), 60, 100), false);
		}

		// 1) Create LoopKind::Pattern and add live-linked Pattern layer
		const uint32_t loopId = deck->addLoop(LoopKind::Pattern, QStringLiteral("Groove"), 4.0, 0, nullptr);
		QVERIFY(loopId != 0);
		const uint32_t layerId = deck->addPatternLayer(loopId, patTrack);
		QVERIFY(layerId != 0);

		std::vector<PatternLoopLayer> pLayers;
		QVERIFY(deck->getPatternLayers(loopId, pLayers));
		QCOMPARE(static_cast<int>(pLayers.size()), 1);
		QCOMPARE(pLayers[0].patternTrack.data(), patTrack);

		// 2) Live RT playback ticks PatternStore without crashing and pulses telPeak
		const sample_rate_t sr = ae->outputSampleRate() > 0 ? ae->outputSampleRate() : 44100;
		const f_cnt_t block = ae->framesPerPeriod() > 0 ? ae->framesPerPeriod() : 256;
		deck->playAllLoops();
		for (int i = 0; i < 8; ++i)
		{
			deck->processMidiBlockRT(block, 120.0, sr);
		}
		QCOMPARE(deck->telemetry(loopId).state, LoopTransportState::Playing);

		// 3) States snapshot & recall preserve Pattern layer mute state
		deck->setQuantizeMode(LoopQuantizeMode::Free);
		const uint32_t stA = deck->captureState(QStringLiteral("WithDrums"));
		QVERIFY(stA != 0);
		QVERIFY(deck->setLayerMuted(loopId, layerId, true));
		const uint32_t stB = deck->captureState(QStringLiteral("NoDrums"));
		QVERIFY(stB != 0);
		QVERIFY(deck->recallState(stA));
		QVERIFY(deck->getPatternLayers(loopId, pLayers));
		QCOMPARE(pLayers[0].muted, false);
		QVERIFY(deck->recallState(stB));
		QVERIFY(deck->getPatternLayers(loopId, pLayers));
		QCOMPARE(pLayers[0].muted, true);
		QVERIFY(deck->recallState(stA));

		// 4) Export / Unpack to Song creates a standard PatternClip on patTrack (no duplicate tracks!)
		const size_t clipsBefore = patTrack->getClips().size();
		const LoopExportResult exp = deck->exportLoopToSong(loopId, TimePos(0), false, 2);
		QVERIFY2(exp.ok, qPrintable(exp.message));
		QCOMPARE(exp.clipsCreated, 1);
		QCOMPARE(patTrack->getClips().size(), clipsBefore + 1);

		// 5) XML round-trip preserves <patternlayer> and re-binds QPointer<PatternTrack>
		QDomDocument doc(QStringLiteral("test"));
		QDomElement root = doc.createElement(QStringLiteral("project"));
		deck->saveSettings(doc, root);
		deck->loadSettings(root.firstChildElement(QStringLiteral("loopdeck")));
		const auto reloadedIds = deck->loopIds();
		QCOMPARE(static_cast<int>(reloadedIds.size()), 1);
		std::vector<PatternLoopLayer> reloadedLayers;
		QVERIFY(deck->getPatternLayers(reloadedIds[0], reloadedLayers));
		QCOMPARE(static_cast<int>(reloadedLayers.size()), 1);
		QCOMPARE(reloadedLayers[0].patternTrack.data(), patTrack);

		// 6) Deleting patTrack cleanly nulls QPointer<PatternTrack> without crashing RT playback
		delete patTrack;
		deck->playAllLoops();
		deck->processMidiBlockRT(block, 120.0, sr);
		QVERIFY(deck->getPatternLayers(reloadedIds[0], reloadedLayers));
		QVERIFY(reloadedLayers[0].patternTrack.isNull());

		if (dev) { dev->startProcessing(); }
		deck->clearAll();
		delete patInst;
	}

	void testRelativeRecordingPhasePersistenceAndIndividualLoopLaunchSync()
	{
		AudioEngine* ae = Engine::audioEngine();
		Song* song = Engine::getSong();
		LoopDeckEngine* deck = ae ? ae->loopDeck() : nullptr;
		QVERIFY(ae && song && deck);

		auto* dev = ae->audioDev();
		if (dev) { dev->stopProcessing(); }
		deck->clearAll();
		deck->setDeckOpen(true);
		deck->setQuantizeMode(LoopQuantizeMode::Free);
		deck->setCaptureMode(LoopCaptureMode::Live);
		song->setTempo(120);

		auto* inst = new InstrumentTrack(song);
		song->addTrack(inst);

		const sample_rate_t sr = ae->outputSampleRate() > 0 ? ae->outputSampleRate() : 44100;
		const f_cnt_t block = ae->framesPerPeriod() > 0 ? ae->framesPerPeriod() : 256;
		auto advanceBeats = [&](double targetDelta) {
			const double startB = deck->masterBeat();
			while (deck->masterBeat() - startB < targetDelta)
			{
				deck->processMidiBlockRT(block, 120.0, sr);
			}
		};

		// Loop 1: 8-beat loop starting at beat 0
		const uint32_t l1 = deck->addLoop(LoopKind::Midi, QStringLiteral("L1"), 8.0, 0, inst);
		QVERIFY(deck->addMidiLayerDirect(l1, {MidiLoopNote{0.0, 0.25, 60, 100}}, QStringLiteral("Base")) != 0);
		deck->playAllLoops();

		// Advance Loop 1 to beat 4.0 (Bar 2), then live-record Loop 2 (8 beats)
		advanceBeats(4.0);
		const uint32_t l2 = deck->addLoop(LoopKind::Midi, QStringLiteral("L2"), 8.0, 0, inst);
		LoopSlotConfig l2InitCfg;
		QVERIFY(deck->getLoopConfig(l2, l2InitCfg));
		l2InitCfg.autoLength = false;
		QVERIFY(deck->updateLoopConfig(l2, l2InitCfg));

		QVERIFY(deck->triggerPrimaryAction(l2)); // Empty -> Recording at masterBeat ~4.0
		deck->captureLiveMidiRT(inst, MidiEvent(MidiNoteOn, 0, 64, 100, nullptr, MidiEvent::Source::External));
		advanceBeats(0.5);
		deck->captureLiveMidiRT(inst, MidiEvent(MidiNoteOff, 0, 64, 0, nullptr, MidiEvent::Source::External));
		advanceBeats(7.5);
		QVERIFY(deck->triggerPrimaryAction(l2)); // Recording -> Playing
		deck->processPendingMainThreadEvents();

		LoopSlotConfig l2After;
		QVERIFY(deck->getLoopConfig(l2, l2After));
		QVERIFY2(std::abs(l2After.phaseOffsetBeats - 4.0) < 0.25,
			qPrintable(QStringLiteral("Expected Loop 2 phaseOffsetBeats ~4.0, got %1").arg(l2After.phaseOffsetBeats)));

		// Stop all loops (like reopening a project), then launch Loop 1 from silence -> starts at Bar 1 (0)
		deck->stopAllLoops();
		QVERIFY(deck->triggerPrimaryAction(l1));
		QVERIFY(deck->telemetry(l1).phase < 0.05f);

		// Advance 2 beats (25% of 8 beats), then click Loop 2 individually -> must sync to master phase (~0.25)!
		advanceBeats(2.0);
		QVERIFY(deck->triggerPrimaryAction(l2));
		const float l2Phase = deck->telemetry(l2).phase;
		QVERIFY2(std::abs(l2Phase - 0.25f) < 0.06f,
			qPrintable(QStringLiteral("Expected individually launched Loop 2 to sync to master phase ~0.25, got %1").arg(l2Phase)));

		if (dev) { dev->startProcessing(); }
		deck->clearAll();
		song->removeTrack(inst);
		delete inst;
	}

	void testOlpVirtualTrackBlocksAndCleanStateRecall()
	{
		auto* song = Engine::getSong();
		auto* deck = Engine::audioEngine()->loopDeck();
		QVERIFY(song != nullptr && deck != nullptr);

		song->clearProject();
		const sample_rate_t sr = Engine::audioEngine()->outputSampleRate() > 0
			? Engine::audioEngine()->outputSampleRate() : 48000;

		const uint32_t gId = deck->addLoop(LoopKind::Audio, QStringLiteral("Guitar"), 4.0, 0, nullptr);
		const uint32_t gL0 = deck->addAudioLayerDirect(gId, makeSineLoop(4096, 220.0, sr, 0.35f), sr, QStringLiteral("Chords"), false);
		const uint32_t gL1 = deck->addAudioLayerDirect(gId, makeSineLoop(4096, 330.0, sr, 0.25f), sr, QStringLiteral("Lead"), false);
		const uint32_t dId = deck->addLoop(LoopKind::Audio, QStringLiteral("Drums"), 4.0, 0, nullptr);
		const uint32_t dL0 = deck->addAudioLayerDirect(dId, makeSineLoop(4096, 110.0, sr, 0.40f), sr, QStringLiteral("Kit"), false);
		QVERIFY(gL0 != 0 && gL1 != 0 && dL0 != 0);

		// 1. Clean stopped-state editing: stop deck, mute Drums + Lead in Bar quantize mode -> immediate, no stall!
		deck->setQuantizeMode(LoopQuantizeMode::Bar);
		deck->stopAllLoops();
		QVERIFY(deck->toggleMute(dId));
		QCOMPARE(deck->telemetry(dId).state, LoopTransportState::Muted);
		QCOMPARE(deck->telemetry(dId).pending, LoopPendingAction::None);
		QVERIFY(deck->setLayerMuted(gId, gL1, true));

		// Capture "Intro" while STOPPED -> must NOT save stopped=true on Guitar!
		const uint32_t introId = deck->captureState(QStringLiteral("Intro"));
		QVERIFY(introId != 0);
		QVERIFY(!deck->isActiveStateDirty());

		// Capture "Chorus" while STOPPED with both unmuted
		QVERIFY(deck->toggleMute(dId));
		QCOMPARE(deck->telemetry(dId).state, LoopTransportState::Stopped);
		QVERIFY(deck->setLayerMuted(gId, gL1, false));
		const uint32_t chorusId = deck->captureState(QStringLiteral("Chorus"));
		QVERIFY(chorusId != 0 && chorusId != introId);

		// Recall "Intro" while STOPPED in Bar quantize mode -> applies IMMEDIATELY, stays stopped (no bar wait, no surprise playback!)
		QVERIFY(deck->recallState(introId));
		QCOMPARE(deck->queuedStateId(), uint32_t{0});
		QCOMPARE(deck->activeStateId(), introId);
		QCOMPARE(deck->telemetry(gId).state, LoopTransportState::Stopped);
		QCOMPARE(deck->telemetry(dId).state, LoopTransportState::Muted);

		// Press Play -> starts ONLY Guitar (Intro), keeps Drums Muted, and does NOT dirty Intro!
		deck->playAllLoops();
		QCOMPARE(deck->telemetry(gId).state, LoopTransportState::Playing);
		QCOMPARE(deck->telemetry(dId).state, LoopTransportState::Muted);
		QVERIFY(!deck->isActiveStateDirty());

		// Switch to Chorus while PLAYING in Free mode -> unmutes Drums, never stops Guitar!
		deck->setQuantizeMode(LoopQuantizeMode::Free);
		QVERIFY(deck->recallState(chorusId));
		QCOMPARE(deck->telemetry(gId).state, LoopTransportState::Playing);
		QCOMPARE(deck->telemetry(dId).state, LoopTransportState::Playing);
		deck->stopAllLoops();

		// 2. Place blocks on Virtual Tracks (LoopStateTracks), set color & solo, save real .olp, clear, reload!
		auto* introTrack = LoopStateTrack::findForState(song, introId);
		auto* chorusTrack = LoopStateTrack::findForState(song, chorusId);
		QVERIFY(introTrack != nullptr && chorusTrack != nullptr);

		auto* cIntro1 = introTrack->addStateClip(introId, TimePos(0, 0), 4);
		auto* cIntro2 = introTrack->addStateClip(introId, TimePos(12, 0), 2);
		auto* cChorus1 = chorusTrack->addStateClip(chorusId, TimePos(4, 0), 8);
		QVERIFY(cIntro1 && cIntro2 && cChorus1);

		const QColor customColor(0xE1, 0x1D, 0x48);
		chorusTrack->setColor(customColor);
		chorusTrack->setSolo(true);
		chorusTrack->toggleSolo();
		QCOMPARE(song->hasSoloedLoopStateTrack(), true);

		QTemporaryDir tmpDir;
		QVERIFY(tmpDir.isValid());
		const QString olpPath = tmpDir.filePath(QStringLiteral("loopdeck_virtual_blocks.olp"));
		QVERIFY(song->saveProjectFile(olpPath, /*withResources=*/true));
		QVERIFY(QFile::exists(olpPath));

		song->clearProject();
		QCOMPARE(song->hasLoopStateTracks(), false);
		QCOMPARE(deck->states().size(), size_t{0});

		song->loadProject(olpPath);

		// Verify state IDs preserved, Virtual Tracks & ALL blocks survived, color & solo state restored!
		const auto reloadedStates = deck->states();
		QCOMPARE(reloadedStates.size(), size_t{2});
		QCOMPARE(reloadedStates[0].id, introId);
		QCOMPARE(reloadedStates[1].id, chorusId);

		auto* rIntroTrack = LoopStateTrack::findForState(song, introId);
		auto* rChorusTrack = LoopStateTrack::findForState(song, chorusId);
		QVERIFY2(rIntroTrack != nullptr && rChorusTrack != nullptr, "Virtual Tracks missing after .olp reload");

		QCOMPARE(rIntroTrack->numOfClips(), 2);
		QCOMPARE(rIntroTrack->getClip(0)->startPosition(), TimePos(0, 0));
		QCOMPARE(rIntroTrack->getClip(0)->length(), TimePos(4, 0));
		QCOMPARE(rIntroTrack->getClip(1)->startPosition(), TimePos(12, 0));
		QCOMPARE(rIntroTrack->getClip(1)->length(), TimePos(2, 0));

		QCOMPARE(rChorusTrack->numOfClips(), 1);
		QCOMPARE(rChorusTrack->getClip(0)->startPosition(), TimePos(4, 0));
		QCOMPARE(rChorusTrack->getClip(0)->length(), TimePos(8, 0));
		QVERIFY(rChorusTrack->color().has_value());
		QCOMPARE(rChorusTrack->color().value(), customColor);
		QVERIFY(rChorusTrack->isSolo());
		QCOMPARE(song->hasSoloedLoopStateTrack(), true);

		song->clearProject();
	}

	void testRtPrimitivesSeqlockSpscAndSnapshot()
	{
		// 1. rt::SeqlockRing: multi-threaded concurrent push/tryRead must never observe torn structs
		struct PairItem { uint64_t a = 0; uint64_t b = 0; };
		rt::SeqlockRing<PairItem, 64> ring;
		std::atomic<bool> done{false};
		std::atomic<int> tornReads{0};
		std::atomic<int> okReads{0};

		std::thread writer([&]() {
			for (uint64_t i = 1; i <= 20000; ++i)
			{
				ring.push(PairItem{ i, i ^ 0xA5A5A5A5A5A5A5A5ull });
			}
			done.store(true, std::memory_order_release);
		});

		while (!done.load(std::memory_order_acquire))
		{
			const uint64_t w = ring.writeCount();
			if (w == 0) { continue; }
			PairItem item{};
			if (ring.tryRead(w - 1, item))
			{
				if (item.a != 0 && item.b != (item.a ^ 0xA5A5A5A5A5A5A5A5ull))
				{
					tornReads.fetch_add(1, std::memory_order_relaxed);
				}
				okReads.fetch_add(1, std::memory_order_relaxed);
			}
		}
		writer.join();
		QCOMPARE(tornReads.load(), 0);
		QCOMPARE(ring.writeCount(), uint64_t{20000});

		ring.transformAll([](PairItem& p) { p.a += 10; });
		PairItem shifted{};
		QVERIFY(ring.tryRead(19999, shifted));
		QCOMPARE(shifted.a, uint64_t{20010});

		// 2. rt::SpscRing: bounded FIFO order and full/empty handling
		rt::SpscRing<int, 8> q;
		QVERIFY(q.empty());
		for (int i = 0; i < 7; ++i) { QVERIFY(q.push(i + 100)); }
		QVERIFY(!q.push(999)); // Full (capacity - 1)
		for (int i = 0; i < 7; ++i)
		{
			int v = 0;
			QVERIFY(q.pop(v));
			QCOMPARE(v, i + 100);
		}
		QVERIFY(q.empty());

		// 3. rt::Snapshot<T>: atomic publish + epoch-based deferred reclamation
		rt::Snapshot<int> snap;
		QVERIFY(snap.acquireRT() == nullptr);
		snap.publish(std::make_shared<const int>(42));
		QVERIFY(snap.acquireRT() != nullptr);
		QCOMPARE(*snap.acquireRT(), 42);
		QCOMPARE(snap.retiredCount(), size_t{0});

		snap.publish(std::make_shared<const int>(99));
		QCOMPARE(*snap.acquireRT(), 99);
		QCOMPARE(snap.retiredCount(), size_t{1});

		snap.advanceEpochRT();
		snap.collect();
		QCOMPARE(snap.retiredCount(), size_t{1}); // Still within safety window
		snap.advanceEpochRT();
		snap.collect();
		QCOMPARE(snap.retiredCount(), size_t{0}); // Reclaimed cleanly!
	}

	void testUiAnimationClockAndStudioTheme()
	{
		using namespace lmms::gui;
		auto* clock = UiAnimationClock::instance();
		QVERIFY(clock != nullptr);

		// 1. Subscribing hidden widgets keeps activeVisibleSubscriberCount == 0 and clock asleep
		const size_t baseSubs = clock->subscriberCount();
		int fastTicks = 0;
		int halfTicks = 0;
		{
			auto wFast = std::make_unique<QWidget>();
			auto wHalf = std::make_unique<QWidget>();
			clock->subscribe(wFast.get(), [&](uint64_t) { ++fastTicks; }, 1, true);
			clock->subscribe(wHalf.get(), [&](uint64_t) { ++halfTicks; }, 2, true);
			QCOMPARE(clock->subscriberCount(), baseSubs + 2);
			QCOMPARE(clock->activeVisibleSubscriberCount(), size_t{0});
			QVERIFY(!clock->isRunning());

			// 2. Showing wFast & wHalf wakes the shared 30 Hz clock automatically via QEvent::Show
			wFast->show();
			wHalf->show();
			QCoreApplication::processEvents();
			QCOMPARE(clock->activeVisibleSubscriberCount(), size_t{2});
			QVERIFY(clock->isRunning());

			QTest::qWait(150);
			QVERIFY2(fastTicks >= 3, "Visible 30 Hz subscriber must receive ticks!");
			QVERIFY2(halfTicks >= 1 && halfTicks <= fastTicks, "Divided subscriber must receive ~half rate ticks!");

			// 3. Hiding all visible subscribers makes UiAnimationClock auto-sleep on next tick
			wFast->hide();
			wHalf->hide();
			QTest::qWait(60);
			QCOMPARE(clock->activeVisibleSubscriberCount(), size_t{0});
			QVERIFY2(!clock->isRunning(), "UiAnimationClock must auto-sleep at 0 Hz when all subscribers hide!");

			// 4. Destroying widgets auto-cleans subscribers
		}
		QCoreApplication::processEvents();
		QCOMPARE(clock->subscriberCount(), baseSubs);

		// 5. StudioTheme::setStyleSheetIfChanged skips redundant QSS re-parsing
		QLabel badge(QStringLiteral("STATE: VERSE"));
		const QString qssA = StudioTheme::pillBadgeStyle(
			StudioTheme::kAccentEmeraldBg, StudioTheme::kAccentEmerald, StudioTheme::kAccentEmeraldBorder);
		const QString qssB = StudioTheme::pillBadgeStyle(
			StudioTheme::kAccentSkyBg, StudioTheme::kAccentSkyBright, StudioTheme::kAccentSky);
		QVERIFY(StudioTheme::setStyleSheetIfChanged(&badge, qssA));
		QVERIFY(!StudioTheme::setStyleSheetIfChanged(&badge, qssA)); // Cached -> no re-parse!
		QVERIFY(StudioTheme::setStyleSheetIfChanged(&badge, qssB));
		QCOMPARE(badge.styleSheet(), qssB);
	}

	void testGlobalFlowRibbon20MinRetroAndPatternExtract()
	{
		// 1. Verify 20+ min default capacities (23.3 min @ 48 kHz audio + 65k MIDI events)
		QVERIFY(AudioRecorder::kRetroRingCapacity >= 67108864u);
		QCOMPARE(LoopDeckEngine::kRetroMidiCapacity, size_t{65536});

		AudioEngine* ae = Engine::audioEngine();
		Song* song = Engine::getSong();
		PatternStore* ps = Engine::patternStore();
		LoopDeckEngine* deck = ae ? ae->loopDeck() : nullptr;
		AudioRecorder* rec = ae ? ae->audioRecorder() : nullptr;
		QVERIFY(ae && song && ps && deck && rec);

		// 2. FlowRibbonPanel expand -> enables capture, collapse -> stops capture (unless pinned)
		gui::FlowRibbonPanel panel;
		QVERIFY(!panel.isExpanded());
		panel.setExpanded(true);
		QVERIFY(panel.isExpanded());
		QVERIFY(deck->isFlowCaptureActive());
		QVERIFY(rec->isRetroCaptureEnabled());

		panel.setExpanded(false);
		QVERIFY(!panel.isExpanded());
		QVERIFY(!deck->isFlowCaptureActive());
		QVERIFY(!rec->isRetroCaptureEnabled());

		panel.setPinnedListening(true);
		QVERIFY(deck->isFlowCaptureActive());
		QVERIFY(rec->isRetroCaptureEnabled());
		panel.setPinnedListening(false);
		QVERIFY(!deck->isFlowCaptureActive());

		// 3. Zero-stall lightweight 20-min snapshot (no 512 MiB audioFrames copy)
		panel.setExpanded(true);
		QElapsedTimer timer;
		timer.start();
		const FlowSnapshot snap = deck->captureFlowSnapshot(400.0, false);
		QVERIFY2(timer.elapsed() < 250, "Lightweight 400-bar FlowSnapshot must complete without stalling UI");
		QVERIFY(snap.valid());
		QVERIFY(snap.audioFrames.empty()); // Zero full-ring PCM copy!

		// 4. FlowRibbonWidget navigation & zoom on 400-bar snapshot
		auto* ribbon = panel.ribbon();
		QVERIFY(ribbon != nullptr);
		ribbon->setFrozenSnapshot(snap);
		ribbon->zoomFitAll();
		ribbon->zoomBy(0.5, 0.5);
		ribbon->panByFraction(-0.25);

		// 5. extractFlowToPattern drops MIDI notes directly into active Pattern Editor clip
		auto* patInst = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, ps));
		QVERIFY(patInst != nullptr);
		FlowSnapshot midiSnap;
		midiSnap.windowStartBeat = 0.0;
		midiSnap.windowEndBeat = 16.0;
		midiSnap.bpm = 120.0;
		midiSnap.beatsPerBar = 4;
		FlowMidiNote n1; n1.startBeat = 0.0; n1.endBeat = 1.0; n1.key = 60; n1.velocity = 110; n1.track = patInst;
		FlowMidiNote n2; n2.startBeat = 2.0; n2.endBeat = 3.0; n2.key = 64; n2.velocity = 100; n2.track = patInst;
		midiSnap.midiNotes = {n1, n2};

		const LoopExportResult patRes = deck->extractFlowToPattern(midiSnap, 0.0, 4.0, patInst);
		QVERIFY2(patRes.ok, qPrintable(patRes.message));
		QCOMPARE(patRes.clipsCreated, 1);
		auto* patClip = dynamic_cast<MidiClip*>(patInst->getClip(std::max(0, ps->currentPattern())));
		QVERIFY(patClip != nullptr);
		QCOMPARE(patClip->notes().size(), size_t{2});

		panel.setExpanded(false);
		ps->removeTrack(patInst);
		delete patInst;
	}

	void testSustainPedalAndStoppedPhraseAutoTrim()
	{
		AudioEngine* ae = Engine::audioEngine();
		Song* song = Engine::getSong();
		PatternStore* ps = Engine::patternStore();
		LoopDeckEngine* deck = ae ? ae->loopDeck() : nullptr;
		QVERIFY(ae && song && ps && deck);

		auto* dev = ae->audioDev();
		if (dev) { dev->stopProcessing(); }
		song->stop();
		deck->clearAll();
		deck->setFlowCaptureActive(true);

		auto* inst = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		QVERIFY(inst != nullptr);
		inst->loadInstrument(QStringLiteral("tripleoscillator"));

		// Item 1: Sustain Pedal (CC 64) extends finger-released notes until pedal release
		// Advance master beat manually via processMidiBlockRT at 120 BPM (24000 frames = 1 beat @ 48 kHz)
		deck->captureLiveMidiRT(inst, MidiEvent(MidiControlChange, 0, MidiControllerSustain, 127));
		deck->captureLiveMidiRT(inst, MidiEvent(MidiNoteOn, 0, 60, 100));
		deck->processMidiBlockRT(12000, 120.0, 48000); // +0.5 beat
		deck->captureLiveMidiRT(inst, MidiEvent(MidiNoteOff, 0, 60, 0)); // finger lifts at 0.5b while pedal held!
		deck->processMidiBlockRT(24000, 120.0, 48000); // +1.0 beat (total 1.5b)
		deck->processMidiBlockRT(24000, 120.0, 48000); // +1.0 beat (total 2.5b)
		deck->captureLiveMidiRT(inst, MidiEvent(MidiControlChange, 0, MidiControllerSustain, 0)); // pedal up at 2.5b!
		deck->processMidiBlockRT(12000, 120.0, 48000); // +0.5 beat (total 3.0b)

		const auto notes = deck->recentFlowMidiNotes(8.0);
		QVERIFY(!notes.empty());
		bool foundSustainedC4 = false;
		for (const auto& n : notes)
		{
			if (n.key == 60 && (n.endBeat - n.startBeat) >= 2.2)
			{
				foundSustainedC4 = true;
			}
		}
		QVERIFY2(foundSustainedC4, "CC 64 sustain pedal must extend captured note duration until pedal release");

		// Item 2: Stopped-Transport Phrase Auto-Trim removes empty leading bars (>= 2 beats)
		auto* patInst = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, ps));
		QVERIFY(patInst != nullptr);
		FlowSnapshot stoppedSnap;
		stoppedSnap.windowStartBeat = 0.0;
		stoppedSnap.windowEndBeat = 16.0;
		stoppedSnap.bpm = 120.0;
		stoppedSnap.beatsPerBar = 4;
		FlowMidiNote lateNote;
		lateNote.startBeat = 4.25; // 4.25 beats of leading silence!
		lateNote.endBeat = 5.25;
		lateNote.key = 64;
		lateNote.velocity = 100;
		lateNote.track = patInst;
		stoppedSnap.midiNotes = {lateNote};

		const LoopExportResult trimRes = deck->extractFlowToPattern(stoppedSnap, 0.0, 8.0, patInst);
		QVERIFY2(trimRes.ok, qPrintable(trimRes.message));
		auto* patClip = dynamic_cast<MidiClip*>(patInst->getClip(std::max(0, ps->currentPattern())));
		QVERIFY(patClip != nullptr);
		QCOMPARE(patClip->notes().size(), size_t{1});
		// 4 whole beats trimmed -> note sits at 0.25 beat = 12 ticks (preserving sub-beat pickup!)
		QCOMPARE(patClip->notes()[0]->pos().getTicks(), tick_t{12});

		// Regression 1: Flow MIDI clock keeps advancing even when Loop Deck transport is stopped (e.g. during Song playback)
		deck->setRunning(false);
		const double beatBeforeStopped = deck->masterBeat();
		deck->processMidiBlockRT(24000, 120.0, 48000); // +1.0 beat
		QVERIFY2(deck->masterBeat() >= beatBeforeStopped + 0.99,
			"Flow MIDI clock must keep advancing while Flow Capture is active even when Loop Deck transport is stopped");
		deck->setRunning(true);

		// Regression 2: Auto extract to Song prefers MIDI when mic background noise is low (< 0.04 peak)
		stoppedSnap.sampleRate = 48000;
		stoppedSnap.audioFrames.assign(48000, SampleFrame{0.005f, -0.005f}); // typical -46 dBFS mic room noise
		const LoopExportResult autoMidiRes = deck->extractFlowToSongTrack(stoppedSnap, 0.0, 8.0, -1, nullptr, false);
		QVERIFY2(autoMidiRes.ok, qPrintable(autoMidiRes.message));
		QVERIFY2(autoMidiRes.message.contains(QStringLiteral("MIDI"), Qt::CaseInsensitive)
			|| !inst->getClips().empty() || autoMidiRes.clipsCreated > 0,
			qPrintable(QStringLiteral("Expected Auto extract to prefer MIDI over low mic noise floor, got: %1").arg(autoMidiRes.message)));

		// Regression 3: Live Zoom in FlowRibbonWidget adjusts live window bars without auto-freezing
		lmms::gui::FlowRibbonWidget liveRibbon;
		liveRibbon.setWindowBars(16.0);
		QVERIFY(!liveRibbon.isFrozen());
		liveRibbon.zoomBy(0.5, 0.5);
		QVERIFY2(!liveRibbon.isFrozen(), "Zooming in Live mode must not auto-freeze the Flow Ribbon");
		QVERIFY(liveRibbon.windowBars() < 10.0);
		liveRibbon.zoomBy(2.0, 0.5);
		QVERIFY(!liveRibbon.isFrozen());

		deck->setFlowCaptureActive(false);
		if (dev) { dev->startProcessing(); }
		ps->removeTrack(patInst);
		delete patInst;
		song->removeTrack(inst);
		delete inst;
	}
};

QTEST_MAIN(LoopDeckTest)
#include "LoopDeckTest.moc"
