/*
 * ClapManager.cpp - Discovery, caching, and instantiation of CLAP plugins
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

#include "ClapManager.h"
#include "ClapLibraryHandle.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <unordered_set>

#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QLibrary>
#include <QStandardPaths>

#include "ConfigManager.h"
#include "lmmsversion.h"

namespace lmms
{

ClapManager::ClapManager(QObject* parent)
	: QObject(parent)
	, m_searchPaths(defaultSearchPaths())
{
}

ClapManager::~ClapManager() = default;

QStringList ClapManager::defaultSearchPaths()
{
	QStringList paths;

	// Respect CLAP_PATH environment variable first
	const QByteArray envPaths = qgetenv("CLAP_PATH");
	if (!envPaths.isEmpty())
	{
#ifdef _WIN32
		const QChar sep = ';';
#else
		const QChar sep = ':';
#endif
		for (const QString& p : QString::fromLocal8Bit(envPaths).split(sep, Qt::SkipEmptyParts))
		{
			paths.append(p);
		}
	}

	const QString home = QDir::homePath();
#if defined(_WIN32)
	const QByteArray commonFiles = qgetenv("CommonProgramFiles");
	if (!commonFiles.isEmpty())
	{
		paths.append(QString::fromLocal8Bit(commonFiles) + "/CLAP");
	}
	const QByteArray localAppData = qgetenv("LOCALAPPDATA");
	if (!localAppData.isEmpty())
	{
		paths.append(QString::fromLocal8Bit(localAppData) + "/Programs/Common/CLAP");
		paths.append(QString::fromLocal8Bit(localAppData) + "/OpenLoops/clap");
	}
#elif defined(__APPLE__)
	paths.append(home + "/Library/Audio/Plug-Ins/CLAP");
	paths.append("/Library/Audio/Plug-Ins/CLAP");
	paths.append(home + "/Library/Application Support/OpenLoops/clap");
#else
	paths.append(home + "/.clap");
	paths.append(home + "/.local/share/openloops/clap");
	if (QCoreApplication::instance())
	{
		const QString appDir = QCoreApplication::applicationDirPath();
		const QStringList bundledDirs{
			appDir + QStringLiteral("/share/openloops/clap"),
			appDir + QStringLiteral("/../share/openloops/clap"),
			appDir + QStringLiteral("/../share/lmms/openloops/clap"),
		};
		for (const QString& d : bundledDirs)
		{
			if (QDir(d).exists()) { paths.append(QFileInfo(d).canonicalFilePath()); }
		}
	}
	if (auto* cfg = ConfigManager::inst())
	{
		const QString dataClap = cfg->dataDir() + QStringLiteral("openloops/clap");
		if (QDir(dataClap).exists()) { paths.append(QFileInfo(dataClap).canonicalFilePath()); }
	}
	paths.append("/usr/lib/clap");
	paths.append("/usr/local/lib/clap");
#endif

	paths.removeDuplicates();
	return paths;
}

namespace
{

void copyDirMissingFiles(const QString& srcDir, const QString& dstDir)
{
	QDir().mkpath(dstDir);
	const QDir src(srcDir);
	QDirIterator it(srcDir, QDir::Files | QDir::Readable, QDirIterator::Subdirectories);
	while (it.hasNext())
	{
		const QString srcFile = it.next();
		const QString rel = src.relativeFilePath(srcFile);
		const QString dstFile = dstDir + QLatin1Char('/') + rel;
		if (QFileInfo::exists(dstFile)) { continue; }
		QDir().mkpath(QFileInfo(dstFile).absolutePath());
		QFile::copy(srcFile, dstFile);
	}
}

void seedBundledCompanionData()
{
#if !defined(_WIN32) && !defined(__APPLE__)
	QStringList bundleRoots;
	if (QCoreApplication::instance())
	{
		const QString appDir = QCoreApplication::applicationDirPath();
		bundleRoots << (appDir + QStringLiteral("/../share/openloops/bundled-share"))
					<< (appDir + QStringLiteral("/../share/lmms/openloops/bundled-share"));
	}
	if (auto* cfg = ConfigManager::inst())
	{
		bundleRoots << (cfg->dataDir() + QStringLiteral("openloops/bundled-share"));
	}

	const QString localShareRoot = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
	if (localShareRoot.isEmpty()) { return; }

	for (const QString& root : bundleRoots)
	{
		const QDir rootDir(root);
		if (!rootDir.exists()) { continue; }
		for (const QString& entry : rootDir.entryList(QDir::Dirs | QDir::NoDotAndDotDot))
		{
			const QString srcSub = rootDir.filePath(entry);
			const QString dstSub = localShareRoot + QLatin1Char('/') + entry;
			// Only seed once if the user doesn't already have this vendor/plugin folder installed
			if (!QDir(dstSub).exists())
			{
				copyDirMissingFiles(srcSub, dstSub);
			}
		}
		break;
	}
#endif
}

} // namespace

void ClapManager::addSearchPath(const QString& dirPath)
{
	if (!dirPath.isEmpty() && !m_searchPaths.contains(dirPath))
	{
		m_searchPaths.append(dirPath);
	}
}

void ClapManager::clear()
{
	m_plugins.clear();
	m_presetCache.clear();
	emit pluginsChanged();
}

void ClapManager::scanPlugins()
{
	seedBundledCompanionData();
	m_batchScanning = true;
	m_presetCache.clear();
	for (const QString& dirPath : m_searchPaths)
	{
		scanDirectory(dirPath);
	}
	m_batchScanning = false;
	emit pluginsChanged();
}

void ClapManager::scanDirectory(const QString& dirPath)
{
	QDir dir(dirPath);
	if (!dir.exists()) { return; }

	QDirIterator it(
		dirPath,
		QStringList() << "*.clap",
		QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot | QDir::Readable,
		QDirIterator::Subdirectories);

	while (it.hasNext())
	{
		const QString entryPath = it.next();
		const QFileInfo fi(entryPath);
#ifdef __APPLE__
		// On macOS, .clap plugins are Mach-O bundles (directories ending in .clap)
		if (fi.isDir())
		{
			const QString binaryPath = entryPath + "/Contents/MacOS/" + fi.completeBaseName();
			if (QFileInfo::exists(binaryPath))
			{
				scanPluginFile(binaryPath);
			}
			continue;
		}
#endif
		if (fi.isFile())
		{
			scanPluginFile(entryPath);
		}
	}
}

Plugin::Type ClapManager::classifyFeatures(const char* const* features)
{
	if (!features) { return Plugin::Type::Undefined; }

	bool isInst = false;
	bool isEffect = false;
	for (const char* const* f = features; *f != nullptr; ++f)
	{
		if (std::strcmp(*f, CLAP_PLUGIN_FEATURE_INSTRUMENT) == 0
			|| std::strcmp(*f, CLAP_PLUGIN_FEATURE_SYNTHESIZER) == 0
			|| std::strcmp(*f, CLAP_PLUGIN_FEATURE_SAMPLER) == 0
			|| std::strcmp(*f, CLAP_PLUGIN_FEATURE_DRUM_MACHINE) == 0)
		{
			isInst = true;
		}
		else if (std::strcmp(*f, CLAP_PLUGIN_FEATURE_AUDIO_EFFECT) == 0
			|| std::strcmp(*f, CLAP_PLUGIN_FEATURE_ANALYZER) == 0
			|| std::strcmp(*f, CLAP_PLUGIN_FEATURE_UTILITY) == 0)
		{
			isEffect = true;
		}
	}

	if (isInst) { return Plugin::Type::Instrument; }
	if (isEffect) { return Plugin::Type::Effect; }
	return Plugin::Type::Effect;
}

std::shared_ptr<ClapLibraryHandle> ClapManager::loadLibrary(const QString& filePath)
{
	const std::string key = filePath.toStdString();
	if (auto it = m_loadedLibraries.find(key); it != m_loadedLibraries.end() && it->second)
	{
		return it->second;
	}

	auto handle = std::make_shared<ClapLibraryHandle>();
	handle->path = key;
	handle->library = std::make_unique<QLibrary>(filePath);
	if (!handle->library->load())
	{
		qWarning() << "CLAP: Failed to load" << filePath << ":" << handle->library->errorString();
		return nullptr;
	}

	handle->entry = reinterpret_cast<const clap_plugin_entry_t*>(
		handle->library->resolve("clap_entry"));
	if (!handle->entry)
	{
		qWarning() << "CLAP: Missing clap_entry symbol in" << filePath;
		return nullptr;
	}

	if (!clap_version_is_compatible(handle->entry->clap_version))
	{
		qWarning() << "CLAP: Incompatible CLAP version in" << filePath;
		return nullptr;
	}

	if (handle->entry->init && !handle->entry->init(key.c_str()))
	{
		qWarning() << "CLAP: clap_entry->init() failed for" << filePath;
		return nullptr;
	}
	handle->initialized = true;

	if (handle->entry->get_factory)
	{
		handle->factory = static_cast<const clap_plugin_factory_t*>(
			handle->entry->get_factory(CLAP_PLUGIN_FACTORY_ID));
	}
	if (!handle->factory || !handle->factory->get_plugin_count || !handle->factory->get_plugin_descriptor)
	{
		qWarning() << "CLAP: Missing plugin factory in" << filePath;
		return nullptr;
	}

	m_loadedLibraries[key] = handle;
	return handle;
}

void ClapManager::scanPluginFile(const QString& filePath)
{
	auto handle = loadLibrary(filePath);
	if (!handle) { return; }

	bool addedAny = false;
	const uint32_t count = handle->factory->get_plugin_count(handle->factory);
	for (uint32_t i = 0; i < count; ++i)
	{
		const clap_plugin_descriptor_t* desc =
			handle->factory->get_plugin_descriptor(handle->factory, i);
		if (!desc || !desc->id || !desc->name) { continue; }

		ClapPluginInfo info;
		info.id = desc->id;
		info.name = desc->name;
		info.vendor = desc->vendor ? desc->vendor : "";
		info.version = desc->version ? desc->version : "";
		info.description = desc->description ? desc->description : "";
		info.url = desc->url ? desc->url : "";
		info.libraryPath = filePath.toStdString();
		info.type = classifyFeatures(desc->features);
		if (desc->features)
		{
			for (const char* const* f = desc->features; *f != nullptr; ++f)
			{
				info.features.emplace_back(*f);
			}
		}

		m_plugins[info.id] = std::move(info);
		addedAny = true;
	}

	if (addedAny && !m_batchScanning)
	{
		emit pluginsChanged();
	}
}

const ClapPluginInfo* ClapManager::getPluginInfo(const std::string& pluginId) const
{
	auto it = m_plugins.find(pluginId);
	return it != m_plugins.end() ? &it->second : nullptr;
}

std::unique_ptr<ClapPluginInstance> ClapManager::createInstance(const std::string& pluginId)
{
	const ClapPluginInfo* info = getPluginInfo(pluginId);
	if (!info)
	{
		qWarning() << "CLAP: Unknown plugin ID" << QString::fromStdString(pluginId);
		return nullptr;
	}

	auto handle = loadLibrary(QString::fromStdString(info->libraryPath));
	if (!handle) { return nullptr; }

	auto instance = std::make_unique<ClapPluginInstance>(std::move(handle), pluginId);
	if (!instance->isValid()) { return nullptr; }
	return instance;
}

namespace
{

std::string toLowerAscii(std::string s)
{
	std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
		return static_cast<char>(std::tolower(c));
	});
	return s;
}

QString sanitizeFileSegment(const QString& input)
{
	QString out;
	out.reserve(input.size());
	for (const QChar c : input.trimmed())
	{
		if (c.isLetterOrNumber() || c == '-' || c == '_' || c == '.' || c == ' ')
		{
			out.append(c);
		}
		else
		{
			out.append('_');
		}
	}
	out = out.trimmed();
	while (out.contains(QStringLiteral("..")))
	{
		out.replace(QStringLiteral(".."), QStringLiteral("_"));
	}
	if (out.isEmpty() || out == QStringLiteral("."))
	{
		return QStringLiteral("preset");
	}
	return out;
}

} // namespace

bool ClapManager::hasCachedPresets(const std::string& pluginId) const
{
	return m_presetCache.find(pluginId) != m_presetCache.end();
}

QString ClapManager::userPresetDir(const std::string& pluginId)
{
	QString root;
	if (auto* cfg = ConfigManager::inst())
	{
		root = cfg->userPresetsDir();
	}
	if (root.isEmpty())
	{
		root = QDir::homePath() + QStringLiteral("/.local/share/openloops/presets");
	}
	const QString pluginSeg = sanitizeFileSegment(QString::fromStdString(pluginId));
	return QDir::cleanPath(root + QStringLiteral("/CLAP/") + pluginSeg);
}

QString ClapManager::saveUserPresetFile(
	const std::string& pluginId, const QString& presetName, std::span<const uint8_t> stateBytes)
{
	if (pluginId.empty() || stateBytes.empty()) { return QString(); }

	const QString dirPath = userPresetDir(pluginId);
	if (!QDir().mkpath(dirPath)) { return QString(); }

	const QString safeName = sanitizeFileSegment(presetName);
	const QString filePath = dirPath + QStringLiteral("/") + safeName + QStringLiteral(".clapstate");
	const QString partPath = filePath + QStringLiteral(".part");

	QFile f(partPath);
	if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) { return QString(); }
	const qint64 written = f.write(
		reinterpret_cast<const char*>(stateBytes.data()),
		static_cast<qint64>(stateBytes.size()));
	f.flush();
	f.close();
	if (written != static_cast<qint64>(stateBytes.size()))
	{
		QFile::remove(partPath);
		return QString();
	}

	QFile::remove(filePath);
	if (!QFile::rename(partPath, filePath))
	{
		QFile::remove(partPath);
		return QString();
	}
	return filePath;
}

std::vector<ClapPresetInfo> ClapManager::scanUserStatePresets(const std::string& pluginId)
{
	std::vector<ClapPresetInfo> results;
	const QDir dir(userPresetDir(pluginId));
	if (!dir.exists()) { return results; }

	const auto entries = dir.entryInfoList(
		{QStringLiteral("*.clapstate")}, QDir::Files | QDir::Readable, QDir::Name | QDir::IgnoreCase);
	results.reserve(static_cast<size_t>(entries.size()));
	for (const QFileInfo& fi : entries)
	{
		ClapPresetInfo info;
		info.source = ClapPresetInfo::Source::OpenLoopsState;
		info.name = fi.completeBaseName().toStdString();
		info.category = "User";
		info.locationKind = CLAP_PRESET_DISCOVERY_LOCATION_FILE;
		info.location = fi.absoluteFilePath().toStdString();
		info.isUser = true;
		results.push_back(std::move(info));
	}
	return results;
}

std::vector<ClapPresetInfo> ClapManager::scanFactoryStatePresets(const std::string& pluginId)
{
	std::vector<ClapPresetInfo> results;
	const QString pluginSeg = sanitizeFileSegment(QString::fromStdString(pluginId));
	QStringList dirs;
	if (QCoreApplication::instance())
	{
		const QString appDir = QCoreApplication::applicationDirPath();
		dirs << QDir::cleanPath(appDir + QStringLiteral("/../share/openloops/presets/CLAP/") + pluginSeg)
			 << QDir::cleanPath(appDir + QStringLiteral("/../share/lmms/openloops/presets/CLAP/") + pluginSeg);
	}
	if (auto* cfg = ConfigManager::inst(); cfg && !cfg->dataDir().isEmpty())
	{
		dirs << QDir::cleanPath(cfg->dataDir() + QStringLiteral("openloops/presets/CLAP/") + pluginSeg);
	}

	std::unordered_set<std::string> seen;
	for (const QString& dirPath : dirs)
	{
		const QDir dir(dirPath);
		if (!dir.exists()) { continue; }
		QDirIterator it(dirPath, {QStringLiteral("*.clapstate")}, QDir::Files | QDir::Readable,
			QDirIterator::Subdirectories);
		while (it.hasNext())
		{
			const QFileInfo fi(it.next());
			const QString relDir = dir.relativeFilePath(fi.absolutePath());
			const QString cat = (relDir.isEmpty() || relDir == QStringLiteral("."))
				? QStringLiteral("Factory")
				: relDir;
			const std::string key = toLowerAscii((cat + QLatin1Char('/') + fi.completeBaseName()).toStdString());
			if (!seen.insert(key).second) { continue; }

			ClapPresetInfo info;
			info.source = ClapPresetInfo::Source::OpenLoopsState;
			info.name = fi.completeBaseName().toStdString();
			info.category = cat.toStdString();
			info.locationKind = CLAP_PRESET_DISCOVERY_LOCATION_FILE;
			info.location = fi.absoluteFilePath().toStdString();
			info.isUser = false;
			results.push_back(std::move(info));
		}
	}

	std::sort(results.begin(), results.end(), [](const ClapPresetInfo& a, const ClapPresetInfo& b) {
		const std::string ca = toLowerAscii(a.category);
		const std::string cb = toLowerAscii(b.category);
		if (ca != cb) { return ca < cb; }
		return toLowerAscii(a.name) < toLowerAscii(b.name);
	});
	return results;
}

std::vector<ClapPresetInfo> ClapManager::scanObXfFxpPresets(const ClapPluginInfo& pluginInfo)
{
	std::vector<ClapPresetInfo> results;
	const std::string lowerId = toLowerAscii(pluginInfo.id);
	if (lowerId != "org.surge-synth-team.ob-xf" && lowerId.find("ob-xf") == std::string::npos)
	{
		return results;
	}

	QStringList patchRoots;
	const QString localShare = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
	if (!localShare.isEmpty())
	{
		patchRoots << QDir::cleanPath(localShare + QStringLiteral("/Surge Synth Team/OB-Xf/Patches"));
	}
	if (!pluginInfo.libraryPath.empty())
	{
		const QString libDir = QFileInfo(QString::fromStdString(pluginInfo.libraryPath)).absolutePath();
		patchRoots << QDir::cleanPath(libDir + QStringLiteral("/../bundled-share/Surge Synth Team/OB-Xf/Patches"));
	}
	if (QCoreApplication::instance())
	{
		const QString appDir = QCoreApplication::applicationDirPath();
		patchRoots << QDir::cleanPath(appDir + QStringLiteral("/../share/openloops/bundled-share/Surge Synth Team/OB-Xf/Patches"))
				   << QDir::cleanPath(appDir + QStringLiteral("/../share/lmms/openloops/bundled-share/Surge Synth Team/OB-Xf/Patches"));
	}
	if (auto* cfg = ConfigManager::inst(); cfg && !cfg->dataDir().isEmpty())
	{
		patchRoots << QDir::cleanPath(cfg->dataDir() + QStringLiteral("openloops/bundled-share/Surge Synth Team/OB-Xf/Patches"));
	}
	patchRoots << QStringLiteral("/usr/share/Surge Synth Team/OB-Xf/Patches")
			   << QStringLiteral("/usr/local/share/Surge Synth Team/OB-Xf/Patches");

	std::unordered_set<std::string> seen;
	for (const QString& root : patchRoots)
	{
		const QDir rootDir(root);
		if (!rootDir.exists()) { continue; }
		QDirIterator it(root, {QStringLiteral("*.fxp")}, QDir::Files | QDir::Readable,
			QDirIterator::Subdirectories);
		while (it.hasNext())
		{
			const QFileInfo fi(it.next());
			const QString relDir = rootDir.relativeFilePath(fi.absolutePath());
			const QString cat = (relDir.isEmpty() || relDir == QStringLiteral("."))
				? QStringLiteral("Factory")
				: relDir;
			const std::string key = toLowerAscii((cat + QLatin1Char('/') + fi.completeBaseName()).toStdString());
			if (!seen.insert(key).second) { continue; }

			ClapPresetInfo info;
			info.source = ClapPresetInfo::Source::ObXfFxp;
			info.name = fi.completeBaseName().toStdString();
			info.category = cat.toStdString();
			info.creator = "Surge Synth Team";
			info.locationKind = CLAP_PRESET_DISCOVERY_LOCATION_FILE;
			info.location = fi.absoluteFilePath().toStdString();
			info.isUser = false;
			results.push_back(std::move(info));
		}
	}

	std::sort(results.begin(), results.end(), [](const ClapPresetInfo& a, const ClapPresetInfo& b) {
		const std::string ca = toLowerAscii(a.category);
		const std::string cb = toLowerAscii(b.category);
		if (ca != cb) { return ca < cb; }
		return toLowerAscii(a.name) < toLowerAscii(b.name);
	});
	return results;
}

std::vector<uint8_t> ClapManager::convertObXfFxpToClapState(const QByteArray& fxpBytes)
{
	std::vector<uint8_t> out;
	if (fxpBytes.isEmpty()) { return out; }

	// If already in OB-Xf single-program-format="1", extract or wrap directly with VC2! header
	if (fxpBytes.contains("single-program-format=\"1\""))
	{
		const int vc2Pos = fxpBytes.indexOf("VC2!");
		if (vc2Pos >= 0)
		{
			out.assign(
				reinterpret_cast<const uint8_t*>(fxpBytes.constData() + vc2Pos),
				reinterpret_cast<const uint8_t*>(fxpBytes.constData() + fxpBytes.size()));
			return out;
		}
	}

	const int obPos = fxpBytes.indexOf("<OB-Xf ");
	if (obPos < 0) { return out; }
	const int endPos = fxpBytes.indexOf("/>", obPos);
	if (endPos < 0) { return out; }

	const QByteArray attrs = fxpBytes.mid(obPos + 7, endPos - (obPos + 7)).trimmed();
	QByteArray xml = QByteArrayLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
		"<OB-Xf ob-xf_version=\"2025-12-13\" single-program-format=\"1\"><program ");
	xml.append(attrs);
	xml.append("/></OB-Xf>");

	out.resize(8 + static_cast<size_t>(xml.size()) + 1, 0);
	std::memcpy(out.data(), "VC2!", 4);
	const uint32_t xmlLen = static_cast<uint32_t>(xml.size());
	std::memcpy(out.data() + 4, &xmlLen, 4);
	std::memcpy(out.data() + 8, xml.constData(), static_cast<size_t>(xml.size()));
	return out;
}

std::vector<ClapPresetInfo> ClapManager::extractDexedCartridgePresets(std::span<const uint8_t> stateBytes)
{
	std::vector<ClapPresetInfo> results;
	if (stateBytes.size() < 16) { return results; }

	size_t startOff = 0;
	if (stateBytes.size() > 8 && std::memcmp(stateBytes.data(), "VC2!", 4) == 0)
	{
		startOff = 8;
	}
	const QByteArray xml(
		reinterpret_cast<const char*>(stateBytes.data() + startOff),
		static_cast<int>(stateBytes.size() - startOff));

	const int cartPos = xml.indexOf("<cartridge");
	if (cartPos < 0) { return results; }
	const int syxKeyPos = xml.indexOf("sysex=\"", cartPos);
	if (syxKeyPos < 0) { return results; }
	const int syxValStart = syxKeyPos + 7;
	const int syxValEnd = xml.indexOf('"', syxValStart);
	if (syxValEnd <= syxValStart) { return results; }

	const QByteArray sysex = QByteArray::fromBase64(xml.mid(syxValStart, syxValEnd - syxValStart));
	// Standard DX7 32-voice bulk dump: 6-byte SysEx header (F0 43 00 09 20 00) + 32*128 voice bytes + 2-byte tail = 4104 bytes
	// Also accept raw 4096-byte packed voice data without the 6-byte header.
	int dataOff = -1;
	if (sysex.size() >= 4102
		&& static_cast<uint8_t>(sysex[0]) == 0xF0
		&& static_cast<uint8_t>(sysex[1]) == 0x43)
	{
		dataOff = 6;
	}
	else if (sysex.size() >= 4096)
	{
		dataOff = 0;
	}
	if (dataOff < 0) { return results; }

	results.reserve(32);
	for (int v = 0; v < 32; ++v)
	{
		const int nameOff = dataOff + v * 128 + 118;
		if (nameOff + 10 > sysex.size()) { break; }
		QString voiceName;
		voiceName.reserve(10);
		for (int c = 0; c < 10; ++c)
		{
			const unsigned char ch = static_cast<unsigned char>(sysex[nameOff + c]);
			voiceName.append((ch >= 32 && ch < 127) ? QChar::fromLatin1(static_cast<char>(ch)) : QLatin1Char(' '));
		}
		voiceName = voiceName.trimmed();
		if (voiceName.isEmpty())
		{
			voiceName = QStringLiteral("Voice %1").arg(v + 1, 2, 10, QLatin1Char('0'));
		}

		ClapPresetInfo info;
		info.source = ClapPresetInfo::Source::DexedCartridge;
		info.name = QStringLiteral("%1: %2")
			.arg(v + 1, 2, 10, QLatin1Char('0'))
			.arg(voiceName).toStdString();
		info.category = "Cartridge";
		info.creator = "DX7";
		info.programIndex = v;
		info.isUser = false;
		results.push_back(std::move(info));
	}
	return results;
}

std::vector<ClapPresetInfo> ClapManager::scanNativeClapPresets(const ClapPluginInfo& pluginInfo)
{
	std::vector<ClapPresetInfo> results;
	auto handle = loadLibrary(QString::fromStdString(pluginInfo.libraryPath));
	if (!handle || !handle->entry || !handle->entry->get_factory) { return results; }

	const auto* factory = static_cast<const clap_preset_discovery_factory_t*>(
		handle->entry->get_factory(CLAP_PRESET_DISCOVERY_FACTORY_ID));
	if (!factory)
	{
		factory = static_cast<const clap_preset_discovery_factory_t*>(
			handle->entry->get_factory(CLAP_PRESET_DISCOVERY_FACTORY_ID_COMPAT));
	}
	if (!factory || !factory->count || !factory->get_descriptor || !factory->create)
	{
		return results;
	}

	struct DeclaredLocation
	{
		uint32_t flags = 0;
		std::string name;
		uint32_t kind = CLAP_PRESET_DISCOVERY_LOCATION_FILE;
		std::string location;
	};

	struct IndexerContext
	{
		std::vector<std::string> extensions; // lowercase without leading '.'
		bool matchAllFiles = false;
		std::vector<DeclaredLocation> locations;
		std::unordered_map<std::string, std::string> soundpacks;
	};

	std::unordered_set<std::string> seenKeys;
	const uint32_t providerCount = factory->count(factory);

	for (uint32_t pIdx = 0; pIdx < providerCount; ++pIdx)
	{
		const auto* desc = factory->get_descriptor(factory, pIdx);
		if (!desc || !desc->id) { continue; }

		IndexerContext idxCtx;
		clap_preset_discovery_indexer_t indexer{};
		indexer.clap_version = CLAP_VERSION;
		indexer.name = "OpenLoops Studio";
		indexer.vendor = "OpenLoops Studio Contributors";
		indexer.url = "https://github.com/Guitlle/openloops";
		indexer.version = LMMS_VERSION;
		indexer.indexer_data = &idxCtx;
		indexer.declare_filetype = [](const clap_preset_discovery_indexer_t* idx,
			const clap_preset_discovery_filetype_t* ft) -> bool {
			if (!idx || !idx->indexer_data || !ft) { return false; }
			auto* ctx = static_cast<IndexerContext*>(idx->indexer_data);
			if (!ft->file_extension || ft->file_extension[0] == '\0')
			{
				ctx->matchAllFiles = true;
			}
			else
			{
				std::string ext = ft->file_extension;
				if (!ext.empty() && ext[0] == '.') { ext.erase(0, 1); }
				ctx->extensions.push_back(toLowerAscii(std::move(ext)));
			}
			return true;
		};
		indexer.declare_location = [](const clap_preset_discovery_indexer_t* idx,
			const clap_preset_discovery_location_t* loc) -> bool {
			if (!idx || !idx->indexer_data || !loc) { return false; }
			auto* ctx = static_cast<IndexerContext*>(idx->indexer_data);
			DeclaredLocation dl;
			dl.flags = loc->flags;
			dl.name = loc->name ? loc->name : "";
			dl.kind = loc->kind;
			dl.location = loc->location ? loc->location : "";
			ctx->locations.push_back(std::move(dl));
			return true;
		};
		indexer.declare_soundpack = [](const clap_preset_discovery_indexer_t* idx,
			const clap_preset_discovery_soundpack_t* sp) -> bool {
			if (!idx || !idx->indexer_data || !sp || !sp->id) { return false; }
			auto* ctx = static_cast<IndexerContext*>(idx->indexer_data);
			ctx->soundpacks[sp->id] = sp->name ? sp->name : sp->id;
			return true;
		};
		indexer.get_extension = [](const clap_preset_discovery_indexer_t*, const char*) -> const void* {
			return nullptr;
		};

		const auto* provider = factory->create(factory, &indexer, desc->id);
		if (!provider) { continue; }
		if (!provider->init || !provider->init(provider))
		{
			if (provider->destroy) { provider->destroy(provider); }
			continue;
		}

		struct ReceiverState
		{
			const std::string* targetPluginId = nullptr;
			const std::unordered_map<std::string, std::string>* soundpacks = nullptr;
			std::vector<ClapPresetInfo>* out = nullptr;
			std::unordered_set<std::string>* seenKeys = nullptr;

			uint32_t currentLocationKind = CLAP_PRESET_DISCOVERY_LOCATION_FILE;
			std::string currentLocation;
			std::string fallbackName;
			std::string fallbackCategory;
			uint32_t defaultFlags = 0;

			bool hasPending = false;
			ClapPresetInfo pending;
			bool sawPluginId = false;
			bool matchesPluginId = false;
			std::string soundpackName;
			std::string firstFeature;
			uint32_t pendingFlags = 0;

			void flushPending()
			{
				if (!hasPending) { return; }
				hasPending = false;
				if (sawPluginId && !matchesPluginId) { return; }

				if (pending.name.empty()) { pending.name = fallbackName; }
				if (pending.name.empty()) { return; }

				if (pending.category.empty())
				{
					if (!fallbackCategory.empty())
					{
						pending.category = fallbackCategory;
					}
					else if (!soundpackName.empty() && !firstFeature.empty())
					{
						pending.category = soundpackName + " / " + firstFeature;
					}
					else if (!firstFeature.empty())
					{
						pending.category = firstFeature;
					}
					else if (!soundpackName.empty())
					{
						pending.category = soundpackName;
					}
					else
					{
						pending.category = ((pendingFlags & CLAP_PRESET_DISCOVERY_IS_USER_CONTENT) != 0)
							? "User"
							: "Factory";
					}
				}
				pending.isUser = (pendingFlags & CLAP_PRESET_DISCOVERY_IS_USER_CONTENT) != 0;

				const std::string dedupKey = std::to_string(pending.locationKind)
					+ "|" + pending.location + "|" + pending.loadKey;
				if (seenKeys->insert(dedupKey).second)
				{
					out->push_back(std::move(pending));
				}
			}
		};

		ReceiverState rState;
		rState.targetPluginId = &pluginInfo.id;
		rState.soundpacks = &idxCtx.soundpacks;
		rState.out = &results;
		rState.seenKeys = &seenKeys;

		clap_preset_discovery_metadata_receiver_t receiver{};
		receiver.receiver_data = &rState;
		receiver.on_error = [](const clap_preset_discovery_metadata_receiver_t*, int32_t, const char*) {};
		receiver.begin_preset = [](const clap_preset_discovery_metadata_receiver_t* r,
			const char* name, const char* loadKey) -> bool {
			auto* st = static_cast<ReceiverState*>(r->receiver_data);
			st->flushPending();
			st->hasPending = true;
			st->pending = ClapPresetInfo{};
			st->pending.source = ClapPresetInfo::Source::ClapNative;
			st->pending.name = name ? name : "";
			st->pending.locationKind = st->currentLocationKind;
			st->pending.location = st->currentLocation;
			st->pending.loadKey = loadKey ? loadKey : "";
			st->sawPluginId = false;
			st->matchesPluginId = false;
			st->soundpackName.clear();
			st->firstFeature.clear();
			st->pendingFlags = st->defaultFlags;
			return true;
		};
		receiver.add_plugin_id = [](const clap_preset_discovery_metadata_receiver_t* r,
			const clap_universal_plugin_id_t* uid) {
			auto* st = static_cast<ReceiverState*>(r->receiver_data);
			if (!st->hasPending || !uid || !uid->id) { return; }
			st->sawPluginId = true;
			const bool isClapAbi = !uid->abi || uid->abi[0] == '\0'
				|| toLowerAscii(uid->abi) == "clap";
			if (isClapAbi && *st->targetPluginId == uid->id)
			{
				st->matchesPluginId = true;
			}
		};
		receiver.set_soundpack_id = [](const clap_preset_discovery_metadata_receiver_t* r, const char* spId) {
			auto* st = static_cast<ReceiverState*>(r->receiver_data);
			if (!st->hasPending || !spId) { return; }
			if (auto it = st->soundpacks->find(spId); it != st->soundpacks->end())
			{
				st->soundpackName = it->second;
			}
			else
			{
				st->soundpackName = spId;
			}
		};
		receiver.set_flags = [](const clap_preset_discovery_metadata_receiver_t* r, uint32_t flags) {
			auto* st = static_cast<ReceiverState*>(r->receiver_data);
			if (st->hasPending) { st->pendingFlags = flags; }
		};
		receiver.add_creator = [](const clap_preset_discovery_metadata_receiver_t* r, const char* creator) {
			auto* st = static_cast<ReceiverState*>(r->receiver_data);
			if (st->hasPending && creator && st->pending.creator.empty())
			{
				st->pending.creator = creator;
			}
		};
		receiver.set_description = [](const clap_preset_discovery_metadata_receiver_t*, const char*) {};
		receiver.set_timestamps = [](const clap_preset_discovery_metadata_receiver_t*, clap_timestamp, clap_timestamp) {};
		receiver.add_feature = [](const clap_preset_discovery_metadata_receiver_t* r, const char* feature) {
			auto* st = static_cast<ReceiverState*>(r->receiver_data);
			if (!st->hasPending || !feature || feature[0] == '\0') { return; }
			if (st->firstFeature.empty()) { st->firstFeature = feature; }
		};
		receiver.add_extra_info = [](const clap_preset_discovery_metadata_receiver_t*, const char*, const char*) {};

		auto extensionMatches = [&](const QFileInfo& fi) -> bool {
			if (idxCtx.matchAllFiles || idxCtx.extensions.empty()) { return true; }
			const std::string ext = fi.suffix().toLower().toStdString();
			return std::find(idxCtx.extensions.begin(), idxCtx.extensions.end(), ext) != idxCtx.extensions.end();
		};

		for (const auto& loc : idxCtx.locations)
		{
			if (!provider->get_metadata) { break; }
			rState.defaultFlags = loc.flags;

			if (loc.kind == CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN)
			{
				rState.currentLocationKind = CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN;
				rState.currentLocation.clear();
				rState.fallbackName.clear();
				rState.fallbackCategory = loc.name;
				provider->get_metadata(provider, CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN, nullptr, &receiver);
				rState.flushPending();
				continue;
			}

			if (loc.kind != CLAP_PRESET_DISCOVERY_LOCATION_FILE || loc.location.empty()) { continue; }

			const QString locPath = QString::fromStdString(loc.location);
			const QFileInfo locInfo(locPath);
			if (!locInfo.exists()) { continue; }

			if (locInfo.isFile())
			{
				rState.currentLocationKind = CLAP_PRESET_DISCOVERY_LOCATION_FILE;
				rState.currentLocation = loc.location;
				rState.fallbackName = locInfo.completeBaseName().toStdString();
				rState.fallbackCategory = loc.name;
				provider->get_metadata(provider, CLAP_PRESET_DISCOVERY_LOCATION_FILE, loc.location.c_str(), &receiver);
				rState.flushPending();
			}
			else if (locInfo.isDir())
			{
				const QDir rootDir(locPath);
				QDirIterator it(locPath, QDir::Files | QDir::Readable, QDirIterator::Subdirectories);
				while (it.hasNext())
				{
					const QString filePath = it.next();
					const QFileInfo fi(filePath);
					if (!extensionMatches(fi)) { continue; }

					const QString relDir = QFileInfo(rootDir.relativeFilePath(filePath)).path();
					std::string cat = loc.name;
					if (!relDir.isEmpty() && relDir != QStringLiteral("."))
					{
						const std::string sub = relDir.toStdString();
						cat = cat.empty() ? sub : (cat + " / " + sub);
					}

					const std::string fileUtf8 = filePath.toStdString();
					rState.currentLocationKind = CLAP_PRESET_DISCOVERY_LOCATION_FILE;
					rState.currentLocation = fileUtf8;
					rState.fallbackName = fi.completeBaseName().toStdString();
					rState.fallbackCategory = std::move(cat);
					provider->get_metadata(provider, CLAP_PRESET_DISCOVERY_LOCATION_FILE, fileUtf8.c_str(), &receiver);
					rState.flushPending();
				}
			}
		}

		if (provider->destroy) { provider->destroy(provider); }
	}

	std::sort(results.begin(), results.end(), [](const ClapPresetInfo& a, const ClapPresetInfo& b) {
		const std::string ca = toLowerAscii(a.category);
		const std::string cb = toLowerAscii(b.category);
		if (ca != cb) { return ca < cb; }
		return toLowerAscii(a.name) < toLowerAscii(b.name);
	});
	return results;
}

std::vector<ClapPresetInfo> ClapManager::discoverPresets(const std::string& pluginId, bool forceRescan)
{
	std::vector<ClapPresetInfo> merged = scanUserStatePresets(pluginId);
	auto factoryStates = scanFactoryStatePresets(pluginId);
	merged.insert(merged.end(),
		std::make_move_iterator(factoryStates.begin()),
		std::make_move_iterator(factoryStates.end()));

	auto it = m_presetCache.find(pluginId);
	if (forceRescan || it == m_presetCache.end())
	{
		std::vector<ClapPresetInfo> nativePresets;
		if (const ClapPluginInfo* info = getPluginInfo(pluginId))
		{
			nativePresets = scanNativeClapPresets(*info);
			if (nativePresets.empty())
			{
				nativePresets = scanObXfFxpPresets(*info);
			}
		}
		it = m_presetCache.insert_or_assign(pluginId, std::move(nativePresets)).first;
	}

	merged.insert(merged.end(), it->second.begin(), it->second.end());
	return merged;
}

} // namespace lmms
