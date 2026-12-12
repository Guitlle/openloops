/*
 * Vst3Manager.h - Crash-safe discovery, caching, blacklisting, and instantiation of Linux VST3 plugins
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

#ifndef OPENLOOPS_VST3_MANAGER_H
#define OPENLOOPS_VST3_MANAGER_H

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include <QObject>
#include <QString>
#include <QStringList>

#include "Plugin.h"
#include "Vst3PluginInstance.h"
#include "lmms_export.h"

namespace lmms
{

struct Vst3LibraryHandle;

struct LMMS_EXPORT Vst3PluginInfo
{
	std::string id;            //!< 32-char uppercase hex TUID
	std::string name;
	std::string vendor;
	std::string version;
	std::string subCategories; //!< Pipe-delimited VST3 subcategories (e.g. "Instrument|Synth", "Fx|Reverb")
	std::string url;
	std::string bundlePath;    //!< Path to .vst3 bundle directory (or .so)
	std::string binaryPath;    //!< Resolved Linux .so binary path
	Plugin::Type type = Plugin::Type::Undefined;

	bool isInstrument() const { return type == Plugin::Type::Instrument; }
	bool isEffect() const { return type == Plugin::Type::Effect; }
};

struct LMMS_EXPORT Vst3BlacklistEntry
{
	std::string bundlePath;
	int64_t mtimeSecs = 0;
	int64_t fileSize = 0;
	std::string reason;
};

class LMMS_EXPORT Vst3Manager : public QObject
{
	Q_OBJECT
public:
	explicit Vst3Manager(QObject* parent = nullptr);
	~Vst3Manager() override;

	Vst3Manager(const Vst3Manager&) = delete;
	Vst3Manager& operator=(const Vst3Manager&) = delete;

	//! Default Linux + VST3_PATH search directories
	static QStringList defaultSearchPaths();

	//! Add an extra directory to scan (e.g. user directories or unit tests)
	void addSearchPath(const QString& dirPath);

	//! Override cache/blacklist JSON file path (useful for unit tests)
	void setCacheFilePath(const QString& filePath);
	QString cacheFilePath() const { return m_cacheFilePath; }

	//! Override path to crash-isolated openloops-vst3-scanner executable (auto-detected if empty)
	void setScannerExecutable(const QString& exePath);
	QString resolvedScannerExecutable() const;

	//! Set subprocess probe timeout in milliseconds (default: 10000 ms)
	void setProbeTimeoutMs(int timeoutMs) { m_probeTimeoutMs = timeoutMs; }

	//! Scan all configured search paths for .vst3 bundles
	void scanPlugins(bool clearBlacklistFirst = false);

	//! Scan a specific directory recursively for .vst3 bundles
	void scanDirectory(const QString& dirPath);

	//! Scan a single .vst3 bundle (uses cache -> moduleinfo.json -> crash-isolated subprocess)
	void scanBundle(const QString& bundlePath);

	//! Lookup discovered plugin metadata by 32-char hex TUID
	const Vst3PluginInfo* getPluginInfo(const std::string& pluginId) const;

	//! All discovered VST3 plugins
	const std::unordered_map<std::string, Vst3PluginInfo>& plugins() const { return m_plugins; }

	//! All currently blacklisted bundles (crashed / timed out / invalid during scan)
	const std::unordered_map<std::string, Vst3BlacklistEntry>& blacklist() const { return m_blacklist; }
	void clearBlacklist();

	//! Instantiate a VST3 plugin by its 32-char hex TUID
	std::unique_ptr<Vst3PluginInstance> createInstance(const std::string& pluginId);

	//! Clear discovered plugin map (does not unload active instances)
	void clear();

	//! Classify VST3 subcategories into Instrument vs Effect
	static Plugin::Type classifySubCategories(const std::string& subCategories);

signals:
	//! Emitted whenever discovered VST3 plugins are added, refreshed, or cleared
	void pluginsChanged();

private:
	struct CachedBundleEntry
	{
		int64_t mtimeSecs = 0;
		int64_t fileSize = 0;
		std::string binaryPath;
		std::vector<Vst3PluginInfo> plugins;
	};

	void loadCache();
	void saveCache() const;
	bool parseModuleInfoJson(
		const QString& bundlePath,
		const std::string& binaryPath,
		std::vector<Vst3PluginInfo>& outPlugins) const;
	bool probeBundleInSubprocess(
		const QString& bundlePath,
		const std::string& binaryPath,
		std::vector<Vst3PluginInfo>& outPlugins,
		std::string& outError) const;
	std::shared_ptr<Vst3LibraryHandle> loadLibrary(const std::string& bundlePath);

	QStringList m_searchPaths;
	QString m_cacheFilePath;
	QString m_scannerExeOverride;
	int m_probeTimeoutMs = 10000;
	bool m_cacheLoaded = false;
	bool m_batchScanning = false;

	std::unordered_map<std::string, Vst3PluginInfo> m_plugins;
	std::unordered_map<std::string, CachedBundleEntry> m_bundleCache;
	std::unordered_map<std::string, Vst3BlacklistEntry> m_blacklist;
	std::unordered_map<std::string, std::shared_ptr<Vst3LibraryHandle>> m_loadedLibraries;
};

} // namespace lmms

#endif // OPENLOOPS_VST3_MANAGER_H
