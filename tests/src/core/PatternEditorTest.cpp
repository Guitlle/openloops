/*
 * PatternEditorTest.cpp - Unit tests for Pattern Editor overhaul:
 *   polymeter, polyrhythm, global swing, Euclidean/fill/rotate/humanize,
 *   ASCII step notation, micro-shift persistence, and pattern_steps RPC.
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

#include <QDomDocument>
#include <QFile>
#include <QJsonArray>
#include <QJsonObject>
#include <QLineEdit>
#include <QTemporaryDir>
#include <QtTest>

#include "AudioEngine.h"
#include "Engine.h"
#include "Instrument.h"
#include "InstrumentTrack.h"
#include "MidiClip.h"
#include "MidiClipView.h"
#include "Note.h"
#include "OpenLoopsRpcServer.h"
#include "PatternEditor.h"
#include "PatternStore.h"
#include "PluginFactory.h"
#include "Song.h"
#include "Track.h"
#include "TrackContentWidget.h"
#include "TrackView.h"

using namespace lmms;

class PatternEditorTest : public QObject
{
	Q_OBJECT

private:
	InstrumentTrack* addPatternTrack(const QString& name)
	{
		auto* ps = Engine::patternStore();
		auto* track = static_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, ps));
		track->loadInstrument(QStringLiteral("kicker"));
		track->setName(name);
		if (ps->numOfPatterns() == 0)
		{
			Engine::getSong()->addPatternTrack();
		}
		if (track->numOfClips() == 0)
		{
			track->createClipsForPattern(0);
		}
		return track;
	}

private slots:
	void initTestCase()
	{
		qputenv("OPENLOOPS_DISABLE_RPC", "1");
		QDir::addSearchPath("plugins", QCoreApplication::applicationDirPath() + "/../plugins");
		Engine::init(true);
		getPluginFactory()->discoverPlugins();
		Engine::getSong()->createNewProject();
		// Clear default tracks so each test controls PatternStore cleanly
		Engine::patternStore()->clearAllTracks();
		Engine::patternStore()->setSwingPercent(0.0f);
		if (Engine::patternStore()->numOfPatterns() == 0)
		{
			Engine::getSong()->addPatternTrack();
		}
	}

	void cleanup()
	{
		Engine::patternStore()->clearAllTracks();
		Engine::patternStore()->setSwingPercent(0.0f);
		if (Engine::audioEngine())
		{
			Engine::audioEngine()->clearNewPlayHandles();
		}
	}

	void cleanupTestCase()
	{
		Engine::destroy();
	}

	void polyrhythmicDivisionsExactTicks()
	{
		auto* tr = addPatternTrack(QStringLiteral("PolyTrack"));
		auto* clip = static_cast<MidiClip*>(tr->getClip(0));
		QVERIFY(clip != nullptr);

		struct DivCheck
		{
			MidiClip::StepDivision div;
			const char* label;
			int stepsPerBar;
			int beatGroup;
			int beat1Step; // step index landing on quarter-note beat 1 (tick 48)
		};
		const DivCheck checks[] = {
			{MidiClip::StepDivision::Eighth,           "1/8",   8,  2, 2},
			{MidiClip::StepDivision::EighthTriplet,    "1/8T",  12, 3, 3},
			{MidiClip::StepDivision::Sixteenth,        "1/16",  16, 4, 4},
			{MidiClip::StepDivision::SixteenthTriplet, "1/16T", 24, 6, 6},
			{MidiClip::StepDivision::ThirtySecond,     "1/32",  32, 4, 8},
			{MidiClip::StepDivision::Quintuplet,       "5:4",   20, 5, 5},
			{MidiClip::StepDivision::Septuplet,        "7:4",   28, 7, 7},
		};

		for (const auto& c : checks)
		{
			bool ok = false;
			QCOMPARE(MidiClip::stepDivisionLabel(c.div), QString::fromLatin1(c.label));
			QCOMPARE(MidiClip::stepDivisionFromString(QString::fromLatin1(c.label), &ok), c.div);
			QVERIFY(ok);

			clip->setStepDivision(c.div, false);
			clip->setStepCount(c.stepsPerBar);

			QCOMPARE(clip->stepsPerBar(), c.stepsPerBar);
			QCOMPARE(clip->beatGroupSize(), c.beatGroup);
			QCOMPARE(clip->stepTickPosition(0), tick_t{0});
			QCOMPARE(clip->stepTickPosition(c.beat1Step), tick_t{48});
			QCOMPARE(clip->stepLoopTicks(), tick_t{192});
		}

		// Verify switching division repositions existing notes cleanly
		clip->setStepDivision(MidiClip::StepDivision::Sixteenth, false);
		clip->setStepCount(12);
		clip->clearNotes();
		clip->setStep(0, true);
		clip->setStep(3, true);
		QCOMPARE(clip->noteAtStep(3)->pos().getTicks(), tick_t{36});

		clip->setStepDivision(MidiClip::StepDivision::EighthTriplet, false);
		QVERIFY(clip->noteAtStep(0) != nullptr);
		QVERIFY(clip->noteAtStep(3) != nullptr);
		QCOMPARE(clip->noteAtStep(3)->pos().getTicks(), tick_t{48});
	}

	void polymetricPlaybackWrapsIndependently()
	{
		auto* ps = Engine::patternStore();
		auto* kickTr = addPatternTrack(QStringLiteral("Kick16"));
		auto* percTr = addPatternTrack(QStringLiteral("Perc5"));

		auto* kickClip = static_cast<MidiClip*>(kickTr->getClip(0));
		auto* percClip = static_cast<MidiClip*>(percTr->getClip(0));

		// 16-step kick hits only on step 0 (tick 0)
		kickClip->setStepCount(16);
		kickClip->clearNotes();
		kickClip->setStep(0, true);

		// 5-step polymeter perc hits on step 0 -> should wrap every 60 ticks (0, 60, 120, 180)
		percClip->setStepCount(5);
		percClip->clearNotes();
		percClip->setStep(0, true);
		QCOMPARE(percClip->stepLoopTicks(), tick_t{60});

		// Mute kick clip first to count exact perc triggers across 1 bar (192 ticks)
		kickClip->toggleMute();
		QVector<int> percTriggerTicks;
		for (int t = 0; t < 192; ++t)
		{
			if (ps->play(TimePos(t), 64, 0, 0))
			{
				percTriggerTicks.push_back(t);
			}
		}
		QCOMPARE(percTriggerTicks, (QVector<int>{0, 60, 120, 180}));

		// Now unmute kick clip and mute perc clip — kick must trigger only on tick 0
		kickClip->toggleMute();
		percClip->toggleMute();
		QVector<int> kickTriggerTicks;
		for (int t = 0; t < 192; ++t)
		{
			if (ps->play(TimePos(t), 64, 0, 0))
			{
				kickTriggerTicks.push_back(t);
			}
		}
		QCOMPARE(kickTriggerTicks, (QVector<int>{0}));
	}

	void globalSwingDelaysOddStepsOnlyAndPersistsXml()
	{
		auto* ps = Engine::patternStore();
		auto* hatTr = addPatternTrack(QStringLiteral("SwungHat"));
		auto* hatClip = static_cast<MidiClip*>(hatTr->getClip(0));

		hatClip->setStepCount(16);
		hatClip->setStepDivision(MidiClip::StepDivision::Sixteenth, false);
		hatClip->clearNotes();
		hatClip->setStep(0, true); // even step -> tick 0
		hatClip->setStep(1, true); // odd step  -> tick 12 straight, tick 16 at 100% swing
		hatClip->setStep(2, true); // even step -> tick 24

		// Straight (0% swing)
		ps->setSwingPercent(0.0f);
		QVector<int> straightTicks;
		for (int t = 0; t < 36; ++t)
		{
			if (ps->play(TimePos(t), 64, 0, 0))
			{
				straightTicks.push_back(t);
			}
		}
		QCOMPARE(straightTicks, (QVector<int>{0, 12, 24}));

		// Full triplet shuffle (100% swing -> +4 ticks on odd 1/16 steps)
		ps->setSwingPercent(100.0f);
		QVector<int> swungTicks;
		for (int t = 0; t < 36; ++t)
		{
			if (ps->play(TimePos(t), 64, 0, 0))
			{
				swungTicks.push_back(t);
			}
		}
		QCOMPARE(swungTicks, (QVector<int>{0, 16, 24}));

		// XML persistence of PatternStore swing + MidiClip step_div
		hatClip->setStepDivision(MidiClip::StepDivision::Quintuplet, false);
		QDomDocument doc;
		QDomElement root = doc.createElement(QStringLiteral("root"));
		doc.appendChild(root);
		QDomElement psEl = doc.createElement(QStringLiteral("trackcontainer"));
		root.appendChild(psEl);
		ps->saveSettings(doc, psEl);
		QCOMPARE(psEl.attribute(QStringLiteral("swing")).toFloat(), 100.0f);

		// Restore clip XML independently to confirm step_div round-trip
		QDomElement clipEl = doc.createElement(QStringLiteral("midiclip"));
		hatClip->saveSettings(doc, clipEl);
		QCOMPARE(clipEl.attribute(QStringLiteral("step_div")).toInt(), static_cast<int>(MidiClip::StepDivision::Quintuplet));

		auto* hatTr2 = addPatternTrack(QStringLiteral("RestoredHat"));
		auto* hatClip2 = static_cast<MidiClip*>(hatTr2->getClip(0));
		hatClip2->loadSettings(clipEl);
		QCOMPARE(hatClip2->stepDivision(), MidiClip::StepDivision::Quintuplet);
		QCOMPARE(hatClip2->stepCount(), 16);
	}

	void euclideanFillRotateAndHumanize()
	{
		auto* tr = addPatternTrack(QStringLiteral("EuclidTrack"));
		auto* clip = static_cast<MidiClip*>(tr->getClip(0));

		// Tresillo E(3, 8)
		clip->applyEuclidean(3, 8, 0);
		QCOMPARE(clip->stepCount(), 8);
		QCOMPARE(clip->toAsciiPattern(false), QStringLiteral("x..x..x."));

		// Rotation +1
		clip->rotateSteps(1);
		QCOMPARE(clip->toAsciiPattern(false), QStringLiteral(".x..x..x"));

		// Bossa Nova E(5, 16)
		clip->applyEuclidean(5, 16, 0);
		QCOMPARE(clip->stepCount(), 16);
		QCOMPARE(clip->toAsciiPattern(true), QStringLiteral("x... x..x ..x. .x.."));

		// Fill every 4 steps
		clip->fillEveryNSteps(4);
		QCOMPARE(clip->toAsciiPattern(true), QStringLiteral("x... x... x... x..."));

		// Deterministic humanize modifies velocities/timing within bounds
		clip->humanizeSteps(20, 2, 1337);
		bool anyVelChanged = false;
		for (int s : {0, 4, 8, 12})
		{
			const Note* n = clip->noteAtStep(s);
			QVERIFY(n != nullptr);
			QVERIFY(n->getVolume() >= 25 && n->getVolume() <= MaxVolume);
			if (n->getVolume() != DefaultVolume) { anyVelChanged = true; }
			const int sh = clip->stepShiftTicks(s);
			QVERIFY(sh >= -2 && sh <= 2);
		}
		QVERIFY(anyVelChanged);
	}

	void asciiPatternRoundTripAndMicroShift()
	{
		auto* tr = addPatternTrack(QStringLiteral("AsciiTrack"));
		auto* clip = static_cast<MidiClip*>(tr->getClip(0));

		QVERIFY(clip->applyAsciiPattern(QStringLiteral("X... | x... | o... | ....")));
		QCOMPARE(clip->stepCount(), 16);
		QCOMPARE(clip->toAsciiPattern(true), QStringLiteral("X... x... o... ...."));
		QVERIFY(clip->noteAtStep(0)->getVolume() >= 120);
		QCOMPARE(clip->noteAtStep(4)->getVolume(), DefaultVolume);
		QVERIFY(clip->noteAtStep(8)->getVolume() <= 65);
		QVERIFY(clip->noteAtStep(12) == nullptr);

		// Micro-shift preserves noteAtStep & stepIndexForTick
		clip->setStepShiftTicks(4, 3);
		QCOMPARE(clip->stepShiftTicks(4), 3);
		QVERIFY(clip->noteAtStep(4) != nullptr);
		QCOMPARE(clip->noteAtStep(4)->pos().getTicks(), tick_t{48 + 3});
		QCOMPARE(clip->stepIndexForTick(51), 4);

		// Polymetric ASCII string automatically sets step count
		QVERIFY(clip->applyAsciiPattern(QStringLiteral("X.x.o")));
		QCOMPARE(clip->stepCount(), 5);
		QCOMPARE(clip->stepLoopTicks(), tick_t{60});
		QCOMPARE(clip->toAsciiPattern(false), QStringLiteral("X.x.o"));

		// Empty / invalid ASCII input leaves clip untouched and returns false
		QVERIFY(!clip->applyAsciiPattern(QStringLiteral("   |||  ")));
		QCOMPARE(clip->stepCount(), 5);
	}

	void patternStepsRpcEndToEnd()
	{
		addPatternTrack(QStringLiteral("RpcKick"));
		OpenLoopsRpcServer server;

		// Set ASCII + polymeter + polyrhythm + swing in one RPC call
		QJsonObject req;
		req["jsonrpc"] = "2.0";
		req["id"] = 1;
		req["method"] = "pattern_steps";
		req["params"] = QJsonObject{
			{"track", "RpcKick"},
			{"division", "1/8T"},
			{"ascii", "X.. x.. o.. x.."},
			{"swing", 35}
		};

		const QJsonObject resp = server.dispatchRequest(req);
		QVERIFY(!resp.contains("error"));
		const QJsonObject res = resp["result"].toObject();
		QCOMPARE(res["track"].toString(), QStringLiteral("RpcKick"));
		QCOMPARE(res["steps"].toInt(), 12);
		QCOMPARE(res["division"].toString(), QStringLiteral("1/8T"));
		QCOMPARE(res["loop_ticks"].toInt(), 192);
		QCOMPARE(res["ascii"].toString(), QStringLiteral("X.. x.. o.. x.."));
		QCOMPARE(res["swing"].toDouble(), 35.0);

		// Euclidean + rotate via RPC
		QJsonObject req2;
		req2["jsonrpc"] = "2.0";
		req2["id"] = 2;
		req2["method"] = "pattern_steps";
		req2["params"] = QJsonObject{
			{"track", 0},
			{"division", "1/16"},
			{"euclidean", QJsonObject{{"hits", 3}, {"steps", 8}, {"rotation", 0}}}
		};
		const QJsonObject res2 = server.dispatchRequest(req2)["result"].toObject();
		QCOMPARE(res2["steps"].toInt(), 8);
		QCOMPARE(res2["ascii"].toString(), QStringLiteral("x..x ..x."));

		// List all pattern tracks when track is omitted
		QJsonObject req3;
		req3["jsonrpc"] = "2.0";
		req3["id"] = 3;
		req3["method"] = "pattern_steps";
		req3["params"] = QJsonObject{};
		const QJsonObject res3 = server.dispatchRequest(req3)["result"].toObject();
		QCOMPARE(res3["swing"].toDouble(), 35.0);
		QCOMPARE(res3["tracks"].toArray().size(), 1);
	}

	void melodyNotesExpandPatternClipLength()
	{
		auto* tr = addPatternTrack(QStringLiteral("PianoLead"));
		auto* clip = static_cast<MidiClip*>(tr->getClip(0));
		const tick_t barTicks = TimePos::ticksPerBar();

		QCOMPARE(clip->type(), MidiClip::Type::BeatClip);
		QCOMPARE(clip->length().getTicks(), barTicks);
		QCOMPARE(Engine::patternStore()->lengthOfPattern(0), bar_t{1});

		// Adding regular Piano Roll notes beyond bar 1 must expand the clip & pattern length
		auto* n1 = clip->addNote(Note(TimePos(barTicks), TimePos(0), DefaultKey), false);
		auto* n4 = clip->addNote(Note(TimePos(barTicks), TimePos(3 * barTicks), DefaultKey + 7), false);
		QVERIFY(n1 != nullptr);
		QVERIFY(n4 != nullptr);
		QCOMPARE(clip->type(), MidiClip::Type::MelodyClip);
		QCOMPARE(clip->length().getTicks(), 4 * barTicks);
		QCOMPARE(Engine::patternStore()->lengthOfPattern(0), bar_t{4});

		// Removing the bar-4 note shrinks the clip & pattern length back to 1 bar
		clip->removeNote(n4);
		QCOMPARE(clip->length().getTicks(), barTicks);
		QCOMPARE(Engine::patternStore()->lengthOfPattern(0), bar_t{1});
	}

	void kickerAndTripleOscillatorStepPlaybackProducesAudio()
	{
		auto* song = Engine::getSong();
		auto* ae = Engine::audioEngine();
		QVERIFY(song != nullptr);
		QVERIFY(ae != nullptr);

		auto measureInstrumentPeak = [&](const QString& pluginName, const QString& asciiPattern) -> float {
			Engine::patternStore()->clearAllTracks();
			if (Engine::patternStore()->numOfPatterns() == 0)
			{
				song->addPatternTrack();
			}

			auto* tr = static_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::patternStore()));
			auto* inst = tr->loadInstrument(pluginName);
			if (!inst || inst->nodeName() != pluginName)
			{
				return -2.0f;
			}
			tr->setName(pluginName);
			if (tr->numOfClips() == 0) { tr->createClipsForPattern(0); }

			auto* clip = static_cast<MidiClip*>(tr->getClip(0));
			if (!clip || !clip->applyAsciiPattern(asciiPattern))
			{
				return -1.0f;
			}

			song->setPlayPos(0, Song::PlayMode::Pattern);
			song->playPattern();

			float peak = 0.0f;
			for (int p = 0; p < 40; ++p)
			{
				const auto buf = ae->renderNextPeriod();
				for (const auto& frame : buf)
				{
					peak = std::max(peak, std::max(std::abs(frame[0]), std::abs(frame[1])));
				}
			}

			song->stop();
			ae->clear();
			ae->renderNextPeriod();
			return peak;
		};

		const float kickerPeak = measureInstrumentPeak(QStringLiteral("kicker"), QStringLiteral("X...x...x...x..."));
		QVERIFY2(kickerPeak > 0.01f, qPrintable(QStringLiteral("Expected audible Kicker step playback, got peak=%1").arg(kickerPeak)));

		const float toPeak = measureInstrumentPeak(QStringLiteral("tripleoscillator"), QStringLiteral("x...x...x...x..."));
		QVERIFY2(toPeak > 0.01f, qPrintable(QStringLiteral("Expected audible TripleOscillator step playback, got peak=%1").arg(toPeak)));
	}

	void tempoChange140To80UpdatesPlaybackRateInPatternMode()
	{
		auto* song = Engine::getSong();
		auto* ae = Engine::audioEngine();
		QVERIFY(song != nullptr);
		QVERIFY(ae != nullptr);

		auto* tr = addPatternTrack(QStringLiteral("TempoTestKick"));
		auto* clip = static_cast<MidiClip*>(tr->getClip(0));
		QVERIFY(clip != nullptr);
		clip->fillEveryNSteps(4);

		// Start at 140 BPM and verify framesPerTick and rendered advance rate
		song->tempoModel().setValue(140);
		const float fpt140 = Engine::framesPerTick();
		QVERIFY(fpt140 > 1.0f);

		song->setPlayPos(0, Song::PlayMode::Pattern);
		song->playPattern();
		const int periodsToRender = 80;
		for (int i = 0; i < periodsToRender; ++i)
		{
			ae->renderNextPeriod();
		}
		const tick_t ticksAt140 = song->getPlayPos(Song::PlayMode::Pattern).getTicks();

		// Reduce tempo live from 140 -> 80 BPM without stopping playback
		song->tempoModel().setValue(80);
		const float fpt80 = Engine::framesPerTick();
		QVERIFY2(std::abs((fpt80 / fpt140) - (140.0f / 80.0f)) < 0.01f,
			qPrintable(QStringLiteral("Expected framesPerTick ratio ~1.75, got %1").arg(fpt80 / fpt140)));

		song->setPlayPos(0, Song::PlayMode::Pattern);
		for (int i = 0; i < periodsToRender; ++i)
		{
			ae->renderNextPeriod();
		}
		const tick_t ticksAt80 = song->getPlayPos(Song::PlayMode::Pattern).getTicks();

		song->stop();
		ae->clear();
		ae->renderNextPeriod();

		QVERIFY(ticksAt140 > 0);
		QVERIFY(ticksAt80 > 0);
		QVERIFY2(ticksAt80 < ticksAt140,
			qPrintable(QStringLiteral("Expected 80 BPM (%1 ticks) to advance slower than 140 BPM (%2 ticks)").arg(ticksAt80).arg(ticksAt140)));
		const double speedRatio = static_cast<double>(ticksAt140) / static_cast<double>(ticksAt80);
		QVERIFY2(std::abs(speedRatio - (140.0 / 80.0)) < 0.15,
			qPrintable(QStringLiteral("Expected playback speed ratio ~1.75 (140/80), got %1").arg(speedRatio)));
	}

	void perRowLiveCodeSmartDefaultsPlaybackXmlAndBake()
	{
		auto* ps = Engine::patternStore();
		auto* song = Engine::getSong();
		auto* ae = Engine::audioEngine();
		QVERIFY(ps != nullptr && song != nullptr && ae != nullptr);

		// Ensure at least 2 patterns exist so we can verify per-pattern independent expressions
		while (ps->numOfPatterns() < 2)
		{
			song->addPatternTrack();
		}

		auto* drumTrack = static_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, ps));
		drumTrack->loadInstrument(QStringLiteral("drumrack"));
		drumTrack->setName(QStringLiteral("DrumRack"));
		while (drumTrack->numOfClips() < 2) { drumTrack->createClipsForPattern(drumTrack->numOfClips()); }

		auto* synthTrack = static_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, ps));
		synthTrack->loadInstrument(QStringLiteral("tripleoscillator"));
		synthTrack->setName(QStringLiteral("SynthLead"));
		while (synthTrack->numOfClips() < 2) { synthTrack->createClipsForPattern(synthTrack->numOfClips()); }

		auto* drumP0 = static_cast<MidiClip*>(drumTrack->getClip(0));
		auto* drumP1 = static_cast<MidiClip*>(drumTrack->getClip(1));
		auto* synthP0 = static_cast<MidiClip*>(synthTrack->getClip(0));
		QVERIFY(drumP0 && drumP1 && synthP0);

		// 1. Smart defaults per instrument type
		drumP0->setCodeMode(true, false);
		QVERIFY(drumP0->isCodeMode());
		QCOMPARE(drumP0->codeScaleBadgeText(), QStringLiteral("Drums"));
		QCOMPARE(drumP0->codeRateBadgeText(), QStringLiteral("1 Bar"));
		QVERIFY(drumP0->codeDiagnostics().valid);
		QCOMPARE(drumP0->codeDiagnostics().layerCount, 3);
		QVERIFY(!drumP0->codePreviewHits().empty());
		QVERIFY(drumP0->rtCodeSnapshot() != nullptr);

		synthP0->setCodeMode(true, false);
		QCOMPARE(synthP0->codeScaleBadgeText(), QStringLiteral("C Min·4"));
		QCOMPARE(synthP0->codeConfig().patternNotes, QStringLiteral("0 2 4 <7 5>"));

		// 2. Pattern 1 on the same track stays independent (Grid mode until enabled with its own code)
		QVERIFY(!drumP1->isCodeMode());
		drumP1->setCodeMode(true, false);
		drumP1->setCodeNotesText(QStringLiteral("bd*4 | cp ~ cp ~"), false);
		QCOMPARE(drumP0->codeConfig().patternNotes, QStringLiteral("bd ~ [~ bd] ~ | ~ sd ~ <sd [sd*2]> | hh*8"));
		QCOMPARE(drumP1->codeConfig().patternNotes, QStringLiteral("bd*4 | cp ~ cp ~"));

		// 3. Stage-0 real-time playback works with ZERO rack MIDI FX devices enabled!
		QVERIFY(!synthTrack->midiFxChain()->hasEnabledDevices());
		drumTrack->setMuted(true);
		ps->setCurrentPattern(0);
		song->tempoModel().setValue(120);
		song->setPlayPos(0, Song::PlayMode::Pattern);
		song->playPattern();

		float maxPeak = 0.0f;
		for (int i = 0; i < 40; ++i)
		{
			const auto buf = ae->renderNextPeriod();
			for (const auto& frame : buf)
			{
				maxPeak = std::max(maxPeak, std::max(std::abs(frame[0]), std::abs(frame[1])));
			}
		}
		song->stop();
		ae->clear();
		ae->renderNextPeriod();
		QVERIFY2(maxPeak > 0.001f,
			qPrintable(QStringLiteral("Expected audible output from per-row </> Live-Code synth, got peak=%1").arg(maxPeak)));

		// 4. XML round-trip persistence (<livecode .../>)
		QDomDocument doc;
		QDomElement clipEl = doc.createElement(QStringLiteral("midiclip"));
		doc.appendChild(clipEl);
		drumP1->saveSettings(doc, clipEl);

		auto* restoredTrack = addPatternTrack(QStringLiteral("RestoredCode"));
		auto* restoredClip = static_cast<MidiClip*>(restoredTrack->getClip(0));
		restoredClip->loadSettings(clipEl);
		QVERIFY(restoredClip->isCodeMode());
		QCOMPARE(restoredClip->codeConfig().patternNotes, QStringLiteral("bd*4 | cp ~ cp ~"));
		QCOMPARE(restoredClip->codeDiagnostics().layerCount, 2);

		// 5. Bake to editable notes exits Code mode cleanly
		const int bakedCount = drumP1->bakeCodeToNotes(false);
		QCOMPARE(bakedCount, 6); // 4 kicks + 2 claps
		QVERIFY(!drumP1->isCodeMode());
		QCOMPARE(static_cast<int>(drumP1->notes().size()), 6);
	}

	void perRowLiveCodeUiLayoutAndScreenshot()
	{
		auto* ps = Engine::patternStore();
		auto* song = Engine::getSong();
		QVERIFY(ps != nullptr && song != nullptr);
		if (ps->numOfPatterns() == 0)
		{
			song->addPatternTrack();
		}
		ps->setCurrentPattern(0);

		// Load real dark theme stylesheet & icon search paths for accurate visual rendering
		QDir::addSearchPath(QStringLiteral("artwork"), QStringLiteral("data/themes/default"));
		QDir::addSearchPath(QStringLiteral("resources"), QStringLiteral("data/themes/default"));
		QFile cssFile(QStringLiteral("data/themes/default/style.css"));
		if (cssFile.open(QIODevice::ReadOnly | QIODevice::Text))
		{
			qApp->setStyleSheet(QString::fromUtf8(cssFile.readAll()));
		}

		gui::PatternEditorWindow win(ps);
		win.resize(980, 380);
		win.show();

		// Row 1: DrumRack in `</>` Live-Code mode with 3 parallel layers + probability
		auto* drumTr = static_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, ps));
		drumTr->loadInstrument(QStringLiteral("drumrack"));
		drumTr->setName(QStringLiteral("DrumRack Kit"));
		drumTr->setColor(QColor(0xF5, 0x9E, 0x0B));
		if (drumTr->numOfClips() == 0) { drumTr->createClipsForPattern(0); }
		auto* drumClip = static_cast<MidiClip*>(drumTr->getClip(0));
		drumClip->setCodeMode(true, false);
		drumClip->setCodeNotesText(QStringLiteral("bd ~ [~ bd?] ~ | ~ sd ~ <sd [sd*2]> | hh*8?0.85"), false);

		// Row 2: Melodic Synth in `</>` Live-Code mode with slow /2, inline octave ' and bar-queued edit
		auto* leadTr = static_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, ps));
		leadTr->loadInstrument(QStringLiteral("tripleoscillator"));
		leadTr->setName(QStringLiteral("WaveForge Lead"));
		leadTr->setColor(QColor(0x38, 0xBD, 0xF8));
		if (leadTr->numOfClips() == 0) { leadTr->createClipsForPattern(0); }
		auto* leadClip = static_cast<MidiClip*>(leadTr->getClip(0));
		leadClip->setCodeMode(true, false);
		leadClip->setCodeNotesText(QStringLiteral("0 2 4 <7 5>/2 [4 2] 0' <2 0`>"), false);

		// Row 3: Classic 16-step Grid row (showing mixed Code + Grid rows side by side!)
		auto* percTr = addPatternTrack(QStringLiteral("Sub Kick (Grid)"));
		percTr->setColor(QColor(0x34, 0xD3, 0x99));
		auto* percClip = static_cast<MidiClip*>(percTr->getClip(0));
		percClip->applyAsciiPattern(QStringLiteral("X... x... X..o ..x."));

		drumTr->createView(win.m_editor);
		leadTr->createView(win.m_editor);
		percTr->createView(win.m_editor);

		// Demonstrate Bar-quantized queued edit on Row 2 for visual verification
		win.m_editor->setCodeBarQuantized(true);
		QVERIFY(leadClip->queueCodeNotesText(QStringLiteral("0(5,8) <4 7>/2 [2 5?] <0' 3>")));

		win.m_editor->setActiveStepClip(drumClip);
		win.m_editor->setStepGraphVisible(true);
		win.m_editor->updateMaxSteps();
		QCoreApplication::processEvents();
		QCoreApplication::processEvents();

		// Verify summary badge & zero clipping on all MidiClipViews
		QVERIFY(win.m_editor->stepSummaryText().contains(QStringLiteral("2 </>")));
		const auto clipViews = win.findChildren<gui::MidiClipView*>();
		QVERIFY(clipViews.size() >= 3);
		int visibleCodeEdits = 0;
		for (auto* mcv : clipViews)
		{
			if (!mcv->isVisible()) { continue; }
			const QRect toggleR = mcv->codeToggleRect();
			const QRect pillR = mcv->stepPillRect();
			QVERIFY2(toggleR.right() < mcv->width(),
				qPrintable(QStringLiteral("</> toggle clipped: right=%1 w=%2").arg(toggleR.right()).arg(mcv->width())));
			QVERIFY2(pillR.right() < toggleR.left(),
				qPrintable(QStringLiteral("Step pill overlaps </> toggle: pillRight=%1 toggleLeft=%2").arg(pillR.right()).arg(toggleR.left())));
			if (mcv->getMidiClip() && mcv->getMidiClip()->isCodeMode())
			{
				const auto edits = mcv->findChildren<QLineEdit*>();
				QCOMPARE(edits.size(), 1);
				QVERIFY(edits[0]->isVisible());
				QVERIFY2(edits[0]->geometry().right() < mcv->codeScaleRect().left(),
					qPrintable(QStringLiteral("Code QLineEdit overlaps Scale badge: editRight=%1 scaleLeft=%2")
						.arg(edits[0]->geometry().right()).arg(mcv->codeScaleRect().left())));
				++visibleCodeEdits;
			}
		}
		QCOMPARE(visibleCodeEdits, 2);

		const QByteArray dumpPath = qgetenv("OPENLOOPS_DUMP_PATTERN_CODE_PNG");
		if (!dumpPath.isEmpty())
		{
			win.grab().save(QString::fromUtf8(dumpPath));
		}
	}

	void barQuantizedHotSwapAndRpcUnification()
	{
		auto* ps = Engine::patternStore();
		auto* song = Engine::getSong();
		QVERIFY(ps != nullptr && song != nullptr);
		if (ps->numOfPatterns() == 0) { song->addPatternTrack(); }
		ps->setCurrentPattern(0);

		auto* trk = addPatternTrack(QStringLiteral("RpcLiveCode"));
		auto* clip = static_cast<MidiClip*>(trk->getClip(0));
		QVERIFY(clip != nullptr);

		// 1. Lock-free bar-quantized hot-swap lifecycle
		clip->setCodeMode(true, false);
		clip->setCodeNotesText(QStringLiteral("0 2 4 7"), false);
		const auto* snapBefore = clip->rtCodeSnapshot();
		QVERIFY(snapBefore != nullptr);

		QVERIFY(clip->queueCodeNotesText(QStringLiteral("0 3 5 7")));
		QVERIFY(clip->hasQueuedCode());
		QCOMPARE(clip->rtCodeSnapshot(), snapBefore); // Active RT snapshot unchanged until bar boundary!
		QCOMPARE(clip->codeConfig().patternNotes, QStringLiteral("0 2 4 7"));

		// Audio thread promotes on bar boundary (tick 0)
		QVERIFY(clip->promoteQueuedCodeSnapshotRt());
		QVERIFY(!clip->hasQueuedCode());
		QVERIFY(clip->rtCodeSnapshot() != snapBefore);

		// GUI thread consumes promotion
		QVERIFY(clip->consumeQueuedCodePromotion());
		QCOMPARE(clip->codeConfig().patternNotes, QStringLiteral("0 3 5 7"));
		QVERIFY(!clip->consumeQueuedCodePromotion());

		// 2. JSON-RPC set_pattern_code / get_pattern_code / bake_pattern_code
		OpenLoopsRpcServer rpc;
		auto callRpc = [&](const QString& method, const QJsonObject& params) {
			QJsonObject req;
			req["jsonrpc"] = "2.0";
			req["id"] = 1;
			req["method"] = method;
			req["params"] = params;
			return rpc.dispatchRequest(req).value("result").toObject();
		};

		const QJsonObject setRes = callRpc(QStringLiteral("set_pattern_code"), QJsonObject{
			{"track", "RpcLiveCode"},
			{"pattern", 0},
			{"notes", "bd ~ sd ~ | hh*4"},
			{"scale", "drums"},
			{"rate", "1 bar"},
			{"swing", 20}
		});
		QVERIFY(setRes["ok"].toBool());
		QVERIFY(setRes["enabled"].toBool());
		QVERIFY(setRes["valid"].toBool());
		QCOMPARE(setRes["layers"].toInt(), 2);
		QCOMPARE(clip->codeScaleBadgeText(), QStringLiteral("Drums"));
		QCOMPARE(static_cast<int>(std::lround(clip->codeConfig().patternSwing)), 20);

		const QJsonObject getRes = callRpc(QStringLiteral("get_pattern_code"), QJsonObject{
			{"track", "RpcLiveCode"},
			{"pattern", 0}
		});
		QCOMPARE(getRes["notes"].toString(), QStringLiteral("bd ~ sd ~ | hh*4"));
		QVERIFY(getRes["enabled"].toBool());

		const QJsonObject bakeRes = callRpc(QStringLiteral("bake_pattern_code"), QJsonObject{
			{"track", "RpcLiveCode"},
			{"pattern", 0}
		});
		QVERIFY(bakeRes["ok"].toBool());
		QCOMPARE(bakeRes["baked_notes"].toInt(), 6);
		QVERIFY(!bakeRes["enabled"].toBool());
		QVERIFY(!clip->isCodeMode());
	}

	void liveCodeOlpProjectRoundTrip()
	{
		auto* song = Engine::getSong();
		auto* ps = Engine::patternStore();
		QVERIFY(song != nullptr && ps != nullptr);

		song->clearProject();
		while (ps->numOfPatterns() < 2)
		{
			song->addPatternTrack();
		}

		auto* drumTrack = static_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, ps));
		drumTrack->loadInstrument(QStringLiteral("drumrack"));
		drumTrack->setName(QStringLiteral("DrumRackOlp"));
		while (drumTrack->numOfClips() < 2)
		{
			drumTrack->createClipsForPattern(drumTrack->numOfClips());
		}

		auto* clip0 = static_cast<MidiClip*>(drumTrack->getClip(0));
		auto* clip1 = static_cast<MidiClip*>(drumTrack->getClip(1));
		QVERIFY(clip0 != nullptr && clip1 != nullptr);

		const QString pat0Expr = QStringLiteral("bd ~ [~ bd] ~ | ~ sd ~ <sd [sd*2]> | hh*8");
		const QString pat1Expr = QStringLiteral("bd*4 | cp ~ cp ~ | oh ~ ~ oh");

		clip0->setCodeMode(true, false);
		clip0->setCodeNotesText(pat0Expr, false);
		{
			MidiFxDeviceConfig cfg = clip0->codeConfig();
			cfg.patternSwing = 18.0f;
			clip0->setCodeConfig(cfg, false);
		}

		clip1->setCodeMode(true, false);
		clip1->setCodeNotesText(pat1Expr, false);
		{
			MidiFxDeviceConfig cfg = clip1->codeConfig();
			cfg.patternRate = 4;
			clip1->setCodeConfig(cfg, false);
		}

		QTemporaryDir tmpDir;
		QVERIFY(tmpDir.isValid());
		const QString olpPath = tmpDir.filePath(QStringLiteral("drumrack_livecode_test.olp"));

		QVERIFY(song->saveProjectFile(olpPath, /*withResources=*/true));
		QVERIFY(QFile::exists(olpPath));

		song->clearProject();
		song->loadProject(olpPath);

		InstrumentTrack* reloadedDrum = nullptr;
		for (Track* t : Engine::patternStore()->tracks())
		{
			if (t && t->type() == Track::Type::Instrument && t->name() == QStringLiteral("DrumRackOlp"))
			{
				reloadedDrum = static_cast<InstrumentTrack*>(t);
				break;
			}
		}
		QVERIFY2(reloadedDrum != nullptr, "DrumRackOlp track not found in PatternStore after .olp reload");
		QVERIFY(reloadedDrum->numOfClips() >= 2);

		auto* reloaded0 = static_cast<MidiClip*>(reloadedDrum->getClip(0));
		auto* reloaded1 = static_cast<MidiClip*>(reloadedDrum->getClip(1));
		QVERIFY(reloaded0 != nullptr && reloaded1 != nullptr);

		QVERIFY2(reloaded0->isCodeMode(), "Pattern 0 DrumRack Live-Code mode was lost on .olp save/load");
		QCOMPARE(reloaded0->codeConfig().patternNotes, pat0Expr);
		QCOMPARE(reloaded0->codeScaleBadgeText(), QStringLiteral("Drums"));
		QCOMPARE(static_cast<int>(std::lround(reloaded0->codeConfig().patternSwing)), 18);
		QVERIFY(reloaded0->codeDiagnostics().valid);
		QVERIFY(reloaded0->rtCodeSnapshot() != nullptr);

		QVERIFY2(reloaded1->isCodeMode(), "Pattern 1 DrumRack Live-Code mode was lost on .olp save/load");
		QCOMPARE(reloaded1->codeConfig().patternNotes, pat1Expr);
		QCOMPARE(reloaded1->codeConfig().patternRate, 4);
		QVERIFY(reloaded1->codeDiagnostics().valid);
		QVERIFY(reloaded1->rtCodeSnapshot() != nullptr);

		// Verify PatternEditor MidiClipView shows the restored inline text box with exact text
		Engine::patternStore()->setCurrentPattern(0);
		gui::PatternEditorWindow win(Engine::patternStore());
		win.resize(900, 260);
		win.show();
		reloadedDrum->createView(win.m_editor);
		QCoreApplication::processEvents();

		const auto edits = win.findChildren<QLineEdit*>();
		bool foundPat0Edit = false;
		for (QLineEdit* ed : edits)
		{
			if (ed && ed->text() == pat0Expr && ed->isVisible())
			{
				foundPat0Edit = true;
				break;
			}
		}
		QVERIFY2(foundPat0Edit, "Expected visible inline QLineEdit with restored DrumRack text pattern after .olp load");
	}
};

QTEST_MAIN(PatternEditorTest)
#include "PatternEditorTest.moc"
