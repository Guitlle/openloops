/*
 * ContentManager.cpp - Manifest-driven SoundFont, CLAP/VST3 plugin & sample pack installer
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

#include <algorithm>
#include <memory>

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
#include <QSslCertificate>
#include <QSslConfiguration>
#include <QStandardPaths>
#include <QTemporaryDir>

#include "ClapManager.h"
#include "ConfigManager.h"
#include "Engine.h"
#include "Vst3Manager.h"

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
QString ContentManager::vst3Dir() const { return m_baseDir + "/vst3"; }
QString ContentManager::samplePackDir() const { return m_baseDir + "/samples"; }
QString ContentManager::sfzDir() const { return m_baseDir + "/samples/sfz"; }

QString ContentManager::targetDirForCategory(const QString& category) const
{
	if (category == "soundfont") { return soundfontDir(); }
	if (category == "clap_plugin") { return clapDir(); }
	if (category == "vst3_plugin") { return vst3Dir(); }
	if (category == "sample_pack") { return samplePackDir(); }
	if (category == "sfz_pack") { return sfzDir(); }
	return m_baseDir + "/other";
}

QStringList ContentManager::discoverInstalledSfzFiles(const QString& baseDir)
{
	const QString root = (baseDir.isEmpty() ? defaultBaseDir() : baseDir) + QStringLiteral("/samples/sfz");
	QDir rootDir(root);
	if (!rootDir.exists()) { return {}; }

	static const QSet<QString> skipDirs = {
		QStringLiteral("mappings"),
		QStringLiteral("keymaps"),
		QStringLiteral("data"),
		QStringLiteral("include"),
		QStringLiteral("__macosx"),
		QStringLiteral(".git")
	};

	QStringList result;
	QDirIterator it(root, QStringList{QStringLiteral("*.sfz")}, QDir::Files, QDirIterator::Subdirectories);
	while (it.hasNext())
	{
		const QString absPath = QFileInfo(it.next()).absoluteFilePath();
		const QString rel = rootDir.relativeFilePath(absPath);
		const QStringList parts = rel.split(QLatin1Char('/'), Qt::SkipEmptyParts);
		bool skip = false;
		// Skip internal include/sub-mapping folders inside SFZ packs
		for (int i = 0; i + 1 < parts.size(); ++i)
		{
			if (skipDirs.contains(parts[i].toLower()))
			{
				skip = true;
				break;
			}
		}
		if (!skip) { result.append(absPath); }
	}
	std::sort(result.begin(), result.end(), [](const QString& a, const QString& b) {
		return a.compare(b, Qt::CaseInsensitive) < 0;
	});
	return result;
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
		QString chosenUrlKey;
		if (urls.contains(platKey) && !urls.value(platKey).toString().isEmpty())
		{
			item.downloadUrl = urls.value(platKey).toString();
			chosenUrlKey = platKey;
		}
		else if (urls.contains("any"))
		{
			item.downloadUrl = urls.value("any").toString();
			chosenUrlKey = QStringLiteral("any");
		}

		// Optional per-platform SHA-256 overrides top-level sha256 when matching the selected platform URL
		const QJsonObject hashes = obj.value("platform_sha256").toObject();
		if (!chosenUrlKey.isEmpty() && hashes.contains(chosenUrlKey)
			&& !hashes.value(chosenUrlKey).toString().trimmed().isEmpty())
		{
			item.sha256 = hashes.value(chosenUrlKey).toString().trimmed().toLower();
		}
		else if (hashes.contains("any") && !hashes.value("any").toString().trimmed().isEmpty())
		{
			item.sha256 = hashes.value("any").toString().trimmed().toLower();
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

namespace { void applySslCertFileEnv(QNetworkRequest& req); }

void ContentManager::refreshCatalogFromUrl(const QUrl& url)
{
	QNetworkRequest req(url);
	req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
	applySslCertFileEnv(req);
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
	if (!it->installedPath.isEmpty() && QFileInfo::exists(it->installedPath)) { return true; }
	for (const QString& p : it->installedFiles)
	{
		if (QFileInfo::exists(p)) { return true; }
	}
	return false;
}

QString ContentManager::installedPath(const QString& id) const
{
	auto it = m_installed.constFind(id);
	return it != m_installed.constEnd() ? it->installedPath : QString();
}

namespace
{

void applySslCertFileEnv(QNetworkRequest& req)
{
#ifndef QT_NO_SSL
	const QString certFile = qEnvironmentVariable("SSL_CERT_FILE");
	if (certFile.isEmpty() || !QFileInfo::exists(certFile)) { return; }
	const QList<QSslCertificate> certs = QSslCertificate::fromPath(certFile, QSsl::Pem);
	if (certs.isEmpty()) { return; }
	QSslConfiguration sslCfg = QSslConfiguration::defaultConfiguration();
	sslCfg.addCaCertificates(certs);
	req.setSslConfiguration(sslCfg);
#else
	Q_UNUSED(req);
#endif
}

bool isPackageArchiveName(const QString& fileName)
{
	const QString lower = fileName.toLower();
	return lower.endsWith(QStringLiteral(".deb"))
		|| lower.endsWith(QStringLiteral(".zip"))
		|| lower.endsWith(QStringLiteral(".tar.gz"))
		|| lower.endsWith(QStringLiteral(".tgz"))
		|| lower.endsWith(QStringLiteral(".tar.xz"))
		|| lower.endsWith(QStringLiteral(".tar.zst"))
		|| lower.endsWith(QStringLiteral(".tar.bz2"))
		|| lower.endsWith(QStringLiteral(".7z"))
		|| lower.endsWith(QStringLiteral(".tar"));
}

} // namespace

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
	const QString urlFileName = QFileInfo(url.path()).fileName();
	const bool isArchiveDownload = isPackageArchiveName(urlFileName)
		|| (!item.installFilename.isEmpty() && isPackageArchiveName(item.installFilename));

	auto sanitizeSingleFilename = [](QString raw) -> QString {
		raw = raw.trimmed();
		raw.replace(QLatin1Char('\\'), QLatin1Char('/'));
		raw = QFileInfo(raw).fileName().trimmed();
		if (raw.isEmpty() || raw == QLatin1String(".") || raw == QLatin1String(".."))
		{
			return {};
		}
		return raw;
	};

	QString destPath;
	QString partPath;
	QString archiveTempDir;
	if (isArchiveDownload)
	{
		archiveTempDir = m_baseDir + QStringLiteral("/tmp");
		if (!QDir().mkpath(archiveTempDir))
		{
			emit installFailed(id, QStringLiteral("Failed to create temporary download directory: %1").arg(archiveTempDir));
			return false;
		}
		const QString archiveName = sanitizeSingleFilename(!urlFileName.isEmpty() ? urlFileName : item.installFilename);
		if (archiveName.isEmpty())
		{
			emit installFailed(id, QStringLiteral("Invalid or empty archive filename for item: %1").arg(id));
			return false;
		}
		destPath = archiveTempDir + "/" + archiveName;
		partPath = destPath + ".part";
	}
	else
	{
		const QString filename = sanitizeSingleFilename(!item.installFilename.isEmpty()
			? item.installFilename
			: urlFileName);
		if (filename.isEmpty())
		{
			emit installFailed(id, QStringLiteral("Invalid or empty install filename for item: %1").arg(id));
			return false;
		}
		destPath = targetDir + "/" + filename;
		partPath = destPath + ".part";
	}

	QFile::remove(partPath);
	auto outFile = std::make_shared<QFile>(partPath);
	if (!outFile->open(QIODevice::WriteOnly | QIODevice::Truncate))
	{
		emit installFailed(id, QStringLiteral("Cannot write temporary file: %1").arg(partPath));
		return false;
	}
	auto writeError = std::make_shared<bool>(false);

	QNetworkRequest req(url);
	req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
	applySslCertFileEnv(req);
	QNetworkReply* reply = m_nam.get(req);

	// Stream chunks directly to disk so large release archives do not buffer in RAM
	connect(reply, &QNetworkReply::readyRead, this,
		[reply, outFile, writeError]() {
			if (*writeError || !outFile->isOpen()) { return; }
			const QByteArray chunk = reply->readAll();
			if (!chunk.isEmpty() && outFile->write(chunk) != chunk.size())
			{
				*writeError = true;
			}
		});

	connect(reply, &QNetworkReply::downloadProgress, this,
		[this, id](qint64 received, qint64 total) {
			emit downloadProgress(id, received, total);
		});

	connect(reply, &QNetworkReply::finished, this,
		[this, reply, item, destPath, partPath, isArchiveDownload, outFile, writeError]() {
			reply->deleteLater();
			if (outFile->isOpen())
			{
				if (!*writeError)
				{
					const QByteArray remaining = reply->readAll();
					if (!remaining.isEmpty() && outFile->write(remaining) != remaining.size())
					{
						*writeError = true;
					}
				}
				outFile->flush();
				outFile->close();
			}

			if (reply->error() != QNetworkReply::NoError)
			{
				QFile::remove(partPath);
				emit installFailed(item.id, reply->errorString());
				return;
			}

			if (*writeError)
			{
				QFile::remove(partPath);
				emit installFailed(item.id, QStringLiteral("Incomplete write to disk"));
				return;
			}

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

			// Check redirected URL filename as well in case the redirect reveals an archive extension
			const QString finalUrlName = QFileInfo(reply->url().path()).fileName();
			const bool extractArchive = isArchiveDownload || isPackageArchiveName(finalUrlName);

			if (extractArchive)
			{
				QString archivePath = destPath;
				if (!isPackageArchiveName(QFileInfo(archivePath).fileName()) && isPackageArchiveName(finalUrlName))
				{
					const QString tmpDir = m_baseDir + QStringLiteral("/tmp");
					QDir().mkpath(tmpDir);
					archivePath = tmpDir + "/" + finalUrlName;
				}
				QFile::remove(archivePath);
				if (!QFile::rename(partPath, archivePath))
				{
					QFile::remove(partPath);
					emit installFailed(item.id, QStringLiteral("Failed to stage downloaded archive: %1").arg(archivePath));
					return;
				}

				const ImportResult imported = importLocalPackage(
					archivePath, importKindsForCategory(item.category), item.installFilename);
				QFile::remove(archivePath);
				if (!imported.ok)
				{
					emit installFailed(item.id, imported.error);
					return;
				}

				QStringList allFiles;
				allFiles.append(imported.installedClapFiles);
				allFiles.append(imported.installedVst3Bundles);
				allFiles.append(imported.installedSoundfonts);
				allFiles.append(imported.installedSfzPacks);
				const QString primaryPath = !allFiles.isEmpty() ? allFiles.first() : QString();

				InstalledContentRecord rec;
				rec.id = item.id;
				rec.version = item.version;
				rec.category = item.category;
				rec.installedPath = primaryPath;
				rec.installedFiles = allFiles;
				rec.installedDataDirs = imported.installedDataDirs;
				rec.installedAt = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
				m_installed.insert(item.id, rec);
				saveInstalledRegistry();

				if (item.category == "soundfont" && !imported.installedSoundfonts.isEmpty())
				{
					applyPostInstallHooks(item, imported.installedSoundfonts.first());
				}
				emit installFinished(item.id, primaryPath);
				return;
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
			rec.installedFiles = { destPath };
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

	const QString category = it->category;
	QStringList pathsToRemove = it->installedFiles;
	if (!it->installedPath.isEmpty() && !pathsToRemove.contains(it->installedPath))
	{
		pathsToRemove.append(it->installedPath);
	}
	for (const QString& dataDir : it->installedDataDirs)
	{
		if (!dataDir.isEmpty() && !pathsToRemove.contains(dataDir))
		{
			pathsToRemove.append(dataDir);
		}
	}

	for (const QString& path : pathsToRemove)
	{
		const QFileInfo fi(path);
		if (!fi.exists()) { continue; }
		if (fi.isDir() && !fi.isSymLink())
		{
			QDir(path).removeRecursively();
		}
		else
		{
			QFile::remove(path);
		}
	}

	m_installed.erase(it);
	saveInstalledRegistry();

	if (category == "clap_plugin")
	{
		if (auto* clapMgr = Engine::getClapManager())
		{
			clapMgr->scanPlugins();
		}
	}
	const bool touchedVst3 = category == "vst3_plugin"
		|| std::any_of(pathsToRemove.cbegin(), pathsToRemove.cend(),
			[](const QString& p) { return p.endsWith(QStringLiteral(".vst3"), Qt::CaseInsensitive); });
	if (touchedVst3)
	{
		if (auto* vst3Mgr = Engine::getVst3Manager())
		{
			vst3Mgr->scanPlugins();
		}
	}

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

bool isElfFile(const QString& path)
{
	QFile f(path);
	if (!f.open(QIODevice::ReadOnly)) { return false; }
	return f.read(4) == QByteArray("\x7f" "ELF", 4);
}

//! True if @p path is a VST3 bundle containing a binary for this CPU's Linux
//! architecture (Contents/<arch>-linux/*.so), or a legacy flat ELF .vst3 file.
bool hasLinuxVst3Binary(const QString& path)
{
	const QFileInfo fi(path);
	if (fi.isFile()) { return isElfFile(path); }
	if (!fi.isDir()) { return false; }
#if defined(__aarch64__)
	const QString archDir = QStringLiteral("aarch64-linux");
#elif defined(__i386__)
	const QString archDir = QStringLiteral("i386-linux");
#else
	const QString archDir = QStringLiteral("x86_64-linux");
#endif
	const QDir binDir(path + QStringLiteral("/Contents/") + archDir);
	return binDir.exists() && !binDir.entryList({QStringLiteral("*.so")}, QDir::Files).isEmpty();
}

} // namespace

unsigned ContentManager::importKindsForCategory(const QString& category)
{
	if (category == "clap_plugin") { return ImportClap | ImportSoundfonts; }
	if (category == "vst3_plugin") { return ImportVst3; }
	if (category == "soundfont") { return ImportSoundfonts; }
	if (category == "sfz_pack" || category == "sample_pack") { return ImportSfzPacks; }
	return ImportAll;
}

namespace
{

bool directoryContainsSfz(const QString& dirPath)
{
	QDirIterator it(dirPath, QStringList{QStringLiteral("*.sfz")}, QDir::Files, QDirIterator::Subdirectories);
	while (it.hasNext())
	{
		const QString p = it.next();
		if (!p.contains(QStringLiteral("/__MACOSX/")))
		{
			return true;
		}
	}
	return false;
}

QString sanitizePackFolderName(QString name)
{
	name = name.trimmed();
	name.replace(QLatin1Char('/'), QLatin1Char('_'));
	name.replace(QLatin1Char('\\'), QLatin1Char('_'));
	if (name.isEmpty() || name == QLatin1String(".") || name == QLatin1String(".."))
	{
		return QStringLiteral("SFZ_Pack");
	}
	return name;
}

QString stripArchiveSuffix(QString name)
{
	for (const char* suf : {".tar.gz", ".tar.xz", ".tar.zst", ".tar.bz2", ".tgz", ".zip", ".7z", ".tar"})
	{
		if (name.toLower().endsWith(QLatin1String(suf)))
		{
			name.chop(static_cast<int>(std::char_traits<char>::length(suf)));
			return name;
		}
	}
	return name;
}

} // namespace

ContentManager::ImportResult ContentManager::importLocalPackage(const QString& filePath, unsigned kinds, const QString& sfzPackName)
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

	auto installVst3Entry = [&](const QFileInfo& entry) {
		QDir().mkpath(vst3Dir());
		const QString dst = vst3Dir() + "/" + entry.fileName();
		if (entry.isDir())
		{
			QDir(dst).removeRecursively();
			if (copyDirectoryRecursive(entry.absoluteFilePath(), dst))
			{
				res.installedVst3Bundles.append(dst);
			}
		}
		else
		{
			// Legacy flat single-file .vst3 (.so renamed)
			QFile::remove(dst);
			if (QFile::copy(entry.absoluteFilePath(), dst))
			{
				QFile::setPermissions(dst, QFile::permissions(entry.absoluteFilePath())
					| QFileDevice::ReadOwner | QFileDevice::ExeOwner);
				res.installedVst3Bundles.append(dst);
			}
		}
	};

	auto installSfzPackDir = [&](const QString& srcDirPath, const QString& fallbackName) {
		QDir().mkpath(sfzDir());
		const QString folderName = sanitizePackFolderName(!sfzPackName.isEmpty() ? sfzPackName : fallbackName);
		const QString dst = sfzDir() + "/" + folderName;
		if (QFileInfo::exists(dst))
		{
			QDir(dst).removeRecursively();
		}
		if (copyDirectoryRecursive(srcDirPath, dst))
		{
			res.installedSfzPacks.append(dst);
			res.installedDataDirs.append(dst);
		}
	};

	// Direct single-file / bundle / folder imports (.clap, .vst3, .sf2, .sf3, SFZ pack dir)
	if (lower.endsWith(QStringLiteral(".clap")))
	{
		installClapEntry(fi);
	}
	else if (lower.endsWith(QStringLiteral(".vst3")))
	{
		if (!hasLinuxVst3Binary(fi.absoluteFilePath()))
		{
			res.error = QStringLiteral("%1 does not contain a Linux VST3 binary").arg(fi.fileName());
			return res;
		}
		installVst3Entry(fi);
	}
	else if (lower.endsWith(QStringLiteral(".sf2")) || lower.endsWith(QStringLiteral(".sf3")))
	{
		installSoundfontEntry(fi);
	}
	else if (fi.isDir())
	{
		if ((kinds & ImportSfzPacks) && directoryContainsSfz(fi.absoluteFilePath()))
		{
			installSfzPackDir(fi.absoluteFilePath(), fi.fileName());
		}
		else
		{
			res.error = QStringLiteral("No .vst3 binary or .sfz instruments found in directory %1").arg(fi.fileName());
			return res;
		}
	}
	else
	{
		// Archive / package extraction (.deb, .zip, .tar.*, .7z)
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
		else if (lower.endsWith(QStringLiteral(".7z")))
		{
			const QString outArg = QStringLiteral("-o") + staging.path();
			extracted = runCommand(QStringLiteral("7z"), {QStringLiteral("x"), QStringLiteral("-y"), outArg, fi.absoluteFilePath()})
				|| runCommand(QStringLiteral("7za"), {QStringLiteral("x"), QStringLiteral("-y"), outArg, fi.absoluteFilePath()})
				|| runCommand(QStringLiteral("7zr"), {QStringLiteral("x"), QStringLiteral("-y"), outArg, fi.absoluteFilePath()})
				|| runCommand(QStringLiteral("bsdtar"), {QStringLiteral("-xf"), fi.absoluteFilePath(), QStringLiteral("-C"), staging.path()});
		}
		else
		{
			res.error = QStringLiteral("Unsupported package format: %1 (expected .deb, .zip, .tar.*, .7z, .clap, .vst3, .sf2, .sf3, or SFZ pack)").arg(fi.fileName());
			return res;
		}

		if (!extracted)
		{
			res.error = QStringLiteral("Failed to extract package: %1 (ensure dpkg-deb/ar/tar/unzip/7z is installed)").arg(fi.fileName());
			return res;
		}

		// Check if extracted archive is an SFZ instrument/drum pack
		if ((kinds & ImportSfzPacks) && directoryContainsSfz(staging.path()))
		{
			QDir stDir(staging.path());
			const auto rootEntries = stDir.entryInfoList(QDir::Dirs | QDir::Files | QDir::NoDotAndDotDot);
			QStringList nonMacDirs;
			int rootFiles = 0;
			for (const QFileInfo& re : rootEntries)
			{
				if (re.fileName() == QStringLiteral("__MACOSX")) { continue; }
				if (re.isDir()) { nonMacDirs.append(re.absoluteFilePath()); }
				else if (re.isFile()) { ++rootFiles; }
			}
			const QString srcRoot = (rootFiles == 0 && nonMacDirs.size() == 1)
				? nonMacDirs.first()
				: staging.path();
			const QString fallbackName = stripArchiveSuffix(fi.fileName());
			installSfzPackDir(srcRoot, fallbackName);
		}

		// Recursively collect any *.clap, *.vst3, *.sf2, *.sf3 inside the extracted tree
		QStringList vst3BundlePrefixes;
		QDirIterator it(staging.path(), QDir::AllEntries | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
		while (it.hasNext())
		{
			it.next();
			const QFileInfo entry = it.fileInfo();
			const QString entryPath = entry.absoluteFilePath();

			// Skip anything nested inside an already-installed VST3 bundle
			const bool insideBundle = std::any_of(vst3BundlePrefixes.cbegin(), vst3BundlePrefixes.cend(),
				[&entryPath](const QString& prefix) { return entryPath.startsWith(prefix); });
			if (insideBundle) { continue; }

			const QString nameLower = entry.fileName().toLower();
			if (nameLower.endsWith(QStringLiteral(".vst3")))
			{
				// Never descend into a bundle looking for other plugin kinds
				if (entry.isDir()) { vst3BundlePrefixes.append(entryPath + "/"); }
				// Ignore Windows/macOS-only bundles shipped in multi-platform archives
				if ((kinds & ImportVst3) && hasLinuxVst3Binary(entryPath))
				{
					installVst3Entry(entry);
				}
			}
			else if (nameLower.endsWith(QStringLiteral(".clap")))
			{
				if (kinds & ImportClap) { installClapEntry(entry); }
			}
			else if (entry.isFile() && (nameLower.endsWith(QStringLiteral(".sf2")) || nameLower.endsWith(QStringLiteral(".sf3"))))
			{
				if (kinds & ImportSoundfonts) { installSoundfontEntry(entry); }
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

	if (res.installedClapFiles.isEmpty() && res.installedVst3Bundles.isEmpty()
		&& res.installedSoundfonts.isEmpty() && res.installedSfzPacks.isEmpty())
	{
		res.error = QStringLiteral("No .clap / .vst3 plugins, .sf2/.sf3 SoundFonts, or .sfz packs were found inside %1").arg(fi.fileName());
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

	// Same for VST3 bundles (crash-isolated subprocess probe, results cached)
	if (!res.installedVst3Bundles.isEmpty())
	{
		if (auto* vst3Mgr = Engine::getVst3Manager())
		{
			vst3Mgr->addSearchPath(vst3Dir());
			for (const QString& bundle : res.installedVst3Bundles)
			{
				vst3Mgr->scanBundle(bundle);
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
	else if (item.category == "vst3_plugin")
	{
		if (auto* vst3Mgr = Engine::getVst3Manager())
		{
			vst3Mgr->addSearchPath(vst3Dir());
			vst3Mgr->scanBundle(destPath);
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
		for (const QJsonValue& fv : obj.value("installed_files").toArray())
		{
			if (const QString s = fv.toString(); !s.isEmpty())
			{
				rec.installedFiles.append(s);
			}
		}
		if (rec.installedFiles.isEmpty() && !rec.installedPath.isEmpty())
		{
			rec.installedFiles.append(rec.installedPath);
		}
		for (const QJsonValue& dv : obj.value("installed_data_dirs").toArray())
		{
			if (const QString s = dv.toString(); !s.isEmpty())
			{
				rec.installedDataDirs.append(s);
			}
		}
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
		if (!it->installedFiles.isEmpty())
		{
			obj["installed_files"] = QJsonArray::fromStringList(it->installedFiles);
		}
		if (!it->installedDataDirs.isEmpty())
		{
			obj["installed_data_dirs"] = QJsonArray::fromStringList(it->installedDataDirs);
		}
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
