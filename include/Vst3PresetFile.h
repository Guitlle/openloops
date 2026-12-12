/*
 * Vst3PresetFile.h - Read/write Steinberg .vstpreset files and locate VST3 preset folders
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

#ifndef OPENLOOPS_VST3_PRESET_FILE_H
#define OPENLOOPS_VST3_PRESET_FILE_H

#include <cstdint>
#include <string>
#include <vector>

#include <QString>
#include <QStringList>

#include "lmms_export.h"

namespace lmms
{

//! Contents of a .vstpreset file (Steinberg preset format: 'VST3' header + chunk list)
struct LMMS_EXPORT Vst3PresetData
{
	std::string classId;                     //!< 32-char hex processor class id
	std::vector<uint8_t> componentState;     //!< 'Comp' chunk (IComponent::getState)
	std::vector<uint8_t> controllerState;    //!< 'Cont' chunk (IEditController::getState), optional
	std::string metaInfoXml;                 //!< 'Info' chunk (MetaInfo XML), optional
};

namespace Vst3PresetFile
{

constexpr const char* Extension = "vstpreset";

//! Serialize preset data to the standard .vstpreset binary layout
LMMS_EXPORT std::vector<uint8_t> encode(const Vst3PresetData& data);
//! Parse a .vstpreset byte buffer; returns false (with error) on malformed input
LMMS_EXPORT bool decode(const std::vector<uint8_t>& bytes, Vst3PresetData& out, QString* error = nullptr);

LMMS_EXPORT bool write(const QString& filePath, const Vst3PresetData& data, QString* error = nullptr);
LMMS_EXPORT bool read(const QString& filePath, Vst3PresetData& out, QString* error = nullptr);

//! Filesystem-safe preset / folder name ("/" and control characters removed)
LMMS_EXPORT QString sanitizeName(const QString& name);

//! User preset folder per VST3 spec: ~/.vst3/presets/<Vendor>/<Plugin>
LMMS_EXPORT QString userPresetDir(const QString& vendor, const QString& pluginName);

//! All folders searched for presets, user folder first:
//! ~/.vst3/presets, /usr/share/vst3/presets, /usr/local/share/vst3/presets (each
//! /<Vendor>/<Plugin>) plus the bundle's Contents/Resources/presets folder
LMMS_EXPORT QStringList presetSearchDirs(const QString& vendor, const QString& pluginName, const QString& bundlePath);

} // namespace Vst3PresetFile

} // namespace lmms

#endif // OPENLOOPS_VST3_PRESET_FILE_H
