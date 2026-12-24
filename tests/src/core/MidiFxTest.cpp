/*
 * MidiFxTest.cpp - Comprehensive tests for stackable RT-safe MidiFxChain,
 *                  Bake-to-MIDI, InstrumentTrack/AudioEngine integration, and GUI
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
#include <QFrame>
#include <QPixmap>
#include <QProcess>
#include <QPushButton>
#include <QScrollArea>
#include <QtTest>

#include <array>
#include <cmath>
#include <set>
#include <vector>

#include "AudioEngine.h"
#include "ConfigManager.h"
#include "Engine.h"
#include "InstrumentTrack.h"
#include "MidiClip.h"
#include "MidiEvent.h"
#include "MidiFx.h"
#include "MidiFxChainView.h"
#include "Note.h"
#include "OpenLoopsRpcServer.h"
#include "PluginFactory.h"
#include "Song.h"
#include "TonnetzDialog.h"

using namespace lmms;

namespace
{

struct TimedMidiEvent
{
	int64_t absFrame = 0;
	MidiFxEvent ev;
};

std::vector<TimedMidiEvent> runBlocks(
	MidiFxChain& chain, int numBlocks, f_cnt_t blockFrames, double bpm, double sampleRate)
{
	std::vector<TimedMidiEvent> out;
	std::array<MidiFxEvent, MidiFxChain::kMaxEventsPerBlock> buf{};
	for (int b = 0; b < numBlocks; ++b)
	{
		const int64_t baseFrame = static_cast<int64_t>(b) * static_cast<int64_t>(blockFrames);
		const size_t n = chain.processBlock(blockFrames, bpm, sampleRate, buf.data(), buf.size());
		for (size_t i = 0; i < n; ++i)
		{
			out.push_back(TimedMidiEvent{baseFrame + static_cast<int64_t>(buf[i].frameOffset), buf[i]});
		}
	}
	return out;
}

} // namespace

class MidiFxTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		qputenv("OPENLOOPS_DISABLE_RPC", "1");
		QDir::addSearchPath(QStringLiteral("plugins"), QCoreApplication::applicationDirPath() + QStringLiteral("/../plugins"));
		ConfigManager::inst()->setValue("app", "configured", "1");
		ConfigManager::inst()->setValue("audioengine", "audiodev", "Dummy (no sound output)");
		Engine::init(true);
		PluginFactory::instance()->discoverPlugins();
	}

	void cleanupTestCase()
	{
		if (auto* song = Engine::getSong())
		{
			song->clearProject();
		}
		Engine::destroy();
	}

	void testScaleLockSnapFilterAndMidNoteChange()
	{
		MidiFxChain chain;
		MidiFxDeviceConfig cfg;
		cfg.type = MidiFxType::ScaleLock;
		cfg.scaleRoot = 0; // C
		cfg.scaleType = 1; // Natural Minor: C D Eb F G Ab Bb (0,2,3,5,7,8,10)
		cfg.scaleMode = 0; // SnapNearest
		chain.addDevice(cfg);

		// E4 (64) is outside C Minor -> snaps to Eb4 (63)
		chain.pushLiveMidiEvent(MidiFxEvent::Type::NoteOn, 64, 100, 0, 0);
		auto evs = runBlocks(chain, 1, 256, 120.0, 48000.0);
		QCOMPARE(static_cast<int>(evs.size()), 1);
		QCOMPARE(evs[0].ev.type, MidiFxEvent::Type::NoteOn);
		QCOMPARE(evs[0].ev.key, 63);

		// Change scale MID-NOTE to C Major (where E4 IS in scale!)
		cfg.scaleType = 0; // Major
		chain.setDeviceConfig(0, cfg);

		// Releasing E4 (64) must STILL emit NoteOff for Eb4 (63) so nothing sticks!
		chain.pushLiveMidiEvent(MidiFxEvent::Type::NoteOff, 64, 100, 0, 10);
		auto offEvs = runBlocks(chain, 1, 256, 120.0, 48000.0);
		QCOMPARE(static_cast<int>(offEvs.size()), 1);
		QCOMPARE(offEvs[0].ev.type, MidiFxEvent::Type::NoteOff);
		QCOMPARE(offEvs[0].ev.key, 63);

		// Test FilterOut mode: C#4 (61) in C Major should be completely dropped (both On & Off)
		cfg.scaleMode = 3; // FilterOut
		chain.setDeviceConfig(0, cfg);
		chain.pushLiveMidiEvent(MidiFxEvent::Type::NoteOn, 61, 100, 0, 0);
		chain.pushLiveMidiEvent(MidiFxEvent::Type::NoteOff, 61, 100, 0, 20);
		auto filtered = runBlocks(chain, 1, 256, 120.0, 48000.0);
		QCOMPARE(static_cast<int>(filtered.size()), 0);
	}

	void testChordStrumVoicesInversionTimingAndEarlyRelease()
	{
		MidiFxChain chain;
		MidiFxDeviceConfig cfg;
		cfg.type = MidiFxType::ChordStrum;
		cfg.chordType = 2;       // Minor triad: {0, 3, 7}
		cfg.chordInversion = 1;  // First inversion: {3, 7, 12}
		cfg.chordOctaves = 1;
		cfg.strumMs = 25.0f;     // 25 ms @ 48 kHz = 1200 frames per voice
		cfg.strumDirection = 0;  // Up
		cfg.velocityRamp = 20.0f;
		chain.addDevice(cfg);

		// Hold C4 (60) for 10000 frames (long enough for all 3 voices: 0, 1200, 2400)
		chain.pushSequencedNote(60, 100, 0, 0, 10000);
		auto evs = runBlocks(chain, 50, 256, 120.0, 48000.0);

		std::vector<TimedMidiEvent> noteOns;
		std::vector<TimedMidiEvent> noteOffs;
		for (const auto& t : evs)
		{
			if (t.ev.type == MidiFxEvent::Type::NoteOn) { noteOns.push_back(t); }
			else { noteOffs.push_back(t); }
		}
		QCOMPARE(static_cast<int>(noteOns.size()), 3);
		QCOMPARE(static_cast<int>(noteOffs.size()), 3);

		// First inversion of C minor: Eb4 (63), G4 (67), C5 (72)
		QCOMPARE(noteOns[0].ev.key, 63);
		QCOMPARE(noteOns[1].ev.key, 67);
		QCOMPARE(noteOns[2].ev.key, 72);

		// Verify strum spacing (~1200 frames) and upward velocity ramp
		QVERIFY(std::abs(noteOns[1].absFrame - noteOns[0].absFrame - 1200) <= 2);
		QVERIFY(std::abs(noteOns[2].absFrame - noteOns[1].absFrame - 1200) <= 2);
		QVERIFY(noteOns[2].ev.volume > noteOns[0].ev.volume);

		// Test early release before 3rd voice strums (length = 1500 frames < 2400)
		chain.reset();
		chain.pushSequencedNote(60, 100, 0, 0, 1500);
		auto earlyEvs = runBlocks(chain, 20, 256, 120.0, 48000.0);
		int earlyOns = 0;
		int earlyOffs = 0;
		for (const auto& t : earlyEvs)
		{
			if (t.ev.type == MidiFxEvent::Type::NoteOn) { ++earlyOns; }
			else { ++earlyOffs; }
		}
		// Only 2 voices should have started and both must be released (3rd voice cancelled cleanly)
		QCOMPARE(earlyOns, 2);
		QCOMPARE(earlyOffs, 2);
	}

	void testArpeggiatorTempoSyncDirectionsOctavesRatchetsAndRelease()
	{
		MidiFxChain chain;
		MidiFxDeviceConfig cfg;
		cfg.type = MidiFxType::Arpeggiator;
		cfg.arpRate = 3;      // 1/16 @ 120 BPM = 0.125s = 6000 frames @ 48 kHz
		cfg.arpDirection = 0; // Up
		cfg.arpOctaves = 2;   // 2 octaves -> {60, 67, 72, 79}
		cfg.arpGate = 60.0f;
		cfg.arpSwing = 0.0f;
		cfg.arpRatchet = 1;
		cfg.arpAccent = 40.0f;
		chain.addDevice(cfg);

		// Hold C4 (60) and G4 (67) for 24000 frames (4 sixteenth steps)
		chain.pushLiveMidiEvent(MidiFxEvent::Type::NoteOn, 60, 100, 0, 0);
		chain.pushLiveMidiEvent(MidiFxEvent::Type::NoteOn, 67, 100, 0, 0);

		// Run 23500 frames (~92 blocks of 256)
		auto evs = runBlocks(chain, 92, 256, 120.0, 48000.0);
		std::vector<TimedMidiEvent> ons;
		for (const auto& t : evs)
		{
			if (t.ev.type == MidiFxEvent::Type::NoteOn) { ons.push_back(t); }
		}
		QCOMPARE(static_cast<int>(ons.size()), 4);
		QCOMPARE(ons[0].ev.key, 60);
		QCOMPARE(ons[1].ev.key, 67);
		QCOMPARE(ons[2].ev.key, 72);
		QCOMPARE(ons[3].ev.key, 79);
		// Step 0 accent should be louder than step 1
		QVERIFY(ons[0].ev.volume > ons[1].ev.volume);

		// Release both held keys -> no more arp steps should trigger
		chain.pushLiveMidiEvent(MidiFxEvent::Type::NoteOff, 60, 100, 0, 0);
		chain.pushLiveMidiEvent(MidiFxEvent::Type::NoteOff, 67, 100, 0, 0);
		auto afterRelease = runBlocks(chain, 40, 256, 120.0, 48000.0);
		int onsAfter = 0;
		for (const auto& t : afterRelease)
		{
			if (t.ev.type == MidiFxEvent::Type::NoteOn) { ++onsAfter; }
		}
		QCOMPARE(onsAfter, 0);

		// Verify Down direction starts on highest note when chord notes arrive simultaneously
		chain.reset();
		cfg.arpDirection = 1; // Down
		cfg.arpOctaves = 1;
		cfg.arpRatchet = 1;
		chain.setDeviceConfig(0, cfg);
		chain.pushLiveMidiEvent(MidiFxEvent::Type::NoteOn, 60, 100, 0, 0);
		chain.pushLiveMidiEvent(MidiFxEvent::Type::NoteOn, 67, 100, 0, 0);
		auto downEvs = runBlocks(chain, 1, 256, 120.0, 48000.0);
		QCOMPARE(static_cast<int>(downEvs.size()), 1);
		QCOMPARE(downEvs[0].ev.type, MidiFxEvent::Type::NoteOn);
		QCOMPARE(downEvs[0].ev.key, 67);

		// Test 2x ratchet doubles NoteOn count per step
		chain.reset();
		cfg.arpDirection = 0;
		cfg.arpOctaves = 1;
		cfg.arpRatchet = 2;
		chain.setDeviceConfig(0, cfg);
		chain.pushSequencedNote(60, 100, 0, 0, 11800); // ~2 sixteenth steps
		auto ratchetEvs = runBlocks(chain, 60, 256, 120.0, 48000.0);
		int ratchetOns = 0;
		int ratchetOffs = 0;
		for (const auto& t : ratchetEvs)
		{
			if (t.ev.type == MidiFxEvent::Type::NoteOn) { ++ratchetOns; }
			else { ++ratchetOffs; }
		}
		QCOMPARE(ratchetOns, 4);
		QCOMPARE(ratchetOffs, 4);
	}

	void testProbabilityHumanizeDeterminismAndStackingWithScaleLock()
	{
		auto buildChain = [](MidiFxChain& chain) {
			MidiFxDeviceConfig prob;
			prob.type = MidiFxType::ProbabilityHumanize;
			prob.probChance = 80.0f;
			prob.humanizeVelPct = 25.0f;
			prob.humanizeTimingMs = 10.0f;
			prob.pitchRandRange = 5;
			prob.pitchRandChance = 100.0f;
			prob.randomSeed = 4242u;
			chain.addDevice(prob);

			MidiFxDeviceConfig scale;
			scale.type = MidiFxType::ScaleLock;
			scale.scaleRoot = 2; // D
			scale.scaleType = 5; // Phrygian Dominant: D Eb F# G A Bb C -> pitch classes {2,3,6,7,9,10,0}
			scale.scaleMode = 0; // SnapNearest
			chain.addDevice(scale);
		};

		MidiFxChain c1;
		MidiFxChain c2;
		buildChain(c1);
		buildChain(c2);

		NoteVector src;
		for (int i = 0; i < 16; ++i)
		{
			src.push_back(new Note(TimePos(24), TimePos(i * 48), 62, 100, 0));
		}

		MidiFxBakeOptions opts;
		opts.bpm = 140.0;
		opts.sampleRate = 48000.0;
		opts.clipLengthTicks = DefaultTicksPerBar * 4;

		const auto baked1 = c1.bakeNotes(src, opts);
		const auto baked2 = c2.bakeNotes(src, opts);

		for (Note* n : src) { delete n; }

		// Deterministic: identical seed yields bit-identical note lists
		QCOMPARE(baked1.size(), baked2.size());
		QVERIFY(baked1.size() >= 6 && baked1.size() <= 16);

		const std::set<int> dPhrygianDom = {0, 2, 3, 6, 7, 9, 10};
		for (size_t i = 0; i < baked1.size(); ++i)
		{
			QCOMPARE(baked1[i].key(), baked2[i].key());
			QCOMPARE(baked1[i].pos(), baked2[i].pos());
			QCOMPARE(baked1[i].getVolume(), baked2[i].getVolume());
			// Every single randomized note must be locked to D Phrygian Dominant!
			QVERIFY(dPhrygianDom.count(baked1[i].key() % 12) == 1);
		}

		// Reorder test
		QVERIFY(c1.moveDevice(0, 1));
		QCOMPARE(c1.devices()[0].type, MidiFxType::ScaleLock);
		QCOMPARE(c1.devices()[1].type, MidiFxType::ProbabilityHumanize);
	}

	void testNoteEchoRepeatsDecayPitchShiftAndPanSpread()
	{
		MidiFxChain chain;
		MidiFxDeviceConfig cfg;
		cfg.type = MidiFxType::NoteEcho;
		cfg.echoDivision = 2;    // 1/8 = 0.25s = 12000 frames @ 120 BPM / 48 kHz
		cfg.echoRepeats = 3;
		cfg.echoDecayPct = 70.0f;
		cfg.echoPitchShift = 7;  // +7 semitones per echo
		cfg.echoPanSpread = 60;  // +60 / -60 / +60
		chain.addDevice(cfg);

		chain.pushSequencedNote(60, 100, 0, 0, 4000);
		auto evs = runBlocks(chain, 200, 256, 120.0, 48000.0);

		std::vector<TimedMidiEvent> ons;
		std::vector<TimedMidiEvent> offs;
		for (const auto& t : evs)
		{
			if (t.ev.type == MidiFxEvent::Type::NoteOn) { ons.push_back(t); }
			else { offs.push_back(t); }
		}

		// 1 dry + 3 echoes = 4 notes, all cleanly released
		QCOMPARE(static_cast<int>(ons.size()), 4);
		QCOMPARE(static_cast<int>(offs.size()), 4);

		QCOMPARE(ons[0].ev.key, 60);
		QCOMPARE(ons[1].ev.key, 67);
		QCOMPARE(ons[2].ev.key, 74);
		QCOMPARE(ons[3].ev.key, 81);

		// Monotonic velocity decay
		QVERIFY(ons[0].ev.volume > ons[1].ev.volume);
		QVERIFY(ons[1].ev.volume > ons[2].ev.volume);
		QVERIFY(ons[2].ev.volume > ons[3].ev.volume);

		// Alternating stereo pan spread
		QCOMPARE(ons[0].ev.panning, 0);
		QCOMPARE(ons[1].ev.panning, 60);
		QCOMPARE(ons[2].ev.panning, -60);
		QCOMPARE(ons[3].ev.panning, 60);

		// Spacing ~12000 frames
		QVERIFY(std::abs(ons[1].absFrame - ons[0].absFrame - 12000) <= 2);
		QVERIFY(std::abs(ons[2].absFrame - ons[1].absFrame - 12000) <= 2);
	}

	void testBakeToClipAndXmlRoundTrip()
	{
		auto* song = Engine::getSong();
		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		QVERIFY(track != nullptr);
		track->loadInstrument("tripleoscillator");

		// Stack ChordStrum (Major triad) -> Arpeggiator (1/8)
		MidiFxDeviceConfig chord;
		chord.type = MidiFxType::ChordStrum;
		chord.chordType = 1; // Major {0, 4, 7}
		track->midiFxChain()->addDevice(chord);

		MidiFxDeviceConfig arp;
		arp.type = MidiFxType::Arpeggiator;
		arp.arpRate = 1; // 1/8 (8 steps in 1 bar)
		arp.arpDirection = 0; // Up
		track->midiFxChain()->addDevice(arp);

		// XML round-trip via DataFile/QDomDocument
		QDomDocument doc(QStringLiteral("test"));
		QDomElement root = doc.createElement(QStringLiteral("trackroot"));
		doc.appendChild(root);
		track->saveTrackSpecificSettings(doc, root, false);

		auto* track2 = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		QVERIFY(track2 != nullptr);
		track2->loadTrackSpecificSettings(root);

		QCOMPARE(static_cast<int>(track2->midiFxChain()->deviceCount()), 2);
		QCOMPARE(track2->midiFxChain()->devices()[0].type, MidiFxType::ChordStrum);
		QCOMPARE(track2->midiFxChain()->devices()[0].chordType, 1);
		QCOMPARE(track2->midiFxChain()->devices()[1].type, MidiFxType::Arpeggiator);
		QCOMPARE(track2->midiFxChain()->devices()[1].arpRate, 1);

		// Create 1-bar MidiClip with a single C4 whole note and bake!
		auto* clip = dynamic_cast<MidiClip*>(track->createClip(TimePos(0)));
		QVERIFY(clip != nullptr);
		clip->addNote(Note(TimePos(DefaultTicksPerBar), TimePos(0), 60, 100, 0), false);
		clip->updateLength();

		const int bakedCount = track->bakeMidiFxToClip(clip, true);
		// 1 bar at 1/8 arp rate = 8 notes cycling C4(60), E4(64), G4(67)
		QCOMPARE(bakedCount, 8);
		QCOMPARE(static_cast<int>(clip->notes().size()), 8);
		QVERIFY(!track->midiFxChain()->hasEnabledDevices()); // bypassed after bake
		QCOMPARE(clip->notes()[0]->key(), 60);
		QCOMPARE(clip->notes()[1]->key(), 64);
		QCOMPARE(clip->notes()[2]->key(), 67);
		QCOMPARE(clip->notes()[3]->key(), 60);

		song->removeTrack(track2);
		delete track2;
		song->removeTrack(track);
		delete track;
	}

	void testLiveInstrumentTrackAndAudioEnginePlayback()
	{
		auto* song = Engine::getSong();
		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		QVERIFY(track != nullptr);
		QVERIFY(track->loadInstrument("tripleoscillator") != nullptr);

		// Add ChordStrum (Power 5th) + NoteEcho
		MidiFxDeviceConfig chord;
		chord.type = MidiFxType::ChordStrum;
		chord.chordType = 0; // Power 5th
		track->midiFxChain()->addDevice(chord);

		// Trigger live MidiNoteOn through InstrumentTrack::processInEvent
		track->processInEvent(MidiEvent(MidiNoteOn, 0, 60, 100));

		const f_cnt_t frames = Engine::audioEngine()->framesPerPeriod();
		std::vector<SampleFrame> scratch(static_cast<size_t>(frames));
		auto renderBlock = [&]() {
			Engine::audioEngine()->renderNextBuffer(
				InterleavedBufferView<float>(
					reinterpret_cast<float*>(scratch.data()), 2, scratch.size()));
		};

		float peak = 0.0f;
		for (int i = 0; i < 8; ++i)
		{
			renderBlock();
			for (f_cnt_t f = 0; f < frames; ++f)
			{
				peak = std::max(peak, std::abs(scratch[static_cast<size_t>(f)].left()));
				peak = std::max(peak, std::abs(scratch[static_cast<size_t>(f)].right()));
			}
		}
		QVERIFY2(peak > 0.01f, "Expected audible output from TripleOscillator driven by MidiFxChain");

		// Release note and silence
		track->processInEvent(MidiEvent(MidiNoteOff, 0, 60, 0));
		for (int i = 0; i < 4; ++i)
		{
			renderBlock();
		}
		track->silenceAllNotes(false);
		QVERIFY(!track->midiFxChain()->isEmpty());

		song->removeTrack(track);
		delete track;
	}

	void testMidiFxChainViewGuiSmoke()
	{
		auto* song = Engine::getSong();
		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		QVERIFY(track != nullptr);
		track->loadInstrument("tripleoscillator");

		gui::MidiFxChainView view(track);
		view.resize(340, 320);
		QCOMPARE(view.deviceCardCount(), 0);

		// Add all 5 MIDI FX devices and verify cards render cleanly
		for (int i = 0; i < static_cast<int>(MidiFxType::Count); ++i)
		{
			track->midiFxChain()->addDevice(static_cast<MidiFxType>(i));
		}
		QCoreApplication::processEvents();
		QCOMPARE(view.deviceCardCount(), static_cast<int>(MidiFxType::Count));

		const QPixmap shot = view.grab();
		QVERIFY(!shot.isNull());
		QVERIFY(shot.width() >= 300 && shot.height() >= 300);

		// Test Bake button path on a clip
		auto* clip = dynamic_cast<MidiClip*>(track->createClip(TimePos(0)));
		clip->addNote(Note(TimePos(DefaultTicksPerBar), TimePos(0), 60, 100, 0), false);
		view.bakeTrackClips();
		QVERIFY(!clip->notes().empty());
		QVERIFY(!track->midiFxChain()->hasEnabledDevices());

		view.setTrack(nullptr);
		song->removeTrack(track);
		delete track;
	}

	void testDiatonicChordAndEchoPropagation()
	{
		// ScaleLock(C Major) -> ChordStrum(Diatonic Triad: 0, +2, +4 scale steps)
		MidiFxChain chain;
		MidiFxDeviceConfig scale;
		scale.type = MidiFxType::ScaleLock;
		scale.scaleRoot = 0; // C
		scale.scaleType = 0; // Major
		chain.addDevice(scale);

		MidiFxDeviceConfig chord;
		chord.type = MidiFxType::ChordStrum;
		chord.chordType = 14; // Diatonic Triad
		chain.addDevice(chord);

		// C4 (60) -> C Major triad {60, 64, 67}
		chain.pushSequencedNote(60, 100, 0, 0, 2000);
		auto cTriad = runBlocks(chain, 12, 256, 120.0, 48000.0);
		std::vector<int> cKeys;
		for (const auto& t : cTriad)
		{
			if (t.ev.type == MidiFxEvent::Type::NoteOn) { cKeys.push_back(t.ev.key); }
		}
		QCOMPARE(cKeys, (std::vector<int>{60, 64, 67}));

		// D4 (62) -> D Minor triad {62, 65, 69} automatically!
		chain.reset();
		chain.pushSequencedNote(62, 100, 0, 0, 2000);
		auto dTriad = runBlocks(chain, 12, 256, 120.0, 48000.0);
		std::vector<int> dKeys;
		for (const auto& t : dTriad)
		{
			if (t.ev.type == MidiFxEvent::Type::NoteOn) { dKeys.push_back(t.ev.key); }
		}
		QCOMPARE(dKeys, (std::vector<int>{62, 65, 69}));

		// Diatonic NoteEcho (.offadd(+2)) in C Major: C4 (60) -> E4 (64) -> G4 (67)
		chain.removeDevice(1);
		MidiFxDeviceConfig echo;
		echo.type = MidiFxType::NoteEcho;
		echo.echoDivision = 0; // 1/16 = 6000 frames @ 120 BPM / 48 kHz
		echo.echoRepeats = 2;
		echo.echoPitchShift = 2;
		echo.echoDiatonic = true;
		chain.addDevice(echo);
		chain.reset();

		chain.pushSequencedNote(60, 100, 0, 0, 2000);
		auto echoEvs = runBlocks(chain, 80, 256, 120.0, 48000.0);
		std::vector<int> echoKeys;
		for (const auto& t : echoEvs)
		{
			if (t.ev.type == MidiFxEvent::Type::NoteOn) { echoKeys.push_back(t.ev.key); }
		}
		QCOMPARE(echoKeys, (std::vector<int>{60, 64, 67}));
	}

	void testStutterAndWhenCycleConditions()
	{
		// FoxDot .every(4, "stutter", count=4, division="1/16", pan=80)
		MidiFxChain chain;
		MidiFxDeviceConfig st;
		st.type = MidiFxType::Stutter;
		st.stutterDivision = 1; // 1/16
		st.stutterCount = 4;
		st.stutterGate = 70.0f;
		st.stutterPanSpread = 80;
		st.condMode = 2; // OnBarOfCycle
		st.condInterval = 4;
		st.condOffset = 4; // Bar 4 of 4 (0-indexed bar 3)
		chain.addDevice(st);

		// 4 bars, 1 half-note on beat 1 of each bar
		NoteVector src;
		for (int bar = 0; bar < 4; ++bar)
		{
			src.push_back(new Note(TimePos(DefaultTicksPerBar / 2), TimePos(bar * DefaultTicksPerBar), 60, 100, 0));
		}

		MidiFxBakeOptions opts;
		opts.bpm = 120.0;
		opts.sampleRate = 48000.0;
		opts.clipLengthTicks = DefaultTicksPerBar * 4;
		opts.maxTailTicks = DefaultTicksPerBar;

		const auto baked = chain.bakeNotes(src, opts);
		for (Note* n : src) { delete n; }

		// Bars 0,1,2 -> 1 dry note each (3); Bar 3 -> 4 stuttered hits = 7 notes total!
		QCOMPARE(static_cast<int>(baked.size()), 7);
		// Verify stereo ping-pong pan on the 4 bar-4 stutter hits
		QCOMPARE(baked[3].getPanning(), -80);
		QCOMPARE(baked[4].getPanning(), 80);
		QCOMPARE(baked[5].getPanning(), -80);
		QCOMPARE(baked[6].getPanning(), 80);

		// Also verify EveryNNotes (every 2nd note): note 1 passes dry, note 2 stutters
		st.condMode = 1; // EveryNNotes
		st.condInterval = 2;
		st.condOffset = 2;
		chain.setDeviceConfig(0, st);
		chain.reset();

		NoteVector twoNotes;
		twoNotes.push_back(new Note(TimePos(96), TimePos(0), 60, 100, 0));
		twoNotes.push_back(new Note(TimePos(96), TimePos(192), 62, 100, 0));
		opts.clipLengthTicks = DefaultTicksPerBar * 2;
		const auto baked2 = chain.bakeNotes(twoNotes, opts);
		for (Note* n : twoNotes) { delete n; }

		// Note 1 dry (1) + Note 2 stuttered (4) = 5 notes
		QCOMPARE(static_cast<int>(baked2.size()), 5);
		QCOMPARE(baked2[0].key(), 60);
		QCOMPARE(baked2[1].key(), 62);
		QCOMPARE(baked2[4].key(), 62);
	}

	void testFollowTrackModes()
	{
		auto* song = Engine::getSong();
		auto* bass = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		auto* lead = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		QVERIFY(bass != nullptr && lead != nullptr);
		bass->setName(QStringLiteral("FollowBass"));
		lead->setName(QStringLiteral("FollowLead"));

		// Publish F2 (41, pitch class 5 = F) on Bass
		MidiLivePitchBus::publishNoteOn(bass->livePitchUid(), 41);

		MidiFxDeviceConfig flw;
		flw.type = MidiFxType::Follow;
		flw.followTrackName = QStringLiteral("FollowBass");
		flw.followMode = 0; // FollowRoot
		flw.followTranspose = 0;
		lead->midiFxChain()->addDevice(flw);

		// Input C4 (60) -> transposed by F pitch class (+5) -> F4 (65)
		lead->midiFxChain()->pushSequencedNote(60, 100, 0, 0, 2000);
		auto rootEvs = runBlocks(*lead->midiFxChain(), 12, 256, 120.0, 48000.0);
		std::vector<int> rootKeys;
		for (const auto& t : rootEvs)
		{
			if (t.ev.type == MidiFxEvent::Type::NoteOn) { rootKeys.push_back(t.ev.key); }
		}
		QCOMPARE(rootKeys, (std::vector<int>{65}));

		// Now publish a C Major triad {60, 64, 67} on Bass and switch to FollowChord (+12 transpose)
		MidiLivePitchBus::clearTrack(bass->livePitchUid());
		MidiLivePitchBus::publishNoteOn(bass->livePitchUid(), 60);
		MidiLivePitchBus::publishNoteOn(bass->livePitchUid(), 64);
		MidiLivePitchBus::publishNoteOn(bass->livePitchUid(), 67);

		flw.followMode = 1; // FollowChord
		flw.followTranspose = 12;
		lead->midiFxChain()->setDeviceConfig(0, flw);
		lead->midiFxChain()->reset();

		lead->midiFxChain()->pushSequencedNote(60, 100, 0, 0, 2000);
		auto chordEvs = runBlocks(*lead->midiFxChain(), 12, 256, 120.0, 48000.0);
		std::vector<int> chordKeys;
		for (const auto& t : chordEvs)
		{
			if (t.ev.type == MidiFxEvent::Type::NoteOn) { chordKeys.push_back(t.ev.key); }
		}
		QCOMPARE(chordKeys, (std::vector<int>{72, 76, 79}));

		// Switch to FollowScale (snaps C#4=61 to nearest pitch class in {C, E, G} -> C4=60)
		flw.followMode = 2; // FollowScale
		flw.followTranspose = 0;
		lead->midiFxChain()->setDeviceConfig(0, flw);
		lead->midiFxChain()->reset();

		lead->midiFxChain()->pushSequencedNote(61, 100, 0, 0, 2000);
		auto scaleEvs = runBlocks(*lead->midiFxChain(), 12, 256, 120.0, 48000.0);
		std::vector<int> scaleKeys;
		for (const auto& t : scaleEvs)
		{
			if (t.ev.type == MidiFxEvent::Type::NoteOn) { scaleKeys.push_back(t.ev.key); }
		}
		QCOMPARE(scaleKeys, (std::vector<int>{60}));

		song->removeTrack(lead);
		delete lead;
		song->removeTrack(bass);
		delete bass;
	}

	void testFoxDotPythonSdkAndCliOverRpc()
	{
		OpenLoopsRpcServer server;
		const QString sockName = QStringLiteral("openloops-midifx-test-%1")
			.arg(QCoreApplication::applicationPid());
		QVERIFY(server.start(sockName));

		const QString pyCode = QStringLiteral(
			"import sys\n"
			"sys.path.insert(0, r'%1')\n"
			"from openloops import Studio, P\n"
			"s = Studio(socket_name=r'%2')\n"
			"bass = s.track('RpcBass', 'tripleoscillator')\n"
			"lead = s.track('RpcLead', 'tripleoscillator')\n"
			"mel = (P[0, 2, 4, 7] + 0).in_scale('D4', 'phrygian_dom')\n"
			"assert len(mel) == 4 and mel[0] == 62\n"
			"lead.loop(['D4'], steps='x...............', bar=0, bars=4)\n"
			"(lead.midifx.clear()\n"
			"    .scale('D', 'phrygian_dom')\n"
			"    .chord('diatonic_triad', strum_ms=10)\n"
			"    .every(4, 'stutter', count=4, division='1/16', pan=75)\n"
			"    .follow(bass, mode='root', transpose=12))\n"
			"devs = lead.midifx.list()\n"
			"assert len(devs) == 4, devs\n"
			"assert devs[0]['type'] == 'scale_lock' and devs[0]['root'] == 'D'\n"
			"assert devs[1]['type'] == 'chord_strum' and devs[1]['chord'] == 'Diatonic Triad'\n"
			"assert devs[2]['type'] == 'stutter' and devs[2]['when'] == 'bar' and devs[2]['every'] == 4\n"
			"assert devs[3]['type'] == 'follow' and devs[3]['source'] == 'RpcBass'\n"
			"lead.midifx.remove(3)\n"
			"baked = lead.midifx.bake(bypass=True)\n"
			"assert baked['baked_notes'] >= 3, baked\n"
			"assert baked['has_enabled'] is False\n"
			"print('FOXDOT_SDK_OK')\n"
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
		QVERIFY2(proc.state() == QProcess::NotRunning, "Python FoxDot SDK test timed out");
		const QByteArray stdoutBytes = proc.readAllStandardOutput();
		const QByteArray stderrBytes = proc.readAllStandardError();
		QVERIFY2(proc.exitCode() == 0, qPrintable(QStringLiteral("Python failed:\n%1\n%2")
			.arg(QString::fromUtf8(stdoutBytes), QString::fromUtf8(stderrBytes))));
		QVERIFY(stdoutBytes.contains("FOXDOT_SDK_OK"));

		// Verify openloops-cli midifx subcommand end-to-end
		QProcess cli;
		cli.start(QStringLiteral("python3"), {
			QStringLiteral(OPENLOOPS_PYTHON_DIR "/openloops_cli.py"),
			QStringLiteral("--socket"), sockName,
			QStringLiteral("--json"),
			QStringLiteral("midifx"), QStringLiteral("list"), QStringLiteral("RpcLead")
		});
		QVERIFY(cli.waitForStarted(5000));
		timer.restart();
		while (cli.state() == QProcess::Running && timer.elapsed() < 10000)
		{
			QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
		}
		QCOMPARE(cli.exitCode(), 0);
		const QByteArray cliOut = cli.readAllStandardOutput();
		QVERIFY(cliOut.contains("\"scale_lock\""));
		QVERIFY(cliOut.contains("\"stutter\""));

		server.stop();
	}

	void testLivePatternMiniNotationAlternationSubdivChordsEuclidAndTies()
	{
		// Helper to simulate N ticks of a clip block through MidiFxChain at 120 BPM, 48 kHz (500 frames/tick)
		auto simulateClipTicks = [](MidiFxChain& chain, tick_t startRelTick, tick_t tickCount, tick_t clipEndTick, uintptr_t clipId) {
			constexpr double bpm = 120.0;
			constexpr double sr = 48000.0;
			constexpr f_cnt_t fpt = 500; // (48000 * 60 / 120) / 48 = 500 exact frames/tick
			std::vector<TimedMidiEvent> out;
			std::array<MidiFxEvent, MidiFxChain::kMaxEventsPerBlock> buf{};
			int64_t absBase = 0;
			for (tick_t t = 0; t < tickCount; ++t)
			{
				const tick_t relTick = startRelTick + t;
				if (relTick >= 0 && relTick < clipEndTick)
				{
					chain.pushClipTickSpan(relTick, clipEndTick, 0, fpt, clipId);
				}
				const int curBar = static_cast<int>(std::max<tick_t>(0, relTick) / DefaultTicksPerBar);
				const size_t n = chain.processBlock(fpt, bpm, sr, buf.data(), buf.size(), curBar);
				for (size_t i = 0; i < n; ++i)
				{
					out.push_back(TimedMidiEvent{absBase + static_cast<int64_t>(buf[i].frameOffset), buf[i]});
				}
				absBase += fpt;
			}
			return out;
		};

		// 1. Scale degrees + `< >` per-pass alternation: C Minor (C=60, D=62, Eb=63, F=65, G=67, Ab=68, Bb=70, C5=72)
		{
			MidiFxChain chain;
			MidiFxDeviceConfig pat;
			pat.type = MidiFxType::Pattern;
			pat.patternNotes = QStringLiteral("0 2 4 <7 5>");
			pat.patternRate = 3; // 1/4 (48 ticks/step -> 4 steps = 192 ticks = 1 bar)
			pat.patternRoot = 0; // C
			pat.patternScale = 2; // Minor (index 2 in patternScaleNames)
			pat.patternBaseOctave = 4; // C4 = 60
			pat.patternGate = 80.0f;
			chain.addDevice(pat);

			const auto diag = MidiFxChain::validatePatternConfig(pat);
			QVERIFY(diag.valid);
			QCOMPARE(diag.topSteps, 4);
			QCOMPARE(diag.cyclePasses, 2);

			// Run a 2-bar block (384 ticks) + 4 extra drain ticks
			const auto evs = simulateClipTicks(chain, 0, 388, 384, 1u);
			std::vector<int> noteOns;
			int noteOffCount = 0;
			for (const auto& e : evs)
			{
				if (e.ev.type == MidiFxEvent::Type::NoteOn) { noteOns.push_back(e.ev.key); }
				else { ++noteOffCount; }
			}
			// Pass 0: 0, 2, 4, 7 -> 60, 63, 67, 72; Pass 1: 0, 2, 4, 5 -> 60, 63, 67, 68
			const std::vector<int> expected = {60, 63, 67, 72, 60, 63, 67, 68};
			QCOMPARE(noteOns, expected);
			QCOMPARE(noteOffCount, 8);

			// Live-coding mid-keystroke resilience: unclosed '<' keeps playing previous valid pattern!
			pat.patternNotes = QStringLiteral("0 2 4 <7 ");
			QVERIFY(!MidiFxChain::validatePatternConfig(pat).valid);
			chain.setDeviceConfig(0, pat);
			const auto liveEvs = simulateClipTicks(chain, 0, 194, 192, 2u);
			int liveOnCount = 0;
			for (const auto& e : liveEvs)
			{
				if (e.ev.type == MidiFxEvent::Type::NoteOn) { ++liveOnCount; }
			}
			QCOMPARE(liveOnCount, 4);
		}

		// 2. Ties (`_`), Rests (`~`), Subdivisions (`[2 3]`), Chords `(0, 2, 4)`, and Polymetric Dur / Oct / Vel
		{
			MidiFxChain chain;
			MidiFxDeviceConfig pat;
			pat.type = MidiFxType::Pattern;
			pat.patternNotes = QStringLiteral("0 _ ~ [2 3] (0, 2, 4)");
			pat.patternDur = QStringLiteral("1 1 1 1 2"); // 6 beats total at 1/4 = 288 ticks
			pat.patternOct = QStringLiteral("0 1 0 0");
			pat.patternVel = QStringLiteral("120 80 95 110");
			pat.patternRate = 3; // 1/4 (48 ticks)
			pat.patternRoot = 0; // C
			pat.patternScale = 1; // Major (C=60, D=62, E=64, F=65, G=67)
			pat.patternBaseOctave = 4;
			pat.patternGate = 100.0f;
			chain.addDevice(pat);

			const auto evs = simulateClipTicks(chain, 0, 292, 288, 10u);
			std::vector<TimedMidiEvent> ons;
			std::vector<TimedMidiEvent> offs;
			for (const auto& e : evs)
			{
				if (e.ev.type == MidiFxEvent::Type::NoteOn) { ons.push_back(e); }
				else { offs.push_back(e); }
			}
			// Step 0 (`0 _` = 2 beats = 96 ticks * 500 = 48000 frames): 1 NoteOn (C4=60, vel=120)
			// Step 2 (`~` = rest): 0 notes
			// Step 3 (`[2 3]`): 2 NoteOns -> E5 (76, oct=+1, vel=80) at beat 3 (72000) & F4 (65, oct=0, vel=95) at beat 3.5 (84000)
			// Step 4 (`(0,2,4)`): 3 chord NoteOns -> C4 (60), E4 (64), G4 (67) with vel=110 at beat 4 (96000)
			QCOMPARE(static_cast<int>(ons.size()), 6);
			QCOMPARE(ons[0].ev.key, 60);
			QCOMPARE(ons[0].ev.volume, 120);
			QCOMPARE(ons[0].absFrame, int64_t{0});
			// Verify `0 _` tied across 2 beats (48000 frames)
			int64_t firstOffFrame = -1;
			for (const auto& o : offs)
			{
				if (o.ev.tag == ons[0].ev.tag) { firstOffFrame = o.absFrame; break; }
			}
			QCOMPARE(firstOffFrame, int64_t{48000});

			QCOMPARE(ons[1].ev.key, 76); // E5 (oct +1)
			QCOMPARE(ons[1].ev.volume, 80);
			QCOMPARE(ons[1].absFrame, int64_t{72000});

			QCOMPARE(ons[2].ev.key, 65); // F4
			QCOMPARE(ons[2].ev.volume, 95);
			QCOMPARE(ons[2].absFrame, int64_t{84000});

			std::set<int> chordKeys = {ons[3].ev.key, ons[4].ev.key, ons[5].ev.key};
			QCOMPARE(chordKeys, (std::set<int>{60, 64, 67}));
			QCOMPARE(ons[3].ev.volume, 110);
			QCOMPARE(ons[3].absFrame, int64_t{96000});
		}

		// 3. Euclidean 3-over-8 rhythm (`0(3,8)` in 1 Bar Cycle = 192 ticks -> hits at steps 0, 3, 6 -> ticks 0, 72, 144)
		{
			MidiFxChain chain;
			MidiFxDeviceConfig pat;
			pat.type = MidiFxType::Pattern;
			pat.patternNotes = QStringLiteral("0(3,8)");
			pat.patternRate = 5; // 1 Bar (Cycle)
			chain.addDevice(pat);

			const auto evs = simulateClipTicks(chain, 0, 194, 192, 20u);
			std::vector<int64_t> hitTicks;
			for (const auto& e : evs)
			{
				if (e.ev.type == MidiFxEvent::Type::NoteOn)
				{
					hitTicks.push_back(e.absFrame / 500);
				}
			}
			const std::vector<int64_t> expectedTicks = {0, 72, 144};
			QCOMPARE(hitTicks, expectedTicks);
		}
	}

	void testLivePatternSongBlocksGapRestartAndPatternLoopAdvance()
	{
		constexpr double bpm = 120.0;
		constexpr double sr = 48000.0;
		constexpr f_cnt_t fpt = 500;

		MidiFxChain chain;
		MidiFxDeviceConfig pat;
		pat.type = MidiFxType::Pattern;
		pat.patternNotes = QStringLiteral("0 2 4 <7 5 9>"); // 3-pass alternation: 72, 68, 75 in C Minor
		pat.patternRate = 3; // 1/4 (4 notes = 1 bar)
		pat.patternRoot = 0;
		pat.patternScale = 2; // C Minor
		pat.patternBaseOctave = 4;
		pat.patternGate = 90.0f;
		chain.addDevice(pat);

		std::array<MidiFxEvent, MidiFxChain::kMaxEventsPerBlock> buf{};
		auto runTick = [&](bool hasClip, tick_t relTick, tick_t endTick, uintptr_t clipId) {
			std::vector<int> ons;
			if (hasClip)
			{
				chain.pushClipTickSpan(relTick, endTick, 0, fpt, clipId);
			}
			const size_t n = chain.processBlock(fpt, bpm, sr, buf.data(), buf.size(), 0);
			for (size_t i = 0; i < n; ++i)
			{
				if (buf[i].type == MidiFxEvent::Type::NoteOn) { ons.push_back(buf[i].key); }
			}
			return ons;
		};

		// A) Global Song Block 1 (1 bar, clipId=101): plays Pass 0 (60, 63, 67, 72)
		std::vector<int> block1Ons;
		for (tick_t t = 0; t < 192; ++t)
		{
			for (int k : runTick(true, t, 192, 101u)) { block1Ons.push_back(k); }
		}
		QCOMPARE(block1Ons, (std::vector<int>{60, 63, 67, 72}));

		// B) 1-Bar Silent Gap on Song Timeline (no clip present): MUST emit 0 NoteOns!
		std::vector<int> gapOns;
		for (tick_t t = 0; t < 192; ++t)
		{
			for (int k : runTick(false, 0, 192, 0u)) { gapOns.push_back(k); }
		}
		QVERIFY(gapOns.empty());

		// C) Global Song Block 2 (2 bars, clipId=102): MUST restart at Pass 0 (72), then advance to Pass 1 (68)!
		std::vector<int> block2Ons;
		for (tick_t t = 0; t < 384; ++t)
		{
			for (int k : runTick(true, t, 384, 102u)) { block2Ons.push_back(k); }
		}
		QCOMPARE(block2Ons, (std::vector<int>{60, 63, 67, 72, 60, 63, 67, 68}));

		// D) Seamless 1-bar looping Pattern (clipId=303 wrapping 191 -> 0 three times):
		//    MUST advance `<7 5 9>` across contiguous repeats (72 -> 68 -> 75)!
		chain.reset();
		std::vector<int> loopFourthNotes;
		for (int rep = 0; rep < 3; ++rep)
		{
			std::vector<int> repOns;
			for (tick_t t = 0; t < 192; ++t)
			{
				for (int k : runTick(true, t, 192, 303u)) { repOns.push_back(k); }
			}
			QCOMPARE(static_cast<int>(repOns.size()), 4);
			loopFourthNotes.push_back(repOns.back());
		}
		QCOMPARE(loopFourthNotes, (std::vector<int>{72, 68, 75}));
	}

	void testStackedLivePatternsBakeEmptyClipXmlAndLiveAudition()
	{
		auto* song = Engine::getSong();
		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		QVERIFY(track != nullptr);
		track->setName(QStringLiteral("LiveCodeLead"));

		// Stack 2 Live Pattern devices:
		//   Device 1 (Harmonic Root Progression): 2-Bar Cycle playing `0 5` in C Minor -> Bar 1 = C4 (60), Bar 2 = Ab4 (68)
		//   Device 2 (Diatonic Riff following Device 1): 1/4 rate playing `0 2 4 7` in Upstream Scale
		MidiFxDeviceConfig chordRoots;
		chordRoots.type = MidiFxType::Pattern;
		chordRoots.patternNotes = QStringLiteral("0 5");
		chordRoots.patternRate = 6; // 2 Bars (Cycle) -> 1 bar per chord root
		chordRoots.patternRoot = 0; // C
		chordRoots.patternScale = 2; // C Minor
		chordRoots.patternBaseOctave = 4;
		chordRoots.patternGate = 100.0f;
		track->midiFxChain()->addDevice(chordRoots);

		MidiFxDeviceConfig riff;
		riff.type = MidiFxType::Pattern;
		riff.patternNotes = QStringLiteral("0 2 4 7");
		riff.patternRate = 3; // 1/4
		riff.patternScale = 0; // Inherit Upstream Scale (C Minor from Device 1!)
		riff.patternBaseOctave = 4;
		riff.patternInputMode = 0; // Auto (Transpose from Device 1's root!)
		riff.patternGate = 80.0f;
		track->midiFxChain()->addDevice(riff);

		QVERIFY(track->midiFxChain()->hasEnabledPatternGenerator());

		// XML persistence round-trip check
		{
			QDomDocument doc;
			QDomElement root = doc.createElement(QStringLiteral("test"));
			doc.appendChild(root);
			track->midiFxChain()->saveSettings(doc, root);

			MidiFxChain restored;
			const QDomElement chainEl = root.firstChildElement(QStringLiteral("midifxchain"));
			QVERIFY(!chainEl.isNull());
			restored.loadSettings(chainEl);
			QCOMPARE(static_cast<int>(restored.deviceCount()), 2);
			QCOMPARE(restored.devices()[0].type, MidiFxType::Pattern);
			QCOMPARE(restored.devices()[0].patternNotes, QStringLiteral("0 5"));
			QCOMPARE(restored.devices()[1].patternScale, 0);
		}

		// Create a completely EMPTY 2-bar MidiClip block on the Song timeline and Bake it via MidiFxChainView!
		auto* emptyBlock = dynamic_cast<MidiClip*>(track->createClip(TimePos(0)));
		QVERIFY(emptyBlock != nullptr);
		emptyBlock->setAutoResize(false);
		emptyBlock->changeLength(TimePos(2, 0)); // 2 bars (384 ticks), 0 notes inside
		QVERIFY(emptyBlock->notes().empty());

		gui::MidiFxChainView view(track);
		view.bakeTrackClips();

		// Baked notes should now populate the empty 2-bar block:
		//   Bar 1 (C minor triad + oct): 60, 63, 67, 72
		//   Bar 2 (Ab major triad + oct in C Minor): 68, 72, 75, 80
		const auto& bakedNotes = emptyBlock->notes();
		QCOMPARE(static_cast<int>(bakedNotes.size()), 8);
		std::vector<int> bakedKeys;
		for (const Note* n : bakedNotes) { bakedKeys.push_back(n->key()); }
		const std::vector<int> expectedKeys = {60, 63, 67, 72, 68, 72, 75, 80};
		QCOMPARE(bakedKeys, expectedKeys);
		QVERIFY(!track->midiFxChain()->hasEnabledDevices()); // Bypassed after bake

		// Re-enable Device 2 alone and verify live keyboard hold-to-audition when transport is stopped
		track->midiFxChain()->removeDevice(0);
		track->midiFxChain()->setDeviceEnabled(0, true);
		track->midiFxChain()->reset();
		// Press F4 (65) live -> degree 0 in C Minor at F4 = 65
		track->midiFxChain()->pushLiveMidiEvent(MidiFxEvent::Type::NoteOn, 65, 100, 0, 0);
		auto liveOnEvs = runBlocks(*track->midiFxChain(), 4, 256, 120.0, 48000.0);
		QVERIFY(!liveOnEvs.empty());
		QCOMPARE(liveOnEvs[0].ev.type, MidiFxEvent::Type::NoteOn);
		QCOMPARE(liveOnEvs[0].ev.key, 65);
		// Release F4 -> emits immediate NoteOff so nothing hangs
		track->midiFxChain()->pushLiveMidiEvent(MidiFxEvent::Type::NoteOff, 65, 100, 0, 10);
		auto liveOffEvs = runBlocks(*track->midiFxChain(), 1, 256, 120.0, 48000.0);
		bool gotOff = false;
		for (const auto& e : liveOffEvs)
		{
			if (e.ev.type == MidiFxEvent::Type::NoteOff && e.ev.key == 65) { gotOff = true; }
		}
		QVERIFY(gotOff);

		song->removeTrack(track);
		delete track;
	}

	void testMidiFxChainViewLayoutNoClipping()
	{
		auto* song = Engine::getSong();
		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		QVERIFY(track != nullptr);

		MidiFxDeviceConfig livePat;
		livePat.type = MidiFxType::Pattern;
		livePat.patternNotes = QStringLiteral("0 [2 4] <7 [6 5]> (0, 2, 4)");
		livePat.patternDur = QStringLiteral("1 0.5 0.5 <2 1>");
		livePat.patternOct = QStringLiteral("0 0 1 <0 -1>");
		livePat.patternVel = QStringLiteral("110 80 95 75");
		livePat.patternRate = 5; // 1 Bar (Cycle)
		livePat.patternRoot = 0; // C
		livePat.patternScale = 2; // Minor
		track->midiFxChain()->addDevice(livePat);

		MidiFxDeviceConfig scale;
		scale.type = MidiFxType::ScaleLock;
		scale.scaleRoot = 2; // D
		scale.scaleType = 1; // Natural Minor
		track->midiFxChain()->addDevice(scale);

		MidiFxDeviceConfig arp;
		arp.type = MidiFxType::Arpeggiator;
		arp.arpRate = 2; // 1/16
		arp.arpDirection = 2; // Up & Down
		track->midiFxChain()->addDevice(arp);

		MidiFxDeviceConfig stutter;
		stutter.type = MidiFxType::Stutter;
		stutter.stutterDivision = 0; // 1/8
		stutter.stutterCount = 6;
		stutter.stutterGate = 40.0f;
		stutter.stutterPitchStep = 2;
		stutter.stutterPanSpread = 53;
		stutter.stutterVelRamp = 60.0f;
		stutter.stutterDiatonic = true;
		stutter.condMode = 1; // Every N Notes
		stutter.condOffset = 2;
		stutter.condInterval = 4;
		track->midiFxChain()->addDevice(stutter);

		gui::MidiFxChainView view(track);
		view.resize(296, 250);
		view.show();
		QCoreApplication::processEvents();

		auto* scrollArea = view.findChild<QScrollArea*>();
		QVERIFY(scrollArea != nullptr);
		const int viewportW = scrollArea->viewport()->width();
		QVERIFY2(viewportW >= 250, qPrintable(QStringLiteral("Viewport too narrow: %1").arg(viewportW)));

		// Verify top-level toolbar buttons fit inside the view width
		for (auto* btn : view.findChildren<QPushButton*>(QString(), Qt::FindDirectChildrenOnly))
		{
			if (btn->isVisible())
			{
				QVERIFY2(btn->geometry().right() < view.width(),
					qPrintable(QStringLiteral("Toolbar button '%1' clipped: right=%2 viewW=%3")
						.arg(btn->text()).arg(btn->geometry().right()).arg(view.width())));
			}
		}

		// Verify every device card uses scoped QFrame#midiFxCard and zero children clip horizontally
		const auto cards = view.findChildren<QFrame*>(QStringLiteral("midiFxCard"));
		QCOMPARE(cards.size(), 4);
		for (QFrame* card : cards)
		{
			QVERIFY2(card->styleSheet().contains(QStringLiteral("QFrame#midiFxCard")),
				"Card stylesheet must be scoped to QFrame#midiFxCard so child QLabels do not inherit borders");
			QVERIFY2(card->width() <= viewportW,
				qPrintable(QStringLiteral("Card overflowed viewport: cardW=%1 viewportW=%2")
					.arg(card->width()).arg(viewportW)));
			for (QWidget* child : card->findChildren<QWidget*>(QString(), Qt::FindDirectChildrenOnly))
			{
				if (child->isVisible())
				{
					QVERIFY2(child->geometry().right() < card->width(),
						qPrintable(QStringLiteral("Child widget %1 clipped in card: right=%2 cardW=%3")
							.arg(QString::fromLatin1(child->metaObject()->className()))
							.arg(child->geometry().right()).arg(card->width())));
				}
			}
		}

		// Optional screenshot capture for visual verification
		const QByteArray dumpPath = qgetenv("OPENLOOPS_DUMP_UI_PNG");
		if (!dumpPath.isEmpty())
		{
			view.resize(420, 520);
			QCoreApplication::processEvents();
			view.grab().save(QString::fromUtf8(dumpPath));
		}

		song->removeTrack(track);
		delete track;
	}

	void testParallelDrumLayersAndMnemonics()
	{
		// 1. Parallel `|` layers with DrumRack GM mnemonics + alternation
		MidiFxDeviceConfig drumCfg;
		drumCfg.type = MidiFxType::Pattern;
		drumCfg.patternNotes = QStringLiteral("bd ~ sd ~ | hh*4 | ~ ~ ~ <~ oh>");
		drumCfg.patternRate = 5; // 1 Bar (Cycle) = 192 ticks
		drumCfg.patternRoot = 0;
		drumCfg.patternScale = 13; // Chromatic / Drums
		drumCfg.patternBaseOctave = 2; // C2 (36)
		drumCfg.patternGate = 80.0f;

		const auto diag = MidiFxChain::validatePatternConfig(drumCfg);
		QVERIFY2(diag.valid, qPrintable(diag.error));
		QCOMPARE(diag.layerCount, 3);
		QCOMPARE(diag.cyclePasses, 2);

		// Bake 2 bars (384 ticks):
		//   Bar 1 (pass 0): bd@0 (36), sd@96 (38), hh@0,48,96,144 (42), no oh
		//   Bar 2 (pass 1): bd@192 (36), sd@288 (38), hh@192,240,288,336 (42), oh@336 (46)
		const auto notes = MidiFxChain::bakeStandaloneCodeConfig(drumCfg, DefaultTicksPerBar * 2, 120.0, 48000.0);
		int bdCount = 0;
		int sdCount = 0;
		int hhCount = 0;
		int ohCount = 0;
		tick_t ohTick = -1;
		for (const Note& n : notes)
		{
			if (n.key() == 36) { ++bdCount; }
			else if (n.key() == 38) { ++sdCount; }
			else if (n.key() == 42) { ++hhCount; }
			else if (n.key() == 46) { ++ohCount; ohTick = n.pos().getTicks(); }
		}
		QCOMPARE(bdCount, 2);
		QCOMPARE(sdCount, 2);
		QCOMPARE(hhCount, 8);
		QCOMPARE(ohCount, 1);
		QCOMPARE(ohTick, tick_t{336});

		// 2. Accent / normal / ghost single-hit tokens (X = 130%, x = 100%, o = 58%) on A4 (69)
		MidiFxDeviceConfig hitCfg;
		hitCfg.type = MidiFxType::Pattern;
		hitCfg.patternNotes = QStringLiteral("X x o ~");
		hitCfg.patternRate = 5; // 1 Bar
		hitCfg.patternRoot = 9; // A
		hitCfg.patternScale = 13;
		hitCfg.patternBaseOctave = 4; // A4 = 69
		hitCfg.patternVel = QStringLiteral("100");
		const auto hitNotes = MidiFxChain::bakeStandaloneCodeConfig(hitCfg, DefaultTicksPerBar, 120.0, 48000.0);
		QCOMPARE(static_cast<int>(hitNotes.size()), 3);
		QCOMPARE(hitNotes[0].key(), 69);
		QCOMPARE(hitNotes[1].key(), 69);
		QCOMPARE(hitNotes[2].key(), 69);
		QCOMPARE(hitNotes[0].getVolume(), volume_t{130});
		QCOMPARE(hitNotes[1].getVolume(), volume_t{100});
		QCOMPARE(hitNotes[2].getVolume(), volume_t{58});
	}

	void testProbabilitySlowInlineOctaveAndPhaseLockedHotSwap()
	{
		// 1. Probability `?` / `?P`
		MidiFxDeviceConfig probZero;
		probZero.type = MidiFxType::Pattern;
		probZero.patternNotes = QStringLiteral("0?0 2?0 4?0 7?0");
		probZero.patternRate = 5; // 1 Bar
		probZero.patternRoot = 0;
		probZero.patternScale = 2; // Minor
		probZero.patternBaseOctave = 4;
		QVERIFY(MidiFxChain::validatePatternConfig(probZero).valid);
		const auto zeroNotes = MidiFxChain::bakeStandaloneCodeConfig(probZero, DefaultTicksPerBar * 2, 120.0, 48000.0);
		QCOMPARE(static_cast<int>(zeroNotes.size()), 0);

		MidiFxDeviceConfig probHalf = probZero;
		probHalf.patternNotes = QStringLiteral("0? 2? 4? 7?");
		const auto halfNotes = MidiFxChain::bakeStandaloneCodeConfig(probHalf, DefaultTicksPerBar * 8, 120.0, 48000.0);
		QVERIFY2(halfNotes.size() > 4 && halfNotes.size() < 30,
			qPrintable(QStringLiteral("Expected ~16/32 probabilistic hits, got %1").arg(halfNotes.size())));

		// 2. Slow `/N`: `<0 2 4 7>/2` plays each element for 2 cycles -> 8-pass cycle
		MidiFxDeviceConfig slowAlt = probZero;
		slowAlt.patternNotes = QStringLiteral("<0 2 4 7>/2");
		const auto slowAltDiag = MidiFxChain::validatePatternConfig(slowAlt);
		QVERIFY(slowAltDiag.valid);
		QCOMPARE(slowAltDiag.cyclePasses, 8);
		const auto slowAltNotes = MidiFxChain::bakeStandaloneCodeConfig(slowAlt, DefaultTicksPerBar * 8, 120.0, 48000.0);
		QCOMPARE(static_cast<int>(slowAltNotes.size()), 8);
		// C Minor: 0=60, 2=63, 4=67, 7=72
		const std::vector<int> expectedSlowAlt = {60, 60, 63, 63, 67, 67, 72, 72};
		std::vector<int> gotSlowAlt;
		for (const auto& n : slowAltNotes) { gotSlowAlt.push_back(n.key()); }
		QCOMPARE(gotSlowAlt, expectedSlowAlt);

		// Slow `/N` on Seq group: `[0 2 4 7]/2` plays [0 2] on bar 1 and [4 7] on bar 2
		MidiFxDeviceConfig slowSeq = probZero;
		slowSeq.patternNotes = QStringLiteral("[0 2 4 7]/2");
		const auto slowSeqDiag = MidiFxChain::validatePatternConfig(slowSeq);
		QVERIFY(slowSeqDiag.valid);
		QCOMPARE(slowSeqDiag.cyclePasses, 2);
		const auto slowSeqNotes = MidiFxChain::bakeStandaloneCodeConfig(slowSeq, DefaultTicksPerBar * 2, 120.0, 48000.0);
		QCOMPARE(static_cast<int>(slowSeqNotes.size()), 4);
		const std::vector<int> expectedSlowSeq = {60, 63, 67, 72};
		std::vector<int> gotSlowSeq;
		for (const auto& n : slowSeqNotes) { gotSlowSeq.push_back(n.key()); }
		QCOMPARE(gotSlowSeq, expectedSlowSeq);
		QCOMPARE(slowSeqNotes[0].pos().getTicks(), tick_t{0});
		QCOMPARE(slowSeqNotes[1].pos().getTicks(), tick_t{96});
		QCOMPARE(slowSeqNotes[2].pos().getTicks(), tick_t{192});
		QCOMPARE(slowSeqNotes[3].pos().getTicks(), tick_t{288});

		// 3. Inline octave shorthand: ' / ^ (+1 oct) and ` (-1 oct)
		MidiFxDeviceConfig octCfg = probZero;
		octCfg.patternNotes = QStringLiteral("0 0' 0^ 0`");
		const auto octNotes = MidiFxChain::bakeStandaloneCodeConfig(octCfg, DefaultTicksPerBar, 120.0, 48000.0);
		QCOMPARE(static_cast<int>(octNotes.size()), 4);
		QCOMPARE(octNotes[0].key(), 60); // C4
		QCOMPARE(octNotes[1].key(), 72); // C5
		QCOMPARE(octNotes[2].key(), 72); // C5
		QCOMPARE(octNotes[3].key(), 48); // C3

		// 4. Phase-locked Stage-0 hot-swap preserves `< >` alternation pass
		MidiFxChain chain;
		MidiFxDeviceConfig cfgA = probZero;
		cfgA.patternNotes = QStringLiteral("<0 2 4 7>");
		MidiFxChain::ClipCodeSnapshot snapA{};
		snapA.revision = 1;
		snapA.patternRate = cfgA.patternRate;
		snapA.patternRoot = cfgA.patternRoot;
		snapA.patternScale = cfgA.patternScale;
		snapA.patternBaseOctave = cfgA.patternBaseOctave;
		snapA.patternGate = cfgA.patternGate;
		snapA.patternSwing = cfgA.patternSwing;
		QVERIFY(MidiFxChain::compilePatternForClip(cfgA, snapA.compiled, nullptr));

		MidiFxDeviceConfig cfgB = cfgA;
		cfgB.patternNotes = QStringLiteral("<0 2 5 7>");
		MidiFxChain::ClipCodeSnapshot snapB = snapA;
		snapB.revision = 2;
		QVERIFY(MidiFxChain::compilePatternForClip(cfgB, snapB.compiled, nullptr));

		const uintptr_t clipId = 0x12345;
		const f_cnt_t fpt = 500; // 1 tick = 500 frames
		std::vector<int> emittedKeys;
		auto stepTicks = [&](const MidiFxChain::ClipCodeSnapshot* snap, int barIdx) {
			for (tick_t t = 0; t < DefaultTicksPerBar; ++t)
			{
				chain.pushClipCodeTickSpan(snap, t, DefaultTicksPerBar, 0, fpt, clipId);
				MidiFxEvent out[32];
				const size_t n = chain.processBlock(fpt, 120.0, 48000.0, out, 32, barIdx);
				for (size_t i = 0; i < n; ++i)
				{
					if (out[i].type == MidiFxEvent::Type::NoteOn) { emittedKeys.push_back(out[i].key); }
				}
			}
		};

		// Bar 0 (pass 0): 0 -> C4 (60); Bar 1 (pass 1): 2 -> Eb4 (63)
		stepTicks(&snapA, 0);
		stepTicks(&snapA, 1);
		// Hot-swap to snapB before Bar 2 -> must continue at pass 2 (degree 5 = Ab4 = 68), NOT reset to pass 0 (60)!
		stepTicks(&snapB, 2);
		QCOMPARE(static_cast<int>(emittedKeys.size()), 3);
		QCOMPARE(emittedKeys[0], 60);
		QCOMPARE(emittedKeys[1], 63);
		QCOMPARE(emittedKeys[2], 68);
		QVERIFY(chain.clipCodeLiveStatus().active);
		QCOMPARE(chain.clipCodeLiveStatus().passIndex, 2);
	}

	void testTonnetzNeoRiemannianTextPatterns()
	{
		// Helper to compile a pattern and evaluate 1 bar of NoteOn groups by tick
		auto evalBar = [](const QString& notes, int baseOct = 3, int bars = 1) {
			MidiFxDeviceConfig cfg;
			cfg.type = MidiFxType::Pattern;
			cfg.patternNotes = notes;
			cfg.patternRate = 5; // 1 Bar Cycle
			cfg.patternBaseOctave = baseOct;
			cfg.patternGate = 85.0f;

			QString err;
			MidiFxChain::ClipCodeSnapshot snap;
			snap.revision = 1;
			snap.patternRate = cfg.patternRate;
			snap.patternBaseOctave = cfg.patternBaseOctave;
			snap.patternGate = cfg.patternGate;
			if (!MidiFxChain::compilePatternForClip(cfg, snap.compiled, &err))
			{
				qWarning() << "Tonnetz compile error:" << err;
				return std::vector<std::vector<int>>{};
			}

			MidiFxChain chain;
			std::vector<std::vector<int>> chords;
			const uintptr_t clipId = 0x7777;
			const f_cnt_t fpt = 500;
			for (int b = 0; b < bars; ++b)
			{
				for (tick_t t = 0; t < DefaultTicksPerBar; ++t)
				{
					chain.pushClipCodeTickSpan(&snap, t, DefaultTicksPerBar, 0, fpt, clipId);
					MidiFxEvent out[64];
					const size_t n = chain.processBlock(fpt, 120.0, 48000.0, out, 64, b);
					std::vector<int> atTick;
					for (size_t i = 0; i < n; ++i)
					{
						if (out[i].type == MidiFxEvent::Type::NoteOn) { atTick.push_back(out[i].key); }
					}
					if (!atTick.empty())
					{
						std::sort(atTick.begin(), atTick.end());
						chords.push_back(atTick);
					}
				}
			}
			return chords;
		};

		// 1. Classic Fm -> L (Db) -> R (Bbm) -> P (Bb): parsimonious smooth voice-leading (<= 2 st per step!)
		const auto walk1 = evalBar(QStringLiteral("tz(Fm: . L R P)"), 3, 1);
		QCOMPARE(static_cast<int>(walk1.size()), 4);
		for (const auto& c : walk1) { QCOMPARE(static_cast<int>(c.size()), 3); }
		// Fm = {F3(53), Ab3(56), C4(60)}
		QCOMPARE(walk1[0], (std::vector<int>{53, 56, 60}));
		// L -> Db = {F3(53), Ab3(56), Db4(61)} (1 semitone move!)
		QCOMPARE(walk1[1], (std::vector<int>{53, 56, 61}));
		// R -> Bbm = {F3(53), Bb3(58), Db4(61)} (2 semitone move!)
		QCOMPARE(walk1[2], (std::vector<int>{53, 58, 61}));
		// P -> Bb = {F3(53), Bb3(58), D4(62)} (1 semitone move!)
		QCOMPARE(walk1[3], (std::vector<int>{53, 58, 62}));

		// 2. Slowed /4 across 4 bars (1 chord per bar!)
		const auto walkSlow = evalBar(QStringLiteral("tz(Fm: . L R P)/4"), 3, 4);
		QCOMPARE(static_cast<int>(walkSlow.size()), 4);
		QCOMPARE(walkSlow[0], walk1[0]);
		QCOMPARE(walkSlow[3], walk1[3]);

		// 3. @root mode extracts clean bass roots (F, Db, Bb, Bb)
		const auto roots = evalBar(QStringLiteral("tz(Fm@root: . L R P)"), 1, 1);
		QCOMPARE(static_cast<int>(roots.size()), 4);
		QCOMPARE(roots[0][0] % 12, 5);  // F
		QCOMPARE(roots[1][0] % 12, 1);  // Db
		QCOMPARE(roots[2][0] % 12, 10); // Bb
		QCOMPARE(roots[3][0] % 12, 10); // Bb

		// 4. 7th chord mode (Fm7 -> 4 notes per chord)
		const auto walk7 = evalBar(QStringLiteral("tz(Fm7: . L R P)"), 3, 1);
		QCOMPARE(static_cast<int>(walk7.size()), 4);
		for (const auto& c : walk7) { QCOMPARE(static_cast<int>(c.size()), 4); }

		// 5. @arp, @arpd, @arpud, @arp8, @mid melodic arpeggio & voice modes
		const auto arp = evalBar(QStringLiteral("tz(C@arp: . L R P)"), 3, 1);
		QCOMPARE(static_cast<int>(arp.size()), 12);
		const auto arpud = evalBar(QStringLiteral("tz(C@arpud: . L R P)"), 3, 1);
		QCOMPARE(static_cast<int>(arpud.size()), 16);
		const auto arp8 = evalBar(QStringLiteral("tz(Am@arp8: . L R P)/4"), 3, 4);
		QCOMPARE(static_cast<int>(arp8.size()), 32);
		const auto arpd = evalBar(QStringLiteral("tz(C@arpd: .)"), 3, 1);
		QCOMPARE(static_cast<int>(arpd.size()), 3);
		QVERIFY(arpd[0][0] > arpd[2][0]); // Descending!
		const auto midV = evalBar(QStringLiteral("tz(C@mid: .)"), 3, 1);
		QCOMPARE(static_cast<int>(midV.size()), 1);
		QCOMPARE(midV[0][0] % 12, 4); // E (middle voice of C major)

		// 6. Compound transforms (PL, N, S, X, H) & algorithmic ? walk
		const auto compound = evalBar(QStringLiteral("tz(C: . PL N S X H ? ?)"), 3, 1);
		QCOMPARE(static_cast<int>(compound.size()), 8);
		// Verify H returned to C major pitch classes {0, 4, 7}
		std::vector<int> hPcs = { compound[5][0] % 12, compound[5][1] % 12, compound[5][2] % 12 };
		std::sort(hPcs.begin(), hPcs.end());
		QCOMPARE(hPcs, (std::vector<int>{0, 4, 7}));

		// 6b. Custom @{...} chord-tone arpeggio templates (Alberti, syncopation, dyads, octave wrap)
		const auto alberti = evalBar(QStringLiteral("tz(C@{0 2 1 2}: .)"), 3, 1);
		QCOMPARE(static_cast<int>(alberti.size()), 4);
		QCOMPARE(alberti[0][0], 48); // C3 (0)
		QCOMPARE(alberti[1][0], 55); // G3 (2)
		QCOMPARE(alberti[2][0], 52); // E3 (1)
		QCOMPARE(alberti[3][0], 55); // G3 (2)

		const auto customSync = evalBar(QStringLiteral("tz(Fm7@{0 ~ 2 [1 3]}: . L)/2"), 3, 2);
		QCOMPARE(static_cast<int>(customSync.size()), 8); // 4 notes per bar * 2 bars

		const auto dyadOct = evalBar(QStringLiteral("tz(C@{(0,2) 3 -1}: .)"), 3, 1);
		QCOMPARE(static_cast<int>(dyadOct.size()), 3);
		QCOMPARE(dyadOct[0], (std::vector<int>{48, 55})); // (C3, G3)
		QCOMPARE(dyadOct[1][0], 60); // C4 (index 3 wraps +1 oct)
		QCOMPARE(dyadOct[2][0], 43); // G2 (index -1 wraps -1 oct)

		// 6c. Coltrane Changes (Giant Steps: Bmaj7 -> D7 -> Gmaj7 -> Bb7 -> Ebmaj7 -> F#7 -> Bmaj7) + dim7/m7b5/9th
		const auto coltrane = evalBar(QStringLiteral("tz(Bmaj7: . PR7 NPmaj7 PR7 NPmaj7 PR7 NPmaj7 H)/8"), 3, 8);
		QCOMPARE(static_cast<int>(coltrane.size()), 8);
		for (const auto& c : coltrane) { QCOMPARE(static_cast<int>(c.size()), 4); }
		auto hasPc = [](const std::vector<int>& notes, int pc) {
			for (int n : notes) { if (((n % 12) + 12) % 12 == pc) { return true; } }
			return false;
		};
		// Step 0 = Bmaj7 {B=11, D#=3, F#=6, A#=10}
		QVERIFY(hasPc(coltrane[0], 11) && hasPc(coltrane[0], 3) && hasPc(coltrane[0], 6) && hasPc(coltrane[0], 10));
		// Step 1 = D7 {D=2, F#=6, A=9, C=0}
		QVERIFY(hasPc(coltrane[1], 2) && hasPc(coltrane[1], 6) && hasPc(coltrane[1], 9) && hasPc(coltrane[1], 0));
		// Step 2 = Gmaj7 {G=7, B=11, D=2, F#=6}
		QVERIFY(hasPc(coltrane[2], 7) && hasPc(coltrane[2], 11) && hasPc(coltrane[2], 2) && hasPc(coltrane[2], 6));
		// Step 3 = Bb7 {Bb=10, D=2, F=5, Ab=8}
		QVERIFY(hasPc(coltrane[3], 10) && hasPc(coltrane[3], 2) && hasPc(coltrane[3], 5) && hasPc(coltrane[3], 8));
		// Step 4 = Ebmaj7 {Eb=3, G=7, Bb=10, D=2}
		QVERIFY(hasPc(coltrane[4], 3) && hasPc(coltrane[4], 7) && hasPc(coltrane[4], 10) && hasPc(coltrane[4], 2));
		// Smooth full-chord voice-leading: top voice never jumps more than 3 semitones across changes!
		for (size_t s = 1; s < coltrane.size(); ++s)
		{
			QVERIFY(std::abs(coltrane[s].back() - coltrane[s - 1].back()) <= 3);
		}

		const auto flavors = evalBar(QStringLiteral("tz(C: .9 .sus4 .m7b5 .dim7)"), 3, 1);
		QCOMPARE(static_cast<int>(flavors.size()), 4);
		QCOMPARE(static_cast<int>(flavors[0].size()), 5); // Cmaj9 (5 notes)
		QVERIFY(hasPc(flavors[1], 5) && !hasPc(flavors[1], 4)); // Csus4 has F, no E
		QVERIFY(hasPc(flavors[2], 3) && hasPc(flavors[2], 6) && hasPc(flavors[2], 10)); // Cm7b5
		QVERIFY(hasPc(flavors[3], 3) && hasPc(flavors[3], 6) && hasPc(flavors[3], 9));  // Cdim7

		// 7. Invalid syntax must fail cleanly with an error message
		MidiFxDeviceConfig badCfg;
		badCfg.type = MidiFxType::Pattern;
		badCfg.patternNotes = QStringLiteral("tz(Fm: . Z)");
		MidiFxChain::CompiledMidiPattern badPat;
		QString badErr;
		QVERIFY(!MidiFxChain::compilePatternForClip(badCfg, badPat, &badErr));
		QVERIFY(badErr.contains(QStringLiteral("Tonnetz")));

		badCfg.patternNotes = QStringLiteral("tz(Fm@{0 1: . L)");
		QVERIFY(!MidiFxChain::compilePatternForClip(badCfg, badPat, &badErr));
		QVERIFY(badErr.contains(QStringLiteral("Tonnetz")));
	}

	void testTonnetzDialogGuiAndLatticeGeometry()
	{
		// Verify exact Euler Tonnetz P/L/R adjacency on C Major (0, 0, false)
		const gui::TonnetzTriad cMaj{0, 0, false};
		QCOMPARE(gui::TonnetzLatticeWidget::chordLabel(cMaj), QStringLiteral("C"));
		const auto adj = gui::TonnetzLatticeWidget::adjacentTriads(cMaj);
		QCOMPARE(gui::TonnetzLatticeWidget::chordLabel(adj[0]), QStringLiteral("Cm")); // P
		QCOMPARE(gui::TonnetzLatticeWidget::chordLabel(adj[1]), QStringLiteral("Em")); // L
		QCOMPARE(gui::TonnetzLatticeWidget::chordLabel(adj[2]), QStringLiteral("Am")); // R
		QCOMPARE(gui::TonnetzLatticeWidget::shortestOpBetween(cMaj, adj[0]), QStringLiteral("P"));
		QCOMPARE(gui::TonnetzLatticeWidget::shortestOpBetween(cMaj, adj[1]), QStringLiteral("L"));
		QCOMPARE(gui::TonnetzLatticeWidget::shortestOpBetween(cMaj, adj[2]), QStringLiteral("R"));

		// Verify TonnetzDialog instantiates, renders cleanly, and generates valid tz(...) pattern
		gui::TonnetzDialog dlg;
		dlg.resize(760, 560);
		dlg.show();
		QCoreApplication::processEvents();
		QVERIFY(dlg.currentPatternString().startsWith(QStringLiteral("tz(")));

		const QByteArray dumpPath = qgetenv("OPENLOOPS_DUMP_TONNETZ_PNG");
		if (!dumpPath.isEmpty())
		{
			dlg.grab().save(QString::fromUtf8(dumpPath));
		}
		dlg.hide();
	}
};

QTEST_MAIN(MidiFxTest)
#include "MidiFxTest.moc"
