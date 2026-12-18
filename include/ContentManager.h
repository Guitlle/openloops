/*
 * ContentManager.h - Manifest-driven SoundFont, CLAP plugin & sample pack installer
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

#ifndef OPENLOOPS_CONTENT_MANAGER_H
#define OPENLOOPS_CONTENT_MANAGER_H

#include <QHash>
#include <QNetworkAccessManager>
#include <QObject>
#include <QString>
#include <QUrl>
#include <QVector>

#include "lmms_export.h"

namespace lmms
{

struct LMMS_EXPORT ContentItem
{
	QString id;
	QString name;
	QString category; // "soundfont", "clap_plugin", "vst3_plugin", "sample_pack"
	QString version;
	QString license;
	QString description;
	QString homepage;
	double sizeMb = 0.0;
	QString downloadUrl;
	QString sha256;
	QString installFilename;
	bool setAsDefault = false;

	bool hasDirectDownload() const { return !downloadUrl.isEmpty(); }
};

struct LMMS_EXPORT InstalledContentRecord
{
	QString id;
	QString version;
	QString category;
	QString installedPath;
	QStringList installedFiles;
	QStringList installedDataDirs;
	QString installedAt;
};

class LMMS_EXPORT ContentManager : public QObject
{
	Q_OBJECT
public:
	explicit ContentManager(const QString& baseDir = QString(), QObject* parent = nullptr);
	~ContentManager() override = default;

	static QString defaultBaseDir();
	static QString currentPlatformKey();

	QString baseDir() const { return m_baseDir; }
	QString soundfontDir() const;
	QString clapDir() const;
	QString vst3Dir() const;
	QString samplePackDir() const;
	QString sfzDir() const;
	QString targetDirForCategory(const QString& category) const;

	static QStringList discoverInstalledSfzFiles(const QString& baseDir = QString());

	// Catalog loading
	bool loadCatalogFromFile(const QString& jsonFilePath);
	bool loadCatalogFromJson(const QByteArray& jsonBytes);
	void refreshCatalogFromUrl(const QUrl& url);

	const QVector<ContentItem>& items() const { return m_items; }
	const ContentItem* findItem(const QString& id) const;

	// Installation state
	bool isInstalled(const QString& id) const;
	QString installedPath(const QString& id) const;
	QHash<QString, InstalledContentRecord> installedRecords() const { return m_installed; }

	struct ImportResult
	{
		bool ok = false;
		QString error;
		QStringList installedClapFiles;
		QStringList installedVst3Bundles;
		QStringList installedSoundfonts;
		QStringList installedSfzPacks;
		QStringList installedDataDirs;
	};

	//! Which plugin/content kinds to pick out of an extracted package
	enum ImportKind : unsigned
	{
		ImportClap = 1u << 0,
		ImportVst3 = 1u << 1,
		ImportSoundfonts = 1u << 2,
		ImportSfzPacks = 1u << 3,
		ImportAll = ImportClap | ImportVst3 | ImportSoundfonts | ImportSfzPacks
	};
	//! Catalog items only install the format they advertise (e.g. a "vst3_plugin"
	//! .deb that also ships a .clap installs just the VST3 bundle)
	static unsigned importKindsForCategory(const QString& category);

	// Install / Uninstall / Local package import
	// (.deb, .zip, .tar.*, .7z, .clap, .vst3 bundle, .sf2, .sf3, SFZ pack folders)
	bool installItem(const QString& id);
	bool uninstallItem(const QString& id);
	ImportResult importLocalPackage(const QString& filePath, unsigned kinds = ImportAll,
		const QString& sfzPackName = QString());

signals:
	void catalogLoaded(int itemCount);
	void catalogLoadFailed(const QString& error);
	void downloadProgress(const QString& itemId, qint64 bytesReceived, qint64 bytesTotal);
	void installFinished(const QString& itemId, const QString& installedPath);
	void installFailed(const QString& itemId, const QString& error);
	void itemUninstalled(const QString& itemId);

private:
	void loadInstalledRegistry();
	void saveInstalledRegistry() const;
	void applyPostInstallHooks(const ContentItem& item, const QString& destPath);
	static QString computeSha256Hex(const QString& filePath);

	QString m_baseDir;
	QVector<ContentItem> m_items;
	QHash<QString, InstalledContentRecord> m_installed;
	QNetworkAccessManager m_nam;
};

} // namespace lmms

#endif // OPENLOOPS_CONTENT_MANAGER_H
