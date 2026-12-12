/*
 * Vst3PresetFile.cpp - Read/write Steinberg .vstpreset files and locate VST3 preset folders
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
 * Layout (little-endian), as written by the VST3 SDK's PresetFile:
 *   0  char[4]  'VST3'
 *   4  int32    format version (1)
 *   8  char[32] ASCII class id
 *  40  int64    offset of the chunk list
 *  48  ...      chunk data ('Comp', 'Cont', 'Info')
 *  list: char[4] 'List', int32 count, count x { char[4] id, int64 offset, int64 size }
 */

#include "Vst3PresetFile.h"

#include <cstring>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>

namespace lmms::Vst3PresetFile
{

namespace
{

constexpr size_t HeaderSize = 48;
constexpr size_t ClassIdSize = 32;
constexpr int32_t FormatVersion = 1;

void putBytes(std::vector<uint8_t>& out, const void* src, size_t n)
{
	const auto* p = static_cast<const uint8_t*>(src);
	out.insert(out.end(), p, p + n);
}

template<typename T>
void putLE(std::vector<uint8_t>& out, T value)
{
	for (size_t i = 0; i < sizeof(T); ++i)
	{
		out.push_back(static_cast<uint8_t>((static_cast<uint64_t>(value) >> (8 * i)) & 0xFF));
	}
}

template<typename T>
bool getLE(const std::vector<uint8_t>& in, size_t pos, T& value)
{
	if (pos + sizeof(T) > in.size()) { return false; }
	uint64_t v = 0;
	for (size_t i = 0; i < sizeof(T); ++i)
	{
		v |= static_cast<uint64_t>(in[pos + i]) << (8 * i);
	}
	value = static_cast<T>(v);
	return true;
}

bool chunkIdIs(const std::vector<uint8_t>& in, size_t pos, const char* id)
{
	return pos + 4 <= in.size() && std::memcmp(in.data() + pos, id, 4) == 0;
}

void setError(QString* error, const QString& msg)
{
	if (error) { *error = msg; }
}

} // namespace

std::vector<uint8_t> encode(const Vst3PresetData& data)
{
	struct ChunkEntry { char id[4]; int64_t offset; int64_t size; };
	std::vector<ChunkEntry> entries;

	std::vector<uint8_t> out;
	out.reserve(HeaderSize + data.componentState.size() + data.controllerState.size()
		+ data.metaInfoXml.size() + 128);

	putBytes(out, "VST3", 4);
	putLE<int32_t>(out, FormatVersion);
	char cid[ClassIdSize];
	std::memset(cid, '0', ClassIdSize);
	std::memcpy(cid, data.classId.data(), std::min(ClassIdSize, data.classId.size()));
	putBytes(out, cid, ClassIdSize);
	const size_t listOffsetPos = out.size();
	putLE<int64_t>(out, 0); // patched below

	auto addChunk = [&](const char* id, const void* bytes, size_t size) {
		ChunkEntry e{};
		std::memcpy(e.id, id, 4);
		e.offset = static_cast<int64_t>(out.size());
		e.size = static_cast<int64_t>(size);
		if (size > 0) { putBytes(out, bytes, size); }
		entries.push_back(e);
	};
	addChunk("Comp", data.componentState.data(), data.componentState.size());
	if (!data.controllerState.empty())
	{
		addChunk("Cont", data.controllerState.data(), data.controllerState.size());
	}
	if (!data.metaInfoXml.empty())
	{
		addChunk("Info", data.metaInfoXml.data(), data.metaInfoXml.size());
	}

	const auto listOffset = static_cast<int64_t>(out.size());
	putBytes(out, "List", 4);
	putLE<int32_t>(out, static_cast<int32_t>(entries.size()));
	for (const auto& e : entries)
	{
		putBytes(out, e.id, 4);
		putLE<int64_t>(out, e.offset);
		putLE<int64_t>(out, e.size);
	}
	for (size_t i = 0; i < sizeof(int64_t); ++i)
	{
		out[listOffsetPos + i] = static_cast<uint8_t>((static_cast<uint64_t>(listOffset) >> (8 * i)) & 0xFF);
	}
	return out;
}

bool decode(const std::vector<uint8_t>& bytes, Vst3PresetData& out, QString* error)
{
	out = Vst3PresetData{};
	if (bytes.size() < HeaderSize || !chunkIdIs(bytes, 0, "VST3"))
	{
		setError(error, QStringLiteral("Not a .vstpreset file (missing 'VST3' header)"));
		return false;
	}
	int32_t version = 0;
	getLE(bytes, 4, version);
	out.classId.assign(reinterpret_cast<const char*>(bytes.data() + 8), ClassIdSize);

	int64_t listOffset = 0;
	getLE(bytes, 40, listOffset);
	if (listOffset < static_cast<int64_t>(HeaderSize) || !chunkIdIs(bytes, static_cast<size_t>(listOffset), "List"))
	{
		setError(error, QStringLiteral("Corrupt .vstpreset chunk list"));
		return false;
	}
	int32_t count = 0;
	size_t pos = static_cast<size_t>(listOffset) + 4;
	if (!getLE(bytes, pos, count) || count < 0 || count > 1024)
	{
		setError(error, QStringLiteral("Corrupt .vstpreset chunk count"));
		return false;
	}
	pos += 4;

	bool haveComp = false;
	for (int32_t i = 0; i < count; ++i, pos += 20)
	{
		int64_t offset = 0;
		int64_t size = 0;
		if (pos + 20 > bytes.size() || !getLE(bytes, pos + 4, offset) || !getLE(bytes, pos + 12, size)
			|| offset < 0 || size < 0 || static_cast<uint64_t>(offset) + static_cast<uint64_t>(size) > bytes.size())
		{
			setError(error, QStringLiteral("Corrupt .vstpreset chunk entry"));
			return false;
		}
		const auto first = bytes.begin() + static_cast<std::ptrdiff_t>(offset);
		const auto last = first + static_cast<std::ptrdiff_t>(size);
		if (chunkIdIs(bytes, pos, "Comp")) { out.componentState.assign(first, last); haveComp = true; }
		else if (chunkIdIs(bytes, pos, "Cont")) { out.controllerState.assign(first, last); }
		else if (chunkIdIs(bytes, pos, "Info")) { out.metaInfoXml.assign(first, last); }
	}
	if (!haveComp)
	{
		setError(error, QStringLiteral(".vstpreset has no component state"));
		return false;
	}
	return true;
}

bool write(const QString& filePath, const Vst3PresetData& data, QString* error)
{
	const QFileInfo fi(filePath);
	if (!QDir().mkpath(fi.absolutePath()))
	{
		setError(error, QStringLiteral("Cannot create folder %1").arg(fi.absolutePath()));
		return false;
	}
	QSaveFile file(filePath);
	if (!file.open(QIODevice::WriteOnly))
	{
		setError(error, file.errorString());
		return false;
	}
	const auto bytes = encode(data);
	if (file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<qint64>(bytes.size()))
		!= static_cast<qint64>(bytes.size()))
	{
		setError(error, file.errorString());
		file.cancelWriting();
		return false;
	}
	if (!file.commit())
	{
		setError(error, file.errorString());
		return false;
	}
	return true;
}

bool read(const QString& filePath, Vst3PresetData& out, QString* error)
{
	QFile file(filePath);
	if (!file.open(QIODevice::ReadOnly))
	{
		setError(error, file.errorString());
		return false;
	}
	constexpr qint64 MaxPresetSize = 256LL * 1024 * 1024;
	if (file.size() > MaxPresetSize)
	{
		setError(error, QStringLiteral("Preset file too large"));
		return false;
	}
	const QByteArray raw = file.readAll();
	const std::vector<uint8_t> bytes(raw.begin(), raw.end());
	return decode(bytes, out, error);
}

QString sanitizeName(const QString& name)
{
	QString s;
	s.reserve(name.size());
	for (const QChar c : name)
	{
		if (c == QLatin1Char('/') || c == QLatin1Char('\\') || c.category() == QChar::Other_Control) { s += QLatin1Char('_'); }
		else { s += c; }
	}
	s = s.trimmed();
	while (s.startsWith(QLatin1Char('.'))) { s.remove(0, 1); }
	return s.isEmpty() ? QStringLiteral("Untitled") : s;
}

QString userPresetDir(const QString& vendor, const QString& pluginName)
{
	return QDir::homePath() + QStringLiteral("/.vst3/presets/")
		+ sanitizeName(vendor) + QLatin1Char('/') + sanitizeName(pluginName);
}

QStringList presetSearchDirs(const QString& vendor, const QString& pluginName, const QString& bundlePath)
{
	const QString suffix = QLatin1Char('/') + sanitizeName(vendor) + QLatin1Char('/') + sanitizeName(pluginName);
	QStringList dirs{
		userPresetDir(vendor, pluginName),
		QStringLiteral("/usr/share/vst3/presets") + suffix,
		QStringLiteral("/usr/local/share/vst3/presets") + suffix,
	};
	if (!bundlePath.isEmpty() && QFileInfo(bundlePath).isDir())
	{
		dirs.append(bundlePath + QStringLiteral("/Contents/Resources/presets"));
	}
	return dirs;
}

} // namespace lmms::Vst3PresetFile
