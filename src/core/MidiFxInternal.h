/*
 * MidiFxInternal.h - Shared internal tables and RT-safe pitch helpers across MidiFx core units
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

#ifndef OPENLOOPS_MIDI_FX_INTERNAL_H
#define OPENLOOPS_MIDI_FX_INTERNAL_H

#include "MidiFx.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <unordered_map>

#include <QPointer>

#include "Engine.h"
#include "Instrument.h"
#include "InstrumentTrack.h"
#include "MidiClip.h"
#include "PatternStore.h"
#include "ProjectJournal.h"
#include "Song.h"

namespace lmms::midifx_detail
{

inline constexpr int kNumScales = 12;
inline constexpr uint16_t kScaleMasks[kNumScales] = {
	(1u << 0) | (1u << 2) | (1u << 4) | (1u << 5) | (1u << 7) | (1u << 9) | (1u << 11), // 0: Major
	(1u << 0) | (1u << 2) | (1u << 3) | (1u << 5) | (1u << 7) | (1u << 8) | (1u << 10), // 1: Minor
	(1u << 0) | (1u << 2) | (1u << 3) | (1u << 5) | (1u << 7) | (1u << 8) | (1u << 11), // 2: Harmonic Minor
	(1u << 0) | (1u << 2) | (1u << 3) | (1u << 5) | (1u << 7) | (1u << 9) | (1u << 10), // 3: Dorian
	(1u << 0) | (1u << 1) | (1u << 3) | (1u << 5) | (1u << 7) | (1u << 8) | (1u << 10), // 4: Phrygian
	(1u << 0) | (1u << 1) | (1u << 4) | (1u << 5) | (1u << 7) | (1u << 8) | (1u << 10), // 5: Phrygian Dominant
	(1u << 0) | (1u << 2) | (1u << 4) | (1u << 6) | (1u << 7) | (1u << 9) | (1u << 11), // 6: Lydian
	(1u << 0) | (1u << 2) | (1u << 4) | (1u << 5) | (1u << 7) | (1u << 9) | (1u << 10), // 7: Mixolydian
	(1u << 0) | (1u << 3) | (1u << 5) | (1u << 7) | (1u << 10),                         // 8: Pentatonic Minor
	(1u << 0) | (1u << 2) | (1u << 4) | (1u << 7) | (1u << 9),                          // 9: Pentatonic Major
	(1u << 0) | (1u << 3) | (1u << 5) | (1u << 6) | (1u << 7) | (1u << 10),             // 10: Blues
	(1u << 0) | (1u << 2) | (1u << 4) | (1u << 6) | (1u << 8) | (1u << 10)              // 11: Whole Tone
};

struct ChordDef
{
	int count;
	bool diatonic;
	int intervals[6]; // semitones when !diatonic; scale degree steps when diatonic
};

inline constexpr int kNumChords = 18;
inline constexpr ChordDef kChordDefs[kNumChords] = {
	{2, false, {0, 7, 0, 0, 0, 0}},        // 0: Power 5th
	{3, false, {0, 4, 7, 0, 0, 0}},        // 1: Major
	{3, false, {0, 3, 7, 0, 0, 0}},        // 2: Minor
	{3, false, {0, 2, 7, 0, 0, 0}},        // 3: Sus2
	{3, false, {0, 5, 7, 0, 0, 0}},        // 4: Sus4
	{3, false, {0, 3, 6, 0, 0, 0}},        // 5: Diminished
	{3, false, {0, 4, 8, 0, 0, 0}},        // 6: Augmented
	{4, false, {0, 4, 7, 11, 0, 0}},       // 7: Major 7th
	{4, false, {0, 3, 7, 10, 0, 0}},       // 8: Minor 7th
	{4, false, {0, 4, 7, 10, 0, 0}},       // 9: Dominant 7th
	{5, false, {0, 3, 7, 10, 14, 0}},      // 10: Minor 9th
	{5, false, {0, 4, 7, 11, 14, 0}},      // 11: Major 9th
	{2, false, {0, 12, 0, 0, 0, 0}},       // 12: Octave
	{3, false, {0, 7, 12, 0, 0, 0}},       // 13: Octave + 5th
	{3, true,  {0, 2, 4, 0, 0, 0}},        // 14: Diatonic Triad (FoxDot degree + (0,2,4))
	{4, true,  {0, 2, 4, 6, 0, 0}},        // 15: Diatonic 7th (FoxDot degree + (0,2,4,6))
	{2, true,  {0, 4, 0, 0, 0, 0}},        // 16: Diatonic Power (FoxDot degree + (0,4))
	{3, true,  {0, 3, 4, 0, 0, 0}}         // 17: Diatonic Sus4 (FoxDot degree + (0,3,4))
};

inline constexpr double kArpRateBeats[6] = {
	1.0,        // 0: 1/4
	0.5,        // 1: 1/8
	1.0 / 3.0,  // 2: 1/8T
	0.25,       // 3: 1/16
	1.0 / 6.0,  // 4: 1/16T
	0.125       // 5: 1/32
};

inline constexpr double kEchoDivisionBeats[6] = {
	0.25,       // 0: 1/16
	1.0 / 3.0,  // 1: 1/8T
	0.5,        // 2: 1/8
	0.75,       // 3: 3/16 (Dotted 1/8)
	1.0,        // 4: 1/4
	1.5         // 5: 3/8 (Dotted 1/4)
};

inline constexpr double kStutterDivisionBeats[5] = {
	0.5,        // 0: 1/8
	0.25,       // 1: 1/16
	1.0 / 6.0,  // 2: 1/16T
	0.125,      // 3: 1/32
	0.0625      // 4: 1/64
};

inline bool isPitchInMask(int key, int root, uint16_t mask)
{
	int rel = (key - root) % 12;
	if (rel < 0) { rel += 12; }
	return (mask & (1u << rel)) != 0;
}

inline int snapKeyToMask(int key, int root, uint16_t mask, int mode, bool& keep)
{
	keep = true;
	const int clampedRoot = ((root % 12) + 12) % 12;
	const int k = std::clamp(key, 0, NumKeys - 1);
	if (mask == 0) { return k; }

	if (isPitchInMask(k, clampedRoot, mask))
	{
		return k;
	}

	if (mode == 3) // FilterOut
	{
		keep = false;
		return k;
	}

	if (mode == 1) // SnapUp
	{
		for (int d = 1; d <= 12; ++d)
		{
			if (k + d < NumKeys && isPitchInMask(k + d, clampedRoot, mask)) { return k + d; }
		}
		for (int d = 1; d <= 12; ++d)
		{
			if (k - d >= 0 && isPitchInMask(k - d, clampedRoot, mask)) { return k - d; }
		}
		return k;
	}

	if (mode == 2) // SnapDown
	{
		for (int d = 1; d <= 12; ++d)
		{
			if (k - d >= 0 && isPitchInMask(k - d, clampedRoot, mask)) { return k - d; }
		}
		for (int d = 1; d <= 12; ++d)
		{
			if (k + d < NumKeys && isPitchInMask(k + d, clampedRoot, mask)) { return k + d; }
		}
		return k;
	}

	// 0: SnapNearest (tie breaks downward for consistent voice-leading)
	for (int d = 1; d <= 6; ++d)
	{
		if (k - d >= 0 && isPitchInMask(k - d, clampedRoot, mask)) { return k - d; }
		if (k + d < NumKeys && isPitchInMask(k + d, clampedRoot, mask)) { return k + d; }
	}
	return k;
}

inline int snapKeyToScale(int key, int root, int scaleType, int mode, bool& keep)
{
	const int clampedScale = std::clamp(scaleType, 0, kNumScales - 1);
	return snapKeyToMask(key, root, kScaleMasks[clampedScale], mode, keep);
}

inline int stepKeyDiatonic(int key, int root, int scaleType, int degreeSteps)
{
	const int clampedScale = std::clamp(scaleType, 0, kNumScales - 1);
	const int clampedRoot = ((root % 12) + 12) % 12;
	const uint16_t mask = kScaleMasks[clampedScale];
	bool keep = true;
	int cur = snapKeyToMask(key, clampedRoot, mask, 0, keep);
	if (degreeSteps == 0) { return cur; }

	const int dir = degreeSteps > 0 ? 1 : -1;
	int remaining = std::abs(degreeSteps);
	while (remaining > 0)
	{
		int next = cur + dir;
		while (next >= 0 && next < NumKeys && !isPitchInMask(next, clampedRoot, mask))
		{
			next += dir;
		}
		if (next < 0 || next >= NumKeys)
		{
			break;
		}
		cur = next;
		--remaining;
	}
	return std::clamp(cur, 0, NumKeys - 1);
}

inline void pushOutEvent(MidiFxEvent* outBuf, size_t& outCount, size_t outCap, const MidiFxEvent& ev)
{
	if (outCount < outCap)
	{
		outBuf[outCount++] = ev;
	}
}

inline void sortEventsInBlock(MidiFxEvent* buf, size_t count)
{
	if (count <= 1) { return; }
	std::stable_sort(buf, buf + count, [](const MidiFxEvent& a, const MidiFxEvent& b) {
		if (a.frameOffset != b.frameOffset) { return a.frameOffset < b.frameOffset; }
		return a.type == MidiFxEvent::Type::NoteOff && b.type == MidiFxEvent::Type::NoteOn;
	});
}

inline MidiFxDeviceConfig sanitizeConfig(MidiFxDeviceConfig cfg)
{
	cfg.condMode = std::clamp(cfg.condMode, 0, 2);
	cfg.condInterval = std::clamp(cfg.condInterval, 2, 16);
	cfg.condOffset = std::clamp(cfg.condOffset, 1, cfg.condInterval);

	cfg.scaleRoot = ((cfg.scaleRoot % 12) + 12) % 12;
	cfg.scaleType = std::clamp(cfg.scaleType, 0, kNumScales - 1);
	cfg.scaleMode = std::clamp(cfg.scaleMode, 0, 3);

	cfg.chordType = std::clamp(cfg.chordType, 0, kNumChords - 1);
	cfg.chordInversion = std::clamp(cfg.chordInversion, 0, 3);
	cfg.chordOctaves = std::clamp(cfg.chordOctaves, 1, 3);
	cfg.strumMs = std::clamp(cfg.strumMs, 0.0f, 120.0f);
	cfg.strumDirection = std::clamp(cfg.strumDirection, 0, 2);
	cfg.velocityRamp = std::clamp(cfg.velocityRamp, -50.0f, 50.0f);

	cfg.arpRate = std::clamp(cfg.arpRate, 0, 5);
	cfg.arpDirection = std::clamp(cfg.arpDirection, 0, 6);
	cfg.arpOctaves = std::clamp(cfg.arpOctaves, 1, 4);
	cfg.arpGate = std::clamp(cfg.arpGate, 10.0f, 150.0f);
	cfg.arpSwing = std::clamp(cfg.arpSwing, 0.0f, 75.0f);
	cfg.arpRatchet = std::clamp(cfg.arpRatchet, 1, 4);
	cfg.arpAccent = std::clamp(cfg.arpAccent, 0.0f, 100.0f);

	cfg.probChance = std::clamp(cfg.probChance, 0.0f, 100.0f);
	cfg.humanizeVelPct = std::clamp(cfg.humanizeVelPct, 0.0f, 60.0f);
	cfg.humanizeTimingMs = std::clamp(cfg.humanizeTimingMs, 0.0f, 40.0f);
	cfg.pitchRandRange = std::clamp(cfg.pitchRandRange, 0, 12);
	cfg.pitchRandChance = std::clamp(cfg.pitchRandChance, 0.0f, 100.0f);

	cfg.echoDivision = std::clamp(cfg.echoDivision, 0, 5);
	cfg.echoRepeats = std::clamp(cfg.echoRepeats, 1, 8);
	cfg.echoDecayPct = std::clamp(cfg.echoDecayPct, 20.0f, 95.0f);
	cfg.echoPitchShift = std::clamp(cfg.echoPitchShift, -12, 12);
	cfg.echoPanSpread = std::clamp(cfg.echoPanSpread, -100, 100);

	cfg.stutterDivision = std::clamp(cfg.stutterDivision, 0, 4);
	cfg.stutterCount = std::clamp(cfg.stutterCount, 2, 8);
	cfg.stutterGate = std::clamp(cfg.stutterGate, 10.0f, 100.0f);
	cfg.stutterPitchStep = std::clamp(cfg.stutterPitchStep, -12, 12);
	cfg.stutterPanSpread = std::clamp(cfg.stutterPanSpread, -100, 100);
	cfg.stutterVelRamp = std::clamp(cfg.stutterVelRamp, -60.0f, 60.0f);

	cfg.followMode = std::clamp(cfg.followMode, 0, 2);
	cfg.followTranspose = std::clamp(cfg.followTranspose, -24, 24);

	cfg.patternRate = std::clamp(cfg.patternRate, 0, 8);
	cfg.patternRoot = ((cfg.patternRoot % 12) + 12) % 12;
	cfg.patternScale = std::clamp(cfg.patternScale, 0, kNumScales + 1); // 0=Upstream, 1..12=Scales, 13=Chromatic
	cfg.patternBaseOctave = std::clamp(cfg.patternBaseOctave, 0, 7);
	cfg.patternGate = std::clamp(cfg.patternGate, 10.0f, 150.0f);
	cfg.patternSwing = std::clamp(cfg.patternSwing, 0.0f, 75.0f);
	cfg.patternInputMode = std::clamp(cfg.patternInputMode, 0, 2);
	if (cfg.patternNotes.size() > 512) { cfg.patternNotes.truncate(512); }
	if (cfg.patternDur.size() > 256) { cfg.patternDur.truncate(256); }
	if (cfg.patternOct.size() > 256) { cfg.patternOct.truncate(256); }
	if (cfg.patternVel.size() > 256) { cfg.patternVel.truncate(256); }
	return cfg;
}

inline uint32_t findTrackUidByName(const QString& name)
{
	if (name.trimmed().isEmpty()) { return 0; }
	auto searchContainer = [&name](TrackContainer* tc) -> uint32_t {
		if (!tc) { return 0; }
		for (Track* t : tc->tracks())
		{
			if (t && t->type() == Track::Type::Instrument
				&& t->name().compare(name, Qt::CaseInsensitive) == 0)
			{
				return static_cast<InstrumentTrack*>(t)->livePitchUid();
			}
		}
		return 0;
	};
	if (uint32_t uid = searchContainer(Engine::getSong())) { return uid; }
	return searchContainer(Engine::patternStore());
}

} // namespace lmms::midifx_detail

#endif // OPENLOOPS_MIDI_FX_INTERNAL_H
