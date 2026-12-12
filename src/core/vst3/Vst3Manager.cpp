/*
 * Vst3Manager.cpp - Crash-safe discovery, caching, blacklisting, and instantiation of Linux VST3 plugins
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

#include "Vst3Manager.h"

#include <algorithm>
#include <cctype>

#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QStandardPaths>

#include "Vst3LibraryHandle.h"

namespace lmms
{

namespace
{

std::string normalizeCid(const QString& raw)
{
	std::string out;
	out.reserve(32);
	for (QChar ch : raw)
	{
		if (ch.isDigit() || (ch >= 'a' && ch <= 'f') || (ch >= 'A' && ch <= 'F'))
		{
			out.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(ch.toLatin1()))));
		}
	}
	return out.size() == 32 ? out : std::string{};
}

void collectBundlesRecursive(const QString& dirPath, int depth, QStringList& outBundles)
{
	if (depth > 4) { return; }
	QDir dir(dirPath);
	if (!dir.exists()) { return; }

	const QFileInfoList entries = dir.entryInfoList(
		QDir::Dirs | QDir::Files | QDir::NoDotAndDotDot | QDir::Readable,
		QDir::Name);

	for (const QFileInfo& fi : entries)
	{
		if (fi.fileName().endsWith(QStringLiteral(".vst3"), Qt::CaseInsensitive))
		{
			outBundles.append(fi.canonicalFilePath().isEmpty() ? fi.absoluteFilePath() : fi.canonicalFilePath());
			continue; // Do not recurse inside a .vst3 bundle
		}
		if (fi.isDir() && !fi.isSymLink())
		{
			collectBundlesRecursive(fi.absoluteFilePath(), depth + 1, outBundles);
		}
	}
}

QJsonObject pluginInfoToJson(const Vst3PluginInfo& info)
{
	QJsonObject obj;
	obj[QStringLiteral("id")] = QString::fromStdString(info.id);
	obj[QStringLiteral("name")] = QString::fromStdString(info.name);
	obj[QStringLiteral("vendor")] = QString::fromStdString(info.vendor);
	obj[QStringLiteral("version")] = QString::fromStdString(info.version);
	obj[QStringLiteral("subCategories")] = QString::fromStdString(info.subCategories);
	obj[QStringLiteral("url")] = QString::fromStdString(info.url);
	return obj;
}

Vst3PluginInfo pluginInfoFromJson(
	const QJsonObject& obj,
	const std::string& bundlePath,
	const std::string& binaryPath)
{
	Vst3PluginInfo info;
	info.id = normalizeCid(obj.value(QStringLiteral("id")).toString());
	info.name = obj.value(QStringLiteral("name")).toString().toStdString();
	info.vendor = obj.value(QStringLiteral("vendor")).toString().toStdString();
	info.version = obj.value(QStringLiteral("version")).toString().toStdString();
	info.subCategories = obj.value(QStringLiteral("subCategories")).toString().toStdString();
	info.url = obj.value(QStringLiteral("url")).toString().toStdString();
	info.bundlePath = bundlePath;
	info.binaryPath = binaryPath;
	info.type = Vst3Manager::classifySubCategories(info.subCategories);
	return info;
}

} // namespace

Vst3Manager::Vst3Manager(QObject* parent)
	: QObject(parent)
	, m_searchPaths(defaultSearchPaths())
{
	const QString cfgDir = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
	if (!cfgDir.isEmpty())
	{
		m_cacheFilePath = QDir(cfgDir).filePath(QStringLiteral("vst3_cache.json"));
	}
}

Vst3Manager::~Vst3Manager()
{
	m_loadedLibraries.clear();
}

QStringList Vst3Manager::defaultSearchPaths()
{
	QStringList paths;

	const QByteArray envPaths = qgetenv("VST3_PATH");
	if (!envPaths.isEmpty())
	{
		const QStringList split = QString::fromLocal8Bit(envPaths).split(QLatin1Char(':'), Qt::SkipEmptyParts);
		for (const QString& p : split)
		{
			if (!paths.contains(p)) { paths.append(p); }
		}
	}

	const QString home = QDir::homePath();
	const QStringList standardLinuxPaths = {
		home + QStringLiteral("/.vst3"),
		// Bundles installed by the OpenLoops Content Manager
		home + QStringLiteral("/.local/share/openloops/vst3"),
		QStringLiteral("/usr/local/lib/vst3"),
		QStringLiteral("/usr/lib/vst3"),
		QStringLiteral("/usr/lib/x86_64-linux-gnu/vst3"),
		QStringLiteral("/usr/lib/aarch64-linux-gnu/vst3"),
	};

	for (const QString& p : standardLinuxPaths)
	{
		if (!paths.contains(p)) { paths.append(p); }
	}

	return paths;
}

void Vst3Manager::addSearchPath(const QString& dirPath)
{
	if (!dirPath.isEmpty() && !m_searchPaths.contains(dirPath))
	{
		m_searchPaths.append(dirPath);
	}
}

void Vst3Manager::setCacheFilePath(const QString& filePath)
{
	m_cacheFilePath = filePath;
	m_cacheLoaded = false;
	m_bundleCache.clear();
	m_blacklist.clear();
}

void Vst3Manager::setScannerExecutable(const QString& exePath)
{
	m_scannerExeOverride = exePath;
}

QString Vst3Manager::resolvedScannerExecutable() const
{
	if (!m_scannerExeOverride.isEmpty() && QFileInfo::exists(m_scannerExeOverride))
	{
		return m_scannerExeOverride;
	}

	const QString exeName = QStringLiteral("openloops-vst3-scanner");
	const QString appDir = QCoreApplication::applicationDirPath();
	if (!appDir.isEmpty())
	{
		const QStringList candidates = {
			QDir(appDir).filePath(exeName),
			QDir(appDir).filePath(QStringLiteral("../src/") + exeName),
			QDir(appDir).filePath(QStringLiteral("../") + exeName),
			QDir(appDir).filePath(QStringLiteral("src/") + exeName),
		};
		for (const QString& c : candidates)
		{
			const QFileInfo fi(c);
			if (fi.exists() && fi.isExecutable())
			{
				return fi.canonicalFilePath();
			}
		}
	}

	const QString inPath = QStandardPaths::findExecutable(exeName);
	if (!inPath.isEmpty())
	{
		return inPath;
	}

	return {};
}

Plugin::Type Vst3Manager::classifySubCategories(const std::string& subCategories)
{
	std::string lower;
	lower.reserve(subCategories.size());
	for (unsigned char c : subCategories)
	{
		lower.push_back(static_cast<char>(std::tolower(c)));
	}

	// Split by '|' or ',' and inspect tokens
	size_t start = 0;
	while (start < lower.size())
	{
		size_t end = lower.find_first_of("|,", start);
		if (end == std::string::npos) { end = lower.size(); }
		std::string tok = lower.substr(start, end - start);
		while (!tok.empty() && std::isspace(static_cast<unsigned char>(tok.front()))) { tok.erase(tok.begin()); }
		while (!tok.empty() && std::isspace(static_cast<unsigned char>(tok.back()))) { tok.pop_back(); }
		if (tok == "instrument" || tok == "synth" || tok == "sampler" || tok == "drum" || tok == "piano")
		{
			return Plugin::Type::Instrument;
		}
		start = end + 1;
	}

	return Plugin::Type::Effect;
}

void Vst3Manager::loadCache()
{
	if (m_cacheLoaded) { return; }
	m_cacheLoaded = true;
	m_bundleCache.clear();
	m_blacklist.clear();

	if (m_cacheFilePath.isEmpty()) { return; }
	QFile f(m_cacheFilePath);
	if (!f.open(QIODevice::ReadOnly)) { return; }

	const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
	if (!doc.isObject()) { return; }

	const QJsonObject root = doc.object();
	const QJsonObject bundlesObj = root.value(QStringLiteral("bundles")).toObject();
	for (auto it = bundlesObj.begin(); it != bundlesObj.end(); ++it)
	{
		const std::string bundlePath = it.key().toStdString();
		const QJsonObject entryObj = it.value().toObject();
		CachedBundleEntry entry;
		entry.mtimeSecs = static_cast<int64_t>(entryObj.value(QStringLiteral("mtime")).toDouble());
		entry.fileSize = static_cast<int64_t>(entryObj.value(QStringLiteral("size")).toDouble());
		entry.binaryPath = entryObj.value(QStringLiteral("binaryPath")).toString().toStdString();

		const QJsonArray arr = entryObj.value(QStringLiteral("plugins")).toArray();
		for (const QJsonValue& v : arr)
		{
			auto info = pluginInfoFromJson(v.toObject(), bundlePath, entry.binaryPath);
			if (!info.id.empty() && !info.name.empty())
			{
				entry.plugins.push_back(std::move(info));
			}
		}
		m_bundleCache[bundlePath] = std::move(entry);
	}

	const QJsonObject blObj = root.value(QStringLiteral("blacklist")).toObject();
	for (auto it = blObj.begin(); it != blObj.end(); ++it)
	{
		const std::string bundlePath = it.key().toStdString();
		const QJsonObject entryObj = it.value().toObject();
		Vst3BlacklistEntry bl;
		bl.bundlePath = bundlePath;
		bl.mtimeSecs = static_cast<int64_t>(entryObj.value(QStringLiteral("mtime")).toDouble());
		bl.fileSize = static_cast<int64_t>(entryObj.value(QStringLiteral("size")).toDouble());
		bl.reason = entryObj.value(QStringLiteral("reason")).toString().toStdString();
		m_blacklist[bundlePath] = std::move(bl);
	}
}

void Vst3Manager::saveCache() const
{
	if (m_cacheFilePath.isEmpty()) { return; }

	QFileInfo fi(m_cacheFilePath);
	QDir().mkpath(fi.absolutePath());

	QJsonObject bundlesObj;
	for (const auto& [bundlePath, entry] : m_bundleCache)
	{
		QJsonObject obj;
		obj[QStringLiteral("mtime")] = static_cast<double>(entry.mtimeSecs);
		obj[QStringLiteral("size")] = static_cast<double>(entry.fileSize);
		obj[QStringLiteral("binaryPath")] = QString::fromStdString(entry.binaryPath);
		QJsonArray arr;
		for (const auto& p : entry.plugins)
		{
			arr.append(pluginInfoToJson(p));
		}
		obj[QStringLiteral("plugins")] = arr;
		bundlesObj[QString::fromStdString(bundlePath)] = obj;
	}

	QJsonObject blObj;
	for (const auto& [bundlePath, bl] : m_blacklist)
	{
		QJsonObject obj;
		obj[QStringLiteral("mtime")] = static_cast<double>(bl.mtimeSecs);
		obj[QStringLiteral("size")] = static_cast<double>(bl.fileSize);
		obj[QStringLiteral("reason")] = QString::fromStdString(bl.reason);
		blObj[QString::fromStdString(bundlePath)] = obj;
	}

	QJsonObject root;
	root[QStringLiteral("version")] = 1;
	root[QStringLiteral("bundles")] = bundlesObj;
	root[QStringLiteral("blacklist")] = blObj;

	QFile f(m_cacheFilePath);
	if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
	{
		f.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
	}
}

bool Vst3Manager::parseModuleInfoJson(
	const QString& bundlePath,
	const std::string& binaryPath,
	std::vector<Vst3PluginInfo>& outPlugins) const
{
	const QString jsonPath = QDir(bundlePath).filePath(QStringLiteral("Contents/Resources/moduleinfo.json"));
	QFile f(jsonPath);
	if (!f.exists() || !f.open(QIODevice::ReadOnly))
	{
		return false;
	}

	const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
	if (!doc.isObject()) { return false; }

	const QJsonObject root = doc.object();
	const QJsonObject factoryInfo = root.value(QStringLiteral("Factory Info")).toObject();
	const std::string factoryVendor = factoryInfo.value(QStringLiteral("Vendor")).toString().toStdString();
	const std::string factoryUrl = factoryInfo.value(QStringLiteral("URL")).toString().toStdString();

	const QJsonArray classes = root.value(QStringLiteral("Classes")).toArray();
	if (classes.isEmpty()) { return false; }

	const std::string bundleStr = bundlePath.toStdString();
	for (const QJsonValue& val : classes)
	{
		const QJsonObject cls = val.toObject();
		if (cls.value(QStringLiteral("Category")).toString() != QLatin1String("Audio Module Class"))
		{
			continue;
		}

		Vst3PluginInfo info;
		info.id = normalizeCid(cls.value(QStringLiteral("CID")).toString());
		if (info.id.empty()) { continue; }

		info.name = cls.value(QStringLiteral("Name")).toString().toStdString();
		if (info.name.empty()) { continue; }

		info.vendor = cls.value(QStringLiteral("Vendor")).toString().toStdString();
		if (info.vendor.empty()) { info.vendor = factoryVendor; }
		info.version = cls.value(QStringLiteral("Version")).toString().toStdString();
		info.url = cls.value(QStringLiteral("URL")).toString().toStdString();
		if (info.url.empty()) { info.url = factoryUrl; }

		const QJsonValue subVal = cls.value(QStringLiteral("Sub Categories"));
		if (subVal.isArray())
		{
			QStringList parts;
			for (const QJsonValue& sv : subVal.toArray())
			{
				if (sv.isString()) { parts.append(sv.toString()); }
			}
			info.subCategories = parts.join(QLatin1Char('|')).toStdString();
		}
		else if (subVal.isString())
		{
			info.subCategories = subVal.toString().toStdString();
		}

		info.bundlePath = bundleStr;
		info.binaryPath = binaryPath;
		info.type = classifySubCategories(info.subCategories);
		outPlugins.push_back(std::move(info));
	}

	return !outPlugins.empty();
}

bool Vst3Manager::probeBundleInSubprocess(
	const QString& bundlePath,
	const std::string& binaryPath,
	std::vector<Vst3PluginInfo>& outPlugins,
	std::string& outError) const
{
	const QString scannerExe = resolvedScannerExecutable();
	if (scannerExe.isEmpty())
	{
		outError = "openloops-vst3-scanner executable not found";
		return false;
	}

	QProcess proc;
	proc.setProcessChannelMode(QProcess::SeparateChannels);
	proc.start(scannerExe, {bundlePath});
	if (!proc.waitForStarted(3000))
	{
		outError = "Failed to launch VST3 scanner process";
		return false;
	}

	if (!proc.waitForFinished(m_probeTimeoutMs))
	{
		proc.kill();
		proc.waitForFinished(1000);
		outError = "Timed out while scanning VST3 bundle";
		return false;
	}

	if (proc.exitStatus() == QProcess::CrashExit)
	{
		outError = "Crashed while scanning VST3 bundle";
		return false;
	}

	const QByteArray stdoutBytes = proc.readAllStandardOutput();
	const QJsonDocument doc = QJsonDocument::fromJson(stdoutBytes);
	if (proc.exitCode() != 0 || !doc.isObject())
	{
		if (doc.isObject() && doc.object().contains(QStringLiteral("error")))
		{
			outError = doc.object().value(QStringLiteral("error")).toString().toStdString();
		}
		else
		{
			const QByteArray stderrBytes = proc.readAllStandardError().trimmed();
			outError = stderrBytes.isEmpty()
				? ("Scanner exited with code " + std::to_string(proc.exitCode()))
				: stderrBytes.toStdString();
		}
		return false;
	}

	const QJsonObject root = doc.object();
	const std::string resolvedBin = root.value(QStringLiteral("binaryPath")).toString().toStdString();
	const std::string finalBin = resolvedBin.empty() ? binaryPath : resolvedBin;
	const std::string bundleStr = bundlePath.toStdString();

	const QJsonArray arr = root.value(QStringLiteral("plugins")).toArray();
	for (const QJsonValue& v : arr)
	{
		auto info = pluginInfoFromJson(v.toObject(), bundleStr, finalBin);
		if (!info.id.empty() && !info.name.empty())
		{
			outPlugins.push_back(std::move(info));
		}
	}

	return true;
}

void Vst3Manager::scanPlugins(bool clearBlacklistFirst)
{
	loadCache();
	if (clearBlacklistFirst)
	{
		m_blacklist.clear();
		m_bundleCache.clear();
	}

	m_plugins.clear();
	m_batchScanning = true;
	for (const QString& dir : m_searchPaths)
	{
		scanDirectory(dir);
	}
	m_batchScanning = false;

	saveCache();
	emit pluginsChanged();
}

void Vst3Manager::scanDirectory(const QString& dirPath)
{
	loadCache();
	QStringList bundles;
	collectBundlesRecursive(dirPath, 0, bundles);

	const bool wasBatch = m_batchScanning;
	m_batchScanning = true;
	for (const QString& bundle : bundles)
	{
		scanBundle(bundle);
	}
	m_batchScanning = wasBatch;

	if (!m_batchScanning)
	{
		saveCache();
		emit pluginsChanged();
	}
}

void Vst3Manager::scanBundle(const QString& bundlePath)
{
	loadCache();

	const QFileInfo bundleFi(bundlePath);
	if (!bundleFi.exists()) { return; }
	const QString canonicalBundle = bundleFi.canonicalFilePath().isEmpty()
		? bundleFi.absoluteFilePath()
		: bundleFi.canonicalFilePath();
	const std::string bundleKey = canonicalBundle.toStdString();

	const std::string binaryPath = resolveVst3LinuxBinary(bundleKey);
	if (binaryPath.empty())
	{
		return; // Not a compatible Linux VST3 bundle (e.g. Windows/macOS-only bundle)
	}

	const QFileInfo binFi(QString::fromStdString(binaryPath));
	const int64_t mtimeSecs = binFi.lastModified().toSecsSinceEpoch();
	const int64_t fileSize = binFi.size();

	// 1. Check blacklist (skip if unchanged since failure)
	if (auto blIt = m_blacklist.find(bundleKey); blIt != m_blacklist.end())
	{
		if (blIt->second.mtimeSecs == mtimeSecs && blIt->second.fileSize == fileSize)
		{
			return;
		}
		m_blacklist.erase(blIt); // Binary updated — allow re-scan!
	}

	// 2. Check persistent metadata cache
	if (auto cacheIt = m_bundleCache.find(bundleKey); cacheIt != m_bundleCache.end())
	{
		if (cacheIt->second.mtimeSecs == mtimeSecs && cacheIt->second.fileSize == fileSize)
		{
			for (const auto& info : cacheIt->second.plugins)
			{
				m_plugins[info.id] = info;
			}
			if (!m_batchScanning) { emit pluginsChanged(); }
			return;
		}
	}

	// 3. Tier 1: Fast zero-dlopen parse of Contents/Resources/moduleinfo.json
	std::vector<Vst3PluginInfo> discovered;
	bool ok = parseModuleInfoJson(canonicalBundle, binaryPath, discovered);

	// 4. Tier 2: Crash-isolated subprocess probe
	std::string errorMsg;
	if (!ok)
	{
		discovered.clear();
		ok = probeBundleInSubprocess(canonicalBundle, binaryPath, discovered, errorMsg);
	}

	if (!ok)
	{
		Vst3BlacklistEntry bl;
		bl.bundlePath = bundleKey;
		bl.mtimeSecs = mtimeSecs;
		bl.fileSize = fileSize;
		bl.reason = errorMsg.empty() ? "Unknown scan failure" : errorMsg;
		m_blacklist[bundleKey] = std::move(bl);
		m_bundleCache.erase(bundleKey);
		if (!m_batchScanning) { saveCache(); }
		return;
	}

	CachedBundleEntry cacheEntry;
	cacheEntry.mtimeSecs = mtimeSecs;
	cacheEntry.fileSize = fileSize;
	cacheEntry.binaryPath = binaryPath;
	cacheEntry.plugins = discovered;
	m_bundleCache[bundleKey] = std::move(cacheEntry);

	for (auto& info : discovered)
	{
		m_plugins[info.id] = info;
	}

	if (!m_batchScanning)
	{
		saveCache();
		emit pluginsChanged();
	}
}

const Vst3PluginInfo* Vst3Manager::getPluginInfo(const std::string& pluginId) const
{
	auto it = m_plugins.find(pluginId);
	return it != m_plugins.end() ? &it->second : nullptr;
}

void Vst3Manager::clearBlacklist()
{
	loadCache();
	m_blacklist.clear();
	saveCache();
}

std::shared_ptr<Vst3LibraryHandle> Vst3Manager::loadLibrary(const std::string& bundlePath)
{
	if (auto it = m_loadedLibraries.find(bundlePath); it != m_loadedLibraries.end())
	{
		return it->second;
	}

	auto lib = std::make_shared<Vst3LibraryHandle>();
	if (!lib->load(bundlePath))
	{
		return nullptr;
	}
	m_loadedLibraries[bundlePath] = lib;
	return lib;
}

std::unique_ptr<Vst3PluginInstance> Vst3Manager::createInstance(const std::string& pluginId)
{
	const Vst3PluginInfo* info = getPluginInfo(pluginId);
	if (!info) { return nullptr; }

	auto lib = loadLibrary(info->bundlePath);
	if (!lib) { return nullptr; }

	auto inst = std::make_unique<Vst3PluginInstance>(std::move(lib), *info);
	if (!inst->isValid())
	{
		return nullptr;
	}
	return inst;
}

void Vst3Manager::clear()
{
	m_plugins.clear();
	emit pluginsChanged();
}

} // namespace lmms
