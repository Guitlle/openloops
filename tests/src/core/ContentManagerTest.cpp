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
#include "Vst3Manager.h"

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

	void starterCatalogHasVst3Items()
	{
		QTemporaryDir tmp;
		QVERIFY(tmp.isValid());
		ContentManager mgr(tmp.path());
		QVERIFY(mgr.loadCatalogFromFile(QStringLiteral(OPENLOOPS_CATALOG_PATH)));

		const QStringList ids = {
			"vst3.chow_tape_model", "vst3.byod", "vst3.aida_x", "vst3.geonkick", "vst3.vaporizer2",
			"vst3.sfizz", "vst3.cardinal", "vst3.dpf_plugins", "vst3.lsp_plugins", "vst3.zl_equalizer"
		};
		for (const QString& id : ids)
		{
			const ContentItem* item = mgr.findItem(id);
			QVERIFY2(item != nullptr, qPrintable(id));
			QCOMPARE(item->category, QString("vst3_plugin"));
			QVERIFY(!item->homepage.isEmpty());
#if !defined(_WIN32) && !defined(__APPLE__)
			// Homepage-only items (no prebuilt Linux binary) must not advertise a hash
			if (item->hasDirectDownload()) { QCOMPARE(item->sha256.size(), 64); }
#endif
		}
		QCOMPARE(mgr.targetDirForCategory("vst3_plugin"), mgr.vst3Dir());
		QCOMPARE(ContentManager::importKindsForCategory("vst3_plugin"), unsigned(ContentManager::ImportVst3));
	}

	void installVst3ArchiveAndUninstall()
	{
		QTemporaryDir tmp;
		QVERIFY(tmp.isValid());

		const QString srcBundle = QCoreApplication::applicationDirPath() + "/vst3_test_plugins/openloops_test_vst3.vst3";
		const QString srcClap = QCoreApplication::applicationDirPath() + "/clap_test_plugins/openloops_test_clap.clap";
		QVERIFY(QFileInfo(srcBundle).isDir());
		QVERIFY(QFileInfo::exists(srcClap));

		// Archive layout like DPF/AIDA-X releases: a Linux VST3 bundle + a CLAP sibling,
		// plus a Windows-only bundle that must be ignored
		const QString pkgRoot = tmp.path() + "/archive_root/TestSuite-1.0";
		QVERIFY(QDir().mkpath(pkgRoot));
		QCOMPARE(QProcess::execute("cp", {"-a", srcBundle, pkgRoot + "/TestVst3Synth.vst3"}), 0);
		QVERIFY(QFile::copy(srcClap, pkgRoot + "/TestVst3Synth.clap"));
		QVERIFY(QDir().mkpath(pkgRoot + "/WinOnly.vst3/Contents/x86_64-win"));
		{
			QFile f(pkgRoot + "/WinOnly.vst3/Contents/x86_64-win/WinOnly.vst3");
			QVERIFY(f.open(QIODevice::WriteOnly));
			f.write("MZ-not-a-linux-binary");
		}

		const QString tgzPath = tmp.path() + "/vst3-suite-1.0.tar.gz";
		QCOMPARE(QProcess::execute("tar", {"-czf", tgzPath, "-C", tmp.path() + "/archive_root", "."}), 0);
		const QString tgzSha = sha256File(tgzPath);

		const QString platKey = ContentManager::currentPlatformKey();
		QJsonArray items;
		items.append(QJsonObject{
			{"id", "test.vst3_suite"},
			{"name", "Test VST3 Suite"},
			{"category", "vst3_plugin"},
			{"version", "1.0.0"},
			{"license", "MIT"},
			{"install_filename", "TestVst3Synth.vst3"},
			{"platform_urls", QJsonObject{{platKey, QUrl::fromLocalFile(tgzPath).toString()}}},
			{"platform_sha256", QJsonObject{{platKey, tgzSha}}}
		});

		auto* vst3Mgr = Engine::getVst3Manager();
		QVERIFY(vst3Mgr != nullptr);
		vst3Mgr->setCacheFilePath(tmp.path() + "/vst3_cache.json");
		vst3Mgr->setScannerExecutable(QCoreApplication::applicationDirPath() + "/../openloops-vst3-scanner");

		const QString installRoot = tmp.path() + "/openloops_vst3_install";
		ContentManager mgr(installRoot);
		QVERIFY(mgr.loadCatalogFromJson(QJsonDocument(QJsonObject{{"items", items}}).toJson()));

		Engine::getClapManager()->clear();
		QSignalSpy okSpy(&mgr, &ContentManager::installFinished);
		QSignalSpy failSpy(&mgr, &ContentManager::installFailed);
		QVERIFY(mgr.installItem("test.vst3_suite"));
		QVERIFY(okSpy.wait(15000));
		QCOMPARE(failSpy.count(), 0);
		QVERIFY(mgr.isInstalled("test.vst3_suite"));

		const QString installedBundle = mgr.vst3Dir() + "/TestVst3Synth.vst3";
		QVERIFY(QFileInfo(installedBundle).isDir());
		QVERIFY(QFileInfo(installedBundle + "/Contents/x86_64-linux/openloops_test_vst3.so").isExecutable());
		// Category filter: the CLAP sibling and the Windows-only bundle are not installed
		QVERIFY(!QFileInfo::exists(mgr.clapDir() + "/TestVst3Synth.clap"));
		QVERIFY(!QFileInfo::exists(mgr.vst3Dir() + "/WinOnly.vst3"));
		QCOMPARE(mgr.installedPath("test.vst3_suite"), installedBundle);

		// Plugin was scanned immediately into the VST3 manager
		QVERIFY(vst3Mgr->getPluginInfo("A1B2C3D4E5F647899012345678900001") != nullptr);

		// Direct .vst3 bundle-folder import (manual import path)
		{
			ContentManager importMgr(tmp.path() + "/openloops_vst3_direct");
			const auto res = importMgr.importLocalPackage(srcBundle);
			QVERIFY2(res.ok, qPrintable(res.error));
			QCOMPARE(res.installedVst3Bundles.size(), 1);
			const auto bad = importMgr.importLocalPackage(pkgRoot + "/WinOnly.vst3");
			QVERIFY(!bad.ok);
		}

		ContentManager mgrReloaded(installRoot);
		QVERIFY(mgrReloaded.isInstalled("test.vst3_suite"));
		QVERIFY(mgrReloaded.uninstallItem("test.vst3_suite"));
		QVERIFY(!QFileInfo::exists(installedBundle));
		vst3Mgr->addSearchPath(mgr.vst3Dir());
		vst3Mgr->scanPlugins();
		// Remaining discovery may still find the plugin elsewhere (e.g. ~/.vst3), but never in the removed dir
		if (const auto* info = vst3Mgr->getPluginInfo("A1B2C3D4E5F647899012345678900001"))
		{
			QVERIFY(!QString::fromStdString(info->bundlePath).startsWith(mgr.vst3Dir()));
		}
	}

	//! Opt-in smoke test against real downloaded release archives (.deb/.zip/.tar.xz/.7z).
	//! Set OPENLOOPS_VST3_SMOKE_DIR to a folder containing catalog downloads to run it.
	void importRealVst3ReleaseArchives()
	{
		const QString smokeDir = qEnvironmentVariable("OPENLOOPS_VST3_SMOKE_DIR");
		if (smokeDir.isEmpty()) { QSKIP("OPENLOOPS_VST3_SMOKE_DIR not set"); }

		QTemporaryDir tmp;
		QVERIFY(tmp.isValid());
		auto* vst3Mgr = Engine::getVst3Manager();
		QVERIFY(vst3Mgr != nullptr);
		vst3Mgr->setCacheFilePath(tmp.path() + "/vst3_cache.json");
		vst3Mgr->setScannerExecutable(QCoreApplication::applicationDirPath() + "/../openloops-vst3-scanner");

		ContentManager mgr(tmp.path() + "/smoke_install");
		const QFileInfoList archives = QDir(smokeDir).entryInfoList(QDir::Files, QDir::Name);
		QVERIFY(!archives.isEmpty());
		for (const QFileInfo& fi : archives)
		{
			const auto res = mgr.importLocalPackage(fi.absoluteFilePath(), ContentManager::ImportVst3);
			QVERIFY2(res.ok, qPrintable(fi.fileName() + ": " + res.error));
			QVERIFY2(!res.installedVst3Bundles.isEmpty(), qPrintable(fi.fileName()));
			qInfo().noquote() << fi.fileName() << "->" << res.installedVst3Bundles.join(", ");
		}

		size_t discovered = 0;
		for (const auto& [id, info] : vst3Mgr->plugins())
		{
			if (QString::fromStdString(info.bundlePath).startsWith(mgr.vst3Dir())) { ++discovered; }
		}
		qInfo() << "Discovered VST3 classes from smoke archives:" << discovered;
		QVERIFY(discovered >= static_cast<size_t>(archives.size()));
	}

	void starterCatalogHasSfzPacksAndZipImportUninstall()
	{
		QTemporaryDir tmp;
		QVERIFY(tmp.isValid());

		// 1. Starter catalog lists all 5 curated open-licensed SFZ packs with 64-char SHA-256
		ContentManager catalogMgr(tmp.path() + "/cat_check");
		QVERIFY(catalogMgr.loadCatalogFromFile(QStringLiteral(OPENLOOPS_CATALOG_PATH)));
		const QStringList sfzIds = {
			"sfz.avl_drumkits", "sfz.virtuosity_drums", "sfz.avl_percussions",
			"sfz.salamander_grand_piano", "sfz.jrhodes3c"
		};
		for (const QString& id : sfzIds)
		{
			const ContentItem* item = catalogMgr.findItem(id);
			QVERIFY2(item != nullptr, qPrintable(id));
			QCOMPARE(item->category, QString("sfz_pack"));
			QVERIFY(item->hasDirectDownload());
			QCOMPARE(item->sha256.size(), 64);
		}
		QCOMPARE(catalogMgr.targetDirForCategory("sfz_pack"), catalogMgr.sfzDir());
		QCOMPARE(ContentManager::importKindsForCategory("sfz_pack"), unsigned(ContentManager::ImportSfzPacks));

		// 2. Archive containing nested GitHub-style wrapper directory + .sfz + mappings/ + Samples/
		const QString stageSrc = tmp.path() + "/zip_stage/RepoName-abc123";
		QVERIFY(QDir().mkpath(stageSrc + "/Samples"));
		QVERIFY(QDir().mkpath(stageSrc + "/Mappings"));
		{
			QFile f1(stageSrc + "/Studio_Kit.sfz");
			QVERIFY(f1.open(QIODevice::WriteOnly));
			f1.write("<region> key=36 sample=Samples/kick.wav\n");
			QFile f2(stageSrc + "/Mappings/kick_map.sfz");
			QVERIFY(f2.open(QIODevice::WriteOnly));
			f2.write("// include-only mapping file\n");
			QFile f3(stageSrc + "/Samples/kick.wav");
			QVERIFY(f3.open(QIODevice::WriteOnly));
			f3.write("RIFF_DUMMY_SAMPLE");
		}
		const QString zipPath = tmp.path() + "/demo-kit.zip";
		QCOMPARE(QProcess::execute("python3", {"-c",
			QStringLiteral("import shutil; shutil.make_archive('%1', 'zip', '%2')")
				.arg(tmp.path() + "/demo-kit", tmp.path() + "/zip_stage")}), 0);
		QVERIFY(QFileInfo::exists(zipPath));
		const QString zipSha = sha256File(zipPath);

		QJsonArray items;
		items.append(QJsonObject{
			{"id", "test.sfz_kit"},
			{"name", "Demo Acoustic Kit"},
			{"category", "sfz_pack"},
			{"version", "1.0.0"},
			{"license", "CC0"},
			{"install_filename", "Demo_Acoustic_Kit"},
			{"platform_urls", QJsonObject{{"any", QUrl::fromLocalFile(zipPath).toString()}}},
			{"sha256", zipSha}
		});

		const QString installRoot = tmp.path() + "/openloops_sfz_install";
		ContentManager mgr(installRoot);
		QVERIFY(mgr.loadCatalogFromJson(QJsonDocument(QJsonObject{{"items", items}}).toJson()));

		QSignalSpy okSpy(&mgr, &ContentManager::installFinished);
		QSignalSpy failSpy(&mgr, &ContentManager::installFailed);
		QVERIFY(mgr.installItem("test.sfz_kit"));
		QVERIFY(okSpy.wait(10000));
		QCOMPARE(failSpy.count(), 0);
		QVERIFY(mgr.isInstalled("test.sfz_kit"));

		const QString packDir = mgr.sfzDir() + "/Demo_Acoustic_Kit";
		QVERIFY(QFileInfo(packDir + "/Studio_Kit.sfz").isFile());
		QVERIFY(QFileInfo(packDir + "/Samples/kick.wav").isFile());

		// Discovery finds top-level Studio_Kit.sfz and ignores Mappings/kick_map.sfz
		const QStringList discovered = ContentManager::discoverInstalledSfzFiles(installRoot);
		QCOMPARE(discovered.size(), 1);
		QCOMPARE(discovered.first(), QFileInfo(packDir + "/Studio_Kit.sfz").absoluteFilePath());

		// Uninstall recursively removes entire SFZ pack folder
		ContentManager reloaded(installRoot);
		QVERIFY(reloaded.isInstalled("test.sfz_kit"));
		QVERIFY(reloaded.uninstallItem("test.sfz_kit"));
		QVERIFY(!reloaded.isInstalled("test.sfz_kit"));
		QVERIFY(!QFileInfo::exists(packDir));
	}
};

QTEST_MAIN(ContentManagerTest)
#include "ContentManagerTest.moc"
