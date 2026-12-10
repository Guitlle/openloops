/*
 * GlobalUndoTest.cpp - Comprehensive tests for Global 100-Step Undo/Redo
 *                      (ProjectJournal hybrid engine, macros, MIDI FX + Bake undo,
 *                       UndoHistoryView GUI, and JSON-RPC endpoints)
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
#include <QCheckBox>
#include <QCoreApplication>
#include <QDir>
#include <QDoubleSpinBox>
#include <QJsonArray>
#include <QJsonObject>
#include <QListWidget>
#include <QPixmap>
#include <QPushButton>
#include <QSignalSpy>
#include <QtTest>

#include "AudioToolsDialog.h"
#include "ConfigManager.h"
#include "Engine.h"
#include "InstrumentTrack.h"
#include "MidiClip.h"
#include "MidiFx.h"
#include "Note.h"
#include "OpenLoopsRpcServer.h"
#include "PluginFactory.h"
#include "ProjectJournal.h"
#include "SampleBuffer.h"
#include "SampleClip.h"
#include "SampleTrack.h"
#include "Song.h"
#include "UndoHistoryView.h"

using namespace lmms;

class GlobalUndoTest : public QObject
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

	void init()
	{
		auto* j = Engine::projectJournal();
		j->clearJournal();
		j->setJournalling(true);
	}

	void cleanup()
	{
		if (auto* j = Engine::projectJournal())
		{
			j->clearJournal();
		}
	}

	void test100StepCapAndJumpTo()
	{
		auto* j = Engine::projectJournal();
		QSignalSpy spy(j, &ProjectJournal::historyChanged);

		int value = 0;
		for (int i = 1; i <= 120; ++i)
		{
			const int prev = value;
			const int next = i;
			value = next;
			j->pushCommand(
				QStringLiteral("Set %1").arg(next),
				[&value, prev]() { value = prev; },
				[&value, next]() { value = next; },
				QStringLiteral("Param"));
		}

		// Capped strictly at MAX_UNDO_STATES (100): retains steps 21..120
		QCOMPARE(j->count(), ProjectJournal::MAX_UNDO_STATES);
		QCOMPARE(j->currentIndex(), 100);
		QCOMPARE(value, 120);
		QCOMPARE(j->undoText(), QStringLiteral("Set 120"));
		QVERIFY(spy.count() >= 120);

		// Jump back 60 steps -> step 40 of 100 (value = 60)
		j->jumpTo(40);
		QCOMPARE(j->currentIndex(), 40);
		QCOMPARE(value, 60);
		QVERIFY(j->canUndo());
		QVERIFY(j->canRedo());
		QCOMPARE(j->undoText(), QStringLiteral("Set 60"));
		QCOMPARE(j->redoText(), QStringLiteral("Set 61"));

		// Jump forward to 85 -> value = 105
		j->jumpTo(85);
		QCOMPARE(j->currentIndex(), 85);
		QCOMPARE(value, 105);

		// Jump to 0 (oldest retained baseline) -> value = 20
		j->jumpTo(0);
		QCOMPARE(j->currentIndex(), 0);
		QCOMPARE(value, 20);
		QVERIFY(!j->canUndo());
		QVERIFY(j->canRedo());

		// Recording a new action from cursor=0 discards the redo branch
		value = 999;
		j->pushCommand(
			QStringLiteral("Branch Edit"),
			[&value]() { value = 20; },
			[&value]() { value = 999; },
			QStringLiteral("Edit"));
		QCOMPARE(j->count(), 1);
		QCOMPARE(j->currentIndex(), 1);
		QVERIFY(!j->canRedo());
		j->undo();
		QCOMPARE(value, 20);
	}

	void testAutoLabeledCheckpointsForModelsAndMidiClips()
	{
		auto* j = Engine::projectJournal();
		auto* song = Engine::getSong();
		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		QVERIFY(track != nullptr);
		track->loadInstrument("tripleoscillator");
		track->setName(QStringLiteral("Lead"));

		// 1. Model checkpoint auto-labeling & undo/redo (AutomatableModel::setValue records checkpoint)
		track->volumeModel()->setValue(100.0f);
		track->volumeModel()->setValue(55.0f);
		QCOMPARE(j->count(), 1);
		QCOMPARE(j->entryInfo(0).category, QStringLiteral("Param"));
		QVERIFY(j->undoText().contains(QStringLiteral("Volume")));

		j->undo();
		QCOMPARE(qRound(track->volumeModel()->value()), 100);
		j->redo();
		QCOMPARE(qRound(track->volumeModel()->value()), 55);

		// 2. MidiClip checkpoint auto-labeling & undo/redo
		auto* clip = dynamic_cast<MidiClip*>(track->createClip(TimePos(0)));
		QVERIFY(clip != nullptr);
		clip->addNote(Note(TimePos(48), TimePos(0), 60, 100, 0), false);
		clip->addJournalCheckPoint(); // legacy zero-arg call site!
		clip->addNote(Note(TimePos(48), TimePos(48), 64, 100, 0), false);
		QCOMPARE(static_cast<int>(clip->notes().size()), 2);
		QCOMPARE(j->entryInfo(j->count() - 1).category, QStringLiteral("Notes"));
		QVERIFY(j->undoText().contains(QStringLiteral("Lead")));

		j->undo();
		QCOMPARE(static_cast<int>(clip->notes().size()), 1);
		j->redo();
		QCOMPARE(static_cast<int>(clip->notes().size()), 2);

		song->removeTrack(track);
		delete track;
	}

	void testMidiFxChainAndAtomicBakeUndoRedo()
	{
		auto* j = Engine::projectJournal();
		auto* song = Engine::getSong();
		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		QVERIFY(track != nullptr);
		track->setName(QStringLiteral("ArpLead"));
		track->loadInstrument("tripleoscillator");

		// Add ScaleLock + Arpeggiator -> 2 undo entries
		track->midiFxChain()->addDevice(MidiFxType::ScaleLock);
		MidiFxDeviceConfig arp;
		arp.type = MidiFxType::Arpeggiator;
		arp.arpRate = 1; // 1/8
		track->midiFxChain()->addDevice(arp);
		QCOMPARE(static_cast<int>(track->midiFxChain()->deviceCount()), 2);
		QCOMPARE(j->count(), 2);

		// Undo adding Arpeggiator, then redo it
		j->undo();
		QCOMPARE(static_cast<int>(track->midiFxChain()->deviceCount()), 1);
		j->redo();
		QCOMPARE(static_cast<int>(track->midiFxChain()->deviceCount()), 2);

		// Bake a 1-bar clip -> single atomic macro undoes BOTH baked notes AND chain bypass!
		auto* clip = dynamic_cast<MidiClip*>(track->createClip(TimePos(0)));
		clip->addNote(Note(TimePos(DefaultTicksPerBar), TimePos(0), 60, 100, 0), false);
		clip->updateLength();

		const int countBeforeBake = j->count();
		const int baked = track->bakeMidiFxToClip(clip, true);
		QCOMPARE(baked, 8);
		QCOMPARE(static_cast<int>(clip->notes().size()), 8);
		QVERIFY(!track->midiFxChain()->hasEnabledDevices());
		QCOMPARE(j->count(), countBeforeBake + 1); // single atomic macro!
		QVERIFY(j->undoText().contains(QStringLiteral("Bake MIDI FX")));

		// One Ctrl+Z restores original 1-note clip AND re-enables MIDI FX rack!
		j->undo();
		QCOMPARE(static_cast<int>(clip->notes().size()), 1);
		QVERIFY(track->midiFxChain()->hasEnabledDevices());

		// Redo re-applies bake + bypass!
		j->redo();
		QCOMPARE(static_cast<int>(clip->notes().size()), 8);
		QVERIFY(!track->midiFxChain()->hasEnabledDevices());

		song->removeTrack(track);
		delete track;
	}

	void testMacroGroupingOrder()
	{
		auto* j = Engine::projectJournal();
		QString log;
		{
			ProjectJournal::ScopedMacro m(j, QStringLiteral("Compound Edit"), QStringLiteral("Project"));
			j->pushCommand(QStringLiteral("Step 1"), [&]() { log += "U1;"; }, [&]() { log += "R1;"; });
			j->pushCommand(QStringLiteral("Step 2"), [&]() { log += "U2;"; }, [&]() { log += "R2;"; });
		}
		QCOMPARE(j->count(), 1);
		QCOMPARE(j->undoText(), QStringLiteral("Compound Edit"));

		j->undo();
		QCOMPARE(log, QStringLiteral("U2;U1;")); // reverse order on undo
		log.clear();
		j->redo();
		QCOMPARE(log, QStringLiteral("R1;R2;")); // forward order on redo
	}

	void testUndoHistoryViewGuiAndClickToJump()
	{
		auto* j = Engine::projectJournal();
		gui::UndoHistoryView view(j);
		view.resize(280, 320);
		QCOMPARE(view.rowCount(), 1); // Row 0 = Initial State

		int state = 0;
		for (int i = 1; i <= 5; ++i)
		{
			const int prev = state;
			state = i;
			j->pushCommand(
				QStringLiteral("Action %1").arg(i),
				[&state, prev]() { state = prev; },
				[&state, i]() { state = i; },
				QStringLiteral("Edit"));
		}
		QCoreApplication::processEvents();
		QCOMPARE(view.rowCount(), 6); // Initial State + 5 actions

		// Simulate clicking row 2 in the list widget -> jumps straight to step 2!
		auto* list = view.findChild<QListWidget*>();
		QVERIFY(list != nullptr);
		list->setCurrentRow(2);
		QCoreApplication::processEvents();
		QCOMPARE(j->currentIndex(), 2);
		QCOMPARE(state, 2);

		const QPixmap shot = view.grab();
		QVERIFY(!shot.isNull());
		QVERIFY(shot.width() >= 240 && shot.height() >= 200);
	}

	void testUndoRedoOverJsonRpc()
	{
		auto* j = Engine::projectJournal();
		int x = 10;
		for (int i = 1; i <= 3; ++i)
		{
			const int prev = x;
			x = 10 + i;
			j->pushCommand(
				QStringLiteral("RPC Step %1").arg(i),
				[&x, prev]() { x = prev; },
				[&x, i]() { x = 10 + i; },
				QStringLiteral("Edit"));
		}

		OpenLoopsRpcServer server;
		auto call = [&](const QString& method, const QJsonObject& params = {}) {
			QJsonObject req;
			req["jsonrpc"] = "2.0";
			req["id"] = 1;
			req["method"] = method;
			req["params"] = params;
			return server.dispatchRequest(req).value("result").toObject();
		};

		const QJsonObject hist = call("undo_history");
		QCOMPARE(hist["count"].toInt(), 3);
		QCOMPARE(hist["current_index"].toInt(), 3);
		QCOMPARE(hist["max_steps"].toInt(), 100);
		QCOMPARE(hist["entries"].toArray().size(), 3);

		const QJsonObject afterUndo = call("undo", QJsonObject{{"steps", 2}});
		QCOMPARE(afterUndo["current_index"].toInt(), 1);
		QCOMPARE(x, 11);

		const QJsonObject afterRedo = call("redo", QJsonObject{{"steps", 1}});
		QCOMPARE(afterRedo["current_index"].toInt(), 2);
		QCOMPARE(x, 12);

		const QJsonObject afterJump = call("undo_history", QJsonObject{{"jump_to", 0}});
		QCOMPARE(afterJump["current_index"].toInt(), 0);
		QCOMPARE(x, 10);
	}

	void testLifecycleSafetyDeadEntriesAndSingleSignalJump()
	{
		// 1. UndoHistoryView & ScopedMacro survive ProjectJournal destruction safely (QPointer)
		{
			auto* tempJournal = new ProjectJournal();
			tempJournal->setJournalling(true);
			gui::UndoHistoryView view(tempJournal);
			tempJournal->pushCommand(QStringLiteral("Temp"), []() {}, []() {}, QStringLiteral("Edit"));
			QCOMPARE(view.rowCount(), 2);

			{
				ProjectJournal::ScopedMacro macro(tempJournal, QStringLiteral("Temp Macro"));
				delete tempJournal;
				tempJournal = nullptr;
				// ScopedMacro destructor must not crash on destroyed journal
			}
			// View must have safely refreshed to empty state via QPointer + destroyed()
			QCOMPARE(view.rowCount(), 1);
			view.refresh();
			QCOMPARE(view.rowCount(), 1);
		}

		// 2. jumpTo() emits historyChanged() ONCE even across many steps, and never overshoots dead joIDs
		auto* j = Engine::projectJournal();
		auto* song = Engine::getSong();
		auto* tempTrack = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		QVERIFY(tempTrack != nullptr);

		int val = 0;
		j->pushCommand(QStringLiteral("Step 1"), [&val]() { val = 0; }, [&val]() { val = 1; });
		val = 1;
		// Step 2: checkpoint on a model that will be deleted before jumpTo
		tempTrack->volumeModel()->setValue(42.0f);
		j->pushCommand(QStringLiteral("Step 3"), [&val]() { val = 1; }, [&val]() { val = 3; });
		val = 3;
		QCOMPARE(j->count(), 3);

		// Delete tempTrack so Step 2's joID becomes nullptr (dead)
		song->removeTrack(tempTrack);
		delete tempTrack;

		QSignalSpy spy(j, &ProjectJournal::historyChanged);
		j->jumpTo(1);
		QCOMPARE(j->currentIndex(), 1); // Must land at 1, not overshoot to 0
		QCOMPARE(val, 1);
		QCOMPARE(spy.count(), 1); // Exactly one historyChanged() emission

		// 3. Reentrant clearJournal() inside an undo callback defers cleanly instead of invalidating vector
		j->clearJournal();
		j->pushCommand(
			QStringLiteral("Self Clearing"),
			[j]() { j->clearJournal(); },
			[]() {});
		j->undo();
		QCOMPARE(j->count(), 0);
		QCOMPARE(j->currentIndex(), 0);
	}

	void testAudioToolsDialogUnifiedGlobalUndoAndVisualSync()
	{
		auto* j = Engine::projectJournal();
		auto* song = Engine::getSong();
		auto* track = dynamic_cast<SampleTrack*>(Track::create(Track::Type::Sample, song));
		QVERIFY(track != nullptr);
		track->setName(QStringLiteral("Vocal"));

		// Build a 1024-frame quiet asymmetric stereo ramp buffer so Normalize & Reverse visibly change it
		std::vector<SampleFrame> frames(1024);
		for (size_t i = 0; i < frames.size(); ++i)
		{
			const float v = 0.25f * static_cast<float>(i) / static_cast<float>(frames.size());
			frames[i] = SampleFrame{v, -v * 0.5f};
		}
		auto origBuf = std::make_shared<SampleBuffer>(frames.data(), frames.size(), 44100);
		auto* clip = dynamic_cast<SampleClip*>(track->createClip(TimePos(0)));
		QVERIFY(clip != nullptr);
		clip->setSampleBuffer(origBuf);
		j->clearJournal();

		{
			gui::AudioToolsDialog dlg;
			dlg.resize(900, 620);
			dlg.setTargetClip(clip);
			QVERIFY(!dlg.canUndo());
			QCOMPARE(dlg.undoStepCount(), 0);

			// 1. Destructive edit (Normalize) pushes 1 entry to global ProjectJournal
			QPushButton* normBtn = nullptr;
			for (QPushButton* b : dlg.findChildren<QPushButton*>())
			{
				if (b->text() == QStringLiteral("Normalize")) { normBtn = b; break; }
			}
			QVERIFY(normBtn != nullptr);
			normBtn->click();
			QCOMPARE(j->count(), 1);
			QCOMPARE(dlg.undoStepCount(), 1);
			QVERIFY(j->undoText().contains(QStringLiteral("Normalize")));
			const float peakAfterNorm = std::abs(clip->sample().buffer().data()[1023][0]);
			QVERIFY(peakAfterNorm > 0.9f);

			// 2. Clicking Normalize again is a no-op -> must NOT push a bogus duplicate undo entry!
			normBtn->click();
			QCOMPARE(j->count(), 1);

			// 3. Non-destructive clip property edits (Gain + Reverse) push to global ProjectJournal & undo cleanly
			QCheckBox* revCheck = nullptr;
			for (QCheckBox* cb : dlg.findChildren<QCheckBox*>())
			{
				if (cb->text() == QStringLiteral("Reverse")) { revCheck = cb; break; }
			}
			QVERIFY(revCheck != nullptr);
			revCheck->setChecked(true);
			QCOMPARE(j->count(), 2);
			QVERIFY(clip->sample().reversed());

			// Undo Reverse -> updates BOTH SampleClip AND checkbox in AudioToolsDialog!
			dlg.undoEdit();
			QCOMPARE(j->currentIndex(), 1);
			QVERIFY(!clip->sample().reversed());
			QVERIFY(!revCheck->isChecked());

			// Undo Normalize -> restores exact original peak!
			dlg.undoEdit();
			QCOMPARE(j->currentIndex(), 0);
			const float peakAfterUndo = std::abs(clip->sample().buffer().data()[1023][0]);
			QVERIFY(peakAfterUndo < 0.3f);

			// Redo both steps -> restores Normalize + Reverse
			dlg.redoEdit();
			dlg.redoEdit();
			QCOMPARE(j->currentIndex(), 2);
			QVERIFY(clip->sample().reversed());
			QVERIFY(std::abs(clip->sample().buffer().data()[1023][0]) > 0.9f);
		}

		// 4. Even AFTER AudioToolsDialog is destroyed, global Ctrl+Z still safely undoes clip edits!
		j->undo();
		QVERIFY(!clip->sample().reversed());
		j->undo();
		QVERIFY(std::abs(clip->sample().buffer().data()[1023][0]) < 0.3f);

		song->removeTrack(track);
		delete track;
	}
};

QTEST_MAIN(GlobalUndoTest)
#include "GlobalUndoTest.moc"
