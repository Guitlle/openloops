/*
 * ContentManagerLiveE2ETest.cpp - On-demand live network E2E tests for upstream CLAP releases
 *
 * NOT part of the default build or CTest suite (declared EXCLUDE_FROM_ALL).
 * Build & run explicitly on demand:
 *   cmake --build build --target ContentManagerLiveE2ETest
 *   QT_QPA_PLATFORM=offscreen ./build/tests/ContentManagerLiveE2ETest
 * Or run a single test slot:
 *   QT_QPA_PLATFORM=offscreen ./build/tests/ContentManagerLiveE2ETest dragonflyAndObxfLiveInstall
 *   QT_QPA_PLATFORM=offscreen ./build/tests/ContentManagerLiveE2ETest surgeXtLiveInstallAndPresetDiscovery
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
#include <cmath>
#include <vector>

#include <QDir>
#include <QFileInfo>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

#include "ClapControlBase.h"
#include "ClapManager.h"
#include "ClapPresetBar.h"
#include "ConfigManager.h"
#include "ContentManager.h"
#include "Engine.h"

using namespace lmms;

class ContentManagerLiveE2ETest : public QObject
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

	void dragonflyAndObxfLiveInstall()
	{
		QTemporaryDir tmp;
		QVERIFY(tmp.isValid());

		const QByteArray prevXdgData = qgetenv("XDG_DATA_HOME");
		const QString isolatedShare = tmp.path() + "/xdg_share";
		QVERIFY(QDir().mkpath(isolatedShare));
		qputenv("XDG_DATA_HOME", isolatedShare.toUtf8());

		const QString origWorkDir = ConfigManager::inst()->workingDir();
		ConfigManager::inst()->setWorkingDir(tmp.path() + "/workdir");

		ContentManager mgr(tmp.path() + "/openloops_live");
		QVERIFY(mgr.loadCatalogFromFile(QStringLiteral(OPENLOOPS_CATALOG_PATH)));

		// 1. Live 1-click install of Dragonfly Reverb 3.2.10 (.tar.xz -> 4 CLAP plugins)
		{
			Engine::getClapManager()->clear();
			QSignalSpy okSpy(&mgr, &ContentManager::installFinished);
			QSignalSpy failSpy(&mgr, &ContentManager::installFailed);
			QVERIFY(mgr.installItem("clap.dragonfly_reverb"));
			QVERIFY2(okSpy.wait(60000), failSpy.isEmpty() ? "Timeout" : qPrintable(failSpy.first().at(1).toString()));
			QCOMPARE(failSpy.count(), 0);
			QVERIFY(mgr.isInstalled("clap.dragonfly_reverb"));
			const auto rec = mgr.installedRecords().value("clap.dragonfly_reverb");
			QCOMPARE(rec.installedFiles.size(), 4);
			QVERIFY(Engine::getClapManager()->plugins().size() >= 4);
		}

		// 2. Live 1-click install of OB-Xf 1.0.3 (.deb -> OB-Xf.clap + factory patches)
		{
			Engine::getClapManager()->clear();
			QSignalSpy okSpy(&mgr, &ContentManager::installFinished);
			QSignalSpy failSpy(&mgr, &ContentManager::installFailed);
			QVERIFY(mgr.installItem("clap.ob_xf"));
			QVERIFY2(okSpy.wait(120000), failSpy.isEmpty() ? "Timeout" : qPrintable(failSpy.first().at(1).toString()));
			QCOMPARE(failSpy.count(), 0);
			QVERIFY(mgr.isInstalled("clap.ob_xf"));

			std::string obxfId;
			for (const auto& [pid, info] : Engine::getClapManager()->plugins())
			{
				if (info.isInstrument()) { obxfId = pid; }
			}
			QVERIFY(!obxfId.empty());

			ClapControlBase ctrl(nullptr, QString::fromStdString(obxfId));
			QVERIFY(ctrl.isLoaded());
			auto* inst = ctrl.clapInstance();
			QVERIFY(inst != nullptr);
			QVERIFY(inst->supportsState());

			gui::ClapPresetBar bar(&ctrl);
			bar.refreshPresets(false);
			bar.resize(360, 32);
			bar.grab();

			inst->pushNoteOn(0, 60, 0.9);
			std::vector<SampleFrame> out(512, SampleFrame{0.0f, 0.0f});
			float peak = 0.0f;
			for (int blk = 0; blk < 8; ++blk)
			{
				inst->process(nullptr, out.data(), 512);
				for (const auto& f : out)
				{
					peak = std::max(peak, std::max(std::fabs(f[0]), std::fabs(f[1])));
				}
			}
			QVERIFY2(peak > 1e-4f, qPrintable(QString("Expected audible OB-Xf signal, got peak=%1").arg(peak)));

			QString savedPath;
			QVERIFY(ctrl.saveUserPreset(QStringLiteral("Live Test Brass"), &savedPath));
			QVERIFY(QFileInfo::exists(savedPath));
			bar.refreshPresets(false);
			int userIdx = -1;
			for (size_t i = 0; i < bar.presets().size(); ++i)
			{
				if (bar.presets()[i].source == ClapPresetInfo::Source::OpenLoopsState
					&& bar.presets()[i].name == "Live Test Brass")
				{
					userIdx = static_cast<int>(i);
					break;
				}
			}
			QVERIFY(userIdx >= 0);
			QVERIFY(bar.selectPresetByIndex(userIdx));
		}

		QVERIFY(mgr.uninstallItem("clap.dragonfly_reverb"));
		QVERIFY(!mgr.isInstalled("clap.dragonfly_reverb"));
		QVERIFY(mgr.uninstallItem("clap.ob_xf"));
		QVERIFY(!mgr.isInstalled("clap.ob_xf"));

		ConfigManager::inst()->setWorkingDir(origWorkDir);
		if (prevXdgData.isEmpty()) { qunsetenv("XDG_DATA_HOME"); }
		else { qputenv("XDG_DATA_HOME", prevXdgData); }
	}

	void surgeXtLiveInstallAndPresetDiscovery()
	{
		QTemporaryDir tmp;
		QVERIFY(tmp.isValid());

		const QByteArray prevXdgData = qgetenv("XDG_DATA_HOME");
		const QString isolatedShare = tmp.path() + "/xdg_share";
		QVERIFY(QDir().mkpath(isolatedShare));
		qputenv("XDG_DATA_HOME", isolatedShare.toUtf8());

		const QString origWorkDir = ConfigManager::inst()->workingDir();
		ConfigManager::inst()->setWorkingDir(tmp.path() + "/workdir");

		ContentManager mgr(tmp.path() + "/openloops_live_surge");
		QVERIFY(mgr.loadCatalogFromFile(QStringLiteral(OPENLOOPS_CATALOG_PATH)));

		Engine::getClapManager()->clear();
		QSignalSpy okSpy(&mgr, &ContentManager::installFinished);
		QSignalSpy failSpy(&mgr, &ContentManager::installFailed);
		QVERIFY(mgr.installItem("clap.surge_xt"));
		QVERIFY2(okSpy.wait(180000), failSpy.isEmpty() ? "Timeout" : qPrintable(failSpy.first().at(1).toString()));
		QCOMPARE(failSpy.count(), 0);
		QVERIFY(mgr.isInstalled("clap.surge_xt"));

		const auto rec = mgr.installedRecords().value("clap.surge_xt");
		QVERIFY(rec.installedFiles.size() >= 2);

		std::string surgeId;
		for (const auto& [pid, info] : Engine::getClapManager()->plugins())
		{
			if (info.isInstrument()) { surgeId = pid; }
		}
		QVERIFY(!surgeId.empty());

		const auto presets = Engine::getClapManager()->discoverPresets(surgeId, true);
		qDebug() << "Surge XT discovered presets:" << presets.size();
		QVERIFY2(presets.size() > 100, qPrintable(QString("Expected >100 Surge XT presets, got %1").arg(presets.size())));

		{
			ClapControlBase ctrl(nullptr, QString::fromStdString(surgeId));
			QVERIFY(ctrl.isLoaded());
			auto* inst = ctrl.clapInstance();
			QVERIFY(inst != nullptr);
			QVERIFY(inst->supportsPresetLoad());

			gui::ClapPresetBar bar(&ctrl);
			bar.refreshPresets(false);
			QVERIFY(bar.selectPresetByIndex(0));
			if (bar.presets().size() > 10)
			{
				QVERIFY(bar.selectPresetByIndex(10));
			}

			inst->pushNoteOn(0, 60, 0.9);
			std::vector<SampleFrame> out(512, SampleFrame{0.0f, 0.0f});
			float peak = 0.0f;
			for (int blk = 0; blk < 8; ++blk)
			{
				inst->process(nullptr, out.data(), 512);
				for (const auto& f : out)
				{
					peak = std::max(peak, std::max(std::fabs(f[0]), std::fabs(f[1])));
				}
			}
			QVERIFY2(peak > 1e-4f, qPrintable(QString("Expected audible Surge XT signal, got peak=%1").arg(peak)));
		}

		QVERIFY(mgr.uninstallItem("clap.surge_xt"));
		QVERIFY(!mgr.isInstalled("clap.surge_xt"));

		ConfigManager::inst()->setWorkingDir(origWorkDir);
		if (prevXdgData.isEmpty()) { qunsetenv("XDG_DATA_HOME"); }
		else { qputenv("XDG_DATA_HOME", prevXdgData); }
	}
};

QTEST_MAIN(ContentManagerLiveE2ETest)
#include "ContentManagerLiveE2ETest.moc"
