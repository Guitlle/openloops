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
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QNetworkRequest>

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
