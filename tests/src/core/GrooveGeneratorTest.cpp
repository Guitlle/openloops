/*
 * GrooveGeneratorTest.cpp - Unit tests for GarageBand-style GrooveGenerator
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

#include <algorithm>
#include <numeric>

#include <QtTest>

#include "Engine.h"
#include "GrooveGenerator.h"
#include "InstrumentTrack.h"
#include "MidiClip.h"
#include "Song.h"
#include "Track.h"

using namespace lmms;

class GrooveGeneratorTest : public QObject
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

	void allFiveStylesGenerateValidNotes()
	{
		const auto allStyles = GrooveGenerator::styles();
		QCOMPARE(allStyles.size(), size_t{5});

		for (const auto& info : allStyles)
		{
			bool found = false;
			QCOMPARE(GrooveGenerator::styleFromId(info.id, &found), info.style);
			QVERIFY(found);

			GrooveParams gp;
			gp.style = info.style;
			gp.complexity = 0.6f;
			gp.intensity = 0.75f;
			gp.swing = info.defaultSwing;
			gp.humanize = 0.15f;
			gp.fillAmount = 0.6f;
			gp.bars = 2;

			const auto notes = GrooveGenerator::generate(gp);
			QVERIFY2(notes.size() >= 16, qPrintable(QString("Too few notes for %1").arg(info.id)));
			for (const auto& n : notes)
			{
				QVERIFY(n.startTick >= 0 && n.startTick < gp.bars * DefaultTicksPerBar);
				QVERIFY(n.lengthTicks >= 4);
				QVERIFY(n.volume >= 15 && n.volume <= 200);
				QVERIFY(n.panning >= -100 && n.panning <= 100);
			}
		}
	}

	void complexityAndIntensityAxesScalePredictably()
	{
		for (const auto& info : GrooveGenerator::styles())
		{
			GrooveParams simple;
			simple.style = info.style;
			simple.complexity = 0.05f;
			simple.intensity = 0.2f;
			simple.humanize = 0.0f;
			simple.fillAmount = 0.0f;
			simple.bars = 1;

			GrooveParams complex = simple;
			complex.complexity = 0.95f;
			complex.intensity = 0.95f;

			const auto simpleNotes = GrooveGenerator::generate(simple);
			const auto complexNotes = GrooveGenerator::generate(complex);

			QVERIFY2(complexNotes.size() > simpleNotes.size(),
				qPrintable(QString("Style %1 did not grow with complexity (%2 vs %3)")
					.arg(info.id).arg(simpleNotes.size()).arg(complexNotes.size())));

			auto avgVol = [](const std::vector<GrooveNote>& ns) {
				double sum = 0.0;
				for (const auto& n : ns) { sum += n.volume; }
				return ns.empty() ? 0.0 : sum / static_cast<double>(ns.size());
			};
			QVERIFY2(avgVol(complexNotes) > avgVol(simpleNotes) + 20.0,
				qPrintable(QString("Style %1 did not scale velocity with intensity").arg(info.id)));
		}
	}

	void swingLaneTogglesAndDeterminism()
	{
		// Swing shifts odd 16ths forward while keeping downbeats on-grid
		GrooveParams straight;
		straight.style = GrooveStyle::Trap;
		straight.complexity = 0.4f;
		straight.swing = 0.0f;
		straight.humanize = 0.0f;
		straight.fillAmount = 0.0f;
		straight.bars = 1;

		GrooveParams swung = straight;
		swung.swing = 0.5f;

		const auto sNotes = GrooveGenerator::generate(straight);
		const auto swNotes = GrooveGenerator::generate(swung);
		QCOMPARE(sNotes.size(), swNotes.size());
		bool sawShiftedOddStep = false;
		for (size_t i = 0; i < sNotes.size(); ++i)
		{
			if ((sNotes[i].startTick / 12) % 2 == 1)
			{
				QVERIFY(swNotes[i].startTick > sNotes[i].startTick);
				sawShiftedOddStep = true;
			}
			else
			{
				QCOMPARE(swNotes[i].startTick, sNotes[i].startTick);
			}
		}
		QVERIFY(sawShiftedOddStep);

		// Lane toggles silence individual kit pieces cleanly
		GrooveParams noKickNoHats = straight;
		noKickNoHats.enableKick = false;
		noKickNoHats.enableHats = false;
		const auto filtered = GrooveGenerator::generate(noKickNoHats);
		for (const auto& n : filtered)
		{
			QVERIFY(n.key != GmDrumKey::Kick);
			QVERIFY(n.key != GmDrumKey::ClosedHat);
			QVERIFY(n.key != GmDrumKey::OpenHat);
		}

		// Determinism: identical seed -> identical sequence
		GrooveParams hum = straight;
		hum.humanize = 0.5f;
		hum.seed = 42;
		const auto a = GrooveGenerator::generate(hum);
		const auto b = GrooveGenerator::generate(hum);
		QCOMPARE(a.size(), b.size());
		for (size_t i = 0; i < a.size(); ++i)
		{
			QCOMPARE(a[i].key, b[i].key);
			QCOMPARE(a[i].startTick, b[i].startTick);
			QCOMPARE(a[i].volume, b[i].volume);
		}
	}

	void applyToTrackPopulatesMidiClip()
	{
		auto* song = Engine::getSong();
		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		QVERIFY(track != nullptr);

		GrooveParams gp;
		gp.style = GrooveStyle::HipHop;
		gp.complexity = 0.7f;
		gp.intensity = 0.8f;
		gp.bars = 2;

		const int written = GrooveGenerator::applyToTrack(track, gp, 0);
		QVERIFY(written > 16);
		QCOMPARE(track->getClips().size(), size_t{1});

		auto* clip = dynamic_cast<MidiClip*>(track->getClips().front());
		QVERIFY(clip != nullptr);
		QCOMPARE(static_cast<int>(clip->notes().size()), written);
		QCOMPARE(clip->length().getTicks(), 2 * DefaultTicksPerBar);

		delete track;
	}
};

QTEST_GUILESS_MAIN(GrooveGeneratorTest)
#include "GrooveGeneratorTest.moc"
