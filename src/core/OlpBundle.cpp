/*
 * OlpBundle.cpp - Self-contained ZIP-based .olp project bundle container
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

#include "OlpBundle.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>

#include <cstdint>
#include <cstring>
#include <zlib.h>

#include "ConfigManager.h"
#include "lmmsversion.h"

namespace lmms
{

namespace
{

constexpr uint32_t kSigLocalHeader = 0x04034B50u;
constexpr uint32_t kSigCentralDir  = 0x02014B50u;
constexpr uint32_t kSigEndCentral  = 0x06054B50u;
constexpr uint16_t kMethodStore    = 0;
constexpr uint16_t kMethodDeflate  = 8;

inline void appendU16(QByteArray& out, uint16_t v)
{
	char b[2] = { static_cast<char>(v & 0xFFu), static_cast<char>((v >> 8) & 0xFFu) };
	out.append(b, 2);
}

inline void appendU32(QByteArray& out, uint32_t v)
{
	char b[4] = {
		static_cast<char>(v & 0xFFu),
		static_cast<char>((v >> 8) & 0xFFu),
		static_cast<char>((v >> 16) & 0xFFu),
		static_cast<char>((v >> 24) & 0xFFu)
	};
	out.append(b, 4);
}

inline uint16_t readU16(const uchar* p)
{
	return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

inline uint32_t readU32(const uchar* p)
{
	return static_cast<uint32_t>(p[0])
		| (static_cast<uint32_t>(p[1]) << 8)
		| (static_cast<uint32_t>(p[2]) << 16)
		| (static_cast<uint32_t>(p[3]) << 24);
}

bool shouldStoreUncompressed(const QString& archivePath)
{
	const QString ext = QFileInfo(archivePath).suffix().toLower();
	return ext == QStringLiteral("ogg")
		|| ext == QStringLiteral("mp3")
		|| ext == QStringLiteral("flac")
		|| ext == QStringLiteral("sf3")
		|| ext == QStringLiteral("png")
		|| ext == QStringLiteral("jpg")
		|| ext == QStringLiteral("jpeg")
		|| ext == QStringLiteral("zip");
}

bool rawDeflate(const QByteArray& input, QByteArray& output)
{
	z_stream strm{};
	if (deflateInit2(&strm, Z_DEFAULT_COMPRESSION, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY) != Z_OK)
	{
		return false;
	}

	output.resize(static_cast<qsizetype>(deflateBound(&strm, static_cast<uLong>(input.size()))));
	strm.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(input.data()));
	strm.avail_in = static_cast<uInt>(input.size());
	strm.next_out = reinterpret_cast<Bytef*>(output.data());
	strm.avail_out = static_cast<uInt>(output.size());

	const int ret = deflate(&strm, Z_FINISH);
	const auto outSize = static_cast<qsizetype>(strm.total_out);
	deflateEnd(&strm);

	if (ret != Z_STREAM_END)
	{
		return false;
	}
	output.resize(outSize);
	return true;
}

bool rawInflate(const uchar* data, size_t compSize, size_t uncompSize, QByteArray& output)
{
	// Guard against corrupt or crafted ZIP central-directory headers declaring huge uncompressed sizes
	constexpr size_t kMaxEntryBytes = 512ULL * 1024 * 1024;
	if (uncompSize > kMaxEntryBytes || compSize > kMaxEntryBytes)
	{
		return false;
	}

	z_stream strm{};
	if (inflateInit2(&strm, -MAX_WBITS) != Z_OK)
	{
		return false;
	}

	output.resize(static_cast<qsizetype>(uncompSize));
	strm.next_in = const_cast<Bytef*>(data);
	strm.avail_in = static_cast<uInt>(compSize);
	strm.next_out = reinterpret_cast<Bytef*>(output.data());
	strm.avail_out = static_cast<uInt>(output.size());

	const int ret = inflate(&strm, Z_FINISH);
	const auto outSize = static_cast<qsizetype>(strm.total_out);
	inflateEnd(&strm);

	if (ret != Z_STREAM_END)
	{
		return false;
	}
	output.resize(outSize);
	return true;
}

bool isSafeRelativeZipPath(const QString& entryName)
{
	if (entryName.isEmpty() || entryName.startsWith('/') || entryName.startsWith('\\'))
	{
		return false;
	}
	const QString normalized = QString(entryName).replace('\\', '/');
	const QStringList parts = normalized.split('/');
	for (const QString& part : parts)
	{
		if (part == QStringLiteral("..") || part.contains(':'))
		{
			return false;
		}
	}
	return true;
}

struct CentralDirRecord
{
	QByteArray nameUtf8;
	uint16_t method = kMethodStore;
	uint32_t crc = 0;
	uint32_t compSize = 0;
	uint32_t uncompSize = 0;
	uint32_t localHeaderOffset = 0;
};

} // namespace

bool OlpBundle::isZipArchive(const QByteArray& data)
{
	return data.size() >= 4
		&& static_cast<uchar>(data[0]) == 0x50
		&& static_cast<uchar>(data[1]) == 0x4B
		&& static_cast<uchar>(data[2]) == 0x03
		&& static_cast<uchar>(data[3]) == 0x04;
}

bool OlpBundle::isZipFile(const QString& filePath)
{
	QFile f(filePath);
	if (!f.open(QIODevice::ReadOnly))
	{
		return false;
	}
	return isZipArchive(f.read(4));
}

bool OlpBundle::isFactorySoundFontPath(const QString& absPath)
{
	if (absPath.isEmpty())
	{
		return false;
	}

	const QFileInfo fi(absPath);
	const QString fileName = fi.fileName();
	if (fileName.compare(QStringLiteral("FluidR3Mono_GM.sf3"), Qt::CaseInsensitive) == 0
		|| fileName.compare(QStringLiteral("FluidR3_GM.sf2"), Qt::CaseInsensitive) == 0
		|| fileName.compare(QStringLiteral("FluidR3_GM.sf3"), Qt::CaseInsensitive) == 0)
	{
		return true;
	}

	const QString canonical = fi.canonicalFilePath().isEmpty()
		? QDir::cleanPath(fi.absoluteFilePath())
		: fi.canonicalFilePath();

	if (auto* cfg = ConfigManager::inst())
	{
		const QString defSf = cfg->value(QStringLiteral("paths"), QStringLiteral("defaultsf2"));
		if (!defSf.isEmpty())
		{
			const QFileInfo defInfo(defSf);
			const QString defCanon = defInfo.canonicalFilePath().isEmpty()
				? QDir::cleanPath(defInfo.absoluteFilePath())
				: defInfo.canonicalFilePath();
			if (canonical == defCanon)
			{
				return true;
			}
		}

		const QString dataDir = QDir::cleanPath(QFileInfo(cfg->dataDir()).absoluteFilePath());
		if (!dataDir.isEmpty() && canonical.startsWith(dataDir + "/"))
		{
			return true;
		}
	}

	return false;
}

bool OlpBundle::writeBundle(
	const QString& targetFilePath,
	const QByteArray& projectXml,
	const std::vector<ResourceEntry>& resources,
	bool includeCustomSoundFonts,
	QString* errorOut)
{
	QSaveFile out(targetFilePath);
	if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate))
	{
		if (errorOut) { *errorOut = QStringLiteral("Could not open %1 for writing.").arg(targetFilePath); }
		return false;
	}

	std::vector<CentralDirRecord> records;
	uint32_t currentOffset = 0;

	auto writeEntry = [&](const QString& archivePath, const QByteArray& rawBytes) -> bool {
		const QByteArray nameUtf8 = archivePath.toUtf8();
		const uint32_t crc = static_cast<uint32_t>(
			crc32(0L, reinterpret_cast<const Bytef*>(rawBytes.constData()), static_cast<uInt>(rawBytes.size())));

		uint16_t method = kMethodStore;
		QByteArray payload = rawBytes;
		if (!rawBytes.isEmpty() && !shouldStoreUncompressed(archivePath))
		{
			QByteArray deflated;
			if (rawDeflate(rawBytes, deflated) && deflated.size() < rawBytes.size())
			{
				method = kMethodDeflate;
				payload = std::move(deflated);
			}
		}

		QByteArray header;
		header.reserve(30 + nameUtf8.size());
		appendU32(header, kSigLocalHeader);
		appendU16(header, 20);      // version needed to extract (2.0)
		appendU16(header, 0x0800u); // UTF-8 filename flag
		appendU16(header, method);
		appendU16(header, 0);       // mod time
		appendU16(header, 0);       // mod date
		appendU32(header, crc);
		appendU32(header, static_cast<uint32_t>(payload.size()));
		appendU32(header, static_cast<uint32_t>(rawBytes.size()));
		appendU16(header, static_cast<uint16_t>(nameUtf8.size()));
		appendU16(header, 0);       // extra len
		header.append(nameUtf8);

		if (out.write(header) != header.size() || out.write(payload) != payload.size())
		{
			if (errorOut) { *errorOut = QStringLiteral("Failed while writing entry %1.").arg(archivePath); }
			return false;
		}

		CentralDirRecord rec;
		rec.nameUtf8 = nameUtf8;
		rec.method = method;
		rec.crc = crc;
		rec.compSize = static_cast<uint32_t>(payload.size());
		rec.uncompSize = static_cast<uint32_t>(rawBytes.size());
		rec.localHeaderOffset = currentOffset;
		records.push_back(std::move(rec));

		currentOffset += static_cast<uint32_t>(header.size() + payload.size());
		return true;
	};

	// 1. project.xml
	if (!writeEntry(QStringLiteral("project.xml"), projectXml))
	{
		out.cancelWriting();
		return false;
	}

	// 2. resources/*
	QJsonArray resList;
	for (const auto& entry : resources)
	{
		QFile rf(entry.sourcePath);
		if (!rf.open(QIODevice::ReadOnly))
		{
			if (errorOut)
			{
				*errorOut = QStringLiteral("Failed to read resource file: %1").arg(entry.sourcePath);
			}
			out.cancelWriting();
			return false;
		}
		const QByteArray bytes = rf.readAll();
		if (!writeEntry(entry.archivePath, bytes))
		{
			out.cancelWriting();
			return false;
		}
		resList.append(entry.archivePath);
	}

	// 3. manifest.json
	QJsonObject manifest;
	manifest.insert(QStringLiteral("format"), QStringLiteral("openloops-project-bundle"));
	manifest.insert(QStringLiteral("version"), 1);
	manifest.insert(QStringLiteral("creator"), QStringLiteral("OpenLoops Studio"));
	manifest.insert(QStringLiteral("creatorVersion"), QStringLiteral(LMMS_VERSION));
	manifest.insert(QStringLiteral("createdUtc"), QDateTime::currentDateTimeUtc().toString(Qt::ISODate));
	manifest.insert(QStringLiteral("includeCustomSoundFonts"), includeCustomSoundFonts);
	manifest.insert(QStringLiteral("resources"), resList);

	if (!writeEntry(QStringLiteral("manifest.json"), QJsonDocument(manifest).toJson(QJsonDocument::Indented)))
	{
		out.cancelWriting();
		return false;
	}

	// 4. Central Directory
	const uint32_t cdOffset = currentOffset;
	QByteArray cd;
	for (const auto& rec : records)
	{
		appendU32(cd, kSigCentralDir);
		appendU16(cd, 20);      // version made by
		appendU16(cd, 20);      // version needed
		appendU16(cd, 0x0800u); // UTF-8 flag
		appendU16(cd, rec.method);
		appendU16(cd, 0);       // mod time
		appendU16(cd, 0);       // mod date
		appendU32(cd, rec.crc);
		appendU32(cd, rec.compSize);
		appendU32(cd, rec.uncompSize);
		appendU16(cd, static_cast<uint16_t>(rec.nameUtf8.size()));
		appendU16(cd, 0);       // extra len
		appendU16(cd, 0);       // comment len
		appendU16(cd, 0);       // disk number
		appendU16(cd, 0);       // internal attrs
		appendU32(cd, 0);       // external attrs
		appendU32(cd, rec.localHeaderOffset);
		cd.append(rec.nameUtf8);
	}

	if (out.write(cd) != cd.size())
	{
		if (errorOut) { *errorOut = QStringLiteral("Failed writing ZIP central directory."); }
		out.cancelWriting();
		return false;
	}

	// 5. End of Central Directory Record (EOCD)
	QByteArray eocd;
	eocd.reserve(22);
	appendU32(eocd, kSigEndCentral);
	appendU16(eocd, 0); // disk number
	appendU16(eocd, 0); // start disk
	appendU16(eocd, static_cast<uint16_t>(records.size()));
	appendU16(eocd, static_cast<uint16_t>(records.size()));
	appendU32(eocd, static_cast<uint32_t>(cd.size()));
	appendU32(eocd, cdOffset);
	appendU16(eocd, 0); // comment len

	if (out.write(eocd) != eocd.size() || !out.commit())
	{
		if (errorOut) { *errorOut = QStringLiteral("Failed committing .olp bundle file."); }
		return false;
	}
	return true;
}

bool OlpBundle::readBundle(
	const QString& filePath,
	QByteArray& projectXmlOut,
	const QString& extractRootDir,
	QString* errorOut)
{
	QFile f(filePath);
	if (!f.open(QIODevice::ReadOnly))
	{
		if (errorOut) { *errorOut = QStringLiteral("Could not open %1 for reading.").arg(filePath); }
		return false;
	}
	const QByteArray bytes = f.readAll();
	if (!isZipArchive(bytes) || bytes.size() < 22)
	{
		if (errorOut) { *errorOut = QStringLiteral("File is not a valid .olp ZIP bundle."); }
		return false;
	}

	const auto* raw = reinterpret_cast<const uchar*>(bytes.constData());
	const size_t totalSize = static_cast<size_t>(bytes.size());

	// Locate End of Central Directory record (search backwards up to 65KB comment window)
	const size_t minEocdPos = totalSize > 65557 ? (totalSize - 65557) : 0;
	size_t eocdPos = totalSize;
	for (size_t pos = totalSize - 22; pos >= minEocdPos; --pos)
	{
		if (readU32(raw + pos) == kSigEndCentral)
		{
			eocdPos = pos;
			break;
		}
		if (pos == 0) { break; }
	}
	if (eocdPos == totalSize)
	{
		if (errorOut) { *errorOut = QStringLiteral("Corrupt .olp bundle: missing ZIP EOCD."); }
		return false;
	}

	const uint16_t totalEntries = readU16(raw + eocdPos + 10);
	const uint32_t cdSize = readU32(raw + eocdPos + 12);
	const uint32_t cdOffset = readU32(raw + eocdPos + 16);
	if (static_cast<size_t>(cdOffset) + static_cast<size_t>(cdSize) > eocdPos)
	{
		if (errorOut) { *errorOut = QStringLiteral("Corrupt .olp bundle: central directory out of bounds."); }
		return false;
	}

	bool foundProjectXml = false;
	size_t cdPos = cdOffset;
	for (uint16_t i = 0; i < totalEntries; ++i)
	{
		if (cdPos + 46 > static_cast<size_t>(cdOffset) + static_cast<size_t>(cdSize)
			|| readU32(raw + cdPos) != kSigCentralDir)
		{
			if (errorOut) { *errorOut = QStringLiteral("Corrupt .olp bundle: invalid central directory entry."); }
			return false;
		}

		const uint16_t method = readU16(raw + cdPos + 10);
		const uint32_t expectedCrc = readU32(raw + cdPos + 16);
		const uint32_t compSize = readU32(raw + cdPos + 20);
		const uint32_t uncompSize = readU32(raw + cdPos + 24);
		const uint16_t nameLen = readU16(raw + cdPos + 28);
		const uint16_t extraLen = readU16(raw + cdPos + 30);
		const uint16_t commentLen = readU16(raw + cdPos + 32);
		const uint32_t localOffset = readU32(raw + cdPos + 42);

		if (cdPos + 46 + nameLen + extraLen + commentLen > totalSize)
		{
			if (errorOut) { *errorOut = QStringLiteral("Corrupt .olp bundle: truncated central directory."); }
			return false;
		}

		const QString entryName = QString::fromUtf8(reinterpret_cast<const char*>(raw + cdPos + 46), nameLen);
		cdPos += 46 + nameLen + extraLen + commentLen;

		if (!isSafeRelativeZipPath(entryName))
		{
			continue; // Skip unsafe paths
		}
		if (entryName.endsWith('/'))
		{
			continue; // Directory placeholder
		}

		const bool isProjectXml = (entryName == QStringLiteral("project.xml"));
		const bool shouldExtractResource = !extractRootDir.isEmpty() && entryName.startsWith(QStringLiteral("resources/"));
		if (!isProjectXml && !shouldExtractResource)
		{
			continue;
		}

		if (static_cast<size_t>(localOffset) + 30 > totalSize
			|| readU32(raw + localOffset) != kSigLocalHeader)
		{
			if (errorOut) { *errorOut = QStringLiteral("Corrupt .olp bundle: invalid local header."); }
			return false;
		}

		const uint16_t lNameLen = readU16(raw + localOffset + 26);
		const uint16_t lExtraLen = readU16(raw + localOffset + 28);
		const size_t dataOffset = static_cast<size_t>(localOffset) + 30 + lNameLen + lExtraLen;
		if (dataOffset + compSize > totalSize)
		{
			if (errorOut) { *errorOut = QStringLiteral("Corrupt .olp bundle: truncated entry payload."); }
			return false;
		}

		QByteArray extracted;
		if (method == kMethodStore)
		{
			extracted = QByteArray(reinterpret_cast<const char*>(raw + dataOffset), static_cast<qsizetype>(compSize));
		}
		else if (method == kMethodDeflate)
		{
			if (!rawInflate(raw + dataOffset, compSize, uncompSize, extracted))
			{
				if (errorOut) { *errorOut = QStringLiteral("Failed to decompress entry %1.").arg(entryName); }
				return false;
			}
		}
		else
		{
			if (errorOut) { *errorOut = QStringLiteral("Unsupported ZIP compression method %1.").arg(method); }
			return false;
		}

		const uint32_t actualCrc = static_cast<uint32_t>(
			crc32(0L, reinterpret_cast<const Bytef*>(extracted.constData()), static_cast<uInt>(extracted.size())));
		if (actualCrc != expectedCrc)
		{
			if (errorOut) { *errorOut = QStringLiteral("CRC mismatch on entry %1.").arg(entryName); }
			return false;
		}

		if (isProjectXml)
		{
			projectXmlOut = std::move(extracted);
			foundProjectXml = true;
		}
		else if (shouldExtractResource)
		{
			const QString outPath = QDir(extractRootDir).filePath(entryName);
			QDir().mkpath(QFileInfo(outPath).path());
			QFile rf(outPath);
			if (!rf.open(QIODevice::WriteOnly | QIODevice::Truncate) || rf.write(extracted) != extracted.size())
			{
				if (errorOut) { *errorOut = QStringLiteral("Failed to extract resource %1.").arg(entryName); }
				return false;
			}
		}
	}

	if (!foundProjectXml)
	{
		if (errorOut) { *errorOut = QStringLiteral("Invalid .olp bundle: missing project.xml."); }
		return false;
	}
	return true;
}

} // namespace lmms
