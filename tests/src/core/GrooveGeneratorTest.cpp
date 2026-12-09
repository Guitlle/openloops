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

#include <QDir>
#include <QFileInfo>
#include <QtTest>

#include "ConfigManager.h"
#include "Engine.h"
#include "GrooveGenerator.h"
#include "InstrumentTrack.h"
#include "MidiClip.h"
#include "PatternStore.h"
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

	void bundledKitSamplesExistForAllStyles()
	{
		const QString samplesDir = ConfigManager::inst()->factorySamplesDir();
		for (const auto& info : GrooveGenerator::styles())
		{
			const DrumKitPreset preset = GrooveGenerator::kitPresetForStyle(info.style);
			QVERIFY(!preset.kitName.isEmpty());
			QCOMPARE(preset.pieces.size(), static_cast<size_t>(kDrumRoleCount));
			for (const DrumKitSampleSpec& spec : preset.pieces)
			{
				const QString fullPath = QDir(samplesDir).filePath(spec.relativeSamplePath);
				QVERIFY2(QFileInfo::exists(fullPath),
					qPrintable(QString("Missing bundled drum sample: %1").arg(fullPath)));
			}
		}
	}

	void patternAutoDetectLoadKitAndApplyBeatSteps()
	{
		PatternStore* ps = Engine::patternStore();
		QVERIFY(ps != nullptr);

		// 1. User manually creates Kick and Snare tracks in Pattern Editor
		auto* userKick = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, ps));
		auto* userSnare = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, ps));
		QVERIFY(userKick != nullptr);
		QVERIFY(userSnare != nullptr);
		userKick->setName("My Custom Kick");
		userSnare->setName("Punchy Snare");

		const PatternDrumMapping detected = GrooveGenerator::autoDetectPatternTracks(ps);
		QCOMPARE(detected.kick, userKick);
		QCOMPARE(detected.snare, userSnare);
		QCOMPARE(detected.closedHat, nullptr);
		QCOMPARE(detected.openHat, nullptr);
		QCOMPARE(detected.perc, nullptr);

		// 2. Load missing kit lanes (preserving user's custom Kick & Snare!)
		const PatternDrumMapping completed = GrooveGenerator::loadStyleDrumKit(ps, GrooveStyle::Rock, true);
		QCOMPARE(completed.kick, userKick);
		QCOMPARE(completed.snare, userSnare);
		QVERIFY(completed.closedHat != nullptr);
		QVERIFY(completed.openHat != nullptr);
		QVERIFY(completed.perc != nullptr);

		// 3. Apply a 2-bar Rock groove to Pattern 0 -> must produce BeatClip Step notes (32 steps, DefaultKey)
		GrooveParams gp;
		gp.style = GrooveStyle::Rock;
		gp.complexity = 0.7f;
		gp.intensity = 0.8f;
		gp.bars = 2;
		gp.fillAmount = 0.6f;

		const int hits = GrooveGenerator::applyToPattern(ps, 0, gp, completed);
		QVERIFY(hits >= 20);

		const std::array<InstrumentTrack*, kDrumRoleCount> tracks = {
			completed.kick, completed.snare, completed.closedHat, completed.openHat, completed.perc
		};
		for (InstrumentTrack* tr : tracks)
		{
			auto* clip = dynamic_cast<MidiClip*>(tr->getClip(0));
			QVERIFY(clip != nullptr);
			QCOMPARE(clip->type(), MidiClip::Type::BeatClip);
			QCOMPARE(clip->stepCount(), 32);
			for (const Note* n : clip->notes())
			{
				QCOMPARE(n->type(), Note::Type::Step);
				QCOMPARE(n->key(), DefaultKey);
			}
		}

		// Kick and Snare must definitely have step hits in Rock groove
		QVERIFY(static_cast<MidiClip*>(completed.kick->getClip(0))->notes().size() >= 4);
		QVERIFY(static_cast<MidiClip*>(completed.snare->getClip(0))->notes().size() >= 4);

		// 4. Switching to 1 bar shrinks step count cleanly to 16 steps
		gp.bars = 1;
		const int hits1Bar = GrooveGenerator::applyToPattern(ps, 0, gp, completed);
		QVERIFY(hits1Bar >= 8);
		QCOMPARE(static_cast<MidiClip*>(completed.kick->getClip(0))->stepCount(), 16);

		Engine::getSong()->clearProject();
	}
};

QTEST_GUILESS_MAIN(GrooveGeneratorTest)
#include "GrooveGeneratorTest.moc"
