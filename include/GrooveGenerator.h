/*
 * GrooveGenerator.h - GarageBand-style deterministic rhythm & groove generator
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

#ifndef OPENLOOPS_GROOVE_GENERATOR_H
#define OPENLOOPS_GROOVE_GENERATOR_H

#include <cstdint>
#include <vector>

#include <QString>

#include "lmms_export.h"

namespace lmms
{

class InstrumentTrack;

enum class GrooveStyle
{
	House = 0,
	HipHop = 1,
	Trap = 2,
	Rock = 3,
	Breakbeat = 4
};

struct LMMS_EXPORT GrooveStyleInfo
{
	GrooveStyle style;
	QString id;
	QString displayName;
	QString description;
	int suggestedBpm = 120;
	float defaultSwing = 0.0f;
};

struct LMMS_EXPORT GrooveParams
{
	GrooveStyle style = GrooveStyle::House;
	float complexity = 0.5f;  //!< 0.0 (Simple) .. 1.0 (Complex)  [X-axis]
	float intensity = 0.7f;   //!< 0.0 (Soft)   .. 1.0 (Loud)     [Y-axis]
	float swing = 0.0f;       //!< 0.0 (Straight) .. 0.6 (Heavy shuffle)
	float humanize = 0.1f;    //!< 0.0 (Quantized) .. 1.0 (Loose human feel)
	float fillAmount = 0.5f;  //!< 0.0 (No fills) .. 1.0 (Dense bar-end fills)
	int bars = 2;             //!< 1 .. 8 bars
	uint32_t seed = 1;        //!< Deterministic variation seed

	bool enableKick = true;
	bool enableSnare = true;
	bool enableHats = true;
	bool enablePerc = true;
};

struct LMMS_EXPORT GrooveNote
{
	int key = 36;           //!< Standard General MIDI drum key (Kick=36, Snare=38, etc.)
	int startTick = 0;      //!< Tick offset within the clip (1 bar = 192 ticks)
	int lengthTicks = 12;   //!< Duration in ticks (1/16th = 12 ticks)
	int volume = 100;       //!< LMMS note volume (0 .. 200, default 100)
	int panning = 0;        //!< LMMS note panning (-100 .. +100)
};

//! Standard General MIDI drum note numbers
namespace GmDrumKey
{
constexpr int Kick = 36;
constexpr int Rim = 37;
constexpr int Snare = 38;
constexpr int Clap = 39;
constexpr int ClosedHat = 42;
constexpr int LowTom = 45;
constexpr int OpenHat = 46;
constexpr int MidTom = 47;
constexpr int Crash = 49;
constexpr int HighTom = 50;
} // namespace GmDrumKey

class LMMS_EXPORT GrooveGenerator
{
public:
	static std::vector<GrooveStyleInfo> styles();
	static GrooveStyleInfo styleInfo(GrooveStyle style);
	static GrooveStyle styleFromId(const QString& id, bool* found = nullptr);

	//! Deterministically generate a groove note list from the given feel parameters.
	static std::vector<GrooveNote> generate(const GrooveParams& params);

	//! Generate and write the groove into an InstrumentTrack's MidiClip at `startBar`.
	//! Returns the number of notes written.
	static int applyToTrack(InstrumentTrack* track, const GrooveParams& params, int startBar = 0);
};

} // namespace lmms

#endif // OPENLOOPS_GROOVE_GENERATOR_H
