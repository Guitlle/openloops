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

	void testMidiFxChainViewLayoutNoClipping()
	{
		auto* song = Engine::getSong();
		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		QVERIFY(track != nullptr);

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
		QCOMPARE(cards.size(), 3);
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
			view.resize(296, 480);
			QCoreApplication::processEvents();
			view.grab().save(QString::fromUtf8(dumpPath));
		}

		song->removeTrack(track);
		delete track;
	}
};

QTEST_MAIN(MidiFxTest)
#include "MidiFxTest.moc"
