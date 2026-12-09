/*
 * PianoRollOpsTest.cpp - Unit tests for Portamento/Slide notes & Slice/Knife operations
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
#include <QDomDocument>
#include <QtTest>

#include <cmath>
#include <memory>

#include "AudioEngine.h"
#include "ConfigManager.h"
#include "DetuningHelper.h"
#include "Engine.h"
#include "InstrumentTrack.h"
#include "MidiClip.h"
#include "MidiEvent.h"
#include "Note.h"
#include "NotePlayHandle.h"
#include "Song.h"

using namespace lmms;

class PianoRollOpsTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		ConfigManager::inst()->setValue("app", "configured", "1");
		ConfigManager::inst()->setValue("audioengine", "audiodev", "Dummy (no sound output)");
		Engine::init(true);
	}

	void cleanupTestCase()
	{
		if (auto* song = Engine::getSong())
		{
			song->clearProject();
		}
		Engine::destroy();
	}

	void testNoteSlideSerializationAndClone()
	{
		Note regular(TimePos(48), TimePos(0), 60);
		QVERIFY(!regular.isSlide());

		Note slide(TimePos(48), TimePos(24), 72);
		slide.setSlide(true);
		QVERIFY(slide.isSlide());

		// Copy constructor & clone preserve slide flag
		Note copied(slide);
		QVERIFY(copied.isSlide());

		std::unique_ptr<Note> cloned(slide.clone());
		QVERIFY(cloned->isSlide());
		QCOMPARE(cloned->key(), 72);

		// XML save/load round-trip
		QDomDocument doc;
		QDomElement root1 = doc.createElement("root");
		QDomElement slideElem = slide.saveState(doc, root1);
		QCOMPARE(slideElem.attribute("slide"), QStringLiteral("1"));

		Note restoredSlide;
		restoredSlide.restoreState(slideElem);
		QVERIFY(restoredSlide.isSlide());
		QCOMPARE(restoredSlide.key(), 72);
		QCOMPARE(restoredSlide.pos().getTicks(), 24);
		QCOMPARE(restoredSlide.length().getTicks(), 48);

		// Regular note omits slide attribute and restores as false (backward compat)
		QDomElement root2 = doc.createElement("root");
		QDomElement regElem = regular.saveState(doc, root2);
		QVERIFY(!regElem.hasAttribute("slide"));
		Note restoredReg;
		restoredReg.setSlide(true);
		restoredReg.restoreState(regElem);
		QVERIFY(!restoredReg.isSlide());
	}

	void testMidiNoteTuningEventCents()
	{
		MidiEvent ev(MidiMetaEvent, 0, 60, 0);
		ev.setMetaEvent(MidiNoteTuning);
		ev.setTuningCents(1200);
		QCOMPARE(ev.metaEvent(), MidiNoteTuning);
		QCOMPARE(ev.key(), static_cast<int16_t>(60));
		QCOMPARE(ev.tuningCents(), static_cast<int16_t>(1200));

		ev.setTuningCents(-2400);
		QCOMPARE(ev.tuningCents(), static_cast<int16_t>(-2400));
	}

	void testSingleClickAndDiagonalKnifeSlice()
	{
		auto* song = Engine::getSong();
		QVERIFY(song != nullptr);
		song->clearProject();

		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		QVERIFY(track != nullptr);
		auto* clip = dynamic_cast<MidiClip*>(track->createClip(TimePos(0)));
		QVERIFY(clip != nullptr);

		// Add a 1-bar regular note on key 60 and a slide note on key 72
		Note n1(TimePos(192), TimePos(0), 60);
		n1.createDetuning();
		Note* added1 = clip->addNote(n1, false);
		QVERIFY(added1 != nullptr);

		Note n2(TimePos(192), TimePos(0), 72);
		n2.setSlide(true);
		Note* added2 = clip->addNote(n2, false);
		QVERIFY(added2 != nullptr);

		// 1. Single-click vertical slice on key 60 at tick 96 (key1 == key2 && pos1 == pos2)
		clip->splitNotesAlongLine(clip->notes(), TimePos(96), 60, TimePos(96), 60, false);
		QCOMPARE(clip->notes().size(), static_cast<size_t>(3));

		int key60Count = 0;
		const Note* firstHalf = nullptr;
		const Note* secondHalf = nullptr;
		for (const Note* n : clip->notes())
		{
			if (n->key() == 60)
			{
				++key60Count;
				if (n->pos().getTicks() == 0) { firstHalf = n; }
				else if (n->pos().getTicks() == 96) { secondHalf = n; }
			}
		}
		QCOMPARE(key60Count, 2);
		QVERIFY(firstHalf != nullptr);
		QVERIFY(secondHalf != nullptr);
		QCOMPARE(firstHalf->length().getTicks(), 96);
		QCOMPARE(secondHalf->length().getTicks(), 96);
		// Deep-cloned detuning: split halves must not share the same DetuningHelper pointer
		QVERIFY(firstHalf->detuning().get() != secondHalf->detuning().get());

		// 2. Vertical drag slice across key 72 (slide note) at tick 48 with deleteShortEnds=true
		clip->splitNotesAlongLine(clip->notes(), TimePos(48), 70, TimePos(48), 74, true);
		const Note* remainingSlide = nullptr;
		for (const Note* n : clip->notes())
		{
			if (n->key() == 72) { remainingSlide = n; }
		}
		QVERIFY(remainingSlide != nullptr);
		QVERIFY(remainingSlide->isSlide());
		QCOMPARE(remainingSlide->pos().getTicks(), 48);
		QCOMPARE(remainingSlide->length().getTicks(), 144);

		// 3. MidiClip::splitNotes() snapshot safety when passing clip->notes() directly
		clip->splitNotes(clip->notes(), TimePos(120));
		bool foundCutAt120 = false;
		for (const Note* n : clip->notes())
		{
			if (n->key() == 72 && n->pos().getTicks() == 120)
			{
				foundCutAt120 = true;
				QVERIFY(n->isSlide());
			}
		}
		QVERIFY(foundCutAt120);

		song->clearProject();
	}

	void testNotePlayHandlePortamentoGlideAndChaining()
	{
		auto* song = Engine::getSong();
		QVERIFY(song != nullptr);
		song->clearProject();

		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		QVERIFY(track != nullptr);

		// Create a 1-bar note at A4 (69) and check base frequency
		Note baseNote(TimePos(192), TimePos(0), DefaultKey);
		NotePlayHandle* nph = NotePlayHandleManager::acquire(track, 0, 44100, baseNote);
		QVERIFY(nph != nullptr);

		const float baseFreq = nph->frequency();
		QVERIFY(baseFreq > 100.0f);
		QCOMPARE(nph->slideOffsetSemitones(), 0.0f);

		// Start an upward octave slide (+12 semitones) from tick 48 to tick 96 (48 ticks long)
		nph->startSlide(DefaultKey + 12, TimePos(48), 48);

		// At tick 48 (t = 0.0): still at base pitch
		nph->processTimePos(TimePos(48), 0.0f, false);
		QVERIFY(std::fabs(nph->slideOffsetSemitones() - 0.0f) < 1e-4f);

		// At tick 72 (t = 0.5): +6 semitones (frequency * sqrt(2))
		nph->processTimePos(TimePos(72), 0.0f, false);
		QVERIFY(std::fabs(nph->slideOffsetSemitones() - 6.0f) < 1e-4f);
		QVERIFY(std::fabs(nph->frequency() - baseFreq * std::sqrt(2.0f)) < 0.2f);

		// At tick 96 (t = 1.0): +12 semitones (exact octave = 2.0x frequency)
		nph->processTimePos(TimePos(96), 0.0f, false);
		QVERIFY(std::fabs(nph->slideOffsetSemitones() - 12.0f) < 1e-4f);
		QVERIFY(std::fabs(nph->frequency() - baseFreq * 2.0f) < 0.2f);

		// At tick 120 (past slide end): holds at +12 semitones
		nph->processTimePos(TimePos(120), 0.0f, false);
		QVERIFY(std::fabs(nph->slideOffsetSemitones() - 12.0f) < 1e-4f);

		// Chained slide: glide from current (+12) down to -12 semitones over 48 ticks (120 -> 168)
		nph->startSlide(DefaultKey - 12, TimePos(120), 48);
		nph->processTimePos(TimePos(144), 0.0f, false);
		QVERIFY(std::fabs(nph->slideOffsetSemitones() - 0.0f) < 1e-4f);
		QVERIFY(std::fabs(nph->frequency() - baseFreq) < 0.2f);

		nph->processTimePos(TimePos(168), 0.0f, false);
		QVERIFY(std::fabs(nph->slideOffsetSemitones() - (-12.0f)) < 1e-4f);
		QVERIFY(std::fabs(nph->frequency() - baseFreq * 0.5f) < 0.2f);

		NotePlayHandleManager::release(nph);
		song->clearProject();
	}

	void testInstrumentTrackPlaySchedulesSlideWithoutExtraVoice()
	{
		auto* song = Engine::getSong();
		QVERIFY(song != nullptr);
		song->clearProject();

		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		QVERIFY(track != nullptr);
		QVERIFY(track->loadInstrument("tripleoscillator") != nullptr);
		auto* clip = dynamic_cast<MidiClip*>(track->createClip(TimePos(0)));
		QVERIFY(clip != nullptr);

		// Regular note from tick 0..192 on key 60
		clip->addNote(Note(TimePos(192), TimePos(0), 60), false);
		// Overlapping slide note from tick 48..96 targeting key 72
		Note slideNote(TimePos(48), TimePos(48), 72);
		slideNote.setSlide(true);
		clip->addNote(slideNote, false);

		std::vector<SampleFrame> scratch(Engine::audioEngine()->framesPerPeriod());
		auto flushHandles = [&]() {
			Engine::audioEngine()->renderNextBuffer(
				InterleavedBufferView<float>(
					reinterpret_cast<float*>(scratch.data()), 2, scratch.size()));
		};

		// Tick 0: spawns exactly 1 NotePlayHandle
		QVERIFY(track->play(TimePos(0), 256, 0, -1));
		flushHandles();
		QCOMPARE(NotePlayHandle::nphsOfInstrumentTrack(track).size(), static_cast<size_t>(1));

		// Tick 48: slide note attaches to active handle, does NOT spawn a 2nd voice
		track->play(TimePos(48), 256, 0, -1);
		flushHandles();
		auto activeHandles = NotePlayHandle::nphsOfInstrumentTrack(track);
		QCOMPARE(activeHandles.size(), static_cast<size_t>(1));

		// Tick 72 (midpoint) & tick 96 (end): active handle glides smoothly to +6 and +12 semitones
		track->play(TimePos(72), 256, 0, -1);
		QVERIFY(std::fabs(activeHandles.front()->slideOffsetSemitones() - 6.0f) < 1e-4f);

		track->play(TimePos(96), 256, 0, -1);
		QVERIFY(std::fabs(activeHandles.front()->slideOffsetSemitones() - 12.0f) < 1e-4f);

		song->clearProject();
	}
};

QTEST_MAIN(PianoRollOpsTest)
#include "PianoRollOpsTest.moc"
