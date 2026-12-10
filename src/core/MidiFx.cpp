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
	m_devices[index] = sanitized;
	syncConfigToRt(false);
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
	for (const auto& d : m_devices)
	{
		if (d.enabled)
		{
			anyEnabled = true;
			break;
		}
	}

	std::lock_guard<std::mutex> lock(m_rtMutex);

	std::array<DeviceRuntime, kMaxDevices> nextRt{};
	const size_t newCount = std::min(m_devices.size(), kMaxDevices);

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
					preserved = true;
					break;
				}
			}
		}
		if (!preserved)
		{
			nextRt[i].config = cfg;
			nextRt[i].resetState();
		}
	}

	m_rtDevices = nextRt;
	m_rtDeviceCount = newCount;

	if (resetRuntime)
	{
		m_stagedInputCount = 0;
		for (auto& s : m_inputNoteOffs) { s.active = false; }
		m_liveKeyTags.fill(0);
		m_rtFrameCursor = 0;
	}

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

	sortEventsInBlock(m_pingBuf.data(), inCount);

	// 4. Ping-pong through enabled devices, propagating diatonic ScaleContext
	MidiFxEvent* srcBuf = m_pingBuf.data();
	MidiFxEvent* dstBuf = m_pongBuf.data();
	size_t srcCount = inCount;
	ScaleContext scaleCtx;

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
			currentBar, scaleCtx);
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
	int currentBar, ScaleContext& scaleCtx)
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
// Offline deterministic Bake-to-MIDI
// ============================================================================

std::vector<Note> MidiFxChain::bakeNotes(const NoteVector& sourceNotes, const MidiFxBakeOptions& opts) const
{
	std::vector<Note> result;
	if (sourceNotes.empty()) { return result; }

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
	const double framesPerBar = framesPerTick * static_cast<double>(DefaultTicksPerBar);

	MidiFxChain offline;
	for (const auto& cfg : m_devices)
	{
		offline.addDevice(cfg);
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
	tick_t maxSourceEndTick = std::max<tick_t>(DefaultTicksPerBar, opts.clipLengthTicks);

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
	const int64_t totalFrames = std::max<int64_t>(
		256, static_cast<int64_t>(std::llround(static_cast<double>(totalTicks) * framesPerTick)));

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

	for (const auto& [tag, open] : openByTag)
	{
		(void)tag;
		const tick_t posTick = std::max<tick_t>(
			0, static_cast<tick_t>(std::llround(static_cast<double>(open.startFrame) / framesPerTick)));
		const tick_t endTick = static_cast<tick_t>(std::llround(static_cast<double>(totalFrames) / framesPerTick));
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
	opts.clipLengthTicks = std::max<tick_t>(DefaultTicksPerBar, clip.length().getTicks());
	opts.maxTailTicks = DefaultTicksPerBar * 2;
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
