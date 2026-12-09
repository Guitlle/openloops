/*
 * ContentManager.cpp - Manifest-driven SoundFont, CLAP plugin & sample pack installer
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

#include "ContentManager.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#include <QSet>
#include <QStandardPaths>
#include <QTemporaryDir>

#include "ClapManager.h"
#include "ConfigManager.h"
#include "Engine.h"

namespace lmms
{

ContentManager::ContentManager(const QString& baseDir, QObject* parent)
	: QObject(parent)
	, m_baseDir(baseDir.isEmpty() ? defaultBaseDir() : baseDir)
{
	QDir().mkpath(m_baseDir);
	loadInstalledRegistry();
}

QString ContentManager::defaultBaseDir()
{
	const QString home = QDir::homePath();
#if defined(_WIN32)
	const QByteArray localAppData = qgetenv("LOCALAPPDATA");
	if (!localAppData.isEmpty())
	{
		return QString::fromLocal8Bit(localAppData) + "/OpenLoops";
	}
	return home + "/AppData/Local/OpenLoops";
#elif defined(__APPLE__)
	return home + "/Library/Application Support/OpenLoops";
#else
	return home + "/.local/share/openloops";
#endif
}

QString ContentManager::currentPlatformKey()
{
#if defined(_WIN32)
	return QStringLiteral("windows_x64");
#elif defined(__APPLE__)
	return QStringLiteral("macos_universal");
#else
	return QStringLiteral("linux_x86_64");
#endif
}

QString ContentManager::soundfontDir() const { return m_baseDir + "/soundfonts"; }
QString ContentManager::clapDir() const { return m_baseDir + "/clap"; }
QString ContentManager::samplePackDir() const { return m_baseDir + "/samples"; }

QString ContentManager::targetDirForCategory(const QString& category) const
{
	if (category == "soundfont") { return soundfontDir(); }
	if (category == "clap_plugin") { return clapDir(); }
	if (category == "sample_pack") { return samplePackDir(); }
	return m_baseDir + "/other";
}

bool ContentManager::loadCatalogFromFile(const QString& jsonFilePath)
{
	QFile f(jsonFilePath);
	if (!f.open(QIODevice::ReadOnly))
	{
		emit catalogLoadFailed(QStringLiteral("Failed to open catalog: %1").arg(jsonFilePath));
		return false;
	}
	return loadCatalogFromJson(f.readAll());
}

bool ContentManager::loadCatalogFromJson(const QByteArray& jsonBytes)
{
	QJsonParseError err{};
	const QJsonDocument doc = QJsonDocument::fromJson(jsonBytes, &err);
	if (err.error != QJsonParseError::NoError || !doc.isObject())
	{
		emit catalogLoadFailed(QStringLiteral("Catalog JSON parse error: %1").arg(err.errorString()));
		return false;
	}

	const QJsonArray arr = doc.object().value("items").toArray();
	const QString platKey = currentPlatformKey();

	QVector<ContentItem> parsed;
	parsed.reserve(arr.size());

	for (const QJsonValue& v : arr)
	{
		if (!v.isObject()) { continue; }
		const QJsonObject obj = v.toObject();
		ContentItem item;
		item.id = obj.value("id").toString();
		item.name = obj.value("name").toString();
		item.category = obj.value("category").toString();
		item.version = obj.value("version").toString();
		item.license = obj.value("license").toString();
		item.description = obj.value("description").toString();
		item.homepage = obj.value("homepage").toString();
		item.sizeMb = obj.value("size_mb").toDouble(0.0);
		item.sha256 = obj.value("sha256").toString().trimmed().toLower();
		item.installFilename = obj.value("install_filename").toString();
		item.setAsDefault = obj.value("set_as_default").toBool(false);

		const QJsonObject urls = obj.value("platform_urls").toObject();
		if (urls.contains(platKey) && !urls.value(platKey).toString().isEmpty())
		{
			item.downloadUrl = urls.value(platKey).toString();
		}
		else if (urls.contains("any"))
		{
			item.downloadUrl = urls.value("any").toString();
		}

		if (!item.id.isEmpty() && !item.name.isEmpty())
		{
			parsed.append(std::move(item));
		}
	}

	m_items = std::move(parsed);
	emit catalogLoaded(m_items.size());
	return true;
}

void ContentManager::refreshCatalogFromUrl(const QUrl& url)
{
	QNetworkRequest req(url);
	req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
	QNetworkReply* reply = m_nam.get(req);
	connect(reply, &QNetworkReply::finished, this, [this, reply]() {
		reply->deleteLater();
		if (reply->error() != QNetworkReply::NoError)
		{
			emit catalogLoadFailed(reply->errorString());
			return;
		}
		loadCatalogFromJson(reply->readAll());
	});
}

const ContentItem* ContentManager::findItem(const QString& id) const
{
	for (const auto& item : m_items)
	{
		if (item.id == id) { return &item; }
	}
	return nullptr;
}

bool ContentManager::isInstalled(const QString& id) const
{
	auto it = m_installed.constFind(id);
	if (it == m_installed.constEnd()) { return false; }
	return QFileInfo::exists(it->installedPath);
}

QString ContentManager::installedPath(const QString& id) const
{
	auto it = m_installed.constFind(id);
	return it != m_installed.constEnd() ? it->installedPath : QString();
}

bool ContentManager::installItem(const QString& id)
{
	const ContentItem* found = findItem(id);
	if (!found)
	{
		emit installFailed(id, QStringLiteral("Catalog item not found: %1").arg(id));
		return false;
	}
	if (!found->hasDirectDownload())
	{
		emit installFailed(id, QStringLiteral("No direct download URL configured; visit homepage: %1").arg(found->homepage));
		return false;
	}

	const ContentItem item = *found;
	const QString targetDir = targetDirForCategory(item.category);
	if (!QDir().mkpath(targetDir))
	{
		emit installFailed(id, QStringLiteral("Failed to create install directory: %1").arg(targetDir));
		return false;
	}

	const QUrl url(item.downloadUrl);
	const QString filename = !item.installFilename.isEmpty()
		? item.installFilename
		: QFileInfo(url.path()).fileName();
	const QString destPath = targetDir + "/" + filename;
	const QString partPath = destPath + ".part";

	QNetworkRequest req(url);
	req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
	QNetworkReply* reply = m_nam.get(req);

	connect(reply, &QNetworkReply::downloadProgress, this,
		[this, id](qint64 received, qint64 total) {
			emit downloadProgress(id, received, total);
		});

	connect(reply, &QNetworkReply::finished, this,
		[this, reply, item, destPath, partPath]() {
			reply->deleteLater();
			if (reply->error() != QNetworkReply::NoError)
			{
				emit installFailed(item.id, reply->errorString());
				return;
			}

			QFile::remove(partPath);
			QFile outFile(partPath);
			if (!outFile.open(QIODevice::WriteOnly))
			{
				emit installFailed(item.id, QStringLiteral("Cannot write temporary file: %1").arg(partPath));
				return;
			}
			const QByteArray payload = reply->readAll();
			if (outFile.write(payload) != payload.size())
			{
				outFile.close();
				QFile::remove(partPath);
				emit installFailed(item.id, QStringLiteral("Incomplete write to disk"));
				return;
			}
			outFile.close();

			// Verify SHA-256 checksum if provided in manifest
			if (!item.sha256.isEmpty())
			{
				const QString actual = computeSha256Hex(partPath);
				if (actual != item.sha256)
				{
					QFile::remove(partPath);
					emit installFailed(item.id,
						QStringLiteral("SHA-256 checksum mismatch (expected %1, got %2)")
							.arg(item.sha256, actual));
					return;
				}
			}

			QFile::remove(destPath);
			if (!QFile::rename(partPath, destPath))
			{
				QFile::remove(partPath);
				emit installFailed(item.id, QStringLiteral("Failed to finalize file: %1").arg(destPath));
				return;
			}

			InstalledContentRecord rec;
			rec.id = item.id;
			rec.version = item.version;
			rec.category = item.category;
			rec.installedPath = destPath;
			rec.installedAt = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
			m_installed.insert(item.id, rec);
			saveInstalledRegistry();

			applyPostInstallHooks(item, destPath);
			emit installFinished(item.id, destPath);
		});

	return true;
}

bool ContentManager::uninstallItem(const QString& id)
{
	auto it = m_installed.find(id);
	if (it == m_installed.end()) { return false; }

	const QString path = it->installedPath;
	if (QFileInfo::exists(path))
	{
		QFile::remove(path);
	}
	m_installed.erase(it);
	saveInstalledRegistry();
	emit itemUninstalled(id);
	return true;
}

namespace
{

bool copyDirectoryRecursive(const QString& srcDirPath, const QString& dstDirPath)
{
	QDir srcDir(srcDirPath);
	if (!srcDir.exists()) { return false; }
	if (!QDir().mkpath(dstDirPath)) { return false; }

	const auto entries = srcDir.entryInfoList(
		QDir::NoDotAndDotDot | QDir::AllEntries | QDir::Hidden);
	for (const QFileInfo& info : entries)
	{
		const QString dstPath = dstDirPath + "/" + info.fileName();
		if (info.isDir() && !info.isSymLink())
		{
			if (!copyDirectoryRecursive(info.absoluteFilePath(), dstPath))
			{
				return false;
			}
		}
		else
		{
			QFile::remove(dstPath);
			if (!QFile::copy(info.absoluteFilePath(), dstPath))
			{
				return false;
			}
		}
	}
	return true;
}

bool runCommand(const QString& program, const QStringList& args, const QString& workDir = QString())
{
	if (QStandardPaths::findExecutable(program).isEmpty()) { return false; }
	QProcess proc;
	if (!workDir.isEmpty()) { proc.setWorkingDirectory(workDir); }
	proc.start(program, args);
	if (!proc.waitForFinished(120000))
	{
		proc.kill();
		return false;
	}
	return proc.exitStatus() == QProcess::NormalExit && proc.exitCode() == 0;
}

bool extractDebTo(const QString& debPath, const QString& stagingDir)
{
	// 1. Native dpkg-deb on Debian/Ubuntu/Mint/Pop/KDE Neon
	if (runCommand(QStringLiteral("dpkg-deb"), {QStringLiteral("-x"), debPath, stagingDir}))
	{
		return true;
	}

	// 2. Portable fallback for Arch/Fedora/openSUSE using `ar` (or `bsdtar`) + `tar`
	QTemporaryDir arDir;
	if (!arDir.isValid()) { return false; }

	bool unpackedAr = runCommand(QStringLiteral("ar"), {QStringLiteral("x"), debPath}, arDir.path());
	if (!unpackedAr)
	{
		unpackedAr = runCommand(QStringLiteral("bsdtar"), {QStringLiteral("-xf"), debPath, QStringLiteral("-C"), arDir.path()});
	}
	if (!unpackedAr) { return false; }

	QDir d(arDir.path());
	const QStringList dataArchives = d.entryList({QStringLiteral("data.tar*")}, QDir::Files);
	if (dataArchives.isEmpty()) { return false; }

	const QString dataArchive = d.absoluteFilePath(dataArchives.first());
	if (runCommand(QStringLiteral("tar"), {QStringLiteral("-xf"), dataArchive, QStringLiteral("-C"), stagingDir}))
	{
		return true;
	}
	return runCommand(QStringLiteral("bsdtar"), {QStringLiteral("-xf"), dataArchive, QStringLiteral("-C"), stagingDir});
}

} // namespace

ContentManager::ImportResult ContentManager::importLocalPackage(const QString& filePath)
{
	ImportResult res;
	const QFileInfo fi(filePath);
	if (!fi.exists())
	{
		res.error = QStringLiteral("File not found: %1").arg(filePath);
		return res;
	}

	const QString lower = fi.fileName().toLower();
	QDir().mkpath(clapDir());
	QDir().mkpath(soundfontDir());

	auto installClapEntry = [&](const QFileInfo& entry) {
		const QString dst = clapDir() + "/" + entry.fileName();
		if (entry.isDir())
		{
			QDir(dst).removeRecursively();
			if (copyDirectoryRecursive(entry.absoluteFilePath(), dst))
			{
				res.installedClapFiles.append(dst);
			}
		}
		else
		{
			QFile::remove(dst);
			if (QFile::copy(entry.absoluteFilePath(), dst))
			{
				QFile::setPermissions(dst, QFile::permissions(entry.absoluteFilePath())
					| QFileDevice::ReadOwner | QFileDevice::ExeOwner);
				res.installedClapFiles.append(dst);
			}
		}
	};

	auto installSoundfontEntry = [&](const QFileInfo& entry) {
		const QString dst = soundfontDir() + "/" + entry.fileName();
		QFile::remove(dst);
		if (QFile::copy(entry.absoluteFilePath(), dst))
		{
			res.installedSoundfonts.append(dst);
			if (auto* cfg = ConfigManager::inst(); cfg && cfg->sf2File().isEmpty())
			{
				cfg->setSF2File(dst);
			}
		}
	};

	// Direct single-file imports (.clap, .sf2, .sf3)
	if (lower.endsWith(QStringLiteral(".clap")))
	{
		installClapEntry(fi);
	}
	else if (lower.endsWith(QStringLiteral(".sf2")) || lower.endsWith(QStringLiteral(".sf3")))
	{
		installSoundfontEntry(fi);
	}
	else
	{
		// Archive / package extraction (.deb, .zip, .tar.*)
		QTemporaryDir staging;
		if (!staging.isValid())
		{
			res.error = QStringLiteral("Could not create temporary extraction directory");
			return res;
		}

		bool extracted = false;
		if (lower.endsWith(QStringLiteral(".deb")))
		{
			extracted = extractDebTo(fi.absoluteFilePath(), staging.path());
		}
		else if (lower.endsWith(QStringLiteral(".zip")))
		{
			extracted = runCommand(QStringLiteral("unzip"), {QStringLiteral("-o"), QStringLiteral("-q"), fi.absoluteFilePath(), QStringLiteral("-d"), staging.path()})
				|| runCommand(QStringLiteral("bsdtar"), {QStringLiteral("-xf"), fi.absoluteFilePath(), QStringLiteral("-C"), staging.path()});
		}
		else if (lower.endsWith(QStringLiteral(".tar.gz")) || lower.endsWith(QStringLiteral(".tgz"))
			|| lower.endsWith(QStringLiteral(".tar.xz")) || lower.endsWith(QStringLiteral(".tar.zst"))
			|| lower.endsWith(QStringLiteral(".tar.bz2")) || lower.endsWith(QStringLiteral(".tar")))
		{
			extracted = runCommand(QStringLiteral("tar"), {QStringLiteral("-xf"), fi.absoluteFilePath(), QStringLiteral("-C"), staging.path()})
				|| runCommand(QStringLiteral("bsdtar"), {QStringLiteral("-xf"), fi.absoluteFilePath(), QStringLiteral("-C"), staging.path()});
		}
		else
		{
			res.error = QStringLiteral("Unsupported package format: %1 (expected .deb, .zip, .tar.*, .clap, .sf2, or .sf3)").arg(fi.fileName());
			return res;
		}

		if (!extracted)
		{
			res.error = QStringLiteral("Failed to extract package: %1 (ensure dpkg-deb/ar/tar/unzip is installed)").arg(fi.fileName());
			return res;
		}

		// Recursively collect any *.clap, *.sf2, *.sf3 inside the extracted tree
		QDirIterator it(staging.path(), QDir::AllEntries | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
		while (it.hasNext())
		{
			it.next();
			const QFileInfo entry = it.fileInfo();
			const QString nameLower = entry.fileName().toLower();
			if (nameLower.endsWith(QStringLiteral(".clap")))
			{
				installClapEntry(entry);
			}
			else if (entry.isFile() && (nameLower.endsWith(QStringLiteral(".sf2")) || nameLower.endsWith(QStringLiteral(".sf3"))))
			{
				installSoundfontEntry(entry);
			}
		}

		// Copy companion plugin factory data (e.g. usr/share/surge-xt, usr/share/odin2) into ~/.local/share/
		const QDir usrShare(staging.path() + QStringLiteral("/usr/share"));
		if (usrShare.exists())
		{
			const QString localShareRoot = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
			static const QSet<QString> skipDirs = {
				QStringLiteral("doc"), QStringLiteral("man"), QStringLiteral("applications"),
				QStringLiteral("icons"), QStringLiteral("pixmaps"), QStringLiteral("metainfo"),
				QStringLiteral("lintian"), QStringLiteral("mime")
			};
			const auto subDirs = usrShare.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot);
			for (const QFileInfo& sub : subDirs)
			{
				if (skipDirs.contains(sub.fileName().toLower())) { continue; }
				if (!localShareRoot.isEmpty())
				{
					const QString dstData = localShareRoot + "/" + sub.fileName();
					if (copyDirectoryRecursive(sub.absoluteFilePath(), dstData))
					{
						res.installedDataDirs.append(dstData);
					}
				}
			}
		}
	}

	if (res.installedClapFiles.isEmpty() && res.installedSoundfonts.isEmpty())
	{
		res.error = QStringLiteral("No .clap plugins or .sf2/.sf3 SoundFonts were found inside %1").arg(fi.fileName());
		return res;
	}

	// Rescan CLAP manager immediately so newly imported plugins appear right away
	if (!res.installedClapFiles.isEmpty())
	{
		if (auto* clapMgr = Engine::getClapManager())
		{
			clapMgr->addSearchPath(clapDir());
			for (const QString& clapFile : res.installedClapFiles)
			{
				clapMgr->scanPluginFile(clapFile);
			}
		}
	}

	res.ok = true;
	return res;
}

void ContentManager::applyPostInstallHooks(const ContentItem& item, const QString& destPath)
{
	if (item.category == "soundfont")
	{
		auto* cfg = ConfigManager::inst();
		if (cfg && (item.setAsDefault || cfg->sf2File().isEmpty()))
		{
			cfg->setSF2File(destPath);
		}
	}
	else if (item.category == "clap_plugin")
	{
		if (auto* clapMgr = Engine::getClapManager())
		{
			clapMgr->addSearchPath(clapDir());
			clapMgr->scanPluginFile(destPath);
		}
	}
}

QString ContentManager::computeSha256Hex(const QString& filePath)
{
	QFile f(filePath);
	if (!f.open(QIODevice::ReadOnly)) { return QString(); }
	QCryptographicHash hash(QCryptographicHash::Sha256);
	hash.addData(&f);
	return QString::fromLatin1(hash.result().toHex()).toLower();
}

void ContentManager::loadInstalledRegistry()
{
	m_installed.clear();
	QFile f(m_baseDir + "/installed.json");
	if (!f.open(QIODevice::ReadOnly)) { return; }

	const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
	if (!doc.isObject()) { return; }

	const QJsonObject root = doc.object();
	for (auto it = root.begin(); it != root.end(); ++it)
	{
		const QJsonObject obj = it.value().toObject();
		InstalledContentRecord rec;
		rec.id = it.key();
		rec.version = obj.value("version").toString();
		rec.category = obj.value("category").toString();
		rec.installedPath = obj.value("installed_path").toString();
		rec.installedAt = obj.value("installed_at").toString();
		m_installed.insert(rec.id, rec);
	}
}

void ContentManager::saveInstalledRegistry() const
{
	QJsonObject root;
	for (auto it = m_installed.constBegin(); it != m_installed.constEnd(); ++it)
	{
		QJsonObject obj;
		obj["version"] = it->version;
		obj["category"] = it->category;
		obj["installed_path"] = it->installedPath;
		obj["installed_at"] = it->installedAt;
		root[it.key()] = obj;
	}

	QDir().mkpath(m_baseDir);
	QFile f(m_baseDir + "/installed.json");
	if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
	{
		f.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
	}
}

} // namespace lmms
