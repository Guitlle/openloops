/*
 * ClapManager.h - Discovery, caching, and instantiation of CLAP plugins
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

#ifndef OPENLOOPS_CLAP_MANAGER_H
#define OPENLOOPS_CLAP_MANAGER_H

#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include <QObject>
#include <QString>
#include <QStringList>

#include <clap/clap.h>

#include "ClapPluginInstance.h"
#include "Plugin.h"
#include "lmms_export.h"

namespace lmms
{

struct ClapLibraryHandle;

struct LMMS_EXPORT ClapPluginInfo
{
	std::string id;
	std::string name;
	std::string vendor;
	std::string version;
	std::string description;
	std::string url;
	std::string libraryPath;
	std::vector<std::string> features;
	Plugin::Type type = Plugin::Type::Undefined;

	bool isInstrument() const { return type == Plugin::Type::Instrument; }
	bool isEffect() const { return type == Plugin::Type::Effect; }
};

class LMMS_EXPORT ClapManager : public QObject
{
	Q_OBJECT
public:
	explicit ClapManager(QObject* parent = nullptr);
	~ClapManager() override;

	ClapManager(const ClapManager&) = delete;
	ClapManager& operator=(const ClapManager&) = delete;

	//! Default OS + CLAP_PATH search directories
	static QStringList defaultSearchPaths();

	//! Add an extra directory to scan (e.g. content manager or unit tests)
	void addSearchPath(const QString& dirPath);

	//! Scan all configured search paths for .clap binaries/bundles
	void scanPlugins();

	//! Scan a specific directory and register any discovered CLAP plugins
	void scanDirectory(const QString& dirPath);

	//! Scan a single .clap file/bundle
	void scanPluginFile(const QString& filePath);

	//! Lookup metadata by CLAP plugin ID
	const ClapPluginInfo* getPluginInfo(const std::string& pluginId) const;

	//! All discovered plugins
	const std::unordered_map<std::string, ClapPluginInfo>& plugins() const { return m_plugins; }

	//! Instantiate a CLAP plugin by ID
	std::unique_ptr<ClapPluginInstance> createInstance(const std::string& pluginId);

	//! Clear discovered plugin cache (does not unload active instances)
	void clear();

signals:
	//! Emitted whenever discovered CLAP plugins are added, refreshed, or cleared
	void pluginsChanged();

private:
	std::shared_ptr<ClapLibraryHandle> loadLibrary(const QString& filePath);
	static Plugin::Type classifyFeatures(const char* const* features);

	QStringList m_searchPaths;
	std::unordered_map<std::string, ClapPluginInfo> m_plugins;
	std::unordered_map<std::string, std::weak_ptr<ClapLibraryHandle>> m_loadedLibraries;
	bool m_batchScanning = false;
};

} // namespace lmms

#endif // OPENLOOPS_CLAP_MANAGER_H
