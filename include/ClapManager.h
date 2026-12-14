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

#include <cstdint>
#include <memory>
#include <span>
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

struct LMMS_EXPORT ClapPresetInfo
{
	enum class Source
	{
		ClapNative,     //!< Discovered via CLAP preset-discovery & loaded via CLAP_EXT_PRESET_LOAD
		OpenLoopsState, //!< Saved via CLAP_EXT_STATE (.clapstate) in OpenLoops user/factory presets dir
		ObXfFxp,        //!< OB-Xf categorized .fxp patch loaded via VC2!-wrapped CLAP_EXT_STATE
		DexedCartridge  //!< Dexed 32-voice DX7 cartridge program switched via MIDI Program Change
	};

	Source source = Source::ClapNative;
	std::string name;
	std::string category;
	std::string creator;
	uint32_t locationKind = CLAP_PRESET_DISCOVERY_LOCATION_FILE;
	std::string location;
	std::string loadKey;
	int programIndex = -1;
	bool isUser = false;
};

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

	//! Discover native CLAP presets (cached lazily) merged with OpenLoops factory & user state presets
	std::vector<ClapPresetInfo> discoverPresets(const std::string& pluginId, bool forceRescan = false);
	bool hasCachedPresets(const std::string& pluginId) const;
	static QString userPresetDir(const std::string& pluginId);
	static QString saveUserPresetFile(
		const std::string& pluginId, const QString& presetName, std::span<const uint8_t> stateBytes);
	//! Decode the 32 voice names from a Dexed CLAP state XML (<cartridge sysex="..."/>)
	static std::vector<ClapPresetInfo> extractDexedCartridgePresets(std::span<const uint8_t> stateBytes);
	//! Convert an OB-Xf .fxp file into a VC2!-framed CLAP_EXT_STATE payload
	static std::vector<uint8_t> convertObXfFxpToClapState(const QByteArray& fxpBytes);

	//! Clear discovered plugin cache (does not unload active instances)
	void clear();

signals:
	//! Emitted whenever discovered CLAP plugins are added, refreshed, or cleared
	void pluginsChanged();

private:
	std::shared_ptr<ClapLibraryHandle> loadLibrary(const QString& filePath);
	static Plugin::Type classifyFeatures(const char* const* features);
	std::vector<ClapPresetInfo> scanNativeClapPresets(const ClapPluginInfo& info);
	static std::vector<ClapPresetInfo> scanUserStatePresets(const std::string& pluginId);
	static std::vector<ClapPresetInfo> scanFactoryStatePresets(const std::string& pluginId);
	static std::vector<ClapPresetInfo> scanObXfFxpPresets(const ClapPluginInfo& info);

	QStringList m_searchPaths;
	std::unordered_map<std::string, ClapPluginInfo> m_plugins;
	std::unordered_map<std::string, std::shared_ptr<ClapLibraryHandle>> m_loadedLibraries;
	std::unordered_map<std::string, std::vector<ClapPresetInfo>> m_presetCache;
	bool m_batchScanning = false;
};

} // namespace lmms

#endif // OPENLOOPS_CLAP_MANAGER_H
