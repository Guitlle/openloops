/*
 * MidiFx.cpp - Stackable RT-safe MIDI FX chain core, live pitch bus, deterministic bake & XML persistence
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

#include "MidiFxInternal.h"

namespace lmms
{

using namespace midifx_detail;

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
			compilePatternForClip(m_devices[i], precompiled[i], nullptr, mnemPtr);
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
