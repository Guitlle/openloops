/*
 * SfzParser.h - SFZ v1/v2 Parser, Acoustic Starter Kit Builder, Auto-Mapper & Exporter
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

#ifndef OPENLOOPS_SFZ_PARSER_H
#define OPENLOOPS_SFZ_PARSER_H

#include <memory>

#include <QString>
#include <QStringList>

#include "MultiSamplerDsp.h"

namespace lmms
{

class SfzParser
{
public:
	//! Parse a .sfz file (supporting #include, #define, <control>/<global>/<master>/<group>/<region>)
	//! and decode all referenced samples into compact int16 stereo buffers.
	static std::shared_ptr<MultiSamplerPatch> parseFile(
		const QString& sfzPath,
		QString* errorOut = nullptr,
		QStringList* outSamplePaths = nullptr);

	//! Parse SFZ text directly with a given base directory for sample & #include resolution.
	static std::shared_ptr<MultiSamplerPatch> parseText(
		const QString& sfzText,
		const QString& baseDir,
		const QString& patchName = QStringLiteral("Custom SFZ"),
		QString* errorOut = nullptr,
		QStringList* outSamplePaths = nullptr);

	//! Build an immediate zero-config acoustic drum kit from bundled factory drum samples.
	static std::shared_ptr<MultiSamplerPatch> buildStarterAcousticKit(
		QStringList* outSamplePaths = nullptr);

	//! Auto-map dropped .wav/.flac/.ogg/.aiff sample files by filename note/velocity/drum hints.
	static std::shared_ptr<MultiSamplerPatch> buildFromSampleFiles(
		const QStringList& filePaths,
		QString* errorOut = nullptr,
		QStringList* outSamplePaths = nullptr);

	//! Export an in-memory patch to a standard portable .sfz file with relative sample paths.
	static bool exportSfz(
		const MultiSamplerPatch& patch,
		const QStringList& samplePaths,
		const QString& outSfzPath,
		QString* errorOut = nullptr);

	//! Decode a single audio file (WAV/FLAC/OGG/AIFF) into a compact int16 stereo buffer + embedded loop markers.
	static std::shared_ptr<const MultiSamplerSample> decodeSampleFile(const QString& absFilePath);

	//! Detect a MIDI key hint from a sample filename (e.g. "Piano_C4.wav" -> 60, "Kick.wav" -> 36, else -1).
	static int detectSampleKeyHint(const QString& filePath, bool* outIsDrumHint = nullptr);

	//! Convert SFZ note name ("c4", "F#2", "Bb3", "60") to MIDI note 0..127 (or -1 if invalid).
	static int parseMidiNote(const QString& token);
	static QString formatMidiNote(int midiNote);
};

} // namespace lmms

#endif // OPENLOOPS_SFZ_PARSER_H
