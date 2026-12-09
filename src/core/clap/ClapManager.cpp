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

#include <cstring>

#include <QDebug>
#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QLibrary>
#include <QStandardPaths>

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
	paths.append("/usr/lib/clap");
	paths.append("/usr/local/lib/clap");
#endif

	paths.removeDuplicates();
	return paths;
}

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
	emit pluginsChanged();
}

void ClapManager::scanPlugins()
{
	m_batchScanning = true;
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
	if (auto it = m_loadedLibraries.find(key); it != m_loadedLibraries.end())
	{
		if (auto existing = it->second.lock())
		{
			return existing;
		}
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

} // namespace lmms
