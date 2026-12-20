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
#include <QDomDocument>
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
#include "Song.h"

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
};

QTEST_MAIN(ProjectScriptsTest)
#include "ProjectScriptsTest.moc"
