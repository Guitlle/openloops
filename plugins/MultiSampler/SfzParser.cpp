/*
 * SfzParser.cpp - SFZ v1/v2 Parser, Acoustic Starter Kit Builder, Auto-Mapper & Exporter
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

#include "SfzParser.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <vector>

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QRegularExpression>
#include <QTextStream>

#include "PathUtil.h"
#include "SampleDecoder.h"

namespace lmms
{

namespace
{

QString stripCommentsKeepLines(const QString& text)
{
	QString out;
	out.reserve(text.size());
	const int n = text.size();
	bool inBlock = false;

	for (int i = 0; i < n; ++i)
	{
		const QChar c = text[i];
		if (inBlock)
		{
			if (c == QLatin1Char('*') && i + 1 < n && text[i + 1] == QLatin1Char('/'))
			{
				inBlock = false;
				++i;
			}
			else if (c == QLatin1Char('\n'))
			{
				out.append(c);
			}
			continue;
		}

		if (c == QLatin1Char('/') && i + 1 < n && text[i + 1] == QLatin1Char('*'))
		{
			inBlock = true;
			++i;
			continue;
		}
		if (c == QLatin1Char('/') && i + 1 < n && text[i + 1] == QLatin1Char('/'))
		{
			while (i < n && text[i] != QLatin1Char('\n'))
			{
				++i;
			}
			if (i < n) { out.append(QLatin1Char('\n')); }
			continue;
		}
		out.append(c);
	}
	return out;
}

QString expandDefines(const QString& s, const QHash<QString, QString>& defines, const QStringList& sortedKeys)
{
	if (sortedKeys.isEmpty() || !s.contains(QLatin1Char('$'))) { return s; }
	QString out = s;
	for (const QString& k : sortedKeys)
	{
		if (out.contains(k))
		{
			out.replace(k, defines.value(k));
		}
	}
	return out;
}

QString resolveRelativeFileCaseInsensitive(const QString& dirPath, const QString& relPath)
{
	QString normalized = relPath;
	normalized.replace(QLatin1Char('\\'), QLatin1Char('/'));
	while (normalized.startsWith(QLatin1Char('/')))
	{
		normalized.remove(0, 1);
	}
	if (normalized.isEmpty()) { return QString(); }

	const QString direct = QDir(dirPath).filePath(normalized);
	if (QFileInfo::exists(direct) && QFileInfo(direct).isFile())
	{
		return QFileInfo(direct).canonicalFilePath();
	}

	// Extension fallback (.flac / .ogg / .wav / .aiff) when packs transcode samples
	const QFileInfo directFi(direct);
	const QString baseNoExt = directFi.path() + QLatin1Char('/') + directFi.completeBaseName();
	static constexpr const char* kFallbackExts[] = {".flac", ".ogg", ".wav", ".aiff", ".aif"};
	for (const char* ext : kFallbackExts)
	{
		const QString cand = baseNoExt + QLatin1String(ext);
		if (QFileInfo::exists(cand) && QFileInfo(cand).isFile())
		{
			return QFileInfo(cand).canonicalFilePath();
		}
	}

	// Component-wise case-insensitive directory walk
	const QStringList parts = normalized.split(QLatin1Char('/'), Qt::SkipEmptyParts);
	QString cur = dirPath;
	for (int pIdx = 0; pIdx < parts.size(); ++pIdx)
	{
		const QString& seg = parts[pIdx];
		if (seg == QStringLiteral(".")) { continue; }
		if (seg == QStringLiteral(".."))
		{
			QDir d(cur);
			if (!d.cdUp()) { return QString(); }
			cur = d.absolutePath();
			continue;
		}
		QDir d(cur);
		const QString exact = d.filePath(seg);
		if (QFileInfo::exists(exact))
		{
			cur = exact;
			continue;
		}
		const auto entries = d.entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot);
		bool matched = false;
		for (const QFileInfo& e : entries)
		{
			if (e.fileName().compare(seg, Qt::CaseInsensitive) == 0)
			{
				cur = e.absoluteFilePath();
				matched = true;
				break;
			}
		}
		if (!matched && pIdx == parts.size() - 1)
		{
			// Last segment: match stem with alternate audio extension case-insensitively
			const QString targetStem = QFileInfo(seg).completeBaseName();
			for (const QFileInfo& e : entries)
			{
				if (!e.isFile()) { continue; }
				if (e.completeBaseName().compare(targetStem, Qt::CaseInsensitive) == 0)
				{
					const QString suf = QLatin1Char('.') + e.suffix().toLower();
					for (const char* ext : kFallbackExts)
					{
						if (suf == QLatin1String(ext))
						{
							cur = e.absoluteFilePath();
							matched = true;
							break;
						}
					}
					if (matched) { break; }
				}
			}
		}
		if (!matched) { return QString(); }
	}
	return (QFileInfo::exists(cur) && QFileInfo(cur).isFile()) ? QFileInfo(cur).canonicalFilePath() : QString();
}

void preprocessSfzRecursive(
	const QString& rawText,
	const QString& currentDir,
	const QString& rootDir,
	QHash<QString, QString>& defines,
	QStringList& sortedDefineKeys,
	QString& outExpanded,
	int depth)
{
	if (depth > 16) { return; }

	const QString clean = stripCommentsKeepLines(rawText);
	const QStringList lines = clean.split(QLatin1Char('\n'));

	static const QRegularExpression kDefineRe(QStringLiteral("^#define\\s+(\\$[A-Za-z0-9_]+)\\s+(.*)$"));
	static const QRegularExpression kIncludeRe(QStringLiteral("#include\\s+[\"']([^\"']+)[\"']"));

	for (const QString& rawLine : lines)
	{
		const QString trimmed = rawLine.trimmed();
		if (trimmed.isEmpty())
		{
			outExpanded.append(QLatin1Char('\n'));
			continue;
		}

		if (trimmed.startsWith(QStringLiteral("#define"), Qt::CaseInsensitive))
		{
			const auto m = kDefineRe.match(trimmed);
			if (m.hasMatch())
			{
				const QString key = m.captured(1);
				const QString val = expandDefines(m.captured(2).trimmed(), defines, sortedDefineKeys);
				const bool isNew = !defines.contains(key);
				defines.insert(key, val);
				if (isNew)
				{
					sortedDefineKeys.append(key);
					std::sort(sortedDefineKeys.begin(), sortedDefineKeys.end(), [](const QString& a, const QString& b) {
						return a.size() > b.size();
					});
				}
			}
			continue;
		}

		// Handle zero, one, or multiple inline #include directives on the same line (e.g. Salamander)
		int cursor = 0;
		auto it = kIncludeRe.globalMatch(rawLine);
		if (!it.hasNext())
		{
			outExpanded.append(expandDefines(rawLine, defines, sortedDefineKeys));
			outExpanded.append(QLatin1Char('\n'));
			continue;
		}

		while (it.hasNext())
		{
			const auto m = it.next();
			if (m.capturedStart() > cursor)
			{
				outExpanded.append(expandDefines(rawLine.mid(cursor, m.capturedStart() - cursor), defines, sortedDefineKeys));
				outExpanded.append(QLatin1Char(' '));
			}

			QString incRel = expandDefines(m.captured(1).trimmed(), defines, sortedDefineKeys);
			QString resolved = resolveRelativeFileCaseInsensitive(currentDir, incRel);
			if (resolved.isEmpty() && currentDir != rootDir)
			{
				resolved = resolveRelativeFileCaseInsensitive(rootDir, incRel);
			}
			if (!resolved.isEmpty())
			{
				QFile incFile(resolved);
				if (incFile.open(QIODevice::ReadOnly))
				{
					const QString incText = QString::fromUtf8(incFile.readAll());
					outExpanded.append(QLatin1Char('\n'));
					preprocessSfzRecursive(
						incText,
						QFileInfo(resolved).absolutePath(),
						rootDir,
						defines,
						sortedDefineKeys,
						outExpanded,
						depth + 1);
					outExpanded.append(QLatin1Char('\n'));
				}
			}
			cursor = m.capturedEnd();
		}
		if (cursor < rawLine.size())
		{
			outExpanded.append(expandDefines(rawLine.mid(cursor), defines, sortedDefineKeys));
		}
		outExpanded.append(QLatin1Char('\n'));
	}
}

struct ParsedRegionSpec
{
	QString sampleRel;
	MultiSamplerRegion reg;
	bool hasSample = false;
	bool loopModeExplicit = false;
};

int parseCcIndex(const QString& name, const QString& prefix)
{
	if (!name.startsWith(prefix)) { return -1; }
	bool ok = false;
	const int cc = name.mid(prefix.size()).toInt(&ok);
	return (ok && cc >= 0 && cc <= 127) ? cc : -1;
}

void addOrUpdateCcGate(MultiSamplerRegion& r, int cc, bool isLo, int val)
{
	const uint8_t clamped = static_cast<uint8_t>(std::clamp(val, 0, 127));
	for (auto& g : r.ccGates)
	{
		if (g.cc == cc || g.cc < 0)
		{
			if (g.cc < 0)
			{
				g.cc = static_cast<int16_t>(cc);
				g.lo = 0;
				g.hi = 127;
			}
			if (isLo) { g.lo = clamped; }
			else { g.hi = clamped; }
			return;
		}
	}
}

void applyOpcodeToRegion(ParsedRegionSpec& spec, const QString& keyLower, const QString& val)
{
	auto& r = spec.reg;
	bool ok = false;

	if (keyLower == QStringLiteral("sample"))
	{
		spec.sampleRel = val;
		spec.hasSample = !val.isEmpty();
	}
	else if (keyLower == QStringLiteral("key"))
	{
		const int n = SfzParser::parseMidiNote(val);
		if (n >= 0) { r.lokey = r.hikey = r.pitchKeycenter = n; }
	}
	else if (keyLower == QStringLiteral("lokey"))
	{
		const int n = SfzParser::parseMidiNote(val);
		if (n >= 0) { r.lokey = n; }
	}
	else if (keyLower == QStringLiteral("hikey"))
	{
		const int n = SfzParser::parseMidiNote(val);
		if (n >= 0) { r.hikey = n; }
	}
	else if (keyLower == QStringLiteral("pitch_keycenter"))
	{
		const int n = SfzParser::parseMidiNote(val);
		if (n >= 0) { r.pitchKeycenter = n; }
	}
	else if (keyLower == QStringLiteral("lovel"))
	{
		const int v = val.toInt(&ok);
		if (ok) { r.lovel = std::clamp(v, 0, 127); }
	}
	else if (keyLower == QStringLiteral("hivel"))
	{
		const int v = val.toInt(&ok);
		if (ok) { r.hivel = std::clamp(v, 0, 127); }
	}
	else if (keyLower == QStringLiteral("seq_length"))
	{
		const int v = val.toInt(&ok);
		if (ok) { r.seqLength = std::max(1, v); }
	}
	else if (keyLower == QStringLiteral("seq_position"))
	{
		const int v = val.toInt(&ok);
		if (ok) { r.seqPosition = std::max(1, v); }
	}
	else if (keyLower == QStringLiteral("lorand"))
	{
		const float v = val.toFloat(&ok);
		if (ok) { r.lorand = std::clamp(v, 0.0f, 1.0f); }
	}
	else if (keyLower == QStringLiteral("hirand"))
	{
		const float v = val.toFloat(&ok);
		if (ok) { r.hirand = std::clamp(v, 0.0f, 1.0f); }
	}
	else if (keyLower == QStringLiteral("group"))
	{
		const int v = val.toInt(&ok);
		if (ok) { r.group = std::max(0, v); }
	}
	else if (keyLower == QStringLiteral("off_by") || keyLower == QStringLiteral("offby"))
	{
		const int v = val.toInt(&ok);
		if (ok) { r.offBy = std::max(0, v); }
	}
	else if (keyLower == QStringLiteral("off_mode"))
	{
		r.offModeFast = (val.compare(QStringLiteral("normal"), Qt::CaseInsensitive) != 0);
	}
	else if (keyLower == QStringLiteral("note_polyphony"))
	{
		const int v = val.toInt(&ok);
		if (ok) { r.notePolyphony = std::max(0, v); }
	}
	else if (keyLower == QStringLiteral("trigger"))
	{
		r.trigger = (val.compare(QStringLiteral("release"), Qt::CaseInsensitive) == 0
			|| val.compare(QStringLiteral("release_key"), Qt::CaseInsensitive) == 0)
			? SfzTriggerMode::Release
			: SfzTriggerMode::Attack;
	}
	else if (keyLower == QStringLiteral("loop_mode"))
	{
		spec.loopModeExplicit = true;
		const QString vl = val.toLower();
		if (vl == QStringLiteral("one_shot")) { r.loopMode = SfzLoopMode::OneShot; }
		else if (vl == QStringLiteral("loop_continuous")) { r.loopMode = SfzLoopMode::LoopContinuous; }
		else if (vl == QStringLiteral("loop_sustain")) { r.loopMode = SfzLoopMode::LoopSustain; }
		else { r.loopMode = SfzLoopMode::NoLoop; }
	}
	else if (keyLower == QStringLiteral("offset"))
	{
		const int v = val.toInt(&ok);
		if (ok) { r.offset = std::max(0, v); }
	}
	else if (keyLower == QStringLiteral("loop_start"))
	{
		const int v = val.toInt(&ok);
		if (ok) { r.loopStart = std::max(0, v); }
	}
	else if (keyLower == QStringLiteral("loop_end"))
	{
		const int v = val.toInt(&ok);
		if (ok) { r.loopEnd = std::max(0, v); }
	}
	else if (keyLower == QStringLiteral("end"))
	{
		const int v = val.toInt(&ok);
		if (ok) { r.sampleEnd = std::max(0, v); }
	}
	else if (keyLower == QStringLiteral("volume"))
	{
		const float v = val.toFloat(&ok);
		if (ok) { r.volumeDb = std::clamp(v, -60.0f, 24.0f); }
	}
	else if (keyLower == QStringLiteral("pan"))
	{
		const float v = val.toFloat(&ok);
		if (ok) { r.pan = std::clamp(v, -100.0f, 100.0f); }
	}
	else if (keyLower == QStringLiteral("tune"))
	{
		const float v = val.toFloat(&ok);
		if (ok) { r.tuneCents = std::clamp(v, -1200.0f, 1200.0f); }
	}
	else if (keyLower == QStringLiteral("transpose"))
	{
		const float v = val.toFloat(&ok);
		if (ok) { r.transposeSemis = std::clamp(v, -48.0f, 48.0f); }
	}
	else if (keyLower == QStringLiteral("pitch_keytrack"))
	{
		const float v = val.toFloat(&ok);
		if (ok) { r.pitchKeytrack = std::clamp(v, 0.0f, 200.0f); }
	}
	else if (keyLower == QStringLiteral("amp_veltrack"))
	{
		const float v = val.toFloat(&ok);
		if (ok) { r.ampVeltrack = std::clamp(v, 0.0f, 100.0f); }
	}
	else if (keyLower == QStringLiteral("ampeg_attack"))
	{
		const float v = val.toFloat(&ok);
		if (ok) { r.ampegAttack = std::clamp(v, 0.0f, 10.0f); }
	}
	else if (keyLower == QStringLiteral("ampeg_hold"))
	{
		const float v = val.toFloat(&ok);
		if (ok) { r.ampegHold = std::clamp(v, 0.0f, 20.0f); }
	}
	else if (keyLower == QStringLiteral("ampeg_decay"))
	{
		const float v = val.toFloat(&ok);
		if (ok) { r.ampegDecay = std::clamp(v, 0.0f, 200.0f); }
	}
	else if (keyLower == QStringLiteral("ampeg_sustain"))
	{
		const float v = val.toFloat(&ok);
		if (ok) { r.ampegSustain = std::clamp(v, 0.0f, 100.0f); }
	}
	else if (keyLower == QStringLiteral("ampeg_release"))
	{
		const float v = val.toFloat(&ok);
		if (ok) { r.ampegRelease = std::clamp(v, 0.002f, 20.0f); }
	}
	else if (keyLower == QStringLiteral("cutoff"))
	{
		const float v = val.toFloat(&ok);
		if (ok) { r.cutoffHz = std::clamp(v, 40.0f, 20000.0f); }
	}
	else if (keyLower == QStringLiteral("resonance"))
	{
		const float v = val.toFloat(&ok);
		if (ok) { r.resonance = std::clamp(v / 24.0f, 0.0f, 0.9f); }
	}
	else if (keyLower == QStringLiteral("sw_last"))
	{
		const int n = SfzParser::parseMidiNote(val);
		if (n >= 0) { r.swLast = n; }
	}
	else if (const int locc = parseCcIndex(keyLower, QStringLiteral("locc")); locc >= 0)
	{
		const int v = val.toInt(&ok);
		if (ok) { addOrUpdateCcGate(r, locc, true, v); }
	}
	else if (const int hicc = parseCcIndex(keyLower, QStringLiteral("hicc")); hicc >= 0)
	{
		const int v = val.toInt(&ok);
		if (ok) { addOrUpdateCcGate(r, hicc, false, v); }
	}
}

DrumPiece refineDrumPieceClassification(int midiKey, const QString& sampleRel)
{
	const QString lower = sampleRel.toLower();
	if (midiKey == 39)
	{
		if (lower.contains(QStringLiteral("snare"))) { return DrumPiece::Snare; }
		return DrumPiece::Perc;
	}
	if (lower.contains(QStringLiteral("kick")) || lower.contains(QStringLiteral("bassdrum")))
	{
		return DrumPiece::Kick;
	}
	if (lower.contains(QStringLiteral("sidestick")) || lower.contains(QStringLiteral("stickshot"))
		|| lower.contains(QStringLiteral("crossstick")))
	{
		return (midiKey == 37 || lower.contains(QStringLiteral("37-"))) ? DrumPiece::Rim : classifyDrumPiece(midiKey);
	}
	if (lower.contains(QStringLiteral("hihat")) || lower.contains(QStringLiteral("_hh_"))
		|| lower.contains(QStringLiteral("rockhat")) || lower.contains(QStringLiteral("zhat")))
	{
		return DrumPiece::HiHat;
	}
	if (lower.contains(QStringLiteral("snare")))
	{
		return DrumPiece::Snare;
	}
	if (lower.contains(QStringLiteral("crash")) || lower.contains(QStringLiteral("splash"))
		|| lower.contains(QStringLiteral("china")))
	{
		return (midiKey == 52 || midiKey == 57 || midiKey == 58) ? DrumPiece::CrashR : DrumPiece::CrashL;
	}
	if (lower.contains(QStringLiteral("ride")))
	{
		return DrumPiece::Ride;
	}
	if (lower.contains(QStringLiteral("floortom")) || lower.contains(QStringLiteral("floor_tom"))
		|| lower.contains(QStringLiteral("floor tom")))
	{
		return DrumPiece::FloorTom;
	}
	if (lower.contains(QStringLiteral("rototom")))
	{
		return DrumPiece::Perc;
	}
	return classifyDrumPiece(midiKey);
}

bool loadDecodedSampleIntoPatch(
	MultiSamplerPatch& patch,
	QStringList* outSamplePaths,
	QHash<QString, int>& cache,
	const QString& absFilePath,
	int& outIndex)
{
	const QString key = QFileInfo(absFilePath).canonicalFilePath();
	const QString lookupKey = key.isEmpty() ? absFilePath : key;
	auto it = cache.constFind(lookupKey);
	if (it != cache.constEnd())
	{
		outIndex = it.value();
		return true;
	}

	auto samp = SfzParser::decodeSampleFile(absFilePath);
	if (!samp) { return false; }

	outIndex = static_cast<int>(patch.samples.size());
	patch.samples.push_back(std::move(samp));
	cache.insert(lookupKey, outIndex);
	if (outSamplePaths) { outSamplePaths->append(absFilePath); }
	return true;
}

QString resolveFactoryDrumSample(const QString& filename)
{
	const QString prefixed = QStringLiteral("factorysample:drums/") + filename;
	const QString absFromConfig = PathUtil::toAbsolute(prefixed);
	if (QFileInfo::exists(absFromConfig)) { return absFromConfig; }

	const QStringList roots = {
		QDir::currentPath(),
		QCoreApplication::applicationDirPath(),
		QCoreApplication::applicationDirPath() + QStringLiteral("/.."),
		QCoreApplication::applicationDirPath() + QStringLiteral("/../..")
	};
	for (const QString& r : roots)
	{
		const QString cand = QDir(r).filePath(QStringLiteral("data/samples/drums/") + filename);
		if (QFileInfo::exists(cand)) { return QFileInfo(cand).absoluteFilePath(); }
		const QString candUp = QDir(r).filePath(QStringLiteral("../data/samples/drums/") + filename);
		if (QFileInfo::exists(candUp)) { return QFileInfo(candUp).absoluteFilePath(); }
	}
	return QString();
}

} // namespace

std::shared_ptr<const MultiSamplerSample> SfzParser::decodeSampleFile(const QString& absFilePath)
{
	auto decoded = SampleDecoder::decode(absFilePath);
	if (!decoded || decoded->data.empty()) { return nullptr; }

	auto samp = std::make_shared<MultiSamplerSample>();
	samp->numFrames = static_cast<int>(decoded->data.size());
	samp->sampleRate = (decoded->sampleRate > 0) ? static_cast<double>(decoded->sampleRate) : 44100.0;
	samp->name = QFileInfo(absFilePath).fileName().toStdString();
	samp->pcm.resize(static_cast<size_t>(samp->numFrames) * 2);

	for (int i = 0; i < samp->numFrames; ++i)
	{
		const float l = std::clamp(decoded->data[static_cast<size_t>(i)][0], -1.0f, 1.0f);
		const float r = std::clamp(decoded->data[static_cast<size_t>(i)][1], -1.0f, 1.0f);
		samp->pcm[static_cast<size_t>(i) * 2] = static_cast<int16_t>(std::lround(l * 32767.0f));
		samp->pcm[static_cast<size_t>(i) * 2 + 1] = static_cast<int16_t>(std::lround(r * 32767.0f));
	}

	const QString suf = QFileInfo(absFilePath).suffix().toLower();
	if (suf == QStringLiteral("wav") || suf == QStringLiteral("flac")
		|| suf == QStringLiteral("aiff") || suf == QStringLiteral("aif"))
	{
		if (const auto loops = SampleDecoder::readLoopPoints(absFilePath))
		{
			samp->embeddedLoopStart = loops->first;
			samp->embeddedLoopEnd = loops->second;
		}
	}
	return samp;
}

int SfzParser::detectSampleKeyHint(const QString& filePath, bool* outIsDrumHint)
{
	if (outIsDrumHint) { *outIsDrumHint = false; }
	const QString base = QFileInfo(filePath).completeBaseName();
	static const QRegularExpression kNoteTokenRe(QStringLiteral("(?:^|[ _\\-])([A-Ga-g][#bB]?-?[0-9])(?:$|[ _\\-.])"));
	const auto nm = kNoteTokenRe.match(base);
	if (nm.hasMatch())
	{
		const int key = parseMidiNote(nm.captured(1));
		if (key >= 0) { return key; }
	}

	const QString low = base.toLower();
	int dk = -1;
	if (low.contains(QStringLiteral("kick")) || low.contains(QStringLiteral("bassdrum"))) { dk = 36; }
	else if (low.contains(QStringLiteral("rim")) || low.contains(QStringLiteral("sidestick"))) { dk = 37; }
	else if (low.contains(QStringLiteral("snare"))) { dk = 38; }
	else if (low.contains(QStringLiteral("clap"))) { dk = 39; }
	else if (low.contains(QStringLiteral("open")) && low.contains(QStringLiteral("hat"))) { dk = 46; }
	else if (low.contains(QStringLiteral("pedal")) && low.contains(QStringLiteral("hat"))) { dk = 44; }
	else if (low.contains(QStringLiteral("hat")) || low.contains(QStringLiteral("hihat"))) { dk = 42; }
	else if (low.contains(QStringLiteral("crash"))) { dk = 49; }
	else if (low.contains(QStringLiteral("ride"))) { dk = 51; }
	else if (low.contains(QStringLiteral("floor")) && low.contains(QStringLiteral("tom"))) { dk = 41; }
	else if (low.contains(QStringLiteral("hi")) && low.contains(QStringLiteral("tom"))) { dk = 48; }
	else if (low.contains(QStringLiteral("tom"))) { dk = 45; }
	else if (low.contains(QStringLiteral("shaker"))) { dk = 82; }

	if (dk >= 0 && outIsDrumHint) { *outIsDrumHint = true; }
	return dk;
}

int SfzParser::parseMidiNote(const QString& token)
{
	const QString t = token.trimmed();
	if (t.isEmpty()) { return -1; }
	bool ok = false;
	const int numeric = t.toInt(&ok);
	if (ok) { return std::clamp(numeric, 0, 127); }

	static const QRegularExpression kNoteRe(QStringLiteral("^([a-gA-G])([#bB]?)(-?\\d+)$"));
	const auto m = kNoteRe.match(t);
	if (!m.hasMatch()) { return -1; }

	const QChar letter = m.captured(1).toLower()[0];
	int base = 0;
	switch (letter.unicode())
	{
	case 'c': base = 0; break;
	case 'd': base = 2; break;
	case 'e': base = 4; break;
	case 'f': base = 5; break;
	case 'g': base = 7; break;
	case 'a': base = 9; break;
	case 'b': base = 11; break;
	default: return -1;
	}
	const QString acc = m.captured(2);
	if (acc == QStringLiteral("#")) { ++base; }
	else if (acc.compare(QStringLiteral("b"), Qt::CaseInsensitive) == 0) { --base; }

	const int oct = m.captured(3).toInt(&ok);
	if (!ok) { return -1; }
	return std::clamp((oct + 1) * 12 + base, 0, 127);
}

QString SfzParser::formatMidiNote(int midiNote)
{
	static constexpr const char* kNames[12] = {
		"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"
	};
	const int c = std::clamp(midiNote, 0, 127);
	return QStringLiteral("%1%2").arg(QLatin1String(kNames[c % 12])).arg((c / 12) - 1);
}

std::shared_ptr<MultiSamplerPatch> SfzParser::parseFile(
	const QString& sfzPath,
	QString* errorOut,
	QStringList* outSamplePaths)
{
	const QString absPath = PathUtil::toAbsolute(sfzPath);
	QFile f(absPath);
	if (!f.open(QIODevice::ReadOnly))
	{
		if (errorOut) { *errorOut = QStringLiteral("Failed to open SFZ file: %1").arg(sfzPath); }
		return nullptr;
	}
	const QString text = QString::fromUtf8(f.readAll());
	const QFileInfo fi(absPath);
	return parseText(text, fi.absolutePath(), fi.completeBaseName(), errorOut, outSamplePaths);
}

std::shared_ptr<MultiSamplerPatch> SfzParser::parseText(
	const QString& sfzText,
	const QString& baseDir,
	const QString& patchName,
	QString* errorOut,
	QStringList* outSamplePaths)
{
	QHash<QString, QString> defines;
	QStringList sortedDefineKeys;
	QString expanded;
	expanded.reserve(sfzText.size() * 2);
	preprocessSfzRecursive(sfzText, baseDir, baseDir, defines, sortedDefineKeys, expanded, 0);

	auto patch = std::make_shared<MultiSamplerPatch>();
	patch->defaultCc.fill(0);
	patch->defaultCc[7] = 127;
	patch->defaultCc[10] = 64;
	patch->name = patchName.toStdString();

	QString defaultPath;
	ParsedRegionSpec globalSpec;
	ParsedRegionSpec masterSpec;
	ParsedRegionSpec groupSpec;
	ParsedRegionSpec regionSpec;

	enum class Section { None, Control, Global, Master, Group, Region, Ignore };
	Section sec = Section::None;
	std::vector<ParsedRegionSpec> pendingRegions;

	auto flushRegion = [&]() {
		if (sec == Section::Region && regionSpec.hasSample)
		{
			pendingRegions.push_back(regionSpec);
		}
	};

	const int len = expanded.size();
	int i = 0;
	while (i < len)
	{
		while (i < len && expanded[i].isSpace()) { ++i; }
		if (i >= len) { break; }

		// Section tag <...>
		if (expanded[i] == QLatin1Char('<'))
		{
			const int closeIdx = expanded.indexOf(QLatin1Char('>'), i + 1);
			if (closeIdx > i)
			{
				const QString tag = expanded.mid(i + 1, closeIdx - i - 1).trimmed().toLower();
				flushRegion();
				if (tag == QStringLiteral("control"))
				{
					sec = Section::Control;
				}
				else if (tag == QStringLiteral("global"))
				{
					sec = Section::Global;
					globalSpec = ParsedRegionSpec{};
					masterSpec = globalSpec;
					groupSpec = globalSpec;
				}
				else if (tag == QStringLiteral("master"))
				{
					sec = Section::Master;
					masterSpec = globalSpec;
					groupSpec = masterSpec;
				}
				else if (tag == QStringLiteral("group"))
				{
					sec = Section::Group;
					groupSpec = masterSpec;
				}
				else if (tag == QStringLiteral("region"))
				{
					sec = Section::Region;
					regionSpec = groupSpec;
				}
				else
				{
					sec = Section::Ignore;
				}
				i = closeIdx + 1;
				continue;
			}
			// Unclosed '<' — skip it so the parser always makes forward progress
			++i;
			continue;
		}

		// Parse key=value opcode
		int eqIdx = i;
		while (eqIdx < len && expanded[eqIdx] != QLatin1Char('=') && !expanded[eqIdx].isSpace()
			&& expanded[eqIdx] != QLatin1Char('<'))
		{
			++eqIdx;
		}
		if (eqIdx >= len || expanded[eqIdx] != QLatin1Char('='))
		{
			while (i < len && !expanded[i].isSpace() && expanded[i] != QLatin1Char('<')) { ++i; }
			continue;
		}

		const QString opKey = expanded.mid(i, eqIdx - i).trimmed().toLower();
		i = eqIdx + 1;

		QString opVal;
		if (opKey == QStringLiteral("sample") || opKey == QStringLiteral("default_path")
			|| opKey == QStringLiteral("region_label") || opKey == QStringLiteral("group_label")
			|| opKey == QStringLiteral("master_label") || opKey == QStringLiteral("sw_label"))
		{
			// Allow spaces inside sample paths / labels until EOL, <header>, or next key=
			const int startPos = i;
			while (i < len && expanded[i] != QLatin1Char('\n') && expanded[i] != QLatin1Char('\r')
				&& expanded[i] != QLatin1Char('<'))
			{
				if (expanded[i].isSpace())
				{
					int look = i;
					while (look < len && (expanded[look] == QLatin1Char(' ') || expanded[look] == QLatin1Char('\t')))
					{
						++look;
					}
					if (look < len && (expanded[look] == QLatin1Char('\n') || expanded[look] == QLatin1Char('\r')
						|| expanded[look] == QLatin1Char('<')))
					{
						break;
					}
					// Check if look starts an identifier followed by '='
					int kEnd = look;
					while (kEnd < len && (expanded[kEnd].isLetterOrNumber() || expanded[kEnd] == QLatin1Char('_')))
					{
						++kEnd;
					}
					if (kEnd > look && kEnd < len && expanded[kEnd] == QLatin1Char('='))
					{
						break;
					}
				}
				++i;
			}
			opVal = expanded.mid(startPos, i - startPos).trimmed();
		}
		else
		{
			const int startPos = i;
			while (i < len && !expanded[i].isSpace() && expanded[i] != QLatin1Char('<'))
			{
				++i;
			}
			opVal = expanded.mid(startPos, i - startPos).trimmed();
		}

		if (sec == Section::Control)
		{
			if (opKey == QStringLiteral("default_path"))
			{
				defaultPath = opVal;
				defaultPath.replace(QLatin1Char('\\'), QLatin1Char('/'));
				if (!defaultPath.isEmpty() && !defaultPath.endsWith(QLatin1Char('/')))
				{
					defaultPath.append(QLatin1Char('/'));
				}
			}
			else if (const int cc = parseCcIndex(opKey, QStringLiteral("set_cc")); cc >= 0)
			{
				patch->defaultCc[static_cast<size_t>(cc)] = static_cast<uint8_t>(std::clamp(opVal.toInt(), 0, 127));
			}
			else if (const int hdcc = parseCcIndex(opKey, QStringLiteral("set_hdcc")); hdcc >= 0)
			{
				const int v = static_cast<int>(std::lround(std::clamp(opVal.toFloat(), 0.0f, 1.0f) * 127.0f));
				patch->defaultCc[static_cast<size_t>(hdcc)] = static_cast<uint8_t>(v);
			}
		}
		else if (sec == Section::Global)
		{
			if (opKey == QStringLiteral("sw_lokey")) { patch->swLokey = parseMidiNote(opVal); }
			else if (opKey == QStringLiteral("sw_hikey")) { patch->swHikey = parseMidiNote(opVal); }
			else if (opKey == QStringLiteral("sw_default")) { patch->swDefault = parseMidiNote(opVal); }
			else
			{
				applyOpcodeToRegion(globalSpec, opKey, opVal);
				masterSpec = globalSpec;
				groupSpec = globalSpec;
			}
		}
		else if (sec == Section::Master)
		{
			applyOpcodeToRegion(masterSpec, opKey, opVal);
			groupSpec = masterSpec;
		}
		else if (sec == Section::Group)
		{
			applyOpcodeToRegion(groupSpec, opKey, opVal);
		}
		else if (sec == Section::Region)
		{
			applyOpcodeToRegion(regionSpec, opKey, opVal);
		}
	}
	flushRegion();

	if (pendingRegions.empty())
	{
		if (errorOut) { *errorOut = QStringLiteral("No <region> definitions found in SFZ"); }
		return nullptr;
	}

	QHash<QString, int> sampleCache;
	if (outSamplePaths) { outSamplePaths->clear(); }

	int singleKeyRegions = 0;
	int oneShotCount = 0;
	for (auto& spec : pendingRegions)
	{
		QString rel = spec.sampleRel;
		rel.replace(QLatin1Char('\\'), QLatin1Char('/'));
		if (rel.startsWith(QLatin1Char('*'))) { continue; } // Built-in waveforms like *sine skipped gracefully

		QString resolved;
		if (!defaultPath.isEmpty())
		{
			resolved = resolveRelativeFileCaseInsensitive(baseDir, defaultPath + rel);
		}
		if (resolved.isEmpty())
		{
			resolved = resolveRelativeFileCaseInsensitive(baseDir, rel);
		}
		if (resolved.isEmpty()) { continue; }

		int sampIdx = -1;
		if (!loadDecodedSampleIntoPatch(*patch, outSamplePaths, sampleCache, resolved, sampIdx))
		{
			continue;
		}

		MultiSamplerRegion reg = spec.reg;
		reg.sampleIndex = sampIdx;
		if (reg.hikey < reg.lokey) { std::swap(reg.lokey, reg.hikey); }
		if (reg.hivel < reg.lovel) { std::swap(reg.lovel, reg.hivel); }
		reg.drumPiece = static_cast<uint8_t>(refineDrumPieceClassification(reg.lokey, rel));

		for (const auto& g : reg.ccGates)
		{
			if (g.cc == 4) { patch->hasExplicitCc4 = true; }
		}
		if (reg.lokey == reg.hikey) { ++singleKeyRegions; }
		if (reg.loopMode == SfzLoopMode::OneShot) { ++oneShotCount; }

		patch->regions.push_back(reg);
	}

	if (patch->regions.empty())
	{
		if (errorOut)
		{
			*errorOut = QStringLiteral("Could not decode any audio samples referenced by %1").arg(patchName);
		}
		return nullptr;
	}

	const QString nameLow = patchName.toLower();
	const bool nameLooksDrum = nameLow.contains(QStringLiteral("drum"))
		|| nameLow.contains(QStringLiteral("kit"))
		|| nameLow.contains(QStringLiteral("perc"))
		|| nameLow.contains(QStringLiteral("pearl"))
		|| nameLow.contains(QStringLiteral("zeppelin"))
		|| nameLow.contains(QStringLiteral("snare"))
		|| nameLow.contains(QStringLiteral("cymbal"));
	const int nRegs = static_cast<int>(patch->regions.size());
	patch->isDrumKit = nameLooksDrum
		|| (singleKeyRegions * 10 >= nRegs * 6)
		|| (oneShotCount * 10 >= nRegs * 7);

	// Non-GM drum kits (e.g., AVL Drumkits) map key 48 to a Hi-Hat swish and put the primary rack tom
	// on key 45 (12"/14" Tom) with tom 2 / edge on key 47. If no region was classified as HiTom yet,
	// promote the primary MidTom key (preferring non-edge center hits such as key 45) to HiTom.
	if (patch->isDrumKit)
	{
		bool hasHiTom = false;
		int bestMidTomKey = -1;
		bool bestMidTomIsCenter = false;
		for (const auto& r : patch->regions)
		{
			if (r.drumPiece == static_cast<uint8_t>(DrumPiece::HiTom))
			{
				hasHiTom = true;
				break;
			}
			if (r.drumPiece == static_cast<uint8_t>(DrumPiece::MidTom))
			{
				const int k = r.lokey;
				bool isCenter = true;
				if (r.sampleIndex >= 0 && r.sampleIndex < static_cast<int>(patch->samples.size())
					&& patch->samples[static_cast<size_t>(r.sampleIndex)])
				{
					const auto& nm = patch->samples[static_cast<size_t>(r.sampleIndex)]->name;
					isCenter = (nm.find("Edge") == std::string::npos && nm.find("edge") == std::string::npos
						&& nm.find("Tom2") == std::string::npos && nm.find("tom2") == std::string::npos);
				}
				if (bestMidTomKey < 0 || (isCenter && !bestMidTomIsCenter)
					|| (isCenter == bestMidTomIsCenter && k < bestMidTomKey))
				{
					bestMidTomKey = k;
					bestMidTomIsCenter = isCenter;
				}
			}
		}
		if (!hasHiTom && bestMidTomKey >= 0)
		{
			for (auto& r : patch->regions)
			{
				if (r.drumPiece == static_cast<uint8_t>(DrumPiece::MidTom) && r.lokey == bestMidTomKey)
				{
					r.drumPiece = static_cast<uint8_t>(DrumPiece::HiTom);
				}
			}
		}
	}

	patch->buildKeyIndex();
	return patch;
}

std::shared_ptr<MultiSamplerPatch> SfzParser::buildStarterAcousticKit(QStringList* outSamplePaths)
{
	auto patch = std::make_shared<MultiSamplerPatch>();
	patch->defaultCc.fill(0);
	patch->defaultCc[7] = 127;
	patch->defaultCc[10] = 64;
	patch->isDrumKit = true;
	patch->hasExplicitCc4 = false;
	patch->name = "OpenLoops Acoustic Starter Kit";

	struct StarterEntry
	{
		int key;
		int lovel;
		int hivel;
		const char* file;
		float pan;
		float volDb;
		float tuneCents;
		int group;
		int offBy;
		DrumPiece piece;
	};

	static constexpr StarterEntry kEntries[] = {
		// Kick (multi-velocity blend: warm punchy bassdrum_acoustic01 + woody low bassdrum_acoustic02)
		{36, 1,   72,  "bassdrum_acoustic02.ogg", 0.0f,  -1.5f,  0.0f, 0, 0, DrumPiece::Kick},
		{36, 73,  127, "bassdrum_acoustic01.ogg", 0.0f,   1.0f,  0.0f, 0, 0, DrumPiece::Kick},
		{35, 1,   127, "bassdrum_acoustic02.ogg", 0.0f,   0.0f, -80.0f, 0, 0, DrumPiece::Kick},

		// Sidestick / Rim
		{37, 1,   127, "sidestick01.ogg",        -14.0f,  0.0f,  0.0f, 0, 0, DrumPiece::Rim},

		// Snare (3-velocity layered acoustic snare + rimshot on 40)
		{38, 1,   54,  "snare07.ogg",            -10.0f, -3.0f, -20.0f, 0, 0, DrumPiece::Snare},
		{38, 55,  102, "snare_acoustic01.ogg",   -10.0f,  0.5f,   0.0f, 0, 0, DrumPiece::Snare},
		{38, 103, 127, "snare_rim01.ogg",        -10.0f,  1.0f,   0.0f, 0, 0, DrumPiece::Snare},
		{40, 1,   127, "snare_rim01.ogg",        -10.0f,  1.5f,   0.0f, 0, 0, DrumPiece::Snare},
		{39, 1,   127, "clap02.ogg",              12.0f, -2.0f,   0.0f, 0, 0, DrumPiece::Perc},

		// Hi-Hat with Choke Group (Closed/Pedal group=1 chokes Open offBy=1)
		{42, 1,   65,  "hihat_closed03.ogg",     -32.0f, -1.5f,  0.0f, 1, 1, DrumPiece::HiHat},
		{42, 66,  127, "hihat_closed02.ogg",     -32.0f,  0.0f,  0.0f, 1, 1, DrumPiece::HiHat},
		{44, 1,   127, "hihat_foot_pedal01.ogg", -32.0f, -0.5f,  0.0f, 1, 1, DrumPiece::HiHat},
		{46, 1,   127, "hihat_opened02.ogg",     -32.0f,  0.0f,  0.0f, 2, 1, DrumPiece::HiHat},

		// Toms spread naturally left -> right (drummer perspective)
		{48, 1,   127, "tom02.ogg",              -18.0f,  0.0f, 180.0f, 0, 0, DrumPiece::HiTom},
		{50, 1,   127, "tom02.ogg",              -24.0f,  0.0f, 350.0f, 0, 0, DrumPiece::HiTom},
		{47, 1,   127, "tom03.ogg",               10.0f,  0.0f,   0.0f, 0, 0, DrumPiece::MidTom},
		{45, 1,   127, "tom04.ogg",               18.0f,  0.0f,   0.0f, 0, 0, DrumPiece::MidTom},
		{43, 1,   127, "tom05.ogg",               34.0f,  0.5f,   0.0f, 0, 0, DrumPiece::FloorTom},
		{41, 1,   127, "tom05.ogg",               38.0f,  0.5f,-220.0f, 0, 0, DrumPiece::FloorTom},

		// Crash & Ride Cymbals
		{49, 1,   127, "crash02.ogg",            -48.0f, -1.0f,   0.0f, 0, 0, DrumPiece::CrashL},
		{55, 1,   127, "crash01.ogg",            -40.0f, -1.5f, 350.0f, 0, 0, DrumPiece::CrashL},
		{57, 1,   127, "crash01.ogg",             48.0f, -1.0f, -80.0f, 0, 0, DrumPiece::CrashR},
		{51, 1,   85,  "ride02.ogg",              36.0f, -1.5f,   0.0f, 0, 0, DrumPiece::Ride},
		{51, 86,  127, "ride01.ogg",              36.0f, -0.5f,   0.0f, 0, 0, DrumPiece::Ride},
		{53, 1,   127, "ride01.ogg",              36.0f,  0.5f, 240.0f, 0, 0, DrumPiece::Ride},
		{59, 1,   127, "ride02.ogg",              38.0f,  0.0f,-120.0f, 0, 0, DrumPiece::Ride},

		// Shaker
		{82, 1,   127, "shaker02.ogg",            26.0f, -2.5f,   0.0f, 0, 0, DrumPiece::Perc},
	};

	QHash<QString, int> sampleCache;
	if (outSamplePaths) { outSamplePaths->clear(); }

	for (const auto& e : kEntries)
	{
		const QString path = resolveFactoryDrumSample(QLatin1String(e.file));
		if (path.isEmpty()) { continue; }
		int sampIdx = -1;
		if (!loadDecodedSampleIntoPatch(*patch, outSamplePaths, sampleCache, path, sampIdx))
		{
			continue;
		}
		const auto& samp = *patch->samples[static_cast<size_t>(sampIdx)];
		int onsetOffset = 0;
		const int maxScan = std::min(samp.numFrames, 1024);
		for (int f = 0; f < maxScan; ++f)
		{
			const int aL = std::abs(static_cast<int>(samp.pcm[static_cast<size_t>(f) * 2]));
			const int aR = std::abs(static_cast<int>(samp.pcm[static_cast<size_t>(f) * 2 + 1]));
			if (std::max(aL, aR) > 160) // ~-46 dBFS
			{
				onsetOffset = std::max(0, f - 4);
				break;
			}
		}

		MultiSamplerRegion r;
		r.sampleIndex = sampIdx;
		r.offset = onsetOffset;
		r.lokey = r.hikey = r.pitchKeycenter = e.key;
		r.lovel = e.lovel;
		r.hivel = e.hivel;
		r.group = e.group;
		r.offBy = e.offBy;
		r.offModeFast = true;
		r.loopMode = SfzLoopMode::OneShot;
		r.pan = e.pan;
		r.volumeDb = e.volDb;
		r.tuneCents = e.tuneCents;
		r.ampegAttack = 0.001f;
		r.ampegRelease = 0.35f;
		r.drumPiece = static_cast<uint8_t>(e.piece);
		patch->regions.push_back(r);
	}

	if (patch->regions.empty()) { return nullptr; }
	patch->buildKeyIndex();
	return patch;
}

std::shared_ptr<MultiSamplerPatch> SfzParser::buildFromSampleFiles(
	const QStringList& filePaths,
	QString* errorOut,
	QStringList* outSamplePaths)
{
	if (filePaths.isEmpty())
	{
		if (errorOut) { *errorOut = QStringLiteral("No audio files provided"); }
		return nullptr;
	}

	struct Item
	{
		QString absPath;
		int key = -1;
		int velLayer = 1;
		int rr = 1;
		bool drumHint = false;
	};

	static const QRegularExpression kNoteTokenRe(QStringLiteral("(?:^|[ _\\-])([A-Ga-g][#bB]?-?[0-9])(?:$|[ _\\-.])"));
	static const QRegularExpression kVelTokenRe(QStringLiteral("(?:^|[ _\\-])(?:v|vl|vel)(\\d+)(?:$|[ _\\-.])"), QRegularExpression::CaseInsensitiveOption);
	static const QRegularExpression kRrTokenRe(QStringLiteral("(?:^|[ _\\-])rr(\\d+)(?:$|[ _\\-.])"), QRegularExpression::CaseInsensitiveOption);

	auto detectDrumKey = [](const QString& lowerName) -> int {
		if (lowerName.contains(QStringLiteral("kick")) || lowerName.contains(QStringLiteral("bassdrum"))) { return 36; }
		if (lowerName.contains(QStringLiteral("rim")) || lowerName.contains(QStringLiteral("sidestick"))) { return 37; }
		if (lowerName.contains(QStringLiteral("snare"))) { return 38; }
		if (lowerName.contains(QStringLiteral("clap"))) { return 39; }
		if (lowerName.contains(QStringLiteral("open")) && lowerName.contains(QStringLiteral("hat"))) { return 46; }
		if (lowerName.contains(QStringLiteral("pedal")) && lowerName.contains(QStringLiteral("hat"))) { return 44; }
		if (lowerName.contains(QStringLiteral("hat")) || lowerName.contains(QStringLiteral("hihat"))) { return 42; }
		if (lowerName.contains(QStringLiteral("crash"))) { return 49; }
		if (lowerName.contains(QStringLiteral("ride"))) { return 51; }
		if (lowerName.contains(QStringLiteral("tom"))) { return 45; }
		if (lowerName.contains(QStringLiteral("shaker"))) { return 82; }
		return -1;
	};

	std::vector<Item> items;
	int drumHits = 0;
	for (const QString& fp : filePaths)
	{
		const QString abs = PathUtil::toAbsolute(fp);
		const QFileInfo fi(abs);
		if (!fi.exists() || !fi.isFile()) { continue; }
		const QString base = fi.completeBaseName();
		const QString low = base.toLower();

		Item it;
		it.absPath = abs;
		const auto nm = kNoteTokenRe.match(base);
		if (nm.hasMatch())
		{
			it.key = parseMidiNote(nm.captured(1));
		}
		if (it.key < 0)
		{
			it.key = detectDrumKey(low);
			if (it.key >= 0)
			{
				it.drumHint = true;
				++drumHits;
			}
		}
		const auto vm = kVelTokenRe.match(base);
		if (vm.hasMatch()) { it.velLayer = std::max(1, vm.captured(1).toInt()); }
		const auto rm = kRrTokenRe.match(base);
		if (rm.hasMatch()) { it.rr = std::max(1, rm.captured(1).toInt()); }
		items.push_back(std::move(it));
	}

	if (items.empty())
	{
		if (errorOut) { *errorOut = QStringLiteral("No readable audio files found"); }
		return nullptr;
	}

	// Sort deterministically & assign fallback chromatic notes starting at C3 (48) if needed
	int nextAutoKey = 48;
	for (auto& it : items)
	{
		if (it.key < 0)
		{
			it.key = std::min(127, nextAutoKey++);
		}
	}

	auto patch = std::make_shared<MultiSamplerPatch>();
	patch->defaultCc.fill(0);
	patch->defaultCc[7] = 127;
	patch->defaultCc[10] = 64;
	patch->isDrumKit = (drumHits * 2 >= static_cast<int>(items.size()));
	patch->name = (items.size() == 1)
		? QFileInfo(items[0].absPath).completeBaseName().toStdString()
		: QFileInfo(items[0].absPath).dir().dirName().toStdString();

	QHash<QString, int> sampleCache;
	if (outSamplePaths) { outSamplePaths->clear(); }

	// Group items by key -> split velocities & round-robins cleanly
	std::map<int, std::vector<Item>> byKey;
	for (const auto& it : items) { byKey[it.key].push_back(it); }

	std::vector<int> uniqueKeys;
	uniqueKeys.reserve(byKey.size());
	for (const auto& [k, _] : byKey) { uniqueKeys.push_back(k); }

	for (size_t kIdx = 0; kIdx < uniqueKeys.size(); ++kIdx)
	{
		const int center = uniqueKeys[kIdx];
		int lo = center;
		int hi = center;
		if (!patch->isDrumKit)
		{
			if (uniqueKeys.size() == 1)
			{
				lo = 0;
				hi = 127;
			}
			else
			{
				lo = (kIdx == 0) ? 0 : ((uniqueKeys[kIdx - 1] + center) / 2 + 1);
				hi = (kIdx + 1 == uniqueKeys.size()) ? 127 : ((center + uniqueKeys[kIdx + 1]) / 2);
				lo = std::clamp(lo, 0, center);
				hi = std::clamp(hi, center, 127);
			}
		}

		// Group by velLayer inside key
		std::map<int, std::vector<Item>> byVel;
		for (const auto& it : byKey[center]) { byVel[it.velLayer].push_back(it); }
		const int numVel = static_cast<int>(byVel.size());
		int velIdx = 0;
		for (const auto& [_, rrList] : byVel)
		{
			const int clampedLo = (velIdx == 0) ? 1 : (velIdx * 128) / numVel;
			const int clampedHi = (velIdx + 1 == numVel) ? 127 : ((velIdx + 1) * 128) / numVel - 1;

			const int numRr = static_cast<int>(rrList.size());
			for (int rIdx = 0; rIdx < numRr; ++rIdx)
			{
				int sampIdx = -1;
				if (!loadDecodedSampleIntoPatch(*patch, outSamplePaths, sampleCache, rrList[rIdx].absPath, sampIdx))
				{
					continue;
				}
				MultiSamplerRegion reg;
				reg.sampleIndex = sampIdx;
				reg.lokey = lo;
				reg.hikey = hi;
				reg.pitchKeycenter = center;
				reg.lovel = std::clamp(clampedLo, 1, 127);
				reg.hivel = std::clamp(clampedHi, reg.lovel, 127);
				reg.seqLength = std::max(1, numRr);
				reg.seqPosition = rIdx + 1;
				reg.loopMode = patch->isDrumKit ? SfzLoopMode::OneShot : SfzLoopMode::NoLoop;
				reg.drumPiece = static_cast<uint8_t>(refineDrumPieceClassification(center, rrList[rIdx].absPath));
				if (patch->isDrumKit && (center == 42 || center == 44))
				{
					reg.group = 1;
					reg.offBy = 1;
				}
				else if (patch->isDrumKit && center == 46)
				{
					reg.group = 2;
					reg.offBy = 1;
				}
				patch->regions.push_back(reg);
			}
			++velIdx;
		}
	}

	if (patch->regions.empty()) { return nullptr; }
	patch->buildKeyIndex();
	return patch;
}

bool SfzParser::exportSfz(
	const MultiSamplerPatch& patch,
	const QStringList& samplePaths,
	const QString& outSfzPath,
	QString* errorOut)
{
	if (patch.regions.empty())
	{
		if (errorOut) { *errorOut = QStringLiteral("Cannot export an empty patch with 0 zones"); }
		return false;
	}

	QFile f(outSfzPath);
	if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text))
	{
		if (errorOut) { *errorOut = QStringLiteral("Cannot open %1 for writing").arg(outSfzPath); }
		return false;
	}

	const QDir outDir = QFileInfo(outSfzPath).absoluteDir();
	QTextStream ts(&f);
	ts << "// Exported by OpenLoops Studio MultiSampler\n";
	if (!patch.name.empty())
	{
		ts << "// Patch: " << QString::fromStdString(patch.name) << "\n";
	}
	ts << "\n<global>\n";
	if (patch.isDrumKit) { ts << "loop_mode=one_shot\n"; }

	for (const auto& r : patch.regions)
	{
		if (r.sampleIndex < 0 || r.sampleIndex >= samplePaths.size()) { continue; }
		const QString absSample = samplePaths.at(r.sampleIndex);
		QString relSample = outDir.relativeFilePath(absSample);
		relSample.replace(QLatin1Char('\\'), QLatin1Char('/'));

		ts << "\n<region>\n";
		ts << "sample=" << relSample << "\n";
		if (r.lokey == r.hikey && r.lokey == r.pitchKeycenter)
		{
			ts << "key=" << r.lokey << "\n";
		}
		else
		{
			ts << "lokey=" << r.lokey << " hikey=" << r.hikey
			   << " pitch_keycenter=" << r.pitchKeycenter << "\n";
		}
		if (r.lovel > 0 || r.hivel < 127)
		{
			ts << "lovel=" << r.lovel << " hivel=" << r.hivel << "\n";
		}
		if (r.seqLength > 1)
		{
			ts << "seq_length=" << r.seqLength << " seq_position=" << r.seqPosition << "\n";
		}
		if (r.trigger == SfzTriggerMode::Release) { ts << "trigger=release\n"; }
		if (r.group > 0) { ts << "group=" << r.group << "\n"; }
		if (r.offBy > 0)
		{
			ts << "off_by=" << r.offBy << "\n";
			if (!r.offModeFast) { ts << "off_mode=normal\n"; }
		}
		if (r.notePolyphony > 0) { ts << "note_polyphony=" << r.notePolyphony << "\n"; }
		if (r.loopMode == SfzLoopMode::NoLoop && patch.isDrumKit) { ts << "loop_mode=no_loop\n"; }
		else if (r.loopMode == SfzLoopMode::OneShot && !patch.isDrumKit) { ts << "loop_mode=one_shot\n"; }
		else if (r.loopMode == SfzLoopMode::LoopContinuous) { ts << "loop_mode=loop_continuous\n"; }
		else if (r.loopMode == SfzLoopMode::LoopSustain) { ts << "loop_mode=loop_sustain\n"; }
		if (r.loopStart >= 0 && r.loopEnd > r.loopStart)
		{
			ts << "loop_start=" << r.loopStart << " loop_end=" << r.loopEnd << "\n";
		}
		if (r.offset > 0) { ts << "offset=" << r.offset << "\n"; }
		if (r.sampleEnd > 0) { ts << "end=" << r.sampleEnd << "\n"; }
		if (std::abs(r.volumeDb) > 0.01f) { ts << "volume=" << r.volumeDb << "\n"; }
		if (std::abs(r.pan) > 0.01f) { ts << "pan=" << r.pan << "\n"; }
		if (std::abs(r.tuneCents) > 0.01f) { ts << "tune=" << r.tuneCents << "\n"; }
		if (std::abs(r.transposeSemis) > 0.01f) { ts << "transpose=" << r.transposeSemis << "\n"; }
		if (std::abs(r.pitchKeytrack - 100.0f) > 0.1f) { ts << "pitch_keytrack=" << r.pitchKeytrack << "\n"; }
		if (std::abs(r.ampVeltrack - 100.0f) > 0.1f) { ts << "amp_veltrack=" << r.ampVeltrack << "\n"; }
		if (r.ampegAttack > 0.002f) { ts << "ampeg_attack=" << r.ampegAttack << "\n"; }
		if (r.ampegHold > 0.001f) { ts << "ampeg_hold=" << r.ampegHold << "\n"; }
		if (r.ampegDecay > 0.001f) { ts << "ampeg_decay=" << r.ampegDecay << "\n"; }
		if (std::abs(r.ampegSustain - 100.0f) > 0.1f) { ts << "ampeg_sustain=" << r.ampegSustain << "\n"; }
		if (std::abs(r.ampegRelease - 0.25f) > 0.01f) { ts << "ampeg_release=" << r.ampegRelease << "\n"; }
		if (r.cutoffHz < 19900.0f) { ts << "cutoff=" << r.cutoffHz << "\n"; }
		if (r.resonance > 0.01f) { ts << "resonance=" << (r.resonance * 24.0f) << "\n"; }
	}
	return true;
}

} // namespace lmms
