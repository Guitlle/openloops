/*
 * LoopDeck.cpp - Lock-free RT-safe live looping engine for OpenLoops Studio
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

#include "LoopDeck.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QMetaObject>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <sndfile.h>

#include "AudioEngine.h"
#include "AudioRecorder.h"
#include "ConfigManager.h"
#include "Engine.h"
#include "InstrumentTrack.h"
#include "MidiClip.h"
#include "Mixer.h"
#include "Note.h"
#include "PatternStore.h"
#include "ProjectJournal.h"
#include "SampleClip.h"
#include "SampleTrack.h"
#include "Song.h"

namespace lmms
{

namespace
{

constexpr double kMinLoopBeats = 0.25;
constexpr double kMaxLoopBeats = 64.0;
constexpr double kEpsilonBeats = 1e-6;

InstrumentTrack* findInstrumentTrackByName(const QString& name)
{
	if (name.isEmpty()) { return nullptr; }
	auto search = [&](TrackContainer* tc) -> InstrumentTrack* {
		if (!tc) { return nullptr; }
		for (Track* t : tc->tracks())
		{
			if (t && t->type() == Track::Type::Instrument && t->name() == name)
			{
				return static_cast<InstrumentTrack*>(t);
			}
		}
		return nullptr;
	};
	if (auto* found = search(Engine::getSong())) { return found; }
	return search(Engine::patternStore());
}

SampleTrack* findOrCreateSampleTrack(const QString& name, int mixerCh)
{
	Song* song = Engine::getSong();
	if (!song) { return nullptr; }
	for (Track* t : song->tracks())
	{
		if (t && t->type() == Track::Type::Sample && t->name() == name)
		{
			return static_cast<SampleTrack*>(t);
		}
	}
	auto* track = dynamic_cast<SampleTrack*>(Track::create(Track::Type::Sample, song));
	if (track)
	{
		track->setName(name);
		if (auto* mixer = Engine::mixer(); mixer && mixerCh >= 0 && mixerCh < mixer->numChannels())
		{
			track->mixerChannelModel()->setValue(mixerCh);
		}
	}
	return track;
}

} // namespace

LoopDeckEngine::LoopDeckEngine(QObject* parent)
	: QObject(parent)
{
	const f_cnt_t initFrames = (Engine::audioEngine() && Engine::audioEngine()->framesPerPeriod() > 0)
		? Engine::audioEngine()->framesPerPeriod()
		: 256;
	m_rtMixScratch = std::make_unique<AudioBuffer>(initFrames, DEFAULT_CHANNELS);
}

LoopDeckEngine::~LoopDeckEngine()
{
	m_active.store(false, std::memory_order_release);
}

void LoopDeckEngine::setDeckOpen(bool open) noexcept
{
	m_deckOpen.store(open, std::memory_order_release);
	std::lock_guard<std::mutex> lock(m_mutex);
	refreshActiveFlagLocked();
}

void LoopDeckEngine::setQuantizeMode(LoopQuantizeMode mode)
{
	m_quantizeMode.store(static_cast<int>(mode), std::memory_order_relaxed);
	emit deckChanged();
}

void LoopDeckEngine::setClockMode(LoopClockMode mode)
{
	m_clockMode.store(static_cast<int>(mode), std::memory_order_relaxed);
	emit deckChanged();
}

void LoopDeckEngine::setRunning(bool running)
{
	m_running.store(running, std::memory_order_release);
	emit deckChanged();
}

int LoopDeckEngine::beatsPerBar() const noexcept
{
	if (Song* song = Engine::getSong())
	{
		const int num = song->getTimeSigModel().getNumerator();
		if (num >= 1 && num <= 16) { return num; }
	}
	return 4;
}

void LoopDeckEngine::refreshActiveFlagLocked() noexcept
{
	bool any = m_deckOpen.load(std::memory_order_relaxed) || !m_slots.empty();
	m_active.store(any, std::memory_order_release);
}

LoopDeckEngine::LoopSlot* LoopDeckEngine::findSlotLocked(uint32_t loopId)
{
	for (auto& s : m_slots)
	{
		if (s && s->cfg.id == loopId) { return s.get(); }
	}
	return nullptr;
}

const LoopDeckEngine::LoopSlot* LoopDeckEngine::findSlotLocked(uint32_t loopId) const
{
	for (const auto& s : m_slots)
	{
		if (s && s->cfg.id == loopId) { return s.get(); }
	}
	return nullptr;
}

uint32_t LoopDeckEngine::addLoop(
	LoopKind kind,
	const QString& name,
	double lengthBeats,
	int mixerChannel,
	InstrumentTrack* midiTarget)
{
	uint32_t id = 0;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		if (m_slots.size() >= kMaxLoops) { return 0; }

		auto slot = std::make_unique<LoopSlot>();
		id = m_nextLoopId++;
		slot->cfg.id = id;
		slot->cfg.kind = kind;
		slot->cfg.name = name.isEmpty()
			? (kind == LoopKind::Audio
				? QStringLiteral("Audio %1").arg(m_slots.size() + 1)
				: QStringLiteral("MIDI %1").arg(m_slots.size() + 1))
			: name;
		slot->cfg.lengthBeats = std::clamp(lengthBeats, kMinLoopBeats, kMaxLoopBeats);
		slot->cfg.stepsPerCycle = std::clamp(static_cast<int>(std::lround(slot->cfg.lengthBeats * 4.0)), 2, 64);
		slot->cfg.mixerChannel = std::max(0, mixerChannel);
		if (midiTarget)
		{
			slot->cfg.instrumentTrack = midiTarget;
			slot->cfg.instrumentTrackName = midiTarget->name();
		}
		else if (kind == LoopKind::Midi && Engine::getSong())
		{
			for (Track* t : Engine::getSong()->tracks())
			{
				if (t && t->type() == Track::Type::Instrument)
				{
					slot->cfg.instrumentTrack = static_cast<InstrumentTrack*>(t);
					slot->cfg.instrumentTrackName = t->name();
					break;
				}
			}
		}
		slot->telLengthBeats.store(slot->cfg.lengthBeats, std::memory_order_relaxed);
		m_slots.push_back(std::move(slot));
		refreshActiveFlagLocked();
	}
	emit deckChanged();
	return id;
}

bool LoopDeckEngine::removeLoop(uint32_t loopId)
{
	bool removed = false;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		for (auto it = m_slots.begin(); it != m_slots.end(); ++it)
		{
			if ((*it)->cfg.id == loopId)
			{
				silencePlayingMidiNotesRT(**it);
				closeOpenPrintSegmentLocked(**it, m_masterBeat.load(std::memory_order_relaxed));
				m_slots.erase(it);
				removed = true;
				break;
			}
		}
		refreshActiveFlagLocked();
	}
	if (removed) { emit deckChanged(); }
	return removed;
}

void LoopDeckEngine::clearAll()
{
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		for (auto& s : m_slots)
		{
			if (s) { silencePlayingMidiNotesRT(*s); }
		}
		m_slots.clear();
		m_printSegments.clear();
		m_printingToSong.store(false, std::memory_order_relaxed);
		m_masterBeat.store(0.0, std::memory_order_relaxed);
		refreshActiveFlagLocked();
	}
	{
		std::lock_guard<std::mutex> cLock(m_commitMutex);
		m_pendingAudioCommits.clear();
		m_pendingMidiCommits.clear();
		m_hasPendingMainEvents.store(false, std::memory_order_release);
	}
	emit deckChanged();
}

size_t LoopDeckEngine::loopCount() const
{
	std::lock_guard<std::mutex> lock(m_mutex);
	return m_slots.size();
}

std::vector<uint32_t> LoopDeckEngine::loopIds() const
{
	std::lock_guard<std::mutex> lock(m_mutex);
	std::vector<uint32_t> ids;
	ids.reserve(m_slots.size());
	for (const auto& s : m_slots)
	{
		if (s) { ids.push_back(s->cfg.id); }
	}
	return ids;
}

bool LoopDeckEngine::getLoopConfig(uint32_t loopId, LoopSlotConfig& outCfg) const
{
	std::lock_guard<std::mutex> lock(m_mutex);
	const LoopSlot* s = findSlotLocked(loopId);
	if (!s) { return false; }
	outCfg = s->cfg;
	return true;
}

bool LoopDeckEngine::updateLoopConfig(uint32_t loopId, const LoopSlotConfig& cfg)
{
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		LoopSlot* s = findSlotLocked(loopId);
		if (!s) { return false; }
		s->cfg.name = cfg.name;
		s->cfg.mixerChannel = std::max(0, cfg.mixerChannel);
		s->cfg.instrumentTrack = cfg.instrumentTrack;
		s->cfg.instrumentTrackName = cfg.instrumentTrack ? cfg.instrumentTrack->name() : cfg.instrumentTrackName;
		s->cfg.lengthBeats = std::clamp(cfg.lengthBeats, kMinLoopBeats, kMaxLoopBeats);
		s->cfg.stepsPerCycle = std::clamp(cfg.stepsPerCycle, 2, 64);
		s->cfg.gain = std::clamp(cfg.gain, 0.0f, 2.0f);
		s->cfg.reversed = cfg.reversed;
		s->cfg.speedRatio = std::clamp(cfg.speedRatio, 0.25f, 4.0f);
		s->cfg.gateEnabled = cfg.gateEnabled;
		s->cfg.gateSteps = std::clamp(cfg.gateSteps, 2, 16);
		s->cfg.gatePulses = std::clamp(cfg.gatePulses, 1, s->cfg.gateSteps);
		s->cfg.gateRotation = std::clamp(cfg.gateRotation, 0, s->cfg.gateSteps - 1);
		s->cfg.gateDepth = std::clamp(cfg.gateDepth, 0.0f, 1.0f);
		s->telLengthBeats.store(s->cfg.lengthBeats, std::memory_order_relaxed);
	}
	emit deckChanged();
	return true;
}

bool LoopDeckEngine::getAudioLayers(uint32_t loopId, std::vector<AudioLoopLayer>& outLayers) const
{
	std::lock_guard<std::mutex> lock(m_mutex);
	const LoopSlot* s = findSlotLocked(loopId);
	if (!s) { return false; }
	outLayers = s->audioLayers;
	return true;
}

bool LoopDeckEngine::getMidiLayers(uint32_t loopId, std::vector<MidiLoopLayer>& outLayers) const
{
	std::lock_guard<std::mutex> lock(m_mutex);
	const LoopSlot* s = findSlotLocked(loopId);
	if (!s) { return false; }
	outLayers = s->midiLayers;
	return true;
}

LoopSlotTelemetry LoopDeckEngine::telemetry(uint32_t loopId) const noexcept
{
	LoopSlotTelemetry t;
	std::unique_lock<std::mutex> lock(m_mutex, std::try_to_lock);
	if (!lock.owns_lock()) { return t; }
	const LoopSlot* s = findSlotLocked(loopId);
	if (!s) { return t; }
	t.phase = s->telPhase.load(std::memory_order_relaxed);
	t.state = static_cast<LoopTransportState>(s->telState.load(std::memory_order_relaxed));
	t.pending = static_cast<LoopPendingAction>(s->telPending.load(std::memory_order_relaxed));
	t.beatsUntilPending = s->telBeatsUntilPending.load(std::memory_order_relaxed);
	t.peakLevel = s->telPeak.load(std::memory_order_relaxed);
	t.layerCount = s->telLayerCount.load(std::memory_order_relaxed);
	t.lengthBeats = s->telLengthBeats.load(std::memory_order_relaxed);
	return t;
}

double LoopDeckEngine::nextQuantizeBoundaryLocked(const LoopSlot& slot, double nowBeat) const noexcept
{
	const auto qMode = static_cast<LoopQuantizeMode>(m_quantizeMode.load(std::memory_order_relaxed));
	if (qMode == LoopQuantizeMode::Free)
	{
		return nowBeat;
	}
	double quantum = 1.0;
	if (qMode == LoopQuantizeMode::Beat)
	{
		quantum = 1.0;
	}
	else if (qMode == LoopQuantizeMode::Bar)
	{
		quantum = static_cast<double>(beatsPerBar());
	}
	else // Cycle
	{
		quantum = std::max(kMinLoopBeats, slot.cfg.lengthBeats);
	}
	const double qIdx = std::floor(nowBeat / quantum + 1e-9);
	const double rem = nowBeat - qIdx * quantum;
	if (rem <= 0.02)
	{
		return nowBeat; // Already right on the boundary -> fire immediately
	}
	return (qIdx + 1.0) * quantum;
}

bool LoopDeckEngine::triggerPrimaryAction(uint32_t loopId)
{
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		LoopSlot* s = findSlotLocked(loopId);
		if (!s) { return false; }

		const double nowBeat = m_masterBeat.load(std::memory_order_relaxed);
		const sample_rate_t sr = m_lastSampleRate.load(std::memory_order_relaxed);
		const double bpm = m_lastBpm.load(std::memory_order_relaxed);
		const bool isFirstFreeLoop = (clockMode() == LoopClockMode::FreeFirstLoopSetsBpm)
			&& std::none_of(m_slots.begin(), m_slots.end(), [](const auto& other) {
				return other && (!other->audioLayers.empty() || !other->midiLayers.empty());
			});

		auto ensureRecBuffer = [&]() {
			if (s->cfg.kind == LoopKind::Audio && s->recAudioBuf.empty())
			{
				const size_t maxFrames = static_cast<size_t>(std::ceil(kMaxRecordSeconds * static_cast<double>(sr)));
				s->recAudioBuf.resize(maxFrames);
			}
			s->recActiveNotes.reserve(32);
			s->recFinishedNotes.reserve(256);
		};

		switch (s->state)
		{
			case LoopTransportState::Empty:
			{
				ensureRecBuffer();
				if (isFirstFreeLoop || quantizeMode() == LoopQuantizeMode::Free)
				{
					s->pending = LoopPendingAction::Record;
					s->pendingTriggerBeat = nowBeat;
					applyPendingActionRT(*s, nowBeat, bpm, sr);
				}
				else
				{
					s->state = LoopTransportState::ArmedRecord;
					s->pending = LoopPendingAction::Record;
					s->pendingTriggerBeat = nextQuantizeBoundaryLocked(*s, nowBeat);
				}
				break;
			}
			case LoopTransportState::ArmedRecord:
			{
				// Cancel armed recording
				s->state = LoopTransportState::Empty;
				s->pending = LoopPendingAction::None;
				s->pendingTriggerBeat = -1.0;
				break;
			}
			case LoopTransportState::Recording:
			{
				if (isFirstFreeLoop || quantizeMode() == LoopQuantizeMode::Free)
				{
					s->pending = LoopPendingAction::FinishRecord;
					s->pendingTriggerBeat = nowBeat;
					applyPendingActionRT(*s, nowBeat, bpm, sr);
				}
				else
				{
					s->pending = LoopPendingAction::FinishRecord;
					s->pendingTriggerBeat = nextQuantizeBoundaryLocked(*s, nowBeat);
				}
				break;
			}
			case LoopTransportState::Playing:
			{
				ensureRecBuffer();
				if (quantizeMode() == LoopQuantizeMode::Free)
				{
					s->pending = LoopPendingAction::Overdub;
					s->pendingTriggerBeat = nowBeat;
					applyPendingActionRT(*s, nowBeat, bpm, sr);
				}
				else
				{
					s->pending = LoopPendingAction::Overdub;
					s->pendingTriggerBeat = nextQuantizeBoundaryLocked(*s, nowBeat);
				}
				break;
			}
			case LoopTransportState::Overdubbing:
			{
				if (quantizeMode() == LoopQuantizeMode::Free)
				{
					s->pending = LoopPendingAction::FinishOverdub;
					s->pendingTriggerBeat = nowBeat;
					applyPendingActionRT(*s, nowBeat, bpm, sr);
				}
				else
				{
					s->pending = LoopPendingAction::FinishOverdub;
					s->pendingTriggerBeat = nextQuantizeBoundaryLocked(*s, nowBeat);
				}
				break;
			}
			case LoopTransportState::Muted:
			{
				if (quantizeMode() == LoopQuantizeMode::Free)
				{
					s->pending = LoopPendingAction::Unmute;
					s->pendingTriggerBeat = nowBeat;
					applyPendingActionRT(*s, nowBeat, bpm, sr);
				}
				else
				{
					s->pending = LoopPendingAction::Unmute;
					s->pendingTriggerBeat = nextQuantizeBoundaryLocked(*s, nowBeat);
				}
				break;
			}
			case LoopTransportState::Stopped:
			{
				if (quantizeMode() == LoopQuantizeMode::Free)
				{
					s->pending = LoopPendingAction::Play;
					s->pendingTriggerBeat = nowBeat;
					applyPendingActionRT(*s, nowBeat, bpm, sr);
				}
				else
				{
					s->pending = LoopPendingAction::Play;
					s->pendingTriggerBeat = nextQuantizeBoundaryLocked(*s, nowBeat);
				}
				break;
			}
		}

		s->telState.store(static_cast<int>(s->state), std::memory_order_relaxed);
		s->telPending.store(static_cast<int>(s->pending), std::memory_order_relaxed);
		const float until = (s->pending != LoopPendingAction::None && s->pendingTriggerBeat >= nowBeat)
			? static_cast<float>(s->pendingTriggerBeat - nowBeat)
			: 0.0f;
		s->telBeatsUntilPending.store(until, std::memory_order_relaxed);
		refreshActiveFlagLocked();
	}
	processPendingMainThreadEvents();
	emit loopStateChanged(loopId);
	return true;
}

bool LoopDeckEngine::toggleMute(uint32_t loopId)
{
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		LoopSlot* s = findSlotLocked(loopId);
		if (!s || s->state == LoopTransportState::Empty) { return false; }

		const double nowBeat = m_masterBeat.load(std::memory_order_relaxed);
		const sample_rate_t sr = m_lastSampleRate.load(std::memory_order_relaxed);
		const double bpm = m_lastBpm.load(std::memory_order_relaxed);
		const LoopPendingAction act = (s->state == LoopTransportState::Muted)
			? LoopPendingAction::Unmute
			: LoopPendingAction::Mute;

		if (quantizeMode() == LoopQuantizeMode::Free)
		{
			s->pending = act;
			s->pendingTriggerBeat = nowBeat;
			applyPendingActionRT(*s, nowBeat, bpm, sr);
		}
		else
		{
			s->pending = act;
			s->pendingTriggerBeat = nextQuantizeBoundaryLocked(*s, nowBeat);
		}
		s->telState.store(static_cast<int>(s->state), std::memory_order_relaxed);
		s->telPending.store(static_cast<int>(s->pending), std::memory_order_relaxed);
	}
	emit loopStateChanged(loopId);
	return true;
}

bool LoopDeckEngine::stopLoop(uint32_t loopId)
{
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		LoopSlot* s = findSlotLocked(loopId);
		if (!s) { return false; }
		const double nowBeat = m_masterBeat.load(std::memory_order_relaxed);
		silencePlayingMidiNotesRT(*s);
		closeOpenPrintSegmentLocked(*s, nowBeat);
		const bool hasLayers = !s->audioLayers.empty() || !s->midiLayers.empty();
		s->state = hasLayers ? LoopTransportState::Stopped : LoopTransportState::Empty;
		s->pending = LoopPendingAction::None;
		s->pendingTriggerBeat = -1.0;
		s->phaseBeats = 0.0;
		s->prevPhaseBeats = 0.0;
		s->audioReadPos = 0.0;
		s->recAudioWritePos = 0;
		s->recActiveNotes.clear();
		s->recFinishedNotes.clear();
		s->telState.store(static_cast<int>(s->state), std::memory_order_relaxed);
		s->telPending.store(static_cast<int>(LoopPendingAction::None), std::memory_order_relaxed);
		s->telPhase.store(0.0f, std::memory_order_relaxed);
	}
	emit loopStateChanged(loopId);
	return true;
}

bool LoopDeckEngine::clearLoop(uint32_t loopId)
{
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		LoopSlot* s = findSlotLocked(loopId);
		if (!s) { return false; }
		const double nowBeat = m_masterBeat.load(std::memory_order_relaxed);
		silencePlayingMidiNotesRT(*s);
		closeOpenPrintSegmentLocked(*s, nowBeat);
		s->audioLayers.clear();
		s->midiLayers.clear();
		s->state = LoopTransportState::Empty;
		s->pending = LoopPendingAction::None;
		s->pendingTriggerBeat = -1.0;
		s->phaseBeats = 0.0;
		s->prevPhaseBeats = 0.0;
		s->audioReadPos = 0.0;
		s->recAudioWritePos = 0;
		s->recActiveNotes.clear();
		s->recFinishedNotes.clear();
		s->telState.store(static_cast<int>(LoopTransportState::Empty), std::memory_order_relaxed);
		s->telPending.store(static_cast<int>(LoopPendingAction::None), std::memory_order_relaxed);
		s->telLayerCount.store(0, std::memory_order_relaxed);
		s->telPhase.store(0.0f, std::memory_order_relaxed);
	}
	emit deckChanged();
	return true;
}

bool LoopDeckEngine::undoLastLayer(uint32_t loopId)
{
	bool changed = false;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		LoopSlot* s = findSlotLocked(loopId);
		if (!s) { return false; }
		if (s->cfg.kind == LoopKind::Audio && !s->audioLayers.empty())
		{
			s->audioLayers.pop_back();
			changed = true;
		}
		else if (s->cfg.kind == LoopKind::Midi && !s->midiLayers.empty())
		{
			s->midiLayers.pop_back();
			changed = true;
		}
		const size_t cnt = (s->cfg.kind == LoopKind::Audio) ? s->audioLayers.size() : s->midiLayers.size();
		s->telLayerCount.store(static_cast<int>(cnt), std::memory_order_relaxed);
		if (cnt == 0)
		{
			silencePlayingMidiNotesRT(*s);
			s->state = LoopTransportState::Empty;
			s->phaseBeats = 0.0;
			s->audioReadPos = 0.0;
			s->telState.store(static_cast<int>(LoopTransportState::Empty), std::memory_order_relaxed);
		}
	}
	if (changed) { emit deckChanged(); }
	return changed;
}

bool LoopDeckEngine::setLayerMuted(uint32_t loopId, uint32_t layerId, bool muted)
{
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		LoopSlot* s = findSlotLocked(loopId);
		if (!s) { return false; }
		bool found = false;
		for (auto& l : s->audioLayers)
		{
			if (l.id == layerId) { l.muted = muted; found = true; break; }
		}
		for (auto& l : s->midiLayers)
		{
			if (l.id == layerId) { l.muted = muted; found = true; break; }
		}
		if (!found) { return false; }
	}
	emit deckChanged();
	return true;
}

bool LoopDeckEngine::setLayerGain(uint32_t loopId, uint32_t layerId, float gain)
{
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		LoopSlot* s = findSlotLocked(loopId);
		if (!s) { return false; }
		bool found = false;
		for (auto& l : s->audioLayers)
		{
			if (l.id == layerId)
			{
				l.gain = std::clamp(gain, 0.0f, 2.0f);
				found = true;
				break;
			}
		}
		if (!found) { return false; }
	}
	emit deckChanged();
	return true;
}

bool LoopDeckEngine::setLayerReversed(uint32_t loopId, uint32_t layerId, bool reversed)
{
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		LoopSlot* s = findSlotLocked(loopId);
		if (!s) { return false; }
		bool found = false;
		for (auto& l : s->audioLayers)
		{
			if (l.id == layerId) { l.reversed = reversed; found = true; break; }
		}
		if (!found) { return false; }
	}
	emit deckChanged();
	return true;
}

bool LoopDeckEngine::setLayerSpeed(uint32_t loopId, uint32_t layerId, float speedRatio)
{
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		LoopSlot* s = findSlotLocked(loopId);
		if (!s) { return false; }
		bool found = false;
		for (auto& l : s->audioLayers)
		{
			if (l.id == layerId)
			{
				l.speedRatio = std::clamp(speedRatio, 0.25f, 4.0f);
				found = true;
				break;
			}
		}
		if (!found) { return false; }
	}
	emit deckChanged();
	return true;
}

bool LoopDeckEngine::removeLayer(uint32_t loopId, uint32_t layerId)
{
	bool removed = false;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		LoopSlot* s = findSlotLocked(loopId);
		if (!s) { return false; }
		auto aIt = std::remove_if(s->audioLayers.begin(), s->audioLayers.end(),
			[layerId](const AudioLoopLayer& l) { return l.id == layerId; });
		if (aIt != s->audioLayers.end())
		{
			s->audioLayers.erase(aIt, s->audioLayers.end());
			removed = true;
		}
		auto mIt = std::remove_if(s->midiLayers.begin(), s->midiLayers.end(),
			[layerId](const MidiLoopLayer& l) { return l.id == layerId; });
		if (mIt != s->midiLayers.end())
		{
			s->midiLayers.erase(mIt, s->midiLayers.end());
			removed = true;
		}
		const size_t cnt = (s->cfg.kind == LoopKind::Audio) ? s->audioLayers.size() : s->midiLayers.size();
		s->telLayerCount.store(static_cast<int>(cnt), std::memory_order_relaxed);
		if (cnt == 0)
		{
			silencePlayingMidiNotesRT(*s);
			s->state = LoopTransportState::Empty;
			s->phaseBeats = 0.0;
			s->audioReadPos = 0.0;
			s->telState.store(static_cast<int>(LoopTransportState::Empty), std::memory_order_relaxed);
		}
	}
	if (removed) { emit deckChanged(); }
	return removed;
}

uint32_t LoopDeckEngine::addAudioLayerDirect(
	uint32_t loopId,
	std::vector<SampleFrame> samples,
	sample_rate_t sr,
	const QString& layerName,
	bool saveToDisk)
{
	if (samples.empty()) { return 0; }
	applySeamCrossfade(samples, kSeamCrossfadeFrames);
	auto overview = computeOverview(samples);

	uint32_t layerId = 0;
	QString wavPath;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		LoopSlot* s = findSlotLocked(loopId);
		if (!s || s->cfg.kind != LoopKind::Audio || s->audioLayers.size() >= kMaxLayersPerLoop)
		{
			return 0;
		}
		layerId = m_nextLayerId++;
	}

	if (saveToDisk)
	{
		wavPath = saveAudioLayerWav(loopId, layerId, samples, sr);
	}

	auto sharedBuf = std::make_shared<const std::vector<SampleFrame>>(std::move(samples));
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		LoopSlot* s = findSlotLocked(loopId);
		if (!s) { return 0; }

		AudioLoopLayer layer;
		layer.id = layerId;
		layer.name = layerName.isEmpty()
			? QStringLiteral("L%1").arg(s->audioLayers.size())
			: layerName;
		layer.wavPath = wavPath;
		layer.sampleRate = sr > 0 ? sr : 48000;
		layer.samples = std::move(sharedBuf);
		layer.overview = overview;
		s->audioLayers.push_back(std::move(layer));
		s->telLayerCount.store(static_cast<int>(s->audioLayers.size()), std::memory_order_relaxed);

		if (s->state == LoopTransportState::Empty || s->state == LoopTransportState::Stopped)
		{
			s->state = LoopTransportState::Playing;
			s->phaseBeats = 0.0;
			s->audioReadPos = 0.0;
			s->telState.store(static_cast<int>(LoopTransportState::Playing), std::memory_order_relaxed);
		}
		refreshActiveFlagLocked();
	}
	emit deckChanged();
	return layerId;
}

uint32_t LoopDeckEngine::addMidiLayerDirect(
	uint32_t loopId,
	std::vector<MidiLoopNote> notes,
	const QString& layerName)
{
	std::sort(notes.begin(), notes.end(), [](const MidiLoopNote& a, const MidiLoopNote& b) {
		return a.startBeat < b.startBeat;
	});

	uint32_t layerId = 0;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		LoopSlot* s = findSlotLocked(loopId);
		if (!s || s->cfg.kind != LoopKind::Midi || s->midiLayers.size() >= kMaxLayersPerLoop)
		{
			return 0;
		}
		layerId = m_nextLayerId++;
		MidiLoopLayer layer;
		layer.id = layerId;
		layer.name = layerName.isEmpty()
			? QStringLiteral("L%1").arg(s->midiLayers.size())
			: layerName;
		layer.notes = std::move(notes);
		s->midiLayers.push_back(std::move(layer));
		s->telLayerCount.store(static_cast<int>(s->midiLayers.size()), std::memory_order_relaxed);

		if (s->state == LoopTransportState::Empty || s->state == LoopTransportState::Stopped)
		{
			s->state = LoopTransportState::Playing;
			s->phaseBeats = 0.0;
			s->prevPhaseBeats = 0.0;
			s->telState.store(static_cast<int>(LoopTransportState::Playing), std::memory_order_relaxed);
		}
		refreshActiveFlagLocked();
	}
	emit deckChanged();
	return layerId;
}

bool LoopDeckEngine::commitRetrospective(uint32_t loopId, double bars)
{
	LoopSlotConfig cfg;
	if (!getLoopConfig(loopId, cfg)) { return false; }

	const double clampedBars = std::clamp(bars, 0.25, 16.0);
	const double targetBeats = clampedBars * static_cast<double>(beatsPerBar());
	const double bpm = Engine::getSong() ? static_cast<double>(Engine::getSong()->getTempo()) : m_lastBpm.load(std::memory_order_relaxed);

	if (cfg.kind == LoopKind::Audio)
	{
		AudioRecorder* rec = Engine::audioEngine() ? Engine::audioEngine()->audioRecorder() : nullptr;
		if (!rec) { return false; }

		sample_rate_t sr = Engine::audioEngine()->inputSampleRate();
		if (sr <= 0) { sr = m_lastSampleRate.load(std::memory_order_relaxed); }
		const double seconds = (targetBeats / std::max(20.0, bpm)) * 60.0;
		const f_cnt_t reqFrames = std::max<f_cnt_t>(256, static_cast<f_cnt_t>(std::llround(seconds * static_cast<double>(sr))));

		std::vector<SampleFrame> frames;
		if (!rec->copyRetrospectiveFrames(frames, reqFrames, &sr) || frames.empty())
		{
			emit statusMessage(tr("Retrospective audio buffer is empty"));
			return false;
		}

		// Update loop length to match committed bar count if loop was empty
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			if (LoopSlot* s = findSlotLocked(loopId); s && s->audioLayers.empty())
			{
				s->cfg.lengthBeats = targetBeats;
				s->cfg.stepsPerCycle = std::clamp(static_cast<int>(std::lround(targetBeats * 4.0)), 2, 64);
				s->telLengthBeats.store(targetBeats, std::memory_order_relaxed);
			}
		}

		const uint32_t lid = addAudioLayerDirect(
			loopId, std::move(frames), sr, QStringLiteral("Retro -%1b").arg(clampedBars, 0, 'g', 3), true);
		if (lid != 0)
		{
			emit statusMessage(tr("Committed last %1 bar(s) of audio to %2").arg(clampedBars).arg(cfg.name));
			return true;
		}
		return false;
	}
	else
	{
		// MIDI retrospective commit from m_retroMidiRing
		const double nowBeat = m_masterBeat.load(std::memory_order_relaxed);
		const double windowStart = nowBeat - targetBeats;
		const uint64_t w = m_retroMidiWrite.load(std::memory_order_acquire);
		const uint64_t avail = std::min<uint64_t>(w, static_cast<uint64_t>(kRetroMidiCapacity));
		const uint64_t startIdx = w - avail;

		std::vector<ActiveMidiNote> openNotes;
		std::vector<MidiLoopNote> captured;
		for (uint64_t i = 0; i < avail; ++i)
		{
			const RetroMidiEvent& ev = m_retroMidiRing[static_cast<size_t>((startIdx + i) & kRetroMidiMask)];
			if (ev.beat < windowStart) { continue; }
			if (cfg.instrumentTrack && ev.track && ev.track != cfg.instrumentTrack.data()) { continue; }
			const double relBeat = std::clamp(ev.beat - windowStart, 0.0, targetBeats - 1e-4);
			if (ev.isNoteOn)
			{
				openNotes.push_back({ev.key, ev.velocity, relBeat});
			}
			else
			{
				for (auto it = openNotes.begin(); it != openNotes.end(); ++it)
				{
					if (it->key == ev.key)
					{
						MidiLoopNote n;
						n.key = it->key;
						n.velocity = it->velocity;
						n.startBeat = it->startBeat;
						n.lengthBeats = std::max(0.0625, relBeat - it->startBeat);
						captured.push_back(n);
						openNotes.erase(it);
						break;
					}
				}
			}
		}
		// Close any still-held notes at the loop end
		for (const auto& open : openNotes)
		{
			MidiLoopNote n;
			n.key = open.key;
			n.velocity = open.velocity;
			n.startBeat = open.startBeat;
			n.lengthBeats = std::max(0.0625, targetBeats - open.startBeat);
			captured.push_back(n);
		}

		if (captured.empty())
		{
			emit statusMessage(tr("No recent MIDI notes in the last %1 bar(s)").arg(clampedBars));
			return false;
		}

		{
			std::lock_guard<std::mutex> lock(m_mutex);
			if (LoopSlot* s = findSlotLocked(loopId); s && s->midiLayers.empty())
			{
				s->cfg.lengthBeats = targetBeats;
				s->cfg.stepsPerCycle = std::clamp(static_cast<int>(std::lround(targetBeats * 4.0)), 2, 64);
				s->telLengthBeats.store(targetBeats, std::memory_order_relaxed);
			}
		}

		const uint32_t lid = addMidiLayerDirect(
			loopId, std::move(captured), QStringLiteral("Retro -%1b").arg(clampedBars, 0, 'g', 3));
		if (lid != 0)
		{
			emit statusMessage(tr("Committed last %1 bar(s) of MIDI to %2").arg(clampedBars).arg(cfg.name));
			return true;
		}
		return false;
	}
}

void LoopDeckEngine::closeOpenPrintSegmentLocked(LoopSlot& slot, double endBeat)
{
	if (!slot.printSegmentOpen) { return; }
	slot.printSegmentOpen = false;
	if (endBeat > slot.printSegmentStartBeat + 0.05)
	{
		m_printSegments.push_back({slot.cfg.id, slot.printSegmentStartBeat, endBeat});
	}
}

void LoopDeckEngine::setPrintToSongEnabled(bool enabled)
{
	const bool prev = m_printingToSong.exchange(enabled, std::memory_order_acq_rel);
	if (prev == enabled) { return; }

	if (enabled)
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		m_printSegments.clear();
		const double nowBeat = m_masterBeat.load(std::memory_order_relaxed);
		m_printStartBeat = nowBeat;
		for (auto& s : m_slots)
		{
			if (!s) { continue; }
			const bool audible = (s->state == LoopTransportState::Playing || s->state == LoopTransportState::Overdubbing);
			s->printSegmentOpen = audible;
			s->printSegmentStartBeat = nowBeat;
		}
		emit printToSongChanged(true);
		emit statusMessage(tr("Printing Loop Deck performance to Song timeline..."));
	}
	else
	{
		auto res = finishPrintToSong();
		emit printToSongChanged(false);
		if (!res.message.isEmpty()) { emit statusMessage(res.message); }
	}
}

LoopExportResult LoopDeckEngine::finishPrintToSong()
{
	LoopExportResult res;
	std::vector<PrintSegment> segments;
	double baseBeat = 0.0;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		const double nowBeat = m_masterBeat.load(std::memory_order_relaxed);
		for (auto& s : m_slots)
		{
			if (s) { closeOpenPrintSegmentLocked(*s, nowBeat); }
		}
		segments = std::move(m_printSegments);
		m_printSegments.clear();
		baseBeat = m_printStartBeat;
		m_printingToSong.store(false, std::memory_order_relaxed);
	}

	if (segments.empty())
	{
		res.ok = false;
		res.message = tr("No active loops were played while Print to Song was enabled.");
		return res;
	}

	ProjectJournal::ScopedMacro macro(
		Engine::projectJournal(),
		tr("Print Loop Deck to Song"),
		QStringLiteral("Loop Deck"));

	const int ticksPerBeat = DefaultTicksPerBar / std::max(1, beatsPerBar());
	int created = 0;
	for (const auto& seg : segments)
	{
		LoopSlotConfig cfg;
		if (!getLoopConfig(seg.loopId, cfg)) { continue; }
		const double relStartBeats = std::max(0.0, seg.startSongBeat - baseBeat);
		const double durBeats = std::max(cfg.lengthBeats, seg.endSongBeat - seg.startSongBeat);
		const int reps = std::max(1, static_cast<int>(std::ceil(durBeats / std::max(kMinLoopBeats, cfg.lengthBeats))));
		const TimePos pos(static_cast<tick_t>(std::llround(relStartBeats * static_cast<double>(ticksPerBeat))));
		auto sub = exportLoopToSong(seg.loopId, pos, false, reps);
		created += sub.clipsCreated;
	}

	res.ok = (created > 0);
	res.clipsCreated = created;
	res.message = res.ok
		? tr("Printed %1 clip(s) to Song Editor.").arg(created)
		: tr("Nothing printable found in recorded segments.");
	return res;
}

std::vector<SampleFrame> LoopDeckEngine::renderFlattenedAudio(const LoopSlot& slot, sample_rate_t& outSr) const
{
	size_t maxLen = 0;
	outSr = m_lastSampleRate.load(std::memory_order_relaxed);
	for (const auto& layer : slot.audioLayers)
	{
		if (layer.muted || !layer.samples || layer.samples->empty()) { continue; }
		maxLen = std::max(maxLen, layer.samples->size());
		if (layer.sampleRate > 0) { outSr = layer.sampleRate; }
	}
	if (maxLen == 0) { return {}; }

	std::vector<SampleFrame> mix(maxLen, SampleFrame{0.0f, 0.0f});
	for (const auto& layer : slot.audioLayers)
	{
		if (layer.muted || !layer.samples || layer.samples->empty()) { continue; }
		const auto& src = *layer.samples;
		const size_t srcLen = src.size();
		const double effSpeed = static_cast<double>(layer.speedRatio) * static_cast<double>(slot.cfg.speedRatio);
		const bool effRev = (layer.reversed != slot.cfg.reversed);
		const float effGain = layer.gain * slot.cfg.gain;

		for (size_t i = 0; i < maxLen; ++i)
		{
			double pos = std::fmod(static_cast<double>(i) * effSpeed, static_cast<double>(srcLen));
			if (effRev) { pos = static_cast<double>(srcLen - 1) - pos; }
			if (pos < 0.0) { pos += static_cast<double>(srcLen); }
			const size_t idx0 = static_cast<size_t>(pos) % srcLen;
			const size_t idx1 = (idx0 + 1) % srcLen;
			const float frac = static_cast<float>(pos - std::floor(pos));
			const float l = src[idx0][0] + (src[idx1][0] - src[idx0][0]) * frac;
			const float r = src[idx0][1] + (src[idx1][1] - src[idx0][1]) * frac;
			mix[i][0] += l * effGain;
			mix[i][1] += r * effGain;
		}
	}

	// Apply Euclidean gate if enabled
	if (slot.cfg.gateEnabled)
	{
		const int steps = std::clamp(slot.cfg.gateSteps, 2, 16);
		float env = 1.0f;
		const float alpha = 1.0f - std::exp(-1.0f / std::max(1.0f, 0.002f * static_cast<float>(outSr)));
		for (size_t i = 0; i < maxLen; ++i)
		{
			const int st = static_cast<int>((static_cast<double>(i) / static_cast<double>(maxLen)) * steps) % steps;
			const bool open = euclideanGateActive(st, steps, slot.cfg.gatePulses, slot.cfg.gateRotation);
			const float target = open ? 1.0f : (1.0f - slot.cfg.gateDepth);
			env += (target - env) * alpha;
			mix[i][0] *= env;
			mix[i][1] *= env;
		}
	}

	// Soft peak clamp to prevent WAV clipping
	for (auto& f : mix)
	{
		f[0] = std::clamp(f[0], -1.0f, 1.0f);
		f[1] = std::clamp(f[1], -1.0f, 1.0f);
	}
	return mix;
}

LoopExportResult LoopDeckEngine::exportLoopToSong(
	uint32_t loopId,
	const TimePos& startPos,
	bool expandTakeLanes,
	int repeatCount)
{
	LoopExportResult res;
	Song* song = Engine::getSong();
	if (!song)
	{
		res.message = tr("Song is unavailable.");
		return res;
	}

	LoopSlotConfig cfg;
	std::vector<AudioLoopLayer> audioLayers;
	std::vector<MidiLoopLayer> midiLayers;
	std::vector<SampleFrame> flattened;
	sample_rate_t sr = 48000;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		const LoopSlot* s = findSlotLocked(loopId);
		if (!s)
		{
			res.message = tr("Loop not found.");
			return res;
		}
		cfg = s->cfg;
		audioLayers = s->audioLayers;
		midiLayers = s->midiLayers;
		if (cfg.kind == LoopKind::Audio && !expandTakeLanes)
		{
			flattened = renderFlattenedAudio(*s, sr);
		}
	}

	const int reps = std::clamp(repeatCount, 1, 64);
	const int ticksPerBeat = DefaultTicksPerBar / std::max(1, beatsPerBar());
	const tick_t loopTicks = std::max<tick_t>(12, static_cast<tick_t>(std::llround(cfg.lengthBeats * static_cast<double>(ticksPerBeat))));

	ProjectJournal::ScopedMacro macro(
		Engine::projectJournal(),
		tr("Export Loop '%1' to Song").arg(cfg.name),
		QStringLiteral("Loop Deck"));

	if (cfg.kind == LoopKind::Audio)
	{
		SampleTrack* track = findOrCreateSampleTrack(cfg.name, cfg.mixerChannel);
		if (!track)
		{
			res.message = tr("Failed to create SampleTrack.");
			return res;
		}

		if (expandTakeLanes)
		{
			int lane = 1;
			for (const auto& layer : audioLayers)
			{
				if (!layer.samples || layer.samples->empty()) { continue; }
				QString path = layer.wavPath;
				if (path.isEmpty() || !QFileInfo::exists(path))
				{
					path = saveAudioLayerWav(loopId, layer.id, *layer.samples, layer.sampleRate);
				}
				if (path.isEmpty()) { continue; }
				for (int r = 0; r < reps; ++r)
				{
					const TimePos clipPos(startPos.getTicks() + r * loopTicks);
					if (auto* clip = dynamic_cast<SampleClip*>(track->createClip(clipPos)))
					{
						clip->setSampleFile(path);
						clip->setName(QStringLiteral("%1 · %2").arg(cfg.name, layer.name));
						clip->setTakeLane(lane);
						clip->setMuted(layer.muted);
						clip->changeLength(TimePos(loopTicks));
						++res.clipsCreated;
					}
				}
				++lane;
			}
		}
		else
		{
			if (flattened.empty())
			{
				res.message = tr("Loop '%1' has no active audio layers to export.").arg(cfg.name);
				return res;
			}
			const QString path = saveAudioLayerWav(loopId, 900000 + loopId, flattened, sr);
			if (path.isEmpty())
			{
				res.message = tr("Failed to write WAV file for '%1'.").arg(cfg.name);
				return res;
			}
			for (int r = 0; r < reps; ++r)
			{
				const TimePos clipPos(startPos.getTicks() + r * loopTicks);
				if (auto* clip = dynamic_cast<SampleClip*>(track->createClip(clipPos)))
				{
					clip->setSampleFile(path);
					clip->setName(cfg.name);
					clip->changeLength(TimePos(loopTicks));
					++res.clipsCreated;
				}
			}
		}
	}
	else
	{
		InstrumentTrack* track = cfg.instrumentTrack.data();
		if (!track && !cfg.instrumentTrackName.isEmpty())
		{
			track = findInstrumentTrackByName(cfg.instrumentTrackName);
		}
		if (!track)
		{
			track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
			if (track) { track->setName(cfg.name); }
		}
		if (!track)
		{
			res.message = tr("Failed to find or create InstrumentTrack.");
			return res;
		}

		bool anyNotes = false;
		for (const auto& layer : midiLayers)
		{
			if (!layer.muted && !layer.notes.empty()) { anyNotes = true; break; }
		}
		if (!anyNotes)
		{
			res.message = tr("Loop '%1' has no active MIDI notes to export.").arg(cfg.name);
			return res;
		}

		for (int r = 0; r < reps; ++r)
		{
			const TimePos clipPos(startPos.getTicks() + r * loopTicks);
			if (auto* clip = dynamic_cast<MidiClip*>(track->createClip(clipPos)))
			{
				clip->setName(cfg.name);
				for (const auto& layer : midiLayers)
				{
					if (layer.muted) { continue; }
					for (const auto& n : layer.notes)
					{
						const tick_t posTick = std::max<tick_t>(0, static_cast<tick_t>(std::llround(n.startBeat * static_cast<double>(ticksPerBeat))));
						const tick_t lenTick = std::max<tick_t>(6, static_cast<tick_t>(std::llround(n.lengthBeats * static_cast<double>(ticksPerBeat))));
						Note lmmsNote(TimePos(lenTick), TimePos(posTick), n.key, std::clamp(n.velocity, 1, 200));
						clip->addNote(lmmsNote, false);
					}
				}
				clip->changeLength(TimePos(loopTicks));
				++res.clipsCreated;
			}
		}
	}

	res.ok = (res.clipsCreated > 0);
	res.message = res.ok
		? tr("Exported '%1' (%2 clip(s)) to Song Editor.").arg(cfg.name).arg(res.clipsCreated)
		: tr("Nothing exported for '%1'.").arg(cfg.name);
	emit statusMessage(res.message);
	return res;
}

LoopExportResult LoopDeckEngine::exportLayerToSong(uint32_t loopId, uint32_t layerId, const TimePos& startPos)
{
	LoopExportResult res;
	Song* song = Engine::getSong();
	if (!song) { return res; }

	LoopSlotConfig cfg;
	AudioLoopLayer foundAudio;
	bool hasAudio = false;
	MidiLoopLayer foundMidi;
	bool hasMidi = false;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		const LoopSlot* s = findSlotLocked(loopId);
		if (!s) { return res; }
		cfg = s->cfg;
		for (const auto& l : s->audioLayers)
		{
			if (l.id == layerId) { foundAudio = l; hasAudio = true; break; }
		}
		for (const auto& l : s->midiLayers)
		{
			if (l.id == layerId) { foundMidi = l; hasMidi = true; break; }
		}
	}

	const int ticksPerBeat = DefaultTicksPerBar / std::max(1, beatsPerBar());
	const tick_t loopTicks = std::max<tick_t>(12, static_cast<tick_t>(std::llround(cfg.lengthBeats * static_cast<double>(ticksPerBeat))));

	ProjectJournal::ScopedMacro macro(
		Engine::projectJournal(),
		tr("Export Layer to Song"),
		QStringLiteral("Loop Deck"));

	if (hasAudio && foundAudio.samples && !foundAudio.samples->empty())
	{
		QString path = foundAudio.wavPath;
		if (path.isEmpty() || !QFileInfo::exists(path))
		{
			path = saveAudioLayerWav(loopId, foundAudio.id, *foundAudio.samples, foundAudio.sampleRate);
		}
		SampleTrack* track = findOrCreateSampleTrack(QStringLiteral("%1 (%2)").arg(cfg.name, foundAudio.name), cfg.mixerChannel);
		if (track && !path.isEmpty())
		{
			if (auto* clip = dynamic_cast<SampleClip*>(track->createClip(startPos)))
			{
				clip->setSampleFile(path);
				clip->setName(QStringLiteral("%1 · %2").arg(cfg.name, foundAudio.name));
				clip->changeLength(TimePos(loopTicks));
				res.clipsCreated = 1;
				res.ok = true;
				res.message = tr("Exported audio layer '%1' to Song Editor.").arg(foundAudio.name);
			}
		}
	}
	else if (hasMidi && !foundMidi.notes.empty())
	{
		InstrumentTrack* track = cfg.instrumentTrack.data();
		if (!track) { track = findInstrumentTrackByName(cfg.instrumentTrackName); }
		if (!track)
		{
			track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
			if (track) { track->setName(QStringLiteral("%1 (%2)").arg(cfg.name, foundMidi.name)); }
		}
		if (track)
		{
			if (auto* clip = dynamic_cast<MidiClip*>(track->createClip(startPos)))
			{
				clip->setName(QStringLiteral("%1 · %2").arg(cfg.name, foundMidi.name));
				for (const auto& n : foundMidi.notes)
				{
					const tick_t posTick = std::max<tick_t>(0, static_cast<tick_t>(std::llround(n.startBeat * static_cast<double>(ticksPerBeat))));
					const tick_t lenTick = std::max<tick_t>(6, static_cast<tick_t>(std::llround(n.lengthBeats * static_cast<double>(ticksPerBeat))));
					clip->addNote(Note(TimePos(lenTick), TimePos(posTick), n.key, std::clamp(n.velocity, 1, 200)), false);
				}
				clip->changeLength(TimePos(loopTicks));
				res.clipsCreated = 1;
				res.ok = true;
				res.message = tr("Exported MIDI layer '%1' to Song Editor.").arg(foundMidi.name);
			}
		}
	}

	if (!res.message.isEmpty()) { emit statusMessage(res.message); }
	return res;
}

void LoopDeckEngine::silencePlayingMidiNotesRT(LoopSlot& slot) noexcept
{
	if (slot.cfg.kind != LoopKind::Midi || slot.playingMidiNotes.empty()) { return; }
	InstrumentTrack* tr = slot.cfg.instrumentTrack.data();
	if (tr)
	{
		for (const auto& n : slot.playingMidiNotes)
		{
			tr->processInEvent(MidiEvent(MidiNoteOff, 0, n.key, 0, nullptr, MidiEvent::Source::Internal));
		}
	}
	slot.playingMidiNotes.clear();
}

void LoopDeckEngine::finalizeAudioRecordingRT(LoopSlot& slot, double bpm, sample_rate_t sr) noexcept
{
	const bool isInitial = slot.audioLayers.empty();
	const bool detectTempo = isInitial && (clockMode() == LoopClockMode::FreeFirstLoopSetsBpm);
	const bool keepExactLength = detectTempo || (isInitial && quantizeMode() == LoopQuantizeMode::Free);

	size_t framesToKeep = slot.recAudioWritePos;
	if (!keepExactLength && !isInitial && !slot.audioLayers.empty() && slot.audioLayers.front().samples)
	{
		// Match existing loop cycle length cleanly
		const size_t baseLen = slot.audioLayers.front().samples->size();
		if (framesToKeep < baseLen)
		{
			std::fill(slot.recAudioBuf.begin() + static_cast<std::ptrdiff_t>(framesToKeep),
				slot.recAudioBuf.begin() + static_cast<std::ptrdiff_t>(std::min(baseLen, slot.recAudioBuf.size())),
				SampleFrame{0.0f, 0.0f});
		}
		framesToKeep = std::min(baseLen, slot.recAudioBuf.size());
	}
	else if (!keepExactLength && isInitial && bpm > 20.0 && sr > 0)
	{
		const double expectedSec = (slot.cfg.lengthBeats / bpm) * 60.0;
		const size_t expectedFrames = static_cast<size_t>(std::llround(expectedSec * static_cast<double>(sr)));
		if (expectedFrames > 256 && expectedFrames <= slot.recAudioBuf.size())
		{
			if (framesToKeep < expectedFrames)
			{
				std::fill(slot.recAudioBuf.begin() + static_cast<std::ptrdiff_t>(framesToKeep),
					slot.recAudioBuf.begin() + static_cast<std::ptrdiff_t>(expectedFrames),
					SampleFrame{0.0f, 0.0f});
			}
			framesToKeep = expectedFrames;
		}
	}

	if (framesToKeep < 64)
	{
		slot.state = isInitial ? LoopTransportState::Empty : LoopTransportState::Playing;
		slot.recAudioWritePos = 0;
		return;
	}

	PendingAudioCommit commit;
	commit.loopId = slot.cfg.id;
	commit.isInitialLoop = isInitial;
	commit.detectTempo = detectTempo;
	commit.sampleRate = sr > 0 ? sr : 48000;
	commit.bpmAtRecord = bpm;
	commit.samples.assign(slot.recAudioBuf.begin(), slot.recAudioBuf.begin() + static_cast<std::ptrdiff_t>(framesToKeep));

	{
		std::lock_guard<std::mutex> cLock(m_commitMutex);
		m_pendingAudioCommits.push_back(std::move(commit));
		m_hasPendingMainEvents.store(true, std::memory_order_release);
	}

	slot.recAudioWritePos = 0;
	slot.state = LoopTransportState::Playing;
	if (isInitial)
	{
		slot.phaseBeats = 0.0;
		slot.audioReadPos = 0.0;
	}
}

void LoopDeckEngine::finalizeMidiRecordingRT(LoopSlot& slot, double bpm) noexcept
{
	const bool isInitial = slot.midiLayers.empty();
	const bool detectTempo = isInitial && (clockMode() == LoopClockMode::FreeFirstLoopSetsBpm);

	const double lenBeats = std::max(kMinLoopBeats, slot.cfg.lengthBeats);
	for (const auto& active : slot.recActiveNotes)
	{
		MidiLoopNote n;
		n.key = active.key;
		n.velocity = active.velocity;
		n.startBeat = std::clamp(active.startBeat, 0.0, lenBeats - 1e-4);
		n.lengthBeats = std::max(0.0625, lenBeats - n.startBeat);
		slot.recFinishedNotes.push_back(n);
	}
	slot.recActiveNotes.clear();

	PendingMidiCommit commit;
	commit.loopId = slot.cfg.id;
	commit.isInitialLoop = isInitial;
	commit.detectTempo = detectTempo;
	commit.recordedBeats = std::max(kMinLoopBeats, slot.recElapsedSeconds * (bpm / 60.0));
	commit.recordedSeconds = slot.recElapsedSeconds;
	commit.notes = std::move(slot.recFinishedNotes);
	slot.recFinishedNotes.clear();

	{
		std::lock_guard<std::mutex> cLock(m_commitMutex);
		m_pendingMidiCommits.push_back(std::move(commit));
		m_hasPendingMainEvents.store(true, std::memory_order_release);
	}

	slot.state = LoopTransportState::Playing;
	if (isInitial)
	{
		slot.phaseBeats = 0.0;
		slot.prevPhaseBeats = 0.0;
	}
}

void LoopDeckEngine::applyPendingActionRT(LoopSlot& slot, double nowBeat, double bpm, sample_rate_t sr) noexcept
{
	const LoopPendingAction act = slot.pending;
	slot.pending = LoopPendingAction::None;
	slot.pendingTriggerBeat = -1.0;

	switch (act)
	{
		case LoopPendingAction::Record:
			slot.state = LoopTransportState::Recording;
			slot.phaseBeats = 0.0;
			slot.prevPhaseBeats = 0.0;
			slot.audioReadPos = 0.0;
			slot.recAudioWritePos = 0;
			slot.recStartMasterBeat = nowBeat;
			slot.recElapsedSeconds = 0.0;
			slot.recActiveNotes.clear();
			slot.recFinishedNotes.clear();
			break;
		case LoopPendingAction::FinishRecord:
			if (slot.cfg.kind == LoopKind::Audio) { finalizeAudioRecordingRT(slot, bpm, sr); }
			else { finalizeMidiRecordingRT(slot, bpm); }
			if (m_printingToSong.load(std::memory_order_relaxed) && !slot.printSegmentOpen)
			{
				slot.printSegmentOpen = true;
				slot.printSegmentStartBeat = nowBeat;
			}
			break;
		case LoopPendingAction::Overdub:
			slot.state = LoopTransportState::Overdubbing;
			slot.recAudioWritePos = 0;
			slot.recStartMasterBeat = nowBeat;
			slot.recElapsedSeconds = 0.0;
			slot.recActiveNotes.clear();
			slot.recFinishedNotes.clear();
			break;
		case LoopPendingAction::FinishOverdub:
			if (slot.cfg.kind == LoopKind::Audio) { finalizeAudioRecordingRT(slot, bpm, sr); }
			else { finalizeMidiRecordingRT(slot, bpm); }
			break;
		case LoopPendingAction::Play:
		case LoopPendingAction::Unmute:
			if (slot.state == LoopTransportState::Stopped)
			{
				slot.phaseBeats = 0.0;
				slot.prevPhaseBeats = 0.0;
				slot.audioReadPos = 0.0;
			}
			slot.state = LoopTransportState::Playing;
			if (m_printingToSong.load(std::memory_order_relaxed) && !slot.printSegmentOpen)
			{
				slot.printSegmentOpen = true;
				slot.printSegmentStartBeat = nowBeat;
			}
			break;
		case LoopPendingAction::Mute:
			silencePlayingMidiNotesRT(slot);
			slot.state = LoopTransportState::Muted;
			closeOpenPrintSegmentLocked(slot, nowBeat);
			break;
		case LoopPendingAction::Stop:
			silencePlayingMidiNotesRT(slot);
			slot.state = (!slot.audioLayers.empty() || !slot.midiLayers.empty())
				? LoopTransportState::Stopped
				: LoopTransportState::Empty;
			slot.phaseBeats = 0.0;
			slot.prevPhaseBeats = 0.0;
			slot.audioReadPos = 0.0;
			closeOpenPrintSegmentLocked(slot, nowBeat);
			break;
		case LoopPendingAction::None:
		default:
			break;
	}
}

void LoopDeckEngine::processMidiBlockRT(f_cnt_t frames, double bpm, sample_rate_t sampleRate) noexcept
{
	if (!m_active.load(std::memory_order_relaxed) || !m_running.load(std::memory_order_relaxed))
	{
		return;
	}
	if (frames <= 0 || sampleRate <= 0 || bpm <= 0.0) { return; }

	m_lastBpm.store(bpm, std::memory_order_relaxed);
	m_lastSampleRate.store(sampleRate, std::memory_order_relaxed);

	const double blockSec = static_cast<double>(frames) / static_cast<double>(sampleRate);
	const double deltaBeats = blockSec * (bpm / 60.0);
	const double prevMaster = m_masterBeat.load(std::memory_order_relaxed);
	const double nextMaster = prevMaster + deltaBeats;
	m_masterBeat.store(nextMaster, std::memory_order_relaxed);

	std::unique_lock<std::mutex> lock(m_mutex, std::try_to_lock);
	if (!lock.owns_lock()) { return; }

	for (auto& slotPtr : m_slots)
	{
		if (!slotPtr) { continue; }
		LoopSlot& s = *slotPtr;
		const double lenBeats = std::max(kMinLoopBeats, s.cfg.lengthBeats);

		// Fire quantized action if its trigger beat falls within this block
		if (s.pending != LoopPendingAction::None && s.pendingTriggerBeat >= 0.0
			&& nextMaster + kEpsilonBeats >= s.pendingTriggerBeat)
		{
			applyPendingActionRT(s, s.pendingTriggerBeat, bpm, sampleRate);
		}

		if (s.state == LoopTransportState::Recording || s.state == LoopTransportState::Overdubbing)
		{
			s.recElapsedSeconds += blockSec;
		}

		// Advance loop phase
		const bool advancing = (s.state == LoopTransportState::Recording
			|| s.state == LoopTransportState::Playing
			|| s.state == LoopTransportState::Overdubbing
			|| s.state == LoopTransportState::Muted);

		if (advancing)
		{
			s.prevPhaseBeats = s.phaseBeats;
			const double effDelta = deltaBeats * static_cast<double>(s.cfg.speedRatio);
			double nextPhase = s.phaseBeats + effDelta;
			const bool wrapped = (nextPhase >= lenBeats);

			// For LockedToSong initial recording with fixed lengthBeats, auto-finish at cycle end
			if (wrapped && s.state == LoopTransportState::Recording
				&& clockMode() == LoopClockMode::LockedToSong)
			{
				if (s.cfg.kind == LoopKind::Audio) { finalizeAudioRecordingRT(s, bpm, sampleRate); }
				else { finalizeMidiRecordingRT(s, bpm); }
				nextPhase = std::fmod(nextPhase, lenBeats);
			}
			else if (wrapped && s.state == LoopTransportState::Overdubbing
				&& quantizeMode() != LoopQuantizeMode::Free)
			{
				// Complete 1-cycle overdub pass cleanly at loop wrap
				if (s.cfg.kind == LoopKind::Audio) { finalizeAudioRecordingRT(s, bpm, sampleRate); }
				else { finalizeMidiRecordingRT(s, bpm); }
				nextPhase = std::fmod(nextPhase, lenBeats);
			}
			else if (wrapped)
			{
				nextPhase = std::fmod(nextPhase, lenBeats);
			}

			// MIDI Loop playback scheduling into target InstrumentTrack (before MIDI FX!)
			if (s.cfg.kind == LoopKind::Midi
				&& (s.state == LoopTransportState::Playing || s.state == LoopTransportState::Overdubbing))
			{
				InstrumentTrack* tr = s.cfg.instrumentTrack.data();
				if (tr && !s.midiLayers.empty())
				{
					const double p0 = s.prevPhaseBeats;
					const double p1 = wrapped ? lenBeats : nextPhase;

					// Stop any active notes whose off-beat passed
					for (auto it = s.playingMidiNotes.begin(); it != s.playingMidiNotes.end(); )
					{
						const bool offPassed = (!wrapped && it->offAtLoopBeat >= p0 && it->offAtLoopBeat <= nextPhase)
							|| (wrapped && (it->offAtLoopBeat >= p0 || it->offAtLoopBeat <= nextPhase));
						if (offPassed)
						{
							tr->processInEvent(MidiEvent(MidiNoteOff, 0, it->key, 0, nullptr, MidiEvent::Source::Internal));
							it = s.playingMidiNotes.erase(it);
						}
						else
						{
							++it;
						}
					}

					// Trigger notes inside [p0, p1) (plus [0, nextPhase) on wrap)
					auto triggerWindow = [&](double wStart, double wEnd) {
						for (const auto& layer : s.midiLayers)
						{
							if (layer.muted) { continue; }
							for (const auto& n : layer.notes)
							{
								if (n.startBeat >= wStart && n.startBeat < wEnd)
								{
									const double beatOffset = n.startBeat - wStart;
									const f_cnt_t sampleOff = std::clamp<f_cnt_t>(
										static_cast<f_cnt_t>(std::llround((beatOffset / std::max(1e-6, deltaBeats)) * static_cast<double>(frames))),
										0, std::max<f_cnt_t>(0, frames - 1));
									const int vel = std::clamp(n.velocity, 1, 127);
									tr->processInEvent(
										MidiEvent(MidiNoteOn, 0, n.key, vel, nullptr, MidiEvent::Source::Internal),
										TimePos(0),
										sampleOff);
									const double offBeat = std::fmod(n.startBeat + std::max(0.0625, n.lengthBeats), lenBeats);
									s.playingMidiNotes.push_back({n.key, offBeat});
									s.telPeak.store(std::max(s.telPeak.load(std::memory_order_relaxed), static_cast<float>(vel) / 127.0f),
										std::memory_order_relaxed);
								}
							}
						}
					};

					triggerWindow(p0, p1);
					if (wrapped && nextPhase > 0.0)
					{
						triggerWindow(0.0, nextPhase);
					}
				}
			}

			s.phaseBeats = nextPhase;
		}

		// Update lock-free UI telemetry
		s.telPhase.store(static_cast<float>(std::clamp(s.phaseBeats / lenBeats, 0.0, 1.0)), std::memory_order_relaxed);
		s.telState.store(static_cast<int>(s.state), std::memory_order_relaxed);
		s.telPending.store(static_cast<int>(s.pending), std::memory_order_relaxed);
		const float until = (s.pending != LoopPendingAction::None && s.pendingTriggerBeat >= nextMaster)
			? static_cast<float>(s.pendingTriggerBeat - nextMaster)
			: 0.0f;
		s.telBeatsUntilPending.store(until, std::memory_order_relaxed);
		s.telLengthBeats.store(lenBeats, std::memory_order_relaxed);
		// Gentle peak decay for MIDI loops
		if (s.cfg.kind == LoopKind::Midi)
		{
			s.telPeak.store(s.telPeak.load(std::memory_order_relaxed) * 0.90f, std::memory_order_relaxed);
		}
	}
}

void LoopDeckEngine::processAudioBlockRT(const SampleFrame* liveInput, f_cnt_t frames, sample_rate_t sampleRate) noexcept
{
	if (!m_active.load(std::memory_order_relaxed) || !m_running.load(std::memory_order_relaxed))
	{
		return;
	}
	if (frames <= 0 || sampleRate <= 0) { return; }

	std::unique_lock<std::mutex> lock(m_mutex, std::try_to_lock);
	if (!lock.owns_lock()) { return; }

	Mixer* mixer = Engine::mixer();
	if (!m_rtMixScratch || m_rtMixScratch->frames() != frames)
	{
		return; // Safety: avoid reallocating AudioBuffer on RT thread
	}

	const float gateAlpha = 1.0f - std::exp(-1.0f / std::max(1.0f, 0.002f * static_cast<float>(sampleRate)));

	for (auto& slotPtr : m_slots)
	{
		if (!slotPtr) { continue; }
		LoopSlot& s = *slotPtr;
		if (s.cfg.kind != LoopKind::Audio) { continue; }

		// 1. Capture live audio if Recording or Overdubbing
		if (liveInput && (s.state == LoopTransportState::Recording || s.state == LoopTransportState::Overdubbing))
		{
			const size_t cap = s.recAudioBuf.size();
			if (cap > 0 && s.recAudioWritePos < cap)
			{
				const size_t toCopy = std::min<size_t>(static_cast<size_t>(frames), cap - s.recAudioWritePos);
				float recPeak = 0.0f;
				for (size_t i = 0; i < toCopy; ++i)
				{
					s.recAudioBuf[s.recAudioWritePos + i] = liveInput[i];
					recPeak = std::max(recPeak, std::max(std::abs(liveInput[i][0]), std::abs(liveInput[i][1])));
				}
				s.recAudioWritePos += toCopy;
				if (s.state == LoopTransportState::Recording)
				{
					s.telPeak.store(recPeak, std::memory_order_relaxed);
				}
			}
		}

		// 2. Playback of committed audio layers
		const bool audible = (s.state == LoopTransportState::Playing || s.state == LoopTransportState::Overdubbing);
		const bool keepPhase = audible || (s.state == LoopTransportState::Muted);
		if (!keepPhase || s.audioLayers.empty())
		{
			if (s.state != LoopTransportState::Recording)
			{
				s.telPeak.store(s.telPeak.load(std::memory_order_relaxed) * 0.85f, std::memory_order_relaxed);
			}
			continue;
		}

		const auto& baseLayer = s.audioLayers.front();
		if (!baseLayer.samples || baseLayer.samples->empty()) { continue; }
		const double baseLen = static_cast<double>(baseLayer.samples->size());

		if (!audible)
		{
			// Still advance read head silently so unmuting stays perfectly in phase
			s.audioReadPos = std::fmod(s.audioReadPos + static_cast<double>(frames) * static_cast<double>(s.cfg.speedRatio), baseLen);
			s.telPeak.store(0.0f, std::memory_order_relaxed);
			continue;
		}

		float* outL = m_rtMixScratch->group(0).buffer(0);
		float* outR = m_rtMixScratch->group(0).buffer(1);
		std::fill(outL, outL + frames, 0.0f);
		std::fill(outR, outR + frames, 0.0f);

		const int gSteps = std::clamp(s.cfg.gateSteps, 2, 16);
		float blockPeak = 0.0f;

		for (f_cnt_t f = 0; f < frames; ++f)
		{
			const double curPos = s.audioReadPos;
			float sumL = 0.0f;
			float sumR = 0.0f;

			for (const auto& layer : s.audioLayers)
			{
				if (layer.muted || !layer.samples || layer.samples->empty()) { continue; }
				const auto& buf = *layer.samples;
				const size_t len = buf.size();
				double pos = std::fmod(curPos * static_cast<double>(layer.speedRatio), static_cast<double>(len));
				if (layer.reversed != s.cfg.reversed)
				{
					pos = static_cast<double>(len - 1) - pos;
				}
				if (pos < 0.0) { pos += static_cast<double>(len); }
				const size_t i0 = static_cast<size_t>(pos) % len;
				const size_t i1 = (i0 + 1) % len;
				const float frac = static_cast<float>(pos - std::floor(pos));
				const float l = buf[i0][0] + (buf[i1][0] - buf[i0][0]) * frac;
				const float r = buf[i0][1] + (buf[i1][1] - buf[i0][1]) * frac;
				const float g = layer.gain * s.cfg.gain;
				sumL += l * g;
				sumR += r * g;
			}

			// Optional real-time Euclidean rhythmic gate
			if (s.cfg.gateEnabled)
			{
				const int st = static_cast<int>((curPos / baseLen) * static_cast<double>(gSteps)) % gSteps;
				const bool open = euclideanGateActive(st, gSteps, s.cfg.gatePulses, s.cfg.gateRotation);
				const float target = open ? 1.0f : (1.0f - s.cfg.gateDepth);
				s.gateEnv += (target - s.gateEnv) * gateAlpha;
				sumL *= s.gateEnv;
				sumR *= s.gateEnv;
			}

			outL[f] = sumL;
			outR[f] = sumR;
			blockPeak = std::max(blockPeak, std::max(std::abs(sumL), std::abs(sumR)));

			s.audioReadPos += static_cast<double>(s.cfg.speedRatio);
			if (s.audioReadPos >= baseLen) { s.audioReadPos -= baseLen; }
		}

		s.telPeak.store(blockPeak, std::memory_order_relaxed);
		s.telPhase.store(static_cast<float>(std::clamp(s.audioReadPos / baseLen, 0.0, 1.0)), std::memory_order_relaxed);

		if (mixer && blockPeak > 1e-7f)
		{
			m_rtMixScratch->assumeNonSilent(0);
			m_rtMixScratch->assumeNonSilent(1);
			const int destCh = std::clamp(s.cfg.mixerChannel, 0, std::max(0, mixer->numChannels() - 1));
			mixer->mixToChannel(*m_rtMixScratch, static_cast<mix_ch_t>(destCh));
		}
	}
}

void LoopDeckEngine::captureLiveMidiRT(InstrumentTrack* track, const MidiEvent& ev) noexcept
{
	if (!m_active.load(std::memory_order_relaxed)) { return; }
	if (ev.type() != MidiNoteOn && ev.type() != MidiNoteOff) { return; }
	if (ev.source() == MidiEvent::Source::Internal) { return; } // Avoid feedback loop from our own playback!

	const bool isNoteOn = (ev.type() == MidiNoteOn && ev.velocity() > 0);
	const double nowBeat = m_masterBeat.load(std::memory_order_relaxed);

	// 1. Always push into lock-free MIDI retrospective ring
	const uint64_t w = m_retroMidiWrite.fetch_add(1, std::memory_order_relaxed);
	m_retroMidiRing[static_cast<size_t>(w & kRetroMidiMask)] = {
		nowBeat, track, ev.key(), ev.velocity(), isNoteOn
	};

	// 2. Capture into any actively Recording / Overdubbing MIDI loop targeting this track
	std::unique_lock<std::mutex> lock(m_mutex, std::try_to_lock);
	if (!lock.owns_lock()) { return; }

	for (auto& slotPtr : m_slots)
	{
		if (!slotPtr) { continue; }
		LoopSlot& s = *slotPtr;
		if (s.cfg.kind != LoopKind::Midi) { continue; }
		if (s.state != LoopTransportState::Recording && s.state != LoopTransportState::Overdubbing) { continue; }
		if (s.cfg.instrumentTrack && s.cfg.instrumentTrack.data() != track) { continue; }

		const double lenBeats = std::max(kMinLoopBeats, s.cfg.lengthBeats);
		const double curPhase = std::clamp(s.phaseBeats, 0.0, lenBeats - 1e-4);

		if (isNoteOn)
		{
			if (s.recActiveNotes.size() < 32)
			{
				s.recActiveNotes.push_back({ev.key(), ev.velocity(), curPhase});
			}
		}
		else
		{
			for (auto it = s.recActiveNotes.begin(); it != s.recActiveNotes.end(); ++it)
			{
				if (it->key == ev.key())
				{
					double dur = curPhase - it->startBeat;
					if (dur <= 0.0) { dur += lenBeats; }
					MidiLoopNote n;
					n.key = it->key;
					n.velocity = it->velocity;
					n.startBeat = it->startBeat;
					n.lengthBeats = std::clamp(dur, 0.0625, lenBeats);
					if (s.recFinishedNotes.size() < 512)
					{
						s.recFinishedNotes.push_back(n);
					}
					s.recActiveNotes.erase(it);
					break;
				}
			}
		}
	}
}

void LoopDeckEngine::processPendingMainThreadEvents()
{
	if (!m_hasPendingMainEvents.exchange(false, std::memory_order_acq_rel))
	{
		return;
	}

	std::vector<PendingAudioCommit> audioCommits;
	std::vector<PendingMidiCommit> midiCommits;
	{
		std::lock_guard<std::mutex> cLock(m_commitMutex);
		audioCommits = std::move(m_pendingAudioCommits);
		midiCommits = std::move(m_pendingMidiCommits);
		m_pendingAudioCommits.clear();
		m_pendingMidiCommits.clear();
	}

	for (auto& ac : audioCommits)
	{
		if (ac.detectTempo && !ac.samples.empty() && ac.sampleRate > 0)
		{
			const double sec = static_cast<double>(ac.samples.size()) / static_cast<double>(ac.sampleRate);
			int detectedBars = 1;
			const double detectedBpm = inferBpmFromDuration(sec, beatsPerBar(), detectedBars);
			const double newBeats = static_cast<double>(detectedBars * beatsPerBar());
			{
				std::lock_guard<std::mutex> lock(m_mutex);
				if (LoopSlot* s = findSlotLocked(ac.loopId))
				{
					s->cfg.lengthBeats = newBeats;
					s->cfg.stepsPerCycle = std::clamp(static_cast<int>(std::lround(newBeats * 4.0)), 2, 64);
					s->telLengthBeats.store(newBeats, std::memory_order_relaxed);
				}
			}
			if (Song* song = Engine::getSong())
			{
				song->setTempo(static_cast<bpm_t>(std::lround(detectedBpm)));
			}
			emit tempoDetected(detectedBpm, detectedBars);
			emit statusMessage(tr("Detected %1 BPM (%2 bar loop) — tempo locked.")
				.arg(detectedBpm, 0, 'f', 1).arg(detectedBars));
		}
		addAudioLayerDirect(ac.loopId, std::move(ac.samples), ac.sampleRate, QString(), true);
	}

	for (auto& mc : midiCommits)
	{
		if (mc.detectTempo && mc.recordedSeconds > 0.2)
		{
			int detectedBars = 1;
			const double detectedBpm = inferBpmFromDuration(mc.recordedSeconds, beatsPerBar(), detectedBars);
			const double newBeats = static_cast<double>(detectedBars * beatsPerBar());
			{
				std::lock_guard<std::mutex> lock(m_mutex);
				if (LoopSlot* s = findSlotLocked(mc.loopId))
				{
					s->cfg.lengthBeats = newBeats;
					s->cfg.stepsPerCycle = std::clamp(static_cast<int>(std::lround(newBeats * 4.0)), 2, 64);
					s->telLengthBeats.store(newBeats, std::memory_order_relaxed);
				}
			}
			if (Song* song = Engine::getSong())
			{
				song->setTempo(static_cast<bpm_t>(std::lround(detectedBpm)));
			}
			emit tempoDetected(detectedBpm, detectedBars);
		}
		addMidiLayerDirect(mc.loopId, std::move(mc.notes), QString());
	}
}

void LoopDeckEngine::applySeamCrossfade(std::vector<SampleFrame>& buf, f_cnt_t fadeFrames)
{
	const size_t n = buf.size();
	const size_t fade = static_cast<size_t>(std::min<f_cnt_t>(fadeFrames, static_cast<f_cnt_t>(n / 4)));
	if (fade < 4) { return; }

	// Cosine fade-in on start and fade-out on tail blended seamlessly to eliminate loop boundary clicks
	for (size_t i = 0; i < fade; ++i)
	{
		const float t = static_cast<float>(i) / static_cast<float>(fade);
		const float wIn = 0.5f - 0.5f * std::cos(std::numbers::pi_v<float> * t);
		const float wOut = 1.0f - wIn;
		const size_t tailIdx = n - fade + i;
		const float headL = buf[i][0];
		const float headR = buf[i][1];
		const float tailL = buf[tailIdx][0];
		const float tailR = buf[tailIdx][1];
		buf[i][0] = headL * wIn + tailL * wOut;
		buf[i][1] = headR * wIn + tailR * wOut;
		buf[tailIdx][0] = tailL * wOut;
		buf[tailIdx][1] = tailR * wOut;
	}
}

std::array<float, 64> LoopDeckEngine::computeOverview(const std::vector<SampleFrame>& buf)
{
	std::array<float, 64> out{};
	if (buf.empty()) { return out; }
	const size_t n = buf.size();
	for (size_t b = 0; b < 64; ++b)
	{
		const size_t i0 = (b * n) / 64;
		const size_t i1 = std::max(i0 + 1, ((b + 1) * n) / 64);
		float peak = 0.0f;
		for (size_t i = i0; i < std::min(i1, n); ++i)
		{
			peak = std::max(peak, std::max(std::abs(buf[i][0]), std::abs(buf[i][1])));
		}
		out[b] = std::clamp(peak, 0.0f, 1.0f);
	}
	return out;
}

bool LoopDeckEngine::euclideanGateActive(int step, int totalSteps, int pulses, int rotation) noexcept
{
	if (totalSteps <= 0) { return true; }
	if (pulses <= 0) { return false; }
	if (pulses >= totalSteps) { return true; }
	const int s = ((step - rotation) % totalSteps + totalSteps) % totalSteps;
	// Standard Björklund/Bresenham Euclidean pulse distribution
	return ((s * pulses) % totalSteps) < pulses;
}

double LoopDeckEngine::inferBpmFromDuration(double seconds, int beatsPerBar, int& outBars) noexcept
{
	const int bpb = std::clamp(beatsPerBar, 1, 16);
	if (seconds <= 0.1)
	{
		outBars = 1;
		return 120.0;
	}

	double bestBpm = 120.0;
	int bestBars = 1;
	double bestScore = 1e9;

	for (int bars : {1, 2, 4, 8, 16})
	{
		const double beats = static_cast<double>(bars * bpb);
		const double bpm = (beats * 60.0) / seconds;
		if (bpm >= 60.0 && bpm <= 185.0)
		{
			// Prefer tempos comfortably centered around 115 BPM
			const double score = std::abs(bpm - 115.0);
			if (score < bestScore)
			{
				bestScore = score;
				bestBpm = bpm;
				bestBars = bars;
			}
		}
	}

	outBars = bestBars;
	return std::clamp(bestBpm, 40.0, 240.0);
}

QString LoopDeckEngine::saveAudioLayerWav(
	uint32_t loopId,
	uint32_t layerId,
	const std::vector<SampleFrame>& samples,
	sample_rate_t sr) const
{
	if (samples.empty()) { return {}; }
	QString dir = ConfigManager::inst()->workingDir() + QStringLiteral("/recordings");
	if (!QDir().mkpath(dir)) { return {}; }

	const QString ts = QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_hhmmss_zzz"));
	const QString path = QStringLiteral("%1/loopdeck_%2_L%3_%4.wav")
		.arg(dir).arg(loopId).arg(layerId).arg(ts);

	SF_INFO sfInfo{};
	sfInfo.samplerate = static_cast<int>(sr > 0 ? sr : 48000);
	sfInfo.channels = 2;
	sfInfo.format = SF_FORMAT_WAV | SF_FORMAT_FLOAT;

	SNDFILE* sf = sf_open(path.toUtf8().constData(), SFM_WRITE, &sfInfo);
	if (!sf) { return {}; }

	std::vector<float> interleaved(samples.size() * 2);
	for (size_t i = 0; i < samples.size(); ++i)
	{
		interleaved[i * 2] = samples[i][0];
		interleaved[i * 2 + 1] = samples[i][1];
	}
	sf_writef_float(sf, interleaved.data(), static_cast<sf_count_t>(samples.size()));
	sf_close(sf);
	return path;
}

bool LoopDeckEngine::loadAudioLayerWav(
	const QString& path,
	std::vector<SampleFrame>& outSamples,
	sample_rate_t& outSr) const
{
	outSamples.clear();
	if (path.isEmpty() || !QFileInfo::exists(path)) { return false; }

	SF_INFO sfInfo{};
	SNDFILE* sf = sf_open(path.toUtf8().constData(), SFM_READ, &sfInfo);
	if (!sf || sfInfo.frames <= 0 || sfInfo.channels <= 0)
	{
		if (sf) { sf_close(sf); }
		return false;
	}

	outSr = static_cast<sample_rate_t>(sfInfo.samplerate > 0 ? sfInfo.samplerate : 48000);
	std::vector<float> raw(static_cast<size_t>(sfInfo.frames) * static_cast<size_t>(sfInfo.channels));
	const sf_count_t readFrames = sf_readf_float(sf, raw.data(), sfInfo.frames);
	sf_close(sf);
	if (readFrames <= 0) { return false; }

	outSamples.resize(static_cast<size_t>(readFrames));
	const int ch = sfInfo.channels;
	for (sf_count_t i = 0; i < readFrames; ++i)
	{
		const float l = raw[static_cast<size_t>(i * ch)];
		const float r = (ch >= 2) ? raw[static_cast<size_t>(i * ch + 1)] : l;
		outSamples[static_cast<size_t>(i)] = SampleFrame{l, r};
	}
	return true;
}

bool LoopDeckEngine::hasPersistentState() const
{
	std::lock_guard<std::mutex> lock(m_mutex);
	return !m_slots.empty();
}

void LoopDeckEngine::saveSettings(QDomDocument& doc, QDomElement& parent) const
{
	std::lock_guard<std::mutex> lock(m_mutex);
	if (m_slots.empty()) { return; }

	QDomElement root = doc.createElement(QStringLiteral("loopdeck"));
	root.setAttribute(QStringLiteral("quantize"), m_quantizeMode.load(std::memory_order_relaxed));
	root.setAttribute(QStringLiteral("clockmode"), m_clockMode.load(std::memory_order_relaxed));

	const QDir workDir(ConfigManager::inst()->workingDir());

	for (const auto& s : m_slots)
	{
		if (!s) { continue; }
		QDomElement le = doc.createElement(QStringLiteral("loop"));
		le.setAttribute(QStringLiteral("id"), static_cast<qulonglong>(s->cfg.id));
		le.setAttribute(QStringLiteral("name"), s->cfg.name);
		le.setAttribute(QStringLiteral("kind"), static_cast<int>(s->cfg.kind));
		le.setAttribute(QStringLiteral("mixerch"), s->cfg.mixerChannel);
		le.setAttribute(QStringLiteral("insttrack"),
			s->cfg.instrumentTrack ? s->cfg.instrumentTrack->name() : s->cfg.instrumentTrackName);
		le.setAttribute(QStringLiteral("lengthbeats"), s->cfg.lengthBeats);
		le.setAttribute(QStringLiteral("steps"), s->cfg.stepsPerCycle);
		le.setAttribute(QStringLiteral("gain"), s->cfg.gain);
		le.setAttribute(QStringLiteral("reversed"), s->cfg.reversed ? 1 : 0);
		le.setAttribute(QStringLiteral("speed"), s->cfg.speedRatio);
		le.setAttribute(QStringLiteral("gate"), s->cfg.gateEnabled ? 1 : 0);
		le.setAttribute(QStringLiteral("gatesteps"), s->cfg.gateSteps);
		le.setAttribute(QStringLiteral("gatepulses"), s->cfg.gatePulses);
		le.setAttribute(QStringLiteral("gaterot"), s->cfg.gateRotation);
		le.setAttribute(QStringLiteral("gatedepth"), s->cfg.gateDepth);

		for (const auto& al : s->audioLayers)
		{
			QDomElement ae = doc.createElement(QStringLiteral("audiolayer"));
			ae.setAttribute(QStringLiteral("name"), al.name);
			QString storedPath = al.wavPath;
			if (!storedPath.isEmpty() && storedPath.startsWith(workDir.absolutePath()))
			{
				storedPath = workDir.relativeFilePath(storedPath);
			}
			ae.setAttribute(QStringLiteral("wav"), storedPath);
			ae.setAttribute(QStringLiteral("gain"), al.gain);
			ae.setAttribute(QStringLiteral("muted"), al.muted ? 1 : 0);
			ae.setAttribute(QStringLiteral("reversed"), al.reversed ? 1 : 0);
			ae.setAttribute(QStringLiteral("speed"), al.speedRatio);
			le.appendChild(ae);
		}

		for (const auto& ml : s->midiLayers)
		{
			QDomElement me = doc.createElement(QStringLiteral("midilayer"));
			me.setAttribute(QStringLiteral("name"), ml.name);
			me.setAttribute(QStringLiteral("muted"), ml.muted ? 1 : 0);
			for (const auto& n : ml.notes)
			{
				QDomElement ne = doc.createElement(QStringLiteral("note"));
				ne.setAttribute(QStringLiteral("beat"), n.startBeat);
				ne.setAttribute(QStringLiteral("len"), n.lengthBeats);
				ne.setAttribute(QStringLiteral("key"), n.key);
				ne.setAttribute(QStringLiteral("vel"), n.velocity);
				me.appendChild(ne);
			}
			le.appendChild(me);
		}

		root.appendChild(le);
	}

	parent.appendChild(root);
}

void LoopDeckEngine::loadSettings(const QDomElement& elem)
{
	clearAll();
	if (elem.isNull()) { return; }

	m_quantizeMode.store(elem.attribute(QStringLiteral("quantize"), QStringLiteral("2")).toInt(), std::memory_order_relaxed);
	m_clockMode.store(elem.attribute(QStringLiteral("clockmode"), QStringLiteral("0")).toInt(), std::memory_order_relaxed);

	const QDir workDir(ConfigManager::inst()->workingDir());

	for (QDomElement le = elem.firstChildElement(QStringLiteral("loop")); !le.isNull();
		le = le.nextSiblingElement(QStringLiteral("loop")))
	{
		const auto kind = static_cast<LoopKind>(le.attribute(QStringLiteral("kind"), QStringLiteral("0")).toInt());
		const QString name = le.attribute(QStringLiteral("name"));
		const double lenBeats = le.attribute(QStringLiteral("lengthbeats"), QStringLiteral("4")).toDouble();
		const int mixerCh = le.attribute(QStringLiteral("mixerch"), QStringLiteral("0")).toInt();
		const QString instName = le.attribute(QStringLiteral("insttrack"));

		const uint32_t lid = addLoop(kind, name, lenBeats, mixerCh, findInstrumentTrackByName(instName));
		if (lid == 0) { continue; }

		LoopSlotConfig cfg;
		if (getLoopConfig(lid, cfg))
		{
			cfg.instrumentTrackName = instName;
			cfg.stepsPerCycle = le.attribute(QStringLiteral("steps"), QStringLiteral("16")).toInt();
			cfg.gain = le.attribute(QStringLiteral("gain"), QStringLiteral("1")).toFloat();
			cfg.reversed = le.attribute(QStringLiteral("reversed"), QStringLiteral("0")).toInt() != 0;
			cfg.speedRatio = le.attribute(QStringLiteral("speed"), QStringLiteral("1")).toFloat();
			cfg.gateEnabled = le.attribute(QStringLiteral("gate"), QStringLiteral("0")).toInt() != 0;
			cfg.gateSteps = le.attribute(QStringLiteral("gatesteps"), QStringLiteral("8")).toInt();
			cfg.gatePulses = le.attribute(QStringLiteral("gatepulses"), QStringLiteral("5")).toInt();
			cfg.gateRotation = le.attribute(QStringLiteral("gaterot"), QStringLiteral("0")).toInt();
			cfg.gateDepth = le.attribute(QStringLiteral("gatedepth"), QStringLiteral("0.85")).toFloat();
			updateLoopConfig(lid, cfg);
		}

		for (QDomElement ae = le.firstChildElement(QStringLiteral("audiolayer")); !ae.isNull();
			ae = ae.nextSiblingElement(QStringLiteral("audiolayer")))
		{
			QString wavPath = ae.attribute(QStringLiteral("wav"));
			if (!wavPath.isEmpty() && QFileInfo(wavPath).isRelative())
			{
				wavPath = workDir.absoluteFilePath(wavPath);
			}
			std::vector<SampleFrame> samples;
			sample_rate_t sr = 48000;
			if (loadAudioLayerWav(wavPath, samples, sr))
			{
				const uint32_t layerId = addAudioLayerDirect(lid, std::move(samples), sr, ae.attribute(QStringLiteral("name")), false);
				if (layerId != 0)
				{
					{
						std::lock_guard<std::mutex> lock(m_mutex);
						if (LoopSlot* s = findSlotLocked(lid))
						{
							for (auto& al : s->audioLayers)
							{
								if (al.id == layerId) { al.wavPath = wavPath; break; }
							}
						}
					}
					setLayerGain(lid, layerId, ae.attribute(QStringLiteral("gain"), QStringLiteral("1")).toFloat());
					setLayerMuted(lid, layerId, ae.attribute(QStringLiteral("muted"), QStringLiteral("0")).toInt() != 0);
					setLayerReversed(lid, layerId, ae.attribute(QStringLiteral("reversed"), QStringLiteral("0")).toInt() != 0);
					setLayerSpeed(lid, layerId, ae.attribute(QStringLiteral("speed"), QStringLiteral("1")).toFloat());
				}
			}
		}

		for (QDomElement me = le.firstChildElement(QStringLiteral("midilayer")); !me.isNull();
			me = me.nextSiblingElement(QStringLiteral("midilayer")))
		{
			std::vector<MidiLoopNote> notes;
			for (QDomElement ne = me.firstChildElement(QStringLiteral("note")); !ne.isNull();
				ne = ne.nextSiblingElement(QStringLiteral("note")))
			{
				MidiLoopNote n;
				n.startBeat = ne.attribute(QStringLiteral("beat"), QStringLiteral("0")).toDouble();
				n.lengthBeats = ne.attribute(QStringLiteral("len"), QStringLiteral("0.25")).toDouble();
				n.key = ne.attribute(QStringLiteral("key"), QStringLiteral("60")).toInt();
				n.velocity = ne.attribute(QStringLiteral("vel"), QStringLiteral("100")).toInt();
				notes.push_back(n);
			}
			const uint32_t layerId = addMidiLayerDirect(lid, std::move(notes), me.attribute(QStringLiteral("name")));
			if (layerId != 0 && me.attribute(QStringLiteral("muted"), QStringLiteral("0")).toInt() != 0)
			{
				setLayerMuted(lid, layerId, true);
			}
		}

		// Start restored loops cleanly stopped (ready to launch)
		stopLoop(lid);
	}

	resolveInstrumentTargets();
	emit deckChanged();
}

void LoopDeckEngine::resolveInstrumentTargets()
{
	std::lock_guard<std::mutex> lock(m_mutex);
	for (auto& s : m_slots)
	{
		if (s && s->cfg.kind == LoopKind::Midi && !s->cfg.instrumentTrack && !s->cfg.instrumentTrackName.isEmpty())
		{
			s->cfg.instrumentTrack = findInstrumentTrackByName(s->cfg.instrumentTrackName);
		}
	}
}

} // namespace lmms
