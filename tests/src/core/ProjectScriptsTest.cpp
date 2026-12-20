/*
 * ProjectScriptsTest.cpp - Unit tests for ProjectScriptStore, Trust Gate, ScriptsPanel, and RPC undo macros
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

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QDomDocument>
#include <QFile>
#include <QJsonArray>
#include <QJsonObject>
#include <QSignalSpy>
#include <QTest>

#include "Engine.h"
#include "OpenLoopsRpcServer.h"
#include "ProjectJournal.h"
#include "ProjectScriptStore.h"
#include "ScriptRunner.h"
#include "ScriptsPanel.h"
#include "ScriptTrack.h"
#include "ScriptTrackView.h"
#include "Song.h"
#include "SongEditor.h"

using namespace lmms;

class ProjectScriptsTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		Engine::init(true);
		Engine::projectJournal()->setJournalling(true);
	}

	void cleanupTestCase()
	{
		Engine::destroy();
	}

	void testStoreCrudXmlRoundTripAndTrustGate()
	{
		ProjectScriptStore store;
		QVERIFY(store.empty());
		QVERIFY(store.isTrusted());

		ProjectScript s1;
		s1.name = QStringLiteral("Kick Cut");
		s1.role = ScriptRole::Macro;
		s1.pinned = true;
		s1.code = QStringLiteral("print('cut ]]> safely')\n");
		const QString id1 = store.addScript(s1);
		QCOMPARE(store.count(), 1);
		QVERIFY(store.isTrusted());

		const QString id2 = store.duplicateScript(id1);
		QCOMPARE(store.count(), 2);
		QVERIFY(id2 != id1);

		const QString fpBefore = store.scriptsFingerprint();
		QVERIFY(!fpBefore.isEmpty());

		// Serialize to XML
		QDomDocument doc;
		QDomElement root = doc.createElement(QStringLiteral("song"));
		doc.appendChild(root);
		store.saveSettings(doc, root);

		const QDomElement scriptsElem = root.firstChildElement(QStringLiteral("scripts"));
		QVERIFY(!scriptsElem.isNull());

		// Load into a fresh store -> must start UNTRUSTED
		ProjectScriptStore loaded;
		QSignalSpy trustSpy(&loaded, &ProjectScriptStore::trustChanged);
		loaded.loadSettings(scriptsElem);
		QCOMPARE(loaded.count(), 2);
		QVERIFY(!loaded.isTrusted());
		QCOMPARE(trustSpy.count(), 1);
		QCOMPARE(loaded.scriptsFingerprint(), fpBefore);
		QCOMPARE(loaded.findById(id1)->code, s1.code);
		QCOMPARE(loaded.findById(id1)->pinned, true);
		QCOMPARE(loaded.findById(id1)->role, ScriptRole::Macro);

		// ScriptRunner must refuse execution while untrusted
		ScriptRunner runner(&loaded);
		QSignalSpy outSpy(&runner, &ScriptRunner::outputReceived);
		QVERIFY(!runner.runScript(id1));
		QVERIFY(!runner.isRunning());
		QVERIFY(outSpy.count() >= 1);

		// Trusting enables execution and clear() resets trust
		loaded.setTrusted(true);
		QVERIFY(loaded.isTrusted());
		loaded.clear();
		QVERIFY(loaded.empty());
		QVERIFY(loaded.isTrusted());
	}

	void testScriptsPanelTrustBannerAndPinnedMacros()
	{
		ProjectScriptStore store;
		ProjectScript macro1;
		macro1.name = QStringLiteral("1-Bar Kick Cut");
		macro1.role = ScriptRole::Macro;
		macro1.pinned = true;
		macro1.code = QStringLiteral("# macro 1\n");
		store.addScript(macro1);

		ProjectScript pat1;
		pat1.name = QStringLiteral("Acid Drop");
		pat1.role = ScriptRole::LivePattern;
		pat1.pinned = false;
		pat1.code = QStringLiteral("# pattern 1\n");
		store.addScript(pat1);

		store.setTrusted(false);

		gui::ScriptsPanel panel(&store);
		QCOMPARE(panel.scriptRowCount(), 2);
		QCOMPARE(panel.pinnedMacroButtonCount(), 1);
		QVERIFY(panel.isTrustBannerVisible());

		store.setTrusted(true);
		QVERIFY(!panel.isTrustBannerVisible());
	}

	void testRpcBeginEndUndoMacro()
	{
		auto* journal = Engine::projectJournal();
		journal->clearJournal();
		journal->setJournalling(true);

		OpenLoopsRpcServer server;
		auto call = [&](const QString& method, const QJsonObject& params = {}) {
			QJsonObject req;
			req["jsonrpc"] = "2.0";
			req["id"] = 1;
			req["method"] = method;
			req["params"] = params;
			return server.dispatchRequest(req).value("result").toObject();
		};

		const int initialBpm = Engine::getSong()->getTempo();

		QJsonObject beginParams;
		beginParams["label"] = QStringLiteral("Script: Live Tempo Sweep");
		beginParams["category"] = QStringLiteral("Script");
		const QJsonObject beginRes = call(QStringLiteral("begin_undo_macro"), beginParams);
		QVERIFY(beginRes["ok"].toBool());

		// Perform two separate BPM changes inside the macro
		QJsonObject bpm1;
		bpm1["bpm"] = 142;
		call(QStringLiteral("set_bpm"), bpm1);

		QJsonObject bpm2;
		bpm2["bpm"] = 145;
		call(QStringLiteral("set_bpm"), bpm2);

		const QJsonObject hist = call(QStringLiteral("end_undo_macro"));
		QCOMPARE(hist["count"].toInt(), 1);
		QCOMPARE(Engine::getSong()->getTempo(), 145);

		// Single undo reverts both changes cleanly
		call(QStringLiteral("undo"));
		QCOMPARE(Engine::getSong()->getTempo(), initialBpm);
	}

	void testBuiltinTemplatesAndQuantizedPatternQueueRpc()
	{
		// 1. Built-in templates include Live Rigs and pinned Performance Macros
		const auto& templates = ProjectScriptStore::builtinTemplates();
		QVERIFY(templates.size() >= 6);
		bool hasRig = false;
		bool hasPinnedMacro = false;
		for (const auto& t : templates)
		{
			if (t.role == ScriptRole::Setup) { hasRig = true; }
			if (t.role == ScriptRole::Macro && t.pinned) { hasPinnedMacro = true; }
			QVERIFY(!t.name.isEmpty());
			QVERIFY(!t.code.isEmpty());
		}
		QVERIFY(hasRig);
		QVERIFY(hasPinnedMacro);

		// 2. Idempotent ensure_pattern + list_patterns + queue_pattern + cancel_queued_pattern
		OpenLoopsRpcServer server;
		auto call = [&](const QString& method, const QJsonObject& params = {}) {
			QJsonObject req;
			req["jsonrpc"] = "2.0";
			req["id"] = 1;
			req["method"] = method;
			req["params"] = params;
			return server.dispatchRequest(req).value("result").toObject();
		};

		const QJsonObject p1 = call(QStringLiteral("ensure_pattern"), QJsonObject{{"name", "Intro"}});
		QVERIFY(p1["created"].toBool());
		const int introIdx = p1["index"].toInt();

		// Calling ensure_pattern again with same name must reuse, not duplicate
		const QJsonObject p1Again = call(QStringLiteral("ensure_pattern"), QJsonObject{{"name", "Intro"}});
		QVERIFY(!p1Again["created"].toBool());
		QCOMPARE(p1Again["index"].toInt(), introIdx);

		const QJsonObject p2 = call(QStringLiteral("ensure_pattern"), QJsonObject{{"name", "Drop"}});
		QVERIFY(p2["created"].toBool());
		const int dropIdx = p2["index"].toInt();
		QVERIFY(dropIdx != introIdx);

		const QJsonObject listed = call(QStringLiteral("list_patterns"));
		QVERIFY(listed["patterns"].toArray().size() >= 2);

		// Queue while playing in Pattern mode -> stays queued until bar boundary
		Engine::getSong()->playPattern();
		const QJsonObject qRes = call(QStringLiteral("queue_pattern"),
			QJsonObject{{"pattern", "Drop"}, {"quantize", "4 bars"}});
		QCOMPARE(qRes["queued"].toInt(), dropIdx);
		QCOMPARE(Engine::getSong()->queuedPattern(), dropIdx);

		// Cancel queued pattern
		const QJsonObject cRes = call(QStringLiteral("cancel_queued_pattern"));
		QCOMPARE(cRes["queued"].toInt(), -1);
		QCOMPARE(Engine::getSong()->queuedPattern(), -1);

		Engine::getSong()->stop();

		// ScriptsPanel pattern strip reflects PatternStore patterns
		ProjectScriptStore store;
		gui::ScriptsPanel panel(&store);
		QVERIFY(panel.patternPillCount() >= 2);
	}

	void capturePatternToLiveCodeScriptAndTemplates()
	{
		// 1. Verify unified Live-Code Rig template exists
		bool foundLiveCodeRig = false;
		for (const auto& tpl : ProjectScriptStore::builtinTemplates())
		{
			if (tpl.name.contains(QStringLiteral("Live-Code Rig")))
			{
				foundLiveCodeRig = true;
				QVERIFY(tpl.code.contains(QStringLiteral(".code(")));
				break;
			}
		}
		QVERIFY(foundLiveCodeRig);

		// 2. Create a `</>` Live-Code row via RPC and capture it via ScriptsPanel::captureCurrentPatternToScript()
		OpenLoopsRpcServer server;
		auto call = [&](const QString& method, const QJsonObject& params = {}) {
			QJsonObject req;
			req["jsonrpc"] = "2.0";
			req["id"] = 1;
			req["method"] = method;
			req["params"] = params;
			return server.dispatchRequest(req).value("result").toObject();
		};

		const QJsonObject patRes = call(QStringLiteral("ensure_pattern"), QJsonObject{{"name", "CaptureScene"}});
		const int patIdx = patRes["index"].toInt();
		call(QStringLiteral("queue_pattern"), QJsonObject{{"pattern", patIdx}, {"quantize", "now"}});
		call(QStringLiteral("add_track"), QJsonObject{{"name", "Drums"}, {"instrument", "drumrack"}, {"target", "pattern"}, {"reuse", true}});
		call(QStringLiteral("set_pattern_code"), QJsonObject{
			{"track", "Drums"},
			{"pattern", patIdx},
			{"notes", "bd ~ sd ~ | hh*8?0.8"},
			{"scale", "drums"},
			{"rate", "1 bar"}
		});

		ProjectScriptStore store;
		gui::ScriptsPanel panel(&store);
		const QString capturedId = panel.captureCurrentPatternToScript();
		QVERIFY(!capturedId.isEmpty());
		const ProjectScript* captured = store.findById(capturedId);
		QVERIFY(captured != nullptr);
		QVERIFY(captured->code.contains(QStringLiteral("pat.code('Drums', 'bd ~ sd ~ | hh*8?0.8'")));
		QVERIFY(captured->code.contains(QStringLiteral("scale='drums'")));

		const QByteArray dumpPath = qgetenv("OPENLOOPS_DUMP_SCRIPTS_PANEL_PNG");
		if (!dumpPath.isEmpty())
		{
			panel.resize(780, 420);
			panel.show();
			QCoreApplication::processEvents();
			panel.grab().save(QString::fromUtf8(dumpPath));
		}
	}

	void testPythonTriggerTrackEndToEndAndUi()
	{
		auto* song = Engine::getSong();
		auto* journal = Engine::projectJournal();
		QVERIFY(song != nullptr && journal != nullptr);
		song->scriptStore()->setTrusted(true);

		// Register a reusable Project Script in Song's store
		ProjectScript s;
		s.name = QStringLiteral("Capture: Drop");
		s.role = ScriptRole::LivePattern;
		s.code = QStringLiteral("print('Drop triggered!')\n");
		const QString dropId = song->scriptStore()->addScript(s);
		QVERIFY(!dropId.isEmpty());

		// 1. JSON-RPC: add_script_track, add_script_trigger, list_script_tracks, remove_script_trigger
		OpenLoopsRpcServer server;
		auto call = [&](const QString& method, const QJsonObject& params = {}) {
			QJsonObject req;
			req["jsonrpc"] = "2.0";
			req["id"] = 1;
			req["method"] = method;
			req["params"] = params;
			return server.dispatchRequest(req).value("result").toObject();
		};

		const QJsonObject trRes = call(QStringLiteral("add_script_track"), QJsonObject{{"name", "Live Arrangement"}});
		QVERIFY(trRes["ok"].toBool());
		QVERIFY(trRes["created"].toBool());
		QCOMPARE(trRes["name"].toString(), QStringLiteral("Live Arrangement"));

		// Calling again with reuse=true must reuse
		const QJsonObject trRes2 = call(QStringLiteral("add_script_track"), QJsonObject{{"name", "Live Arrangement"}, {"reuse", true}});
		QVERIFY(!trRes2["created"].toBool());

		const QJsonObject t1 = call(QStringLiteral("add_script_trigger"), QJsonObject{
			{"track", "Live Arrangement"},
			{"bar", 0},
			{"bars", 1},
			{"script", "Capture: Drop"},
			{"lookahead", true}
		});
		QVERIFY(t1["ok"].toBool());
		QCOMPARE(t1["label"].toString(), QStringLiteral("Capture: Drop"));

		const QJsonObject t2 = call(QStringLiteral("add_script_trigger"), QJsonObject{
			{"track", "Live Arrangement"},
			{"bar", 2},
			{"bars", 6},
			{"every", 2},
			{"label", "Breakbeat Mutation"},
			{"code", "print('mutate!')\n"},
			{"lookahead", true}
		});
		QVERIFY(t2["ok"].toBool());
		QCOMPARE(t2["every"].toInt(), 2);
		QCOMPARE(t2["bars"].toInt(), 6);

		const QJsonObject t3 = call(QStringLiteral("add_script_trigger"), QJsonObject{
			{"track", "Live Arrangement"},
			{"bar", 8},
			{"bars", 1},
			{"code", "print('hush!')\n"},
			{"label", "Hush Outro"},
			{"lookahead", false}
		});
		QVERIFY(t3["ok"].toBool());

		const QJsonObject listed = call(QStringLiteral("list_script_tracks"));
		QVERIFY(listed["count"].toInt() >= 1);

		// Locate the ScriptTrack pointer
		ScriptTrack* st = nullptr;
		for (Track* t : song->tracks())
		{
			if (auto* cand = dynamic_cast<ScriptTrack*>(t); cand && cand->name() == QLatin1String("Live Arrangement"))
			{
				st = cand;
				break;
			}
		}
		QVERIFY(st != nullptr);
		QCOMPARE(static_cast<int>(st->getClips().size()), 3);

		// 2. XML round-trip persistence
		QDomDocument doc;
		QDomElement clipEl = doc.createElement(QStringLiteral("scriptclip"));
		doc.appendChild(clipEl);
		ScriptClip* mutClip = st->triggerAtBar(2);
		QVERIFY(mutClip != nullptr);
		mutClip->saveSettings(doc, clipEl);

		auto* restoredClip = new ScriptClip(st);
		restoredClip->loadSettings(clipEl);
		QCOMPARE(restoredClip->startPosition().getBar(), 2);
		QCOMPARE(restoredClip->length().getBar(), 6);
		QCOMPARE(restoredClip->repeatEveryBars(), 2);
		QVERIFY(restoredClip->lookaheadBeat());
		QCOMPARE(restoredClip->inlineCode(), QStringLiteral("print('mutate!')\n"));
		delete restoredClip;

		// 3. RT bar-crossing trigger detection (lookahead = 1 beat = 48 ticks before bar!)
		song->playSong();
		st->resetTriggerCursor();
		const int beforeCount = st->totalDispatchedCount();
		// Bar 2 = tick 384 -> with 1-beat lookahead, fires at tick 336 (384 - 48)
		QVERIFY(st->play(TimePos(336), 64, 0, -1));
		// Duplicate call on same tick must NOT double-fire
		QVERIFY(!st->play(TimePos(336), 64, 0, -1));
		// Bar 4 = tick 768 -> recurring every 2 bars with lookahead fires at tick 720 (768 - 48)
		QVERIFY(st->play(TimePos(720), 64, 0, -1));
		// Bar 8 = tick 1536 (lookahead=false) -> fires exactly at tick 1536
		QVERIFY(st->play(TimePos(1536), 64, 0, -1));
		const int drained = st->drainPendingTriggers();
		QCOMPARE(drained, 3);
		QCOMPARE(st->totalDispatchedCount(), beforeCount + 3);

		// Muted track must NOT trigger
		st->setMuted(true);
		QVERIFY(!st->play(TimePos(0), 64, 0, -1));
		st->setMuted(false);
		song->stop();

		// 4. Trust gate blocks execution when project is untrusted
		song->scriptStore()->setTrusted(false);
		QVERIFY(!mutClip->executeNow());
		QVERIFY(mutClip->lastRunErrored());
		QVERIFY(mutClip->lastErrorText().contains(QStringLiteral("not trusted")));
		song->scriptStore()->setTrusted(true);

		// 5. Undo/Redo on ScriptClip edits
		journal->clearJournal();
		mutClip->setRepeatEveryBars(4, true);
		QCOMPARE(mutClip->repeatEveryBars(), 4);
		journal->undo();
		QCOMPARE(mutClip->repeatEveryBars(), 2);
		journal->redo();
		QCOMPARE(mutClip->repeatEveryBars(), 4);
		journal->undo();

		// 6. Visual UI verification + optional screenshot dump
		const QByteArray dumpPath = qgetenv("OPENLOOPS_DUMP_SCRIPT_TRACK_PNG");
		if (!dumpPath.isEmpty())
		{
			QDir::addSearchPath(QStringLiteral("artwork"), QStringLiteral("data/themes/default"));
			QDir::addSearchPath(QStringLiteral("resources"), QStringLiteral("data/themes/default"));
			QFile cssFile(QStringLiteral("data/themes/default/style.css"));
			if (cssFile.open(QIODevice::ReadOnly | QIODevice::Text))
			{
				qApp->setStyleSheet(QString::fromUtf8(cssFile.readAll()));
			}
			// Mark bar 0 clip as freshly fired so screenshot shows the cyan fire-pulse too!
			if (auto* c0 = st->triggerAtBar(0))
			{
				c0->markFired(QDateTime::currentMSecsSinceEpoch());
			}
			gui::TrackContainerView tcv(song);
			tcv.setPixelsPerBar(68);
			tcv.resize(980, 140);
			st->createView(&tcv);
			tcv.show();
			QCoreApplication::processEvents();
			QCoreApplication::processEvents();
			tcv.grab().save(QString::fromUtf8(dumpPath));
		}

		// Clean up RPC remove test
		const QJsonObject rmRes = call(QStringLiteral("remove_script_trigger"), QJsonObject{
			{"track", "Live Arrangement"}, {"bar", 8}
		});
		QCOMPARE(rmRes["removed"].toInt(), 1);
	}
};

QTEST_MAIN(ProjectScriptsTest)
#include "ProjectScriptsTest.moc"
