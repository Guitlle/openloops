/*
 * ContentManagerTest.cpp - End-to-end tests for OpenLoops Content & Plugin Manager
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
#include <QCryptographicHash>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QUrl>
#include <QtTest>

#include "ClapManager.h"
#include "ConfigManager.h"
#include "ContentManager.h"
#include "Engine.h"

using namespace lmms;

namespace
{

QString sha256File(const QString& path)
{
	QFile f(path);
	if (!f.open(QIODevice::ReadOnly)) { return {}; }
	QCryptographicHash h(QCryptographicHash::Sha256);
	h.addData(&f);
	return QString::fromLatin1(h.result().toHex()).toLower();
}

} // namespace

class ContentManagerTest : public QObject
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

	void loadStarterCatalogFile()
	{
		QTemporaryDir tmp;
		QVERIFY(tmp.isValid());

		ContentManager mgr(tmp.path());
		QVERIFY(mgr.loadCatalogFromFile(QStringLiteral(OPENLOOPS_CATALOG_PATH)));
		QVERIFY(mgr.items().size() >= 6);

		const ContentItem* sf = mgr.findItem("soundfont.musescore_general_sf3");
		QVERIFY(sf != nullptr);
		QCOMPARE(sf->category, QString("soundfont"));
		QCOMPARE(sf->license, QString("MIT"));
		QVERIFY(sf->setAsDefault);

		const ContentItem* surge = mgr.findItem("clap.surge_xt");
		QVERIFY(surge != nullptr);
		QCOMPARE(surge->category, QString("clap_plugin"));
		QCOMPARE(surge->license, QString("GPL-3.0"));
#if !defined(_WIN32) && !defined(__APPLE__)
		QVERIFY(surge->hasDirectDownload());
		QCOMPARE(surge->sha256.size(), 64);
		QVERIFY(mgr.findItem("clap.ob_xf") && mgr.findItem("clap.ob_xf")->hasDirectDownload());
		QVERIFY(mgr.findItem("clap.dexed") && mgr.findItem("clap.dexed")->hasDirectDownload());
		QVERIFY(mgr.findItem("clap.dragonfly_reverb") && mgr.findItem("clap.dragonfly_reverb")->hasDirectDownload());
#endif
	}

	void installSoundFontClapVerifySha256AndUninstall()
	{
		QTemporaryDir tmp;
		QVERIFY(tmp.isValid());

		// 1. Prepare a local fake SF3 file to test SoundFont install + default auto-config
		const QString srcSfPath = tmp.path() + "/src_demo.sf3";
		{
			QFile sf(srcSfPath);
			QVERIFY(sf.open(QIODevice::WriteOnly));
			sf.write("RIFF_FAKE_SF3_SOUNDFONT_DATA_FOR_OPENLOOPS_TEST");
		}
		const QString sfSha = sha256File(srcSfPath);
		QCOMPARE(sfSha.size(), 64);

		// 2. Use our real compiled .clap test binary!
		const QString srcClapPath = QCoreApplication::applicationDirPath() + "/clap_test_plugins/openloops_test_clap.clap";
		QVERIFY(QFileInfo::exists(srcClapPath));
		const QString clapSha = sha256File(srcClapPath);
		QCOMPARE(clapSha.size(), 64);

		// Build test catalog JSON with 3 entries (valid SF3, valid real CLAP, tampered SHA-256)
		QJsonArray items;
		items.append(QJsonObject{
			{"id", "test.sf3"},
			{"name", "Test General SF3"},
			{"category", "soundfont"},
			{"version", "1.0.0"},
			{"license", "MIT"},
			{"install_filename", "Test_General.sf3"},
			{"set_as_default", true},
			{"platform_urls", QJsonObject{{"any", QUrl::fromLocalFile(srcSfPath).toString()}}},
			{"sha256", sfSha}
		});
		items.append(QJsonObject{
			{"id", "test.clap"},
			{"name", "Test CLAP Synth"},
			{"category", "clap_plugin"},
			{"version", "1.0.0"},
			{"license", "MIT"},
			{"install_filename", "installed_test.clap"},
			{"platform_urls", QJsonObject{{"any", QUrl::fromLocalFile(srcClapPath).toString()}}},
			{"sha256", clapSha}
		});
		items.append(QJsonObject{
			{"id", "test.tampered"},
			{"name", "Tampered File"},
			{"category", "sample_pack"},
			{"version", "1.0.0"},
			{"license", "CC0"},
			{"install_filename", "bad.bin"},
			{"platform_urls", QJsonObject{{"any", QUrl::fromLocalFile(srcSfPath).toString()}}},
			{"sha256", "0000000000000000000000000000000000000000000000000000000000000000"}
		});

		const QByteArray catalogJson = QJsonDocument(QJsonObject{{"items", items}}).toJson();

		const QString installRoot = tmp.path() + "/openloops_data";
		ContentManager mgr(installRoot);
		QVERIFY(mgr.loadCatalogFromJson(catalogJson));

		// Test 1: Install SoundFont -> file exists, installed.json persisted, ConfigManager default updated
		{
			QSignalSpy okSpy(&mgr, &ContentManager::installFinished);
			QSignalSpy failSpy(&mgr, &ContentManager::installFailed);
			QVERIFY(mgr.installItem("test.sf3"));
			QVERIFY(okSpy.wait(5000));
			QCOMPARE(failSpy.count(), 0);
			QVERIFY(mgr.isInstalled("test.sf3"));
			const QString dest = mgr.installedPath("test.sf3");
			QVERIFY(QFileInfo::exists(dest));
			QCOMPARE(ConfigManager::inst()->sf2File(), dest);
		}

		// Test 2: Install real CLAP binary -> ClapManager auto-scans it and can instantiate synth immediately
		{
			Engine::getClapManager()->clear();
			QSignalSpy okSpy(&mgr, &ContentManager::installFinished);
			QSignalSpy failSpy(&mgr, &ContentManager::installFailed);
			QVERIFY(mgr.installItem("test.clap"));
			QVERIFY(okSpy.wait(5000));
			QCOMPARE(failSpy.count(), 0);
			QVERIFY(mgr.isInstalled("test.clap"));

			const auto* synthInfo = Engine::getClapManager()->getPluginInfo("org.openloops.test.sine_synth");
			QVERIFY(synthInfo != nullptr);
			auto inst = Engine::getClapManager()->createInstance("org.openloops.test.sine_synth");
			QVERIFY(inst != nullptr && inst->isValid());
		}

		// Test 3: Tampered checksum is rejected cleanly without leaving partial files
		{
			QSignalSpy failSpy(&mgr, &ContentManager::installFailed);
			QVERIFY(mgr.installItem("test.tampered"));
			QVERIFY(failSpy.wait(5000));
			QVERIFY(!mgr.isInstalled("test.tampered"));
			QVERIFY(!QFileInfo::exists(mgr.samplePackDir() + "/bad.bin"));
			QVERIFY(!QFileInfo::exists(mgr.samplePackDir() + "/bad.bin.part"));
		}

		// Test 4: Registry persists across new ContentManager instances & uninstall removes file
		{
			ContentManager mgrReloaded(installRoot);
			QVERIFY(mgrReloaded.isInstalled("test.sf3"));
			QVERIFY(mgrReloaded.isInstalled("test.clap"));

			const QString sfInstalled = mgrReloaded.installedPath("test.sf3");
			QVERIFY(mgrReloaded.uninstallItem("test.sf3"));
			QVERIFY(!mgrReloaded.isInstalled("test.sf3"));
			QVERIFY(!QFileInfo::exists(sfInstalled));
		}
	}

	void importLocalDebPackage()
	{
		QTemporaryDir tmp;
		QVERIFY(tmp.isValid());

		// Build a minimal spec-valid .deb archive (ar: debian-binary + control.tar.gz + data.tar.gz)
		// containing our real test CLAP plugin under usr/lib/clap/
		const QString srcClap = QCoreApplication::applicationDirPath() + "/clap_test_plugins/openloops_test_clap.clap";
		QVERIFY(QFileInfo::exists(srcClap));

		const QString pkgRoot = tmp.path() + "/pkgroot";
		QVERIFY(QDir().mkpath(pkgRoot + "/usr/lib/clap"));
		QVERIFY(QFile::copy(srcClap, pkgRoot + "/usr/lib/clap/deb_imported.clap"));

		const QString debWork = tmp.path() + "/debwork";
		QVERIFY(QDir().mkpath(debWork));
		{
			QFile f(debWork + "/debian-binary");
			QVERIFY(f.open(QIODevice::WriteOnly));
			f.write("2.0\n");
		}
		QCOMPARE(QProcess::execute("tar", {"-czf", debWork + "/data.tar.gz", "-C", pkgRoot, "."}), 0);
		const QString debPath = tmp.path() + "/sample-synth.deb";
		QCOMPARE(QProcess::execute("ar", {"rcs", debPath, debWork + "/debian-binary", debWork + "/data.tar.gz"}), 0);
		QVERIFY(QFileInfo::exists(debPath));

		Engine::getClapManager()->clear();
		ContentManager mgr(tmp.path() + "/openloops_import");
		const auto res = mgr.importLocalPackage(debPath);
		QVERIFY2(res.ok, qPrintable(res.error));
		QCOMPARE(res.installedClapFiles.size(), 1);
		QVERIFY(QFileInfo::exists(res.installedClapFiles.first()));
		QVERIFY(Engine::getClapManager()->getPluginInfo("org.openloops.test.sine_synth") != nullptr);
	}

	void installArchiveViaDirectDownloadAndUninstall()
	{
		QTemporaryDir tmp;
		QVERIFY(tmp.isValid());

		// Pack two CLAP plugins inside a .tar.gz archive (like Dragonfly Reverb / Surge XT)
		const QString srcClap = QCoreApplication::applicationDirPath() + "/clap_test_plugins/openloops_test_clap.clap";
		QVERIFY(QFileInfo::exists(srcClap));

		const QString pkgRoot = tmp.path() + "/archive_root";
		QVERIFY(QDir().mkpath(pkgRoot + "/suite"));
		QVERIFY(QFile::copy(srcClap, pkgRoot + "/suite/SuiteSynthA.clap"));
		QVERIFY(QFile::copy(srcClap, pkgRoot + "/suite/SuiteSynthB.clap"));

		const QString tgzPath = tmp.path() + "/clap-suite-1.0.tar.gz";
		QCOMPARE(QProcess::execute("tar", {"-czf", tgzPath, "-C", pkgRoot, "."}), 0);
		QVERIFY(QFileInfo::exists(tgzPath));
		const QString tgzSha = sha256File(tgzPath);
		QCOMPARE(tgzSha.size(), 64);

		const QString platKey = ContentManager::currentPlatformKey();
		QJsonArray items;
		items.append(QJsonObject{
			{"id", "test.clap_suite"},
			{"name", "Test CLAP Suite"},
			{"category", "clap_plugin"},
			{"version", "1.0.0"},
			{"license", "GPL-3.0"},
			{"install_filename", "SuiteSynthA.clap"},
			{"platform_urls", QJsonObject{{platKey, QUrl::fromLocalFile(tgzPath).toString()}}},
			{"platform_sha256", QJsonObject{{platKey, tgzSha}}}
		});

		const QString installRoot = tmp.path() + "/openloops_archive_install";
		ContentManager mgr(installRoot);
		QVERIFY(mgr.loadCatalogFromJson(QJsonDocument(QJsonObject{{"items", items}}).toJson()));
		const ContentItem* suite = mgr.findItem("test.clap_suite");
		QVERIFY(suite != nullptr);
		QCOMPARE(suite->sha256, tgzSha);

		Engine::getClapManager()->clear();
		QSignalSpy okSpy(&mgr, &ContentManager::installFinished);
		QSignalSpy failSpy(&mgr, &ContentManager::installFailed);
		QVERIFY(mgr.installItem("test.clap_suite"));
		QVERIFY(okSpy.wait(5000));
		QCOMPARE(failSpy.count(), 0);
		QVERIFY(mgr.isInstalled("test.clap_suite"));

		const QString clapA = mgr.clapDir() + "/SuiteSynthA.clap";
		const QString clapB = mgr.clapDir() + "/SuiteSynthB.clap";
		QVERIFY(QFileInfo::exists(clapA));
		QVERIFY(QFileInfo::exists(clapB));
		QVERIFY(Engine::getClapManager()->getPluginInfo("org.openloops.test.sine_synth") != nullptr);

		// Reload registry from disk and verify multi-file uninstall removes both CLAP binaries
		ContentManager mgrReloaded(installRoot);
		QVERIFY(mgrReloaded.isInstalled("test.clap_suite"));
		QCOMPARE(mgrReloaded.installedRecords().value("test.clap_suite").installedFiles.size(), 2);
		QVERIFY(mgrReloaded.uninstallItem("test.clap_suite"));
		QVERIFY(!mgrReloaded.isInstalled("test.clap_suite"));
		QVERIFY(!QFileInfo::exists(clapA));
		QVERIFY(!QFileInfo::exists(clapB));
	}
};

QTEST_MAIN(ContentManagerTest)
#include "ContentManagerTest.moc"
