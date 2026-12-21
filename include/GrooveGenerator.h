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

#include <array>
#include <cstdint>
#include <vector>

#include <QString>

#include "lmms_export.h"

namespace lmms
{

class InstrumentTrack;
class PatternStore;

enum class GrooveStyle
{
	House = 0,
	HipHop = 1,
	Trap = 2,
	Rock = 3,
	Breakbeat = 4,
	Blues = 5,
	Funk = 6,
	DrumNBass = 7
};

enum class GrooveSection
{
	Main = 0,
	Intro = 1,
	Chorus = 2,
	Bridge = 3,
	Breakdown = 4,
	Transition = 5
};

struct LMMS_EXPORT GrooveSectionInfo
{
	GrooveSection section;
	QString id;
	QString displayName;
	QString description;
};

enum class DrumRole
{
	Kick = 0,
	Snare = 1,
	ClosedHat = 2,
	OpenHat = 3,
	Perc = 4
};

constexpr int kDrumRoleCount = 5;

struct LMMS_EXPORT DrumKitSampleSpec
{
	DrumRole role = DrumRole::Kick;
	QString trackName;
	QString relativeSamplePath; //!< Relative to factorySamplesDir(), e.g. "drums/kick_hard01.ogg"
};

struct LMMS_EXPORT DrumKitPreset
{
	GrooveStyle style = GrooveStyle::House;
	QString kitName;
	QString category; //!< e.g. "Electronic", "Hip-Hop", "Natural Acoustic"
	std::array<DrumKitSampleSpec, kDrumRoleCount> pieces;
};

struct LMMS_EXPORT PatternDrumMapping
{
	InstrumentTrack* kick = nullptr;
	InstrumentTrack* snare = nullptr;
	InstrumentTrack* closedHat = nullptr;
	InstrumentTrack* openHat = nullptr;
	InstrumentTrack* perc = nullptr;

	bool hasAnyTrack() const
	{
		return kick || snare || closedHat || openHat || perc;
	}

	InstrumentTrack* trackForRole(DrumRole role) const
	{
		switch (role)
		{
			case DrumRole::Kick:      return kick;
			case DrumRole::Snare:     return snare;
			case DrumRole::ClosedHat: return closedHat;
			case DrumRole::OpenHat:   return openHat;
			case DrumRole::Perc:      return perc;
		}
		return nullptr;
	}

	void setTrackForRole(DrumRole role, InstrumentTrack* track)
	{
		switch (role)
		{
			case DrumRole::Kick:      kick = track; break;
			case DrumRole::Snare:     snare = track; break;
			case DrumRole::ClosedHat: closedHat = track; break;
			case DrumRole::OpenHat:   openHat = track; break;
			case DrumRole::Perc:      perc = track; break;
		}
	}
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
	GrooveSection section = GrooveSection::Main;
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
	bool drumRackMapping = false; //!< Remap GM drum keys to DrumRack's 16-pad layout (36..51)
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
constexpr int GhostSnare = 40;
constexpr int ClosedHat = 42;
constexpr int PedalHat = 44;
constexpr int LowTom = 45;
constexpr int OpenHat = 46;
constexpr int MidTom = 47;
constexpr int Crash = 49;
constexpr int HighTom = 50;
constexpr int Ride = 51;
constexpr int Shaker = 70;
} // namespace GmDrumKey

struct LMMS_EXPORT GrooveCodePattern
{
	QString notes;
	QString vel = QStringLiteral("100");
	float swingPct = 0.0f;
	int rateMode = 5; //!< 5 = 1 Bar Cycle
	int bars = 1;
};

class LMMS_EXPORT GrooveGenerator
{
public:
	static std::vector<GrooveStyleInfo> styles();
	static GrooveStyleInfo styleInfo(GrooveStyle style);
	static GrooveStyle styleFromId(const QString& id, bool* found = nullptr);

	static std::vector<GrooveSectionInfo> sections();
	static GrooveSectionInfo sectionInfo(GrooveSection section);
	static GrooveSection sectionFromId(const QString& id, bool* found = nullptr);

	//! Map a GM drum key to OpenLoops DrumRack's 16-pad MIDI layout (36..51).
	static int remapKeyForDrumRack(int gmKey);

	//! Starter kit index for DrumRack (0 = Electronic, 1 = Acoustic, 2 = Hip-Hop / Lo-Fi).
	static int starterKitIndexForStyle(GrooveStyle style);

	//! Create a Pattern Editor InstrumentTrack loaded with DrumRack + style-matched starter kit.
	static InstrumentTrack* createPatternDrumRackTrack(PatternStore* patternStore, GrooveStyle style);

	//! Create a Song Editor InstrumentTrack loaded with DrumRack + style-matched starter kit.
	static InstrumentTrack* createDrumRackTrack(GrooveStyle style);

	//! Generate a readable </> Live-Code mini-notation pattern using DrumRack mnemonics.
	static GrooveCodePattern generateCodePattern(const GrooveParams& params);

	//! Apply a generated (or user-edited) </> Live-Code drum pattern to a Pattern Editor track
	//! without altering the track's DrumRack kit.
	static bool applyCodeToPatternDrumRack(
		PatternStore* patternStore,
		int patternIndex,
		InstrumentTrack* track,
		const GrooveParams& params,
		const QString& overrideNotes = QString());

	//! Write full-kit DrumRack/GM MIDI notes into a single Pattern Editor track for `patternIndex`.
	//! Returns the number of notes written.
	static int applyToPatternDrumRack(
		PatternStore* patternStore,
		int patternIndex,
		InstrumentTrack* track,
		const GrooveParams& params);

	//! Return the style-appropriate bundled drum kit preset (Electronic, Hip-Hop, Natural Acoustic).
	static DrumKitPreset kitPresetForStyle(GrooveStyle style);

	//! Map a GM drum key to its high-level Pattern Editor drum role.
	static DrumRole roleForGmDrumKey(int gmKey);

	//! Deterministically generate a groove note list from the given feel parameters.
	static std::vector<GrooveNote> generate(const GrooveParams& params);

	//! Auto-detect existing Pattern Editor instrument tracks matching Kick/Snare/ClosedHat/OpenHat/Perc.
	static PatternDrumMapping autoDetectPatternTracks(PatternStore* patternStore);

	//! Load a style-matched 5-track drum kit (using bundled factory samples) into PatternStore.
	//! When `onlyMissing` is true, existing auto-detected tracks are kept and only missing roles are added.
	static PatternDrumMapping loadStyleDrumKit(
		PatternStore* patternStore,
		GrooveStyle style,
		bool onlyMissing = false);

	//! Generate and write step-sequencer hits (BeatClip / Step notes at natural pitch)
	//! across all mapped tracks in `patternStore` for `patternIndex`.
	//! Returns total step hits written.
	static int applyToPattern(
		PatternStore* patternStore,
		int patternIndex,
		const GrooveParams& params,
		const PatternDrumMapping& mapping);

	//! Generate and write GM piano-roll drum notes into a single Song Editor InstrumentTrack at `startBar`.
	//! Returns the number of notes written.
	static int applyToTrack(InstrumentTrack* track, const GrooveParams& params, int startBar = 0);
};

} // namespace lmms

#endif // OPENLOOPS_GROOVE_GENERATOR_H
