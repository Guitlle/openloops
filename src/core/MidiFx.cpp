/*
 * MidiFx.cpp - Stackable RT-safe MIDI FX chain with FoxDot-inspired grammar:
 *              Scale Lock, Chord & Strum (chromatic + diatonic), Arpeggiator,
 *              Probability & Humanize, Note Echo, Stutter, Follow Track,
 *              per-device cycle conditions (Always / Every N Notes / On Bar X of Y),
 *              and deterministic Bake-to-MIDI.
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

namespace lmms
{

namespace
{

// ============================================================================
// Lock-free cross-track live pitch bus storage
// ============================================================================

struct LivePitchSlot
{
	std::atomic<uint32_t> uid{0};
	std::atomic<int> lastRootKey{-1};
	std::atomic<uint64_t> activeMaskLo{0};
	std::atomic<uint64_t> activeMaskHi{0};
};

std::atomic<uint32_t> s_nextTrackUid{1};
std::array<LivePitchSlot, MidiLivePitchBus::kSlots> s_pitchBus{};

constexpr int kNumScales = 12;
constexpr uint16_t kScaleMasks[kNumScales] = {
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

constexpr int kNumChords = 18;
constexpr ChordDef kChordDefs[kNumChords] = {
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

constexpr double kArpRateBeats[6] = {
	1.0,        // 0: 1/4
	0.5,        // 1: 1/8
	1.0 / 3.0,  // 2: 1/8T
	0.25,       // 3: 1/16
	1.0 / 6.0,  // 4: 1/16T
	0.125       // 5: 1/32
};

constexpr double kEchoDivisionBeats[6] = {
	0.25,       // 0: 1/16
	1.0 / 3.0,  // 1: 1/8T
	0.5,        // 2: 1/8
	0.75,       // 3: 3/16 (Dotted 1/8)
	1.0,        // 4: 1/4
	1.5         // 5: 3/8 (Dotted 1/4)
};

constexpr double kStutterDivisionBeats[5] = {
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

uint32_t findTrackUidByName(const QString& name)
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

} // namespace

// ============================================================================
// MidiLivePitchBus
// ============================================================================

uint32_t MidiLivePitchBus::allocateTrackUid()
{
	const uint32_t uid = s_nextTrackUid.fetch_add(1u, std::memory_order_relaxed);
	LivePitchSlot& slot = s_pitchBus[uid % kSlots];
	slot.uid.store(uid, std::memory_order_release);
	slot.lastRootKey.store(-1, std::memory_order_relaxed);
	slot.activeMaskLo.store(0u, std::memory_order_relaxed);
	slot.activeMaskHi.store(0u, std::memory_order_relaxed);
	return uid;
}

void MidiLivePitchBus::unregisterTrack(uint32_t uid)
{
	if (uid == 0) { return; }
	LivePitchSlot& slot = s_pitchBus[uid % kSlots];
	if (slot.uid.load(std::memory_order_acquire) == uid)
	{
		slot.lastRootKey.store(-1, std::memory_order_relaxed);
		slot.activeMaskLo.store(0u, std::memory_order_relaxed);
		slot.activeMaskHi.store(0u, std::memory_order_relaxed);
		slot.uid.store(0u, std::memory_order_release);
	}
}

void MidiLivePitchBus::publishNoteOn(uint32_t uid, int key)
{
	if (uid == 0 || key < 0 || key >= NumKeys) { return; }
	LivePitchSlot& slot = s_pitchBus[uid % kSlots];
	if (slot.uid.load(std::memory_order_acquire) != uid) { return; }
	slot.lastRootKey.store(key, std::memory_order_relaxed);
	if (key < 64)
	{
		slot.activeMaskLo.fetch_or(uint64_t{1} << key, std::memory_order_release);
	}
	else
	{
		slot.activeMaskHi.fetch_or(uint64_t{1} << (key - 64), std::memory_order_release);
	}
}

void MidiLivePitchBus::publishNoteOff(uint32_t uid, int key)
{
	if (uid == 0 || key < 0 || key >= NumKeys) { return; }
	LivePitchSlot& slot = s_pitchBus[uid % kSlots];
	if (slot.uid.load(std::memory_order_acquire) != uid) { return; }
	if (key < 64)
	{
		slot.activeMaskLo.fetch_and(~(uint64_t{1} << key), std::memory_order_release);
	}
	else
	{
		slot.activeMaskHi.fetch_and(~(uint64_t{1} << (key - 64)), std::memory_order_release);
	}
}

void MidiLivePitchBus::clearTrack(uint32_t uid)
{
	if (uid == 0) { return; }
	LivePitchSlot& slot = s_pitchBus[uid % kSlots];
	if (slot.uid.load(std::memory_order_acquire) != uid) { return; }
	slot.activeMaskLo.store(0u, std::memory_order_release);
	slot.activeMaskHi.store(0u, std::memory_order_release);
}

MidiLivePitchSnapshot MidiLivePitchBus::readSnapshot(uint32_t uid)
{
	MidiLivePitchSnapshot snap;
	if (uid == 0) { return snap; }
	const LivePitchSlot& slot = s_pitchBus[uid % kSlots];
	if (slot.uid.load(std::memory_order_acquire) != uid) { return snap; }
	snap.lastRootKey = slot.lastRootKey.load(std::memory_order_relaxed);
	snap.activeMaskLo = slot.activeMaskLo.load(std::memory_order_acquire);
	snap.activeMaskHi = slot.activeMaskHi.load(std::memory_order_acquire);
	return snap;
}

// ============================================================================
// Metadata helpers
// ============================================================================

QString MidiFxChain::typeName(MidiFxType type)
{
	switch (type)
	{
		case MidiFxType::ScaleLock: return tr("Scale Lock");
		case MidiFxType::ChordStrum: return tr("Chord & Strum");
		case MidiFxType::Arpeggiator: return tr("Arpeggiator");
		case MidiFxType::ProbabilityHumanize: return tr("Probability & Humanize");
		case MidiFxType::NoteEcho: return tr("Note Echo");
		case MidiFxType::Stutter: return tr("Stutter");
		case MidiFxType::Follow: return tr("Follow Track");
		case MidiFxType::Pattern: return tr("Live Pattern");
		default: return tr("MIDI FX");
	}
}

QString MidiFxChain::typeKey(MidiFxType type)
{
	switch (type)
	{
		case MidiFxType::ScaleLock: return QStringLiteral("scale_lock");
		case MidiFxType::ChordStrum: return QStringLiteral("chord_strum");
		case MidiFxType::Arpeggiator: return QStringLiteral("arpeggiator");
		case MidiFxType::ProbabilityHumanize: return QStringLiteral("probability_humanize");
		case MidiFxType::NoteEcho: return QStringLiteral("note_echo");
		case MidiFxType::Stutter: return QStringLiteral("stutter");
		case MidiFxType::Follow: return QStringLiteral("follow");
		case MidiFxType::Pattern: return QStringLiteral("pattern");
		default: return QStringLiteral("scale_lock");
	}
}

MidiFxType MidiFxChain::typeFromKey(const QString& key)
{
	const QString k = key.trimmed().toLower();
	if (k == QLatin1String("scale_lock") || k == QLatin1String("scale")) { return MidiFxType::ScaleLock; }
	if (k == QLatin1String("chord_strum") || k == QLatin1String("chord") || k == QLatin1String("strum")) { return MidiFxType::ChordStrum; }
	if (k == QLatin1String("arpeggiator") || k == QLatin1String("arp")) { return MidiFxType::Arpeggiator; }
	if (k == QLatin1String("probability_humanize") || k == QLatin1String("prob") || k == QLatin1String("humanize")) { return MidiFxType::ProbabilityHumanize; }
	if (k == QLatin1String("note_echo") || k == QLatin1String("echo") || k == QLatin1String("offadd")) { return MidiFxType::NoteEcho; }
	if (k == QLatin1String("stutter") || k == QLatin1String("glitch")) { return MidiFxType::Stutter; }
	if (k == QLatin1String("follow") || k == QLatin1String("follow_track")) { return MidiFxType::Follow; }
	if (k == QLatin1String("pattern") || k == QLatin1String("live_pattern") || k == QLatin1String("livecode")) { return MidiFxType::Pattern; }
	return MidiFxType::ScaleLock;
}

QStringList MidiFxChain::scaleNames()
{
	return {
		tr("Major"),
		tr("Minor"),
		tr("Harmonic Minor"),
		tr("Dorian"),
		tr("Phrygian"),
		tr("Phrygian Dominant"),
		tr("Lydian"),
		tr("Mixolydian"),
		tr("Pentatonic Minor"),
		tr("Pentatonic Major"),
		tr("Blues"),
		tr("Whole Tone")
	};
}

QStringList MidiFxChain::chordNames()
{
	return {
		tr("Power 5th"),
		tr("Major"),
		tr("Minor"),
		tr("Sus2"),
		tr("Sus4"),
		tr("Diminished"),
		tr("Augmented"),
		tr("Major 7th"),
		tr("Minor 7th"),
		tr("Dominant 7th"),
		tr("Minor 9th"),
		tr("Major 9th"),
		tr("Octave"),
		tr("Octave + 5th"),
		tr("Diatonic Triad"),
		tr("Diatonic 7th"),
		tr("Diatonic Power"),
		tr("Diatonic Sus4")
	};
}

QStringList MidiFxChain::arpRateNames()
{
	return {
		QStringLiteral("1/4"),
		QStringLiteral("1/8"),
		QStringLiteral("1/8T"),
		QStringLiteral("1/16"),
		QStringLiteral("1/16T"),
		QStringLiteral("1/32")
	};
}

QStringList MidiFxChain::arpDirectionNames()
{
	return {
		tr("Up"),
		tr("Down"),
		tr("Up / Down"),
		tr("Down / Up"),
		tr("Converge"),
		tr("Random"),
		tr("As Played")
	};
}

QStringList MidiFxChain::echoDivisionNames()
{
	return {
		QStringLiteral("1/16"),
		QStringLiteral("1/8T"),
		QStringLiteral("1/8"),
		QStringLiteral("3/16 (1/8D)"),
		QStringLiteral("1/4"),
		QStringLiteral("3/8 (1/4D)")
	};
}

QStringList MidiFxChain::stutterDivisionNames()
{
	return {
		QStringLiteral("1/8"),
		QStringLiteral("1/16"),
		QStringLiteral("1/16T"),
		QStringLiteral("1/32"),
		QStringLiteral("1/64")
	};
}

QStringList MidiFxChain::followModeNames()
{
	return {
		tr("Follow Root"),
		tr("Follow Chord"),
		tr("Follow Scale")
	};
}

QStringList MidiFxChain::patternRateNames()
{
	return {
		QStringLiteral("1/16"),
		QStringLiteral("1/8"),
		QStringLiteral("1/8T"),
		QStringLiteral("1/4"),
		QStringLiteral("1/32"),
		tr("1 Bar (Cycle)"),
		tr("2 Bars (Cycle)"),
		tr("1/2 Bar (Cycle)"),
		tr("4 Bars (Cycle)")
	};
}

QStringList MidiFxChain::patternRateShortNames()
{
	return {
		QStringLiteral("1/16"),
		QStringLiteral("1/8"),
		QStringLiteral("1/8T"),
		QStringLiteral("1/4"),
		QStringLiteral("1/32"),
		tr("1 Bar"),
		tr("2 Bars"),
		tr("1/2 Bar"),
		tr("4 Bars")
	};
}

QStringList MidiFxChain::patternScaleNames()
{
	QStringList list;
	list.append(tr("Upstream Scale Lock"));
	list.append(scaleNames());
	list.append(tr("Chromatic / Drums"));
	return list;
}

QStringList MidiFxChain::patternInputModeNames()
{
	return {
		tr("Auto (Transpose)"),
		tr("Fixed Root"),
		tr("Layer (Thru)")
	};
}

QStringList MidiFxChain::conditionModeNames()
{
	return {
		tr("Always"),
		tr("Every N Notes"),
		tr("On Bar X of Y")
	};
}

QStringList MidiFxChain::noteRootNames()
{
	return {
		QStringLiteral("C"), QStringLiteral("C#"), QStringLiteral("D"), QStringLiteral("D#"),
		QStringLiteral("E"), QStringLiteral("F"), QStringLiteral("F#"), QStringLiteral("G"),
		QStringLiteral("G#"), QStringLiteral("A"), QStringLiteral("A#"), QStringLiteral("B")
	};
}

// ============================================================================
// Live Pattern Mini-Notation Compiler & Zero-Allocation RT Evaluator
// ============================================================================

struct MidiFxChain::PatternEngine
{
	static uint16_t gcd16(uint16_t a, uint16_t b) noexcept
	{
		while (b != 0)
		{
			const uint16_t t = static_cast<uint16_t>(a % b);
			a = b;
			b = t;
		}
		return a == 0 ? 1 : a;
	}

	static uint16_t lcmClamped(uint16_t a, uint16_t b) noexcept
	{
		if (a <= 1) { return std::max<uint16_t>(1, b); }
		if (b <= 1) { return a; }
		const uint32_t g = gcd16(a, b);
		const uint32_t prod = (static_cast<uint32_t>(a) / g) * static_cast<uint32_t>(b);
		return static_cast<uint16_t>(std::min<uint32_t>(256u, std::max<uint32_t>(1u, prod)));
	}

	template <size_t MaxNodes>
	struct Parser
	{
		QStringView src;
		int pos = 0;
		bool scalarOnly = false;
		CompiledPatternTree<MaxNodes>& tree;
		QString* errOut = nullptr;
		const QHash<QString, int>* customMnemonics = nullptr;

		void setError(const QString& msg)
		{
			if (errOut && errOut->isEmpty())
			{
				*errOut = msg;
			}
		}

		int16_t allocNode(PatternNodeKind kind)
		{
			if (tree.nodeCount >= MaxNodes)
			{
				setError(QStringLiteral("Pattern exceeds node limit (%1)").arg(MaxNodes));
				return -1;
			}
			const int16_t idx = static_cast<int16_t>(tree.nodeCount++);
			tree.nodes[static_cast<size_t>(idx)] = PatternNode{};
			tree.nodes[static_cast<size_t>(idx)].kind = kind;
			return idx;
		}

		void skipDelims()
		{
			while (pos < src.size())
			{
				const QChar ch = src[pos];
				if (ch.isSpace() || ch == QLatin1Char(','))
				{
					++pos;
				}
				else
				{
					break;
				}
			}
		}

		void skipSpacesOnly()
		{
			while (pos < src.size() && src[pos].isSpace())
			{
				++pos;
			}
		}

		static bool isDelimiterOrStop(QChar ch)
		{
			return ch.isSpace()
				|| ch == QLatin1Char(',')
				|| ch == QLatin1Char('|')
				|| ch == QLatin1Char('[') || ch == QLatin1Char(']')
				|| ch == QLatin1Char('<') || ch == QLatin1Char('>')
				|| ch == QLatin1Char('(') || ch == QLatin1Char(')')
				|| ch == QLatin1Char('{') || ch == QLatin1Char('}')
				|| ch == QLatin1Char('*') || ch == QLatin1Char('@')
				|| ch == QLatin1Char('/') || ch == QLatin1Char('?')
				|| ch == QLatin1Char('\'') || ch == QLatin1Char('`') || ch == QLatin1Char('^');
		}

		bool parseSignedFloat(float& outVal, bool allowFraction)
		{
			const int start = pos;
			if (pos < src.size() && (src[pos] == QLatin1Char('+') || src[pos] == QLatin1Char('-')))
			{
				++pos;
			}
			bool hasDigits = false;
			while (pos < src.size() && src[pos].isDigit())
			{
				hasDigits = true;
				++pos;
			}
			if (pos < src.size() && src[pos] == QLatin1Char('.'))
			{
				++pos;
				bool fracDigits = false;
				while (pos < src.size() && src[pos].isDigit())
				{
					fracDigits = true;
					++pos;
				}
				if (!hasDigits && !fracDigits)
				{
					pos = start;
					return false;
				}
				if (!hasDigits) { hasDigits = fracDigits; }
			}
			if (!hasDigits)
			{
				pos = start;
				return false;
			}
			bool ok = false;
			double val = src.mid(start, pos - start).toDouble(&ok);
			if (!ok)
			{
				pos = start;
				return false;
			}
			if (allowFraction && pos < src.size() && src[pos] == QLatin1Char('/'))
			{
				const int slashPos = pos;
				++pos;
				const int denStart = pos;
				while (pos < src.size() && (src[pos].isDigit() || src[pos] == QLatin1Char('.')))
				{
					++pos;
				}
				if (pos > denStart)
				{
					bool denOk = false;
					const double den = src.mid(denStart, pos - denStart).toDouble(&denOk);
					if (denOk && den > 1e-6)
					{
						val /= den;
					}
					else
					{
						pos = slashPos;
					}
				}
				else
				{
					pos = slashPos;
				}
			}
			outVal = static_cast<float>(val);
			return true;
		}

		bool parseSignedInt(int& outInt)
		{
			const int start = pos;
			if (pos < src.size() && (src[pos] == QLatin1Char('+') || src[pos] == QLatin1Char('-')))
			{
				++pos;
			}
			const int digitStart = pos;
			while (pos < src.size() && src[pos].isDigit())
			{
				++pos;
			}
			if (pos == digitStart)
			{
				pos = start;
				return false;
			}
			bool ok = false;
			const int v = src.mid(start, pos - start).toInt(&ok);
			if (!ok)
			{
				pos = start;
				return false;
			}
			outInt = v;
			return true;
		}

		bool parseDrumMnemonic(float& outVal, bool& outIsLiteralMidi, bool& outHasOctave, uint8_t& outVelPct)
		{
			if (pos >= src.size() || !src[pos].isLetter()) { return false; }
			int end = pos;
			while (end < src.size() && !isDelimiterOrStop(src[end]))
			{
				++end;
			}
			const QStringView tok = src.mid(pos, end - pos);
			if (tok.isEmpty()) { return false; }

			// Single-hit anchor-relative rhythm tokens (X = accent, x = normal, o = ghost)
			if (tok == QLatin1String("X"))
			{
				pos = end;
				outVal = 0.0f;
				outIsLiteralMidi = false;
				outHasOctave = false;
				outVelPct = 130;
				return true;
			}
			if (tok == QLatin1String("x"))
			{
				pos = end;
				outVal = 0.0f;
				outIsLiteralMidi = false;
				outHasOctave = false;
				outVelPct = 100;
				return true;
			}
			if (tok == QLatin1String("o") || tok == QLatin1String("O"))
			{
				pos = end;
				outVal = 0.0f;
				outIsLiteralMidi = false;
				outHasOctave = false;
				outVelPct = 58;
				return true;
			}

			// Instrument-defined custom pad mnemonics (e.g., DrumRack 8-bank pads) take priority
			const QString low = tok.toString().toLower();
			int drumMidi = -1;
			if (customMnemonics && !customMnemonics->isEmpty())
			{
				const auto it = customMnemonics->constFind(low);
				if (it != customMnemonics->constEnd() && it.value() >= 0 && it.value() < NumKeys)
				{
					drumMidi = it.value();
				}
			}

			// Fallback: GM / DrumRack kit mnemonics (Pads 0..15 starting at MIDI 36 = C2)
			if (drumMidi < 0)
			{
			if (low == QLatin1String("bd") || low == QLatin1String("kick") || low == QLatin1String("k")) { drumMidi = 36; }
			else if (low == QLatin1String("rim") || low == QLatin1String("rs")) { drumMidi = 37; }
			else if (low == QLatin1String("sd") || low == QLatin1String("sn") || low == QLatin1String("snare")) { drumMidi = 38; }
			else if (low == QLatin1String("cp") || low == QLatin1String("clap")) { drumMidi = 39; }
			else if (low == QLatin1String("sd2") || low == QLatin1String("sn2")) { drumMidi = 40; }
			else if (low == QLatin1String("lt") || low == QLatin1String("tom1")) { drumMidi = 41; }
			else if (low == QLatin1String("hh") || low == QLatin1String("ch")) { drumMidi = 42; }
			else if (low == QLatin1String("mt") || low == QLatin1String("tom2")) { drumMidi = 43; }
			else if (low == QLatin1String("ph") || low == QLatin1String("fh")) { drumMidi = 44; }
			else if (low == QLatin1String("ht") || low == QLatin1String("tom3")) { drumMidi = 45; }
			else if (low == QLatin1String("oh")) { drumMidi = 46; }
			else if (low == QLatin1String("cl") || low == QLatin1String("perc")) { drumMidi = 47; }
			else if (low == QLatin1String("cr") || low == QLatin1String("crash")) { drumMidi = 48; }
			else if (low == QLatin1String("cr2")) { drumMidi = 49; }
			else if (low == QLatin1String("sh") || low == QLatin1String("shk") || low == QLatin1String("shaker")) { drumMidi = 49; }
			else if (low == QLatin1String("rd") || low == QLatin1String("ride")) { drumMidi = 50; }
			else if (low == QLatin1String("rd2")) { drumMidi = 51; }
			else if (low == QLatin1String("zap") || low == QLatin1String("fx")) { drumMidi = 51; }
			}

			if (drumMidi >= 0)
			{
				pos = end;
				outVal = static_cast<float>(drumMidi);
				outIsLiteralMidi = true;
				outHasOctave = true;
				outVelPct = 100;
				return true;
			}
			return false;
		}

		bool parseNoteLiteral(float& outMidiOrPitchClass, bool& outHasOctave)
		{
			if (pos >= src.size()) { return false; }
			const QChar c0 = src[pos].toLower();
			int basePc = -1;
			switch (c0.unicode())
			{
				case 'c': basePc = 0; break;
				case 'd': basePc = 2; break;
				case 'e': basePc = 4; break;
				case 'f': basePc = 5; break;
				case 'g': basePc = 7; break;
				case 'a': basePc = 9; break;
				case 'b': basePc = 11; break;
				default: return false;
			}
			const int saved = pos;
			++pos;
			int alter = 0;
			while (pos < src.size())
			{
				const QChar ac = src[pos];
				if (ac == QLatin1Char('#') || ac == QLatin1Char('s') || ac == QLatin1Char('S'))
				{
					++alter;
					++pos;
				}
				else if (ac == QLatin1Char('b'))
				{
					--alter;
					++pos;
				}
				else
				{
					break;
				}
			}

			bool hasOct = false;
			int oct = 4;
			if (pos < src.size() && (src[pos].isDigit()
				|| ((src[pos] == QLatin1Char('-') || src[pos] == QLatin1Char('+'))
					&& pos + 1 < src.size() && src[pos + 1].isDigit())))
			{
				if (parseSignedInt(oct))
				{
					hasOct = true;
				}
			}

			if (pos < src.size() && !isDelimiterOrStop(src[pos]))
			{
				pos = saved;
				return false;
			}

			outHasOctave = hasOct;
			if (hasOct)
			{
				const int midi = std::clamp((oct + 1) * 12 + basePc + alter, 0, NumKeys - 1);
				outMidiOrPitchClass = static_cast<float>(midi);
			}
			else
			{
				const int pc = (((basePc + alter) % 12) + 12) % 12;
				outMidiOrPitchClass = static_cast<float>(pc);
			}
			return true;
		}

		int16_t parseElement()
		{
			skipDelims();
			if (pos >= src.size()) { return -1; }

			const QChar ch = src[pos];
			int16_t nodeIdx = -1;

			if (ch == QLatin1Char('['))
			{
				++pos;
				nodeIdx = parseGroup(PatternNodeKind::Seq, QLatin1Char(']'));
				if (nodeIdx < 0) { return -1; }
				if (tree.nodes[static_cast<size_t>(nodeIdx)].childCount == 0)
				{
					tree.nodes[static_cast<size_t>(nodeIdx)].kind = PatternNodeKind::Rest;
				}
			}
			else if (ch == QLatin1Char('<'))
			{
				++pos;
				nodeIdx = parseGroup(PatternNodeKind::Alt, QLatin1Char('>'));
				if (nodeIdx < 0) { return -1; }
				if (tree.nodes[static_cast<size_t>(nodeIdx)].childCount == 0)
				{
					setError(QStringLiteral("Empty '<>' alternation"));
					return -1;
				}
			}
			else if (!scalarOnly && (ch == QLatin1Char('(') || ch == QLatin1Char('{')))
			{
				const QChar closeCh = (ch == QLatin1Char('(')) ? QLatin1Char(')') : QLatin1Char('}');
				++pos;
				nodeIdx = parseGroup(PatternNodeKind::Chord, closeCh);
				if (nodeIdx < 0) { return -1; }
				if (tree.nodes[static_cast<size_t>(nodeIdx)].childCount == 0)
				{
					setError(QStringLiteral("Empty chord '()'"));
					return -1;
				}
			}
			else if (!scalarOnly && (ch == QLatin1Char('~')
				|| (ch == QLatin1Char('.') && (pos + 1 >= src.size() || !src[pos + 1].isDigit()))))
			{
				++pos;
				nodeIdx = allocNode(PatternNodeKind::Rest);
			}
			else if (!scalarOnly && ch == QLatin1Char('_'))
			{
				++pos;
				nodeIdx = allocNode(PatternNodeKind::Tie);
			}
			else
			{
				float numVal = 0.0f;
				if (parseSignedFloat(numVal, scalarOnly))
				{
					if (pos < src.size() && !isDelimiterOrStop(src[pos]))
					{
						setError(QStringLiteral("Unexpected '%1' at col %2").arg(src[pos]).arg(pos + 1));
						return -1;
					}
					nodeIdx = allocNode(PatternNodeKind::Atom);
					if (nodeIdx >= 0)
					{
						tree.nodes[static_cast<size_t>(nodeIdx)].value = numVal;
					}
				}
				else if (!scalarOnly && ch == QLatin1Char('-')
					&& (pos + 1 >= src.size() || isDelimiterOrStop(src[pos + 1])))
				{
					++pos;
					nodeIdx = allocNode(PatternNodeKind::Rest);
				}
				else if (!scalarOnly)
				{
					float drumVal = 0.0f;
					bool drumLit = false;
					bool drumHasOct = false;
					uint8_t drumVelPct = 100;
					if (parseDrumMnemonic(drumVal, drumLit, drumHasOct, drumVelPct))
					{
						nodeIdx = allocNode(PatternNodeKind::Atom);
						if (nodeIdx >= 0)
						{
							auto& n = tree.nodes[static_cast<size_t>(nodeIdx)];
							n.isLiteralMidi = drumLit;
							n.literalHasOctave = drumHasOct;
							n.value = drumVal;
							n.atomVelPct = drumVelPct;
						}
					}
					else
					{
						float noteVal = 0.0f;
						bool hasOct = false;
						if (parseNoteLiteral(noteVal, hasOct))
						{
							nodeIdx = allocNode(PatternNodeKind::Atom);
							if (nodeIdx >= 0)
							{
								auto& n = tree.nodes[static_cast<size_t>(nodeIdx)];
								n.isLiteralMidi = true;
								n.literalHasOctave = hasOct;
								n.value = noteVal;
							}
						}
						else
						{
							setError(QStringLiteral("Unexpected '%1' at col %2").arg(ch).arg(pos + 1));
							return -1;
						}
					}
				}
				else
				{
					setError(QStringLiteral("Expected number at col %1").arg(pos + 1));
					return -1;
				}
			}

			if (nodeIdx < 0) { return -1; }

			// Postfix modifiers attached without leading whitespace: *N, /N, ?[P], '/`/ ^, @W, (k,n[,rot])
			while (pos < src.size())
			{
				if (src[pos] == QLatin1Char('*'))
				{
					++pos;
					int rep = 1;
					if (!parseSignedInt(rep) || rep < 0)
					{
						setError(QStringLiteral("Expected repeat count after '*' at col %1").arg(pos + 1));
						return -1;
					}
					if (rep == 0)
					{
						tree.nodes[static_cast<size_t>(nodeIdx)].kind = PatternNodeKind::Rest;
						tree.nodes[static_cast<size_t>(nodeIdx)].repeatCount = 1;
					}
					else
					{
						const int combined = static_cast<int>(tree.nodes[static_cast<size_t>(nodeIdx)].repeatCount) * rep;
						tree.nodes[static_cast<size_t>(nodeIdx)].repeatCount =
							static_cast<uint8_t>(std::clamp(combined, 1, 16));
					}
				}
				else if (!scalarOnly && src[pos] == QLatin1Char('/'))
				{
					++pos;
					int slow = 1;
					if (!parseSignedInt(slow) || slow <= 0)
					{
						setError(QStringLiteral("Expected slow divisor > 0 after '/' at col %1").arg(pos + 1));
						return -1;
					}
					const int combined = static_cast<int>(tree.nodes[static_cast<size_t>(nodeIdx)].slowDiv) * slow;
					tree.nodes[static_cast<size_t>(nodeIdx)].slowDiv =
						static_cast<uint8_t>(std::clamp(combined, 1, 16));
				}
				else if (!scalarOnly && src[pos] == QLatin1Char('?'))
				{
					++pos;
					float prob = 0.5f;
					if (pos < src.size() && (src[pos].isDigit() || src[pos] == QLatin1Char('.')))
					{
						if (!parseSignedFloat(prob, false) || prob < 0.0f)
						{
							setError(QStringLiteral("Expected probability after '?' at col %1").arg(pos + 1));
							return -1;
						}
					}
					const int pct = (prob <= 1.0f)
						? static_cast<int>(std::lround(prob * 100.0f))
						: static_cast<int>(std::lround(prob));
					auto& nd = tree.nodes[static_cast<size_t>(nodeIdx)];
					const int combinedPct = (static_cast<int>(nd.probPct) * std::clamp(pct, 0, 100)) / 100;
					nd.probPct = static_cast<uint8_t>(std::clamp(combinedPct, 0, 100));
				}
				else if (!scalarOnly && (src[pos] == QLatin1Char('\'') || src[pos] == QLatin1Char('^')))
				{
					++pos;
					auto& nd = tree.nodes[static_cast<size_t>(nodeIdx)];
					nd.octaveShift = static_cast<int8_t>(std::clamp(static_cast<int>(nd.octaveShift) + 1, -4, 4));
				}
				else if (!scalarOnly && src[pos] == QLatin1Char('`'))
				{
					++pos;
					auto& nd = tree.nodes[static_cast<size_t>(nodeIdx)];
					nd.octaveShift = static_cast<int8_t>(std::clamp(static_cast<int>(nd.octaveShift) - 1, -4, 4));
				}
				else if (src[pos] == QLatin1Char('@'))
				{
					++pos;
					float w = 1.0f;
					if (!parseSignedFloat(w, true) || w <= 0.0f)
					{
						setError(QStringLiteral("Expected positive weight after '@' at col %1").arg(pos + 1));
						return -1;
					}
					tree.nodes[static_cast<size_t>(nodeIdx)].weight = std::clamp(w, 0.0625f, 32.0f);
				}
				else if (!scalarOnly && src[pos] == QLatin1Char('('))
				{
					++pos;
					skipSpacesOnly();
					int k = 0;
					if (!parseSignedInt(k))
					{
						setError(QStringLiteral("Expected Euclidean pulses in '(k,n)' at col %1").arg(pos + 1));
						return -1;
					}
					skipSpacesOnly();
					if (pos >= src.size() || src[pos] != QLatin1Char(','))
					{
						setError(QStringLiteral("Expected ',' in Euclidean '(k,n)' at col %1").arg(pos + 1));
						return -1;
					}
					++pos;
					skipSpacesOnly();
					int n = 0;
					if (!parseSignedInt(n) || n <= 0)
					{
						setError(QStringLiteral("Expected Euclidean steps > 0 in '(k,n)' at col %1").arg(pos + 1));
						return -1;
					}
					int rot = 0;
					skipSpacesOnly();
					if (pos < src.size() && src[pos] == QLatin1Char(','))
					{
						++pos;
						skipSpacesOnly();
						if (!parseSignedInt(rot))
						{
							setError(QStringLiteral("Expected Euclidean rotation in '(k,n,rot)' at col %1").arg(pos + 1));
							return -1;
						}
						skipSpacesOnly();
					}
					if (pos >= src.size() || src[pos] != QLatin1Char(')'))
					{
						setError(QStringLiteral("Unclosed Euclidean '(k,n)'"));
						return -1;
					}
					++pos;

					const int16_t eucIdx = allocNode(PatternNodeKind::Euclid);
					if (eucIdx < 0) { return -1; }
					auto& euc = tree.nodes[static_cast<size_t>(eucIdx)];
					const uint8_t clampedSteps = static_cast<uint8_t>(std::clamp(n, 1, 32));
					euc.euclidSteps = clampedSteps;
					euc.euclidPulses = static_cast<uint8_t>(std::clamp(k, 0, static_cast<int>(clampedSteps)));
					euc.euclidRot = static_cast<int8_t>(std::clamp(rot, -32, 32));
					euc.firstChild = nodeIdx;
					euc.childCount = 1;
					nodeIdx = eucIdx;
				}
				else
				{
					break;
				}
			}

			return nodeIdx;
		}

		int16_t parseSeqSegment(QChar closeChar, bool& hitPipe)
		{
			hitPipe = false;
			const int16_t seqIdx = allocNode(PatternNodeKind::Seq);
			if (seqIdx < 0) { return -1; }

			int16_t prevChild = -1;
			uint16_t count = 0;

			while (true)
			{
				skipDelims();
				if (pos >= src.size())
				{
					if (closeChar != QLatin1Char('\0'))
					{
						setError(QStringLiteral("Unclosed group (missing '%1')").arg(closeChar));
						return -1;
					}
					break;
				}
				const QChar peek = src[pos];
				if (peek == QLatin1Char('|'))
				{
					if (scalarOnly)
					{
						setError(QStringLiteral("Parallel '|' not supported in scalar lane at col %1").arg(pos + 1));
						return -1;
					}
					++pos;
					hitPipe = true;
					break;
				}
				if (closeChar != QLatin1Char('\0') && peek == closeChar)
				{
					++pos;
					break;
				}
				if (peek == QLatin1Char(']') || peek == QLatin1Char('>')
					|| peek == QLatin1Char(')') || peek == QLatin1Char('}'))
				{
					setError(QStringLiteral("Unexpected '%1' at col %2").arg(peek).arg(pos + 1));
					return -1;
				}

				const int16_t childIdx = parseElement();
				if (childIdx < 0)
				{
					return -1;
				}
				if (prevChild < 0)
				{
					tree.nodes[static_cast<size_t>(seqIdx)].firstChild = childIdx;
				}
				else
				{
					tree.nodes[static_cast<size_t>(prevChild)].nextSibling = childIdx;
				}
				prevChild = childIdx;
				++count;
			}

			tree.nodes[static_cast<size_t>(seqIdx)].childCount = count;
			return seqIdx;
		}

		int16_t parseGroup(PatternNodeKind groupKind, QChar closeChar)
		{
			if (groupKind == PatternNodeKind::Seq && !scalarOnly)
			{
				bool hitPipe = false;
				const int16_t firstSeg = parseSeqSegment(closeChar, hitPipe);
				if (firstSeg < 0 || !hitPipe)
				{
					return firstSeg;
				}

				const int16_t stackIdx = allocNode(PatternNodeKind::Stack);
				if (stackIdx < 0) { return -1; }
				tree.nodes[static_cast<size_t>(stackIdx)].firstChild = firstSeg;
				int16_t prevSeg = firstSeg;
				uint16_t layerCount = 1;

				while (hitPipe)
				{
					const int16_t nextSeg = parseSeqSegment(closeChar, hitPipe);
					if (nextSeg < 0) { return -1; }
					// Ignore trailing empty pipe (e.g. while user is mid-typing `bd sd | `)
					if (tree.nodes[static_cast<size_t>(nextSeg)].childCount == 0 && !hitPipe)
					{
						break;
					}
					tree.nodes[static_cast<size_t>(prevSeg)].nextSibling = nextSeg;
					prevSeg = nextSeg;
					++layerCount;
				}

				tree.nodes[static_cast<size_t>(stackIdx)].childCount = layerCount;
				return stackIdx;
			}

			const int16_t groupIdx = allocNode(groupKind);
			if (groupIdx < 0) { return -1; }

			int16_t prevChild = -1;
			uint16_t count = 0;

			while (true)
			{
				skipDelims();
				if (pos >= src.size())
				{
					if (closeChar != QLatin1Char('\0'))
					{
						setError(QStringLiteral("Unclosed group (missing '%1')").arg(closeChar));
						return -1;
					}
					break;
				}
				const QChar peek = src[pos];
				if (closeChar != QLatin1Char('\0') && peek == closeChar)
				{
					++pos;
					break;
				}
				if (peek == QLatin1Char('|') || peek == QLatin1Char(']') || peek == QLatin1Char('>')
					|| peek == QLatin1Char(')') || peek == QLatin1Char('}'))
				{
					setError(QStringLiteral("Unexpected '%1' at col %2").arg(peek).arg(pos + 1));
					return -1;
				}

				const int16_t childIdx = parseElement();
				if (childIdx < 0)
				{
					return -1;
				}
				if (prevChild < 0)
				{
					tree.nodes[static_cast<size_t>(groupIdx)].firstChild = childIdx;
				}
				else
				{
					tree.nodes[static_cast<size_t>(prevChild)].nextSibling = childIdx;
				}
				prevChild = childIdx;
				++count;
			}

			tree.nodes[static_cast<size_t>(groupIdx)].childCount = count;
			return groupIdx;
		}
	};

	template <size_t MaxNodes>
	static uint16_t assignAltStrides(CompiledPatternTree<MaxNodes>& tree, int16_t idx, uint16_t stride) noexcept
	{
		if (idx < 0 || static_cast<size_t>(idx) >= tree.nodeCount) { return 1; }
		PatternNode& n = tree.nodes[static_cast<size_t>(idx)];
		const uint16_t slow = std::max<uint16_t>(1, n.slowDiv);
		n.altStride = std::max<uint16_t>(1, stride);

		if (n.kind == PatternNodeKind::Alt)
		{
			const uint16_t k = std::max<uint16_t>(1, n.childCount);
			const uint16_t effStride = static_cast<uint16_t>(
				std::min<uint32_t>(256u, static_cast<uint32_t>(n.altStride) * static_cast<uint32_t>(slow)));
			n.altStride = effStride;
			const uint16_t childStride = static_cast<uint16_t>(
				std::min<uint32_t>(256u, static_cast<uint32_t>(effStride) * static_cast<uint32_t>(k)));
			uint16_t childLcm = 1;
			for (int16_t c = n.firstChild; c >= 0; c = tree.nodes[static_cast<size_t>(c)].nextSibling)
			{
				childLcm = lcmClamped(childLcm, assignAltStrides(tree, c, childStride));
			}
			const uint32_t total = static_cast<uint32_t>(slow) * static_cast<uint32_t>(k) * static_cast<uint32_t>(childLcm);
			return static_cast<uint16_t>(std::min<uint32_t>(256u, std::max<uint32_t>(1u, total)));
		}

		const uint16_t childStride = static_cast<uint16_t>(
			std::min<uint32_t>(256u, static_cast<uint32_t>(n.altStride) * static_cast<uint32_t>(slow)));
		uint16_t lcm = 1;
		for (int16_t c = n.firstChild; c >= 0; c = tree.nodes[static_cast<size_t>(c)].nextSibling)
		{
			lcm = lcmClamped(lcm, assignAltStrides(tree, c, childStride));
		}
		const uint32_t total = static_cast<uint32_t>(slow) * static_cast<uint32_t>(lcm);
		return static_cast<uint16_t>(std::min<uint32_t>(256u, std::max<uint32_t>(1u, total)));
	}

	// ------------------------------------------------------------------------
	// Tonnetz / Neo-Riemannian Text Preprocessor: tz(<start>: <walk>)
	// ------------------------------------------------------------------------
	enum class TonnetzMode : uint8_t { Chord = 0, Root = 1, Top = 2, Arp = 3, ArpDown = 4, ArpUpDown = 5, Arp8 = 6, Mid = 7, Custom = 8 };
	enum class TonnetzFlavor : uint8_t { Triad = 0, Seventh = 1, Dom7 = 2, Ninth = 3, Sus2 = 4, Sus4 = 5, HalfDim = 6, Dim7 = 7 };

	static QString midiToLiteral(int midi)
	{
		static constexpr const char* kNames[12] = {
			"c", "c#", "d", "d#", "e", "f", "f#", "g", "g#", "a", "a#", "b"
		};
		const int m = std::clamp(midi, 0, NumKeys - 1);
		const int pc = m % 12;
		const int oct = (m / 12) - 1;
		return QStringLiteral("%1%2").arg(QLatin1String(kNames[pc])).arg(oct);
	}

	static bool parseTonnetzHeader(
		const QString& rawHeader, int& outRootPc, bool& outIsMinor,
		TonnetzFlavor& outFlavor, TonnetzMode& outMode, QString& outCustomTemplate, QString* errOut)
	{
		QString h = rawHeader.trimmed();
		outCustomTemplate.clear();
		if (h.isEmpty())
		{
			if (errOut) { *errOut = QStringLiteral("Tonnetz: empty start triad before ':'"); }
			return false;
		}

		outMode = TonnetzMode::Chord;
		const int atPos = h.indexOf(QLatin1Char('@'));
		if (atPos >= 0)
		{
			const QString rawMode = h.mid(atPos + 1).trimmed();
			h = h.left(atPos).trimmed();
			if (rawMode.startsWith(QLatin1Char('{')))
			{
				if (!rawMode.endsWith(QLatin1Char('}')))
				{
					if (errOut) { *errOut = QStringLiteral("Tonnetz: unclosed '@{...}' template"); }
					return false;
				}
				outCustomTemplate = rawMode.mid(1, rawMode.size() - 2).trimmed();
				if (outCustomTemplate.isEmpty())
				{
					if (errOut) { *errOut = QStringLiteral("Tonnetz: empty '@{...}' template"); }
					return false;
				}
				outMode = TonnetzMode::Custom;
			}
			else
			{
				const QString modeStr = rawMode.toLower();
				if (modeStr == QLatin1String("root") || modeStr == QLatin1String("bass")) { outMode = TonnetzMode::Root; }
				else if (modeStr == QLatin1String("top") || modeStr == QLatin1String("melody")) { outMode = TonnetzMode::Top; }
				else if (modeStr == QLatin1String("mid") || modeStr == QLatin1String("middle")) { outMode = TonnetzMode::Mid; }
				else if (modeStr == QLatin1String("arp") || modeStr == QLatin1String("arpu")) { outMode = TonnetzMode::Arp; }
				else if (modeStr == QLatin1String("arpd") || modeStr == QLatin1String("down")) { outMode = TonnetzMode::ArpDown; }
				else if (modeStr == QLatin1String("arpud") || modeStr == QLatin1String("wave")) { outMode = TonnetzMode::ArpUpDown; }
				else if (modeStr == QLatin1String("arp8") || modeStr == QLatin1String("cascade")) { outMode = TonnetzMode::Arp8; }
				else if (modeStr == QLatin1String("chord") || modeStr == QLatin1String("triad")) { outMode = TonnetzMode::Chord; }
				else
				{
					if (errOut) { *errOut = QStringLiteral("Tonnetz: unknown mode '@%1' (use @root, @mid, @top, @arp, @arpd, @arpud, @arp8, or @{...})").arg(modeStr); }
					return false;
				}
			}
		}

		if (h.isEmpty())
		{
			if (errOut) { *errOut = QStringLiteral("Tonnetz: missing start triad"); }
			return false;
		}

		int idx = 0;
		const QChar c0 = h[idx].toLower();
		int basePc = -1;
		switch (c0.unicode())
		{
			case 'c': basePc = 0; break;
			case 'd': basePc = 2; break;
			case 'e': basePc = 4; break;
			case 'f': basePc = 5; break;
			case 'g': basePc = 7; break;
			case 'a': basePc = 9; break;
			case 'b': basePc = 11; break;
			default:
				if (errOut) { *errOut = QStringLiteral("Tonnetz: invalid root '%1'").arg(h); }
				return false;
		}
		++idx;

		int alter = 0;
		while (idx < h.size())
		{
			const QChar ac = h[idx];
			if (ac == QLatin1Char('#') || ac == QLatin1Char('s') || ac == QLatin1Char('S'))
			{
				++alter;
				++idx;
			}
			else if (ac == QLatin1Char('b'))
			{
				--alter;
				++idx;
			}
			else
			{
				break;
			}
		}
		outRootPc = (((basePc + alter) % 12) + 12) % 12;

		const QString qual = h.mid(idx).trimmed().toLower();
		outIsMinor = false;
		outFlavor = TonnetzFlavor::Triad;
		if (qual.isEmpty() || qual == QLatin1String("maj") || qual == QLatin1String("tri"))
		{
			outIsMinor = false;
			outFlavor = TonnetzFlavor::Triad;
		}
		else if (qual == QLatin1String("m") || qual == QLatin1String("min"))
		{
			outIsMinor = true;
			outFlavor = TonnetzFlavor::Triad;
		}
		else if (qual == QLatin1String("m7") || qual == QLatin1String("min7"))
		{
			outIsMinor = true;
			outFlavor = TonnetzFlavor::Seventh;
		}
		else if (qual == QLatin1String("maj7"))
		{
			outIsMinor = false;
			outFlavor = TonnetzFlavor::Seventh;
		}
		else if (qual == QLatin1String("7"))
		{
			outIsMinor = false;
			outFlavor = TonnetzFlavor::Dom7;
		}
		else if (qual == QLatin1String("m9") || qual == QLatin1String("min9"))
		{
			outIsMinor = true;
			outFlavor = TonnetzFlavor::Ninth;
		}
		else if (qual == QLatin1String("maj9") || qual == QLatin1String("9"))
		{
			outIsMinor = false;
			outFlavor = TonnetzFlavor::Ninth;
		}
		else if (qual == QLatin1String("sus2"))
		{
			outIsMinor = false;
			outFlavor = TonnetzFlavor::Sus2;
		}
		else if (qual == QLatin1String("sus4") || qual == QLatin1String("sus"))
		{
			outIsMinor = false;
			outFlavor = TonnetzFlavor::Sus4;
		}
		else if (qual == QLatin1String("m7b5") || qual == QLatin1String("hd"))
		{
			outIsMinor = true;
			outFlavor = TonnetzFlavor::HalfDim;
		}
		else if (qual == QLatin1String("dim7") || qual == QLatin1String("dim"))
		{
			outIsMinor = true;
			outFlavor = TonnetzFlavor::Dim7;
		}
		else
		{
			if (errOut) { *errOut = QStringLiteral("Tonnetz: unsupported triad quality '%1'").arg(qual); }
			return false;
		}
		return true;
	}

	static void splitTonnetzStepFlavor(
		const QString& rawTok, TonnetzFlavor defaultFlavor,
		QString& outOpsUpper, TonnetzFlavor& outFlavor)
	{
		outFlavor = defaultFlavor;
		const QString low = rawTok.toLower();
		struct SuffixRule { const char* sfx; TonnetzFlavor flv; };
		static constexpr SuffixRule kRules[] = {
			{ "m7b5", TonnetzFlavor::HalfDim },
			{ "dim7", TonnetzFlavor::Dim7 },
			{ "maj9", TonnetzFlavor::Ninth },
			{ "maj7", TonnetzFlavor::Seventh },
			{ "sus4", TonnetzFlavor::Sus4 },
			{ "sus2", TonnetzFlavor::Sus2 },
			{ "dim",  TonnetzFlavor::Dim7 },
			{ "tri",  TonnetzFlavor::Triad },
			{ "m9",   TonnetzFlavor::Ninth },
			{ "m7",   TonnetzFlavor::Seventh },
			{ "hd",   TonnetzFlavor::HalfDim },
			{ "9",    TonnetzFlavor::Ninth },
			{ "7",    TonnetzFlavor::Dom7 }
		};
		for (const auto& rule : kRules)
		{
			const QLatin1String sfx(rule.sfx);
			if (low.endsWith(sfx) && low.size() > sfx.size())
			{
				outFlavor = rule.flv;
				outOpsUpper = rawTok.left(rawTok.size() - sfx.size()).toUpper();
				return;
			}
		}
		outOpsUpper = rawTok.toUpper();
	}

	static bool applyTonnetzOp(QChar opUpper, int& rootPc, bool& isMinor)
	{
		switch (opUpper.unicode())
		{
			case 'P': // Parallel: C <-> Cm
				isMinor = !isMinor;
				return true;
			case 'R': // Relative: C <-> Am
				rootPc = (rootPc + (isMinor ? 3 : 9)) % 12;
				isMinor = !isMinor;
				return true;
			case 'L': // Leading-tone (Leittonwechsel): C <-> Em
				rootPc = (rootPc + (isMinor ? 8 : 4)) % 12;
				isMinor = !isMinor;
				return true;
			case 'N': // Nebenverwandt (RLP): C <-> Fm
				rootPc = (rootPc + (isMinor ? 7 : 5)) % 12;
				isMinor = !isMinor;
				return true;
			case 'S': // Slide (LPR): C <-> C#m
				rootPc = (rootPc + (isMinor ? 11 : 1)) % 12;
				isMinor = !isMinor;
				return true;
			case 'X': // Hexatonic pole (LPL): C <-> Abm
				rootPc = (rootPc + (isMinor ? 4 : 8)) % 12;
				isMinor = !isMinor;
				return true;
			default:
				return false;
		}
	}

	static int nearestMidiForPc(int targetPc, int refMidi)
	{
		int best = refMidi;
		int bestDist = 999;
		const int baseOct = std::max(0, (refMidi / 12) - 1);
		for (int o = baseOct; o <= baseOct + 2; ++o)
		{
			const int cand = o * 12 + targetPc;
			if (cand < 12 || cand > 115) { continue; }
			const int d = std::abs(cand - refMidi);
			if (d < bestDist)
			{
				bestDist = d;
				best = cand;
			}
		}
		return best;
	}

	static std::vector<int> flavorPitchClasses(int rootPc, bool isMinor, TonnetzFlavor flavor)
	{
		const int third = (rootPc + (isMinor ? 3 : 4)) % 12;
		const int fifth = (rootPc + 7) % 12;
		switch (flavor)
		{
			case TonnetzFlavor::Triad:
				return { rootPc, third, fifth };
			case TonnetzFlavor::Seventh:
				return { rootPc, third, fifth, (rootPc + (isMinor ? 10 : 11)) % 12 };
			case TonnetzFlavor::Dom7:
				return { rootPc, third, fifth, (rootPc + 10) % 12 };
			case TonnetzFlavor::Ninth:
				return { rootPc, third, fifth, (rootPc + (isMinor ? 10 : 11)) % 12, (rootPc + 2) % 12 };
			case TonnetzFlavor::Sus2:
				return { rootPc, (rootPc + 2) % 12, fifth };
			case TonnetzFlavor::Sus4:
				return { rootPc, (rootPc + 5) % 12, fifth };
			case TonnetzFlavor::HalfDim:
				return { rootPc, (rootPc + 3) % 12, (rootPc + 6) % 12, (rootPc + 10) % 12 };
			case TonnetzFlavor::Dim7:
				return { rootPc, (rootPc + 3) % 12, (rootPc + 6) % 12, (rootPc + 9) % 12 };
		}
		return { rootPc, third, fifth };
	}

	static std::vector<int> initialChordVoicing(
		int rootPc, bool isMinor, TonnetzFlavor flavor, int baseOctave)
	{
		const int rootMidi = std::clamp((baseOctave + 1) * 12 + rootPc, 24, 96);
		const int thirdInt = isMinor ? 3 : 4;
		const int sevInt = isMinor ? 10 : 11;
		switch (flavor)
		{
			case TonnetzFlavor::Triad:
				return { rootMidi, rootMidi + thirdInt, rootMidi + 7 };
			case TonnetzFlavor::Seventh:
				return { rootMidi, rootMidi + thirdInt, rootMidi + 7, rootMidi + sevInt };
			case TonnetzFlavor::Dom7:
				return { rootMidi, rootMidi + thirdInt, rootMidi + 7, rootMidi + 10 };
			case TonnetzFlavor::Ninth:
				return { rootMidi, rootMidi + thirdInt, rootMidi + 7, rootMidi + sevInt, rootMidi + 14 };
			case TonnetzFlavor::Sus2:
				return { rootMidi, rootMidi + 2, rootMidi + 7 };
			case TonnetzFlavor::Sus4:
				return { rootMidi, rootMidi + 5, rootMidi + 7 };
			case TonnetzFlavor::HalfDim:
				return { rootMidi, rootMidi + 3, rootMidi + 6, rootMidi + 10 };
			case TonnetzFlavor::Dim7:
				return { rootMidi, rootMidi + 3, rootMidi + 6, rootMidi + 9 };
		}
		return { rootMidi, rootMidi + thirdInt, rootMidi + 7 };
	}

	static std::vector<int> voiceLeadCloseSet(
		const std::vector<int>& pcsIn, const std::vector<int>& prev, int homeCenter)
	{
		std::vector<int> pcs = pcsIn;
		std::sort(pcs.begin(), pcs.end());
		pcs.erase(std::unique(pcs.begin(), pcs.end()), pcs.end());
		const int n = static_cast<int>(pcs.size());
		if (n == 0) { return prev; }

		const int baseOct = std::clamp((homeCenter / 12) - 1, 1, 7);
		std::vector<int> best;
		int bestCost = 10000000;

		for (int oct = baseOct; oct <= baseOct + 2; ++oct)
		{
			for (int rot = 0; rot < n; ++rot)
			{
				std::vector<int> cand;
				cand.reserve(static_cast<size_t>(n));
				int cur = oct * 12 + pcs[static_cast<size_t>(rot)];
				if (cur < 12 || cur > 108) { continue; }
				cand.push_back(cur);
				for (int k = 1; k < n; ++k)
				{
					const int pc = pcs[static_cast<size_t>((rot + k) % n)];
					int next = ((cur / 12) * 12) + pc;
					if (next <= cur) { next += 12; }
					cand.push_back(next);
					cur = next;
				}
				if (cand.back() > 115) { continue; }

				int moveCost = 0;
				if (!prev.empty())
				{
					if (prev.size() == cand.size())
					{
						for (size_t i = 0; i < cand.size(); ++i)
						{
							moveCost += std::abs(cand[i] - prev[i]);
						}
					}
					else
					{
						int sumA = 0;
						for (int c : cand)
						{
							int d = 999;
							for (int p : prev) { d = std::min(d, std::abs(c - p)); }
							sumA += d;
						}
						int sumB = 0;
						for (int p : prev)
						{
							int d = 999;
							for (int c : cand) { d = std::min(d, std::abs(c - p)); }
							sumB += d;
						}
						moveCost = (sumA + sumB) / 2;
					}
					// Keep outer voices (top melody & bottom bass) cohesive
					moveCost += std::abs(cand.back() - prev.back()) * 2;
					moveCost += std::abs(cand.front() - prev.front());
				}

				int sumMidi = 0;
				for (int m : cand) { sumMidi += m; }
				const int centroid = sumMidi / n;
				const int drift = std::abs(centroid - homeCenter);
				const int driftPenalty = (drift > 2) ? (drift - 2) * 3 : 0;
				const int total = moveCost * 4 + driftPenalty;

				if (total < bestCost)
				{
					bestCost = total;
					best = std::move(cand);
				}
			}
		}
		return best.empty() ? prev : best;
	}

	static std::vector<int> voiceLeadChord(
		int rootPc, bool isMinor, TonnetzFlavor flavor,
		const std::vector<int>& prev, int homeCenter)
	{
		const std::vector<int> pcs = flavorPitchClasses(rootPc, isMinor, flavor);
		if (flavor == TonnetzFlavor::Ninth && pcs.size() == 5)
		{
			// Voice-lead the 4-note 7th core smoothly, then place the 9th cleanly in the upper register
			std::vector<int> corePcs(pcs.begin(), pcs.begin() + 4);
			std::vector<int> prevCore = (prev.size() >= 4)
				? std::vector<int>(prev.begin(), prev.begin() + 4)
				: prev;
			std::vector<int> voiced = voiceLeadCloseSet(corePcs, prevCore, homeCenter);
			if (voiced.size() >= 2)
			{
				const int ninthPc = pcs[4];
				const int refTop = prev.empty() ? (voiced.back() + 2) : prev.back();
				int ninthMidi = nearestMidiForPc(ninthPc, refTop);
				while (ninthMidi <= voiced[1]) { ninthMidi += 12; }
				if (ninthMidi > voiced.back() + 7 && ninthMidi - 12 > voiced[1]) { ninthMidi -= 12; }
				if (std::find(voiced.begin(), voiced.end(), ninthMidi) == voiced.end())
				{
					voiced.push_back(ninthMidi);
				}
				std::sort(voiced.begin(), voiced.end());
			}
			return voiced;
		}
		return voiceLeadCloseSet(pcs, prev, homeCenter);
	}

	static int chordToneMidi(const std::vector<int>& mids, int idx)
	{
		const int n = static_cast<int>(mids.size());
		if (n <= 0) { return 60; }
		int oct = idx / n;
		int rem = idx % n;
		if (rem < 0)
		{
			rem += n;
			--oct;
		}
		return std::clamp(mids[static_cast<size_t>(rem)] + oct * 12, 12, 115);
	}

	static QString expandCustomTonnetzTemplate(const QString& tmpl, const std::vector<int>& mids)
	{
		QString out;
		out.reserve(tmpl.size() * 3 + 4);
		out.append(QLatin1Char('['));
		int i = 0;
		const int n = tmpl.size();
		while (i < n)
		{
			const QChar ch = tmpl[i];
			// Preserve postfix modifiers (*N, /N, @W) verbatim with their numeric argument
			if (ch == QLatin1Char('*') || ch == QLatin1Char('/') || ch == QLatin1Char('@'))
			{
				out.append(ch);
				++i;
				while (i < n && (tmpl[i].isDigit() || tmpl[i] == QLatin1Char('.')))
				{
					out.append(tmpl[i]);
					++i;
				}
				continue;
			}
			// Signed integer chord-tone index (e.g., 0, 1, 2, 3, -1)
			if (ch.isDigit() || (ch == QLatin1Char('-') && i + 1 < n && tmpl[i + 1].isDigit()))
			{
				const int start = i;
				if (ch == QLatin1Char('-')) { ++i; }
				while (i < n && tmpl[i].isDigit()) { ++i; }
				bool ok = false;
				const int idx = tmpl.mid(start, i - start).toInt(&ok);
				if (ok)
				{
					out.append(midiToLiteral(chordToneMidi(mids, idx)));
				}
				else
				{
					out.append(tmpl.mid(start, i - start));
				}
				continue;
			}
			out.append(ch);
			++i;
		}
		out.append(QLatin1Char(']'));
		return out;
	}

	static QString emitTonnetzStep(
		int rootPc, TonnetzMode mode,
		const QString& customTemplate, const std::vector<int>& mids, int baseOctave)
	{
		if (mode == TonnetzMode::Root)
		{
			const int targetRef = std::clamp((baseOctave + 1) * 12 + 4, 24, 96);
			return midiToLiteral(nearestMidiForPc(rootPc, targetRef));
		}

		if (mids.empty()) { return QStringLiteral("~"); }

		if (mode == TonnetzMode::Mid)
		{
			return midiToLiteral(mids[std::min<size_t>(1, mids.size() - 1)]);
		}
		if (mode == TonnetzMode::Top)
		{
			return midiToLiteral(mids.back());
		}
		if (mode == TonnetzMode::Custom)
		{
			return expandCustomTonnetzTemplate(customTemplate, mids);
		}

		auto toList = [](const std::vector<int>& v) {
			QStringList s;
			s.reserve(static_cast<int>(v.size()));
			for (int m : v) { s.append(midiToLiteral(m)); }
			return s;
		};

		if (mode == TonnetzMode::Arp)
		{
			return QStringLiteral("[%1]").arg(toList(mids).join(QLatin1Char(' ')));
		}
		if (mode == TonnetzMode::ArpDown)
		{
			std::vector<int> rev(mids.rbegin(), mids.rend());
			return QStringLiteral("[%1]").arg(toList(rev).join(QLatin1Char(' ')));
		}
		if (mode == TonnetzMode::ArpUpDown)
		{
			std::vector<int> wave = (mids.size() >= 4)
				? std::vector<int>{ mids[0], mids[1], mids[2], mids[3] }
				: std::vector<int>{ mids[0], mids[1], mids[2], mids[1] };
			return QStringLiteral("[%1]").arg(toList(wave).join(QLatin1Char(' ')));
		}
		if (mode == TonnetzMode::Arp8)
		{
			const int hi0 = std::min(115, mids[0] + 12);
			const int hi1 = std::min(115, mids[std::min<size_t>(1, mids.size() - 1)] + 12);
			std::vector<int> casc = (mids.size() >= 4)
				? std::vector<int>{ mids[0], mids[1], mids[2], mids[3], hi0, mids[3], mids[2], mids[1] }
				: std::vector<int>{ mids[0], mids[1], mids[2], hi0, hi1, hi0, mids[2], mids[1] };
			return QStringLiteral("[%1]").arg(toList(casc).join(QLatin1Char(' ')));
		}
		return QStringLiteral("(%1)").arg(toList(mids).join(QLatin1Char(',')));
	}

	static bool expandSingleTonnetz(
		const QString& body, int baseOctave, QString& outExpanded, QString* errOut)
	{
		const int colonPos = body.indexOf(QLatin1Char(':'));
		if (colonPos < 0)
		{
			if (errOut) { *errOut = QStringLiteral("Tonnetz: expected 'tz(<start>: <walk>)'"); }
			return false;
		}

		int homeRoot = 0;
		bool homeMinor = false;
		TonnetzFlavor homeFlavor = TonnetzFlavor::Triad;
		TonnetzMode mode = TonnetzMode::Chord;
		QString customTemplate;
		if (!parseTonnetzHeader(body.left(colonPos), homeRoot, homeMinor, homeFlavor, mode, customTemplate, errOut))
		{
			return false;
		}

		const QString walk = body.mid(colonPos + 1);
		int curRoot = homeRoot;
		bool curMinor = homeMinor;
		TonnetzFlavor curFlavor = homeFlavor;
		std::vector<int> voiced = initialChordVoicing(homeRoot, homeMinor, homeFlavor, baseOctave);
		int sumHome = 0;
		for (int m : voiced) { sumHome += m; }
		const int homeCenter = voiced.empty() ? 60 : (sumHome / static_cast<int>(voiced.size()));

		QString out;
		out.reserve(walk.size() * 4 + 8);
		out.append(QLatin1Char('['));

		int stepIdx = 0;
		int lastRandOp = -1;
		int i = 0;
		const int n = walk.size();
		while (i < n)
		{
			const QChar ch = walk[i];
			if (ch.isSpace() || ch == QLatin1Char('[') || ch == QLatin1Char(']')
				|| ch == QLatin1Char('<') || ch == QLatin1Char('>') || ch == QLatin1Char('|')
				|| ch == QLatin1Char('~') || ch == QLatin1Char('_') || ch == QLatin1Char(','))
			{
				out.append(ch);
				++i;
				continue;
			}

			// Preserve postfix modifiers (*N, /N, @W, (k,n)) directly after a token or group
			if (ch == QLatin1Char('*') || ch == QLatin1Char('/') || ch == QLatin1Char('@'))
			{
				out.append(ch);
				++i;
				while (i < n && (walk[i].isDigit() || walk[i] == QLatin1Char('.')))
				{
					out.append(walk[i]);
					++i;
				}
				continue;
			}
			if (ch == QLatin1Char('('))
			{
				int closeP = walk.indexOf(QLatin1Char(')'), i);
				if (closeP < 0)
				{
					if (errOut) { *errOut = QStringLiteral("Tonnetz: unclosed '(' inside walk"); }
					return false;
				}
				out.append(walk.mid(i, closeP - i + 1));
				i = closeP + 1;
				continue;
			}

			// Read transform token + optional per-step flavor suffix (e.g., PR7, NPmaj7, Pdim7, Rm7b5, L9)
			const int start = i;
			while (i < n && !walk[i].isSpace()
				&& walk[i] != QLatin1Char('[') && walk[i] != QLatin1Char(']')
				&& walk[i] != QLatin1Char('<') && walk[i] != QLatin1Char('>')
				&& walk[i] != QLatin1Char('|') && walk[i] != QLatin1Char(',')
				&& walk[i] != QLatin1Char('*') && walk[i] != QLatin1Char('/')
				&& walk[i] != QLatin1Char('@') && walk[i] != QLatin1Char('(')
				&& walk[i] != QLatin1Char('~') && walk[i] != QLatin1Char('_'))
			{
				++i;
			}
			const QString tok = walk.mid(start, i - start);
			QString up;
			TonnetzFlavor stepFlavor = homeFlavor;
			splitTonnetzStepFlavor(tok, homeFlavor, up, stepFlavor);

			bool changed = false;
			if (up == QLatin1String(".") || up == QLatin1String("0"))
			{
				if (stepFlavor != curFlavor)
				{
					changed = true;
				}
			}
			else if (up == QLatin1String("H"))
			{
				curRoot = homeRoot;
				curMinor = homeMinor;
				changed = true;
				lastRandOp = -1;
			}
			else if (up == QLatin1String("?"))
			{
				static constexpr QChar kRandOps[3] = { QLatin1Char('P'), QLatin1Char('L'), QLatin1Char('R') };
				uint32_t h = static_cast<uint32_t>(stepIdx * 2654435761u)
					^ static_cast<uint32_t>((homeRoot + 1) * 2246822519u)
					^ static_cast<uint32_t>((curRoot + 3) * 3266489917u)
					^ (curMinor ? 0x9E3779B9u : 0x85EBCA6Bu);
				h ^= h >> 13;
				h *= 0x5bd1e995u;
				h ^= h >> 15;
				int pick = static_cast<int>(h % 3u);
				if (pick == lastRandOp) { pick = (pick + 1) % 3; }
				lastRandOp = pick;
				applyTonnetzOp(kRandOps[pick], curRoot, curMinor);
				changed = true;
			}
			else
			{
				for (const QChar op : up)
				{
					if (!applyTonnetzOp(op, curRoot, curMinor))
					{
						if (errOut) { *errOut = QStringLiteral("Tonnetz: unknown transform '%1'").arg(tok); }
						return false;
					}
				}
				changed = true;
				lastRandOp = -1;
			}

			if (changed)
			{
				voiced = voiceLeadChord(curRoot, curMinor, stepFlavor, voiced, homeCenter);
				curFlavor = stepFlavor;
			}

			out.append(emitTonnetzStep(curRoot, mode, customTemplate, voiced, baseOctave));
			++stepIdx;
		}

		if (stepIdx == 0)
		{
			if (errOut) { *errOut = QStringLiteral("Tonnetz: empty walk after ':'"); }
			return false;
		}
		out.append(QLatin1Char(']'));
		outExpanded = out;
		return true;
	}

	static bool expandTonnetzExpressions(
		const QString& input, int baseOctave, QString& output, QString* errOut)
	{
		if (!input.contains(QLatin1String("tz("), Qt::CaseInsensitive))
		{
			output = input;
			return true;
		}

		QString result;
		result.reserve(input.size() * 2);
		int pos = 0;
		const int n = input.size();
		while (pos < n)
		{
			const bool atWordBoundary = (pos == 0) || (!input[pos - 1].isLetterOrNumber() && input[pos - 1] != QLatin1Char('_'));
			if (atWordBoundary && pos + 3 <= n
				&& input[pos].toLower() == QLatin1Char('t')
				&& input[pos + 1].toLower() == QLatin1Char('z')
				&& input[pos + 2] == QLatin1Char('('))
			{
				int depth = 1;
				int j = pos + 3;
				while (j < n && depth > 0)
				{
					if (input[j] == QLatin1Char('(')) { ++depth; }
					else if (input[j] == QLatin1Char(')')) { --depth; }
					++j;
				}
				if (depth != 0)
				{
					if (errOut) { *errOut = QStringLiteral("Tonnetz: unclosed 'tz('"); }
					return false;
				}
				const QString body = input.mid(pos + 3, j - (pos + 3) - 1);
				QString expanded;
				if (!expandSingleTonnetz(body, baseOctave, expanded, errOut))
				{
					return false;
				}
				result.append(expanded);
				pos = j;
			}
			else
			{
				result.append(input[pos]);
				++pos;
			}
		}
		output = result;
		return true;
	}

	template <size_t MaxNodes>
	static bool compileTree(
		const QString& text, bool scalarOnly, CompiledPatternTree<MaxNodes>& outTree, QString* errOut,
		const QHash<QString, int>* customMnemonics = nullptr)
	{
		outTree = CompiledPatternTree<MaxNodes>{};
		const QString trimmed = text.trimmed();
		if (trimmed.isEmpty())
		{
			outTree.valid = true;
			outTree.empty = true;
			outTree.cyclePasses = 1;
			return true;
		}

		Parser<MaxNodes> parser{QStringView{trimmed}, 0, scalarOnly, outTree, errOut, customMnemonics};
		const int16_t root = parser.parseGroup(PatternNodeKind::Seq, QLatin1Char('\0'));
		if (root < 0)
		{
			outTree.valid = false;
			outTree.empty = true;
			return false;
		}

		outTree.rootIdx = root;
		const PatternNode& rn = outTree.nodes[static_cast<size_t>(root)];
		if (rn.kind == PatternNodeKind::Stack)
		{
			outTree.layerCount = std::max<uint16_t>(1, rn.childCount);
			uint16_t maxSteps = 0;
			for (int16_t c = rn.firstChild; c >= 0; c = outTree.nodes[static_cast<size_t>(c)].nextSibling)
			{
				maxSteps = std::max(maxSteps, outTree.nodes[static_cast<size_t>(c)].childCount);
			}
			outTree.topStepCount = maxSteps;
		}
		else
		{
			outTree.layerCount = 1;
			outTree.topStepCount = rn.childCount;
		}
		outTree.empty = (outTree.topStepCount == 0);
		outTree.cyclePasses = outTree.empty ? 1 : assignAltStrides(outTree, root, 1);
		outTree.valid = true;
		return true;
	}

	static bool compileFull(
		const MidiFxDeviceConfig& cfg, CompiledMidiPattern& outPat, QString* errOut,
		const QHash<QString, int>* customMnemonics = nullptr)
	{
		outPat = CompiledMidiPattern{};
		QString err;
		QString expandedNotes;
		if (!expandTonnetzExpressions(cfg.patternNotes, cfg.patternBaseOctave, expandedNotes, &err))
		{
			if (errOut) { *errOut = tr("Notes: %1").arg(err); }
			return false;
		}
		if (!compileTree(expandedNotes, false, outPat.notes, &err, customMnemonics))
		{
			if (errOut) { *errOut = tr("Notes: %1").arg(err); }
			return false;
		}
		if (!compileTree(cfg.patternDur, true, outPat.dur, &err))
		{
			if (errOut) { *errOut = tr("Dur: %1").arg(err); }
			return false;
		}
		if (!compileTree(cfg.patternOct, true, outPat.oct, &err))
		{
			if (errOut) { *errOut = tr("Oct: %1").arg(err); }
			return false;
		}
		if (!compileTree(cfg.patternVel, true, outPat.vel, &err))
		{
			if (errOut) { *errOut = tr("Vel: %1").arg(err); }
			return false;
		}
		outPat.valid = true;
		return true;
	}

	// ------------------------------------------------------------------------
	// Real-Time Zero-Allocation Evaluation Helpers
	// ------------------------------------------------------------------------

	template <size_t MaxNodes>
	static int16_t nthChild(const CompiledPatternTree<MaxNodes>& tree, const PatternNode& parent, uint16_t idx) noexcept
	{
		int16_t c = parent.firstChild;
		for (uint16_t i = 0; i < idx && c >= 0; ++i)
		{
			c = tree.nodes[static_cast<size_t>(c)].nextSibling;
		}
		return c;
	}

	template <size_t MaxNodes>
	static void collectScalarNode(
		const CompiledPatternTree<MaxNodes>& tree, int16_t idx, int64_t pass,
		float* outVals, size_t& outCount, size_t maxOut) noexcept
	{
		if (idx < 0 || static_cast<size_t>(idx) >= tree.nodeCount || outCount >= maxOut) { return; }
		const PatternNode& n = tree.nodes[static_cast<size_t>(idx)];
		const uint8_t reps = std::max<uint8_t>(1, n.repeatCount);
		for (uint8_t r = 0; r < reps && outCount < maxOut; ++r)
		{
			if (n.kind == PatternNodeKind::Atom)
			{
				outVals[outCount++] = n.value;
			}
			else if (n.kind == PatternNodeKind::Alt && n.childCount > 0)
			{
				const int64_t stride = std::max<int64_t>(1, n.altStride);
				const uint16_t pick = static_cast<uint16_t>(((pass / stride) % n.childCount + n.childCount) % n.childCount);
				const int16_t chosen = nthChild(tree, n, pick);
				collectScalarNode(tree, chosen, pass, outVals, outCount, maxOut);
			}
			else if (n.kind == PatternNodeKind::Seq)
			{
				for (int16_t c = n.firstChild; c >= 0 && outCount < maxOut; c = tree.nodes[static_cast<size_t>(c)].nextSibling)
				{
					collectScalarNode(tree, c, pass, outVals, outCount, maxOut);
				}
			}
		}
	}

	template <size_t MaxNodes>
	static size_t evaluateScalarPass(
		const CompiledPatternTree<MaxNodes>& tree, int64_t pass,
		std::array<float, 64>& outVals, float fallback) noexcept
	{
		size_t count = 0;
		if (tree.valid && !tree.empty && tree.rootIdx >= 0)
		{
			collectScalarNode(tree, tree.rootIdx, std::max<int64_t>(0, pass), outVals.data(), count, outVals.size());
		}
		if (count == 0)
		{
			outVals[0] = fallback;
			return 1;
		}
		return count;
	}

	static bool isCycleRate(int rateMode) noexcept
	{
		return rateMode >= 5;
	}

	static double baseStepOrCycleTicks(int rateMode) noexcept
	{
		const double bar = static_cast<double>(DefaultTicksPerBar);
		switch (rateMode)
		{
			case 0: return bar / 16.0; // 1/16 (12 ticks)
			case 1: return bar / 8.0;  // 1/8  (24 ticks)
			case 2: return bar / 12.0; // 1/8T (16 ticks)
			case 3: return bar / 4.0;  // 1/4  (48 ticks)
			case 4: return bar / 32.0; // 1/32 (6 ticks)
			case 5: return bar;        // 1 Bar cycle (192 ticks)
			case 6: return bar * 2.0;  // 2 Bars cycle (384 ticks)
			case 7: return bar * 0.5;  // 1/2 Bar cycle (96 ticks)
			case 8: return bar * 4.0;  // 4 Bars cycle (768 ticks)
			default: return bar / 8.0;
		}
	}

	struct ChordVoiceSpec
	{
		float value = 0.0f;
		bool isLiteralMidi = false;
		bool literalHasOctave = false;
		uint8_t velPct = 100;
		uint8_t probPct = 100;
		int8_t octaveShift = 0;
	};

	struct FlatNoteEvent
	{
		enum class Kind : uint8_t { Note = 0, Rest = 1, Tie = 2 };
		Kind kind = Kind::Rest;
		double startTick = 0.0;
		double endTick = 0.0;
		uint8_t voiceCount = 0;
		std::array<ChordVoiceSpec, 6> voices{};
	};

	static constexpr size_t kMaxFlatPassEvents = 128;

	static void collectChordVoices(
		const CompiledPatternTree<kMaxPatternNodes>& tree, int16_t idx, int64_t pass,
		FlatNoteEvent& ev, uint8_t inheritedProbPct = 100, int8_t inheritedOctShift = 0) noexcept
	{
		if (idx < 0 || static_cast<size_t>(idx) >= tree.nodeCount || ev.voiceCount >= ev.voices.size()) { return; }
		const PatternNode& n = tree.nodes[static_cast<size_t>(idx)];
		const uint8_t effProb = static_cast<uint8_t>((static_cast<int>(inheritedProbPct) * static_cast<int>(n.probPct)) / 100);
		const int8_t effOct = static_cast<int8_t>(std::clamp(static_cast<int>(inheritedOctShift) + static_cast<int>(n.octaveShift), -4, 4));
		if (n.kind == PatternNodeKind::Atom)
		{
			ev.voices[ev.voiceCount++] = ChordVoiceSpec{
				n.value, n.isLiteralMidi, n.literalHasOctave, n.atomVelPct, effProb, effOct};
		}
		else if (n.kind == PatternNodeKind::Alt && n.childCount > 0)
		{
			const int64_t stride = std::max<int64_t>(1, n.altStride);
			const uint16_t pick = static_cast<uint16_t>(((pass / stride) % n.childCount + n.childCount) % n.childCount);
			collectChordVoices(tree, nthChild(tree, n, pick), pass, ev, effProb, effOct);
		}
		else if (n.kind == PatternNodeKind::Chord || n.kind == PatternNodeKind::Seq || n.kind == PatternNodeKind::Stack)
		{
			for (int16_t c = n.firstChild; c >= 0 && ev.voiceCount < ev.voices.size();
				c = tree.nodes[static_cast<size_t>(c)].nextSibling)
			{
				collectChordVoices(tree, c, pass, ev, effProb, effOct);
			}
		}
	}

	static void pushOrMergeFlatEvent(
		std::array<FlatNoteEvent, kMaxFlatPassEvents>& out, size_t& count,
		const FlatNoteEvent& ev, size_t tieFloorIdx) noexcept
	{
		if (ev.endTick <= ev.startTick + 1e-7) { return; }
		if (ev.kind == FlatNoteEvent::Kind::Tie && count > tieFloorIdx)
		{
			FlatNoteEvent& prev = out[count - 1];
			if (prev.kind == FlatNoteEvent::Kind::Note && std::abs(prev.endTick - ev.startTick) < 1e-4)
			{
				prev.endTick = ev.endTick;
				return;
			}
		}
		if (count < out.size())
		{
			out[count++] = ev;
		}
	}

	static void flattenNode(
		const CompiledPatternTree<kMaxPatternNodes>& tree, int16_t idx, int64_t pass,
		double spanStart, double spanEnd,
		std::array<FlatNoteEvent, kMaxFlatPassEvents>& out, size_t& outCount,
		size_t tieFloorIdx, uint8_t inheritedProbPct = 100, int8_t inheritedOctShift = 0) noexcept
	{
		if (idx < 0 || static_cast<size_t>(idx) >= tree.nodeCount || spanEnd <= spanStart + 1e-7 || outCount >= out.size())
		{
			return;
		}
		const PatternNode& n = tree.nodes[static_cast<size_t>(idx)];
		const uint8_t effProb = static_cast<uint8_t>((static_cast<int>(inheritedProbPct) * static_cast<int>(n.probPct)) / 100);
		const int8_t effOct = static_cast<int8_t>(std::clamp(static_cast<int>(inheritedOctShift) + static_cast<int>(n.octaveShift), -4, 4));
		const uint8_t slow = std::max<uint8_t>(1, n.slowDiv);
		const uint8_t reps = std::max<uint8_t>(1, n.repeatCount);
		const double repDur = (spanEnd - spanStart) / static_cast<double>(reps);

		for (uint8_t r = 0; r < reps && outCount < out.size(); ++r)
		{
			const double s0 = spanStart + repDur * static_cast<double>(r);
			const double s1 = (r + 1 == reps) ? spanEnd : (spanStart + repDur * static_cast<double>(r + 1));

			// For Atom / Chord / Euclid / Stack with /N slow: trigger only on slice 0 of every N cycles
			if (slow > 1 && n.kind != PatternNodeKind::Alt && n.kind != PatternNodeKind::Seq)
			{
				const int64_t stride = std::max<int64_t>(1, n.altStride);
				const int64_t slowPhase = ((pass / stride) % slow + slow) % slow;
				if (slowPhase != 0)
				{
					FlatNoteEvent restEv;
					restEv.kind = FlatNoteEvent::Kind::Rest;
					restEv.startTick = s0;
					restEv.endTick = s1;
					pushOrMergeFlatEvent(out, outCount, restEv, tieFloorIdx);
					continue;
				}
			}

			switch (n.kind)
			{
				case PatternNodeKind::Atom:
				{
					FlatNoteEvent ev;
					ev.kind = FlatNoteEvent::Kind::Note;
					ev.startTick = s0;
					ev.endTick = s1;
					ev.voiceCount = 1;
					ev.voices[0] = ChordVoiceSpec{
						n.value, n.isLiteralMidi, n.literalHasOctave, n.atomVelPct, effProb, effOct};
					pushOrMergeFlatEvent(out, outCount, ev, tieFloorIdx);
					break;
				}
				case PatternNodeKind::Rest:
				{
					FlatNoteEvent ev;
					ev.kind = FlatNoteEvent::Kind::Rest;
					ev.startTick = s0;
					ev.endTick = s1;
					pushOrMergeFlatEvent(out, outCount, ev, tieFloorIdx);
					break;
				}
				case PatternNodeKind::Tie:
				{
					FlatNoteEvent ev;
					ev.kind = FlatNoteEvent::Kind::Tie;
					ev.startTick = s0;
					ev.endTick = s1;
					pushOrMergeFlatEvent(out, outCount, ev, tieFloorIdx);
					break;
				}
				case PatternNodeKind::Chord:
				{
					FlatNoteEvent ev;
					ev.kind = FlatNoteEvent::Kind::Note;
					ev.startTick = s0;
					ev.endTick = s1;
					collectChordVoices(tree, idx, pass, ev, inheritedProbPct, inheritedOctShift);
					if (ev.voiceCount == 0) { ev.kind = FlatNoteEvent::Kind::Rest; }
					pushOrMergeFlatEvent(out, outCount, ev, tieFloorIdx);
					break;
				}
				case PatternNodeKind::Alt:
				{
					if (n.childCount > 0)
					{
						const int64_t stride = std::max<int64_t>(1, n.altStride);
						const uint16_t pick = static_cast<uint16_t>(
							((pass / stride) % n.childCount + n.childCount) % n.childCount);
						flattenNode(tree, nthChild(tree, n, pick), pass, s0, s1, out, outCount, tieFloorIdx, effProb, effOct);
					}
					break;
				}
				case PatternNodeKind::Euclid:
				{
					const int steps = std::max<int>(1, n.euclidSteps);
					const int pulses = std::clamp<int>(n.euclidPulses, 0, steps);
					const int rot = static_cast<int>(n.euclidRot);
					const double stepLen = (s1 - s0) / static_cast<double>(steps);
					for (int step = 0; step < steps && outCount < out.size(); ++step)
					{
						const double es0 = s0 + stepLen * static_cast<double>(step);
						const double es1 = (step + 1 == steps) ? s1 : (s0 + stepLen * static_cast<double>(step + 1));
						const int shifted = (((step - rot) % steps) + steps) % steps;
						const bool hit = pulses > 0 && (((shifted * pulses) % steps) < pulses);
						if (hit && n.firstChild >= 0)
						{
							flattenNode(tree, n.firstChild, pass, es0, es1, out, outCount, tieFloorIdx, effProb, effOct);
						}
						else
						{
							FlatNoteEvent restEv;
							restEv.kind = FlatNoteEvent::Kind::Rest;
							restEv.startTick = es0;
							restEv.endTick = es1;
							pushOrMergeFlatEvent(out, outCount, restEv, tieFloorIdx);
						}
					}
					break;
				}
				case PatternNodeKind::Seq:
				{
					double weightSum = 0.0;
					for (int16_t c = n.firstChild; c >= 0; c = tree.nodes[static_cast<size_t>(c)].nextSibling)
					{
						weightSum += std::max(0.0625, static_cast<double>(tree.nodes[static_cast<size_t>(c)].weight));
					}
					if (weightSum <= 0.0) { break; }

					// If /N slow is applied to a Seq group (e.g. `[0 2 4 7]/2`), slice weightSum across N cycles
					const double sliceDur = weightSum / static_cast<double>(slow);
					const int64_t stride = std::max<int64_t>(1, n.altStride);
					const int64_t sliceIdx = (slow > 1) ? (((pass / stride) % slow + slow) % slow) : 0;
					const double winW0 = static_cast<double>(sliceIdx) * sliceDur;
					const double winW1 = (sliceIdx + 1 == slow) ? weightSum : (winW0 + sliceDur);

					double acc = 0.0;
					for (int16_t c = n.firstChild; c >= 0 && outCount < out.size();)
					{
						const int16_t nextC = tree.nodes[static_cast<size_t>(c)].nextSibling;
						const double w = std::max(0.0625, static_cast<double>(tree.nodes[static_cast<size_t>(c)].weight));
						const double cW0 = acc;
						acc += w;
						const double cW1 = acc;
						if (cW1 > winW0 + 1e-7 && cW0 < winW1 - 1e-7)
						{
							const double ov0 = std::max(cW0, winW0);
							const double ov1 = std::min(cW1, winW1);
							const double cs0 = s0 + (s1 - s0) * ((ov0 - winW0) / sliceDur);
							const double cs1 = (ov1 >= winW1 - 1e-7) ? s1 : (s0 + (s1 - s0) * ((ov1 - winW0) / sliceDur));
							flattenNode(tree, c, pass, cs0, cs1, out, outCount, tieFloorIdx, effProb, effOct);
						}
						c = nextC;
					}
					break;
				}
				case PatternNodeKind::Stack:
				{
					for (int16_t c = n.firstChild; c >= 0 && outCount < out.size();
						c = tree.nodes[static_cast<size_t>(c)].nextSibling)
					{
						const size_t layerFloor = outCount;
						flattenNode(tree, c, pass, s0, s1, out, outCount, layerFloor, effProb, effOct);
					}
					break;
				}
			}
		}
	}

	static double computeSeqLayerWeights(
		const CompiledPatternTree<kMaxPatternNodes>& tree, const PatternNode& seqNode,
		const std::array<float, 64>& durVals, size_t durCount,
		std::array<double, 128>& outSlotWeights, size_t& outSlotCount) noexcept
	{
		outSlotCount = 0;
		double weightSum = 0.0;
		for (int16_t c = seqNode.firstChild; c >= 0 && outSlotCount < outSlotWeights.size();
			c = tree.nodes[static_cast<size_t>(c)].nextSibling)
		{
			const double dMult = std::clamp(static_cast<double>(durVals[outSlotCount % durCount]), 0.0625, 32.0);
			const double w = std::max(0.0625, static_cast<double>(tree.nodes[static_cast<size_t>(c)].weight)) * dMult;
			outSlotWeights[outSlotCount++] = w;
			weightSum += w;
		}
		return weightSum;
	}

	static void flattenTopSeqLayer(
		const CompiledPatternTree<kMaxPatternNodes>& tree, const PatternNode& seqNode,
		int64_t pass, double passStartTick, double passTicks, double layerNaturalTicks,
		const std::array<double, 128>& slotWeights, size_t slotCount, double weightSum,
		bool cycleMode,
		std::array<FlatNoteEvent, kMaxFlatPassEvents>& outEvents, size_t& outCount) noexcept
	{
		if (slotCount == 0 || weightSum <= 0.0 || outCount >= outEvents.size()) { return; }
		const size_t layerFloor = outCount;
		const double singleSpan = cycleMode ? passTicks : std::max(1.0, layerNaturalTicks);

		double tileOffset = 0.0;
		int tileGuard = 0;
		while (tileOffset < passTicks - 1e-5 && outCount < outEvents.size() && tileGuard++ < 32)
		{
			double acc = 0.0;
			size_t slotIdx = 0;
			for (int16_t c = seqNode.firstChild; c >= 0 && slotIdx < slotCount && outCount < outEvents.size();
				c = tree.nodes[static_cast<size_t>(c)].nextSibling, ++slotIdx)
			{
				const double rel0 = tileOffset + singleSpan * (acc / weightSum);
				acc += slotWeights[slotIdx];
				const double rel1 = (slotIdx + 1 == slotCount)
					? (tileOffset + singleSpan)
					: (tileOffset + singleSpan * (acc / weightSum));
				if (rel0 >= passTicks - 1e-5) { break; }
				const double clampedRel1 = std::min(passTicks, rel1);
				flattenNode(tree, c, pass, passStartTick + rel0, passStartTick + clampedRel1, outEvents, outCount, layerFloor);
			}
			if (cycleMode) { break; }
			tileOffset += singleSpan;
		}
	}

	static double flattenPass(
		const CompiledMidiPattern& pat, int rateMode, int64_t pass, double passStartTick,
		std::array<FlatNoteEvent, kMaxFlatPassEvents>& outEvents, size_t& outCount, uint64_t& outNoteSteps) noexcept
	{
		outCount = 0;
		outNoteSteps = 0;
		if (!pat.valid || pat.notes.empty || pat.notes.rootIdx < 0)
		{
			return static_cast<double>(DefaultTicksPerBar);
		}

		std::array<float, 64> durVals{};
		const size_t durCount = evaluateScalarPass(pat.dur, pass, durVals, 1.0f);

		const auto& tree = pat.notes;
		const PatternNode& root = tree.nodes[static_cast<size_t>(tree.rootIdx)];
		if (root.childCount == 0)
		{
			return static_cast<double>(DefaultTicksPerBar);
		}

		const bool cycleMode = isCycleRate(rateMode);
		const double baseUnit = baseStepOrCycleTicks(rateMode);

		if (root.kind == PatternNodeKind::Stack)
		{
			double passTicks = cycleMode ? std::max(1.0, baseUnit) : 0.0;
			if (!cycleMode)
			{
				for (int16_t layerIdx = root.firstChild; layerIdx >= 0;
					layerIdx = tree.nodes[static_cast<size_t>(layerIdx)].nextSibling)
				{
					std::array<double, 128> sw{};
					size_t sc = 0;
					const double wSum = computeSeqLayerWeights(
						tree, tree.nodes[static_cast<size_t>(layerIdx)], durVals, durCount, sw, sc);
					if (sc > 0 && wSum > 0.0)
					{
						passTicks = std::max(passTicks, wSum * baseUnit);
					}
				}
				if (passTicks <= 0.0) { passTicks = static_cast<double>(DefaultTicksPerBar); }
			}

			for (int16_t layerIdx = root.firstChild; layerIdx >= 0 && outCount < outEvents.size();
				layerIdx = tree.nodes[static_cast<size_t>(layerIdx)].nextSibling)
			{
				const PatternNode& layerNode = tree.nodes[static_cast<size_t>(layerIdx)];
				std::array<double, 128> sw{};
				size_t sc = 0;
				const double wSum = computeSeqLayerWeights(tree, layerNode, durVals, durCount, sw, sc);
				if (sc > 0 && wSum > 0.0)
				{
					flattenTopSeqLayer(
						tree, layerNode, pass, passStartTick, passTicks,
						wSum * baseUnit, sw, sc, wSum, cycleMode, outEvents, outCount);
				}
			}

			// Sort parallel layer events chronologically by startTick (insertion sort — zero allocation!)
			for (size_t i = 1; i < outCount; ++i)
			{
				const FlatNoteEvent keyEv = outEvents[i];
				size_t j = i;
				while (j > 0 && outEvents[j - 1].startTick > keyEv.startTick + 1e-7)
				{
					outEvents[j] = outEvents[j - 1];
					--j;
				}
				outEvents[j] = keyEv;
			}

			for (size_t i = 0; i < outCount; ++i)
			{
				if (outEvents[i].kind == FlatNoteEvent::Kind::Note) { ++outNoteSteps; }
			}
			return passTicks;
		}

		std::array<double, 128> slotWeights{};
		size_t slotCount = 0;
		const double weightSum = computeSeqLayerWeights(tree, root, durVals, durCount, slotWeights, slotCount);
		if (slotCount == 0 || weightSum <= 0.0)
		{
			return static_cast<double>(DefaultTicksPerBar);
		}

		const double passTicks = cycleMode
			? std::max(1.0, baseUnit)
			: std::max(1.0, weightSum * baseUnit);

		flattenTopSeqLayer(
			tree, root, pass, passStartTick, passTicks,
			weightSum * baseUnit, slotWeights, slotCount, weightSum, cycleMode, outEvents, outCount);

		for (size_t i = 0; i < outCount; ++i)
		{
			if (outEvents[i].kind == FlatNoteEvent::Kind::Note)
			{
				++outNoteSteps;
			}
		}
		return passTicks;
	}

	static double snapNearInt(double v) noexcept
	{
		const double r = std::round(v);
		return (std::abs(v - r) < 1e-7) ? r : v;
	}

	static int resolveVoiceMidiKey(
		const ChordVoiceSpec& voice, int anchorKey, int octOffset,
		int effectiveRoot, int effectiveScale, int baseOctave) noexcept
	{
		const int totalOct = std::clamp(octOffset + static_cast<int>(voice.octaveShift), -6, 6);
		if (voice.isLiteralMidi)
		{
			if (voice.literalHasOctave)
			{
				return std::clamp(static_cast<int>(std::lround(voice.value)) + totalOct * 12, 0, NumKeys - 1);
			}
			const int pc = std::clamp(static_cast<int>(std::lround(voice.value)), 0, 11);
			const int anchorShift = anchorKey - ((baseOctave + 1) * 12 + effectiveRoot);
			return std::clamp((baseOctave + 1 + totalOct) * 12 + pc + anchorShift, 0, NumKeys - 1);
		}

		const double deg = static_cast<double>(voice.value);
		if (effectiveScale >= kNumScales) // Chromatic (12-st)
		{
			return std::clamp(anchorKey + totalOct * 12 + static_cast<int>(std::lround(deg)), 0, NumKeys - 1);
		}

		const int intDeg = static_cast<int>(std::floor(deg + 1e-6));
		const int chromaAlter = static_cast<int>(std::lround((deg - static_cast<double>(intDeg)) * 2.0));
		const int shiftedAnchor = std::clamp(anchorKey + totalOct * 12, 0, NumKeys - 1);
		return std::clamp(stepKeyDiatonic(shiftedAnchor, effectiveRoot, effectiveScale, intDeg) + chromaAlter, 0, NumKeys - 1);
	}
};

MidiFxChain::PatternDiagnostics MidiFxChain::validatePatternConfig(
	const MidiFxDeviceConfig& cfg, const QHash<QString, int>* customMnemonics)
{
	PatternDiagnostics diag;
	CompiledMidiPattern compiled{};
	QString err;
	if (!PatternEngine::compileFull(cfg, compiled, &err, customMnemonics))
	{
		diag.valid = false;
		diag.error = err;
		diag.summary = err;
		return diag;
	}

	diag.valid = true;
	diag.topSteps = static_cast<int>(compiled.notes.topStepCount);
	diag.layerCount = static_cast<int>(std::max<uint16_t>(1, compiled.notes.layerCount));
	uint16_t passes = std::max<uint16_t>(1, compiled.notes.cyclePasses);
	passes = PatternEngine::lcmClamped(passes, compiled.dur.cyclePasses);
	passes = PatternEngine::lcmClamped(passes, compiled.oct.cyclePasses);
	passes = PatternEngine::lcmClamped(passes, compiled.vel.cyclePasses);
	diag.cyclePasses = static_cast<int>(passes);

	if (compiled.notes.empty)
	{
		diag.summary = tr("Empty pattern (silent)");
	}
	else if (diag.layerCount > 1 && diag.cyclePasses > 1)
	{
		diag.summary = tr("%1 layers · %2-pass cycle").arg(diag.layerCount).arg(diag.cyclePasses);
	}
	else if (diag.layerCount > 1)
	{
		diag.summary = tr("%1 parallel layers").arg(diag.layerCount);
	}
	else if (diag.cyclePasses > 1)
	{
		diag.summary = tr("%1 step(s)/pass · %2-pass cycle").arg(diag.topSteps).arg(diag.cyclePasses);
	}
	else
	{
		diag.summary = tr("%1 step(s)/pass").arg(diag.topSteps);
	}
	return diag;
}

bool MidiFxChain::compilePatternForClip(
	const MidiFxDeviceConfig& cfg, CompiledMidiPattern& outPat, QString* errOut,
	const QHash<QString, int>* customMnemonics)
{
	return PatternEngine::compileFull(sanitizeConfig(cfg), outPat, errOut, customMnemonics);
}

tick_t MidiFxChain::computePatternLoopTicks(const CompiledMidiPattern& pat, int rateMode)
{
	if (!pat.valid || pat.notes.empty)
	{
		return static_cast<tick_t>( std::max(1.0, std::round(PatternEngine::isCycleRate(rateMode)
			? PatternEngine::baseStepOrCycleTicks(rateMode)
			: static_cast<double>(DefaultTicksPerBar))) );
	}
	std::array<PatternEngine::FlatNoteEvent, PatternEngine::kMaxFlatPassEvents> flat{};
	size_t count = 0;
	uint64_t noteSteps = 0;
	const double ticks = PatternEngine::flattenPass(pat, std::clamp(rateMode, 0, 8), 0, 0.0, flat, count, noteSteps);
	return std::max<tick_t>(1, static_cast<tick_t>(std::llround(ticks)));
}

std::vector<MidiFxChain::PreviewHit> MidiFxChain::previewPatternPassHits(
	const MidiFxDeviceConfig& rawCfg, int passIndex, const QHash<QString, int>* customMnemonics)
{
	std::vector<PreviewHit> hits;
	const MidiFxDeviceConfig cfg = sanitizeConfig(rawCfg);
	CompiledMidiPattern pat{};
	if (!PatternEngine::compileFull(cfg, pat, nullptr, customMnemonics) || !pat.valid || pat.notes.empty)
	{
		return hits;
	}

	std::array<PatternEngine::FlatNoteEvent, PatternEngine::kMaxFlatPassEvents> flat{};
	size_t count = 0;
	uint64_t noteSteps = 0;
	const double passLen = std::max(1.0, PatternEngine::flattenPass(
		pat, cfg.patternRate, std::max(0, passIndex), 0.0, flat, count, noteSteps));

	std::array<float, 64> octVals{};
	std::array<float, 64> velVals{};
	const size_t octCount = PatternEngine::evaluateScalarPass(pat.oct, std::max(0, passIndex), octVals, 0.0f);
	const size_t velCount = PatternEngine::evaluateScalarPass(pat.vel, std::max(0, passIndex), velVals, 100.0f);

	const int effRoot = cfg.patternRoot;
	const int effScale = (cfg.patternScale == 0) ? 1 : (cfg.patternScale <= kNumScales ? cfg.patternScale - 1 : kNumScales);
	const int anchorKey = std::clamp((cfg.patternBaseOctave + 1) * 12 + effRoot, 0, NumKeys - 1);
	const double gateFrac = std::clamp(static_cast<double>(cfg.patternGate) / 100.0, 0.1, 1.0);

	uint64_t ord = 0;
	for (size_t i = 0; i < count; ++i)
	{
		const auto& fev = flat[i];
		if (fev.kind != PatternEngine::FlatNoteEvent::Kind::Note || fev.voiceCount == 0) { continue; }
		const int octOff = std::clamp(static_cast<int>(std::lround(octVals[static_cast<size_t>(ord % octCount)])), -4, 4);
		const double baseVel = static_cast<double>(velVals[static_cast<size_t>(ord % velCount)]);
		++ord;

		const float s01 = std::clamp(static_cast<float>(fev.startTick / passLen), 0.0f, 1.0f);
		const float dur01 = static_cast<float>(((fev.endTick - fev.startTick) * gateFrac) / passLen);
		const float e01 = std::clamp(s01 + std::max(0.01f, dur01), s01 + 0.01f, 1.0f);

		for (uint8_t v = 0; v < fev.voiceCount; ++v)
		{
			PreviewHit h;
			h.start01 = s01;
			h.end01 = e01;
			h.midiKey = PatternEngine::resolveVoiceMidiKey(
				fev.voices[v], anchorKey, octOff, effRoot, effScale, cfg.patternBaseOctave);
			h.velocity = std::clamp(
				static_cast<int>(std::lround(baseVel * (static_cast<double>(fev.voices[v].velPct) / 100.0))),
				1, static_cast<int>(MaxVolume));
			hits.push_back(h);
		}
	}
	return hits;
}

std::vector<Note> MidiFxChain::bakeStandaloneCodeConfig(
	const MidiFxDeviceConfig& rawCfg, tick_t clipLengthTicks, double bpm, double sampleRate,
	const QHash<QString, int>* customMnemonics)
{
	MidiFxChain temp;
	MidiFxDeviceConfig cfg = sanitizeConfig(rawCfg);
	cfg.type = MidiFxType::Pattern;
	cfg.enabled = true;
	cfg.condMode = 0;
	temp.addDevice(cfg);
	if (customMnemonics && !customMnemonics->isEmpty())
	{
		std::lock_guard<std::mutex> lock(temp.m_rtMutex);
		if (temp.m_rtDeviceCount > 0)
		{
			PatternEngine::compileFull(cfg, temp.m_rtDevices[0].compiledPattern, nullptr, customMnemonics);
		}
	}

	MidiFxBakeOptions opts;
	opts.bpm = bpm;
	opts.sampleRate = sampleRate;
	opts.clipLengthTicks = std::max<tick_t>(1, clipLengthTicks);
	opts.maxTailTicks = 0;
	NoteVector emptyNotes;
	return temp.bakeNotes(emptyNotes, opts);
}

MidiFxChain::PatternLiveStatus MidiFxChain::patternLiveStatus(size_t deviceIndex) const
{
	PatternLiveStatus st;
	std::unique_lock<std::mutex> lock(m_rtMutex, std::try_to_lock);
	if (!lock.owns_lock() || deviceIndex >= m_rtDeviceCount)
	{
		return st;
	}
	const DeviceRuntime& dev = m_rtDevices[deviceIndex];
	if (dev.config.type != MidiFxType::Pattern || !dev.config.enabled)
	{
		return st;
	}
	const bool recent = (m_rtFrameCursor - dev.patLastActiveBlockFrame) < 24000;
	st.active = recent && dev.patLastEmittedKey >= 0;
	st.passIndex = dev.patLastEmittedPass;
	st.lastKey = dev.patLastEmittedKey;
	return st;
}

MidiFxChain::PatternLiveStatus MidiFxChain::clipCodeLiveStatus() const
{
	PatternLiveStatus st;
	std::unique_lock<std::mutex> lock(m_rtMutex, std::try_to_lock);
	if (!lock.owns_lock())
	{
		return st;
	}
	const int64_t lastFrame = std::max(
		m_clipCodeRuntime.patLastSpanBlockFrame,
		m_clipCodeRuntime.patLastActiveBlockFrame);
	const bool recent = (m_rtFrameCursor - lastFrame) < 24000;
	st.active = recent && m_clipCodeRuntime.patLastEmittedKey >= 0;
	st.passIndex = m_clipCodeRuntime.patLastEmittedPass;
	st.lastKey = m_clipCodeRuntime.patLastEmittedKey;
	return st;
}

// ============================================================================
// DeviceRuntime helpers
// ============================================================================

void MidiFxChain::DeviceRuntime::resetState()
{
	rngState = config.randomSeed != 0u ? static_cast<uint64_t>(config.randomSeed) : 0x9E3779B97F4A7C15ULL;
	nextOutTag = 1u;
	noteCounter = 0u;
	strumFlip = false;
	for (auto& m : mappings) { m.active = false; }
	for (auto& s : scheduled) { s.active = false; }
	for (auto& h : heldNotes) { h.active = false; }
	heldOrderCounter = 0;
	arpPhaseFrames = 0.0;
	arpStepIndex = 0;
	arpCurrentKey = -1;
	arpCurrentTag = 0;
	patLoopOffsetTicks = 0;
	patPrevClipTick = -1;
	patPrevClipId = 0;
	patLastSpanBlockFrame = -1000000;
	patCursorPass = 0;
	patCursorPassStartTick = 0.0;
	patCursorNoteOrdinal = 0;
	patLastOpenTags.fill(0);
	patLastOpenTagCount = 0;
	patLastEmittedPass = 0;
	patLastEmittedKey = -1;
	patLastActiveBlockFrame = -1000000;
	patLiveAuditionTick = 0.0;
	patLiveAuditionWasHeld = false;
}

bool MidiFxChain::DeviceRuntime::hasActiveScheduledEvents() const noexcept
{
	for (const auto& slot : scheduled)
	{
		if (slot.active) { return true; }
	}
	return false;
}

bool MidiFxChain::DeviceRuntime::shouldTriggerOnNote(int currentBar)
{
	const int mode = config.condMode;
	if (mode == 0) { return true; }

	const int interval = std::max(2, config.condInterval);
	const int offset0 = std::clamp(config.condOffset, 1, interval) - 1;

	if (mode == 1) // EveryNNotes
	{
		const uint64_t idx = noteCounter++;
		return static_cast<int>(idx % static_cast<uint64_t>(interval)) == offset0;
	}

	if (mode == 2) // OnBarOfCycle
	{
		const int bar = std::max(0, currentBar);
		return (bar % interval) == offset0;
	}

	return true;
}

bool MidiFxChain::DeviceRuntime::scheduleEvent(int64_t dueFrame, const MidiFxEvent& ev)
{
	for (auto& slot : scheduled)
	{
		if (!slot.active)
		{
			slot.active = true;
			slot.dueFrame = dueFrame;
			slot.event = ev;
			return true;
		}
	}
	return false;
}

void MidiFxChain::DeviceRuntime::cancelScheduledByTag(uint64_t tag)
{
	if (tag == 0) { return; }
	for (auto& slot : scheduled)
	{
		if (slot.active && slot.event.tag == tag)
		{
			slot.active = false;
		}
	}
}

int64_t MidiFxChain::DeviceRuntime::findScheduledFrameByTag(uint64_t tag) const
{
	if (tag == 0) { return -1; }
	for (const auto& slot : scheduled)
	{
		if (slot.active && slot.event.tag == tag && slot.event.type == MidiFxEvent::Type::NoteOn)
		{
			return slot.dueFrame;
		}
	}
	return -1;
}

void MidiFxChain::DeviceRuntime::drainDueEvents(
	int64_t blockStartFrame, f_cnt_t frames,
	MidiFxEvent* outBuf, size_t& outCount, size_t outCap)
{
	const int64_t blockEnd = blockStartFrame + static_cast<int64_t>(frames);
	for (auto& slot : scheduled)
	{
		if (slot.active && slot.dueFrame < blockEnd)
		{
			MidiFxEvent ev = slot.event;
			const int64_t rel = slot.dueFrame - blockStartFrame;
			ev.frameOffset = static_cast<f_cnt_t>(std::clamp<int64_t>(rel, 0, static_cast<int64_t>(frames) - 1));
			pushOutEvent(outBuf, outCount, outCap, ev);
			slot.active = false;
		}
	}
}

uint32_t MidiFxChain::DeviceRuntime::nextRand()
{
	uint64_t x = rngState;
	if (x == 0) { x = 0x9E3779B97F4A7C15ULL; }
	x ^= x >> 12;
	x ^= x << 25;
	x ^= x >> 27;
	rngState = x;
	return static_cast<uint32_t>((x * 2685821657736338717ULL) >> 32);
}

float MidiFxChain::DeviceRuntime::nextRand01()
{
	return static_cast<float>(nextRand()) / static_cast<float>(std::numeric_limits<uint32_t>::max());
}

// ============================================================================
// MidiFxChain lifecycle & CRUD
// ============================================================================

MidiFxChain::MidiFxChain(QObject* parent)
	: QObject(parent)
{
	m_liveKeyTags.fill(0);
	m_clipCodeRuntime.config.type = MidiFxType::Pattern;
	m_clipCodeRuntime.config.enabled = true;
	m_clipCodeRuntime.config.condMode = 0;
	m_clipCodeRuntime.config.patternInputMode = 1; // FixedRoot
	m_clipCodeRuntime.resetState();
	m_clipCodeRuntime.nextOutTag = (1ULL << 62);
}

void MidiFxChain::recordUndo(const QString& label, std::vector<MidiFxDeviceConfig> before)
{
	if (!parent()) { return; }
	auto* journal = Engine::projectJournal();
	if (!journal || !journal->isJournalling() || journal->isApplyingHistory())
	{
		return;
	}

	QString fullLabel = label;
	if (auto* trk = qobject_cast<InstrumentTrack*>(parent()))
	{
		if (!trk->name().isEmpty())
		{
			fullLabel = QStringLiteral("%1 — %2").arg(label, trk->name());
		}
	}

	QPointer<MidiFxChain> self(this);
	std::vector<MidiFxDeviceConfig> after = m_devices;
	journal->pushCommand(
		fullLabel,
		[self, before = std::move(before)]() {
			if (!self) { return; }
			self->m_devices = before;
			self->resolveFollowTargets();
			self->syncConfigToRt(false);
			emit self->chainChanged();
		},
		[self, after = std::move(after)]() {
			if (!self) { return; }
			self->m_devices = after;
			self->resolveFollowTargets();
			self->syncConfigToRt(false);
			emit self->chainChanged();
		},
		QStringLiteral("MIDI FX"));
}

uint32_t MidiFxChain::addDevice(MidiFxType type)
{
	MidiFxDeviceConfig cfg;
	cfg.type = type;
	cfg.enabled = true;
	return addDevice(cfg);
}

uint32_t MidiFxChain::addDevice(const MidiFxDeviceConfig& config)
{
	if (m_devices.size() >= kMaxDevices) { return 0; }
	auto before = m_devices;
	MidiFxDeviceConfig sanitized = sanitizeConfig(config);
	if (sanitized.type == MidiFxType::Follow && !sanitized.followTrackName.isEmpty() && sanitized.followTrackUid == 0)
	{
		sanitized.followTrackUid = findTrackUidByName(sanitized.followTrackName);
	}
	sanitized.id = m_nextDeviceId++;
	m_devices.push_back(sanitized);
	syncConfigToRt(false);
	recordUndo(tr("Add MIDI FX: %1").arg(typeName(sanitized.type)), std::move(before));
	emit chainChanged();
	return sanitized.id;
}

bool MidiFxChain::removeDevice(size_t index)
{
	if (index >= m_devices.size()) { return false; }
	auto before = m_devices;
	const QString devName = typeName(m_devices[index].type);
	m_devices.erase(m_devices.begin() + static_cast<ptrdiff_t>(index));
	syncConfigToRt(false);
	recordUndo(tr("Remove MIDI FX: %1").arg(devName), std::move(before));
	emit chainChanged();
	return true;
}

bool MidiFxChain::moveDevice(size_t fromIndex, size_t toIndex)
{
	if (fromIndex >= m_devices.size() || toIndex >= m_devices.size() || fromIndex == toIndex)
	{
		return false;
	}
	auto before = m_devices;
	MidiFxDeviceConfig item = m_devices[fromIndex];
	m_devices.erase(m_devices.begin() + static_cast<ptrdiff_t>(fromIndex));
	m_devices.insert(m_devices.begin() + static_cast<ptrdiff_t>(toIndex), item);
	syncConfigToRt(false);
	recordUndo(tr("Reorder MIDI FX: %1").arg(typeName(item.type)), std::move(before));
	emit chainChanged();
	return true;
}

bool MidiFxChain::setDeviceConfig(size_t index, const MidiFxDeviceConfig& config)
{
	if (index >= m_devices.size()) { return false; }
	MidiFxDeviceConfig sanitized = sanitizeConfig(config);
	sanitized.id = m_devices[index].id;
	sanitized.type = m_devices[index].type;
	if (sanitized.type == MidiFxType::Follow && !sanitized.followTrackName.isEmpty())
	{
		const uint32_t resolved = findTrackUidByName(sanitized.followTrackName);
		if (resolved != 0) { sanitized.followTrackUid = resolved; }
	}
	auto before = m_devices;
	m_devices[index] = sanitized;
	syncConfigToRt(false);
	recordUndo(tr("Edit MIDI FX"), std::move(before));
	emit chainChanged();
	return true;
}

bool MidiFxChain::setDeviceEnabled(size_t index, bool enabled)
{
	if (index >= m_devices.size()) { return false; }
	if (m_devices[index].enabled == enabled) { return true; }
	auto before = m_devices;
	const QString devName = typeName(m_devices[index].type);
	m_devices[index].enabled = enabled;
	syncConfigToRt(false);
	recordUndo(enabled ? tr("Enable MIDI FX: %1").arg(devName) : tr("Bypass MIDI FX: %1").arg(devName), std::move(before));
	emit chainChanged();
	return true;
}

void MidiFxChain::setAllEnabled(bool enabled)
{
	bool anyChanged = false;
	auto before = m_devices;
	for (auto& d : m_devices)
	{
		if (d.enabled != enabled)
		{
			d.enabled = enabled;
			anyChanged = true;
		}
	}
	if (anyChanged)
	{
		syncConfigToRt(false);
		recordUndo(enabled ? tr("Enable All MIDI FX") : tr("Bypass All MIDI FX"), std::move(before));
		emit chainChanged();
	}
}

void MidiFxChain::clear()
{
	if (m_devices.empty()) { return; }
	auto before = m_devices;
	m_devices.clear();
	syncConfigToRt(true);
	recordUndo(tr("Clear MIDI FX"), std::move(before));
	emit chainChanged();
}

void MidiFxChain::resolveFollowTargets()
{
	bool changed = false;
	for (auto& d : m_devices)
	{
		if (d.type == MidiFxType::Follow && !d.followTrackName.isEmpty())
		{
			const uint32_t uid = findTrackUidByName(d.followTrackName);
			if (uid != 0 && uid != d.followTrackUid)
			{
				d.followTrackUid = uid;
				changed = true;
			}
		}
	}
	if (changed)
	{
		syncConfigToRt(false);
	}
}

void MidiFxChain::syncConfigToRt(bool resetRuntime)
{
	bool anyEnabled = false;
	bool anyPatternGen = false;
	for (const auto& d : m_devices)
	{
		if (d.enabled)
		{
			anyEnabled = true;
			if (d.type == MidiFxType::Pattern)
			{
				anyPatternGen = true;
			}
		}
	}

	QHash<QString, int> customMnemonics;
	if (auto* trk = qobject_cast<InstrumentTrack*>(parent()))
	{
		if (auto* inst = trk->instrument())
		{
			customMnemonics = inst->customLiveCodeMnemonics();
		}
	}
	const QHash<QString, int>* mnemPtr = customMnemonics.isEmpty() ? nullptr : &customMnemonics;

	const size_t newCount = std::min(m_devices.size(), kMaxDevices);
	std::array<CompiledMidiPattern, kMaxDevices> precompiled{};
	for (size_t i = 0; i < newCount; ++i)
	{
		if (m_devices[i].type == MidiFxType::Pattern)
		{
			PatternEngine::compileFull(m_devices[i], precompiled[i], nullptr, mnemPtr);
		}
	}

	std::vector<DeviceRuntime> nextRt(kMaxDevices);

	std::lock_guard<std::mutex> lock(m_rtMutex);

	for (size_t i = 0; i < newCount; ++i)
	{
		const MidiFxDeviceConfig& cfg = m_devices[i];
		bool preserved = false;
		if (!resetRuntime)
		{
			for (size_t j = 0; j < m_rtDeviceCount; ++j)
			{
				if (m_rtDevices[j].config.id == cfg.id && m_rtDevices[j].config.type == cfg.type)
				{
					nextRt[i] = m_rtDevices[j];
					const uint32_t prevSeed = nextRt[i].config.randomSeed;
					nextRt[i].config = cfg;
					if (prevSeed != cfg.randomSeed)
					{
						nextRt[i].rngState = cfg.randomSeed != 0u
							? static_cast<uint64_t>(cfg.randomSeed)
							: 0x9E3779B97F4A7C15ULL;
					}
					if (cfg.type == MidiFxType::Pattern)
					{
						// Keep playing the previous valid pattern if the user is mid-keystroke with an unclosed bracket
						if (precompiled[i].valid)
						{
							nextRt[i].compiledPattern = precompiled[i];
							nextRt[i].patCursorPass = 0;
							nextRt[i].patCursorPassStartTick = 0.0;
							nextRt[i].patCursorNoteOrdinal = 0;
						}
					}
					preserved = true;
					break;
				}
			}
		}
		if (!preserved)
		{
			nextRt[i].config = cfg;
			nextRt[i].resetState();
			if (cfg.type == MidiFxType::Pattern)
			{
				nextRt[i].compiledPattern = precompiled[i];
			}
		}
	}

	for (size_t i = 0; i < kMaxDevices; ++i)
	{
		m_rtDevices[i] = nextRt[i];
	}
	m_rtDeviceCount = newCount;

	if (resetRuntime)
	{
		m_stagedInputCount = 0;
		m_stagedClipSpanCount = 0;
		m_stagedClipCodeSpanCount = 0;
		m_clipCodeRuntime.resetState();
		m_clipCodeRuntime.nextOutTag = (1ULL << 62);
		m_clipCodeLastRevision = 0;
		m_hasClipCodeWork.store(false, std::memory_order_release);
		for (auto& s : m_inputNoteOffs) { s.active = false; }
		m_liveKeyTags.fill(0);
		m_rtFrameCursor = 0;
	}

	m_hasEnabledPatternGen.store(anyPatternGen, std::memory_order_release);
	m_hasEnabledDevices.store(anyEnabled, std::memory_order_release);
}

// ============================================================================
// Audio-thread & live input API
// ============================================================================

void MidiFxChain::pushSequencedNote(
	int key, int volume, int panning, f_cnt_t frameOffset, f_cnt_t lengthFrames, bool isStep)
{
	if (m_stagedInputCount >= kMaxEventsPerBlock) { return; }
	MidiFxEvent ev;
	ev.type = MidiFxEvent::Type::NoteOn;
	ev.key = std::clamp(key, 0, NumKeys - 1);
	ev.volume = std::clamp(volume, 1, static_cast<int>(MaxVolume));
	ev.panning = std::clamp(panning, static_cast<int>(PanningLeft), static_cast<int>(PanningRight));
	ev.frameOffset = std::max<f_cnt_t>(0, frameOffset);
	ev.lengthFrames = std::max<f_cnt_t>(0, lengthFrames);
	ev.tag = 0;
	ev.isStep = isStep;
	m_stagedInput[m_stagedInputCount++] = ev;
}

void MidiFxChain::pushClipTickSpan(
	tick_t clipRelTick, tick_t clipEndTick, f_cnt_t frameOffset, f_cnt_t framesPerTick, uintptr_t clipId)
{
	if (clipRelTick < 0 || clipRelTick >= clipEndTick) { return; }
	if (m_stagedClipSpanCount > 0)
	{
		const ClipTickSpan& last = m_stagedClipSpans[m_stagedClipSpanCount - 1];
		if (last.clipId == clipId && last.clipRelTick == clipRelTick)
		{
			return;
		}
	}
	if (m_stagedClipSpanCount >= kMaxClipSpansPerBlock) { return; }
	ClipTickSpan span;
	span.clipRelTick = clipRelTick;
	span.clipEndTick = std::max<tick_t>(1, clipEndTick);
	span.frameOffset = std::max<f_cnt_t>(0, frameOffset);
	span.framesPerTick = std::max<f_cnt_t>(1, framesPerTick);
	span.clipId = clipId;
	m_stagedClipSpans[m_stagedClipSpanCount++] = span;
}

void MidiFxChain::pushClipCodeTickSpan(
	const ClipCodeSnapshot* snapshot, tick_t clipRelTick, tick_t clipEndTick,
	f_cnt_t frameOffset, f_cnt_t framesPerTick, uintptr_t clipId)
{
	if (snapshot == nullptr || clipRelTick < 0 || clipRelTick >= clipEndTick) { return; }
	if (m_stagedClipCodeSpanCount > 0)
	{
		const ClipCodeTickSpan& last = m_stagedClipCodeSpans[m_stagedClipCodeSpanCount - 1];
		if (last.clipId == clipId && last.clipRelTick == clipRelTick)
		{
			return;
		}
	}
	if (m_stagedClipCodeSpanCount >= kMaxClipSpansPerBlock) { return; }
	ClipCodeTickSpan span;
	span.snapshot = snapshot;
	span.clipRelTick = clipRelTick;
	span.clipEndTick = std::max<tick_t>(1, clipEndTick);
	span.frameOffset = std::max<f_cnt_t>(0, frameOffset);
	span.framesPerTick = std::max<f_cnt_t>(1, framesPerTick);
	span.clipId = clipId;
	m_stagedClipCodeSpans[m_stagedClipCodeSpanCount++] = span;
	m_hasClipCodeWork.store(true, std::memory_order_release);
}

void MidiFxChain::pushLiveMidiEvent(
	MidiFxEvent::Type type, int key, int volume, int panning, f_cnt_t frameOffset)
{
	MidiFxEvent ev;
	ev.type = type;
	ev.key = std::clamp(key, 0, NumKeys - 1);
	ev.volume = std::clamp(volume, 1, static_cast<int>(MaxVolume));
	ev.panning = std::clamp(panning, static_cast<int>(PanningLeft), static_cast<int>(PanningRight));
	ev.frameOffset = std::max<f_cnt_t>(0, frameOffset);
	ev.lengthFrames = 0;
	ev.tag = 0;
	ev.isStep = false;
	m_liveInputQueue.tryPush(ev);
}

void MidiFxChain::reset()
{
	std::lock_guard<std::mutex> lock(m_rtMutex);
	m_stagedInputCount = 0;
	m_stagedClipSpanCount = 0;
	m_stagedClipCodeSpanCount = 0;
	m_clipCodeRuntime.resetState();
	m_clipCodeRuntime.nextOutTag = (1ULL << 62);
	m_clipCodeLastRevision = 0;
	m_hasClipCodeWork.store(false, std::memory_order_release);
	for (auto& s : m_inputNoteOffs) { s.active = false; }
	m_liveKeyTags.fill(0);
	MidiFxEvent discarded;
	while (m_liveInputQueue.tryPop(discarded)) {}
	for (size_t i = 0; i < m_rtDeviceCount; ++i)
	{
		m_rtDevices[i].resetState();
	}
	m_rtFrameCursor = 0;
}

size_t MidiFxChain::processBlock(
	f_cnt_t frames, double bpm, double sampleRate,
	MidiFxEvent* outEvents, size_t outCapacity,
	int currentBar)
{
	if (frames <= 0 || outEvents == nullptr || outCapacity == 0)
	{
		return 0;
	}

	std::unique_lock<std::mutex> lock(m_rtMutex, std::try_to_lock);
	if (!lock.owns_lock())
	{
		m_stagedInputCount = 0;
		m_stagedClipSpanCount = 0;
		m_stagedClipCodeSpanCount = 0;
		return 0;
	}

	const double safeBpm = std::clamp(bpm, 10.0, 999.0);
	const double safeRate = std::max(8000.0, sampleRate);
	const int64_t blockStart = m_rtFrameCursor;
	const int64_t blockEnd = blockStart + static_cast<int64_t>(frames);
	m_rtFrameCursor = blockEnd;

	size_t inCount = 0;

	// 1. Drain lock-free live MIDI queue
	MidiFxEvent liveEv;
	while (m_liveInputQueue.tryPop(liveEv))
	{
		liveEv.frameOffset = std::clamp<f_cnt_t>(liveEv.frameOffset, 0, frames - 1);
		const int k = std::clamp(liveEv.key, 0, NumKeys - 1);
		if (liveEv.type == MidiFxEvent::Type::NoteOn)
		{
			if (m_liveKeyTags[static_cast<size_t>(k)] != 0)
			{
				MidiFxEvent offEv = liveEv;
				offEv.type = MidiFxEvent::Type::NoteOff;
				offEv.tag = m_liveKeyTags[static_cast<size_t>(k)];
				pushOutEvent(m_pingBuf.data(), inCount, kMaxEventsPerBlock, offEv);
			}
			liveEv.tag = m_nextInputTag++;
			m_liveKeyTags[static_cast<size_t>(k)] = liveEv.tag;
		}
		else
		{
			liveEv.tag = m_liveKeyTags[static_cast<size_t>(k)];
			m_liveKeyTags[static_cast<size_t>(k)] = 0;
		}
		pushOutEvent(m_pingBuf.data(), inCount, kMaxEventsPerBlock, liveEv);
	}

	// 2. Stage sequenced notes and schedule their automatic NoteOffs
	for (size_t i = 0; i < m_stagedInputCount; ++i)
	{
		MidiFxEvent ev = m_stagedInput[i];
		ev.frameOffset = std::clamp<f_cnt_t>(ev.frameOffset, 0, frames - 1);
		ev.tag = m_nextInputTag++;
		pushOutEvent(m_pingBuf.data(), inCount, kMaxEventsPerBlock, ev);

		if (ev.type == MidiFxEvent::Type::NoteOn)
		{
			f_cnt_t durFrames = ev.lengthFrames;
			if (durFrames <= 0)
			{
				durFrames = std::max<f_cnt_t>(1, static_cast<f_cnt_t>(std::llround((safeRate * 60.0 / safeBpm) * 0.25)));
			}
			MidiFxEvent offEv = ev;
			offEv.type = MidiFxEvent::Type::NoteOff;
			offEv.lengthFrames = 0;
			const int64_t dueFrame = blockStart + static_cast<int64_t>(ev.frameOffset) + static_cast<int64_t>(durFrames);
			for (auto& slot : m_inputNoteOffs)
			{
				if (!slot.active)
				{
					slot.active = true;
					slot.dueFrame = dueFrame;
					slot.event = offEv;
					break;
				}
			}
		}
	}
	m_stagedInputCount = 0;

	std::array<ClipTickSpan, kMaxClipSpansPerBlock> blockClipSpans{};
	const size_t clipSpanCount = std::min(m_stagedClipSpanCount, kMaxClipSpansPerBlock);
	for (size_t i = 0; i < clipSpanCount; ++i)
	{
		blockClipSpans[i] = m_stagedClipSpans[i];
		blockClipSpans[i].frameOffset = std::clamp<f_cnt_t>(blockClipSpans[i].frameOffset, 0, frames - 1);
	}
	m_stagedClipSpanCount = 0;

	std::array<ClipCodeTickSpan, kMaxClipSpansPerBlock> blockClipCodeSpans{};
	const size_t clipCodeSpanCount = std::min(m_stagedClipCodeSpanCount, kMaxClipSpansPerBlock);
	for (size_t i = 0; i < clipCodeSpanCount; ++i)
	{
		blockClipCodeSpans[i] = m_stagedClipCodeSpans[i];
		blockClipCodeSpans[i].frameOffset = std::clamp<f_cnt_t>(blockClipCodeSpans[i].frameOffset, 0, frames - 1);
	}
	m_stagedClipCodeSpanCount = 0;

	// 3. Drain due sequenced NoteOffs for this block
	for (auto& slot : m_inputNoteOffs)
	{
		if (slot.active && slot.dueFrame < blockEnd)
		{
			MidiFxEvent ev = slot.event;
			const int64_t rel = slot.dueFrame - blockStart;
			ev.frameOffset = static_cast<f_cnt_t>(std::clamp<int64_t>(rel, 0, static_cast<int64_t>(frames) - 1));
			pushOutEvent(m_pingBuf.data(), inCount, kMaxEventsPerBlock, ev);
			slot.active = false;
		}
	}

	// 3b. Stage-0 per-clip `</>` Live-Code generation (feeds directly into rack MIDI FX below)
	ScaleContext scaleCtx;
	for (size_t i = 0; i < m_rtDeviceCount; ++i)
	{
		if (m_rtDevices[i].config.enabled && m_rtDevices[i].config.type == MidiFxType::ScaleLock)
		{
			scaleCtx.active = true;
			scaleCtx.root = m_rtDevices[i].config.scaleRoot;
			scaleCtx.scaleType = m_rtDevices[i].config.scaleType;
			break;
		}
	}

	if (clipCodeSpanCount > 0)
	{
		size_t runStart = 0;
		while (runStart < clipCodeSpanCount)
		{
			const ClipCodeSnapshot* snap = blockClipCodeSpans[runStart].snapshot;
			const uintptr_t cid = blockClipCodeSpans[runStart].clipId;
			size_t runEnd = runStart + 1;
			while (runEnd < clipCodeSpanCount
				&& blockClipCodeSpans[runEnd].snapshot == snap
				&& blockClipCodeSpans[runEnd].clipId == cid)
			{
				++runEnd;
			}

			if (snap != nullptr)
			{
				if (snap->revision != m_clipCodeLastRevision || cid != m_clipCodeRuntime.patPrevClipId)
				{
					const bool sameClipSameRate = (cid == m_clipCodeRuntime.patPrevClipId)
						&& (m_clipCodeRuntime.patPrevClipId != 0)
						&& (m_clipCodeRuntime.config.patternRate == snap->patternRate);
					m_clipCodeRuntime.config.type = MidiFxType::Pattern;
					m_clipCodeRuntime.config.enabled = true;
					m_clipCodeRuntime.config.condMode = 0;
					m_clipCodeRuntime.config.patternInputMode = 1; // FixedRoot
					m_clipCodeRuntime.config.patternRate = snap->patternRate;
					m_clipCodeRuntime.config.patternRoot = snap->patternRoot;
					m_clipCodeRuntime.config.patternScale = snap->patternScale;
					m_clipCodeRuntime.config.patternBaseOctave = snap->patternBaseOctave;
					m_clipCodeRuntime.config.patternGate = snap->patternGate;
					m_clipCodeRuntime.config.patternSwing = snap->patternSwing;
					if (snap->compiled.valid)
					{
						m_clipCodeRuntime.compiledPattern = snap->compiled;
						if (!sameClipSameRate)
						{
							m_clipCodeRuntime.patCursorPass = 0;
							m_clipCodeRuntime.patCursorPassStartTick = 0.0;
							m_clipCodeRuntime.patCursorNoteOrdinal = 0;
						}
					}
					m_clipCodeLastRevision = snap->revision;
				}

				std::array<ClipTickSpan, kMaxClipSpansPerBlock> runSpans{};
				const size_t runLen = runEnd - runStart;
				for (size_t k = 0; k < runLen; ++k)
				{
					runSpans[k].clipRelTick = blockClipCodeSpans[runStart + k].clipRelTick;
					runSpans[k].clipEndTick = blockClipCodeSpans[runStart + k].clipEndTick;
					runSpans[k].frameOffset = blockClipCodeSpans[runStart + k].frameOffset;
					runSpans[k].framesPerTick = blockClipCodeSpans[runStart + k].framesPerTick;
					runSpans[k].clipId = cid;
				}

				processPattern(
					m_clipCodeRuntime,
					nullptr, 0,
					m_pingBuf.data(), inCount, kMaxEventsPerBlock,
					blockStart, frames, safeBpm, safeRate,
					currentBar, scaleCtx,
					runSpans.data(), runLen);
			}
			runStart = runEnd;
		}
	}
	else if (m_clipCodeRuntime.hasActiveScheduledEvents())
	{
		m_clipCodeRuntime.drainDueEvents(blockStart, frames, m_pingBuf.data(), inCount, kMaxEventsPerBlock);
	}
	m_hasClipCodeWork.store(m_clipCodeRuntime.hasActiveScheduledEvents(), std::memory_order_release);

	sortEventsInBlock(m_pingBuf.data(), inCount);

	// 4. Ping-pong through enabled devices, propagating diatonic ScaleContext
	MidiFxEvent* srcBuf = m_pingBuf.data();
	MidiFxEvent* dstBuf = m_pongBuf.data();
	size_t srcCount = inCount;

	for (size_t i = 0; i < m_rtDeviceCount; ++i)
	{
		if (!m_rtDevices[i].config.enabled)
		{
			continue;
		}
		size_t dstCount = 0;
		processDevice(
			m_rtDevices[i],
			srcBuf, srcCount,
			dstBuf, dstCount, kMaxEventsPerBlock,
			blockStart, frames, safeBpm, safeRate,
			currentBar, scaleCtx,
			blockClipSpans.data(), clipSpanCount);
		sortEventsInBlock(dstBuf, dstCount);
		std::swap(srcBuf, dstBuf);
		srcCount = dstCount;
	}

	// 5. Copy to caller output buffer
	const size_t toCopy = std::min(srcCount, outCapacity);
	for (size_t i = 0; i < toCopy; ++i)
	{
		outEvents[i] = srcBuf[i];
	}
	return toCopy;
}

void MidiFxChain::processDevice(
	DeviceRuntime& dev,
	const MidiFxEvent* inBuf, size_t inCount,
	MidiFxEvent* outBuf, size_t& outCount, size_t outCap,
	int64_t blockStartFrame, f_cnt_t frames, double bpm, double sampleRate,
	int currentBar, ScaleContext& scaleCtx,
	const ClipTickSpan* clipSpans, size_t clipSpanCount)
{
	switch (dev.config.type)
	{
		case MidiFxType::ScaleLock:
			processScaleLock(dev, inBuf, inCount, outBuf, outCount, outCap, currentBar, scaleCtx);
			break;
		case MidiFxType::ChordStrum:
			processChordStrum(dev, inBuf, inCount, outBuf, outCount, outCap, blockStartFrame, frames, sampleRate, currentBar, scaleCtx);
			break;
		case MidiFxType::Arpeggiator:
			processArpeggiator(dev, inBuf, inCount, outBuf, outCount, outCap, blockStartFrame, frames, bpm, sampleRate, currentBar);
			break;
		case MidiFxType::ProbabilityHumanize:
			processProbabilityHumanize(dev, inBuf, inCount, outBuf, outCount, outCap, blockStartFrame, frames, sampleRate, currentBar);
			break;
		case MidiFxType::NoteEcho:
			processNoteEcho(dev, inBuf, inCount, outBuf, outCount, outCap, blockStartFrame, frames, bpm, sampleRate, currentBar, scaleCtx);
			break;
		case MidiFxType::Stutter:
			processStutter(dev, inBuf, inCount, outBuf, outCount, outCap, blockStartFrame, frames, bpm, sampleRate, currentBar, scaleCtx);
			break;
		case MidiFxType::Follow:
			processFollow(dev, inBuf, inCount, outBuf, outCount, outCap, currentBar);
			break;
		case MidiFxType::Pattern:
			processPattern(dev, inBuf, inCount, outBuf, outCount, outCap, blockStartFrame, frames, bpm, sampleRate, currentBar, scaleCtx, clipSpans, clipSpanCount);
			break;
		default:
			for (size_t i = 0; i < inCount; ++i) { pushOutEvent(outBuf, outCount, outCap, inBuf[i]); }
			break;
	}
}

// ============================================================================
// Device 1: Scale Lock
// ============================================================================

void MidiFxChain::processScaleLock(
	DeviceRuntime& dev, const MidiFxEvent* inBuf, size_t inCount,
	MidiFxEvent* outBuf, size_t& outCount, size_t outCap,
	int currentBar, ScaleContext& scaleCtx)
{
	// Propagate active scale context to downstream devices (ChordStrum / NoteEcho / Stutter)
	scaleCtx.active = true;
	scaleCtx.root = dev.config.scaleRoot;
	scaleCtx.scaleType = dev.config.scaleType;

	for (size_t i = 0; i < inCount; ++i)
	{
		const MidiFxEvent& ev = inBuf[i];
		if (ev.type == MidiFxEvent::Type::NoteOn)
		{
			TrackedMapping* slot = nullptr;
			for (auto& m : dev.mappings)
			{
				if (!m.active) { slot = &m; break; }
			}

			if (!dev.shouldTriggerOnNote(currentBar))
			{
				MidiFxEvent passEv = ev;
				passEv.tag = dev.nextOutTag++;
				if (slot)
				{
					slot->active = true;
					slot->inTag = ev.tag;
					slot->inKey = ev.key;
					slot->count = 1;
					slot->outKeys[0] = passEv.key;
					slot->outTags[0] = passEv.tag;
				}
				pushOutEvent(outBuf, outCount, outCap, passEv);
				continue;
			}

			bool keep = true;
			const int mappedKey = snapKeyToScale(
				ev.key, dev.config.scaleRoot, dev.config.scaleType, dev.config.scaleMode, keep);

			if (!keep)
			{
				if (slot)
				{
					slot->active = true;
					slot->inTag = ev.tag;
					slot->inKey = ev.key;
					slot->count = 0;
				}
				continue;
			}

			MidiFxEvent outEv = ev;
			outEv.key = mappedKey;
			outEv.tag = dev.nextOutTag++;

			if (slot)
			{
				slot->active = true;
				slot->inTag = ev.tag;
				slot->inKey = ev.key;
				slot->count = 1;
				slot->outKeys[0] = mappedKey;
				slot->outTags[0] = outEv.tag;
			}
			pushOutEvent(outBuf, outCount, outCap, outEv);
		}
		else
		{
			TrackedMapping* match = nullptr;
			for (auto& m : dev.mappings)
			{
				if (!m.active) { continue; }
				if ((ev.tag != 0 && m.inTag == ev.tag) || (ev.tag == 0 && m.inKey == ev.key))
				{
					match = &m;
					break;
				}
			}

			if (match)
			{
				for (int v = 0; v < match->count; ++v)
				{
					MidiFxEvent offEv = ev;
					offEv.key = match->outKeys[static_cast<size_t>(v)];
					offEv.tag = match->outTags[static_cast<size_t>(v)];
					pushOutEvent(outBuf, outCount, outCap, offEv);
				}
				match->active = false;
			}
			else
			{
				pushOutEvent(outBuf, outCount, outCap, ev);
			}
		}
	}
}

// ============================================================================
// Device 2: Chord & Strum (chromatic + diatonic FoxDot degree chords)
// ============================================================================

void MidiFxChain::processChordStrum(
	DeviceRuntime& dev, const MidiFxEvent* inBuf, size_t inCount,
	MidiFxEvent* outBuf, size_t& outCount, size_t outCap,
	int64_t blockStartFrame, f_cnt_t frames, double sampleRate,
	int currentBar, const ScaleContext& scaleCtx)
{
	dev.drainDueEvents(blockStartFrame, frames, outBuf, outCount, outCap);

	const ChordDef& def = kChordDefs[std::clamp(dev.config.chordType, 0, kNumChords - 1)];
	const int inv = std::clamp(dev.config.chordInversion, 0, 3);
	const int octaves = std::clamp(dev.config.chordOctaves, 1, 3);

	for (size_t i = 0; i < inCount; ++i)
	{
		const MidiFxEvent& ev = inBuf[i];
		if (ev.type == MidiFxEvent::Type::NoteOn)
		{
			TrackedMapping* slot = nullptr;
			for (auto& m : dev.mappings)
			{
				if (!m.active) { slot = &m; break; }
			}

			if (!dev.shouldTriggerOnNote(currentBar))
			{
				MidiFxEvent passEv = ev;
				passEv.tag = dev.nextOutTag++;
				if (slot)
				{
					slot->active = true;
					slot->inTag = ev.tag;
					slot->inKey = ev.key;
					slot->count = 1;
					slot->outKeys[0] = passEv.key;
					slot->outTags[0] = passEv.tag;
				}
				pushOutEvent(outBuf, outCount, outCap, passEv);
				continue;
			}

			// Compute base chord pitches (either chromatic semitones or diatonic scale degrees)
			std::array<int, 6> baseKeys{};
			const int baseCount = def.count;
			for (int k = 0; k < baseCount; ++k)
			{
				if (def.diatonic)
				{
					baseKeys[static_cast<size_t>(k)] = stepKeyDiatonic(
						ev.key, scaleCtx.root, scaleCtx.scaleType, def.intervals[k]);
				}
				else
				{
					baseKeys[static_cast<size_t>(k)] = ev.key + def.intervals[k];
				}
			}
			std::sort(baseKeys.begin(), baseKeys.begin() + baseCount);
			for (int step = 0; step < inv; ++step)
			{
				baseKeys[0] += 12;
				std::sort(baseKeys.begin(), baseKeys.begin() + baseCount);
			}

			// Expand across octaves with deduplication
			std::array<int, 16> voices{};
			int voiceCount = 0;
			for (int oct = 0; oct < octaves; ++oct)
			{
				for (int k = 0; k < baseCount && voiceCount < 16; ++k)
				{
					const int key = baseKeys[static_cast<size_t>(k)] + oct * 12;
					if (key < 0 || key >= NumKeys) { continue; }
					bool dup = false;
					for (int existing = 0; existing < voiceCount; ++existing)
					{
						if (voices[static_cast<size_t>(existing)] == key) { dup = true; break; }
					}
					if (!dup)
					{
						voices[static_cast<size_t>(voiceCount++)] = key;
					}
				}
			}

			if (voiceCount == 0) { continue; }
			std::sort(voices.begin(), voices.begin() + voiceCount);

			bool descending = false;
			if (dev.config.strumDirection == 1)
			{
				descending = true;
			}
			else if (dev.config.strumDirection == 2)
			{
				descending = dev.strumFlip;
				dev.strumFlip = !dev.strumFlip;
			}
			if (descending)
			{
				std::reverse(voices.begin(), voices.begin() + voiceCount);
			}

			if (slot)
			{
				slot->active = true;
				slot->inTag = ev.tag;
				slot->inKey = ev.key;
				slot->count = voiceCount;
			}

			const double strumFramesPerVoice = static_cast<double>(dev.config.strumMs) * 0.001 * sampleRate;
			for (int v = 0; v < voiceCount; ++v)
			{
				const float frac = voiceCount > 1 ? static_cast<float>(v) / static_cast<float>(voiceCount - 1) : 0.0f;
				const float velMult = 1.0f + (dev.config.velocityRamp / 100.0f) * frac;
				const int voiceVol = std::clamp(
					static_cast<int>(std::lround(static_cast<double>(ev.volume) * static_cast<double>(velMult))),
					1, static_cast<int>(MaxVolume));

				MidiFxEvent voiceEv = ev;
				voiceEv.key = voices[static_cast<size_t>(v)];
				voiceEv.volume = voiceVol;
				voiceEv.tag = dev.nextOutTag++;

				if (slot)
				{
					slot->outKeys[static_cast<size_t>(v)] = voiceEv.key;
					slot->outTags[static_cast<size_t>(v)] = voiceEv.tag;
				}

				const int64_t delayFrames = static_cast<int64_t>(std::llround(static_cast<double>(v) * strumFramesPerVoice));
				if (static_cast<int64_t>(ev.frameOffset) + delayFrames < static_cast<int64_t>(frames))
				{
					voiceEv.frameOffset = static_cast<f_cnt_t>(static_cast<int64_t>(ev.frameOffset) + delayFrames);
					pushOutEvent(outBuf, outCount, outCap, voiceEv);
				}
				else
				{
					const int64_t dueFrame = blockStartFrame + static_cast<int64_t>(ev.frameOffset) + delayFrames;
					dev.scheduleEvent(dueFrame, voiceEv);
				}
			}
		}
		else
		{
			TrackedMapping* match = nullptr;
			for (auto& m : dev.mappings)
			{
				if (!m.active) { continue; }
				if ((ev.tag != 0 && m.inTag == ev.tag) || (ev.tag == 0 && m.inKey == ev.key))
				{
					match = &m;
					break;
				}
			}

			if (match)
			{
				for (int v = 0; v < match->count; ++v)
				{
					const uint64_t outTag = match->outTags[static_cast<size_t>(v)];
					if (dev.findScheduledFrameByTag(outTag) >= 0)
					{
						dev.cancelScheduledByTag(outTag);
					}
					else
					{
						MidiFxEvent offEv = ev;
						offEv.key = match->outKeys[static_cast<size_t>(v)];
						offEv.tag = outTag;
						pushOutEvent(outBuf, outCount, outCap, offEv);
					}
				}
				match->active = false;
			}
			else
			{
				pushOutEvent(outBuf, outCount, outCap, ev);
			}
		}
	}
}

// ============================================================================
// Device 3: Arpeggiator
// ============================================================================

void MidiFxChain::processArpeggiator(
	DeviceRuntime& dev, const MidiFxEvent* inBuf, size_t inCount,
	MidiFxEvent* outBuf, size_t& outCount, size_t outCap,
	int64_t blockStartFrame, f_cnt_t frames, double bpm, double sampleRate,
	int currentBar)
{
	// If Bar-cycle condition is inactive and no arp notes are held, pass events cleanly through
	if (dev.config.condMode == 2)
	{
		const int interval = std::max(2, dev.config.condInterval);
		const int offset0 = std::clamp(dev.config.condOffset, 1, interval) - 1;
		const bool barActive = (std::max(0, currentBar) % interval) == offset0;
		bool anyHeld = false;
		for (const auto& h : dev.heldNotes) { if (h.active) { anyHeld = true; break; } }
		if (!barActive && !anyHeld)
		{
			dev.drainDueEvents(blockStartFrame, frames, outBuf, outCount, outCap);
			for (size_t i = 0; i < inCount; ++i)
			{
				pushOutEvent(outBuf, outCount, outCap, inBuf[i]);
			}
			return;
		}
	}

	const double quarterFrames = sampleRate * 60.0 / bpm;
	const double baseStepFrames = std::max(4.0, quarterFrames * kArpRateBeats[std::clamp(dev.config.arpRate, 0, 5)]);
	const double swingFrac = (static_cast<double>(dev.config.arpSwing) / 100.0) * 0.5;
	const int octaves = std::clamp(dev.config.arpOctaves, 1, 4);
	const int ratchets = std::clamp(dev.config.arpRatchet, 1, 4);
	const double gateRatio = static_cast<double>(dev.config.arpGate) / 100.0;
	const double accentBoost = (static_cast<double>(dev.config.arpAccent) / 100.0) * 0.5;

	auto countHeld = [&dev]() -> int {
		int c = 0;
		for (const auto& h : dev.heldNotes)
		{
			if (h.active) { ++c; }
		}
		return c;
	};

	auto stepDurationFrames = [baseStepFrames, swingFrac](int stepIdx) -> double {
		return ((stepIdx & 1) == 0)
			? baseStepFrames * (1.0 + swingFrac)
			: std::max(4.0, baseStepFrames * (1.0 - swingFrac));
	};

	auto triggerArpStep = [&](int64_t absFrame, f_cnt_t relFrame) {
		std::array<HeldArpNote, 32> active{};
		int activeCount = 0;
		for (const auto& h : dev.heldNotes)
		{
			if (h.active && activeCount < 32)
			{
				active[static_cast<size_t>(activeCount++)] = h;
			}
		}
		if (activeCount == 0) { return; }

		if (dev.config.arpDirection == 6) // AsPlayed
		{
			std::sort(active.begin(), active.begin() + activeCount,
				[](const HeldArpNote& a, const HeldArpNote& b) { return a.order < b.order; });
		}
		else
		{
			std::sort(active.begin(), active.begin() + activeCount,
				[](const HeldArpNote& a, const HeldArpNote& b) { return a.key < b.key; });
		}

		struct ArpVoice { int key; int volume; int panning; };
		std::array<ArpVoice, 128> pool{};
		int poolCount = 0;
		for (int oct = 0; oct < octaves; ++oct)
		{
			for (int k = 0; k < activeCount && poolCount < 128; ++k)
			{
				const int pitched = active[static_cast<size_t>(k)].key + oct * 12;
				if (pitched >= 0 && pitched < NumKeys)
				{
					pool[static_cast<size_t>(poolCount++)] = {
						pitched,
						active[static_cast<size_t>(k)].volume,
						active[static_cast<size_t>(k)].panning
					};
				}
			}
		}
		if (poolCount == 0) { return; }

		std::array<ArpVoice, 256> seq{};
		int seqLen = 0;
		switch (dev.config.arpDirection)
		{
			case 0: // Up
			case 5: // Random
			case 6: // AsPlayed
				for (int i = 0; i < poolCount; ++i) { seq[static_cast<size_t>(seqLen++)] = pool[static_cast<size_t>(i)]; }
				break;
			case 1: // Down
				for (int i = poolCount - 1; i >= 0; --i) { seq[static_cast<size_t>(seqLen++)] = pool[static_cast<size_t>(i)]; }
				break;
			case 2: // UpDown
				for (int i = 0; i < poolCount; ++i) { seq[static_cast<size_t>(seqLen++)] = pool[static_cast<size_t>(i)]; }
				for (int i = poolCount - 2; i > 0 && seqLen < 256; --i) { seq[static_cast<size_t>(seqLen++)] = pool[static_cast<size_t>(i)]; }
				break;
			case 3: // DownUp
				for (int i = poolCount - 1; i >= 0; --i) { seq[static_cast<size_t>(seqLen++)] = pool[static_cast<size_t>(i)]; }
				for (int i = 1; i < poolCount - 1 && seqLen < 256; ++i) { seq[static_cast<size_t>(seqLen++)] = pool[static_cast<size_t>(i)]; }
				break;
			case 4: // Converge
			{
				int lo = 0;
				int hi = poolCount - 1;
				while (lo <= hi && seqLen < 256)
				{
					seq[static_cast<size_t>(seqLen++)] = pool[static_cast<size_t>(lo++)];
					if (lo <= hi && seqLen < 256)
					{
						seq[static_cast<size_t>(seqLen++)] = pool[static_cast<size_t>(hi--)];
					}
				}
				break;
			}
			default:
				for (int i = 0; i < poolCount; ++i) { seq[static_cast<size_t>(seqLen++)] = pool[static_cast<size_t>(i)]; }
				break;
		}
		if (seqLen == 0) { return; }

		int idx = dev.arpStepIndex % seqLen;
		if (dev.config.arpDirection == 5)
		{
			idx = static_cast<int>(dev.nextRand() % static_cast<uint32_t>(seqLen));
		}

		const ArpVoice& chosen = seq[static_cast<size_t>(idx)];
		const bool isAccentStep = (dev.arpStepIndex % seqLen) == 0;
		const double stepDur = stepDurationFrames(dev.arpStepIndex);
		const double subDur = stepDur / static_cast<double>(ratchets);
		const int64_t gateFrames = std::max<int64_t>(1, static_cast<int64_t>(std::llround(subDur * gateRatio)));

		for (int r = 0; r < ratchets; ++r)
		{
			const int64_t subOffset = static_cast<int64_t>(std::llround(static_cast<double>(r) * subDur));
			const int64_t onAbs = absFrame + subOffset;
			const int64_t offAbs = onAbs + gateFrames;

			int vol = chosen.volume;
			if (isAccentStep && r == 0 && accentBoost > 0.0)
			{
				vol = std::clamp(
					static_cast<int>(std::lround(static_cast<double>(vol) * (1.0 + accentBoost))),
					1, static_cast<int>(MaxVolume));
			}

			MidiFxEvent onEv;
			onEv.type = MidiFxEvent::Type::NoteOn;
			onEv.key = chosen.key;
			onEv.volume = vol;
			onEv.panning = chosen.panning;
			onEv.tag = dev.nextOutTag++;
			onEv.frameOffset = relFrame;

			MidiFxEvent offEv = onEv;
			offEv.type = MidiFxEvent::Type::NoteOff;

			if (r == 0)
			{
				pushOutEvent(outBuf, outCount, outCap, onEv);
				dev.arpCurrentKey = onEv.key;
				dev.arpCurrentTag = onEv.tag;
			}
			else
			{
				dev.scheduleEvent(onAbs, onEv);
			}
			dev.scheduleEvent(offAbs, offEv);
		}

		dev.arpStepIndex++;
	};

	auto advanceArpRange = [&](f_cnt_t fromRel, f_cnt_t toRel) {
		if (toRel <= fromRel || countHeld() == 0) { return; }
		double cursor = static_cast<double>(fromRel);
		const double endRel = static_cast<double>(toRel);
		while (cursor < endRel)
		{
			const double curStepDur = stepDurationFrames(dev.arpStepIndex > 0 ? dev.arpStepIndex - 1 : 0);
			const double remaining = curStepDur - dev.arpPhaseFrames;
			if (cursor + remaining < endRel)
			{
				cursor += remaining;
				dev.arpPhaseFrames = 0.0;
				const f_cnt_t trigRel = std::clamp<f_cnt_t>(
					static_cast<f_cnt_t>(std::llround(cursor)), 0, frames - 1);
				triggerArpStep(blockStartFrame + static_cast<int64_t>(trigRel), trigRel);
			}
			else
			{
				dev.arpPhaseFrames += (endRel - cursor);
				cursor = endRel;
			}
		}
	};

	f_cnt_t curRel = 0;
	size_t i = 0;
	while (i < inCount)
	{
		const f_cnt_t evRel = std::clamp<f_cnt_t>(inBuf[i].frameOffset, curRel, frames - 1);
		advanceArpRange(curRel, evRel);
		curRel = evRel;

		bool processedOff = false;
		while (i < inCount
			&& std::clamp<f_cnt_t>(inBuf[i].frameOffset, curRel, frames - 1) == evRel
			&& inBuf[i].type == MidiFxEvent::Type::NoteOff)
		{
			const MidiFxEvent& ev = inBuf[i++];
			processedOff = true;
			for (auto& h : dev.heldNotes)
			{
				if (!h.active) { continue; }
				if ((ev.tag != 0 && h.tag == ev.tag) || (ev.tag == 0 && h.key == ev.key))
				{
					h.active = false;
					break;
				}
			}
		}

		if (processedOff && countHeld() == 0)
		{
			for (auto& s : dev.scheduled)
			{
				if (!s.active) { continue; }
				if (s.event.type == MidiFxEvent::Type::NoteOn)
				{
					const uint64_t cancelledTag = s.event.tag;
					s.active = false;
					for (auto& s2 : dev.scheduled)
					{
						if (s2.active && s2.event.type == MidiFxEvent::Type::NoteOff && s2.event.tag == cancelledTag)
						{
							s2.active = false;
						}
					}
				}
				else if (s.event.type == MidiFxEvent::Type::NoteOff)
				{
					MidiFxEvent offEv = s.event;
					offEv.frameOffset = evRel;
					pushOutEvent(outBuf, outCount, outCap, offEv);
					s.active = false;
				}
			}
			dev.arpCurrentKey = -1;
			dev.arpCurrentTag = 0;
			dev.arpPhaseFrames = 0.0;
			dev.arpStepIndex = 0;
		}

		const bool wasEmpty = (countHeld() == 0);
		bool processedOn = false;
		while (i < inCount
			&& std::clamp<f_cnt_t>(inBuf[i].frameOffset, curRel, frames - 1) == evRel
			&& inBuf[i].type == MidiFxEvent::Type::NoteOn)
		{
			const MidiFxEvent& ev = inBuf[i++];
			processedOn = true;
			HeldArpNote* slot = nullptr;
			for (auto& h : dev.heldNotes)
			{
				if (h.active && h.key == ev.key) { slot = &h; break; }
			}
			if (!slot)
			{
				for (auto& h : dev.heldNotes)
				{
					if (!h.active) { slot = &h; break; }
				}
			}
			if (slot)
			{
				slot->active = true;
				slot->tag = ev.tag;
				slot->key = ev.key;
				slot->volume = ev.volume;
				slot->panning = ev.panning;
				slot->order = ++dev.heldOrderCounter;
			}
		}

		if (processedOn && wasEmpty && countHeld() > 0)
		{
			dev.arpPhaseFrames = 0.0;
			dev.arpStepIndex = 0;
			triggerArpStep(blockStartFrame + static_cast<int64_t>(evRel), evRel);
		}
	}

	advanceArpRange(curRel, frames);
	dev.drainDueEvents(blockStartFrame, frames, outBuf, outCount, outCap);
}

// ============================================================================
// Device 4: Probability & Humanize
// ============================================================================

void MidiFxChain::processProbabilityHumanize(
	DeviceRuntime& dev, const MidiFxEvent* inBuf, size_t inCount,
	MidiFxEvent* outBuf, size_t& outCount, size_t outCap,
	int64_t blockStartFrame, f_cnt_t frames, double sampleRate,
	int currentBar)
{
	dev.drainDueEvents(blockStartFrame, frames, outBuf, outCount, outCap);

	for (size_t i = 0; i < inCount; ++i)
	{
		const MidiFxEvent& ev = inBuf[i];
		if (ev.type == MidiFxEvent::Type::NoteOn)
		{
			TrackedMapping* slot = nullptr;
			for (auto& m : dev.mappings)
			{
				if (!m.active) { slot = &m; break; }
			}

			if (!dev.shouldTriggerOnNote(currentBar))
			{
				MidiFxEvent passEv = ev;
				passEv.tag = dev.nextOutTag++;
				if (slot)
				{
					slot->active = true;
					slot->inTag = ev.tag;
					slot->inKey = ev.key;
					slot->count = 1;
					slot->outKeys[0] = passEv.key;
					slot->outTags[0] = passEv.tag;
				}
				pushOutEvent(outBuf, outCount, outCap, passEv);
				continue;
			}

			if (dev.config.probChance < 100.0f)
			{
				const float roll = dev.nextRand01() * 100.0f;
				if (roll > dev.config.probChance)
				{
					if (slot)
					{
						slot->active = true;
						slot->inTag = ev.tag;
						slot->inKey = ev.key;
						slot->count = 0;
					}
					continue;
				}
			}

			MidiFxEvent outEv = ev;
			outEv.tag = dev.nextOutTag++;

			if (dev.config.humanizeVelPct > 0.0f)
			{
				const float bipolar = dev.nextRand01() * 2.0f - 1.0f;
				const float mult = 1.0f + bipolar * (dev.config.humanizeVelPct / 100.0f);
				outEv.volume = std::clamp(
					static_cast<int>(std::lround(static_cast<double>(ev.volume) * static_cast<double>(mult))),
					1, static_cast<int>(MaxVolume));
			}

			if (dev.config.pitchRandRange > 0 && dev.config.pitchRandChance > 0.0f)
			{
				if ((dev.nextRand01() * 100.0f) <= dev.config.pitchRandChance)
				{
					const int range = dev.config.pitchRandRange;
					const int span = range * 2 + 1;
					const int delta = static_cast<int>(dev.nextRand() % static_cast<uint32_t>(span)) - range;
					outEv.key = std::clamp(ev.key + delta, 0, NumKeys - 1);
				}
			}

			if (slot)
			{
				slot->active = true;
				slot->inTag = ev.tag;
				slot->inKey = ev.key;
				slot->count = 1;
				slot->outKeys[0] = outEv.key;
				slot->outTags[0] = outEv.tag;
			}

			int64_t delayFrames = 0;
			if (dev.config.humanizeTimingMs > 0.0f)
			{
				delayFrames = static_cast<int64_t>(std::llround(
					static_cast<double>(dev.nextRand01()) * static_cast<double>(dev.config.humanizeTimingMs) * 0.001 * sampleRate));
			}

			if (static_cast<int64_t>(ev.frameOffset) + delayFrames < static_cast<int64_t>(frames))
			{
				outEv.frameOffset = static_cast<f_cnt_t>(static_cast<int64_t>(ev.frameOffset) + delayFrames);
				pushOutEvent(outBuf, outCount, outCap, outEv);
			}
			else
			{
				const int64_t dueFrame = blockStartFrame + static_cast<int64_t>(ev.frameOffset) + delayFrames;
				dev.scheduleEvent(dueFrame, outEv);
			}
		}
		else
		{
			TrackedMapping* match = nullptr;
			for (auto& m : dev.mappings)
			{
				if (!m.active) { continue; }
				if ((ev.tag != 0 && m.inTag == ev.tag) || (ev.tag == 0 && m.inKey == ev.key))
				{
					match = &m;
					break;
				}
			}

			if (match)
			{
				if (match->count > 0)
				{
					const uint64_t outTag = match->outTags[0];
					MidiFxEvent offEv = ev;
					offEv.key = match->outKeys[0];
					offEv.tag = outTag;

					const int64_t pendingOnFrame = dev.findScheduledFrameByTag(outTag);
					if (pendingOnFrame >= 0)
					{
						const int64_t offAbs = std::max(
							pendingOnFrame + 1,
							blockStartFrame + static_cast<int64_t>(ev.frameOffset));
						dev.scheduleEvent(offAbs, offEv);
					}
					else
					{
						pushOutEvent(outBuf, outCount, outCap, offEv);
					}
				}
				match->active = false;
			}
			else
			{
				pushOutEvent(outBuf, outCount, outCap, ev);
			}
		}
	}
}

// ============================================================================
// Device 5: Note Echo (chromatic or FoxDot diatonic .offadd)
// ============================================================================

void MidiFxChain::processNoteEcho(
	DeviceRuntime& dev, const MidiFxEvent* inBuf, size_t inCount,
	MidiFxEvent* outBuf, size_t& outCount, size_t outCap,
	int64_t blockStartFrame, f_cnt_t frames, double bpm, double sampleRate,
	int currentBar, const ScaleContext& scaleCtx)
{
	dev.drainDueEvents(blockStartFrame, frames, outBuf, outCount, outCap);

	const double quarterFrames = sampleRate * 60.0 / bpm;
	const int64_t delayFrames = std::max<int64_t>(
		1,
		static_cast<int64_t>(std::llround(
			quarterFrames * kEchoDivisionBeats[std::clamp(dev.config.echoDivision, 0, 5)])));
	const int repeats = std::clamp(dev.config.echoRepeats, 1, 8);
	const double decay = static_cast<double>(dev.config.echoDecayPct) / 100.0;

	for (size_t i = 0; i < inCount; ++i)
	{
		const MidiFxEvent& ev = inBuf[i];
		if (ev.type == MidiFxEvent::Type::NoteOn)
		{
			TrackedMapping* slot = nullptr;
			for (auto& m : dev.mappings)
			{
				if (!m.active) { slot = &m; break; }
			}

			MidiFxEvent dryEv = ev;
			dryEv.tag = dev.nextOutTag++;
			pushOutEvent(outBuf, outCount, outCap, dryEv);

			if (!dev.shouldTriggerOnNote(currentBar))
			{
				if (slot)
				{
					slot->active = true;
					slot->inTag = ev.tag;
					slot->inKey = ev.key;
					slot->count = 1;
					slot->outKeys[0] = dryEv.key;
					slot->outTags[0] = dryEv.tag;
				}
				continue;
			}

			if (slot)
			{
				slot->active = true;
				slot->inTag = ev.tag;
				slot->inKey = ev.key;
				slot->count = 1 + repeats;
				slot->outKeys[0] = dryEv.key;
				slot->outTags[0] = dryEv.tag;
			}

			double gain = 1.0;
			for (int r = 1; r <= repeats; ++r)
			{
				gain *= decay;
				const int echoKey = dev.config.echoDiatonic
					? stepKeyDiatonic(ev.key, scaleCtx.root, scaleCtx.scaleType, r * dev.config.echoPitchShift)
					: std::clamp(ev.key + r * dev.config.echoPitchShift, 0, NumKeys - 1);
				const int echoVol = std::clamp(
					static_cast<int>(std::lround(static_cast<double>(ev.volume) * gain)),
					1, static_cast<int>(MaxVolume));
				const int panSign = (r & 1) == 1 ? 1 : -1;
				const int echoPan = std::clamp(
					ev.panning + panSign * dev.config.echoPanSpread,
					static_cast<int>(PanningLeft), static_cast<int>(PanningRight));

				MidiFxEvent echoEv = ev;
				echoEv.key = echoKey;
				echoEv.volume = echoVol;
				echoEv.panning = echoPan;
				echoEv.tag = dev.nextOutTag++;

				if (slot)
				{
					slot->outKeys[static_cast<size_t>(r)] = echoEv.key;
					slot->outTags[static_cast<size_t>(r)] = echoEv.tag;
				}

				const int64_t dueFrame = blockStartFrame + static_cast<int64_t>(ev.frameOffset) + static_cast<int64_t>(r) * delayFrames;
				if (dueFrame < blockStartFrame + static_cast<int64_t>(frames))
				{
					echoEv.frameOffset = static_cast<f_cnt_t>(dueFrame - blockStartFrame);
					pushOutEvent(outBuf, outCount, outCap, echoEv);
				}
				else
				{
					dev.scheduleEvent(dueFrame, echoEv);
				}
			}
		}
		else
		{
			TrackedMapping* match = nullptr;
			for (auto& m : dev.mappings)
			{
				if (!m.active) { continue; }
				if ((ev.tag != 0 && m.inTag == ev.tag) || (ev.tag == 0 && m.inKey == ev.key))
				{
					match = &m;
					break;
				}
			}

			if (match)
			{
				MidiFxEvent dryOff = ev;
				dryOff.key = match->outKeys[0];
				dryOff.tag = match->outTags[0];
				pushOutEvent(outBuf, outCount, outCap, dryOff);

				for (int r = 1; r < match->count; ++r)
				{
					MidiFxEvent echoOff = ev;
					echoOff.key = match->outKeys[static_cast<size_t>(r)];
					echoOff.tag = match->outTags[static_cast<size_t>(r)];
					const int64_t dueFrame = blockStartFrame + static_cast<int64_t>(ev.frameOffset) + static_cast<int64_t>(r) * delayFrames;
					if (dueFrame < blockStartFrame + static_cast<int64_t>(frames))
					{
						echoOff.frameOffset = static_cast<f_cnt_t>(dueFrame - blockStartFrame);
						pushOutEvent(outBuf, outCount, outCap, echoOff);
					}
					else
					{
						dev.scheduleEvent(dueFrame, echoOff);
					}
				}
				match->active = false;
			}
			else
			{
				pushOutEvent(outBuf, outCount, outCap, ev);
			}
		}
	}
}

// ============================================================================
// Device 6: Stutter (FoxDot .stutter(n, dur, pan))
// ============================================================================

void MidiFxChain::processStutter(
	DeviceRuntime& dev, const MidiFxEvent* inBuf, size_t inCount,
	MidiFxEvent* outBuf, size_t& outCount, size_t outCap,
	int64_t blockStartFrame, f_cnt_t frames, double bpm, double sampleRate,
	int currentBar, const ScaleContext& scaleCtx)
{
	dev.drainDueEvents(blockStartFrame, frames, outBuf, outCount, outCap);

	const double quarterFrames = sampleRate * 60.0 / bpm;
	const int64_t stepFrames = std::max<int64_t>(
		4,
		static_cast<int64_t>(std::llround(
			quarterFrames * kStutterDivisionBeats[std::clamp(dev.config.stutterDivision, 0, 4)])));
	const int hitCount = std::clamp(dev.config.stutterCount, 2, 8);
	const int64_t gateFrames = std::max<int64_t>(
		1,
		static_cast<int64_t>(std::llround(static_cast<double>(stepFrames) * (static_cast<double>(dev.config.stutterGate) / 100.0))));

	for (size_t i = 0; i < inCount; ++i)
	{
		const MidiFxEvent& ev = inBuf[i];
		if (ev.type == MidiFxEvent::Type::NoteOn)
		{
			TrackedMapping* slot = nullptr;
			for (auto& m : dev.mappings)
			{
				if (!m.active) { slot = &m; break; }
			}

			if (!dev.shouldTriggerOnNote(currentBar))
			{
				MidiFxEvent passEv = ev;
				passEv.tag = dev.nextOutTag++;
				if (slot)
				{
					slot->active = true;
					slot->inTag = ev.tag;
					slot->inKey = ev.key;
					slot->count = 1;
					slot->outKeys[0] = passEv.key;
					slot->outTags[0] = passEv.tag;
				}
				pushOutEvent(outBuf, outCount, outCap, passEv);
				continue;
			}

			if (slot)
			{
				slot->active = true;
				slot->inTag = ev.tag;
				slot->inKey = ev.key;
				// Encode stuttered notes by storing hitCount tags (all self-gated via dev.scheduled)
				slot->count = hitCount;
			}

			for (int h = 0; h < hitCount; ++h)
			{
				const float frac = hitCount > 1 ? static_cast<float>(h) / static_cast<float>(hitCount - 1) : 0.0f;
				const float velMult = 1.0f + (dev.config.stutterVelRamp / 100.0f) * frac;
				const int hitVol = std::clamp(
					static_cast<int>(std::lround(static_cast<double>(ev.volume) * static_cast<double>(velMult))),
					1, static_cast<int>(MaxVolume));
				const int hitKey = dev.config.stutterDiatonic
					? stepKeyDiatonic(ev.key, scaleCtx.root, scaleCtx.scaleType, h * dev.config.stutterPitchStep)
					: std::clamp(ev.key + h * dev.config.stutterPitchStep, 0, NumKeys - 1);
				const int panSign = (h & 1) == 0 ? -1 : 1;
				const int hitPan = std::clamp(
					ev.panning + panSign * dev.config.stutterPanSpread,
					static_cast<int>(PanningLeft), static_cast<int>(PanningRight));

				MidiFxEvent onEv = ev;
				onEv.type = MidiFxEvent::Type::NoteOn;
				onEv.key = hitKey;
				onEv.volume = hitVol;
				onEv.panning = hitPan;
				onEv.tag = dev.nextOutTag++;

				MidiFxEvent offEv = onEv;
				offEv.type = MidiFxEvent::Type::NoteOff;

				if (slot)
				{
					slot->outKeys[static_cast<size_t>(h)] = onEv.key;
					slot->outTags[static_cast<size_t>(h)] = onEv.tag;
				}

				const int64_t onAbs = blockStartFrame + static_cast<int64_t>(ev.frameOffset) + static_cast<int64_t>(h) * stepFrames;
				const int64_t offAbs = onAbs + gateFrames;

				if (onAbs < blockStartFrame + static_cast<int64_t>(frames))
				{
					onEv.frameOffset = static_cast<f_cnt_t>(onAbs - blockStartFrame);
					pushOutEvent(outBuf, outCount, outCap, onEv);
				}
				else
				{
					dev.scheduleEvent(onAbs, onEv);
				}

				if (offAbs < blockStartFrame + static_cast<int64_t>(frames))
				{
					offEv.frameOffset = static_cast<f_cnt_t>(offAbs - blockStartFrame);
					pushOutEvent(outBuf, outCount, outCap, offEv);
				}
				else
				{
					dev.scheduleEvent(offAbs, offEv);
				}
			}
		}
		else
		{
			TrackedMapping* match = nullptr;
			for (auto& m : dev.mappings)
			{
				if (!m.active) { continue; }
				if ((ev.tag != 0 && m.inTag == ev.tag) || (ev.tag == 0 && m.inKey == ev.key))
				{
					match = &m;
					break;
				}
			}

			if (match)
			{
				if (match->count == 1)
				{
					// Was a dry passthrough (condition did not trigger)
					MidiFxEvent offEv = ev;
					offEv.key = match->outKeys[0];
					offEv.tag = match->outTags[0];
					pushOutEvent(outBuf, outCount, outCap, offEv);
				}
				else
				{
					// Cancel any future unplayed stutter hits; keep active hit's scheduled gate NoteOff
					for (int h = 0; h < match->count; ++h)
					{
						const uint64_t tag = match->outTags[static_cast<size_t>(h)];
						if (dev.findScheduledFrameByTag(tag) >= 0)
						{
							dev.cancelScheduledByTag(tag);
						}
					}
				}
				match->active = false;
			}
			else
			{
				pushOutEvent(outBuf, outCount, outCap, ev);
			}
		}
	}
}

// ============================================================================
// Device 7: Follow Track (FoxDot p2.follow(p1))
// ============================================================================

void MidiFxChain::processFollow(
	DeviceRuntime& dev, const MidiFxEvent* inBuf, size_t inCount,
	MidiFxEvent* outBuf, size_t& outCount, size_t outCap,
	int currentBar)
{
	const MidiLivePitchSnapshot snap = MidiLivePitchBus::readSnapshot(dev.config.followTrackUid);

	for (size_t i = 0; i < inCount; ++i)
	{
		const MidiFxEvent& ev = inBuf[i];
		if (ev.type == MidiFxEvent::Type::NoteOn)
		{
			TrackedMapping* slot = nullptr;
			for (auto& m : dev.mappings)
			{
				if (!m.active) { slot = &m; break; }
			}

			const bool hasSource = (snap.lastRootKey >= 0 || snap.activeMaskLo != 0 || snap.activeMaskHi != 0);
			if (!hasSource || !dev.shouldTriggerOnNote(currentBar))
			{
				MidiFxEvent passEv = ev;
				passEv.tag = dev.nextOutTag++;
				if (slot)
				{
					slot->active = true;
					slot->inTag = ev.tag;
					slot->inKey = ev.key;
					slot->count = 1;
					slot->outKeys[0] = passEv.key;
					slot->outTags[0] = passEv.tag;
				}
				pushOutEvent(outBuf, outCount, outCap, passEv);
				continue;
			}

			if (dev.config.followMode == 1) // Follow Chord: replace trigger with source's active chord keys
			{
				std::array<int, 16> chordKeys{};
				int chordCount = 0;
				for (int k = 0; k < 64 && chordCount < 16; ++k)
				{
					if ((snap.activeMaskLo & (uint64_t{1} << k)) != 0)
					{
						chordKeys[static_cast<size_t>(chordCount++)] = std::clamp(k + dev.config.followTranspose, 0, NumKeys - 1);
					}
				}
				for (int k = 0; k < 64 && chordCount < 16; ++k)
				{
					if ((snap.activeMaskHi & (uint64_t{1} << k)) != 0)
					{
						chordKeys[static_cast<size_t>(chordCount++)] = std::clamp(64 + k + dev.config.followTranspose, 0, NumKeys - 1);
					}
				}
				if (chordCount == 0 && snap.lastRootKey >= 0)
				{
					chordKeys[0] = std::clamp(snap.lastRootKey + dev.config.followTranspose, 0, NumKeys - 1);
					chordCount = 1;
				}

				if (slot)
				{
					slot->active = true;
					slot->inTag = ev.tag;
					slot->inKey = ev.key;
					slot->count = chordCount;
				}
				for (int v = 0; v < chordCount; ++v)
				{
					MidiFxEvent outEv = ev;
					outEv.key = chordKeys[static_cast<size_t>(v)];
					outEv.tag = dev.nextOutTag++;
					if (slot)
					{
						slot->outKeys[static_cast<size_t>(v)] = outEv.key;
						slot->outTags[static_cast<size_t>(v)] = outEv.tag;
					}
					pushOutEvent(outBuf, outCount, outCap, outEv);
				}
			}
			else if (dev.config.followMode == 2) // Follow Scale: snap to active pitch classes
			{
				uint16_t pcMask = 0;
				for (int k = 0; k < 64; ++k)
				{
					if ((snap.activeMaskLo & (uint64_t{1} << k)) != 0) { pcMask |= static_cast<uint16_t>(1u << (k % 12)); }
					if ((snap.activeMaskHi & (uint64_t{1} << k)) != 0) { pcMask |= static_cast<uint16_t>(1u << ((64 + k) % 12)); }
				}
				if (pcMask == 0 && snap.lastRootKey >= 0)
				{
					pcMask = static_cast<uint16_t>(1u << (snap.lastRootKey % 12));
				}

				bool keep = true;
				const int shifted = std::clamp(ev.key + dev.config.followTranspose, 0, NumKeys - 1);
				const int mapped = snapKeyToMask(shifted, 0, pcMask, 0, keep);

				MidiFxEvent outEv = ev;
				outEv.key = mapped;
				outEv.tag = dev.nextOutTag++;
				if (slot)
				{
					slot->active = true;
					slot->inTag = ev.tag;
					slot->inKey = ev.key;
					slot->count = 1;
					slot->outKeys[0] = mapped;
					slot->outTags[0] = outEv.tag;
				}
				pushOutEvent(outBuf, outCount, outCap, outEv);
			}
			else // 0: Follow Root (pitch-class transposition preserving melody octave)
			{
				const int rootPc = snap.lastRootKey >= 0 ? (snap.lastRootKey % 12) : 0;
				const int mapped = std::clamp(ev.key + rootPc + dev.config.followTranspose, 0, NumKeys - 1);

				MidiFxEvent outEv = ev;
				outEv.key = mapped;
				outEv.tag = dev.nextOutTag++;
				if (slot)
				{
					slot->active = true;
					slot->inTag = ev.tag;
					slot->inKey = ev.key;
					slot->count = 1;
					slot->outKeys[0] = mapped;
					slot->outTags[0] = outEv.tag;
				}
				pushOutEvent(outBuf, outCount, outCap, outEv);
			}
		}
		else
		{
			TrackedMapping* match = nullptr;
			for (auto& m : dev.mappings)
			{
				if (!m.active) { continue; }
				if ((ev.tag != 0 && m.inTag == ev.tag) || (ev.tag == 0 && m.inKey == ev.key))
				{
					match = &m;
					break;
				}
			}
			if (match)
			{
				for (int v = 0; v < match->count; ++v)
				{
					MidiFxEvent offEv = ev;
					offEv.key = match->outKeys[static_cast<size_t>(v)];
					offEv.tag = match->outTags[static_cast<size_t>(v)];
					pushOutEvent(outBuf, outCount, outCap, offEv);
				}
				match->active = false;
			}
			else
			{
				pushOutEvent(outBuf, outCount, outCap, ev);
			}
		}
	}
}

// ============================================================================
// Device 8: Live Pattern (FoxDot / Tidal / Strudel Mini-Notation)
// ============================================================================

void MidiFxChain::processPattern(
	DeviceRuntime& dev, const MidiFxEvent* inBuf, size_t inCount,
	MidiFxEvent* outBuf, size_t& outCount, size_t outCap,
	int64_t blockStartFrame, f_cnt_t frames, double bpm, double sampleRate,
	int currentBar, ScaleContext& scaleCtx,
	const ClipTickSpan* clipSpans, size_t clipSpanCount)
{
	// 1. Resolve scale context and propagate downstream (so NoteEcho / ChordStrum inherit Live Pattern's scale)
	int effectiveRoot = dev.config.patternRoot;
	int effectiveScale = 1; // Natural Minor fallback
	if (dev.config.patternScale == 0) // Upstream Scale Lock
	{
		if (scaleCtx.active)
		{
			effectiveRoot = scaleCtx.root;
			effectiveScale = scaleCtx.scaleType;
		}
		else
		{
			effectiveRoot = dev.config.patternRoot;
			effectiveScale = 1;
		}
	}
	else if (dev.config.patternScale <= kNumScales)
	{
		effectiveScale = dev.config.patternScale - 1;
	}
	else
	{
		effectiveScale = kNumScales; // Chromatic (12-st)
	}

	if (effectiveScale < kNumScales)
	{
		scaleCtx.active = true;
		scaleCtx.root = effectiveRoot;
		scaleCtx.scaleType = effectiveScale;
	}

	const int inputMode = dev.config.patternInputMode; // 0=Auto(Transpose), 1=FixedRoot, 2=Layer(Thru)

	auto handleInputEvent = [&](const MidiFxEvent& ev) noexcept {
		if (ev.type == MidiFxEvent::Type::NoteOn)
		{
			HeldArpNote* target = nullptr;
			for (auto& h : dev.heldNotes)
			{
				if (h.active && ((ev.tag != 0 && h.tag == ev.tag) || (ev.tag == 0 && h.key == ev.key)))
				{
					target = &h;
					break;
				}
			}
			if (!target)
			{
				for (auto& h : dev.heldNotes)
				{
					if (!h.active)
					{
						target = &h;
						break;
					}
				}
			}
			if (target)
			{
				target->active = true;
				target->tag = ev.tag;
				target->key = ev.key;
				target->volume = ev.volume;
				target->panning = ev.panning;
				target->order = ++dev.heldOrderCounter;
			}

			if (inputMode == 2) // Layer (Thru)
			{
				MidiFxEvent thru = ev;
				thru.tag = dev.nextOutTag++;
				for (auto& m : dev.mappings)
				{
					if (!m.active)
					{
						m.active = true;
						m.inTag = ev.tag;
						m.inKey = ev.key;
						m.count = 1;
						m.outKeys[0] = thru.key;
						m.outTags[0] = thru.tag;
						break;
					}
				}
				pushOutEvent(outBuf, outCount, outCap, thru);
			}
		}
		else
		{
			for (auto& h : dev.heldNotes)
			{
				if (h.active && ((ev.tag != 0 && h.tag == ev.tag) || (ev.tag == 0 && h.key == ev.key)))
				{
					h.active = false;
				}
			}

			if (inputMode == 2) // Layer (Thru)
			{
				for (auto& m : dev.mappings)
				{
					if (m.active && ((ev.tag != 0 && m.inTag == ev.tag) || (ev.tag == 0 && m.inKey == ev.key)))
					{
						MidiFxEvent offEv = ev;
						offEv.key = m.outKeys[0];
						offEv.tag = m.outTags[0];
						pushOutEvent(outBuf, outCount, outCap, offEv);
						m.active = false;
						break;
					}
				}
			}
		}
	};

	auto latestHeldNote = [&](int& outKey, int& outVol, int& outPan) noexcept -> bool {
		uint64_t bestOrder = 0;
		const HeldArpNote* best = nullptr;
		for (const auto& h : dev.heldNotes)
		{
			if (h.active && (!best || h.order >= bestOrder))
			{
				best = &h;
				bestOrder = h.order;
			}
		}
		if (!best) { return false; }
		outKey = best->key;
		outVol = best->volume;
		outPan = best->panning;
		return true;
	};

	const CompiledMidiPattern& pat = dev.compiledPattern;
	const bool canGenerate = pat.valid && !pat.notes.empty && pat.notes.rootIdx >= 0;
	const double ticksPerBeat = static_cast<double>(DefaultTicksPerBar) / 4.0;
	const double nominalFramesPerTick = std::max(1.0, (sampleRate * 60.0 / bpm) / ticksPerBeat);

	auto evaluateTickWindow = [&](
		double winStartTick, double winEndTick, double maxRemainingTicks,
		int64_t winStartAbsFrame, double fpt, int barForCond) noexcept {
		if (!canGenerate || winEndTick <= winStartTick) { return; }

		if (winStartTick < dev.patCursorPassStartTick - 1e-6)
		{
			dev.patCursorPass = 0;
			dev.patCursorPassStartTick = 0.0;
			dev.patCursorNoteOrdinal = 0;
		}

		std::array<PatternEngine::FlatNoteEvent, PatternEngine::kMaxFlatPassEvents> flatEvents{};
		size_t flatCount = 0;
		uint64_t passNoteSteps = 0;

		// Fast-forward cursor to the pass containing winStartTick
		int guard = 0;
		while (guard++ < 512)
		{
			const double passLen = PatternEngine::flattenPass(
				pat, dev.config.patternRate, dev.patCursorPass, dev.patCursorPassStartTick,
				flatEvents, flatCount, passNoteSteps);
			if (dev.patCursorPassStartTick + passLen > winStartTick + 1e-7)
			{
				break;
			}
			dev.patCursorPassStartTick += passLen;
			dev.patCursorNoteOrdinal += passNoteSteps;
			++dev.patCursorPass;
		}

		int heldKey = -1;
		int heldVol = DefaultVolume;
		int heldPan = DefaultPanning;
		const bool hasHeld = (inputMode == 0) && latestHeldNote(heldKey, heldVol, heldPan);
		const int defaultAnchor = (dev.config.patternBaseOctave + 1) * 12 + effectiveRoot;
		const int anchorKey = hasHeld
			? std::clamp(heldKey + (dev.config.patternBaseOctave - 4) * 12, 0, NumKeys - 1)
			: std::clamp(defaultAnchor, 0, NumKeys - 1);
		const double velInputScale = hasHeld
			? (static_cast<double>(heldVol) / static_cast<double>(DefaultVolume))
			: 1.0;

		// Inspect current pass (and next pass if winEndTick crosses a pass boundary)
		int64_t inspectPass = dev.patCursorPass;
		double inspectPassStart = dev.patCursorPassStartTick;
		uint64_t inspectNoteOrdBase = dev.patCursorNoteOrdinal;

		for (int passIter = 0; passIter < 3 && inspectPassStart < winEndTick - 1e-7; ++passIter)
		{
			const double passLen = PatternEngine::flattenPass(
				pat, dev.config.patternRate, inspectPass, inspectPassStart,
				flatEvents, flatCount, passNoteSteps);
			const double passEnd = inspectPassStart + passLen;

			// Cross-pass tie lookahead: if final event is a Note ending at passEnd, check leading Tie in next pass
			if (flatCount > 0)
			{
				auto& lastEv = flatEvents[flatCount - 1];
				if (lastEv.kind == PatternEngine::FlatNoteEvent::Kind::Note
					&& std::abs(lastEv.endTick - passEnd) < 1e-4)
				{
					std::array<PatternEngine::FlatNoteEvent, PatternEngine::kMaxFlatPassEvents> nextFlat{};
					size_t nextCount = 0;
					uint64_t nextSteps = 0;
					PatternEngine::flattenPass(
						pat, dev.config.patternRate, inspectPass + 1, passEnd,
						nextFlat, nextCount, nextSteps);
					double expectedTieStart = passEnd;
					for (size_t ni = 0; ni < nextCount; ++ni)
					{
						if (nextFlat[ni].kind == PatternEngine::FlatNoteEvent::Kind::Tie
							&& std::abs(nextFlat[ni].startTick - expectedTieStart) < 1e-4)
						{
							lastEv.endTick = nextFlat[ni].endTick;
							expectedTieStart = nextFlat[ni].endTick;
						}
						else
						{
							break;
						}
					}
				}
			}

			std::array<float, 64> octVals{};
			std::array<float, 64> velVals{};
			const size_t octCount = PatternEngine::evaluateScalarPass(pat.oct, inspectPass, octVals, 0.0f);
			const size_t velCount = PatternEngine::evaluateScalarPass(pat.vel, inspectPass, velVals, 100.0f);

			const double swingPct = static_cast<double>(dev.config.patternSwing);
			const double swingGridTicks = PatternEngine::isCycleRate(dev.config.patternRate)
				? (passLen / static_cast<double>(std::max<uint16_t>(1, pat.notes.topStepCount)))
				: PatternEngine::baseStepOrCycleTicks(dev.config.patternRate);

			uint64_t localOrd = 0;
			for (size_t ei = 0; ei < flatCount; ++ei)
			{
				const auto& fev = flatEvents[ei];
				if (fev.kind != PatternEngine::FlatNoteEvent::Kind::Note || fev.voiceCount == 0)
				{
					continue;
				}
				const uint64_t noteOrd = inspectNoteOrdBase + localOrd;
				++localOrd;

				const double snappedStart = PatternEngine::snapNearInt(fev.startTick);
				if (snappedStart < winStartTick || snappedStart >= winEndTick)
				{
					continue;
				}
				// Do not trigger a brand-new note at or beyond the block's remaining boundary
				if (snappedStart - winStartTick >= maxRemainingTicks - 1e-6)
				{
					continue;
				}

				const int eventBar = barForCond >= 0
					? barForCond
					: static_cast<int>(std::max(0.0, std::floor(snappedStart / static_cast<double>(DefaultTicksPerBar))));
				if (!dev.shouldTriggerOnNote(eventBar))
				{
					continue;
				}

				double rawDurTicks = std::max(0.25, fev.endTick - snappedStart);
				double swingOffsetTicks = 0.0;
				if (swingPct > 0.0 && swingGridTicks > 0.5)
				{
					const double gridIdx = snappedStart / swingGridTicks;
					const double nearestInt = std::round(gridIdx);
					if (std::abs(gridIdx - nearestInt) < 1e-3 && (static_cast<int64_t>(nearestInt) & 1LL) == 1LL)
					{
						swingOffsetTicks = (swingPct / 100.0) * (swingGridTicks / 3.0);
					}
				}

				const double subTickOffset = std::max(0.0, (snappedStart - winStartTick) + swingOffsetTicks);
				const double availTicks = std::max(0.1, maxRemainingTicks - subTickOffset);
				const double gatedTicks = std::min(
					availTicks,
					rawDurTicks * (static_cast<double>(dev.config.patternGate) / 100.0));

				const int64_t dueOnFrame = winStartAbsFrame + std::max<int64_t>(0, static_cast<int64_t>(std::llround(subTickOffset * fpt)));
				const int64_t gateFrames = std::max<int64_t>(1, static_cast<int64_t>(std::llround(gatedTicks * fpt)));
				const int64_t dueOffFrame = dueOnFrame + gateFrames;

				const int octOff = std::clamp(
					static_cast<int>(std::lround(octVals[static_cast<size_t>(noteOrd % octCount)])), -4, 4);
				const double rawVel = static_cast<double>(velVals[static_cast<size_t>(noteOrd % velCount)]) * velInputScale;
				const int finalPan = hasHeld ? heldPan : DefaultPanning;

				dev.patLastOpenTagCount = 0;
				int primaryKey = -1;

				std::array<int, 8> emittedKeys{};
				uint8_t emittedCount = 0;
				for (uint8_t vi = 0; vi < fev.voiceCount; ++vi)
				{
					if (fev.voices[vi].probPct < 100
						&& (dev.nextRand01() * 100.0f) >= static_cast<float>(fev.voices[vi].probPct))
					{
						continue;
					}

					const int midiKey = PatternEngine::resolveVoiceMidiKey(
						fev.voices[vi], anchorKey, octOff,
						effectiveRoot, effectiveScale, dev.config.patternBaseOctave);

					// Deduplicate identical keys inside the same chord
					bool dup = false;
					for (uint8_t pj = 0; pj < emittedCount; ++pj)
					{
						if (emittedKeys[pj] == midiKey)
						{
							dup = true;
							break;
						}
					}
					if (dup) { continue; }
					if (emittedCount < emittedKeys.size())
					{
						emittedKeys[emittedCount++] = midiKey;
					}

					const double voiceVel = rawVel * (static_cast<double>(fev.voices[vi].velPct) / 100.0);
					const int voiceVol = std::clamp(
						static_cast<int>(std::lround(voiceVel)), 1, static_cast<int>(MaxVolume));

					MidiFxEvent onEv;
					onEv.type = MidiFxEvent::Type::NoteOn;
					onEv.key = midiKey;
					onEv.volume = voiceVol;
					onEv.panning = finalPan;
					onEv.frameOffset = 0;
					onEv.lengthFrames = static_cast<f_cnt_t>(gateFrames);
					onEv.tag = dev.nextOutTag++;

					MidiFxEvent offEv = onEv;
					offEv.type = MidiFxEvent::Type::NoteOff;
					offEv.lengthFrames = 0;

					dev.scheduleEvent(dueOnFrame, onEv);
					dev.scheduleEvent(dueOffFrame, offEv);

					if (dev.patLastOpenTagCount < dev.patLastOpenTags.size())
					{
						dev.patLastOpenTags[dev.patLastOpenTagCount++] = onEv.tag;
					}
					if (primaryKey < 0) { primaryKey = midiKey; }
				}

				if (primaryKey >= 0)
				{
					const int cycleMod = std::max<int>(1, static_cast<int>(pat.notes.cyclePasses));
					dev.patLastEmittedPass = static_cast<int>(inspectPass % cycleMod);
					dev.patLastEmittedKey = primaryKey;
					dev.patLastActiveBlockFrame = blockStartFrame;
				}
			}

			inspectPassStart = passEnd;
			inspectNoteOrdBase += passNoteSteps;
			++inspectPass;
		}
	};

	size_t inIdx = 0;

	if (clipSpanCount > 0)
	{
		dev.patLiveAuditionWasHeld = false;

		for (size_t si = 0; si < clipSpanCount; ++si)
		{
			const ClipTickSpan& sp = clipSpans[si];
			while (inIdx < inCount && inBuf[inIdx].frameOffset <= sp.frameOffset)
			{
				handleInputEvent(inBuf[inIdx++]);
			}

			const int64_t spanAbsFrame = blockStartFrame + static_cast<int64_t>(sp.frameOffset);
			const int64_t maxGapFrames = static_cast<int64_t>(sp.framesPerTick) * 6;
			const bool recentSpan = (spanAbsFrame - dev.patLastSpanBlockFrame) <= maxGapFrames;
			const bool sameClip = (sp.clipId == dev.patPrevClipId);

			if (sameClip && recentSpan && sp.clipRelTick == 0 && dev.patPrevClipTick == sp.clipEndTick - 1)
			{
				// Seamless pattern loop wrap -> keep advancing alternating `< >` passes across repeats!
				dev.patLoopOffsetTicks += std::max<int64_t>(1, static_cast<int64_t>(sp.clipEndTick));
			}
			else if (!(sameClip && recentSpan && sp.clipRelTick > dev.patPrevClipTick
				&& (sp.clipRelTick - dev.patPrevClipTick) <= 4))
			{
				// New Song block, playhead seek, or gap between blocks -> start fresh from pass 0 at clipRelTick
				dev.patLoopOffsetTicks = 0;
				dev.patCursorPass = 0;
				dev.patCursorPassStartTick = 0.0;
				dev.patCursorNoteOrdinal = 0;
			}

			dev.patPrevClipTick = sp.clipRelTick;
			dev.patPrevClipId = sp.clipId;
			dev.patLastSpanBlockFrame = spanAbsFrame;

			const double effTick0 = static_cast<double>(dev.patLoopOffsetTicks + static_cast<int64_t>(sp.clipRelTick));
			const double effTick1 = effTick0 + 1.0;
			const double remBlockTicks = static_cast<double>(std::max<tick_t>(1, sp.clipEndTick - sp.clipRelTick));
			const int condBar = (dev.config.condMode == 2)
				? (currentBar >= 0 ? currentBar : static_cast<int>(effTick0 / static_cast<double>(DefaultTicksPerBar)))
				: -1;

			evaluateTickWindow(
				effTick0, effTick1, remBlockTicks,
				spanAbsFrame, static_cast<double>(sp.framesPerTick), condBar);
		}

		while (inIdx < inCount)
		{
			handleInputEvent(inBuf[inIdx++]);
		}
	}
	else
	{
		// No active Song block or Pattern tick span in this audio period:
		// support live MIDI keyboard hold-to-audition when Input == Auto (Transpose)!
		f_cnt_t lastReleaseOffset = 0;
		while (inIdx < inCount)
		{
			if (inBuf[inIdx].type == MidiFxEvent::Type::NoteOff)
			{
				lastReleaseOffset = inBuf[inIdx].frameOffset;
			}
			handleInputEvent(inBuf[inIdx++]);
		}

		const bool transportIdleForSpan = (blockStartFrame - dev.patLastSpanBlockFrame) > static_cast<int64_t>(nominalFramesPerTick * 4.0);
		if (transportIdleForSpan && inputMode == 0)
		{
			int heldKey = -1;
			int heldVol = DefaultVolume;
			int heldPan = DefaultPanning;
			const bool hasHeld = latestHeldNote(heldKey, heldVol, heldPan);
			if (hasHeld)
			{
				if (!dev.patLiveAuditionWasHeld)
				{
					dev.patLiveAuditionWasHeld = true;
					dev.patLiveAuditionTick = 0.0;
					dev.patCursorPass = 0;
					dev.patCursorPassStartTick = 0.0;
					dev.patCursorNoteOrdinal = 0;
				}
				const double blockTicks = static_cast<double>(frames) / nominalFramesPerTick;
				const double t0 = dev.patLiveAuditionTick;
				const double t1 = t0 + blockTicks;
				evaluateTickWindow(t0, t1, 1000000.0, blockStartFrame, nominalFramesPerTick, currentBar);
				dev.patLiveAuditionTick = t1;
			}
			else if (dev.patLiveAuditionWasHeld)
			{
				dev.patLiveAuditionWasHeld = false;
				// Immediately release any notes still sounding from live keyboard audition
				const int64_t blockEnd = blockStartFrame + static_cast<int64_t>(frames);
				for (auto& s : dev.scheduled)
				{
					if (!s.active) { continue; }
					if (s.event.type == MidiFxEvent::Type::NoteOn && s.dueFrame >= blockEnd)
					{
						const uint64_t cancelledTag = s.event.tag;
						s.active = false;
						for (auto& s2 : dev.scheduled)
						{
							if (s2.active && s2.event.tag == cancelledTag) { s2.active = false; }
						}
					}
					else if (s.event.type == MidiFxEvent::Type::NoteOff)
					{
						MidiFxEvent offEv = s.event;
						offEv.frameOffset = std::clamp<f_cnt_t>(lastReleaseOffset, 0, frames - 1);
						pushOutEvent(outBuf, outCount, outCap, offEv);
						s.active = false;
					}
				}
				dev.patLastOpenTagCount = 0;
			}
		}
	}

	dev.drainDueEvents(blockStartFrame, frames, outBuf, outCount, outCap);
}

// ============================================================================
// Offline deterministic Bake-to-MIDI
// ============================================================================

std::vector<Note> MidiFxChain::bakeNotes(const NoteVector& sourceNotes, const MidiFxBakeOptions& opts) const
{
	std::vector<Note> result;
	const bool hasPatternGen = hasEnabledPatternGenerator();
	if (sourceNotes.empty() && !hasPatternGen) { return result; }

	if (!hasEnabledDevices())
	{
		result.reserve(sourceNotes.size());
		for (const Note* n : sourceNotes)
		{
			if (n) { result.push_back(*n); }
		}
		return result;
	}

	const double safeBpm = std::clamp(opts.bpm, 10.0, 999.0);
	const double safeRate = std::max(8000.0, opts.sampleRate);
	const double ticksPerBeat = static_cast<double>(DefaultTicksPerBar) / 4.0;
	const double framesPerTick = (safeRate * 60.0 / safeBpm) / ticksPerBeat;
	const f_cnt_t framesPerTickInt = std::max<f_cnt_t>(1, static_cast<f_cnt_t>(std::llround(framesPerTick)));
	const double framesPerBar = framesPerTick * static_cast<double>(DefaultTicksPerBar);

	MidiFxChain offline;
	for (const auto& cfg : m_devices)
	{
		offline.addDevice(cfg);
	}
	{
		std::lock_guard<std::mutex> srcLock(m_rtMutex);
		std::lock_guard<std::mutex> dstLock(offline.m_rtMutex);
		const size_t nCopy = std::min(m_rtDeviceCount, offline.m_rtDeviceCount);
		for (size_t i = 0; i < nCopy; ++i)
		{
			if (m_rtDevices[i].compiledPattern.valid)
			{
				offline.m_rtDevices[i].compiledPattern = m_rtDevices[i].compiledPattern;
			}
		}
	}
	offline.reset();

	struct InputNoteSpan
	{
		int64_t startFrame;
		f_cnt_t lengthFrames;
		int key;
		int volume;
		int panning;
		bool isStep;
	};

	std::vector<InputNoteSpan> inputs;
	inputs.reserve(sourceNotes.size());
	tick_t maxSourceEndTick = opts.clipLengthTicks > 0 ? opts.clipLengthTicks : DefaultTicksPerBar;

	for (const Note* n : sourceNotes)
	{
		if (!n) { continue; }
		if (n->isSlide())
		{
			result.push_back(*n);
			continue;
		}
		const tick_t posTicks = std::max<tick_t>(0, n->pos().getTicks());
		const bool isStep = (n->type() == Note::Type::Step);
		const tick_t lenTicks = isStep
			? std::max<tick_t>(1, DefaultTicksPerBar / 16)
			: std::max<tick_t>(1, n->length().getTicks());

		maxSourceEndTick = std::max(maxSourceEndTick, posTicks + lenTicks);

		InputNoteSpan span;
		span.startFrame = static_cast<int64_t>(std::llround(static_cast<double>(posTicks) * framesPerTick));
		span.lengthFrames = std::max<f_cnt_t>(1, static_cast<f_cnt_t>(std::llround(static_cast<double>(lenTicks) * framesPerTick)));
		span.key = n->key();
		span.volume = n->getVolume();
		span.panning = n->getPanning();
		span.isStep = isStep;
		inputs.push_back(span);
	}

	std::sort(inputs.begin(), inputs.end(),
		[](const InputNoteSpan& a, const InputNoteSpan& b) { return a.startFrame < b.startFrame; });

	const tick_t totalTicks = maxSourceEndTick + std::max<tick_t>(0, opts.maxTailTicks);
	// Add 1 small trailing drain block so NoteOffs falling right on totalTicks close cleanly
	const int64_t totalFrames = std::max<int64_t>(
		256, static_cast<int64_t>(std::llround(static_cast<double>(totalTicks) * framesPerTick)) + 256);

	struct OpenNote
	{
		int64_t startFrame;
		int key;
		int volume;
		int panning;
	};
	std::unordered_map<uint64_t, OpenNote> openByTag;

	constexpr f_cnt_t kBlockFrames = 256;
	std::array<MidiFxEvent, kMaxEventsPerBlock> blockOut{};
	size_t nextInput = 0;
	tick_t nextClipTick = 0;

	for (int64_t frame = 0; frame < totalFrames; frame += kBlockFrames)
	{
		const f_cnt_t blockLen = static_cast<f_cnt_t>(std::min<int64_t>(kBlockFrames, totalFrames - frame));
		const int64_t blockEnd = frame + blockLen;

		while (nextInput < inputs.size() && inputs[nextInput].startFrame < blockEnd)
		{
			const InputNoteSpan& sp = inputs[nextInput++];
			const f_cnt_t rel = static_cast<f_cnt_t>(std::clamp<int64_t>(sp.startFrame - frame, 0, blockLen - 1));
			offline.pushSequencedNote(sp.key, sp.volume, sp.panning, rel, sp.lengthFrames, sp.isStep);
		}

		if (hasPatternGen)
		{
			while (nextClipTick < maxSourceEndTick)
			{
				const int64_t tickFrame = static_cast<int64_t>(std::llround(static_cast<double>(nextClipTick) * framesPerTick));
				if (tickFrame >= blockEnd) { break; }
				const f_cnt_t rel = static_cast<f_cnt_t>(std::clamp<int64_t>(tickFrame - frame, 0, blockLen - 1));
				offline.pushClipTickSpan(nextClipTick, maxSourceEndTick, rel, framesPerTickInt, 1u);
				++nextClipTick;
			}
		}

		const int curBar = framesPerBar > 0.0
			? static_cast<int>(std::floor((static_cast<double>(frame) + 0.5) / framesPerBar))
			: 0;
		const size_t emitted = offline.processBlock(blockLen, safeBpm, safeRate, blockOut.data(), blockOut.size(), curBar);
		for (size_t i = 0; i < emitted; ++i)
		{
			const MidiFxEvent& ev = blockOut[i];
			const int64_t absFrame = frame + static_cast<int64_t>(ev.frameOffset);
			if (ev.type == MidiFxEvent::Type::NoteOn)
			{
				openByTag[ev.tag] = OpenNote{absFrame, ev.key, ev.volume, ev.panning};
			}
			else
			{
				auto it = openByTag.find(ev.tag);
				if (it != openByTag.end())
				{
					const tick_t posTick = std::max<tick_t>(
						0, static_cast<tick_t>(std::llround(static_cast<double>(it->second.startFrame) / framesPerTick)));
					const tick_t endTick = static_cast<tick_t>(std::llround(static_cast<double>(absFrame) / framesPerTick));
					const tick_t lenTick = std::max<tick_t>(1, endTick - posTick);
					result.emplace_back(
						TimePos(lenTick), TimePos(posTick),
						it->second.key,
						static_cast<volume_t>(it->second.volume),
						static_cast<panning_t>(it->second.panning));
					openByTag.erase(it);
				}
			}
		}
	}

	const int64_t nominalEndFrames = static_cast<int64_t>(std::llround(static_cast<double>(totalTicks) * framesPerTick));
	for (const auto& [tag, open] : openByTag)
	{
		(void)tag;
		const tick_t posTick = std::max<tick_t>(
			0, static_cast<tick_t>(std::llround(static_cast<double>(open.startFrame) / framesPerTick)));
		const tick_t endTick = static_cast<tick_t>(std::llround(static_cast<double>(nominalEndFrames) / framesPerTick));
		const tick_t lenTick = std::max<tick_t>(1, endTick - posTick);
		result.emplace_back(
			TimePos(lenTick), TimePos(posTick),
			open.key,
			static_cast<volume_t>(open.volume),
			static_cast<panning_t>(open.panning));
	}

	std::sort(result.begin(), result.end(), [](const Note& a, const Note& b) {
		if (a.pos() != b.pos()) { return a.pos() < b.pos(); }
		return a.key() < b.key();
	});

	return result;
}

std::vector<Note> MidiFxChain::bakeClip(const MidiClip& clip, double bpm, double sampleRate) const
{
	MidiFxBakeOptions opts;
	opts.bpm = bpm;
	opts.sampleRate = sampleRate;
	const bool isPatternClip = (clip.getTrack() != nullptr
		&& clip.getTrack()->trackContainer() == Engine::patternStore());
	const bool isPatternBeatOrCode = isPatternClip
		&& (clip.type() == MidiClip::Type::BeatClip || clip.isCodeMode());
	const tick_t rawTicks = isPatternBeatOrCode
		? clip.stepLoopTicks()
		: clip.length().getTicks();
	opts.clipLengthTicks = clip.isCodeMode()
		? std::max<tick_t>(1, rawTicks)
		: std::max<tick_t>(DefaultTicksPerBar, rawTicks);

	bool needsDelayTail = false;
	for (const auto& d : m_devices)
	{
		if (d.enabled && (d.type == MidiFxType::NoteEcho || d.type == MidiFxType::Stutter
			|| (d.type == MidiFxType::ChordStrum && d.strumMs > 0.0f)))
		{
			needsDelayTail = true;
			break;
		}
	}

	if (clip.isCodeMode())
	{
		MidiFxChain combined;
		MidiFxDeviceConfig codeDev = sanitizeConfig(clip.codeConfig());
		codeDev.type = MidiFxType::Pattern;
		codeDev.enabled = true;
		codeDev.condMode = 0;
		codeDev.patternInputMode = 1; // FixedRoot

		bool insertedCodeDev = false;
		for (const auto& d : m_devices)
		{
			if (!insertedCodeDev && !(codeDev.patternScale == 0 && d.enabled && d.type == MidiFxType::ScaleLock))
			{
				combined.addDevice(codeDev);
				insertedCodeDev = true;
			}
			combined.addDevice(d);
		}
		if (!insertedCodeDev)
		{
			combined.addDevice(codeDev);
		}

		opts.maxTailTicks = needsDelayTail ? (DefaultTicksPerBar * 2) : 0;
		NoteVector emptyNotes;
		return combined.bakeNotes(emptyNotes, opts);
	}

	opts.maxTailTicks = (clip.notes().empty() && hasEnabledPatternGenerator() && !needsDelayTail)
		? 0
		: (DefaultTicksPerBar * 2);
	return bakeNotes(clip.notes(), opts);
}

// ============================================================================
// XML persistence (<midifxchain>)
// ============================================================================

void MidiFxChain::saveSettings(QDomDocument& doc, QDomElement& parent) const
{
	if (m_devices.empty()) { return; }

	QDomElement chainEl = doc.createElement(QStringLiteral("midifxchain"));
	for (const auto& cfg : m_devices)
	{
		QDomElement devEl = doc.createElement(QStringLiteral("midifx"));
		devEl.setAttribute(QStringLiteral("type"), typeKey(cfg.type));
		devEl.setAttribute(QStringLiteral("enabled"), cfg.enabled ? 1 : 0);
		if (cfg.condMode != 0)
		{
			devEl.setAttribute(QStringLiteral("cond_mode"), cfg.condMode);
			devEl.setAttribute(QStringLiteral("cond_interval"), cfg.condInterval);
			devEl.setAttribute(QStringLiteral("cond_offset"), cfg.condOffset);
		}

		switch (cfg.type)
		{
			case MidiFxType::ScaleLock:
				devEl.setAttribute(QStringLiteral("root"), cfg.scaleRoot);
				devEl.setAttribute(QStringLiteral("scale"), cfg.scaleType);
				devEl.setAttribute(QStringLiteral("mode"), cfg.scaleMode);
				break;
			case MidiFxType::ChordStrum:
				devEl.setAttribute(QStringLiteral("chord"), cfg.chordType);
				devEl.setAttribute(QStringLiteral("inversion"), cfg.chordInversion);
				devEl.setAttribute(QStringLiteral("octaves"), cfg.chordOctaves);
				devEl.setAttribute(QStringLiteral("strum_ms"), static_cast<double>(cfg.strumMs));
				devEl.setAttribute(QStringLiteral("strum_dir"), cfg.strumDirection);
				devEl.setAttribute(QStringLiteral("vel_ramp"), static_cast<double>(cfg.velocityRamp));
				break;
			case MidiFxType::Arpeggiator:
				devEl.setAttribute(QStringLiteral("rate"), cfg.arpRate);
				devEl.setAttribute(QStringLiteral("dir"), cfg.arpDirection);
				devEl.setAttribute(QStringLiteral("octaves"), cfg.arpOctaves);
				devEl.setAttribute(QStringLiteral("gate"), static_cast<double>(cfg.arpGate));
				devEl.setAttribute(QStringLiteral("swing"), static_cast<double>(cfg.arpSwing));
				devEl.setAttribute(QStringLiteral("ratchet"), cfg.arpRatchet);
				devEl.setAttribute(QStringLiteral("accent"), static_cast<double>(cfg.arpAccent));
				break;
			case MidiFxType::ProbabilityHumanize:
				devEl.setAttribute(QStringLiteral("chance"), static_cast<double>(cfg.probChance));
				devEl.setAttribute(QStringLiteral("vel_jitter"), static_cast<double>(cfg.humanizeVelPct));
				devEl.setAttribute(QStringLiteral("timing_ms"), static_cast<double>(cfg.humanizeTimingMs));
				devEl.setAttribute(QStringLiteral("pitch_range"), cfg.pitchRandRange);
				devEl.setAttribute(QStringLiteral("pitch_chance"), static_cast<double>(cfg.pitchRandChance));
				devEl.setAttribute(QStringLiteral("seed"), static_cast<qulonglong>(cfg.randomSeed));
				break;
			case MidiFxType::NoteEcho:
				devEl.setAttribute(QStringLiteral("division"), cfg.echoDivision);
				devEl.setAttribute(QStringLiteral("repeats"), cfg.echoRepeats);
				devEl.setAttribute(QStringLiteral("decay"), static_cast<double>(cfg.echoDecayPct));
				devEl.setAttribute(QStringLiteral("pitch_shift"), cfg.echoPitchShift);
				devEl.setAttribute(QStringLiteral("diatonic"), cfg.echoDiatonic ? 1 : 0);
				devEl.setAttribute(QStringLiteral("pan_spread"), cfg.echoPanSpread);
				break;
			case MidiFxType::Stutter:
				devEl.setAttribute(QStringLiteral("division"), cfg.stutterDivision);
				devEl.setAttribute(QStringLiteral("count"), cfg.stutterCount);
				devEl.setAttribute(QStringLiteral("gate"), static_cast<double>(cfg.stutterGate));
				devEl.setAttribute(QStringLiteral("pitch_step"), cfg.stutterPitchStep);
				devEl.setAttribute(QStringLiteral("diatonic"), cfg.stutterDiatonic ? 1 : 0);
				devEl.setAttribute(QStringLiteral("pan_spread"), cfg.stutterPanSpread);
				devEl.setAttribute(QStringLiteral("vel_ramp"), static_cast<double>(cfg.stutterVelRamp));
				break;
			case MidiFxType::Follow:
				devEl.setAttribute(QStringLiteral("source"), cfg.followTrackName);
				devEl.setAttribute(QStringLiteral("mode"), cfg.followMode);
				devEl.setAttribute(QStringLiteral("transpose"), cfg.followTranspose);
				break;
			case MidiFxType::Pattern:
				devEl.setAttribute(QStringLiteral("notes"), cfg.patternNotes);
				devEl.setAttribute(QStringLiteral("dur"), cfg.patternDur);
				devEl.setAttribute(QStringLiteral("oct"), cfg.patternOct);
				devEl.setAttribute(QStringLiteral("vel"), cfg.patternVel);
				devEl.setAttribute(QStringLiteral("rate"), cfg.patternRate);
				devEl.setAttribute(QStringLiteral("root"), cfg.patternRoot);
				devEl.setAttribute(QStringLiteral("scale"), cfg.patternScale);
				devEl.setAttribute(QStringLiteral("base_oct"), cfg.patternBaseOctave);
				devEl.setAttribute(QStringLiteral("gate"), static_cast<double>(cfg.patternGate));
				devEl.setAttribute(QStringLiteral("swing"), static_cast<double>(cfg.patternSwing));
				devEl.setAttribute(QStringLiteral("input_mode"), cfg.patternInputMode);
				break;
			default:
				break;
		}
		chainEl.appendChild(devEl);
	}
	parent.appendChild(chainEl);
}

void MidiFxChain::loadSettings(const QDomElement& element)
{
	m_devices.clear();

	QDomNode node = element.firstChild();
	while (!node.isNull() && m_devices.size() < kMaxDevices)
	{
		if (node.isElement() && node.nodeName() == QLatin1String("midifx"))
		{
			const QDomElement devEl = node.toElement();
			MidiFxDeviceConfig cfg;
			cfg.type = typeFromKey(devEl.attribute(QStringLiteral("type"), QStringLiteral("scale_lock")));
			cfg.enabled = devEl.attribute(QStringLiteral("enabled"), QStringLiteral("1")).toInt() != 0;
			cfg.condMode = devEl.attribute(QStringLiteral("cond_mode"), QStringLiteral("0")).toInt();
			cfg.condInterval = devEl.attribute(QStringLiteral("cond_interval"), QStringLiteral("4")).toInt();
			cfg.condOffset = devEl.attribute(QStringLiteral("cond_offset"), QStringLiteral("4")).toInt();

			switch (cfg.type)
			{
				case MidiFxType::ScaleLock:
					cfg.scaleRoot = devEl.attribute(QStringLiteral("root"), QStringLiteral("0")).toInt();
					cfg.scaleType = devEl.attribute(QStringLiteral("scale"), QStringLiteral("1")).toInt();
					cfg.scaleMode = devEl.attribute(QStringLiteral("mode"), QStringLiteral("0")).toInt();
					break;
				case MidiFxType::ChordStrum:
					cfg.chordType = devEl.attribute(QStringLiteral("chord"), QStringLiteral("2")).toInt();
					cfg.chordInversion = devEl.attribute(QStringLiteral("inversion"), QStringLiteral("0")).toInt();
					cfg.chordOctaves = devEl.attribute(QStringLiteral("octaves"), QStringLiteral("1")).toInt();
					cfg.strumMs = devEl.attribute(QStringLiteral("strum_ms"), QStringLiteral("0")).toFloat();
					cfg.strumDirection = devEl.attribute(QStringLiteral("strum_dir"), QStringLiteral("0")).toInt();
					cfg.velocityRamp = devEl.attribute(QStringLiteral("vel_ramp"), QStringLiteral("0")).toFloat();
					break;
				case MidiFxType::Arpeggiator:
					cfg.arpRate = devEl.attribute(QStringLiteral("rate"), QStringLiteral("3")).toInt();
					cfg.arpDirection = devEl.attribute(QStringLiteral("dir"), QStringLiteral("0")).toInt();
					cfg.arpOctaves = devEl.attribute(QStringLiteral("octaves"), QStringLiteral("1")).toInt();
					cfg.arpGate = devEl.attribute(QStringLiteral("gate"), QStringLiteral("80")).toFloat();
					cfg.arpSwing = devEl.attribute(QStringLiteral("swing"), QStringLiteral("0")).toFloat();
					cfg.arpRatchet = devEl.attribute(QStringLiteral("ratchet"), QStringLiteral("1")).toInt();
					cfg.arpAccent = devEl.attribute(QStringLiteral("accent"), QStringLiteral("15")).toFloat();
					break;
				case MidiFxType::ProbabilityHumanize:
					cfg.probChance = devEl.attribute(QStringLiteral("chance"), QStringLiteral("100")).toFloat();
					cfg.humanizeVelPct = devEl.attribute(QStringLiteral("vel_jitter"), QStringLiteral("15")).toFloat();
					cfg.humanizeTimingMs = devEl.attribute(QStringLiteral("timing_ms"), QStringLiteral("0")).toFloat();
					cfg.pitchRandRange = devEl.attribute(QStringLiteral("pitch_range"), QStringLiteral("0")).toInt();
					cfg.pitchRandChance = devEl.attribute(QStringLiteral("pitch_chance"), QStringLiteral("25")).toFloat();
					cfg.randomSeed = devEl.attribute(QStringLiteral("seed"), QStringLiteral("1337")).toUInt();
					break;
				case MidiFxType::NoteEcho:
					cfg.echoDivision = devEl.attribute(QStringLiteral("division"), QStringLiteral("3")).toInt();
					cfg.echoRepeats = devEl.attribute(QStringLiteral("repeats"), QStringLiteral("3")).toInt();
					cfg.echoDecayPct = devEl.attribute(QStringLiteral("decay"), QStringLiteral("68")).toFloat();
					cfg.echoPitchShift = devEl.attribute(QStringLiteral("pitch_shift"), QStringLiteral("0")).toInt();
					cfg.echoDiatonic = devEl.attribute(QStringLiteral("diatonic"), QStringLiteral("0")).toInt() != 0;
					cfg.echoPanSpread = devEl.attribute(QStringLiteral("pan_spread"), QStringLiteral("50")).toInt();
					break;
				case MidiFxType::Stutter:
					cfg.stutterDivision = devEl.attribute(QStringLiteral("division"), QStringLiteral("2")).toInt();
					cfg.stutterCount = devEl.attribute(QStringLiteral("count"), QStringLiteral("4")).toInt();
					cfg.stutterGate = devEl.attribute(QStringLiteral("gate"), QStringLiteral("70")).toFloat();
					cfg.stutterPitchStep = devEl.attribute(QStringLiteral("pitch_step"), QStringLiteral("0")).toInt();
					cfg.stutterDiatonic = devEl.attribute(QStringLiteral("diatonic"), QStringLiteral("0")).toInt() != 0;
					cfg.stutterPanSpread = devEl.attribute(QStringLiteral("pan_spread"), QStringLiteral("70")).toInt();
					cfg.stutterVelRamp = devEl.attribute(QStringLiteral("vel_ramp"), QStringLiteral("-15")).toFloat();
					break;
				case MidiFxType::Follow:
					cfg.followTrackName = devEl.attribute(QStringLiteral("source"), QString());
					cfg.followTrackUid = findTrackUidByName(cfg.followTrackName);
					cfg.followMode = devEl.attribute(QStringLiteral("mode"), QStringLiteral("0")).toInt();
					cfg.followTranspose = devEl.attribute(QStringLiteral("transpose"), QStringLiteral("0")).toInt();
					break;
				case MidiFxType::Pattern:
					cfg.patternNotes = devEl.attribute(QStringLiteral("notes"), QStringLiteral("0 2 4 <7 5>"));
					cfg.patternDur = devEl.attribute(QStringLiteral("dur"), QStringLiteral("1"));
					cfg.patternOct = devEl.attribute(QStringLiteral("oct"), QStringLiteral("0"));
					cfg.patternVel = devEl.attribute(QStringLiteral("vel"), QStringLiteral("100"));
					cfg.patternRate = devEl.attribute(QStringLiteral("rate"), QStringLiteral("1")).toInt();
					cfg.patternRoot = devEl.attribute(QStringLiteral("root"), QStringLiteral("0")).toInt();
					cfg.patternScale = devEl.attribute(QStringLiteral("scale"), QStringLiteral("2")).toInt();
					cfg.patternBaseOctave = devEl.attribute(QStringLiteral("base_oct"), QStringLiteral("4")).toInt();
					cfg.patternGate = devEl.attribute(QStringLiteral("gate"), QStringLiteral("80")).toFloat();
					cfg.patternSwing = devEl.attribute(QStringLiteral("swing"), QStringLiteral("0")).toFloat();
					cfg.patternInputMode = devEl.attribute(QStringLiteral("input_mode"), QStringLiteral("0")).toInt();
					break;
				default:
					break;
			}

			cfg = sanitizeConfig(cfg);
			cfg.id = m_nextDeviceId++;
			m_devices.push_back(cfg);
		}
		node = node.nextSibling();
	}

	syncConfigToRt(true);
	emit chainChanged();
}

} // namespace lmms
