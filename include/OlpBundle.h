/*
 * OlpBundle.h - Self-contained ZIP-based .olp project bundle container
 *
 * Copyright (c) 2026 OpenLoops Studio Contributors
 *
 * This file is part of OpenLoops Studio (forked from LMMS).
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 */

#ifndef OPENLOOPS_OLP_BUNDLE_H
#define OPENLOOPS_OLP_BUNDLE_H

#include <QByteArray>
#include <QString>
#include <vector>

#include "lmms_export.h"

namespace lmms
{

class LMMS_EXPORT OlpBundle
{
public:
	struct ResourceEntry
	{
		QString archivePath; // e.g. "resources/kick.wav"
		QString sourcePath;  // absolute path on disk
	};

	static bool isZipArchive(const QByteArray& data);
	static bool isZipFile(const QString& filePath);

	//! Returns true if absPath points to a bundled/factory SoundFont that should not be packed
	static bool isFactorySoundFontPath(const QString& absPath);

	//! Atomically write a self-contained ZIP-based .olp bundle containing project.xml, manifest.json, and resources/*
	static bool writeBundle(
		const QString& targetFilePath,
		const QByteArray& projectXml,
		const std::vector<ResourceEntry>& resources,
		bool includeCustomSoundFonts,
		QString* errorOut = nullptr);

	//! Read project.xml from a ZIP-based .olp bundle and optionally extract resources/* into extractRootDir
	static bool readBundle(
		const QString& filePath,
		QByteArray& projectXmlOut,
		const QString& extractRootDir = QString(),
		QString* errorOut = nullptr);
};

} // namespace lmms

#endif // OPENLOOPS_OLP_BUNDLE_H
