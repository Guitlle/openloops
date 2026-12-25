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
#include <chrono>
#include <cmath>
#include <numbers>
#include <sndfile.h>

#include "AudioEngine.h"
#include "AudioRecorder.h"
#include "ConfigManager.h"
#include "Engine.h"
#include "InstrumentTrack.h"
#include "InteractionModeManager.h"
#include "LoopStateClip.h"
#include "LoopStateTrack.h"
#include "MidiClip.h"
#include "Mixer.h"
#include "Note.h"
#include "PathUtil.h"
#include "PatternClip.h"
#include "PatternStore.h"
#include "PatternTrack.h"
#include "ProjectJournal.h"
#include "SampleClip.h"
#include "SampleTrack.h"
#include "Song.h"

namespace lmms
{

namespace
{

constexpr double kMinLoopBeats = 0.25;
constexpr double kMaxLoopBeats = 512.0; // Supports 64+ bar loops even in wide time signatures
constexpr double kEpsilonBeats = 1e-6;

inline double wrapPositive(double val, double period) noexcept
{
	if (period <= 1e-9) { return 0.0; }
	double r = std::fmod(val, period);
	if (r < 0.0) { r += period; }
	return r;
}

int64_t monotonicMs() noexcept
{
	return std::chrono::duration_cast<std::chrono::milliseconds>(
		std::chrono::steady_clock::now().time_since_epoch()).count();
}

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

LoopDeckEngine::LoopDeckEngine(f_cnt_t framesPerPeriod, QObject* parent)
	: QObject(parent)
{
	const f_cnt_t initFrames = (framesPerPeriod > 0)
		? framesPerPeriod
		: ((Engine::audioEngine() && Engine::audioEngine()->framesPerPeriod() > 0)
			? Engine::audioEngine()->framesPerPeriod()
			: 256);
	m_rtMixScratch = std::make_unique<AudioBuffer>(initFrames, DEFAULT_CHANNELS);
	m_washSendScratch.assign(std::max<size_t>(4096, static_cast<size_t>(initFrames)), SampleFrame{0.0f, 0.0f});
	m_flowPreviewPlayingNotes.reserve(64);
	m_timelinePlayingNotes.reserve(64);
}

LoopDeckEngine::~LoopDeckEngine()
{
	m_active.store(false, std::memory_order_release);
}

void LoopDeckEngine::setFramesPerPeriod(f_cnt_t framesPerPeriod)
{
	if (framesPerPeriod <= 0) { return; }
	std::lock_guard<std::mutex> lock(m_mutex);
	if (!m_rtMixScratch || m_rtMixScratch->frames() != framesPerPeriod)
	{
		m_rtMixScratch = std::make_unique<AudioBuffer>(framesPerPeriod, DEFAULT_CHANNELS);
	}
	if (m_washSendScratch.size() < static_cast<size_t>(framesPerPeriod))
	{
		m_washSendScratch.assign(static_cast<size_t>(framesPerPeriod), SampleFrame{0.0f, 0.0f});
	}
}

void LoopDeckEngine::detachInstrumentTrack(InstrumentTrack* rawTrack)
{
	if (!rawTrack) { return; }
	bool touched = false;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		for (auto& s : m_slots)
		{
			if (s && s->cfg.instrumentTrack.data() == rawTrack)
			{
				s->cfg.instrumentTrack.clear();
				s->playingMidiNotes.clear();
				touched = true;
			}
		}
		if (m_flowPreviewTrack.data() == rawTrack)
		{
			m_flowPreviewTrack.clear();
			m_flowPreviewPlayingNotes.clear();
		}
		m_timelinePlayingNotes.erase(
			std::remove_if(m_timelinePlayingNotes.begin(), m_timelinePlayingNotes.end(),
				[rawTrack](const TimelinePlayingNote& n) { return n.track == rawTrack; }),
			m_timelinePlayingNotes.end());
		m_timelineHasActiveMidi.store(!m_timelinePlayingNotes.empty(), std::memory_order_relaxed);
		size_t bypassCount = m_soloBypassedCount.load(std::memory_order_relaxed);
		for (size_t i = 0; i < bypassCount; )
		{
			if (m_soloBypassedTracks[i] == rawTrack)
			{
				m_soloBypassedTracks[i] = m_soloBypassedTracks[bypassCount - 1];
				m_soloBypassedTracks[bypassCount - 1] = nullptr;
				--bypassCount;
			}
			else
			{
				++i;
			}
		}
		m_soloBypassedCount.store(bypassCount, std::memory_order_relaxed);
		rawTrack->setLoopStateSoloBypass(false);
	}
	if (touched) { emit deckChanged(); }
}

void LoopDeckEngine::watchInstrumentTrack(InstrumentTrack* track)
{
	if (!track) { return; }
	disconnect(track, &QObject::destroyed, this, nullptr);
	connect(track, &QObject::destroyed, this, [this, rawTrack = track]() {
		detachInstrumentTrack(rawTrack);
	}, Qt::DirectConnection);
}

void LoopDeckEngine::setDeckOpen(bool open) noexcept
{
	m_deckOpen.store(open, std::memory_order_release);
	if (open)
	{
		if (AudioEngine* ae = Engine::audioEngine())
		{
			if (AudioRecorder* rec = ae->audioRecorder(); rec && !rec->isRetroCaptureEnabled())
			{
				rec->setRetroCaptureEnabled(true);
			}
		}
	}
	std::lock_guard<std::mutex> lock(m_mutex);
	refreshActiveFlagLocked();
}

void LoopDeckEngine::setQuantizeMode(LoopQuantizeMode mode)
{
	m_quantizeMode.store(static_cast<int>(mode), std::memory_order_relaxed);
	emit deckChanged();
}

void LoopDeckEngine::setCaptureMode(LoopCaptureMode mode)
{
	m_captureMode.store(static_cast<int>(mode), std::memory_order_relaxed);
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
	if (!running)
	{
		m_clickEnv = 0.0f;
		m_beatFlash.store(0.0f, std::memory_order_relaxed);
	}
	emit deckChanged();
}

void LoopDeckEngine::syncSlotPhaseToMasterLocked(LoopSlot& slot, double masterBeatNow) noexcept
{
	const double lenBeats = std::max(kMinLoopBeats, slot.cfg.lengthBeats);
	const double phaseB = wrapPositive(masterBeatNow, lenBeats);
	slot.phaseBeats = phaseB;
	slot.prevPhaseBeats = phaseB;
	if (!slot.audioLayers.empty() && slot.audioLayers.front().samples && !slot.audioLayers.front().samples->empty())
	{
		const double baseLen = static_cast<double>(slot.audioLayers.front().samples->size());
		slot.audioReadPos = (phaseB / lenBeats) * baseLen;
		slot.telPhase.store(static_cast<float>(std::clamp(slot.audioReadPos / baseLen, 0.0, 1.0)), std::memory_order_relaxed);
	}
	else
	{
		slot.audioReadPos = 0.0;
		slot.telPhase.store(static_cast<float>(std::clamp(phaseB / lenBeats, 0.0, 1.0)), std::memory_order_relaxed);
	}
}

void LoopDeckEngine::playAllLoops()
{
	if (Song* song = Engine::getSong(); song && song->isPlaying())
	{
		song->stop();
	}
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		m_running.store(true, std::memory_order_release);
		const double nowBeat = m_masterBeat.load(std::memory_order_relaxed);
		bool anyUnmutedPopulated = false;
		for (const auto& s : m_slots)
		{
			if (!s) { continue; }
			const bool hasLayers = !s->audioLayers.empty() || !s->midiLayers.empty() || !s->patternLayers.empty();
			if (hasLayers && s->state != LoopTransportState::Muted)
			{
				anyUnmutedPopulated = true;
				break;
			}
		}
		for (auto& s : m_slots)
		{
			if (!s) { continue; }
			const bool hasLayers = !s->audioLayers.empty() || !s->midiLayers.empty() || !s->patternLayers.empty();
			if (!hasLayers) { continue; }
			const bool shouldStart = (s->state == LoopTransportState::Stopped)
				|| (!anyUnmutedPopulated && s->state == LoopTransportState::Muted);
			if (shouldStart)
			{
				syncSlotPhaseToMasterLocked(*s, nowBeat);
				s->state = LoopTransportState::Playing;
				s->pending = LoopPendingAction::None;
				s->pendingTriggerBeat = -1.0;
				s->telState.store(static_cast<int>(LoopTransportState::Playing), std::memory_order_relaxed);
				s->telPending.store(static_cast<int>(LoopPendingAction::None), std::memory_order_relaxed);
			}
		}
		refreshActiveFlagLocked();
	}
	emit deckChanged();
}

void LoopDeckEngine::stopAllLoops()
{
	bool anyChanged = false;
	bool hadQueuedState = false;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		const double nowBeat = m_masterBeat.load(std::memory_order_relaxed);
		if (m_running.exchange(false, std::memory_order_acq_rel))
		{
			anyChanged = true;
		}
		if (m_queuedStateId.exchange(0, std::memory_order_relaxed) != 0)
		{
			hadQueuedState = true;
			anyChanged = true;
		}
		m_queuedStateTriggerBeat = -1.0;
		m_beatsUntilQueuedState.store(0.0f, std::memory_order_relaxed);
		for (auto& s : m_slots)
		{
			if (!s) { continue; }
			const bool hasLayers = !s->audioLayers.empty() || !s->midiLayers.empty() || !s->patternLayers.empty();
			const LoopTransportState targetState = !hasLayers
				? LoopTransportState::Empty
				: (s->state == LoopTransportState::Muted ? LoopTransportState::Muted : LoopTransportState::Stopped);
			if (s->state != targetState || s->pending != LoopPendingAction::None)
			{
				anyChanged = true;
			}
			silencePlayingMidiNotesRT(*s);
			closeOpenPrintSegmentLocked(*s, nowBeat);
			s->state = targetState;
			s->pending = LoopPendingAction::None;
			s->pendingTriggerBeat = -1.0;
			s->phaseBeats = 0.0;
			s->prevPhaseBeats = 0.0;
			s->audioReadPos = 0.0;
			s->telPhase.store(0.0f, std::memory_order_relaxed);
			s->telPeak.store(0.0f, std::memory_order_relaxed);
			s->telState.store(static_cast<int>(s->state), std::memory_order_relaxed);
			s->telPending.store(static_cast<int>(LoopPendingAction::None), std::memory_order_relaxed);
		}
		refreshActiveFlagLocked();
	}
	if (hadQueuedState)
	{
		emit statesChanged();
	}
	if (anyChanged)
	{
		emit deckChanged();
	}
}

void LoopDeckEngine::syncAllLoopsPhase()
{
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		const double nowBeat = m_masterBeat.load(std::memory_order_relaxed);
		for (auto& s : m_slots)
		{
			if (!s) { continue; }
			if (s->state == LoopTransportState::Playing || s->state == LoopTransportState::Muted)
			{
				silencePlayingMidiNotesRT(*s);
				syncSlotPhaseToMasterLocked(*s, nowBeat);
			}
		}
	}
	emit deckChanged();
}

void LoopDeckEngine::setTempoBpm(double bpm)
{
	const double clamped = std::clamp(bpm, 30.0, 300.0);
	m_lastBpm.store(clamped, std::memory_order_relaxed);
	if (Song* song = Engine::getSong())
	{
		song->tempoModel().setValue(static_cast<int>(std::lround(clamped)));
	}
}

double LoopDeckEngine::tempoBpm() const noexcept
{
	if (Song* song = Engine::getSong())
	{
		const double t = static_cast<double>(song->getTempo());
		if (t > 0.0) { return t; }
	}
	return m_lastBpm.load(std::memory_order_relaxed);
}

void LoopDeckEngine::setMetronomeEnabled(bool enabled)
{
	const bool prev = m_metronomeEnabled.exchange(enabled, std::memory_order_release);
	if (enabled && !m_running.load(std::memory_order_relaxed))
	{
		m_running.store(true, std::memory_order_release);
	}
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		refreshActiveFlagLocked();
	}
	if (prev != enabled)
	{
		emit metronomeChanged(enabled);
	}
}

void LoopDeckEngine::setMetronomeGain(float gain)
{
	m_metronomeGain.store(std::clamp(gain, 0.0f, 1.5f), std::memory_order_relaxed);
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
	bool any = m_deckOpen.load(std::memory_order_relaxed)
		|| m_metronomeEnabled.load(std::memory_order_relaxed)
		|| m_flowPreviewActive.load(std::memory_order_relaxed)
		|| !m_slots.empty();
	m_active.store(any, std::memory_order_release);
}

void LoopDeckEngine::refreshMidiInterestLocked() noexcept
{
	const bool interest = m_midiLearnActive.load(std::memory_order_relaxed) || !m_midiBindings.empty();
	m_hasMidiInterest.store(interest, std::memory_order_release);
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
	InstrumentTrack* boundTrack = nullptr;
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
				: (kind == LoopKind::Pattern
					? QStringLiteral("Pattern %1").arg(m_slots.size() + 1)
					: QStringLiteral("MIDI %1").arg(m_slots.size() + 1)))
			: name;
		slot->cfg.lengthBeats = std::clamp(lengthBeats, kMinLoopBeats, kMaxLoopBeats);
		slot->cfg.stepsPerCycle = std::clamp(static_cast<int>(std::lround(slot->cfg.lengthBeats * 4.0)), 2, 64);
		slot->cfg.mixerChannel = std::max(0, mixerChannel);
		if (midiTarget)
		{
			slot->cfg.instrumentTrack = midiTarget;
			slot->cfg.instrumentTrackName = midiTarget->name();
			boundTrack = midiTarget;
		}
		else if (kind == LoopKind::Midi && Engine::getSong())
		{
			for (Track* t : Engine::getSong()->tracks())
			{
				if (t && t->type() == Track::Type::Instrument)
				{
					boundTrack = static_cast<InstrumentTrack*>(t);
					slot->cfg.instrumentTrack = boundTrack;
					slot->cfg.instrumentTrackName = t->name();
					break;
				}
			}
		}
		slot->telLengthBeats.store(slot->cfg.lengthBeats, std::memory_order_relaxed);
		slot->playingMidiNotes.reserve(128);
		{
			std::lock_guard<std::mutex> telLock(m_telMapMutex);
			m_telSlotMap.emplace_back(id, slot.get());
		}
		m_slots.push_back(std::move(slot));
		refreshActiveFlagLocked();
	}
	watchInstrumentTrack(boundTrack);
	emit deckChanged();
	return id;
}

bool LoopDeckEngine::removeLoop(uint32_t loopId)
{
	bool removed = false;
	bool learnCanceled = false;
	bool bindingsChanged = false;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		for (auto it = m_slots.begin(); it != m_slots.end(); ++it)
		{
			if ((*it)->cfg.id == loopId)
			{
				silencePlayingMidiNotesRT(**it);
				closeOpenPrintSegmentLocked(**it, m_masterBeat.load(std::memory_order_relaxed));
				{
					std::lock_guard<std::mutex> telLock(m_telMapMutex);
					std::erase_if(m_telSlotMap, [loopId](const auto& p) { return p.first == loopId; });
				}
				m_slots.erase(it);
				removed = true;
				break;
			}
		}
		if (removed)
		{
			if (m_midiLearnActive && m_midiLearnTargetId == loopId)
			{
				m_midiLearnActive = false;
				m_midiLearnTargetId = 0;
				learnCanceled = true;
			}
			const size_t beforeCount = m_midiBindings.size();
			std::erase_if(m_midiBindings, [loopId](const LoopMidiBinding& b) {
				return b.targetId == loopId;
			});
			bindingsChanged = (m_midiBindings.size() != beforeCount);
			refreshMidiInterestLocked();
		}
		refreshActiveFlagLocked();
	}
	if (learnCanceled) { emit midiLearnChanged(false, QString()); }
	if (bindingsChanged) { emit midiBindingsChanged(); }
	if (removed) { emit deckChanged(); }
	return removed;
}

void LoopDeckEngine::clearDeckStateOnly()
{
	std::vector<std::pair<QPointer<InstrumentTrack>, int>> oldTimelineNotes;
	QPointer<InstrumentTrack> oldFlowTrack;
	std::vector<int> oldFlowKeys;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		for (auto& s : m_slots)
		{
			if (s && !s->playingMidiNotes.empty())
			{
				if (InstrumentTrack* tr = s->cfg.instrumentTrack.data())
				{
					for (const auto& n : s->playingMidiNotes)
					{
						oldTimelineNotes.emplace_back(tr, n.key);
					}
				}
				s->playingMidiNotes.clear();
			}
		}
		{
			std::lock_guard<std::mutex> telLock(m_telMapMutex);
			m_telSlotMap.clear();
		}
		m_slots.clear();
		m_states.clear();
		m_loadedStateIdMap.clear();
		m_activeStateId.store(0, std::memory_order_relaxed);
		m_queuedStateId.store(0, std::memory_order_relaxed);
		m_queuedStateTriggerBeat = -1.0;
		m_beatsUntilQueuedState.store(0.0f, std::memory_order_relaxed);
		m_pendingStateUiRefresh.store(false, std::memory_order_relaxed);
		m_momentaryFill.store(false, std::memory_order_relaxed);
		m_momentaryWash.store(false, std::memory_order_relaxed);
		m_momentaryTapeStop.store(false, std::memory_order_relaxed);
		m_tapeSpeedCurrent = 1.0f;
		m_tapeSpeedTelemetry.store(1.0f, std::memory_order_relaxed);
		m_washWetEnv = 0.0f;
		m_washLpL = 0.0f;
		m_washLpR = 0.0f;
		std::fill(m_washDelayBuf.begin(), m_washDelayBuf.end(), SampleFrame{0.0f, 0.0f});
		m_midiBindings.clear();
		m_pedalStates.clear();
		m_midiLearnActive.store(false, std::memory_order_relaxed);
		m_printSegments.clear();
		m_printingToSong.store(false, std::memory_order_relaxed);
		m_masterBeat.store(0.0, std::memory_order_relaxed);
		if (!m_flowPreviewPlayingNotes.empty())
		{
			oldFlowTrack = m_flowPreviewTrack;
			oldFlowKeys.reserve(m_flowPreviewPlayingNotes.size());
			for (const auto& n : m_flowPreviewPlayingNotes) { oldFlowKeys.push_back(n.key); }
			m_flowPreviewPlayingNotes.clear();
		}
		if (!m_timelinePlayingNotes.empty())
		{
			oldTimelineNotes.reserve(oldTimelineNotes.size() + m_timelinePlayingNotes.size());
			for (const auto& n : m_timelinePlayingNotes)
			{
				if (n.track) { oldTimelineNotes.emplace_back(n.track, n.key); }
			}
			m_timelinePlayingNotes.clear();
			m_timelineHasActiveMidi.store(false, std::memory_order_relaxed);
		}
		m_retroMidiRing.clear();
		m_blockPrevBeat = 0.0;
		m_blockDeltaBeats = 0.0;
		m_running.store(true, std::memory_order_release);
		m_lastClickBeatIdx = -1;
		m_clickEnv = 0.0f;
		m_metronomeEnabled.store(false, std::memory_order_release);
		m_currentBeatInBar.store(0, std::memory_order_relaxed);
		m_beatFlash.store(0.0f, std::memory_order_relaxed);
		clearSoloBypassedTracksRT();
		m_timelineSliceCount.store(0, std::memory_order_relaxed);
		m_timelineDriving.store(false, std::memory_order_relaxed);
		m_prevTimelineCursorCount = 0;
		m_flowPreviewActive.store(false, std::memory_order_release);
		m_flowPreviewPhaseTel.store(0.0f, std::memory_order_relaxed);
		m_flowPreviewAudio.reset();
		m_flowPreviewMidi.clear();
		m_flowPreviewTrack.clear();
		m_flowPreviewSnap = FlowSnapshot{};
		refreshActiveFlagLocked();
		refreshMidiInterestLocked();
	}
	if (InstrumentTrack* tr = oldFlowTrack.data())
	{
		for (int key : oldFlowKeys)
		{
			tr->processInEvent(MidiEvent(MidiNoteOff, 0, key, 0, nullptr, MidiEvent::Source::Internal));
		}
	}
	for (const auto& [trPtr, key] : oldTimelineNotes)
	{
		if (InstrumentTrack* tr = trPtr.data())
		{
			tr->processInEvent(MidiEvent(MidiNoteOff, 0, key, 0, nullptr, MidiEvent::Source::Internal));
		}
	}
	{
		std::lock_guard<std::mutex> cLock(m_commitMutex);
		m_pendingAudioCommits.clear();
		m_pendingMidiCommits.clear();
		m_pendingRetroCommits.clear();
		m_pendingMidiControlEvents.clear();
		m_hasPendingMainEvents.store(false, std::memory_order_release);
	}
}

void LoopDeckEngine::clearAll()
{
	clearDeckStateOnly();
	LoopStateTrack::removeAllFromSong(Engine::getSong());
	emit midiLearnChanged(false, QString());
	emit momentaryChanged(0, false);
	emit momentaryChanged(1, false);
	emit momentaryChanged(2, false);
	emit printToSongChanged(false);
	emit flowPreviewChanged(false);
	emit metronomeChanged(false);
	emit statesChanged();
	emit midiBindingsChanged();
	emit deckChanged();
}

bool LoopDeckEngine::isDeckPlayingLocked() const noexcept
{
	if (!m_running.load(std::memory_order_relaxed)) { return false; }
	for (const auto& s : m_slots)
	{
		if (!s) { continue; }
		if (s->state == LoopTransportState::Playing
			|| s->state == LoopTransportState::Overdubbing
			|| s->state == LoopTransportState::Recording)
		{
			return true;
		}
	}
	return false;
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
	InstrumentTrack* boundTrack = nullptr;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		LoopSlot* s = findSlotLocked(loopId);
		if (!s) { return false; }
		s->cfg.name = cfg.name;
		s->cfg.mixerChannel = std::max(0, cfg.mixerChannel);
		s->cfg.instrumentTrack = cfg.instrumentTrack;
		s->cfg.instrumentTrackName = cfg.instrumentTrack ? cfg.instrumentTrack->name() : cfg.instrumentTrackName;
		boundTrack = cfg.instrumentTrack.data();
		s->cfg.lengthBeats = std::clamp(cfg.lengthBeats, kMinLoopBeats, kMaxLoopBeats);
		s->cfg.autoLength = cfg.autoLength;
		s->cfg.stepsPerCycle = std::clamp(cfg.stepsPerCycle, 2, 64);
		s->cfg.phaseOffsetBeats = wrapPositive(cfg.phaseOffsetBeats, s->cfg.lengthBeats);
		s->cfg.gain = std::clamp(cfg.gain, 0.0f, 2.0f);
		s->cfg.reversed = cfg.reversed;
		s->cfg.speedRatio = std::clamp(cfg.speedRatio, 0.25f, 4.0f);
		s->cfg.gateEnabled = cfg.gateEnabled;
		s->cfg.gateSteps = std::clamp(cfg.gateSteps, 2, 16);
		s->cfg.gatePulses = std::clamp(cfg.gatePulses, 1, s->cfg.gateSteps);
		s->cfg.gateRotation = std::clamp(cfg.gateRotation, 0, s->cfg.gateSteps - 1);
		s->cfg.gateDepth = std::clamp(cfg.gateDepth, 0.0f, 1.0f);
		s->telLengthBeats.store(s->cfg.lengthBeats, std::memory_order_relaxed);
		s->telPhaseOffsetFrac.store(
			static_cast<float>(wrapPositive(s->cfg.phaseOffsetBeats, s->cfg.lengthBeats) / std::max(kMinLoopBeats, s->cfg.lengthBeats)),
			std::memory_order_relaxed);
	}
	watchInstrumentTrack(boundTrack);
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

bool LoopDeckEngine::getPatternLayers(uint32_t loopId, std::vector<PatternLoopLayer>& outLayers) const
{
	std::lock_guard<std::mutex> lock(m_mutex);
	const LoopSlot* s = findSlotLocked(loopId);
	if (!s) { return false; }
	outLayers = s->patternLayers;
	return true;
}

std::vector<PatternTrack*> LoopDeckEngine::availablePatternTracks()
{
	std::vector<PatternTrack*> out;
	if (Song* song = Engine::getSong())
	{
		for (Track* t : song->tracks())
		{
			if (auto* pt = dynamic_cast<PatternTrack*>(t))
			{
				out.push_back(pt);
			}
		}
	}
	return out;
}

uint32_t LoopDeckEngine::addPatternLayer(uint32_t loopId, PatternTrack* patternTrack, const QString& layerName)
{
	if (!patternTrack) { return 0; }
	uint32_t layerId = 0;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		LoopSlot* s = findSlotLocked(loopId);
		if (!s || s->cfg.kind != LoopKind::Pattern || s->patternLayers.size() >= kMaxLayersPerLoop)
		{
			return 0;
		}
		const int patIdx = patternTrack->patternIndex();
		const bool wasEmpty = s->patternLayers.empty();
		if (wasEmpty)
		{
			if (PatternStore* ps = Engine::patternStore())
			{
				const bar_t patBars = std::max<bar_t>(1, ps->lengthOfPattern(patIdx));
				const double patBeats = static_cast<double>(patBars) * static_cast<double>(beatsPerBar());
				s->cfg.lengthBeats = std::clamp(patBeats, kMinLoopBeats, kMaxLoopBeats);
				s->cfg.stepsPerCycle = std::clamp(static_cast<int>(std::lround(s->cfg.lengthBeats * 4.0)), 2, 64);
				s->telLengthBeats.store(s->cfg.lengthBeats, std::memory_order_relaxed);
			}
		}

		layerId = m_nextLayerId++;
		PatternLoopLayer layer;
		layer.id = layerId;
		layer.name = layerName.isEmpty() ? patternTrack->name() : layerName;
		layer.patternName = patternTrack->name();
		layer.patternIndex = patIdx;
		layer.patternTrack = patternTrack;
		s->patternLayers.push_back(std::move(layer));
		s->telLayerCount.store(static_cast<int>(s->patternLayers.size()), std::memory_order_relaxed);

		if (s->state == LoopTransportState::Empty || s->state == LoopTransportState::Stopped)
		{
			s->state = LoopTransportState::Playing;
			syncSlotPhaseToMasterLocked(*s, m_masterBeat.load(std::memory_order_relaxed));
			s->telState.store(static_cast<int>(LoopTransportState::Playing), std::memory_order_relaxed);
		}
		refreshActiveFlagLocked();
	}
	emit deckChanged();
	return layerId;
}

LoopSlotTelemetry LoopDeckEngine::telemetry(uint32_t loopId) const noexcept
{
	LoopSlotTelemetry t;
	std::lock_guard<std::mutex> telLock(m_telMapMutex);
	const LoopSlot* s = nullptr;
	for (const auto& entry : m_telSlotMap)
	{
		if (entry.first == loopId)
		{
			s = entry.second;
			break;
		}
	}
	if (!s) { return t; }
	t.phase = s->telPhase.load(std::memory_order_relaxed);
	t.phaseOffsetFrac = s->telPhaseOffsetFrac.load(std::memory_order_relaxed);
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
	if (Song* song = Engine::getSong(); song && song->isPlaying())
	{
		song->stop();
	}

	bool doImmediateRetroCommit = false;
	double retroStartBeat = 0.0;
	double retroEndBeat = 0.0;
	uint64_t retroEndAudioFrame = 0;
	double retroBpm = 120.0;
	sample_rate_t retroSr = 48000;
	QString retroLabel;

	{
		std::lock_guard<std::mutex> lock(m_mutex);
		LoopSlot* s = findSlotLocked(loopId);
		if (!s) { return false; }

		const double nowBeat = m_masterBeat.load(std::memory_order_relaxed);
		const sample_rate_t sr = m_lastSampleRate.load(std::memory_order_relaxed);
		const double bpm = m_lastBpm.load(std::memory_order_relaxed);
		const LoopCaptureMode capMode = captureMode();
		const double lenBeats = std::max(kMinLoopBeats, s->cfg.lengthBeats);
		const bool isFirstFreeLoop = (clockMode() == LoopClockMode::FreeFirstLoopSetsBpm)
			&& std::none_of(m_slots.begin(), m_slots.end(), [](const auto& other) {
				return other && (!other->audioLayers.empty() || !other->midiLayers.empty() || !other->patternLayers.empty());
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

		auto computeAudioEndFrame = [&](double beatsAgo) -> uint64_t {
			AudioRecorder* rec = Engine::audioEngine() ? Engine::audioEngine()->audioRecorder() : nullptr;
			if (!rec) { return 0; }
			const uint64_t writePos = rec->retroWritePos();
			const sample_rate_t inSr = (Engine::audioEngine()->inputSampleRate() > 0)
				? Engine::audioEngine()->inputSampleRate()
				: sr;
			const double framesPerBeat = (60.0 / std::max(20.0, bpm)) * static_cast<double>(inSr);
			const uint64_t offsetFrames = static_cast<uint64_t>(std::max<int64_t>(0, std::llround(beatsAgo * framesPerBeat)));
			return (writePos > offsetFrames) ? (writePos - offsetFrames) : 0;
		};

		switch (s->state)
		{
			case LoopTransportState::Empty:
			{
				if (s->cfg.kind == LoopKind::Pattern)
				{
					emit statusMessage(tr("Add a Pattern layer to '%1' first").arg(s->cfg.name));
					return false;
				}
				if (capMode == LoopCaptureMode::RetroPrevCycle)
				{
					doImmediateRetroCommit = true;
					retroEndBeat = nowBeat;
					retroStartBeat = nowBeat - lenBeats;
					retroEndAudioFrame = computeAudioEndFrame(0.0);
					retroBpm = bpm;
					retroSr = sr;
					retroLabel = QStringLiteral("Retro T-1");
					break;
				}
				if (capMode == LoopCaptureMode::RetroCurrentCycle && m_running.load(std::memory_order_relaxed) && nowBeat > 0.01)
				{
					if (s->pending == LoopPendingAction::CommitRetroCycle)
					{
						s->pending = LoopPendingAction::None;
						s->pendingTriggerBeat = -1.0;
						s->pendingRetroStartBeat = -1.0;
					}
					else
					{
						const double cycleStart = std::floor(nowBeat / lenBeats) * lenBeats;
						s->pending = LoopPendingAction::CommitRetroCycle;
						s->pendingRetroStartBeat = cycleStart;
						s->pendingTriggerBeat = cycleStart + lenBeats;
					}
					break;
				}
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
				if (s->cfg.kind == LoopKind::Pattern)
				{
					// Clicking a Playing Pattern ring toggles Mute (quantized or immediate)
					if (quantizeMode() == LoopQuantizeMode::Free)
					{
						s->pending = LoopPendingAction::Mute;
						s->pendingTriggerBeat = nowBeat;
						applyPendingActionRT(*s, nowBeat, bpm, sr);
					}
					else
					{
						s->pending = LoopPendingAction::Mute;
						s->pendingTriggerBeat = nextQuantizeBoundaryLocked(*s, nowBeat);
					}
					break;
				}
				const double slotOffset = wrapPositive(s->cfg.phaseOffsetBeats, lenBeats);
				const double audiblePhase = wrapPositive(s->phaseBeats + slotOffset, lenBeats);
				if (capMode == LoopCaptureMode::RetroPrevCycle)
				{
					// Exact previous completed musical cycle T-1: [cycleStart - lenBeats, cycleStart)
					// Aligned to audible Bar 1 (phaseBeats + slotOffset == 0) so Layer 2+ stays locked to Layer 1.
					const double cycleStart = nowBeat - audiblePhase;
					doImmediateRetroCommit = true;
					retroStartBeat = cycleStart - lenBeats;
					retroEndBeat = cycleStart;
					retroEndAudioFrame = computeAudioEndFrame(audiblePhase);
					retroBpm = bpm;
					retroSr = sr;
					retroLabel = QStringLiteral("Retro T-1");
					break;
				}
				if (capMode == LoopCaptureMode::RetroCurrentCycle)
				{
					if (s->pending == LoopPendingAction::CommitRetroCycle)
					{
						// Cancel armed Retro T capture
						s->pending = LoopPendingAction::None;
						s->pendingTriggerBeat = -1.0;
						s->pendingRetroStartBeat = -1.0;
					}
					else
					{
						// Arm commit at the end of the current musical cycle T -> repeats from T+1
						const double cycleStart = nowBeat - audiblePhase;
						s->pending = LoopPendingAction::CommitRetroCycle;
						s->pendingRetroStartBeat = cycleStart;
						s->pendingTriggerBeat = cycleStart + lenBeats;
					}
					break;
				}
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
		if (s->state != LoopTransportState::Empty && s->state != LoopTransportState::Stopped)
		{
			m_running.store(true, std::memory_order_release);
		}
		else if (s->pending != LoopPendingAction::None)
		{
			m_running.store(true, std::memory_order_release);
		}
		refreshActiveFlagLocked();
	}

	if (doImmediateRetroCommit)
	{
		return commitRetrospectiveWindow(
			loopId, retroStartBeat, retroEndBeat, retroEndAudioFrame, retroBpm, retroSr, retroLabel);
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

		if (!isDeckPlayingLocked())
		{
			s->state = (s->state == LoopTransportState::Muted)
				? LoopTransportState::Stopped
				: LoopTransportState::Muted;
			s->pending = LoopPendingAction::None;
			s->pendingTriggerBeat = -1.0;
			s->telState.store(static_cast<int>(s->state), std::memory_order_relaxed);
			s->telPending.store(static_cast<int>(LoopPendingAction::None), std::memory_order_relaxed);
		}
		else
		{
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
	}
	emit loopStateChanged(loopId);
	emit statesChanged();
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
		const bool hasLayers = !s->audioLayers.empty() || !s->midiLayers.empty() || !s->patternLayers.empty();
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
		s->patternLayers.clear();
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
		else if (s->cfg.kind == LoopKind::Pattern && !s->patternLayers.empty())
		{
			s->patternLayers.pop_back();
			changed = true;
		}
		const size_t cnt = (s->cfg.kind == LoopKind::Audio)
			? s->audioLayers.size()
			: ((s->cfg.kind == LoopKind::Pattern) ? s->patternLayers.size() : s->midiLayers.size());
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
		for (auto& l : s->patternLayers)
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
	emit loopStateChanged(loopId);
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
		auto pIt = std::remove_if(s->patternLayers.begin(), s->patternLayers.end(),
			[layerId](const PatternLoopLayer& l) { return l.id == layerId; });
		if (pIt != s->patternLayers.end())
		{
			s->patternLayers.erase(pIt, s->patternLayers.end());
			removed = true;
		}
		const size_t cnt = (s->cfg.kind == LoopKind::Audio)
			? s->audioLayers.size()
			: ((s->cfg.kind == LoopKind::Pattern) ? s->patternLayers.size() : s->midiLayers.size());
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

uint32_t LoopDeckEngine::moveLayerToLoop(uint32_t srcLoopId, uint32_t layerId, uint32_t dstLoopId)
{
	if (srcLoopId == 0 || layerId == 0 || srcLoopId == dstLoopId) { return 0; }

	LoopKind srcKind = LoopKind::Audio;
	double srcLenBeats = 4.0 * static_cast<double>(beatsPerBar());
	int srcMixerCh = 0;
	QPointer<InstrumentTrack> srcInst;
	QString layerName;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		LoopSlot* src = findSlotLocked(srcLoopId);
		if (!src) { return 0; }
		srcKind = src->cfg.kind;
		srcLenBeats = src->cfg.lengthBeats;
		srcMixerCh = src->cfg.mixerChannel;
		srcInst = src->cfg.instrumentTrack;

		bool found = false;
		if (srcKind == LoopKind::Audio)
		{
			for (const auto& al : src->audioLayers)
			{
				if (al.id == layerId) { found = true; layerName = al.name; break; }
			}
		}
		else
		{
			for (const auto& ml : src->midiLayers)
			{
				if (ml.id == layerId) { found = true; layerName = ml.name; break; }
			}
		}
		if (!found) { return 0; }

		if (dstLoopId != 0)
		{
			LoopSlot* dst = findSlotLocked(dstLoopId);
			if (!dst || dst->cfg.kind != srcKind) { return 0; }
			const size_t dstCount = (srcKind == LoopKind::Audio) ? dst->audioLayers.size() : dst->midiLayers.size();
			if (dstCount >= kMaxLayersPerLoop) { return 0; }
		}
	}

	uint32_t resolvedDstId = dstLoopId;
	if (resolvedDstId == 0)
	{
		const QString newName = layerName.isEmpty() ? QString() : layerName;
		resolvedDstId = addLoop(srcKind, newName, srcLenBeats, srcMixerCh, srcInst.data());
		if (resolvedDstId == 0) { return 0; }
	}

	bool statesUpdated = false;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		LoopSlot* src = findSlotLocked(srcLoopId);
		LoopSlot* dst = findSlotLocked(resolvedDstId);
		if (!src || !dst || src->cfg.kind != dst->cfg.kind) { return 0; }

		const bool dstWasEmpty = (srcKind == LoopKind::Audio) ? dst->audioLayers.empty() : dst->midiLayers.empty();
		const LoopTransportState srcState = src->state;
		const double nowBeat = m_masterBeat.load(std::memory_order_relaxed);

		if (srcKind == LoopKind::Audio)
		{
			auto it = std::find_if(src->audioLayers.begin(), src->audioLayers.end(),
				[layerId](const AudioLoopLayer& l) { return l.id == layerId; });
			if (it == src->audioLayers.end()) { return 0; }
			AudioLoopLayer moved = std::move(*it);
			src->audioLayers.erase(it);
			dst->audioLayers.push_back(std::move(moved));
			if (dstWasEmpty)
			{
				dst->cfg.lengthBeats = src->cfg.lengthBeats;
				dst->cfg.stepsPerCycle = src->cfg.stepsPerCycle;
				dst->cfg.phaseOffsetBeats = src->cfg.phaseOffsetBeats;
				dst->telLengthBeats.store(dst->cfg.lengthBeats, std::memory_order_relaxed);
				dst->telPhaseOffsetFrac.store(
					static_cast<float>(wrapPositive(dst->cfg.phaseOffsetBeats, dst->cfg.lengthBeats) / std::max(kMinLoopBeats, dst->cfg.lengthBeats)),
					std::memory_order_relaxed);
			}
		}
		else
		{
			auto it = std::find_if(src->midiLayers.begin(), src->midiLayers.end(),
				[layerId](const MidiLoopLayer& l) { return l.id == layerId; });
			if (it == src->midiLayers.end()) { return 0; }
			MidiLoopLayer moved = std::move(*it);
			src->midiLayers.erase(it);
			dst->midiLayers.push_back(std::move(moved));
			if (dstWasEmpty)
			{
				dst->cfg.lengthBeats = src->cfg.lengthBeats;
				dst->cfg.stepsPerCycle = src->cfg.stepsPerCycle;
				dst->cfg.phaseOffsetBeats = src->cfg.phaseOffsetBeats;
				dst->telLengthBeats.store(dst->cfg.lengthBeats, std::memory_order_relaxed);
				dst->telPhaseOffsetFrac.store(
					static_cast<float>(wrapPositive(dst->cfg.phaseOffsetBeats, dst->cfg.lengthBeats) / std::max(kMinLoopBeats, dst->cfg.lengthBeats)),
					std::memory_order_relaxed);
			}
		}

		const size_t srcCnt = (srcKind == LoopKind::Audio) ? src->audioLayers.size() : src->midiLayers.size();
		src->telLayerCount.store(static_cast<int>(srcCnt), std::memory_order_relaxed);
		if (srcCnt == 0)
		{
			silencePlayingMidiNotesRT(*src);
			src->state = LoopTransportState::Empty;
			src->phaseBeats = 0.0;
			src->audioReadPos = 0.0;
			src->telState.store(static_cast<int>(LoopTransportState::Empty), std::memory_order_relaxed);
		}

		const size_t dstCnt = (srcKind == LoopKind::Audio) ? dst->audioLayers.size() : dst->midiLayers.size();
		dst->telLayerCount.store(static_cast<int>(dstCnt), std::memory_order_relaxed);
		if (dstWasEmpty && (srcState == LoopTransportState::Playing || srcState == LoopTransportState::Muted))
		{
			syncSlotPhaseToMasterLocked(*dst, nowBeat);
			dst->state = srcState;
			dst->telState.store(static_cast<int>(srcState), std::memory_order_relaxed);
		}

		// Migrate any LoopDeckState snapshots referencing (srcLoopId, layerId) to (resolvedDstId, layerId)
		for (auto& st : m_states)
		{
			LoopLayerSnapshot migratedLayer{};
			bool foundInState = false;
			bool srcWasActive = false;
			bool srcWasStopped = false;
			for (auto& le : st.loops)
			{
				if (le.loopId == srcLoopId)
				{
					srcWasActive = le.active;
					srcWasStopped = le.stopped;
					for (auto lit = le.layers.begin(); lit != le.layers.end(); ++lit)
					{
						if (lit->layerId == layerId)
						{
							migratedLayer = *lit;
							le.layers.erase(lit);
							foundInState = true;
							break;
						}
					}
					break;
				}
			}
			if (foundInState)
			{
				LoopEntrySnapshot* dstEntry = nullptr;
				for (auto& le : st.loops)
				{
					if (le.loopId == resolvedDstId) { dstEntry = &le; break; }
				}
				if (!dstEntry)
				{
					LoopEntrySnapshot created;
					created.loopId = resolvedDstId;
					created.active = srcWasActive;
					created.stopped = srcWasStopped;
					created.reversed = dst->cfg.reversed;
					created.speedRatio = dst->cfg.speedRatio;
					created.gateEnabled = dst->cfg.gateEnabled;
					st.loops.push_back(std::move(created));
					dstEntry = &st.loops.back();
				}
				else if (dstWasEmpty && srcWasActive && !migratedLayer.muted)
				{
					dstEntry->active = true;
					dstEntry->stopped = false;
				}
				dstEntry->layers.push_back(migratedLayer);
				statesUpdated = true;
			}
		}

		refreshActiveFlagLocked();
		refreshMidiInterestLocked();
	}

	emit deckChanged();
	if (statesUpdated) { emit statesChanged(); }
	emit statusMessage(tr("Moved layer \"%1\" to target loop").arg(layerName));
	return resolvedDstId;
}

bool LoopDeckEngine::setLoopPhaseOffset(uint32_t loopId, double offsetBeats)
{
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		LoopSlot* s = findSlotLocked(loopId);
		if (!s) { return false; }
		const double lenBeats = std::max(kMinLoopBeats, s->cfg.lengthBeats);
		s->cfg.phaseOffsetBeats = wrapPositive(offsetBeats, lenBeats);
		s->telPhaseOffsetFrac.store(static_cast<float>(s->cfg.phaseOffsetBeats / lenBeats), std::memory_order_relaxed);
	}
	emit loopStateChanged(loopId);
	return true;
}

bool LoopDeckEngine::nudgeLoopPhase(uint32_t loopId, double deltaBeats)
{
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		LoopSlot* s = findSlotLocked(loopId);
		if (!s) { return false; }
		const double lenBeats = std::max(kMinLoopBeats, s->cfg.lengthBeats);
		s->cfg.phaseOffsetBeats = wrapPositive(s->cfg.phaseOffsetBeats + deltaBeats, lenBeats);
		s->telPhaseOffsetFrac.store(static_cast<float>(s->cfg.phaseOffsetBeats / lenBeats), std::memory_order_relaxed);
	}
	emit loopStateChanged(loopId);
	return true;
}

bool LoopDeckEngine::setLayerPhaseOffset(uint32_t loopId, uint32_t layerId, double offsetBeats)
{
	bool found = false;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		LoopSlot* s = findSlotLocked(loopId);
		if (!s) { return false; }
		const double lenBeats = std::max(kMinLoopBeats, s->cfg.lengthBeats);
		const double wrapped = wrapPositive(offsetBeats, lenBeats);
		for (auto& al : s->audioLayers)
		{
			if (al.id == layerId)
			{
				al.phaseOffsetBeats = wrapped;
				found = true;
				break;
			}
		}
		if (!found)
		{
			for (auto& ml : s->midiLayers)
			{
				if (ml.id == layerId)
				{
					ml.phaseOffsetBeats = wrapped;
					found = true;
					break;
				}
			}
		}
		if (!found)
		{
			for (auto& pl : s->patternLayers)
			{
				if (pl.id == layerId)
				{
					pl.phaseOffsetBeats = wrapped;
					found = true;
					break;
				}
			}
		}
	}
	if (found) { emit loopStateChanged(loopId); }
	return found;
}

bool LoopDeckEngine::nudgeLayerPhase(uint32_t loopId, uint32_t layerId, double deltaBeats)
{
	bool found = false;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		LoopSlot* s = findSlotLocked(loopId);
		if (!s) { return false; }
		const double lenBeats = std::max(kMinLoopBeats, s->cfg.lengthBeats);
		for (auto& al : s->audioLayers)
		{
			if (al.id == layerId)
			{
				al.phaseOffsetBeats = wrapPositive(al.phaseOffsetBeats + deltaBeats, lenBeats);
				found = true;
				break;
			}
		}
		if (!found)
		{
			for (auto& ml : s->midiLayers)
			{
				if (ml.id == layerId)
				{
					ml.phaseOffsetBeats = wrapPositive(ml.phaseOffsetBeats + deltaBeats, lenBeats);
					found = true;
					break;
				}
			}
		}
		if (!found)
		{
			for (auto& pl : s->patternLayers)
			{
				if (pl.id == layerId)
				{
					pl.phaseOffsetBeats = wrapPositive(pl.phaseOffsetBeats + deltaBeats, lenBeats);
					found = true;
					break;
				}
			}
		}
	}
	if (found) { emit loopStateChanged(loopId); }
	return found;
}

bool LoopDeckEngine::syncLoopPhase(uint32_t loopId)
{
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		LoopSlot* s = findSlotLocked(loopId);
		if (!s) { return false; }
		silencePlayingMidiNotesRT(*s);
		syncSlotPhaseToMasterLocked(*s, m_masterBeat.load(std::memory_order_relaxed));
	}
	emit loopStateChanged(loopId);
	return true;
}

bool LoopDeckEngine::replaceAudioLayerSamples(
	uint32_t loopId,
	uint32_t layerId,
	std::vector<SampleFrame> samples,
	sample_rate_t sr,
	bool saveToDisk)
{
	if (samples.empty()) { return false; }
	const sample_rate_t safeSr = sr > 0 ? sr : 48000;
	auto overview = computeOverview(samples);

	QString wavPath;
	if (saveToDisk)
	{
		wavPath = saveAudioLayerWav(loopId, layerId, samples, safeSr);
	}
	auto sharedBuf = std::make_shared<const std::vector<SampleFrame>>(std::move(samples));

	bool updated = false;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		LoopSlot* s = findSlotLocked(loopId);
		if (!s) { return false; }
		for (size_t i = 0; i < s->audioLayers.size(); ++i)
		{
			auto& al = s->audioLayers[i];
			if (al.id == layerId)
			{
				al.samples = std::move(sharedBuf);
				al.sampleRate = safeSr;
				al.overview = overview;
				if (!wavPath.isEmpty()) { al.wavPath = wavPath; }
				if (i == 0 && !al.samples->empty())
				{
					const double newLen = static_cast<double>(al.samples->size());
					s->audioReadPos = wrapPositive(s->audioReadPos, newLen);
				}
				updated = true;
				break;
			}
		}
	}
	if (updated) { emit deckChanged(); }
	return updated;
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
		// MIDI retrospective commit from lock-free seqlock m_retroMidiRing
		const double nowBeat = m_masterBeat.load(std::memory_order_relaxed);
		const double windowStart = nowBeat - targetBeats;
		const uint64_t w = m_retroMidiRing.writeCount();
		const uint64_t avail = std::min<uint64_t>(w, static_cast<uint64_t>(kRetroMidiCapacity));
		const uint64_t startIdx = w - avail;

		std::vector<ActiveMidiNote> openNotes;
		std::vector<MidiLoopNote> captured;
		for (uint64_t i = 0; i < avail; ++i)
		{
			RetroMidiEvent ev{};
			if (!m_retroMidiRing.tryRead(startIdx + i, ev)) { continue; }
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

bool LoopDeckEngine::commitRetrospectiveWindow(
	uint32_t loopId,
	double windowStartBeat,
	double windowEndBeat,
	uint64_t endRetroAudioFrame,
	double bpm,
	sample_rate_t sr,
	const QString& layerLabel)
{
	LoopSlotConfig cfg;
	if (!getLoopConfig(loopId, cfg)) { return false; }

	const double cycleBeats = std::max(kMinLoopBeats, windowEndBeat - windowStartBeat);
	const double effBpm = (bpm > 10.0)
		? bpm
		: (Engine::getSong() ? static_cast<double>(Engine::getSong()->getTempo()) : m_lastBpm.load(std::memory_order_relaxed));

	if (cfg.kind == LoopKind::Audio)
	{
		AudioRecorder* rec = Engine::audioEngine() ? Engine::audioEngine()->audioRecorder() : nullptr;
		if (!rec) { return false; }

		sample_rate_t effSr = Engine::audioEngine()->inputSampleRate();
		if (effSr <= 0) { effSr = (sr > 0) ? sr : m_lastSampleRate.load(std::memory_order_relaxed); }
		if (effSr <= 0) { effSr = 48000; }

		size_t baseCycleFrames = 0;
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			if (const LoopSlot* s = findSlotLocked(loopId);
				s && !s->audioLayers.empty() && s->audioLayers.front().samples && !s->audioLayers.front().samples->empty())
			{
				baseCycleFrames = s->audioLayers.front().samples->size();
			}
		}

		const double seconds = (cycleBeats / std::max(20.0, effBpm)) * 60.0;
		const size_t calcFrames = std::max<size_t>(256, static_cast<size_t>(std::llround(seconds * static_cast<double>(effSr))));
		const size_t targetFrames = (baseCycleFrames > 0) ? baseCycleFrames : calcFrames;

		const uint64_t endFrame = (endRetroAudioFrame > 0) ? endRetroAudioFrame : rec->retroWritePos();
		if (endFrame == 0)
		{
			emit statusMessage(tr("Retrospective audio buffer is empty"));
			return false;
		}
		const uint64_t startFrame = (endFrame > static_cast<uint64_t>(targetFrames))
			? (endFrame - static_cast<uint64_t>(targetFrames))
			: 0;

		std::vector<SampleFrame> frames;
		sample_rate_t copiedSr = effSr;
		if (!rec->copyRetrospectiveRange(frames, startFrame, endFrame, &copiedSr) || frames.empty())
		{
			emit statusMessage(tr("Retrospective audio buffer has no data for %1").arg(layerLabel));
			return false;
		}

		// Align layer length cleanly to base loop length (or computed cycle length)
		if (frames.size() < targetFrames)
		{
			const size_t pad = targetFrames - frames.size();
			std::vector<SampleFrame> aligned(targetFrames, SampleFrame{0.0f, 0.0f});
			std::copy(frames.begin(), frames.end(), aligned.begin() + static_cast<std::ptrdiff_t>(pad));
			frames = std::move(aligned);
		}
		else if (frames.size() > targetFrames)
		{
			frames.resize(targetFrames);
		}

		// Smooth 5 ms edge crossfade to avoid clicks at loop wrap boundaries
		const size_t fadeFrames = std::min<size_t>(
			static_cast<size_t>(std::max<int>(16, copiedSr * 5 / 1000)),
			frames.size() / 8);
		for (size_t i = 0; i < fadeFrames; ++i)
		{
			const float g = static_cast<float>(i) / static_cast<float>(fadeFrames);
			frames[i][0] *= g;
			frames[i][1] *= g;
			const size_t ri = frames.size() - 1 - i;
			frames[ri][0] *= g;
			frames[ri][1] *= g;
		}

		{
			std::lock_guard<std::mutex> lock(m_mutex);
			if (LoopSlot* s = findSlotLocked(loopId); s && s->audioLayers.empty())
			{
				s->cfg.lengthBeats = cycleBeats;
				s->cfg.stepsPerCycle = std::clamp(static_cast<int>(std::lround(cycleBeats * 4.0)), 2, 64);
				s->telLengthBeats.store(cycleBeats, std::memory_order_relaxed);
			}
		}

		const uint32_t lid = addAudioLayerDirect(loopId, std::move(frames), copiedSr, layerLabel, true);
		if (lid != 0)
		{
			emit statusMessage(tr("Committed %1 audio cycle to %2").arg(layerLabel, cfg.name));
			return true;
		}
		return false;
	}
	else
	{
		const uint64_t w = m_retroMidiRing.writeCount();
		const uint64_t avail = std::min<uint64_t>(w, static_cast<uint64_t>(kRetroMidiCapacity));
		const uint64_t startIdx = w - avail;
		constexpr double kPickupGraceBeats = 0.125;

		std::vector<ActiveMidiNote> openNotes;
		std::vector<MidiLoopNote> captured;
		for (uint64_t i = 0; i < avail; ++i)
		{
			RetroMidiEvent ev{};
			if (!m_retroMidiRing.tryRead(startIdx + i, ev)) { continue; }
			if (ev.beat < windowStartBeat - kPickupGraceBeats || ev.beat > windowEndBeat + 0.01) { continue; }
			if (cfg.instrumentTrack && ev.track && ev.track != cfg.instrumentTrack.data()) { continue; }

			if (ev.isNoteOn)
			{
				if (ev.beat >= windowEndBeat - 1e-4) { continue; }
				const double relStart = std::clamp(ev.beat - windowStartBeat, 0.0, cycleBeats - 1e-4);
				openNotes.push_back({ev.key, ev.velocity, relStart});
			}
			else
			{
				const double relEnd = std::clamp(ev.beat - windowStartBeat, 0.0, cycleBeats);
				for (auto it = openNotes.begin(); it != openNotes.end(); ++it)
				{
					if (it->key == ev.key)
					{
						MidiLoopNote n;
						n.key = it->key;
						n.velocity = it->velocity;
						n.startBeat = it->startBeat;
						n.lengthBeats = std::max(0.0625, relEnd - it->startBeat);
						captured.push_back(n);
						openNotes.erase(it);
						break;
					}
				}
			}
		}

		for (const auto& open : openNotes)
		{
			MidiLoopNote n;
			n.key = open.key;
			n.velocity = open.velocity;
			n.startBeat = open.startBeat;
			n.lengthBeats = std::max(0.0625, cycleBeats - open.startBeat);
			captured.push_back(n);
		}

		if (captured.empty())
		{
			emit statusMessage(tr("No MIDI notes captured in %1").arg(layerLabel));
			return false;
		}

		{
			std::lock_guard<std::mutex> lock(m_mutex);
			if (LoopSlot* s = findSlotLocked(loopId); s && s->midiLayers.empty())
			{
				s->cfg.lengthBeats = cycleBeats;
				s->cfg.stepsPerCycle = std::clamp(static_cast<int>(std::lround(cycleBeats * 4.0)), 2, 64);
				s->telLengthBeats.store(cycleBeats, std::memory_order_relaxed);
			}
		}

		const uint32_t lid = addMidiLayerDirect(loopId, std::move(captured), layerLabel);
		if (lid != 0)
		{
			emit statusMessage(tr("Committed %1 MIDI cycle to %2").arg(layerLabel, cfg.name));
			return true;
		}
		return false;
	}
}

std::vector<FlowMidiNote> LoopDeckEngine::recentFlowMidiNotes(double windowBeats, double* outWindowEndBeat) const
{
	std::vector<FlowMidiNote> notes;
	const double nowBeat = m_masterBeat.load(std::memory_order_relaxed);
	if (outWindowEndBeat) { *outWindowEndBeat = nowBeat; }
	if (windowBeats <= 0.0) { return notes; }

	const double windowStart = nowBeat - windowBeats;
	const uint64_t w = m_retroMidiRing.writeCount();
	const uint64_t avail = std::min<uint64_t>(w, static_cast<uint64_t>(kRetroMidiCapacity));
	const uint64_t startIdx = w - avail;

	struct OpenFlowNote
	{
		int key = 60;
		int velocity = 100;
		double startBeat = 0.0;
		InstrumentTrack* track = nullptr;
	};
	std::vector<OpenFlowNote> openNotes;

	// Build a set of currently-live InstrumentTrack pointers so we never wrap a deleted raw pointer from the RT ring
	std::vector<InstrumentTrack*> liveTracks;
	auto collectLive = [&](TrackContainer* tc) {
		if (!tc) { return; }
		for (Track* t : tc->tracks())
		{
			if (t && t->type() == Track::Type::Instrument)
			{
				liveTracks.push_back(static_cast<InstrumentTrack*>(t));
			}
		}
	};
	collectLive(Engine::getSong());
	collectLive(Engine::patternStore());
	auto resolveLiveTrack = [&](InstrumentTrack* raw) -> InstrumentTrack* {
		if (!raw) { return nullptr; }
		return (std::find(liveTracks.begin(), liveTracks.end(), raw) != liveTracks.end()) ? raw : nullptr;
	};

	for (uint64_t i = 0; i < avail; ++i)
	{
		RetroMidiEvent ev{};
		if (!m_retroMidiRing.tryRead(startIdx + i, ev)) { continue; }
		if (ev.beat < windowStart - 4.0 || ev.beat > nowBeat + 0.01) { continue; }
		if (ev.isNoteOn)
		{
			if (ev.beat >= windowStart - 0.125)
			{
				openNotes.push_back({ev.key, ev.velocity, std::max(windowStart, ev.beat), ev.track});
			}
		}
		else
		{
			for (auto it = openNotes.begin(); it != openNotes.end(); ++it)
			{
				if (it->key == ev.key && (!ev.track || !it->track || it->track == ev.track))
				{
					FlowMidiNote fn;
					fn.key = it->key;
					fn.velocity = it->velocity;
					fn.startBeat = it->startBeat;
					fn.endBeat = std::max(it->startBeat + 0.0625, std::min(nowBeat, ev.beat));
					fn.track = resolveLiveTrack(it->track);
					notes.push_back(fn);
					openNotes.erase(it);
					break;
				}
			}
		}
	}

	for (const auto& open : openNotes)
	{
		FlowMidiNote fn;
		fn.key = open.key;
		fn.velocity = open.velocity;
		fn.startBeat = open.startBeat;
		fn.endBeat = std::max(open.startBeat + 0.0625, nowBeat);
		fn.track = resolveLiveTrack(open.track);
		notes.push_back(fn);
	}
	return notes;
}

FlowSnapshot LoopDeckEngine::captureFlowSnapshot(double windowBars) const
{
	FlowSnapshot snap;
	const double clampedBars = std::clamp(windowBars, 1.0, 64.0);
	snap.beatsPerBar = beatsPerBar();
	snap.bpm = std::max(20.0, tempoBpm());
	const double winBeats = clampedBars * static_cast<double>(snap.beatsPerBar);

	double endBeat = m_masterBeat.load(std::memory_order_relaxed);
	snap.midiNotes = recentFlowMidiNotes(winBeats, &endBeat);
	snap.windowEndBeat = endBeat;
	snap.windowStartBeat = endBeat - winBeats;

	sample_rate_t sr = m_lastSampleRate.load(std::memory_order_relaxed);
	if (AudioRecorder* rec = Engine::audioEngine() ? Engine::audioEngine()->audioRecorder() : nullptr)
	{
		if (Engine::audioEngine()->inputSampleRate() > 0)
		{
			sr = Engine::audioEngine()->inputSampleRate();
		}
		const double winSec = (winBeats / snap.bpm) * 60.0;
		const f_cnt_t reqFrames = std::max<f_cnt_t>(
			256, static_cast<f_cnt_t>(std::llround(winSec * static_cast<double>(sr))));
		uint64_t endW = 0;
		rec->copyRetrospectiveFrames(snap.audioFrames, reqFrames, &sr, &endW);
		snap.retroEndWritePos = static_cast<int64_t>(endW);
		snap.retroStartWritePos = snap.retroEndWritePos - static_cast<int64_t>(reqFrames);
		if (endW > 0)
		{
			const uint64_t spanQueryStart = static_cast<uint64_t>(std::max<int64_t>(0, snap.retroStartWritePos));
			snap.tagSpans = rec->snapshotFlowTagSpans(spanQueryStart, endW);
		}
	}
	snap.sampleRate = sr > 0 ? sr : 48000;
	return snap;
}

uint32_t LoopDeckEngine::extractFlowToNewLoop(
	const FlowSnapshot& snap,
	double selStartBeat,
	double selEndBeat,
	int kindMode,
	const QString& name,
	bool alignAsPlayed)
{
	if (!snap.valid() || selEndBeat <= selStartBeat + 0.24) { return 0; }

	const double winBeats = snap.windowBeats();
	const double s0 = std::clamp(selStartBeat, snap.windowStartBeat, snap.windowEndBeat);
	const double s1 = std::clamp(selEndBeat, snap.windowStartBeat, snap.windowEndBeat);
	const double selBeats = s1 - s0;
	if (selBeats < 0.24 || winBeats <= 1e-6) { return 0; }

	// Determine the exact musical beat where the selected Flow piece was played
	double playedStartBeat = s0;
	if (alignAsPlayed && snap.retroEndWritePos > snap.retroStartWritePos)
	{
		if (AudioRecorder* rec = Engine::audioEngine() ? Engine::audioEngine()->audioRecorder() : nullptr)
		{
			const double normStart = std::clamp((s0 - snap.windowStartBeat) / winBeats, 0.0, 1.0);
			const double winFrames = static_cast<double>(snap.retroEndWritePos - snap.retroStartWritePos);
			const int64_t selRetroFrame = snap.retroStartWritePos
				+ static_cast<int64_t>(std::llround(normStart * winFrames));
			RetroBucketMeta meta;
			if (selRetroFrame >= 0 && rec->lookupRetroMetaAtFrame(static_cast<uint64_t>(selRetroFrame), meta) && meta.fromSong)
			{
				playedStartBeat = meta.masterBeat;
			}
		}
	}

	// Gather MIDI notes inside selection
	std::vector<MidiLoopNote> midiSlice;
	std::unordered_map<InstrumentTrack*, int> trackVotes;
	for (const auto& fn : snap.midiNotes)
	{
		if (fn.endBeat <= s0 || fn.startBeat >= s1) { continue; }
		if (fn.startBeat < s0 - 0.08) { continue; }
		MidiLoopNote n;
		n.key = fn.key;
		n.velocity = fn.velocity;
		n.startBeat = std::clamp(fn.startBeat - s0, 0.0, std::max(0.0, selBeats - 0.0625));
		const double relEnd = std::clamp(fn.endBeat - s0, n.startBeat + 0.0625, selBeats);
		n.lengthBeats = std::max(0.0625, relEnd - n.startBeat);
		midiSlice.push_back(n);
		if (fn.track)
		{
			trackVotes[fn.track.data()]++;
		}
	}

	// Gather audio frames inside selection
	std::vector<SampleFrame> audioSlice;
	float audioPeak = 0.0f;
	if (!snap.audioFrames.empty())
	{
		const double normStart = std::clamp((s0 - snap.windowStartBeat) / winBeats, 0.0, 1.0);
		const double normEnd = std::clamp((s1 - snap.windowStartBeat) / winBeats, 0.0, 1.0);
		const size_t total = snap.audioFrames.size();
		const size_t f0 = std::min(total, static_cast<size_t>(std::llround(normStart * static_cast<double>(total))));
		const size_t f1 = std::min(total, static_cast<size_t>(std::llround(normEnd * static_cast<double>(total))));
		const double selSec = (selBeats / std::max(20.0, snap.bpm)) * 60.0;
		const size_t targetFrames = std::max<size_t>(
			256, static_cast<size_t>(std::llround(selSec * static_cast<double>(std::max<sample_rate_t>(8000, snap.sampleRate)))));
		audioSlice.assign(targetFrames, SampleFrame{0.0f, 0.0f});
		if (f1 > f0)
		{
			const size_t copyCount = std::min(targetFrames, f1 - f0);
			for (size_t i = 0; i < copyCount; ++i)
			{
				const SampleFrame sf = snap.audioFrames[f0 + i];
				audioSlice[i] = sf;
				audioPeak = std::max(audioPeak, std::max(std::abs(sf[0]), std::abs(sf[1])));
			}
		}
	}

	// Decide loop kind (Auto prefers audio if live audio signal exists, otherwise MIDI if notes exist)
	LoopKind chosenKind = LoopKind::Audio;
	if (kindMode == 1)
	{
		chosenKind = LoopKind::Midi;
	}
	else if (kindMode == 0)
	{
		chosenKind = LoopKind::Audio;
	}
	else
	{
		if (audioPeak >= 1e-4f) { chosenKind = LoopKind::Audio; }
		else if (!midiSlice.empty()) { chosenKind = LoopKind::Midi; }
		else { chosenKind = LoopKind::Audio; }
	}

	const double bars = selBeats / static_cast<double>(std::max(1, snap.beatsPerBar));
	const QString barsLabel = QStringLiteral("Flow %1b").arg(bars, 0, 'g', 3);
	const double relPhase = wrapPositive(playedStartBeat, selBeats);
	const bool isFirstDeckLoop = [&]() {
		std::lock_guard<std::mutex> lock(m_mutex);
		return std::none_of(m_slots.begin(), m_slots.end(), [](const auto& other) {
			return other && (!other->audioLayers.empty() || !other->midiLayers.empty() || !other->patternLayers.empty());
		});
	}();

	// For the very first loop in an empty deck, anchor Bar 1 cleanly at 12 o'clock (phaseOffset = 0)
	// by shifting m_masterBeat forward by the phase delta, keeping continuous musical playback without
	// leaving the first loop with a confusing non-zero phase offset.
	double alignedOffset = 0.0;
	if (alignAsPlayed && relPhase > 1e-4 && (selBeats - relPhase) > 1e-4)
	{
		const double phaseShift = wrapPositive(-relPhase, selBeats);
		if (isFirstDeckLoop)
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			m_masterBeat.store(m_masterBeat.load(std::memory_order_relaxed) + phaseShift, std::memory_order_relaxed);
			m_retroMidiRing.transformAll([phaseShift](RetroMidiEvent& ev) {
				if (ev.beat > 0.0 || ev.key != 0)
				{
					ev.beat += phaseShift;
				}
			});
			for (auto& slot : m_slots)
			{
				if (slot) { syncSlotPhaseToMasterLocked(*slot, m_masterBeat.load(std::memory_order_relaxed)); }
			}
		}
		else
		{
			alignedOffset = phaseShift;
		}
	}

	if (chosenKind == LoopKind::Midi)
	{
		if (midiSlice.empty())
		{
			emit statusMessage(tr("No MIDI notes found in the selected Flow range"));
			return 0;
		}
		InstrumentTrack* bestTrack = nullptr;
		int bestVotes = 0;
		for (const auto& [trPtr, count] : trackVotes)
		{
			if (trPtr && count > bestVotes)
			{
				bestTrack = trPtr;
				bestVotes = count;
			}
		}
		const QString loopName = !name.isEmpty()
			? name
			: (bestTrack ? QStringLiteral("%1 (%2)").arg(bestTrack->name(), barsLabel) : barsLabel);
		const uint32_t newId = addLoop(LoopKind::Midi, loopName, selBeats, 0, bestTrack);
		if (newId == 0) { return 0; }
		addMidiLayerDirect(newId, std::move(midiSlice), barsLabel);
		if (alignedOffset > 1e-4)
		{
			setLoopPhaseOffset(newId, alignedOffset);
		}
		syncLoopPhase(newId);
		emit statusMessage(tr("Extracted %1 bar(s) of MIDI from Flow → %2").arg(bars, 0, 'g', 3).arg(loopName));
		return newId;
	}
	else
	{
		if (audioSlice.empty() || audioPeak < 1e-6f)
		{
			emit statusMessage(tr("Selected Flow range has no audio signal yet"));
			return 0;
		}
		const QString loopName = !name.isEmpty() ? name : barsLabel;
		const uint32_t newId = addLoop(LoopKind::Audio, loopName, selBeats, 0, nullptr);
		if (newId == 0) { return 0; }
		addAudioLayerDirect(newId, std::move(audioSlice), snap.sampleRate, barsLabel, true);
		if (alignedOffset > 1e-4)
		{
			setLoopPhaseOffset(newId, alignedOffset);
		}
		syncLoopPhase(newId);
		emit statusMessage(tr("Extracted %1 bar(s) of audio from Flow → %2").arg(bars, 0, 'g', 3).arg(loopName));
		return newId;
	}
}

bool LoopDeckEngine::extractFlowToLoopLayer(
	uint32_t loopId,
	const FlowSnapshot& snap,
	double selStartBeat,
	double selEndBeat,
	bool alignAsPlayed,
	uint32_t enableInStateId)
{
	LoopSlotConfig cfg;
	if (!getLoopConfig(loopId, cfg) || !snap.valid() || selEndBeat <= selStartBeat + 0.24) { return false; }

	const double winBeats = snap.windowBeats();
	const double s0 = std::clamp(selStartBeat, snap.windowStartBeat, snap.windowEndBeat);
	const double s1 = std::clamp(selEndBeat, snap.windowStartBeat, snap.windowEndBeat);
	const double selBeats = s1 - s0;
	if (selBeats < 0.24 || winBeats <= 1e-6) { return false; }

	double playedStartBeat = s0;
	if (alignAsPlayed && snap.retroEndWritePos > snap.retroStartWritePos)
	{
		if (AudioRecorder* rec = Engine::audioEngine() ? Engine::audioEngine()->audioRecorder() : nullptr)
		{
			const double normStart = std::clamp((s0 - snap.windowStartBeat) / winBeats, 0.0, 1.0);
			const double winFrames = static_cast<double>(snap.retroEndWritePos - snap.retroStartWritePos);
			const int64_t selRetroFrame = snap.retroStartWritePos
				+ static_cast<int64_t>(std::llround(normStart * winFrames));
			RetroBucketMeta meta;
			if (selRetroFrame >= 0 && rec->lookupRetroMetaAtFrame(static_cast<uint64_t>(selRetroFrame), meta) && meta.fromSong)
			{
				playedStartBeat = meta.masterBeat;
			}
		}
	}

	const double bars = selBeats / static_cast<double>(std::max(1, snap.beatsPerBar));
	const QString layerLabel = QStringLiteral("Flow %1b").arg(bars, 0, 'g', 3);

	if (cfg.kind == LoopKind::Audio)
	{
		if (snap.audioFrames.empty())
		{
			emit statusMessage(tr("Flow snapshot has no audio to extract"));
			return false;
		}
		const double normStart = std::clamp((s0 - snap.windowStartBeat) / winBeats, 0.0, 1.0);
		const double normEnd = std::clamp((s1 - snap.windowStartBeat) / winBeats, 0.0, 1.0);
		const size_t total = snap.audioFrames.size();
		const size_t f0 = std::min(total, static_cast<size_t>(std::llround(normStart * static_cast<double>(total))));
		const size_t f1 = std::min(total, static_cast<size_t>(std::llround(normEnd * static_cast<double>(total))));
		const double selSec = (selBeats / std::max(20.0, snap.bpm)) * 60.0;
		const sample_rate_t effSr = std::max<sample_rate_t>(8000, snap.sampleRate);
		const size_t targetFrames = std::max<size_t>(
			256, static_cast<size_t>(std::llround(selSec * static_cast<double>(effSr))));
		std::vector<SampleFrame> audioSlice(targetFrames, SampleFrame{0.0f, 0.0f});
		float audioPeak = 0.0f;
		if (f1 > f0)
		{
			const size_t copyCount = std::min(targetFrames, f1 - f0);
			for (size_t i = 0; i < copyCount; ++i)
			{
				const SampleFrame sf = snap.audioFrames[f0 + i];
				audioSlice[i] = sf;
				audioPeak = std::max(audioPeak, std::max(std::abs(sf[0]), std::abs(sf[1])));
			}
		}
		if (audioPeak < 1e-6f)
		{
			emit statusMessage(tr("Selected Flow range has no audio signal yet"));
			return false;
		}

		bool wasEmpty = false;
		double dstLenBeats = cfg.lengthBeats;
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			if (LoopSlot* s = findSlotLocked(loopId))
			{
				wasEmpty = s->audioLayers.empty();
				if (wasEmpty)
				{
					s->cfg.lengthBeats = selBeats;
					s->cfg.stepsPerCycle = std::clamp(static_cast<int>(std::lround(selBeats * 4.0)), 2, 64);
					s->telLengthBeats.store(selBeats, std::memory_order_relaxed);
				}
				dstLenBeats = std::max(kMinLoopBeats, s->cfg.lengthBeats);
			}
		}

		double layerPhaseOffset = 0.0;
		if (alignAsPlayed)
		{
			const double relPhase = wrapPositive(playedStartBeat, dstLenBeats);
			if (!wasEmpty && selBeats < dstLenBeats - 0.125)
			{
				// Shorter phrase (e.g. 2-bar fill inside an 8-bar loop): place in exact played position with silence elsewhere
				const double loopSec = (dstLenBeats / std::max(20.0, snap.bpm)) * 60.0;
				const size_t loopFrames = std::max<size_t>(
					targetFrames, static_cast<size_t>(std::llround(loopSec * static_cast<double>(effSr))));
				std::vector<SampleFrame> placed(loopFrames, SampleFrame{0.0f, 0.0f});
				size_t startFrame = static_cast<size_t>(
					std::llround((relPhase / dstLenBeats) * static_cast<double>(loopFrames))) % loopFrames;
				// Avoid wrapping a few rounding-tolerance frames past the loop boundary back onto Beat 1
				if (startFrame + audioSlice.size() > loopFrames
					&& (startFrame + audioSlice.size() - loopFrames) <= 2048)
				{
					startFrame = loopFrames - audioSlice.size();
				}
				const size_t fadeLen = std::min<size_t>(static_cast<size_t>(kSeamCrossfadeFrames), audioSlice.size() / 4);
				for (size_t i = 0; i < audioSlice.size(); ++i)
				{
					float env = 1.0f;
					if (fadeLen > 0 && i < fadeLen)
					{
						env = static_cast<float>(i) / static_cast<float>(fadeLen);
					}
					else if (fadeLen > 0 && i + fadeLen >= audioSlice.size())
					{
						env = static_cast<float>(audioSlice.size() - 1 - i) / static_cast<float>(fadeLen);
					}
					const SampleFrame& sf = audioSlice[i];
					placed[(startFrame + i) % loopFrames] = SampleFrame{sf[0] * env, sf[1] * env};
				}
				audioSlice = std::move(placed);
			}
			else if (relPhase > 1e-4 && (dstLenBeats - relPhase) > 1e-4)
			{
				layerPhaseOffset = wrapPositive(-relPhase, dstLenBeats);
			}
		}

		const uint32_t lid = addAudioLayerDirect(loopId, std::move(audioSlice), snap.sampleRate, layerLabel, true);
		if (lid != 0)
		{
			if (layerPhaseOffset > 1e-4)
			{
				setLayerPhaseOffset(loopId, lid, layerPhaseOffset);
			}
			if (enableInStateId != 0)
			{
				enableLayerInState(enableInStateId, loopId, lid);
			}
			emit statusMessage(tr("Added %1 bar(s) from Flow as layer on %2").arg(bars, 0, 'g', 3).arg(cfg.name));
			return true;
		}
		return false;
	}
	else
	{
		bool wasEmpty = false;
		double dstLenBeats = cfg.lengthBeats;
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			if (LoopSlot* s = findSlotLocked(loopId))
			{
				wasEmpty = s->midiLayers.empty();
				if (wasEmpty)
				{
					s->cfg.lengthBeats = selBeats;
					s->cfg.stepsPerCycle = std::clamp(static_cast<int>(std::lround(selBeats * 4.0)), 2, 64);
					s->telLengthBeats.store(selBeats, std::memory_order_relaxed);
				}
				dstLenBeats = std::max(kMinLoopBeats, s->cfg.lengthBeats);
			}
		}

		const double relPhase = alignAsPlayed ? wrapPositive(playedStartBeat, dstLenBeats) : 0.0;
		const bool placeInLongerLoop = alignAsPlayed && !wasEmpty && (selBeats < dstLenBeats - 0.125);

		std::vector<MidiLoopNote> midiSlice;
		for (const auto& fn : snap.midiNotes)
		{
			if (fn.endBeat <= s0 || fn.startBeat >= s1 || fn.startBeat < s0 - 0.08) { continue; }
			if (cfg.instrumentTrack && fn.track && fn.track != cfg.instrumentTrack) { continue; }
			MidiLoopNote n;
			n.key = fn.key;
			n.velocity = fn.velocity;
			const double localStart = std::clamp(fn.startBeat - s0, 0.0, std::max(0.0, selBeats - 0.0625));
			const double relEnd = std::clamp(fn.endBeat - s0, localStart + 0.0625, selBeats);
			n.startBeat = placeInLongerLoop ? wrapPositive(localStart + relPhase, dstLenBeats) : localStart;
			n.lengthBeats = std::max(0.0625, relEnd - localStart);
			midiSlice.push_back(n);
		}
		if (midiSlice.empty())
		{
			emit statusMessage(tr("No matching MIDI notes in the selected Flow range"));
			return false;
		}

		const uint32_t lid = addMidiLayerDirect(loopId, std::move(midiSlice), layerLabel);
		if (lid != 0)
		{
			if (alignAsPlayed && !placeInLongerLoop && relPhase > 1e-4 && (dstLenBeats - relPhase) > 1e-4)
			{
				setLayerPhaseOffset(loopId, lid, wrapPositive(-relPhase, dstLenBeats));
			}
			if (enableInStateId != 0)
			{
				enableLayerInState(enableInStateId, loopId, lid);
			}
			emit statusMessage(tr("Added %1 bar(s) of MIDI from Flow as layer on %2").arg(bars, 0, 'g', 3).arg(cfg.name));
			return true;
		}
		return false;
	}
}

LoopExportResult LoopDeckEngine::extractFlowToSongTrack(
	const FlowSnapshot& snap,
	double selStartBeat,
	double selEndBeat,
	int kindMode,
	Track* targetTrack,
	bool alignAsPlayed)
{
	LoopExportResult res;
	Song* song = Engine::getSong();
	if (!song || !snap.valid() || selEndBeat <= selStartBeat + 0.24)
	{
		res.message = tr("Invalid Flow selection");
		return res;
	}

	const double winBeats = snap.windowBeats();
	const double s0 = std::clamp(selStartBeat, snap.windowStartBeat, snap.windowEndBeat);
	const double s1 = std::clamp(selEndBeat, snap.windowStartBeat, snap.windowEndBeat);
	const double selBeats = s1 - s0;
	if (selBeats < 0.24 || winBeats <= 1e-6)
	{
		res.message = tr("Selection too short");
		return res;
	}

	// Determine destination timeline position (exact recorded Song tick when alignAsPlayed + recorded during Song)
	TimePos dropPos = song->getPlayPos(Song::PlayMode::Song);
	if (alignAsPlayed && snap.retroEndWritePos > snap.retroStartWritePos)
	{
		if (AudioRecorder* rec = Engine::audioEngine() ? Engine::audioEngine()->audioRecorder() : nullptr)
		{
			const double normStart = std::clamp((s0 - snap.windowStartBeat) / winBeats, 0.0, 1.0);
			const double winFrames = static_cast<double>(snap.retroEndWritePos - snap.retroStartWritePos);
			const int64_t selRetroFrame = snap.retroStartWritePos
				+ static_cast<int64_t>(std::llround(normStart * winFrames));
			RetroBucketMeta meta;
			if (selRetroFrame >= 0 && rec->lookupRetroMetaAtFrame(static_cast<uint64_t>(selRetroFrame), meta) && meta.fromSong && meta.songTick >= 0)
			{
				dropPos = TimePos(meta.songTick);
			}
		}
	}

	// Gather MIDI notes and audio slice
	std::vector<MidiLoopNote> midiSlice;
	InstrumentTrack* votedInst = nullptr;
	std::unordered_map<InstrumentTrack*, int> trackVotes;
	for (const auto& fn : snap.midiNotes)
	{
		if (fn.endBeat <= s0 || fn.startBeat >= s1 || fn.startBeat < s0 - 0.08) { continue; }
		MidiLoopNote n;
		n.key = fn.key;
		n.velocity = fn.velocity;
		n.startBeat = std::clamp(fn.startBeat - s0, 0.0, std::max(0.0, selBeats - 0.0625));
		const double relEnd = std::clamp(fn.endBeat - s0, n.startBeat + 0.0625, selBeats);
		n.lengthBeats = std::max(0.0625, relEnd - n.startBeat);
		midiSlice.push_back(n);
		if (fn.track) { trackVotes[fn.track.data()]++; }
	}
	int bestVotes = 0;
	for (const auto& [trPtr, cnt] : trackVotes)
	{
		if (trPtr && cnt > bestVotes) { votedInst = trPtr; bestVotes = cnt; }
	}

	std::vector<SampleFrame> audioSlice;
	float audioPeak = 0.0f;
	if (!snap.audioFrames.empty())
	{
		const double normStart = std::clamp((s0 - snap.windowStartBeat) / winBeats, 0.0, 1.0);
		const double normEnd = std::clamp((s1 - snap.windowStartBeat) / winBeats, 0.0, 1.0);
		const size_t total = snap.audioFrames.size();
		const size_t f0 = std::min(total, static_cast<size_t>(std::llround(normStart * static_cast<double>(total))));
		const size_t f1 = std::min(total, static_cast<size_t>(std::llround(normEnd * static_cast<double>(total))));
		const double selSec = (selBeats / std::max(20.0, snap.bpm)) * 60.0;
		const sample_rate_t effSr = std::max<sample_rate_t>(8000, snap.sampleRate);
		const size_t targetFrames = std::max<size_t>(
			256, static_cast<size_t>(std::llround(selSec * static_cast<double>(effSr))));
		audioSlice.assign(targetFrames, SampleFrame{0.0f, 0.0f});
		if (f1 > f0)
		{
			const size_t copyCount = std::min(targetFrames, f1 - f0);
			for (size_t i = 0; i < copyCount; ++i)
			{
				const SampleFrame sf = snap.audioFrames[f0 + i];
				audioSlice[i] = sf;
				audioPeak = std::max(audioPeak, std::max(std::abs(sf[0]), std::abs(sf[1])));
			}
		}
	}

	LoopKind chosenKind = LoopKind::Audio;
	if (dynamic_cast<InstrumentTrack*>(targetTrack))
	{
		chosenKind = LoopKind::Midi;
	}
	else if (dynamic_cast<SampleTrack*>(targetTrack))
	{
		chosenKind = LoopKind::Audio;
	}
	else if (kindMode == 1)
	{
		chosenKind = LoopKind::Midi;
	}
	else if (kindMode == 0)
	{
		chosenKind = LoopKind::Audio;
	}
	else
	{
		chosenKind = (audioPeak >= 1e-4f || midiSlice.empty()) ? LoopKind::Audio : LoopKind::Midi;
	}

	const double bars = selBeats / static_cast<double>(std::max(1, snap.beatsPerBar));
	const int ticksPerBeat = std::max(1, static_cast<int>(DefaultTicksPerBar) / std::max(1, snap.beatsPerBar));

	if (chosenKind == LoopKind::Audio)
	{
		if (audioSlice.empty() || audioPeak < 1e-6f)
		{
			res.message = tr("Selected Flow range has no audio signal yet");
			emit statusMessage(res.message);
			return res;
		}
		uint32_t wavTagId = 0;
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			wavTagId = m_nextLayerId++;
		}
		const QString wavPath = saveAudioLayerWav(0, wavTagId, audioSlice, snap.sampleRate);
		if (wavPath.isEmpty())
		{
			res.message = tr("Failed to save Flow audio WAV");
			return res;
		}

		auto* st = dynamic_cast<SampleTrack*>(targetTrack);
		if (!st)
		{
			st = dynamic_cast<SampleTrack*>(Track::create(Track::Type::Sample, song));
			if (st)
			{
				st->setName(QStringLiteral("Flow %1b").arg(bars, 0, 'g', 3));
			}
		}
		if (!st)
		{
			res.message = tr("Failed to create SampleTrack");
			return res;
		}
		auto* sc = dynamic_cast<SampleClip*>(st->createClip(dropPos));
		if (sc)
		{
			sc->setSampleFile(wavPath);
			sc->setDeclickMode(DeclickMode::Transient);
			res.ok = true;
			res.clipsCreated = 1;
			res.message = tr("Extracted %1 bar(s) of Flow audio → Song Track \"%2\"").arg(bars, 0, 'g', 3).arg(st->name());
			song->setModified();
			emit statusMessage(res.message);
		}
		return res;
	}
	else
	{
		if (midiSlice.empty())
		{
			res.message = tr("No MIDI notes found in the selected Flow range");
			emit statusMessage(res.message);
			return res;
		}
		auto* it = dynamic_cast<InstrumentTrack*>(targetTrack);
		if (!it) { it = votedInst; }
		if (!it)
		{
			it = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
			if (it) { it->setName(QStringLiteral("Flow MIDI %1b").arg(bars, 0, 'g', 3)); }
		}
		if (!it)
		{
			res.message = tr("Failed to create InstrumentTrack");
			return res;
		}
		auto* mc = dynamic_cast<MidiClip*>(it->createClip(dropPos));
		if (mc)
		{
			for (const auto& n : midiSlice)
			{
				const tick_t nStart = static_cast<tick_t>(std::llround(n.startBeat * ticksPerBeat));
				const tick_t nLen = std::max<tick_t>(6, static_cast<tick_t>(std::llround(n.lengthBeats * ticksPerBeat)));
				mc->addNote(Note(TimePos(nLen), TimePos(nStart), n.key, std::clamp(n.velocity, 1, 127)), false);
			}
			mc->changeLength(TimePos(static_cast<tick_t>(std::llround(selBeats * ticksPerBeat))));
			mc->setAutoResize(false);
			res.ok = true;
			res.clipsCreated = 1;
			res.message = tr("Extracted %1 bar(s) of Flow MIDI → Song Track \"%2\"").arg(bars, 0, 'g', 3).arg(it->name());
			song->setModified();
			emit statusMessage(res.message);
		}
		return res;
	}
}

bool LoopDeckEngine::enableLayerInState(uint32_t stateId, uint32_t loopId, uint32_t layerId)
{
	if (stateId == 0 || loopId == 0 || layerId == 0) { return false; }
	bool changed = false;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		LoopDeckState* st = findStateLocked(stateId);
		LoopSlot* s = findSlotLocked(loopId);
		if (!st || !s) { return false; }

		LoopEntrySnapshot* loopEntry = nullptr;
		for (auto& le : st->loops)
		{
			if (le.loopId == loopId) { loopEntry = &le; break; }
		}
		if (!loopEntry)
		{
			LoopEntrySnapshot created;
			created.loopId = loopId;
			created.active = true;
			created.stopped = false;
			created.reversed = s->cfg.reversed;
			created.speedRatio = s->cfg.speedRatio;
			created.gateEnabled = s->cfg.gateEnabled;
			st->loops.push_back(std::move(created));
			loopEntry = &st->loops.back();
		}
		loopEntry->active = true;
		loopEntry->stopped = false;

		bool foundLayer = false;
		for (auto& lay : loopEntry->layers)
		{
			if (lay.layerId == layerId)
			{
				lay.muted = false;
				foundLayer = true;
				break;
			}
		}
		if (!foundLayer)
		{
			LoopLayerSnapshot entry;
			entry.layerId = layerId;
			entry.muted = false;
			entry.gain = 1.0f;
			loopEntry->layers.push_back(entry);
		}
		changed = true;
	}
	if (changed) { emit statesChanged(); }
	return changed;
}

void LoopDeckEngine::silenceFlowPreviewMidiRT() noexcept
{
	if (m_flowPreviewPlayingNotes.empty()) { return; }
	if (InstrumentTrack* tr = m_flowPreviewTrack.data())
	{
		for (const auto& n : m_flowPreviewPlayingNotes)
		{
			tr->processInEvent(MidiEvent(MidiNoteOff, 0, n.key, 0, nullptr, MidiEvent::Source::Internal));
		}
	}
	m_flowPreviewPlayingNotes.clear();
}

bool LoopDeckEngine::startFlowPreview(
	const FlowSnapshot& snap,
	double selStartBeat,
	double selEndBeat,
	int kindMode)
{
	if (!snap.valid() || selEndBeat <= selStartBeat + 0.24) { return false; }
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		m_flowPreviewSnap = snap;
		m_flowPreviewKindMode = kindMode;
	}
	return updateFlowPreviewBounds(selStartBeat, selEndBeat);
}

bool LoopDeckEngine::updateFlowPreviewBounds(double selStartBeat, double selEndBeat)
{
	FlowSnapshot snapCopy;
	int kindMode = -1;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		snapCopy = m_flowPreviewSnap;
		kindMode = m_flowPreviewKindMode;
	}
	if (!snapCopy.valid() || selEndBeat <= selStartBeat + 0.24) { return false; }

	const double winBeats = snapCopy.windowBeats();
	const double s0 = std::clamp(selStartBeat, snapCopy.windowStartBeat, snapCopy.windowEndBeat);
	const double s1 = std::clamp(selEndBeat, snapCopy.windowStartBeat, snapCopy.windowEndBeat);
	const double selBeats = s1 - s0;
	if (selBeats < 0.24 || winBeats <= 1e-6) { return false; }

	std::shared_ptr<const std::vector<SampleFrame>> audioBuf;
	float audioPeak = 0.0f;
	if (kindMode != 1 && !snapCopy.audioFrames.empty())
	{
		const double normStart = std::clamp((s0 - snapCopy.windowStartBeat) / winBeats, 0.0, 1.0);
		const double normEnd = std::clamp((s1 - snapCopy.windowStartBeat) / winBeats, 0.0, 1.0);
		const size_t total = snapCopy.audioFrames.size();
		const size_t f0 = std::min(total, static_cast<size_t>(std::llround(normStart * static_cast<double>(total))));
		const size_t f1 = std::min(total, static_cast<size_t>(std::llround(normEnd * static_cast<double>(total))));
		const double selSec = (selBeats / std::max(20.0, snapCopy.bpm)) * 60.0;
		const size_t targetFrames = std::max<size_t>(
			256, static_cast<size_t>(std::llround(selSec * static_cast<double>(std::max<sample_rate_t>(8000, snapCopy.sampleRate)))));
		std::vector<SampleFrame> slice(targetFrames, SampleFrame{0.0f, 0.0f});
		if (f1 > f0)
		{
			const size_t copyCount = std::min(targetFrames, f1 - f0);
			for (size_t i = 0; i < copyCount; ++i)
			{
				const SampleFrame sf = snapCopy.audioFrames[f0 + i];
				slice[i] = sf;
				audioPeak = std::max(audioPeak, std::max(std::abs(sf[0]), std::abs(sf[1])));
			}
		}
		if (audioPeak >= 1e-6f)
		{
			applySeamCrossfade(slice, kSeamCrossfadeFrames);
			audioBuf = std::make_shared<const std::vector<SampleFrame>>(std::move(slice));
		}
	}

	std::vector<MidiLoopNote> midiSlice;
	InstrumentTrack* bestTrack = nullptr;
	if (kindMode != 0)
	{
		std::unordered_map<InstrumentTrack*, int> trackVotes;
		for (const auto& fn : snapCopy.midiNotes)
		{
			if (fn.endBeat <= s0 || fn.startBeat >= s1) { continue; }
			if (fn.startBeat < s0 - 0.08) { continue; }
			MidiLoopNote n;
			n.key = fn.key;
			n.velocity = fn.velocity;
			n.startBeat = std::clamp(fn.startBeat - s0, 0.0, std::max(0.0, selBeats - 0.0625));
			const double relEnd = std::clamp(fn.endBeat - s0, n.startBeat + 0.0625, selBeats);
			n.lengthBeats = std::max(0.0625, relEnd - n.startBeat);
			midiSlice.push_back(n);
			if (fn.track) { trackVotes[fn.track.data()]++; }
		}
		int bestVotes = 0;
		for (const auto& [trPtr, count] : trackVotes)
		{
			if (trPtr && count > bestVotes) { bestTrack = trPtr; bestVotes = count; }
		}
	}

	if (!audioBuf && midiSlice.empty())
	{
		stopFlowPreview();
		return false;
	}

	const bool wasActive = m_flowPreviewActive.load(std::memory_order_relaxed);
	QPointer<InstrumentTrack> oldPreviewTrack;
	std::vector<int> oldPreviewKeys;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		if (!m_flowPreviewPlayingNotes.empty())
		{
			oldPreviewTrack = m_flowPreviewTrack;
			oldPreviewKeys.reserve(m_flowPreviewPlayingNotes.size());
			for (const auto& n : m_flowPreviewPlayingNotes) { oldPreviewKeys.push_back(n.key); }
			m_flowPreviewPlayingNotes.clear();
		}
		m_flowPreviewStartBeat = s0;
		m_flowPreviewEndBeat = s1;
		m_flowPreviewLenBeats = selBeats;
		m_flowPreviewAudioSr = snapCopy.sampleRate > 0 ? snapCopy.sampleRate : 48000;
		m_flowPreviewAudio = std::move(audioBuf);
		m_flowPreviewMidi = std::move(midiSlice);
		m_flowPreviewTrack = bestTrack;
		if (!wasActive)
		{
			m_flowPreviewPhaseBeats = 0.0;
			m_flowPreviewAudioPos = 0.0;
			m_flowPreviewPhaseTel.store(0.0f, std::memory_order_relaxed);
		}
		else
		{
			m_flowPreviewPhaseBeats = wrapPositive(m_flowPreviewPhaseBeats, selBeats);
			if (m_flowPreviewAudio && !m_flowPreviewAudio->empty())
			{
				m_flowPreviewAudioPos = (m_flowPreviewPhaseBeats / selBeats)
					* static_cast<double>(m_flowPreviewAudio->size());
			}
			else
			{
				m_flowPreviewAudioPos = 0.0;
			}
		}
		if (!m_running.load(std::memory_order_relaxed))
		{
			m_running.store(true, std::memory_order_release);
		}
		m_flowPreviewActive.store(true, std::memory_order_release);
		refreshActiveFlagLocked();
	}
	if (InstrumentTrack* oldTr = oldPreviewTrack.data())
	{
		for (int key : oldPreviewKeys)
		{
			oldTr->processInEvent(MidiEvent(MidiNoteOff, 0, key, 0, nullptr, MidiEvent::Source::Internal));
		}
	}
	watchInstrumentTrack(bestTrack);
	if (!wasActive) { emit flowPreviewChanged(true); }
	return true;
}

void LoopDeckEngine::stopFlowPreview()
{
	const bool wasActive = m_flowPreviewActive.exchange(false, std::memory_order_acq_rel);
	QPointer<InstrumentTrack> oldPreviewTrack;
	std::vector<int> oldPreviewKeys;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		if (!m_flowPreviewPlayingNotes.empty())
		{
			oldPreviewTrack = m_flowPreviewTrack;
			oldPreviewKeys.reserve(m_flowPreviewPlayingNotes.size());
			for (const auto& n : m_flowPreviewPlayingNotes) { oldPreviewKeys.push_back(n.key); }
			m_flowPreviewPlayingNotes.clear();
		}
		m_flowPreviewPhaseBeats = 0.0;
		m_flowPreviewAudioPos = 0.0;
		m_flowPreviewPhaseTel.store(0.0f, std::memory_order_relaxed);
		m_flowPreviewAudio.reset();
		m_flowPreviewMidi.clear();
		m_flowPreviewTrack.clear();
		refreshActiveFlagLocked();
	}
	if (InstrumentTrack* oldTr = oldPreviewTrack.data())
	{
		for (int key : oldPreviewKeys)
		{
			oldTr->processInEvent(MidiEvent(MidiNoteOff, 0, key, 0, nullptr, MidiEvent::Source::Internal));
		}
	}
	if (wasActive) { emit flowPreviewChanged(false); }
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

std::vector<SampleFrame> LoopDeckEngine::renderFlattenedAudio(
	const LoopSlot& slot,
	sample_rate_t& outSr,
	const LoopEntrySnapshot* stateOverride) const
{
	auto layerOverride = [&](uint32_t layerId, bool& muted, float& gain) {
		if (!stateOverride) { return; }
		for (const auto& ls : stateOverride->layers)
		{
			if (ls.layerId == layerId)
			{
				muted = ls.muted;
				gain = std::clamp(ls.gain, 0.0f, 2.0f);
				return;
			}
		}
	};

	const float slotSpeed = stateOverride ? std::clamp(stateOverride->speedRatio, 0.25f, 4.0f) : slot.cfg.speedRatio;
	const bool slotRev = stateOverride ? stateOverride->reversed : slot.cfg.reversed;
	const bool slotGate = stateOverride ? stateOverride->gateEnabled : slot.cfg.gateEnabled;

	size_t maxLen = 0;
	outSr = m_lastSampleRate.load(std::memory_order_relaxed);
	for (const auto& layer : slot.audioLayers)
	{
		bool muted = layer.muted;
		float gain = layer.gain;
		layerOverride(layer.id, muted, gain);
		if (muted || !layer.samples || layer.samples->empty()) { continue; }
		maxLen = std::max(maxLen, layer.samples->size());
		if (layer.sampleRate > 0) { outSr = layer.sampleRate; }
	}
	if (maxLen == 0) { return {}; }

	std::vector<SampleFrame> mix(maxLen, SampleFrame{0.0f, 0.0f});
	for (const auto& layer : slot.audioLayers)
	{
		bool muted = layer.muted;
		float gain = layer.gain;
		layerOverride(layer.id, muted, gain);
		if (muted || !layer.samples || layer.samples->empty()) { continue; }
		const auto& src = *layer.samples;
		const size_t srcLen = src.size();
		const double effSpeed = static_cast<double>(layer.speedRatio) * static_cast<double>(slotSpeed);
		const bool effRev = (layer.reversed != slotRev);
		const float effGain = gain * slot.cfg.gain;
		const double lenBeats = std::max(kMinLoopBeats, slot.cfg.lengthBeats);
		const double phaseOffFrames = (wrapPositive(slot.cfg.phaseOffsetBeats + layer.phaseOffsetBeats, lenBeats) / lenBeats)
			* static_cast<double>(srcLen);

		for (size_t i = 0; i < maxLen; ++i)
		{
			double pos = wrapPositive(static_cast<double>(i) * effSpeed + phaseOffFrames, static_cast<double>(srcLen));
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
	if (slotGate)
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
	return exportLoopToSongInternal(loopId, startPos, expandTakeLanes, repeatCount, nullptr);
}

LoopExportResult LoopDeckEngine::exportLoopToSongInternal(
	uint32_t loopId,
	const TimePos& startPos,
	bool expandTakeLanes,
	int repeatCount,
	const LoopEntrySnapshot* stateOverride)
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
	std::vector<PatternLoopLayer> patternLayers;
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
		patternLayers = s->patternLayers;
		if (stateOverride)
		{
			for (auto& ml : midiLayers)
			{
				for (const auto& ls : stateOverride->layers)
				{
					if (ls.layerId == ml.id) { ml.muted = ls.muted; break; }
				}
			}
			for (auto& pl : patternLayers)
			{
				for (const auto& ls : stateOverride->layers)
				{
					if (ls.layerId == pl.id) { pl.muted = ls.muted; break; }
				}
			}
		}
		if (cfg.kind == LoopKind::Audio && !expandTakeLanes)
		{
			flattened = renderFlattenedAudio(*s, sr, stateOverride);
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
	else if (cfg.kind == LoopKind::Pattern)
	{
		const tick_t totalTicks = std::max<tick_t>(12, loopTicks * reps);
		for (const auto& layer : patternLayers)
		{
			if (layer.muted) { continue; }
			PatternTrack* pt = layer.patternTrack.data();
			if (!pt) { continue; }
			if (auto* clip = dynamic_cast<PatternClip*>(pt->createClip(startPos)))
			{
				clip->changeLength(TimePos(totalTicks));
				++res.clipsCreated;
			}
		}
		if (res.clipsCreated == 0)
		{
			res.message = tr("Loop '%1' has no active Pattern layers to export.").arg(cfg.name);
			return res;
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
	const bool freeInitial = isInitial && !detectTempo && (slot.cfg.autoLength || quantizeMode() == LoopQuantizeMode::Free);
	const bool keepExactLength = detectTempo || freeInitial;

	size_t framesToKeep = slot.recAudioWritePos;
	size_t targetCycleFrames = 0;
	if (!isInitial && !slot.audioLayers.empty() && slot.audioLayers.front().samples)
	{
		// Keep exact recorded overdub frames; off-RT main thread aligns them to recOverdubStartPos mod targetCycleFrames
		targetCycleFrames = slot.audioLayers.front().samples->size();
		framesToKeep = std::min(framesToKeep, slot.recAudioBuf.size());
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
		slot.recOverdubStartPos = 0;
		return;
	}

	PendingAudioCommit commit;
	commit.loopId = slot.cfg.id;
	commit.isInitialLoop = isInitial;
	commit.detectTempo = detectTempo;
	commit.syncFreeLengthBeats = freeInitial;
	commit.overdubStartPos = isInitial ? 0 : slot.recOverdubStartPos;
	commit.targetCycleFrames = targetCycleFrames;
	commit.sampleRate = sr > 0 ? sr : 48000;
	commit.bpmAtRecord = bpm;
	commit.recStartMasterBeat = slot.recStartMasterBeat;
	commit.frameCount = framesToKeep;
	// O(1) pointer move off the RT thread — zero allocation / zero memcpy on audio callback
	commit.samples = std::move(slot.recAudioBuf);

	{
		std::lock_guard<std::mutex> cLock(m_commitMutex);
		m_pendingAudioCommits.push_back(std::move(commit));
		m_hasPendingMainEvents.store(true, std::memory_order_release);
	}

	slot.recAudioWritePos = 0;
	slot.recOverdubStartPos = 0;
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

	const double recordedBeats = std::max(kMinLoopBeats, slot.recElapsedSeconds * (bpm / 60.0));
	const double effectiveEndBeats = (isInitial && slot.cfg.autoLength)
		? std::clamp(recordedBeats, kMinLoopBeats, kMaxLoopBeats)
		: std::max(kMinLoopBeats, slot.cfg.lengthBeats);
	for (const auto& active : slot.recActiveNotes)
	{
		MidiLoopNote n;
		n.key = active.key;
		n.velocity = active.velocity;
		n.startBeat = std::clamp(active.startBeat, 0.0, std::max(0.0, effectiveEndBeats - 1e-4));
		n.lengthBeats = std::max(0.0625, effectiveEndBeats - n.startBeat);
		slot.recFinishedNotes.push_back(n);
	}
	slot.recActiveNotes.clear();

	PendingMidiCommit commit;
	commit.loopId = slot.cfg.id;
	commit.isInitialLoop = isInitial;
	commit.detectTempo = detectTempo;
	commit.recordedBeats = recordedBeats;
	commit.recordedSeconds = slot.recElapsedSeconds;
	commit.recStartMasterBeat = slot.recStartMasterBeat;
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
			slot.recOverdubStartPos = 0;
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
			if (!slot.audioLayers.empty() && slot.audioLayers.front().samples && !slot.audioLayers.front().samples->empty())
			{
				const size_t baseLen = slot.audioLayers.front().samples->size();
				slot.recOverdubStartPos = static_cast<size_t>(std::max(0.0, slot.audioReadPos)) % baseLen;
			}
			else
			{
				slot.recOverdubStartPos = 0;
			}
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
				const bool anyOtherActive = std::any_of(m_slots.begin(), m_slots.end(), [&](const auto& other) {
					if (!other || other.get() == &slot) { return false; }
					return other->state == LoopTransportState::Playing
						|| other->state == LoopTransportState::Overdubbing
						|| other->state == LoopTransportState::Recording
						|| other->state == LoopTransportState::Muted;
				});
				if (anyOtherActive)
				{
					// Phase-lock newly launched loop to master clock (honoring its saved phaseOffsetBeats)
					syncSlotPhaseToMasterLocked(slot, nowBeat);
				}
				else
				{
					// Launching first loop from silence: start cleanly at Bar 1
					m_masterBeat.store(0.0, std::memory_order_relaxed);
					slot.phaseBeats = 0.0;
					slot.prevPhaseBeats = 0.0;
					slot.audioReadPos = 0.0;
				}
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
			slot.state = (!slot.audioLayers.empty() || !slot.midiLayers.empty() || !slot.patternLayers.empty())
				? LoopTransportState::Stopped
				: LoopTransportState::Empty;
			slot.phaseBeats = 0.0;
			slot.prevPhaseBeats = 0.0;
			slot.audioReadPos = 0.0;
			closeOpenPrintSegmentLocked(slot, nowBeat);
			break;
		case LoopPendingAction::CommitRetroCycle:
		{
			const double lenBeats = std::max(kMinLoopBeats, slot.cfg.lengthBeats);
			const double winStart = (slot.pendingRetroStartBeat >= 0.0)
				? slot.pendingRetroStartBeat
				: (nowBeat - lenBeats);
			slot.pendingRetroStartBeat = -1.0;

			AudioRecorder* rec = Engine::audioEngine() ? Engine::audioEngine()->audioRecorder() : nullptr;
			PendingRetroCycleCommit rc;
			rc.loopId = slot.cfg.id;
			rc.windowStartBeat = winStart;
			rc.windowEndBeat = nowBeat;
			rc.endRetroAudioFrame = rec ? rec->retroWritePos() : 0;
			rc.bpmAtCommit = bpm;
			rc.sampleRate = sr > 0 ? sr : 48000;

			{
				std::lock_guard<std::mutex> cLock(m_commitMutex);
				m_pendingRetroCommits.push_back(rc);
				m_hasPendingMainEvents.store(true, std::memory_order_release);
			}
			break;
		}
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

	// Publish exact beat window & beat-pulse flash telemetry for metronome & UI pulse dots
	m_blockPrevBeat = prevMaster;
	m_blockDeltaBeats = deltaBeats;
	const int bpb = std::max(1, beatsPerBar());
	const int64_t prevBeatIdx = static_cast<int64_t>(std::floor(prevMaster));
	const int64_t nextBeatIdx = static_cast<int64_t>(std::floor(nextMaster));
	const int curBeatInBar = static_cast<int>(((nextBeatIdx % bpb) + bpb) % bpb);
	m_currentBeatInBar.store(curBeatInBar, std::memory_order_relaxed);
	if (nextBeatIdx > prevBeatIdx || (prevMaster < 1e-6 && deltaBeats > 0.0))
	{
		m_beatFlash.store(1.0f, std::memory_order_relaxed);
	}
	else
	{
		const float decay = std::exp(-static_cast<float>(blockSec) * 9.0f);
		m_beatFlash.store(m_beatFlash.load(std::memory_order_relaxed) * decay, std::memory_order_relaxed);
	}

	std::unique_lock<std::mutex> lock(m_mutex, std::try_to_lock);
	if (!lock.owns_lock()) { return; }

	// Fire queued Latched Performance State on exact quantization boundary
	const uint32_t qState = m_queuedStateId.load(std::memory_order_relaxed);
	if (qState != 0)
	{
		if (m_queuedStateTriggerBeat < 0.0 || nextMaster + kEpsilonBeats >= m_queuedStateTriggerBeat)
		{
			if (const LoopDeckState* st = findStateLocked(qState))
			{
				applyStateLocked(*st, nextMaster);
				m_activeStateId.store(qState, std::memory_order_relaxed);
			}
			m_queuedStateId.store(0, std::memory_order_relaxed);
			m_queuedStateTriggerBeat = -1.0;
			m_beatsUntilQueuedState.store(0.0f, std::memory_order_relaxed);
			m_pendingStateUiRefresh.store(true, std::memory_order_release);
			m_hasPendingMainEvents.store(true, std::memory_order_release);
		}
		else
		{
			m_beatsUntilQueuedState.store(
				static_cast<float>(std::max(0.0, m_queuedStateTriggerBeat - nextMaster)),
				std::memory_order_relaxed);
		}
	}

	const double tapeSpdScale = static_cast<double>(std::clamp(m_tapeSpeedTelemetry.load(std::memory_order_relaxed), 0.0f, 1.0f));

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
			const double speedMul = (s.state == LoopTransportState::Recording) ? 1.0 : (static_cast<double>(s.cfg.speedRatio) * tapeSpdScale);
			const double effDelta = deltaBeats * speedMul;
			double nextPhase = s.phaseBeats + effDelta;
			const bool wrapped = (nextPhase >= lenBeats);

			// For LockedToSong initial recording with explicit fixed length (!autoLength), auto-finish at cycle end
			if (wrapped && s.state == LoopTransportState::Recording
				&& !s.cfg.autoLength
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
			// When a Song Editor LoopStateClip is actively driving this period, suppress
			// duplicate live deck playback for Playing slots (keep Overdubbing live).
			const bool timelineSuppressLiveMidi = (m_timelineSliceCount.load(std::memory_order_relaxed) > 0)
				&& (s.state == LoopTransportState::Playing);
			if (s.cfg.kind == LoopKind::Midi
				&& !timelineSuppressLiveMidi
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

					// Trigger notes inside [p0, p1) (plus [0, nextPhase) on wrap), honoring non-destructive phase slip
					auto triggerWindow = [&](double wStart, double wEnd) {
						for (const auto& layer : s.midiLayers)
						{
							if (layer.muted) { continue; }
							const double totalSlip = s.cfg.phaseOffsetBeats + layer.phaseOffsetBeats;
							for (const auto& n : layer.notes)
							{
								const double effStart = wrapPositive(n.startBeat - totalSlip, lenBeats);
								if (effStart >= wStart && effStart < wEnd)
								{
									const double beatOffset = effStart - wStart;
									const f_cnt_t sampleOff = std::clamp<f_cnt_t>(
										static_cast<f_cnt_t>(std::llround((beatOffset / std::max(1e-6, deltaBeats)) * static_cast<double>(frames))),
										0, std::max<f_cnt_t>(0, frames - 1));
									const int vel = std::clamp(n.velocity, 1, 127);
									tr->processInEvent(
										MidiEvent(MidiNoteOn, 0, n.key, vel, nullptr, MidiEvent::Source::Internal),
										TimePos(0),
										sampleOff);
									const double offBeat = wrapPositive(effStart + std::max(0.0625, n.lengthBeats), lenBeats);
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
			else if (s.cfg.kind == LoopKind::Pattern
				&& !timelineSuppressLiveMidi
				&& (s.state == LoopTransportState::Playing || s.state == LoopTransportState::Overdubbing))
			{
				PatternStore* ps = Engine::patternStore();
				if (ps && !s.patternLayers.empty())
				{
					const double p0 = s.prevPhaseBeats;
					const double p1 = wrapped ? lenBeats : nextPhase;
					const int tpb = DefaultTicksPerBar / std::max(1, beatsPerBar());
					const f_cnt_t framesPerTick = std::max<f_cnt_t>(
						1,
						static_cast<f_cnt_t>(std::llround(static_cast<double>(frames) / std::max(1e-6, deltaBeats * static_cast<double>(tpb)))));

					auto triggerPatternWindow = [&](double wStart, double wEnd, double windowBaseBeats) {
						for (const auto& layer : s.patternLayers)
						{
							if (layer.muted) { continue; }
							PatternTrack* pt = layer.patternTrack.data();
							if (!pt) { continue; }
							const int patIdx = pt->patternIndex();
							const bar_t patBars = std::max<bar_t>(1, ps->lengthOfPattern(patIdx));
							const int64_t patLenTicks = static_cast<int64_t>(patBars) * DefaultTicksPerBar;
							if (patLenTicks <= 0) { continue; }

							const double totalSlip = s.cfg.phaseOffsetBeats + layer.phaseOffsetBeats;
							const double s0 = wStart + totalSlip;
							const double s1 = wEnd + totalSlip;
							const int64_t firstTick = static_cast<int64_t>(std::ceil(s0 * static_cast<double>(tpb) - 1e-9));
							const int64_t lastTick = static_cast<int64_t>(std::floor(s1 * static_cast<double>(tpb) - 1e-9));

							for (int64_t tk = firstTick; tk <= lastTick; ++tk)
							{
								const tick_t patTick = static_cast<tick_t>(((tk % patLenTicks) + patLenTicks) % patLenTicks);
								const double beatInBlock = windowBaseBeats
									+ (static_cast<double>(tk) / static_cast<double>(tpb) - s0);
								const f_cnt_t sampleOff = std::clamp<f_cnt_t>(
									static_cast<f_cnt_t>(std::llround((beatInBlock / std::max(1e-6, deltaBeats)) * static_cast<double>(frames))),
									0,
									std::max<f_cnt_t>(0, frames - 1));
								if (ps->play(TimePos(patTick), framesPerTick, sampleOff, patIdx))
								{
									s.telPeak.store(std::max(s.telPeak.load(std::memory_order_relaxed), 0.75f),
										std::memory_order_relaxed);
								}
							}
						}
					};

					triggerPatternWindow(p0, p1, 0.0);
					if (wrapped && nextPhase > 0.0)
					{
						triggerPatternWindow(0.0, nextPhase, p1 - p0);
					}
				}
			}

			s.phaseBeats = nextPhase;
		}

		// Update lock-free UI telemetry (audio loops with layers publish phase from processAudioBlockRT to avoid dual-writer jitter)
		if (s.cfg.kind != LoopKind::Audio || s.audioLayers.empty())
		{
			s.telPhase.store(static_cast<float>(std::clamp(s.phaseBeats / lenBeats, 0.0, 1.0)), std::memory_order_relaxed);
		}
		s.telState.store(static_cast<int>(s.state), std::memory_order_relaxed);
		s.telPending.store(static_cast<int>(s.pending), std::memory_order_relaxed);
		const float until = (s.pending != LoopPendingAction::None && s.pendingTriggerBeat >= nextMaster)
			? static_cast<float>(s.pendingTriggerBeat - nextMaster)
			: 0.0f;
		s.telBeatsUntilPending.store(until, std::memory_order_relaxed);
		s.telLengthBeats.store(lenBeats, std::memory_order_relaxed);
		// Gentle peak decay for MIDI & Pattern loops
		if (s.cfg.kind != LoopKind::Audio)
		{
			s.telPeak.store(s.telPeak.load(std::memory_order_relaxed) * 0.90f, std::memory_order_relaxed);
		}
	}

	// RT-safe Looping Flow Selection Preview (MIDI playback & beat clock advance)
	if (m_flowPreviewActive.load(std::memory_order_acquire) && m_flowPreviewLenBeats > 0.2)
	{
		const double lenB = m_flowPreviewLenBeats;
		const double p0 = m_flowPreviewPhaseBeats;
		double pNext = p0 + deltaBeats;
		const bool wrapped = (pNext >= lenB);
		if (wrapped) { pNext = std::fmod(pNext, lenB); }

		if (InstrumentTrack* tr = m_flowPreviewTrack.data(); tr && !m_flowPreviewMidi.empty())
		{
			for (auto it = m_flowPreviewPlayingNotes.begin(); it != m_flowPreviewPlayingNotes.end(); )
			{
				const bool offPassed = (!wrapped && it->offAtLoopBeat >= p0 && it->offAtLoopBeat <= pNext)
					|| (wrapped && (it->offAtLoopBeat >= p0 || it->offAtLoopBeat <= pNext));
				if (offPassed)
				{
					tr->processInEvent(MidiEvent(MidiNoteOff, 0, it->key, 0, nullptr, MidiEvent::Source::Internal));
					it = m_flowPreviewPlayingNotes.erase(it);
				}
				else
				{
					++it;
				}
			}

			auto trigPrev = [&](double wStart, double wEnd) {
				for (const auto& n : m_flowPreviewMidi)
				{
					if (n.startBeat >= wStart && n.startBeat < wEnd)
					{
						const double beatOff = n.startBeat - wStart;
						const f_cnt_t sampleOff = std::clamp<f_cnt_t>(
							static_cast<f_cnt_t>(std::llround((beatOff / std::max(1e-6, deltaBeats)) * static_cast<double>(frames))),
							0, std::max<f_cnt_t>(0, frames - 1));
						const int vel = std::clamp(n.velocity, 1, 127);
						tr->processInEvent(
							MidiEvent(MidiNoteOn, 0, n.key, vel, nullptr, MidiEvent::Source::Internal),
							TimePos(0),
							sampleOff);
						const double offBeat = wrapPositive(n.startBeat + std::max(0.0625, n.lengthBeats), lenB);
						m_flowPreviewPlayingNotes.push_back({n.key, offBeat});
					}
				}
			};
			trigPrev(p0, wrapped ? lenB : pNext);
			if (wrapped && pNext > 0.0) { trigPrev(0.0, pNext); }
		}

		m_flowPreviewPhaseBeats = pNext;
		if (!m_flowPreviewAudio || m_flowPreviewAudio->empty())
		{
			m_flowPreviewPhaseTel.store(static_cast<float>(std::clamp(pNext / lenB, 0.0, 1.0)), std::memory_order_relaxed);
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
	const bool fillOn = m_momentaryFill.load(std::memory_order_relaxed);
	const bool washOn = m_momentaryWash.load(std::memory_order_relaxed);
	const bool tapeStopOn = m_momentaryTapeStop.load(std::memory_order_relaxed);

	// Smooth exponential Tape Stop deceleration (~380ms) & crisp snap-back (~80ms)
	const float tapeAlpha = tapeStopOn
		? (1.0f - std::exp(-1.0f / std::max(1.0f, 0.14f * static_cast<float>(sampleRate))))
		: (1.0f - std::exp(-1.0f / std::max(1.0f, 0.03f * static_cast<float>(sampleRate))));
	const float tapeTarget = tapeStopOn ? 0.0f : 1.0f;
	const float blockStartTapeSpd = m_tapeSpeedCurrent;
	float blockEndTapeSpd = blockStartTapeSpd;

	// Smooth stereo Wash wet envelope
	const float washAlpha = 1.0f - std::exp(-1.0f / std::max(1.0f, 0.04f * static_cast<float>(sampleRate)));
	const bool washBusActive = (m_washDelayBuf.size() == kWashBufFrames)
		&& (m_washSendScratch.size() >= static_cast<size_t>(frames))
		&& (washOn || m_washWetEnv > 0.002f);
	if (washBusActive)
	{
		std::fill_n(m_washSendScratch.begin(), static_cast<size_t>(frames), SampleFrame{0.0f, 0.0f});
	}

	bool anyAudioSlotRan = false;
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
		// Suppress duplicate live deck playback when a Song Editor LoopStateClip is driving this period
		const bool timelineSuppressLiveAudio = (m_timelineSliceCount.load(std::memory_order_relaxed) > 0)
			&& (s.state == LoopTransportState::Playing);
		const bool audible = !timelineSuppressLiveAudio
			&& (s.state == LoopTransportState::Playing || s.state == LoopTransportState::Overdubbing);
		const bool keepPhase = audible || timelineSuppressLiveAudio || (s.state == LoopTransportState::Muted);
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
		const double baseSrRatio = (baseLayer.sampleRate > 0 && sampleRate > 0)
			? (static_cast<double>(baseLayer.sampleRate) / static_cast<double>(sampleRate))
			: 1.0;

		if (!audible)
		{
			// Still advance read head silently so unmuting stays perfectly in phase
			s.audioReadPos = wrapPositive(
				s.audioReadPos + static_cast<double>(frames) * baseSrRatio * static_cast<double>(s.cfg.speedRatio) * static_cast<double>(blockStartTapeSpd),
				baseLen);
			s.telPeak.store(0.0f, std::memory_order_relaxed);
			s.telPhase.store(static_cast<float>(std::clamp(s.audioReadPos / baseLen, 0.0, 1.0)), std::memory_order_relaxed);
			continue;
		}

		anyAudioSlotRan = true;
		float* outL = m_rtMixScratch->group(0).buffer(0);
		float* outR = m_rtMixScratch->group(0).buffer(1);
		std::fill(outL, outL + frames, 0.0f);
		std::fill(outR, outR + frames, 0.0f);

		const int gSteps = fillOn ? 16 : std::clamp(s.cfg.gateSteps, 2, 16);
		const int gPulses = fillOn ? 10 : s.cfg.gatePulses;
		const float gDepth = fillOn ? 0.92f : s.cfg.gateDepth;
		const bool gateActive = fillOn || s.cfg.gateEnabled;
		float blockPeak = 0.0f;
		float slotTapeSpd = blockStartTapeSpd;

		for (f_cnt_t f = 0; f < frames; ++f)
		{
			slotTapeSpd += (tapeTarget - slotTapeSpd) * tapeAlpha;
			const float tapeGain = (slotTapeSpd < 0.04f) ? (slotTapeSpd / 0.04f) : 1.0f;

			const double curPos = s.audioReadPos;
			float sumL = 0.0f;
			float sumR = 0.0f;

			for (const auto& layer : s.audioLayers)
			{
				if (layer.muted || !layer.samples || layer.samples->empty()) { continue; }
				const auto& buf = *layer.samples;
				const size_t len = buf.size();
				const double lenBeats = std::max(kMinLoopBeats, s.cfg.lengthBeats);
				const double layerLen = static_cast<double>(len);
				const double layerPosBase = (len == baseLayer.samples->size())
					? curPos
					: ((curPos / baseLen) * layerLen);
				const double phaseOffFrames = (wrapPositive(s.cfg.phaseOffsetBeats + layer.phaseOffsetBeats, lenBeats) / lenBeats)
					* layerLen;
				double pos = wrapPositive(layerPosBase * static_cast<double>(layer.speedRatio) + phaseOffFrames, layerLen);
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

			// Optional real-time Euclidean rhythmic gate or Momentary Fill stutter
			if (gateActive)
			{
				const int st = static_cast<int>((curPos / baseLen) * static_cast<double>(gSteps)) % gSteps;
				const bool open = euclideanGateActive(st, gSteps, gPulses, fillOn ? 0 : s.cfg.gateRotation);
				const float target = open ? 1.0f : (1.0f - gDepth);
				s.gateEnv += (target - s.gateEnv) * gateAlpha;
				sumL *= s.gateEnv;
				sumR *= s.gateEnv;
			}

			sumL *= tapeGain;
			sumR *= tapeGain;

			if (washBusActive)
			{
				m_washSendScratch[static_cast<size_t>(f)][0] += sumL;
				m_washSendScratch[static_cast<size_t>(f)][1] += sumR;
			}

			outL[f] = sumL;
			outR[f] = sumR;
			blockPeak = std::max(blockPeak, std::max(std::abs(sumL), std::abs(sumR)));

			const double stepMul = baseSrRatio * static_cast<double>(s.cfg.speedRatio) * static_cast<double>(slotTapeSpd);
			s.audioReadPos += stepMul;
			if (s.audioReadPos >= baseLen) { s.audioReadPos = wrapPositive(s.audioReadPos, baseLen); }
		}

		blockEndTapeSpd = slotTapeSpd;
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

	// Momentary Stereo Feedback Wash bus (runs once per frame at true 1x delay rate & trails cleanly even after loop mute)
	if (washBusActive && mixer)
	{
		float* outL = m_rtMixScratch->group(0).buffer(0);
		float* outR = m_rtMixScratch->group(0).buffer(1);
		float washPeak = 0.0f;
		const float targetWet = washOn ? 0.55f : 0.0f;
		const float fb = washOn ? 0.68f : 0.35f;
		const float sendGain = washOn ? 0.70f : 0.0f;

		for (f_cnt_t f = 0; f < frames; ++f)
		{
			m_washWetEnv += (targetWet - m_washWetEnv) * washAlpha;
			const size_t tapL = (m_washWritePos - 4800) & kWashBufMask; // ~100ms @ 48kHz
			const size_t tapR = (m_washWritePos - 7200) & kWashBufMask; // ~150ms @ 48kHz
			const float delL = m_washDelayBuf[tapL][0];
			const float delR = m_washDelayBuf[tapR][1];
			m_washLpL += (delL - m_washLpL) * 0.28f;
			m_washLpR += (delR - m_washLpR) * 0.28f;
			const float inL = m_washSendScratch[static_cast<size_t>(f)][0];
			const float inR = m_washSendScratch[static_cast<size_t>(f)][1];
			m_washDelayBuf[m_washWritePos][0] = std::clamp(inL * sendGain + m_washLpR * fb, -1.5f, 1.5f);
			m_washDelayBuf[m_washWritePos][1] = std::clamp(inR * sendGain + m_washLpL * fb, -1.5f, 1.5f);
			m_washWritePos = (m_washWritePos + 1) & kWashBufMask;
			const float wetL = m_washLpL * m_washWetEnv;
			const float wetR = m_washLpR * m_washWetEnv;
			outL[f] = wetL;
			outR[f] = wetR;
			washPeak = std::max(washPeak, std::max(std::abs(wetL), std::abs(wetR)));
		}

		if (washPeak > 1e-7f)
		{
			m_rtMixScratch->assumeNonSilent(0);
			m_rtMixScratch->assumeNonSilent(1);
			mixer->mixToChannel(*m_rtMixScratch, static_cast<mix_ch_t>(0));
		}
	}

	// Commit Tape Stop speed once per block so all loops brake in 100% locked unison
	if (!anyAudioSlotRan)
	{
		float spd = blockStartTapeSpd;
		for (f_cnt_t f = 0; f < frames; ++f)
		{
			spd += (tapeTarget - spd) * tapeAlpha;
		}
		blockEndTapeSpd = spd;
	}
	m_tapeSpeedCurrent = blockEndTapeSpd;
	m_tapeSpeedTelemetry.store(m_tapeSpeedCurrent, std::memory_order_relaxed);

	// RT-safe Looping Flow Selection Preview audio (routed straight to Master ch 0, bypassing Wash / Tape Stop)
	if (mixer && m_flowPreviewActive.load(std::memory_order_acquire)
		&& m_flowPreviewAudio && !m_flowPreviewAudio->empty())
	{
		const auto& pBuf = *m_flowPreviewAudio;
		const size_t pLen = pBuf.size();
		const double srRatio = (sampleRate > 0 && m_flowPreviewAudioSr > 0)
			? (static_cast<double>(m_flowPreviewAudioSr) / static_cast<double>(sampleRate))
			: 1.0;
		float* outL = m_rtMixScratch->group(0).buffer(0);
		float* outR = m_rtMixScratch->group(0).buffer(1);
		float prevPeak = 0.0f;
		double pos = wrapPositive(m_flowPreviewAudioPos, static_cast<double>(pLen));

		for (f_cnt_t f = 0; f < frames; ++f)
		{
			const size_t i0 = static_cast<size_t>(pos) % pLen;
			const size_t i1 = (i0 + 1) % pLen;
			const float frac = static_cast<float>(pos - std::floor(pos));
			const float l = pBuf[i0][0] + (pBuf[i1][0] - pBuf[i0][0]) * frac;
			const float r = pBuf[i0][1] + (pBuf[i1][1] - pBuf[i0][1]) * frac;
			outL[f] = l;
			outR[f] = r;
			prevPeak = std::max(prevPeak, std::max(std::abs(l), std::abs(r)));
			pos += srRatio;
			if (pos >= static_cast<double>(pLen)) { pos -= static_cast<double>(pLen); }
		}
		m_flowPreviewAudioPos = pos;
		m_flowPreviewPhaseTel.store(
			static_cast<float>(std::clamp(pos / static_cast<double>(pLen), 0.0, 1.0)),
			std::memory_order_relaxed);

		if (prevPeak > 1e-7f)
		{
			m_rtMixScratch->assumeNonSilent(0);
			m_rtMixScratch->assumeNonSilent(1);
			mixer->mixToChannel(*m_rtMixScratch, static_cast<mix_ch_t>(0));
		}
	}

	// Built-in Loop Deck Metronome click (bypasses Wash / Tape Stop; suppressed if Song metronome is already clicking)
	const bool songMetronomeAudible = Engine::getSong()
		&& Engine::getSong()->isPlaying()
		&& Engine::getSong()->metronome().active();
	if (mixer && m_metronomeEnabled.load(std::memory_order_relaxed) && !songMetronomeAudible)
	{
		float* outL = m_rtMixScratch->group(0).buffer(0);
		float* outR = m_rtMixScratch->group(0).buffer(1);
		// Render into m_washSendScratch (pre-allocated to >= frames) or directly per-frame via synthesizeMetronomeBlock
		if (m_washSendScratch.size() >= static_cast<size_t>(frames))
		{
			const float peak = synthesizeMetronomeBlock(
				m_washSendScratch.data(), frames, m_blockPrevBeat, m_blockDeltaBeats, sampleRate, beatsPerBar());
			if (peak > 1e-7f)
			{
				for (f_cnt_t f = 0; f < frames; ++f)
				{
					outL[f] = m_washSendScratch[static_cast<size_t>(f)][0];
					outR[f] = m_washSendScratch[static_cast<size_t>(f)][1];
				}
				m_rtMixScratch->assumeNonSilent(0);
				m_rtMixScratch->assumeNonSilent(1);
				mixer->mixToChannel(*m_rtMixScratch, static_cast<mix_ch_t>(0));
			}
		}
	}
}

float LoopDeckEngine::synthesizeMetronomeBlock(
	SampleFrame* out,
	f_cnt_t frames,
	double prevBeat,
	double deltaBeats,
	sample_rate_t sampleRate,
	int beatsPerBarArg) noexcept
{
	if (!out || frames <= 0 || sampleRate <= 0) { return 0.0f; }

	const float gain = m_metronomeGain.load(std::memory_order_relaxed);
	const bool enabled = m_metronomeEnabled.load(std::memory_order_relaxed);
	if (!enabled || gain <= 1e-5f)
	{
		std::fill_n(out, static_cast<size_t>(frames), SampleFrame{0.0f, 0.0f});
		m_clickEnv = 0.0f;
		return 0.0f;
	}

	const int bpb = std::max(1, beatsPerBarArg);
	const double srD = static_cast<double>(sampleRate);
	const double beatsPerFrame = (frames > 0 && deltaBeats > 0.0)
		? (deltaBeats / static_cast<double>(frames))
		: 0.0;

	constexpr float kTwoPi = 6.28318530717958647692f;
	float peak = 0.0f;

	for (f_cnt_t f = 0; f < frames; ++f)
	{
		const double curBeat = prevBeat + beatsPerFrame * static_cast<double>(f);
		const int64_t beatIdx = static_cast<int64_t>(std::floor(curBeat + 1e-7));
		if (deltaBeats > 0.0 && beatIdx != m_lastClickBeatIdx)
		{
			m_lastClickBeatIdx = beatIdx;
			const int beatInBar = static_cast<int>(((beatIdx % bpb) + bpb) % bpb);
			m_clickIsDownbeat = (beatInBar == 0);
			// Crisp woodblock/clave two-harmonic click: accented downbeat (1500Hz), crisp offbeat (980Hz)
			const float freqHz = m_clickIsDownbeat ? 1500.0f : 980.0f;
			const float decaySec = m_clickIsDownbeat ? 0.024f : 0.017f;
			m_clickPhase = 0.0f;
			m_clickPhaseInc = kTwoPi * freqHz / static_cast<float>(srD);
			m_clickDecay = std::exp(-1.0f / std::max(1.0f, decaySec * static_cast<float>(srD)));
			m_clickEnv = m_clickIsDownbeat ? 0.85f : 0.52f;
		}

		float sample = 0.0f;
		if (m_clickEnv > 1e-5f)
		{
			const float fundamental = std::sin(m_clickPhase);
			const float harmonic = std::sin(m_clickPhase * 2.0f) * 0.35f;
			sample = (fundamental + harmonic) * m_clickEnv * gain;
			m_clickPhase += m_clickPhaseInc;
			if (m_clickPhase >= kTwoPi) { m_clickPhase -= kTwoPi; }
			m_clickEnv *= m_clickDecay;
		}
		else
		{
			m_clickEnv = 0.0f;
		}

		out[f][0] = sample;
		out[f][1] = sample;
		peak = std::max(peak, std::abs(sample));
	}
	return peak;
}

void LoopDeckEngine::captureLiveMidiRT(InstrumentTrack* track, const MidiEvent& ev) noexcept
{
	if (!m_active.load(std::memory_order_relaxed)) { return; }
	if (ev.type() != MidiNoteOn && ev.type() != MidiNoteOff) { return; }
	if (ev.source() == MidiEvent::Source::Internal) { return; } // Avoid feedback loop from our own playback!

	const bool isNoteOn = (ev.type() == MidiNoteOn && ev.velocity() > 0);
	const double nowBeat = m_masterBeat.load(std::memory_order_relaxed);

	// 1. Always push into lock-free MIDI retrospective ring (per-slot seqlock prevents torn reads)
	m_retroMidiRing.push(RetroMidiEvent{
		nowBeat, track, ev.key(), ev.velocity(), isNoteOn
	});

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

		const bool openEndedRec = (s.state == LoopTransportState::Recording && s.cfg.autoLength);
		const double lenBeats = openEndedRec
			? kMaxLoopBeats
			: std::max(kMinLoopBeats, s.cfg.lengthBeats);
		const double curBpm = std::max(20.0, m_lastBpm.load(std::memory_order_relaxed));
		const double curPhase = openEndedRec
			? std::clamp(s.recElapsedSeconds * (curBpm / 60.0), 0.0, kMaxLoopBeats - 1e-4)
			: std::clamp(s.phaseBeats, 0.0, lenBeats - 1e-4);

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
					if (dur <= 0.0) { dur = openEndedRec ? 0.0625 : (dur + lenBeats); }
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
	// Tick held wall-clock footswitch/pedal gestures even if no new RT commits arrived
	const int64_t nowMs = monotonicMs();
	tickPedalGesturesInternal(nowMs, true);

	if (!m_hasPendingMainEvents.exchange(false, std::memory_order_acq_rel))
	{
		return;
	}

	if (m_pendingStateUiRefresh.exchange(false, std::memory_order_acq_rel))
	{
		emit statesChanged();
		emit deckChanged();
	}

	std::vector<PendingAudioCommit> audioCommits;
	std::vector<PendingMidiCommit> midiCommits;
	std::vector<PendingRetroCycleCommit> retroCommits;
	std::vector<PendingMidiControlEvent> midiControlEvents;
	{
		std::lock_guard<std::mutex> cLock(m_commitMutex);
		audioCommits = std::move(m_pendingAudioCommits);
		midiCommits = std::move(m_pendingMidiCommits);
		retroCommits = std::move(m_pendingRetroCommits);
		midiControlEvents = std::move(m_pendingMidiControlEvents);
		m_pendingAudioCommits.clear();
		m_pendingAudioCommits.reserve(8);
		m_pendingMidiCommits.clear();
		m_pendingRetroCommits.clear();
		m_pendingMidiControlEvents.clear();
	}

	for (const auto& rc : retroCommits)
	{
		commitRetrospectiveWindow(
			rc.loopId,
			rc.windowStartBeat,
			rc.windowEndBeat,
			rc.endRetroAudioFrame,
			rc.bpmAtCommit,
			rc.sampleRate,
			QStringLiteral("Retro T"));
	}

	for (const auto& mce : midiControlEvents)
	{
		if (m_midiLearnActive.load(std::memory_order_relaxed))
		{
			if (!mce.pressed) { continue; }
			LoopMidiBinding learned;
			learned.channel = mce.channel;
			learned.isNote = mce.isNote;
			learned.number = mce.number;
			{
				std::lock_guard<std::mutex> lock(m_mutex);
				learned.target = m_midiLearnTarget;
				learned.targetId = m_midiLearnTargetId;
				m_midiLearnActive.store(false, std::memory_order_relaxed);
				refreshMidiInterestLocked();
			}
			addMidiBinding(learned);
			if (auto* imm = InteractionModeManager::instance())
			{
				imm->leaveMode(InteractionMode::LoopDeckMidiLearn, this);
			}
			emit midiLearnChanged(false, QString());
			emit statusMessage(tr("MIDI Learned %1 %2 (Ch %3)")
				.arg(learned.isNote ? tr("Note") : tr("CC"))
				.arg(learned.number)
				.arg(learned.channel + 1));
			continue;
		}

		std::vector<LoopMidiBinding> matched;
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			for (const auto& b : m_midiBindings)
			{
				if (b.isNote == mce.isNote && b.number == mce.number
					&& (b.channel < 0 || b.channel == mce.channel))
				{
					matched.push_back(b);
				}
			}
		}
		for (const auto& b : matched)
		{
			dispatchBindingAction(b, mce.pressed, mce.timestampMs);
		}
	}

	auto alignInitialRecordedPhase = [this](uint32_t loopId, double recStartMasterBeat) {
		std::lock_guard<std::mutex> lock(m_mutex);
		LoopSlot* s = findSlotLocked(loopId);
		if (!s) { return; }
		const double lenBeats = std::max(kMinLoopBeats, s->cfg.lengthBeats);
		const double relPhase = wrapPositive(recStartMasterBeat, lenBeats);
		if (relPhase <= 1e-4 || (lenBeats - relPhase) <= 1e-4)
		{
			syncSlotPhaseToMasterLocked(*s, m_masterBeat.load(std::memory_order_relaxed));
			return;
		}
		const bool hasOtherLoops = std::any_of(m_slots.begin(), m_slots.end(), [loopId](const auto& other) {
			return other && other->cfg.id != loopId
				&& (!other->audioLayers.empty() || !other->midiLayers.empty() || !other->patternLayers.empty());
		});
		const double phaseShift = wrapPositive(-relPhase, lenBeats);
		if (!hasOtherLoops)
		{
			const double shiftedMaster = m_masterBeat.load(std::memory_order_relaxed) + phaseShift;
			m_masterBeat.store(shiftedMaster, std::memory_order_relaxed);
			m_retroMidiRing.transformAll([phaseShift](RetroMidiEvent& ev) {
				if (ev.beat > 0.0 || ev.key != 0) { ev.beat += phaseShift; }
			});
			s->cfg.phaseOffsetBeats = 0.0;
			s->telPhaseOffsetFrac.store(0.0f, std::memory_order_relaxed);
			syncSlotPhaseToMasterLocked(*s, shiftedMaster);
		}
		else
		{
			s->cfg.phaseOffsetBeats = phaseShift;
			s->telPhaseOffsetFrac.store(static_cast<float>(phaseShift / lenBeats), std::memory_order_relaxed);
			syncSlotPhaseToMasterLocked(*s, m_masterBeat.load(std::memory_order_relaxed));
		}
	};

	for (auto& ac : audioCommits)
	{
		if (ac.frameCount > 0 && ac.frameCount < ac.samples.size())
		{
			ac.samples.resize(ac.frameCount);
			ac.samples.shrink_to_fit();
		}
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
		else if (ac.syncFreeLengthBeats && !ac.samples.empty() && ac.sampleRate > 0 && ac.bpmAtRecord > 20.0)
		{
			const double sec = static_cast<double>(ac.samples.size()) / static_cast<double>(ac.sampleRate);
			double newBeats = std::clamp(sec * (ac.bpmAtRecord / 60.0), kMinLoopBeats, kMaxLoopBeats);
			const int bpb = std::max(1, beatsPerBar());
			if (quantizeMode() == LoopQuantizeMode::Bar && newBeats >= static_cast<double>(bpb) * 0.75)
			{
				const double bars = std::max(1.0, std::round(newBeats / static_cast<double>(bpb)));
				newBeats = std::clamp(bars * static_cast<double>(bpb), kMinLoopBeats, kMaxLoopBeats);
			}
			else if (quantizeMode() == LoopQuantizeMode::Beat && newBeats >= 0.75)
			{
				newBeats = std::clamp(std::round(newBeats), kMinLoopBeats, kMaxLoopBeats);
			}
			std::lock_guard<std::mutex> lock(m_mutex);
			if (LoopSlot* s = findSlotLocked(ac.loopId))
			{
				s->cfg.lengthBeats = newBeats;
				s->cfg.stepsPerCycle = std::clamp(static_cast<int>(std::lround(newBeats * 4.0)), 2, 64);
				s->telLengthBeats.store(newBeats, std::memory_order_relaxed);
			}
		}

		// Phase-align mid-cycle overdubs into the base loop's cycle length so L1 plays at the exact beat it was recorded
		if (!ac.isInitialLoop && ac.targetCycleFrames > 0 && !ac.samples.empty())
		{
			const size_t cycle = ac.targetCycleFrames;
			std::vector<SampleFrame> aligned(cycle, SampleFrame{0.0f, 0.0f});
			const size_t startOff = ac.overdubStartPos % cycle;
			const size_t count = ac.samples.size();
			for (size_t i = 0; i < count; ++i)
			{
				const size_t dst = (startOff + i) % cycle;
				aligned[dst][0] += ac.samples[i][0];
				aligned[dst][1] += ac.samples[i][1];
			}
			ac.samples = std::move(aligned);
		}

		addAudioLayerDirect(ac.loopId, std::move(ac.samples), ac.sampleRate, QString(), true);
		if (ac.isInitialLoop)
		{
			alignInitialRecordedPhase(ac.loopId, ac.recStartMasterBeat);
		}

		// Release temporary 3-minute recording buffer once finished so idle loops hold 0 MB
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			if (LoopSlot* s = findSlotLocked(ac.loopId))
			{
				if (s->state != LoopTransportState::Recording && s->state != LoopTransportState::Overdubbing)
				{
					std::vector<SampleFrame>().swap(s->recAudioBuf);
				}
			}
		}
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
		else if (mc.isInitialLoop && mc.recordedBeats > 0.2)
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			if (LoopSlot* s = findSlotLocked(mc.loopId); s && s->cfg.autoLength)
			{
				const int bpb = std::max(1, beatsPerBar());
				double newBeats = std::clamp(mc.recordedBeats, kMinLoopBeats, kMaxLoopBeats);
				if (quantizeMode() == LoopQuantizeMode::Bar && newBeats >= static_cast<double>(bpb) * 0.75)
				{
					newBeats = std::clamp(std::max(1.0, std::round(newBeats / static_cast<double>(bpb))) * static_cast<double>(bpb),
						kMinLoopBeats, kMaxLoopBeats);
				}
				s->cfg.lengthBeats = newBeats;
				s->cfg.stepsPerCycle = std::clamp(static_cast<int>(std::lround(newBeats * 4.0)), 2, 64);
				s->telLengthBeats.store(newBeats, std::memory_order_relaxed);
			}
		}
		addMidiLayerDirect(mc.loopId, std::move(mc.notes), QString());
		if (mc.isInitialLoop)
		{
			alignInitialRecordedPhase(mc.loopId, mc.recStartMasterBeat);
		}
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
	return !m_slots.empty() || !m_states.empty() || !m_midiBindings.empty()
		|| m_metronomeEnabled.load(std::memory_order_relaxed);
}

void LoopDeckEngine::saveSettings(QDomDocument& doc, QDomElement& parent) const
{
	std::lock_guard<std::mutex> lock(m_mutex);
	if (m_slots.empty() && m_states.empty() && m_midiBindings.empty()
		&& !m_metronomeEnabled.load(std::memory_order_relaxed))
	{
		return;
	}

	QDomElement root = doc.createElement(QStringLiteral("loopdeck"));
	root.setAttribute(QStringLiteral("quantize"), m_quantizeMode.load(std::memory_order_relaxed));
	root.setAttribute(QStringLiteral("capturemode"), m_captureMode.load(std::memory_order_relaxed));
	root.setAttribute(QStringLiteral("clockmode"), m_clockMode.load(std::memory_order_relaxed));
	root.setAttribute(QStringLiteral("metronome"), m_metronomeEnabled.load(std::memory_order_relaxed) ? 1 : 0);
	root.setAttribute(QStringLiteral("metronome_gain"), static_cast<double>(m_metronomeGain.load(std::memory_order_relaxed)));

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
		le.setAttribute(QStringLiteral("autolength"), s->cfg.autoLength ? 1 : 0);
		le.setAttribute(QStringLiteral("phaseoffset"), s->cfg.phaseOffsetBeats);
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
			ae.setAttribute(QStringLiteral("id"), static_cast<qulonglong>(al.id));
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
			ae.setAttribute(QStringLiteral("phaseoffset"), al.phaseOffsetBeats);
			le.appendChild(ae);
		}

		for (const auto& ml : s->midiLayers)
		{
			QDomElement me = doc.createElement(QStringLiteral("midilayer"));
			me.setAttribute(QStringLiteral("id"), static_cast<qulonglong>(ml.id));
			me.setAttribute(QStringLiteral("name"), ml.name);
			me.setAttribute(QStringLiteral("muted"), ml.muted ? 1 : 0);
			me.setAttribute(QStringLiteral("phaseoffset"), ml.phaseOffsetBeats);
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

		for (const auto& pl : s->patternLayers)
		{
			QDomElement pe = doc.createElement(QStringLiteral("patternlayer"));
			pe.setAttribute(QStringLiteral("id"), static_cast<qulonglong>(pl.id));
			pe.setAttribute(QStringLiteral("name"), pl.name);
			pe.setAttribute(QStringLiteral("patternname"),
				pl.patternTrack ? pl.patternTrack->name() : pl.patternName);
			pe.setAttribute(QStringLiteral("patternindex"),
				pl.patternTrack ? pl.patternTrack->patternIndex() : pl.patternIndex);
			pe.setAttribute(QStringLiteral("muted"), pl.muted ? 1 : 0);
			pe.setAttribute(QStringLiteral("phaseoffset"), pl.phaseOffsetBeats);
			le.appendChild(pe);
		}

		root.appendChild(le);
	}

	// Phase 2: Save Latched Performance States
	if (!m_states.empty())
	{
		QDomElement statesEl = doc.createElement(QStringLiteral("states"));
		for (const auto& st : m_states)
		{
			QDomElement se = doc.createElement(QStringLiteral("state"));
			se.setAttribute(QStringLiteral("id"), static_cast<qulonglong>(st.id));
			se.setAttribute(QStringLiteral("name"), st.name);
			for (const auto& entry : st.loops)
			{
				QDomElement ee = doc.createElement(QStringLiteral("entry"));
				ee.setAttribute(QStringLiteral("loopid"), static_cast<qulonglong>(entry.loopId));
				ee.setAttribute(QStringLiteral("active"), entry.active ? 1 : 0);
				ee.setAttribute(QStringLiteral("stopped"), entry.stopped ? 1 : 0);
				ee.setAttribute(QStringLiteral("speed"), entry.speedRatio);
				ee.setAttribute(QStringLiteral("reversed"), entry.reversed ? 1 : 0);
				ee.setAttribute(QStringLiteral("gate"), entry.gateEnabled ? 1 : 0);
				for (const auto& ls : entry.layers)
				{
					QDomElement lse = doc.createElement(QStringLiteral("layer"));
					lse.setAttribute(QStringLiteral("layerid"), static_cast<qulonglong>(ls.layerId));
					lse.setAttribute(QStringLiteral("muted"), ls.muted ? 1 : 0);
					lse.setAttribute(QStringLiteral("gain"), ls.gain);
					ee.appendChild(lse);
				}
				se.appendChild(ee);
			}
			statesEl.appendChild(se);
		}
		root.appendChild(statesEl);
	}

	// Phase 2: Save MIDI / Footswitch Bindings
	if (!m_midiBindings.empty())
	{
		QDomElement bindEl = doc.createElement(QStringLiteral("bindings"));
		for (const auto& b : m_midiBindings)
		{
			QDomElement be = doc.createElement(QStringLiteral("binding"));
			be.setAttribute(QStringLiteral("channel"), b.channel);
			be.setAttribute(QStringLiteral("isnote"), b.isNote ? 1 : 0);
			be.setAttribute(QStringLiteral("number"), b.number);
			be.setAttribute(QStringLiteral("target"), static_cast<int>(b.target));
			be.setAttribute(QStringLiteral("targetid"), static_cast<qulonglong>(b.targetId));
			bindEl.appendChild(be);
		}
		root.appendChild(bindEl);
	}

	parent.appendChild(root);
}

void LoopDeckEngine::loadSettings(const QDomElement& elem)
{
	clearDeckStateOnly();
	if (elem.isNull())
	{
		emit flowPreviewChanged(false);
		emit metronomeChanged(false);
		emit statesChanged();
		emit midiBindingsChanged();
		emit deckChanged();
		return;
	}

	m_quantizeMode.store(elem.attribute(QStringLiteral("quantize"), QStringLiteral("2")).toInt(), std::memory_order_relaxed);
	m_captureMode.store(
		std::clamp(elem.attribute(QStringLiteral("capturemode"), QStringLiteral("2")).toInt(), 0, 2),
		std::memory_order_relaxed);
	m_clockMode.store(elem.attribute(QStringLiteral("clockmode"), QStringLiteral("0")).toInt(), std::memory_order_relaxed);
	m_metronomeEnabled.store(elem.attribute(QStringLiteral("metronome"), QStringLiteral("0")).toInt() != 0, std::memory_order_relaxed);
	m_metronomeGain.store(
		std::clamp(static_cast<float>(elem.attribute(QStringLiteral("metronome_gain"), QStringLiteral("0.65")).toDouble()), 0.0f, 1.5f),
		std::memory_order_relaxed);
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		refreshActiveFlagLocked();
	}

	const QDir workDir(ConfigManager::inst()->workingDir());
	std::unordered_map<uint32_t, uint32_t> loopIdMap;
	std::unordered_map<uint32_t, uint32_t> layerIdMap;
	std::unordered_map<uint32_t, uint32_t> stateIdMap;

	for (QDomElement le = elem.firstChildElement(QStringLiteral("loop")); !le.isNull();
		le = le.nextSiblingElement(QStringLiteral("loop")))
	{
		const uint32_t oldLoopId = static_cast<uint32_t>(le.attribute(QStringLiteral("id"), QStringLiteral("0")).toULongLong());
		const auto kind = static_cast<LoopKind>(le.attribute(QStringLiteral("kind"), QStringLiteral("0")).toInt());
		const QString name = le.attribute(QStringLiteral("name"));
		const double lenBeats = le.attribute(QStringLiteral("lengthbeats"), QStringLiteral("4")).toDouble();
		const int mixerCh = le.attribute(QStringLiteral("mixerch"), QStringLiteral("0")).toInt();
		const QString instName = le.attribute(QStringLiteral("insttrack"));

		const uint32_t lid = addLoop(kind, name, lenBeats, mixerCh, findInstrumentTrackByName(instName));
		if (lid == 0) { continue; }
		if (oldLoopId != 0) { loopIdMap[oldLoopId] = lid; }

		LoopSlotConfig cfg;
		if (getLoopConfig(lid, cfg))
		{
			cfg.instrumentTrackName = instName;
			cfg.autoLength = le.attribute(QStringLiteral("autolength"), QStringLiteral("1")).toInt() != 0;
			cfg.phaseOffsetBeats = le.attribute(QStringLiteral("phaseoffset"), QStringLiteral("0")).toDouble();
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
			const uint32_t oldLayerId = static_cast<uint32_t>(ae.attribute(QStringLiteral("id"), QStringLiteral("0")).toULongLong());
			QString wavPath = ae.attribute(QStringLiteral("wav"));
			if (!wavPath.isEmpty())
			{
				if (wavPath.startsWith(PathUtil::basePrefix(PathUtil::Base::LocalDir))
					|| PathUtil::baseLookup(wavPath) != PathUtil::Base::Absolute)
				{
					wavPath = PathUtil::toAbsolute(wavPath);
				}
				else if (QFileInfo(wavPath).isRelative())
				{
					wavPath = workDir.absoluteFilePath(wavPath);
				}
			}
			std::vector<SampleFrame> samples;
			sample_rate_t sr = 48000;
			if (loadAudioLayerWav(wavPath, samples, sr))
			{
				const uint32_t layerId = addAudioLayerDirect(lid, std::move(samples), sr, ae.attribute(QStringLiteral("name")), false);
				if (layerId != 0)
				{
					if (oldLayerId != 0) { layerIdMap[oldLayerId] = layerId; }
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
					setLayerPhaseOffset(lid, layerId, ae.attribute(QStringLiteral("phaseoffset"), QStringLiteral("0")).toDouble());
				}
			}
		}

		for (QDomElement me = le.firstChildElement(QStringLiteral("midilayer")); !me.isNull();
			me = me.nextSiblingElement(QStringLiteral("midilayer")))
		{
			const uint32_t oldLayerId = static_cast<uint32_t>(me.attribute(QStringLiteral("id"), QStringLiteral("0")).toULongLong());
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
			if (layerId != 0)
			{
				if (oldLayerId != 0) { layerIdMap[oldLayerId] = layerId; }
				if (me.attribute(QStringLiteral("muted"), QStringLiteral("0")).toInt() != 0)
				{
					setLayerMuted(lid, layerId, true);
				}
				setLayerPhaseOffset(lid, layerId, me.attribute(QStringLiteral("phaseoffset"), QStringLiteral("0")).toDouble());
			}
		}

		for (QDomElement pe = le.firstChildElement(QStringLiteral("patternlayer")); !pe.isNull();
			pe = pe.nextSiblingElement(QStringLiteral("patternlayer")))
		{
			const uint32_t oldLayerId = static_cast<uint32_t>(pe.attribute(QStringLiteral("id"), QStringLiteral("0")).toULongLong());
			const QString pName = pe.attribute(QStringLiteral("patternname"));
			const int pIdx = pe.attribute(QStringLiteral("patternindex"), QStringLiteral("0")).toInt();
			PatternTrack* foundPt = nullptr;
			for (PatternTrack* pt : availablePatternTracks())
			{
				if (pt && !pName.isEmpty() && pt->name() == pName)
				{
					foundPt = pt;
					break;
				}
			}
			if (!foundPt)
			{
				foundPt = PatternTrack::findPatternTrack(pIdx);
			}

			uint32_t layerId = 0;
			{
				std::lock_guard<std::mutex> lock(m_mutex);
				if (LoopSlot* s = findSlotLocked(lid); s && s->cfg.kind == LoopKind::Pattern)
				{
					layerId = m_nextLayerId++;
					PatternLoopLayer pl;
					pl.id = layerId;
					pl.name = pe.attribute(QStringLiteral("name"), pName);
					pl.patternName = pName;
					pl.patternIndex = pIdx;
					pl.patternTrack = foundPt;
					pl.muted = pe.attribute(QStringLiteral("muted"), QStringLiteral("0")).toInt() != 0;
					pl.phaseOffsetBeats = pe.attribute(QStringLiteral("phaseoffset"), QStringLiteral("0")).toDouble();
					s->patternLayers.push_back(std::move(pl));
					s->telLayerCount.store(static_cast<int>(s->patternLayers.size()), std::memory_order_relaxed);
				}
			}
			if (layerId != 0 && oldLayerId != 0)
			{
				layerIdMap[oldLayerId] = layerId;
			}
		}

		// Start restored loops cleanly stopped (ready to launch)
		stopLoop(lid);
	}

	// Phase 2: Restore Latched States (preserving saved state IDs so loaded Virtual Tracks & clips bind 1:1)
	if (QDomElement statesEl = elem.firstChildElement(QStringLiteral("states")); !statesEl.isNull())
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		for (QDomElement se = statesEl.firstChildElement(QStringLiteral("state")); !se.isNull();
			se = se.nextSiblingElement(QStringLiteral("state")))
		{
			const uint32_t oldStId = static_cast<uint32_t>(se.attribute(QStringLiteral("id"), QStringLiteral("0")).toULongLong());
			LoopDeckState st;
			if (oldStId != 0 && findStateLocked(oldStId) == nullptr)
			{
				st.id = oldStId;
				m_nextStateId = std::max(m_nextStateId, oldStId + 1u);
			}
			else
			{
				st.id = m_nextStateId++;
			}
			st.name = se.attribute(QStringLiteral("name"), QStringLiteral("State %1").arg(st.id));
			if (oldStId != 0) { stateIdMap[oldStId] = st.id; }
			for (QDomElement ee = se.firstChildElement(QStringLiteral("entry")); !ee.isNull();
				ee = ee.nextSiblingElement(QStringLiteral("entry")))
			{
				const uint32_t oldLid = static_cast<uint32_t>(ee.attribute(QStringLiteral("loopid"), QStringLiteral("0")).toULongLong());
				auto lIt = loopIdMap.find(oldLid);
				if (lIt == loopIdMap.end()) { continue; }
				LoopEntrySnapshot entry;
				entry.loopId = lIt->second;
				entry.active = ee.attribute(QStringLiteral("active"), QStringLiteral("1")).toInt() != 0;
				entry.stopped = ee.attribute(QStringLiteral("stopped"), QStringLiteral("0")).toInt() != 0;
				entry.speedRatio = ee.attribute(QStringLiteral("speed"), QStringLiteral("1")).toFloat();
				entry.reversed = ee.attribute(QStringLiteral("reversed"), QStringLiteral("0")).toInt() != 0;
				entry.gateEnabled = ee.attribute(QStringLiteral("gate"), QStringLiteral("0")).toInt() != 0;
				for (QDomElement lse = ee.firstChildElement(QStringLiteral("layer")); !lse.isNull();
					lse = lse.nextSiblingElement(QStringLiteral("layer")))
				{
					const uint32_t oldLay = static_cast<uint32_t>(lse.attribute(QStringLiteral("layerid"), QStringLiteral("0")).toULongLong());
					auto layIt = layerIdMap.find(oldLay);
					if (layIt == layerIdMap.end()) { continue; }
					LoopLayerSnapshot ls;
					ls.layerId = layIt->second;
					ls.muted = lse.attribute(QStringLiteral("muted"), QStringLiteral("0")).toInt() != 0;
					ls.gain = lse.attribute(QStringLiteral("gain"), QStringLiteral("1")).toFloat();
					entry.layers.push_back(ls);
				}
				st.loops.push_back(std::move(entry));
			}
			// Backwards-compat: older projects saved while transport was paused stored stopped=1, active=0
			// on every populated loop. Normalize those entries to active=1, stopped=0 so recalling them plays cleanly.
			bool anyPopulated = false;
			bool allPopulatedStopped = true;
			for (const auto& e : st.loops)
			{
				if (!e.layers.empty())
				{
					anyPopulated = true;
					if (!e.stopped || e.active)
					{
						allPopulatedStopped = false;
						break;
					}
				}
			}
			if (anyPopulated && allPopulatedStopped)
			{
				for (auto& e : st.loops)
				{
					if (!e.layers.empty())
					{
						e.active = true;
						e.stopped = false;
					}
				}
			}
			m_states.push_back(std::move(st));
		}
		m_loadedStateIdMap = stateIdMap;
	}

	// Phase 2: Restore MIDI / Footswitch Bindings
	if (QDomElement bindEl = elem.firstChildElement(QStringLiteral("bindings")); !bindEl.isNull())
	{
		for (QDomElement be = bindEl.firstChildElement(QStringLiteral("binding")); !be.isNull();
			be = be.nextSiblingElement(QStringLiteral("binding")))
		{
			LoopMidiBinding b;
			b.channel = be.attribute(QStringLiteral("channel"), QStringLiteral("-1")).toInt();
			b.isNote = be.attribute(QStringLiteral("isnote"), QStringLiteral("0")).toInt() != 0;
			b.number = be.attribute(QStringLiteral("number"), QStringLiteral("64")).toInt();
			b.target = static_cast<LoopBindingTarget>(be.attribute(QStringLiteral("target"), QStringLiteral("0")).toInt());
			const uint32_t rawTargetId = static_cast<uint32_t>(be.attribute(QStringLiteral("targetid"), QStringLiteral("0")).toULongLong());
			if (b.target == LoopBindingTarget::RecallState)
			{
				auto sIt = stateIdMap.find(rawTargetId);
				b.targetId = (sIt != stateIdMap.end()) ? sIt->second : rawTargetId;
			}
			else if (b.target == LoopBindingTarget::LoopPrimaryPedal
				|| b.target == LoopBindingTarget::LoopMute
				|| b.target == LoopBindingTarget::LoopCommitRetro)
			{
				auto lIt = loopIdMap.find(rawTargetId);
				b.targetId = (lIt != loopIdMap.end()) ? lIt->second : rawTargetId;
			}
			else
			{
				b.targetId = 0;
			}
			addMidiBinding(b);
		}
	}

	resolveInstrumentTargets();
	emit statesChanged();
	emit midiBindingsChanged();
	emit deckChanged();
}

void LoopDeckEngine::resolveInstrumentTargets()
{
	std::vector<InstrumentTrack*> resolved;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		for (auto& s : m_slots)
		{
			if (s && s->cfg.kind == LoopKind::Midi && !s->cfg.instrumentTrack && !s->cfg.instrumentTrackName.isEmpty())
			{
				InstrumentTrack* tr = findInstrumentTrackByName(s->cfg.instrumentTrackName);
				s->cfg.instrumentTrack = tr;
				if (tr) { resolved.push_back(tr); }
			}
			else if (s && s->cfg.kind == LoopKind::Pattern)
			{
				const auto allPats = availablePatternTracks();
				for (auto& pl : s->patternLayers)
				{
					if (!pl.patternTrack)
					{
						for (PatternTrack* pt : allPats)
						{
							if (pt && !pl.patternName.isEmpty() && pt->name() == pl.patternName)
							{
								pl.patternTrack = pt;
								break;
							}
						}
						if (!pl.patternTrack)
						{
							pl.patternTrack = PatternTrack::findPatternTrack(pl.patternIndex);
						}
					}
				}
			}
		}
	}
	for (InstrumentTrack* tr : resolved)
	{
		watchInstrumentTrack(tr);
	}
}

// ============================================================================
// Phase 2: Latched Performance States (Intro / Verse / Chorus / Bridge)
// ============================================================================

LoopDeckState* LoopDeckEngine::findStateLocked(uint32_t stateId)
{
	for (auto& st : m_states)
	{
		if (st.id == stateId) { return &st; }
	}
	return nullptr;
}

const LoopDeckState* LoopDeckEngine::findStateLocked(uint32_t stateId) const
{
	for (const auto& st : m_states)
	{
		if (st.id == stateId) { return &st; }
	}
	return nullptr;
}

LoopDeckState LoopDeckEngine::buildStateSnapshotLocked(uint32_t id, const QString& name) const
{
	LoopDeckState st;
	st.id = id;
	st.name = name;
	for (const auto& s : m_slots)
	{
		if (!s) { continue; }
		const bool hasLayers = !s->audioLayers.empty() || !s->midiLayers.empty() || !s->patternLayers.empty();
		LoopEntrySnapshot entry;
		entry.loopId = s->cfg.id;
		// A State captures which populated loops/layers are ON vs Muted — NOT whether
		// transport happened to be paused when the user clicked Save/Update State.
		entry.stopped = !hasLayers;
		entry.active = hasLayers && (s->state != LoopTransportState::Muted);
		entry.speedRatio = s->cfg.speedRatio;
		entry.reversed = s->cfg.reversed;
		entry.gateEnabled = s->cfg.gateEnabled;
		for (const auto& al : s->audioLayers)
		{
			entry.layers.push_back({al.id, al.muted, al.gain});
		}
		for (const auto& ml : s->midiLayers)
		{
			entry.layers.push_back({ml.id, ml.muted, 1.0f});
		}
		for (const auto& pl : s->patternLayers)
		{
			entry.layers.push_back({pl.id, pl.muted, 1.0f});
		}
		st.loops.push_back(std::move(entry));
	}
	return st;
}

void LoopDeckEngine::applyStateLocked(const LoopDeckState& st, double nowBeat, bool keepStopped) noexcept
{
	for (const auto& entry : st.loops)
	{
		LoopSlot* s = findSlotLocked(entry.loopId);
		if (!s) { continue; }

		s->cfg.speedRatio = std::clamp(entry.speedRatio, 0.25f, 4.0f);
		s->cfg.reversed = entry.reversed;
		s->cfg.gateEnabled = entry.gateEnabled;

		for (const auto& ls : entry.layers)
		{
			for (auto& al : s->audioLayers)
			{
				if (al.id == ls.layerId)
				{
					al.muted = ls.muted;
					al.gain = std::clamp(ls.gain, 0.0f, 2.0f);
					break;
				}
			}
			for (auto& ml : s->midiLayers)
			{
				if (ml.id == ls.layerId)
				{
					ml.muted = ls.muted;
					break;
				}
			}
			for (auto& pl : s->patternLayers)
			{
				if (pl.id == ls.layerId)
				{
					pl.muted = ls.muted;
					break;
				}
			}
		}

		const bool hasLayers = !s->audioLayers.empty() || !s->midiLayers.empty() || !s->patternLayers.empty();
		if (!hasLayers) { continue; }

		const bool isActive = entry.active && !entry.stopped;
		if (keepStopped)
		{
			silencePlayingMidiNotesRT(*s);
			s->state = isActive ? LoopTransportState::Stopped : LoopTransportState::Muted;
			s->phaseBeats = 0.0;
			s->prevPhaseBeats = 0.0;
			s->audioReadPos = 0.0;
			closeOpenPrintSegmentLocked(*s, nowBeat);
		}
		else if (isActive)
		{
			if (s->state == LoopTransportState::Stopped)
			{
				syncSlotPhaseToMasterLocked(*s, nowBeat);
			}
			s->state = LoopTransportState::Playing;
			if (m_printingToSong.load(std::memory_order_relaxed) && !s->printSegmentOpen)
			{
				s->printSegmentOpen = true;
				s->printSegmentStartBeat = nowBeat;
			}
		}
		else
		{
			silencePlayingMidiNotesRT(*s);
			s->state = LoopTransportState::Muted;
			closeOpenPrintSegmentLocked(*s, nowBeat);
		}
		s->pending = LoopPendingAction::None;
		s->pendingTriggerBeat = -1.0;
		s->telState.store(static_cast<int>(s->state), std::memory_order_relaxed);
		s->telPending.store(static_cast<int>(LoopPendingAction::None), std::memory_order_relaxed);
	}
}

double LoopDeckEngine::nextGlobalQuantizeBoundaryLocked(double nowBeat) const noexcept
{
	const auto qMode = static_cast<LoopQuantizeMode>(m_quantizeMode.load(std::memory_order_relaxed));
	if (qMode == LoopQuantizeMode::Free) { return nowBeat; }
	double quantum = 1.0;
	if (qMode == LoopQuantizeMode::Bar)
	{
		quantum = static_cast<double>(beatsPerBar());
	}
	else if (qMode == LoopQuantizeMode::Cycle)
	{
		double maxCycle = static_cast<double>(beatsPerBar());
		for (const auto& s : m_slots)
		{
			if (s && (!s->audioLayers.empty() || !s->midiLayers.empty() || !s->patternLayers.empty()))
			{
				maxCycle = std::max(maxCycle, s->cfg.lengthBeats);
			}
		}
		quantum = maxCycle;
	}
	const double qIdx = std::floor(nowBeat / quantum + 1e-9);
	const double rem = nowBeat - qIdx * quantum;
	return (rem <= 1e-4) ? nowBeat : ((qIdx + 1.0) * quantum);
}

uint32_t LoopDeckEngine::captureState(const QString& name)
{
	uint32_t id = 0;
	QString resolvedName;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		id = m_nextStateId++;
		static const QStringList kDefaultNames = {
			QStringLiteral("Intro"), QStringLiteral("Verse"),
			QStringLiteral("Chorus"), QStringLiteral("Bridge")
		};
		resolvedName = !name.isEmpty()
			? name
			: (m_states.size() < static_cast<size_t>(kDefaultNames.size())
				? kDefaultNames[static_cast<int>(m_states.size())]
				: QStringLiteral("State %1").arg(m_states.size() + 1));
		m_states.push_back(buildStateSnapshotLocked(id, resolvedName));
		m_activeStateId.store(id, std::memory_order_relaxed);
	}
	if (Song* song = Engine::getSong())
	{
		LoopStateTrack::findOrCreateForState(song, id, resolvedName);
	}
	emit statesChanged();
	return id;
}

bool LoopDeckEngine::updateStateFromCurrent(uint32_t stateId)
{
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		LoopDeckState* st = findStateLocked(stateId);
		if (!st) { return false; }
		const QString keepName = st->name;
		*st = buildStateSnapshotLocked(stateId, keepName);
	}
	emit statesChanged();
	return true;
}

bool LoopDeckEngine::isActiveStateDirty() const
{
	const uint32_t activeId = m_activeStateId.load(std::memory_order_relaxed);
	if (activeId == 0) { return false; }

	std::lock_guard<std::mutex> lock(m_mutex);
	const LoopDeckState* saved = findStateLocked(activeId);
	if (!saved) { return false; }

	const LoopDeckState current = buildStateSnapshotLocked(activeId, saved->name);
	if (current.loops.size() != saved->loops.size()) { return true; }

	for (const auto& cur : current.loops)
	{
		auto it = std::find_if(saved->loops.begin(), saved->loops.end(),
			[&](const LoopEntrySnapshot& e) { return e.loopId == cur.loopId; });
		if (it == saved->loops.end()) { return true; }
		if (it->active != cur.active || it->stopped != cur.stopped
			|| it->reversed != cur.reversed || it->gateEnabled != cur.gateEnabled
			|| std::abs(it->speedRatio - cur.speedRatio) > 1e-3f)
		{
			return true;
		}
		if (it->layers.size() != cur.layers.size()) { return true; }
		for (const auto& cl : cur.layers)
		{
			auto lit = std::find_if(it->layers.begin(), it->layers.end(),
				[&](const LoopLayerSnapshot& ls) { return ls.layerId == cl.layerId; });
			if (lit == it->layers.end()) { return true; }
			if (lit->muted != cl.muted || std::abs(lit->gain - cl.gain) > 0.015f)
			{
				return true;
			}
		}
	}
	return false;
}

bool LoopDeckEngine::renameState(uint32_t stateId, const QString& name)
{
	const QString trimmed = name.trimmed();
	if (trimmed.isEmpty()) { return false; }
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		LoopDeckState* st = findStateLocked(stateId);
		if (!st) { return false; }
		st->name = trimmed;
	}
	if (Song* song = Engine::getSong())
	{
		if (LoopStateTrack* lst = LoopStateTrack::findForState(song, stateId))
		{
			lst->bindState(stateId, trimmed);
		}
	}
	emit statesChanged();
	return true;
}

bool LoopDeckEngine::removeState(uint32_t stateId)
{
	bool removed = false;
	bool learnCanceled = false;
	bool bindingsChanged = false;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		auto it = std::remove_if(m_states.begin(), m_states.end(),
			[stateId](const LoopDeckState& s) { return s.id == stateId; });
		if (it != m_states.end())
		{
			m_states.erase(it, m_states.end());
			removed = true;
			if (m_activeStateId.load(std::memory_order_relaxed) == stateId)
			{
				m_activeStateId.store(0, std::memory_order_relaxed);
			}
			if (m_queuedStateId.load(std::memory_order_relaxed) == stateId)
			{
				m_queuedStateId.store(0, std::memory_order_relaxed);
				m_queuedStateTriggerBeat = -1.0;
				m_beatsUntilQueuedState.store(0.0f, std::memory_order_relaxed);
			}
			for (size_t ci = 0; ci < m_prevTimelineCursorCount; ++ci)
			{
				if (m_prevTimelineCursors[ci].stateId == stateId)
				{
					silenceTimelineMidiRT(m_prevTimelineCursors[ci].clipTag);
				}
			}
			if (m_midiLearnActive && m_midiLearnTargetId == stateId)
			{
				m_midiLearnActive = false;
				m_midiLearnTargetId = 0;
				learnCanceled = true;
			}
			const size_t beforeCount = m_midiBindings.size();
			std::erase_if(m_midiBindings, [stateId](const LoopMidiBinding& b) {
				return b.targetId == stateId;
			});
			bindingsChanged = (m_midiBindings.size() != beforeCount);
			refreshMidiInterestLocked();
		}
	}
	if (learnCanceled) { emit midiLearnChanged(false, QString()); }
	if (bindingsChanged) { emit midiBindingsChanged(); }
	if (removed)
	{
		LoopStateTrack::removeForState(Engine::getSong(), stateId);
		emit statesChanged();
	}
	return removed;
}

std::vector<LoopDeckState> LoopDeckEngine::states() const
{
	std::lock_guard<std::mutex> lock(m_mutex);
	return m_states;
}

bool LoopDeckEngine::recallState(uint32_t stateId)
{
	bool immediate = false;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		const LoopDeckState* st = findStateLocked(stateId);
		if (!st) { return false; }

		const double nowBeat = m_masterBeat.load(std::memory_order_relaxed);
		const bool deckPlaying = isDeckPlayingLocked();

		if (!deckPlaying)
		{
			// When stopped, apply the state's active/muted layers immediately and stay stopped
			// (never wait for a bar boundary or unexpectedly start blasting audio).
			applyStateLocked(*st, nowBeat, /*keepStopped=*/true);
			m_activeStateId.store(stateId, std::memory_order_relaxed);
			m_queuedStateId.store(0, std::memory_order_relaxed);
			m_queuedStateTriggerBeat = -1.0;
			m_beatsUntilQueuedState.store(0.0f, std::memory_order_relaxed);
			immediate = true;
		}
		else if (quantizeMode() == LoopQuantizeMode::Free)
		{
			applyStateLocked(*st, nowBeat, /*keepStopped=*/false);
			m_activeStateId.store(stateId, std::memory_order_relaxed);
			m_queuedStateId.store(0, std::memory_order_relaxed);
			m_queuedStateTriggerBeat = -1.0;
			m_beatsUntilQueuedState.store(0.0f, std::memory_order_relaxed);
			immediate = true;
		}
		else
		{
			const double trigBeat = nextGlobalQuantizeBoundaryLocked(nowBeat);
			if (trigBeat <= nowBeat + kEpsilonBeats)
			{
				applyStateLocked(*st, nowBeat, /*keepStopped=*/false);
				m_activeStateId.store(stateId, std::memory_order_relaxed);
				m_queuedStateId.store(0, std::memory_order_relaxed);
				m_queuedStateTriggerBeat = -1.0;
				m_beatsUntilQueuedState.store(0.0f, std::memory_order_relaxed);
				immediate = true;
			}
			else
			{
				m_queuedStateId.store(stateId, std::memory_order_relaxed);
				m_queuedStateTriggerBeat = trigBeat;
				m_beatsUntilQueuedState.store(static_cast<float>(trigBeat - nowBeat), std::memory_order_relaxed);
			}
		}
		refreshActiveFlagLocked();
	}
	emit statesChanged();
	if (immediate) { emit deckChanged(); }
	return true;
}

LoopExportResult LoopDeckEngine::stampStateToSong(uint32_t stateId, const TimePos& startPos, int bars)
{
	LoopExportResult res;
	LoopDeckState snapshot;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		const LoopDeckState* st = findStateLocked(stateId);
		if (!st)
		{
			res.message = tr("State not found.");
			return res;
		}
		snapshot = *st;
	}

	const int clampedBars = std::clamp(bars, 1, 32);
	const double targetBeats = static_cast<double>(clampedBars * beatsPerBar());

	ProjectJournal::ScopedMacro macro(
		Engine::projectJournal(),
		tr("Stamp State '%1' (%2 Bars) to Song").arg(snapshot.name).arg(clampedBars),
		QStringLiteral("Loop Deck"));

	for (const auto& entry : snapshot.loops)
	{
		if (!entry.active || entry.stopped) { continue; }
		LoopSlotConfig cfg;
		if (!getLoopConfig(entry.loopId, cfg)) { continue; }
		const int reps = std::max(1, static_cast<int>(std::ceil(targetBeats / std::max(kMinLoopBeats, cfg.lengthBeats))));
		const auto sub = exportLoopToSongInternal(entry.loopId, startPos, false, reps, &entry);
		res.clipsCreated += sub.clipsCreated;
	}

	res.ok = (res.clipsCreated > 0);
	res.message = res.ok
		? tr("Stamped '%1' (%2 clip(s), %3 bars) onto Song Editor.").arg(snapshot.name).arg(res.clipsCreated).arg(clampedBars)
		: tr("No active loops in State '%1' to stamp.").arg(snapshot.name);
	emit statusMessage(res.message);
	return res;
}

int LoopDeckEngine::recommendedBarsForState(uint32_t stateId) const
{
	const int bpb = std::max(1, beatsPerBar());
	double maxBeats = 0.0;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		const LoopDeckState* st = findStateLocked(stateId);
		if (st)
		{
			for (const auto& entry : st->loops)
			{
				if (!entry.active || entry.stopped) { continue; }
				const LoopSlot* s = findSlotLocked(entry.loopId);
				if (!s) { continue; }
				if (!s->audioLayers.empty() || !s->midiLayers.empty() || !s->patternLayers.empty())
				{
					maxBeats = std::max(maxBeats, s->cfg.lengthBeats);
				}
			}
		}
	}
	if (maxBeats <= 0.0) { return 4; }
	const int bars = static_cast<int>(std::ceil(maxBeats / static_cast<double>(bpb) - 1e-4));
	return std::clamp(bars, 1, 64);
}

LoopStateClip* LoopDeckEngine::placeStateOnSong(uint32_t stateId, const TimePos& startPos, int bars)
{
	QString stName;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		const LoopDeckState* st = findStateLocked(stateId);
		if (!st) { return nullptr; }
		stName = st->name;
	}

	Song* song = Engine::getSong();
	if (!song) { return nullptr; }

	LoopStateTrack* track = LoopStateTrack::findOrCreateForState(song, stateId, stName);
	if (!track) { return nullptr; }

	const TimePos placePos = (startPos.getTicks() < 0) ? track->nextFreeBarPos() : startPos;
	const int resolvedBars = (bars <= 0) ? recommendedBarsForState(stateId) : bars;
	const int clampedBars = std::clamp(resolvedBars, 1, 64);

	track->addJournalCheckPoint();
	LoopStateClip* clip = nullptr;
	if (AudioEngine* ae = Engine::audioEngine())
	{
		auto guard = ae->requestChangesGuard();
		clip = track->addStateClip(stateId, placePos, clampedBars);
	}
	else
	{
		clip = track->addStateClip(stateId, placePos, clampedBars);
	}
	if (clip)
	{
		emit statusMessage(tr("Placed '%1' (%2 bars) on Song Editor.").arg(stName).arg(clampedBars));
	}
	return clip;
}

void LoopDeckEngine::syncVirtualPatternTracks()
{
	Song* song = Engine::getSong();
	if (!song) { return; }

	const auto stList = states();
	std::unordered_map<uint32_t, uint32_t> idMap;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		idMap = m_loadedStateIdMap;
	}
	// 1. Resolve any loaded LoopStateTrack IDs (by load remap table, exact ID, or name fallback)
	for (Track* t : song->tracks())
	{
		if (!t || t->type() != Track::Type::LoopState) { continue; }
		auto* lst = static_cast<LoopStateTrack*>(t);
		uint32_t resolvedId = lst->stateId();
		if (auto it = idMap.find(resolvedId); it != idMap.end())
		{
			resolvedId = it->second;
		}
		QString resolvedName = lst->stateName();

		bool matched = false;
		for (const auto& st : stList)
		{
			if (st.id == resolvedId)
			{
				resolvedName = st.name;
				matched = true;
				break;
			}
		}
		if (!matched && !resolvedName.isEmpty())
		{
			const uint32_t byName = findStateIdByName(resolvedName);
			if (byName != 0)
			{
				resolvedId = byName;
				matched = true;
			}
		}
		if (matched && resolvedId != 0)
		{
			lst->bindState(resolvedId, resolvedName);
		}
	}

	// 2. Ensure every loaded Loop Deck State has its 1:1 Virtual Pattern row in the Song Editor
	for (const auto& st : stList)
	{
		LoopStateTrack::findOrCreateForState(song, st.id, st.name);
	}
}

uint32_t LoopDeckEngine::findStateIdByName(const QString& name) const
{
	if (name.trimmed().isEmpty()) { return 0; }
	std::lock_guard<std::mutex> lock(m_mutex);
	for (const auto& st : m_states)
	{
		if (st.name.compare(name.trimmed(), Qt::CaseInsensitive) == 0)
		{
			return st.id;
		}
	}
	return 0;
}

LoopStateSummary LoopDeckEngine::describeStateForClip(uint32_t stateId, const QString& fallbackName) const
{
	LoopStateSummary out;
	out.stateId = stateId;
	out.name = fallbackName;

	std::lock_guard<std::mutex> lock(m_mutex);
	const LoopDeckState* st = findStateLocked(stateId);
	if (!st && !fallbackName.trimmed().isEmpty())
	{
		for (const auto& cand : m_states)
		{
			if (cand.name.compare(fallbackName.trimmed(), Qt::CaseInsensitive) == 0)
			{
				st = &cand;
				break;
			}
		}
	}
	if (!st)
	{
		out.found = false;
		return out;
	}

	out.found = true;
	out.stateId = st->id;
	out.name = st->name;

	for (const auto& entry : st->loops)
	{
		if (!entry.active || entry.stopped) { continue; }
		const LoopSlot* s = findSlotLocked(entry.loopId);
		if (!s) { continue; }

		auto layerMuted = [&](uint32_t layerId, bool defaultMuted) -> bool {
			for (const auto& ls : entry.layers)
			{
				if (ls.layerId == layerId) { return ls.muted; }
			}
			return defaultMuted;
		};

		int totalL = 0;
		int activeL = 0;
		if (s->cfg.kind == LoopKind::Audio)
		{
			totalL = static_cast<int>(s->audioLayers.size());
			for (const auto& al : s->audioLayers)
			{
				if (al.samples && !al.samples->empty() && !layerMuted(al.id, al.muted))
				{
					++activeL;
				}
			}
		}
		else
		{
			totalL = static_cast<int>(s->midiLayers.size());
			for (const auto& ml : s->midiLayers)
			{
				if (!ml.notes.empty() && !layerMuted(ml.id, ml.muted))
				{
					++activeL;
				}
			}
		}

		if (activeL <= 0) { continue; }
		LoopStateLaneInfo lane;
		lane.loopId = s->cfg.id;
		lane.name = s->cfg.name;
		lane.kind = s->cfg.kind;
		lane.lengthBeats = s->cfg.lengthBeats;
		lane.activeLayers = activeL;
		lane.totalLayers = totalL;
		out.activeLanes.push_back(std::move(lane));
	}
	return out;
}

void LoopDeckEngine::beginSongBlockRT() noexcept
{
	m_timelineSliceCount.store(0, std::memory_order_relaxed);
}

void LoopDeckEngine::addTimelineSliceRT(const TimelineSlice& slice) noexcept
{
	if (slice.stateId == 0 || slice.frameCount <= 0) { return; }
	const size_t count = m_timelineSliceCount.load(std::memory_order_relaxed);
	// Coalesce with any existing slice of the same (stateId, clipTag) that is frame-contiguous
	for (size_t i = count; i > 0; --i)
	{
		TimelineSlice& prev = m_timelineSlices[i - 1];
		if (prev.stateId == slice.stateId
			&& prev.clipTag == slice.clipTag
			&& prev.frameStart + prev.frameCount == slice.frameStart
			&& std::abs(prev.endBeat - slice.startBeat) < 0.05)
		{
			prev.endBeat = slice.endBeat;
			prev.frameCount += slice.frameCount;
			prev.clipEndRemFrames = slice.clipEndRemFrames;
			return;
		}
	}
	if (count < kMaxTimelineSlices)
	{
		m_timelineSlices[count] = slice;
		m_timelineSliceCount.store(count + 1, std::memory_order_relaxed);
	}
}

void LoopDeckEngine::silenceTimelineMidiRT(uint32_t onlyClipTag) noexcept
{
	if (onlyClipTag == 0)
	{
		for (const auto& n : m_timelinePlayingNotes)
		{
			if (n.track)
			{
				n.track->processInEvent(MidiEvent(MidiNoteOff, 0, n.key, 0, nullptr, MidiEvent::Source::Internal));
			}
		}
		m_timelinePlayingNotes.clear();
	}
	else
	{
		for (auto it = m_timelinePlayingNotes.begin(); it != m_timelinePlayingNotes.end(); )
		{
			if (it->clipTag == onlyClipTag)
			{
				if (it->track)
				{
					it->track->processInEvent(MidiEvent(MidiNoteOff, 0, it->key, 0, nullptr, MidiEvent::Source::Internal));
				}
				it = m_timelinePlayingNotes.erase(it);
			}
			else
			{
				++it;
			}
		}
	}
	m_timelineHasActiveMidi.store(!m_timelinePlayingNotes.empty(), std::memory_order_relaxed);
}

void LoopDeckEngine::clearSoloBypassedTracksRT() noexcept
{
	const size_t count = m_soloBypassedCount.load(std::memory_order_relaxed);
	for (size_t i = 0; i < count; ++i)
	{
		if (m_soloBypassedTracks[i])
		{
			m_soloBypassedTracks[i]->setLoopStateSoloBypass(false);
			m_soloBypassedTracks[i] = nullptr;
		}
	}
	m_soloBypassedCount.store(0, std::memory_order_relaxed);
}

void LoopDeckEngine::processTimelineMidiBlockRT(f_cnt_t frames, double /*bpm*/, sample_rate_t /*sampleRate*/) noexcept
{
	const size_t sliceCount = m_timelineSliceCount.load(std::memory_order_relaxed);
	m_timelineDriving.store(sliceCount > 0, std::memory_order_relaxed);

	std::unique_lock<std::mutex> lock(m_mutex, std::try_to_lock);
	if (!lock.owns_lock()) { return; }

	if (sliceCount == 0 || frames <= 0)
	{
		if (!m_timelinePlayingNotes.empty())
		{
			silenceTimelineMidiRT(0);
		}
		clearSoloBypassedTracksRT();
		m_prevTimelineCursorCount = 0;
		return;
	}

	const Song* song = Engine::getSong();
	const bool anyLoopStateSolo = song && song->hasSoloedLoopStateTrack();
	std::array<InstrumentTrack*, kMaxSoloBypassTracks> nextBypassed{};
	size_t nextBypassedCount = 0;
	auto recordSoloBypass = [&](InstrumentTrack* tr) {
		for (size_t i = 0; i < nextBypassedCount; ++i)
		{
			if (nextBypassed[i] == tr) { return; }
		}
		if (nextBypassedCount < kMaxSoloBypassTracks)
		{
			nextBypassed[nextBypassedCount++] = tr;
		}
	};

	// 1. Silence notes belonging to any clipTag that vanished since the previous block
	for (size_t pi = 0; pi < m_prevTimelineCursorCount; ++pi)
	{
		const uint32_t prevTag = m_prevTimelineCursors[pi].clipTag;
		bool stillPresent = false;
		for (size_t si = 0; si < sliceCount; ++si)
		{
			if (m_timelineSlices[si].clipTag == prevTag)
			{
				stillPresent = true;
				break;
			}
		}
		if (!stillPresent)
		{
			silenceTimelineMidiRT(prevTag);
		}
	}

	// 2. Track per-clipTag continuity across slices in this block without clobbering sibling LoopStateTracks
	std::array<TimelineClipCursor, kMaxTimelineSlices> nextCursors{};
	size_t nextCursorCount = 0;

	auto findPrevCursor = [&](uint32_t tag) -> const TimelineClipCursor* {
		for (size_t i = 0; i < nextCursorCount; ++i)
		{
			if (nextCursors[i].clipTag == tag) { return &nextCursors[i]; }
		}
		for (size_t i = 0; i < m_prevTimelineCursorCount; ++i)
		{
			if (m_prevTimelineCursors[i].clipTag == tag) { return &m_prevTimelineCursors[i]; }
		}
		return nullptr;
	};
	auto recordNextCursor = [&](uint32_t tag, uint32_t stateId, double endBeat) {
		for (size_t i = 0; i < nextCursorCount; ++i)
		{
			if (nextCursors[i].clipTag == tag)
			{
				nextCursors[i].stateId = stateId;
				nextCursors[i].endBeat = endBeat;
				return;
			}
		}
		if (nextCursorCount < kMaxTimelineSlices)
		{
			nextCursors[nextCursorCount++] = TimelineClipCursor{tag, stateId, endBeat};
		}
	};

	for (size_t si = 0; si < sliceCount; ++si)
	{
		const TimelineSlice& slice = m_timelineSlices[si];
		const double sliceDelta = std::max(0.0, slice.endBeat - slice.startBeat);
		if (sliceDelta <= 1e-9 || slice.frameCount <= 0) { continue; }

		// Check continuity ONLY against this clipTag's own previous cursor
		if (const TimelineClipCursor* prevCur = findPrevCursor(slice.clipTag))
		{
			const bool jumped = (prevCur->stateId != slice.stateId)
				|| (slice.startBeat < prevCur->endBeat - 0.05)
				|| (slice.startBeat > prevCur->endBeat + 0.5);
			if (jumped)
			{
				silenceTimelineMidiRT(slice.clipTag);
			}
		}

		// Release held notes ONLY for this clipTag whose clip-relative off-beat falls inside this slice
		for (auto it = m_timelinePlayingNotes.begin(); it != m_timelinePlayingNotes.end(); )
		{
			if (it->clipTag == slice.clipTag && it->endClipBeat <= slice.endBeat)
			{
				if (it->track)
				{
					const double frac = std::clamp((it->endClipBeat - slice.startBeat) / sliceDelta, 0.0, 1.0);
					const f_cnt_t offFrame = std::clamp<f_cnt_t>(
						slice.frameStart + static_cast<f_cnt_t>(std::llround(frac * static_cast<double>(slice.frameCount))),
						0, std::max<f_cnt_t>(0, frames - 1));
					it->track->processInEvent(
						MidiEvent(MidiNoteOff, 0, it->key, 0, nullptr, MidiEvent::Source::Internal),
						TimePos(0),
						offFrame);
				}
				it = m_timelinePlayingNotes.erase(it);
			}
			else
			{
				++it;
			}
		}

		const LoopDeckState* st = findStateLocked(slice.stateId);
		if (st)
		{
			for (const auto& entry : st->loops)
			{
				if (!entry.active || entry.stopped) { continue; }
				LoopSlot* s = findSlotLocked(entry.loopId);
				if (!s) { continue; }
				if (s->cfg.kind == LoopKind::Pattern && !s->patternLayers.empty())
				{
					PatternStore* ps = Engine::patternStore();
					if (!ps) { continue; }
					const double lenBeats = std::max(kMinLoopBeats, s->cfg.lengthBeats);
					const double spd = std::clamp(static_cast<double>(entry.speedRatio), 0.25, 4.0);
					const double b0 = slice.startBeat * spd;
					const double b1 = slice.endBeat * spd;
					const double deltaScaled = b1 - b0;
					if (deltaScaled <= 1e-9) { continue; }

					const double p0 = wrapPositive(b0, lenBeats);
					const double p1Raw = p0 + deltaScaled;
					const bool wrapped = (p1Raw >= lenBeats);
					const double p1 = wrapped ? lenBeats : p1Raw;
					const double p2 = wrapped ? wrapPositive(p1Raw, lenBeats) : 0.0;
					const int tpb = DefaultTicksPerBar / std::max(1, beatsPerBar());
					const f_cnt_t framesPerTick = std::max<f_cnt_t>(
						1,
						static_cast<f_cnt_t>(std::llround(static_cast<double>(slice.frameCount) / std::max(1e-6, deltaScaled * static_cast<double>(tpb)))));

					auto triggerTlPattern = [&](double wStart, double wEnd, double windowBaseOffsetBeats) {
						for (const auto& layer : s->patternLayers)
						{
							bool muted = layer.muted;
							for (const auto& ls : entry.layers)
							{
								if (ls.layerId == layer.id) { muted = ls.muted; break; }
							}
							if (muted) { continue; }
							PatternTrack* pt = layer.patternTrack.data();
							if (!pt) { continue; }
							const int patIdx = pt->patternIndex();
							const bar_t patBars = std::max<bar_t>(1, ps->lengthOfPattern(patIdx));
							const int64_t patLenTicks = static_cast<int64_t>(patBars) * DefaultTicksPerBar;
							if (patLenTicks <= 0) { continue; }

							const double totalSlip = s->cfg.phaseOffsetBeats + layer.phaseOffsetBeats;
							const double s0 = wStart + totalSlip;
							const double s1 = wEnd + totalSlip;
							const int64_t firstTick = static_cast<int64_t>(std::ceil(s0 * static_cast<double>(tpb) - 1e-9));
							const int64_t lastTick = static_cast<int64_t>(std::floor(s1 * static_cast<double>(tpb) - 1e-9));
							for (int64_t tk = firstTick; tk <= lastTick; ++tk)
							{
								const tick_t patTick = static_cast<tick_t>(((tk % patLenTicks) + patLenTicks) % patLenTicks);
								const double scaledOff = windowBaseOffsetBeats
									+ (static_cast<double>(tk) / static_cast<double>(tpb) - s0);
								const double frac = std::clamp(scaledOff / std::max(1e-9, deltaScaled), 0.0, 1.0);
								const f_cnt_t sampleOff = std::clamp<f_cnt_t>(
									slice.frameStart + static_cast<f_cnt_t>(std::llround(frac * static_cast<double>(slice.frameCount))),
									0,
									std::max<f_cnt_t>(0, frames - 1));
								ps->play(TimePos(patTick), framesPerTick, sampleOff, patIdx);
							}
						}
					};

					triggerTlPattern(p0, p1, 0.0);
					if (wrapped && p2 > 0.0)
					{
						triggerTlPattern(0.0, p2, p1 - p0);
					}
					continue;
				}
				if (s->cfg.kind != LoopKind::Midi || s->midiLayers.empty()) { continue; }
				InstrumentTrack* tr = s->cfg.instrumentTrack.data();
				if (!tr) { continue; }

				if (tr->isMuted())
				{
					// Respect explicit mute on the target InstrumentTrack: only bypass
					// when a Virtual Pattern (LoopStateTrack) is soloed AND the instrument
					// was NOT itself muted before solo.
					if (!anyLoopStateSolo || tr->isMutedBeforeSolo())
					{
						continue;
					}
					tr->setLoopStateSoloBypass(true);
					recordSoloBypass(tr);
				}

				const double lenBeats = std::max(kMinLoopBeats, s->cfg.lengthBeats);
				const double spd = std::clamp(static_cast<double>(entry.speedRatio), 0.25, 4.0);
				const double b0 = slice.startBeat * spd;
				const double b1 = slice.endBeat * spd;
				const double deltaScaled = b1 - b0;
				if (deltaScaled <= 1e-9) { continue; }

				const double p0 = wrapPositive(b0, lenBeats);
				const double p1Raw = p0 + deltaScaled;
				const bool wrapped = (p1Raw >= lenBeats);
				const double p1 = wrapped ? lenBeats : p1Raw;
				const double p2 = wrapped ? wrapPositive(p1Raw, lenBeats) : 0.0;

				auto triggerWindow = [&](double wStart, double wEnd, double windowBaseOffsetBeats) {
					for (const auto& layer : s->midiLayers)
					{
						bool muted = layer.muted;
						for (const auto& ls : entry.layers)
						{
							if (ls.layerId == layer.id)
							{
								muted = ls.muted;
								break;
							}
						}
						if (muted) { continue; }

						const double totalSlip = s->cfg.phaseOffsetBeats + layer.phaseOffsetBeats;
						for (const auto& n : layer.notes)
						{
							const double effStart = wrapPositive(n.startBeat - totalSlip, lenBeats);
							if (effStart >= wStart && effStart < wEnd)
							{
								const double scaledOff = windowBaseOffsetBeats + (effStart - wStart);
								const double frac = std::clamp(scaledOff / std::max(1e-9, deltaScaled), 0.0, 1.0);
								const f_cnt_t sampleOff = std::clamp<f_cnt_t>(
									slice.frameStart + static_cast<f_cnt_t>(std::llround(frac * static_cast<double>(slice.frameCount))),
									0, std::max<f_cnt_t>(0, frames - 1));
								const int vel = std::clamp(n.velocity, 1, 127);
								tr->processInEvent(
									MidiEvent(MidiNoteOn, 0, n.key, vel, nullptr, MidiEvent::Source::Internal),
									TimePos(0),
									sampleOff);
								if (m_timelinePlayingNotes.size() < 64)
								{
									const double noteStartClipBeat = slice.startBeat + scaledOff / spd;
									const double noteDurClipBeats = std::max(0.0625, n.lengthBeats) / spd;
									m_timelinePlayingNotes.push_back(TimelinePlayingNote{
										s->cfg.id,
										slice.clipTag,
										tr,
										n.key,
										noteStartClipBeat + noteDurClipBeats});
								}
							}
						}
					}
				};

				triggerWindow(p0, p1, 0.0);
				if (wrapped && p2 > 0.0)
				{
					triggerWindow(0.0, p2, lenBeats - p0);
				}
			}
		}

		recordNextCursor(slice.clipTag, slice.stateId, slice.endBeat);
	}

	// Clear solo-bypass on any InstrumentTrack no longer borrowed by an active soloed Virtual Pattern
	const size_t prevBypassCount = m_soloBypassedCount.load(std::memory_order_relaxed);
	for (size_t i = 0; i < prevBypassCount; ++i)
	{
		InstrumentTrack* prevTr = m_soloBypassedTracks[i];
		if (!prevTr) { continue; }
		bool stillBypassed = false;
		for (size_t j = 0; j < nextBypassedCount; ++j)
		{
			if (nextBypassed[j] == prevTr)
			{
				stillBypassed = true;
				break;
			}
		}
		if (!stillBypassed)
		{
			prevTr->setLoopStateSoloBypass(false);
		}
	}
	m_soloBypassedTracks = nextBypassed;
	m_soloBypassedCount.store(nextBypassedCount, std::memory_order_relaxed);

	m_prevTimelineCursors = nextCursors;
	m_prevTimelineCursorCount = nextCursorCount;
	m_timelineHasActiveMidi.store(!m_timelinePlayingNotes.empty(), std::memory_order_relaxed);
}

void LoopDeckEngine::processTimelineAudioBlockRT(f_cnt_t frames, double /*bpm*/, sample_rate_t /*sampleRate*/) noexcept
{
	const size_t sliceCount = m_timelineSliceCount.load(std::memory_order_relaxed);
	if (sliceCount == 0 || frames <= 0) { return; }

	std::unique_lock<std::mutex> lock(m_mutex, std::try_to_lock);
	if (!lock.owns_lock()) { return; }

	if (!m_rtMixScratch || m_rtMixScratch->frames() < frames) { return; }
	Mixer* mixer = Engine::mixer();
	if (!mixer) { return; }

	float* outL = m_rtMixScratch->buffer(0).data();
	float* outR = m_rtMixScratch->buffer(1).data();

	for (size_t si = 0; si < sliceCount; ++si)
	{
		const TimelineSlice& slice = m_timelineSlices[si];
		if (slice.frameCount <= 0 || slice.frameStart >= frames) { continue; }
		const f_cnt_t fBegin = std::clamp<f_cnt_t>(slice.frameStart, 0, frames);
		const f_cnt_t fEnd = std::clamp<f_cnt_t>(slice.frameStart + slice.frameCount, fBegin, frames);
		const f_cnt_t fSpan = fEnd - fBegin;
		if (fSpan <= 0) { continue; }

		const LoopDeckState* st = findStateLocked(slice.stateId);
		if (!st) { continue; }

		const double beatDelta = slice.endBeat - slice.startBeat;

		for (const auto& entry : st->loops)
		{
			if (!entry.active || entry.stopped) { continue; }
			const LoopSlot* s = findSlotLocked(entry.loopId);
			if (!s || s->cfg.kind != LoopKind::Audio || s->audioLayers.empty()) { continue; }

			const double lenBeats = std::max(kMinLoopBeats, s->cfg.lengthBeats);
			const double slotSpeed = std::clamp(static_cast<double>(entry.speedRatio), 0.25, 4.0);
			const bool slotRev = entry.reversed;
			const bool gateActive = entry.gateEnabled;
			const int gSteps = std::clamp(s->cfg.gateSteps, 2, 32);
			const int gPulses = std::clamp(s->cfg.gatePulses, 1, gSteps);
			const int gRot = std::clamp(s->cfg.gateRotation, 0, gSteps - 1);
			const float gDepth = std::clamp(s->cfg.gateDepth, 0.0f, 1.0f);

			std::fill(outL, outL + frames, 0.0f);
			std::fill(outR, outR + frames, 0.0f);

			float blockPeak = 0.0f;
			const double invSpan = 1.0 / static_cast<double>(fSpan);
			constexpr double kEdgeFadeFrames = 32.0;

			for (f_cnt_t localF = 0; localF < fSpan; ++localF)
			{
				const f_cnt_t f = fBegin + localF;
				const double beatAtF = slice.startBeat + beatDelta * (static_cast<double>(localF) * invSpan);
				const double cycleFrac = wrapPositive(beatAtF * slotSpeed, lenBeats) / lenBeats;

				float sumL = 0.0f;
				float sumR = 0.0f;

				for (const auto& layer : s->audioLayers)
				{
					bool muted = layer.muted;
					float gain = layer.gain;
					for (const auto& ls : entry.layers)
					{
						if (ls.layerId == layer.id)
						{
							muted = ls.muted;
							gain = std::clamp(ls.gain, 0.0f, 2.0f);
							break;
						}
					}
					if (muted || !layer.samples || layer.samples->empty()) { continue; }

					const auto& buf = *layer.samples;
					const size_t len = buf.size();
					const double phaseOffFrac = wrapPositive(s->cfg.phaseOffsetBeats + layer.phaseOffsetBeats, lenBeats) / lenBeats;
					const double effFrac = wrapPositive(cycleFrac * static_cast<double>(layer.speedRatio) + phaseOffFrac, 1.0);
					double pos = effFrac * static_cast<double>(len);
					if (layer.reversed != slotRev)
					{
						pos = static_cast<double>(len - 1) - pos;
					}
					if (pos < 0.0) { pos += static_cast<double>(len); }
					const size_t i0 = static_cast<size_t>(pos) % len;
					const size_t i1 = (i0 + 1) % len;
					const float frac = static_cast<float>(pos - std::floor(pos));
					const float l = buf[i0][0] + (buf[i1][0] - buf[i0][0]) * frac;
					const float r = buf[i0][1] + (buf[i1][1] - buf[i0][1]) * frac;
					const float g = gain * s->cfg.gain;
					sumL += l * g;
					sumR += r * g;
				}

				if (gateActive)
				{
					const int stIdx = static_cast<int>(cycleFrac * static_cast<double>(gSteps)) % gSteps;
					const float gMul = euclideanGateActive(stIdx, gSteps, gPulses, gRot) ? 1.0f : (1.0f - gDepth);
					sumL *= gMul;
					sumR *= gMul;
				}

				// Continuous click-free 32-frame micro-fade at exact clip start/end (never double-dips across period boundaries)
				const double ageFromStart = slice.clipStartAgeFrames + static_cast<double>(localF);
				if (ageFromStart < kEdgeFadeFrames)
				{
					const float env = static_cast<float>(std::clamp((ageFromStart + 1.0) / kEdgeFadeFrames, 0.0, 1.0));
					sumL *= env;
					sumR *= env;
				}
				const double remToEnd = slice.clipEndRemFrames + static_cast<double>(fSpan - 1 - localF);
				if (remToEnd < kEdgeFadeFrames)
				{
					const float env = static_cast<float>(std::clamp((remToEnd + 1.0) / kEdgeFadeFrames, 0.0, 1.0));
					sumL *= env;
					sumR *= env;
				}

				outL[f] = sumL;
				outR[f] = sumR;
				blockPeak = std::max(blockPeak, std::max(std::abs(sumL), std::abs(sumR)));
			}

			if (blockPeak > 1e-7f)
			{
				m_rtMixScratch->assumeNonSilent(0);
				m_rtMixScratch->assumeNonSilent(1);
				const int destCh = std::clamp(s->cfg.mixerChannel, 0, std::max(0, mixer->numChannels() - 1));
				mixer->mixToChannel(*m_rtMixScratch, static_cast<mix_ch_t>(destCh));
			}
		}
	}
}

// ============================================================================
// Phase 2: Momentary Performance Modifiers (Fill / Wash / Tape Stop)
// ============================================================================

void LoopDeckEngine::setMomentaryModifier(LoopMomentaryModifier mod, bool active)
{
	if (mod == LoopMomentaryModifier::Wash && active)
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		if (m_washDelayBuf.size() != kWashBufFrames)
		{
			m_washDelayBuf.assign(kWashBufFrames, SampleFrame{0.0f, 0.0f});
		}
		if (m_washSendScratch.size() < 4096)
		{
			m_washSendScratch.assign(4096, SampleFrame{0.0f, 0.0f});
		}
	}

	switch (mod)
	{
		case LoopMomentaryModifier::Fill:
			m_momentaryFill.store(active, std::memory_order_release);
			break;
		case LoopMomentaryModifier::Wash:
			m_momentaryWash.store(active, std::memory_order_release);
			break;
		case LoopMomentaryModifier::TapeStop:
			m_momentaryTapeStop.store(active, std::memory_order_release);
			break;
	}
	emit momentaryChanged(static_cast<int>(mod), active);
}

bool LoopDeckEngine::isMomentaryActive(LoopMomentaryModifier mod) const noexcept
{
	switch (mod)
	{
		case LoopMomentaryModifier::Fill: return m_momentaryFill.load(std::memory_order_relaxed);
		case LoopMomentaryModifier::Wash: return m_momentaryWash.load(std::memory_order_relaxed);
		case LoopMomentaryModifier::TapeStop: return m_momentaryTapeStop.load(std::memory_order_relaxed);
	}
	return false;
}

// ============================================================================
// Phase 2: MIDI / Footswitch Bindings, MIDI Learn & Tap/Double-Tap/Hold Gestures
// ============================================================================

bool LoopDeckEngine::handleMidiEventRT(const MidiEvent& ev) noexcept
{
	if (!m_hasMidiInterest.load(std::memory_order_relaxed)) { return false; }
	if (ev.source() != MidiEvent::Source::External) { return false; }

	bool isNote = false;
	int number = -1;
	bool pressed = false;

	if (ev.type() == MidiNoteOn)
	{
		isNote = true;
		number = ev.key();
		pressed = (ev.velocity() > 0);
	}
	else if (ev.type() == MidiNoteOff)
	{
		isNote = true;
		number = ev.key();
		pressed = false;
	}
	else if (ev.type() == MidiControlChange)
	{
		isNote = false;
		number = ev.controllerNumber();
		pressed = (ev.controllerValue() >= 64);
	}
	else
	{
		return false;
	}

	const int ch = ev.channel();
	const int64_t nowMs = monotonicMs();
	// Deduplicate across multiple MidiPorts receiving the same external MIDI controller message
	const int64_t dedupeKey = (static_cast<int64_t>(ch) << 16)
		| (static_cast<int64_t>(isNote ? 1 : 0) << 15)
		| (static_cast<int64_t>(number & 0x7F) << 1)
		| (pressed ? 1 : 0);
	const int64_t prevKey = m_lastMidiDedupeKey.load(std::memory_order_relaxed);
	const int64_t prevMs = m_lastMidiDedupeMs.load(std::memory_order_relaxed);
	if (dedupeKey == prevKey && (nowMs - prevMs) < 5)
	{
		return true; // Already handled by another MidiPort in this same tick
	}

	bool interested = m_midiLearnActive.load(std::memory_order_relaxed);
	if (!interested)
	{
		std::unique_lock<std::mutex> lock(m_mutex, std::try_to_lock);
		if (!lock.owns_lock()) { return false; }
		for (const auto& b : m_midiBindings)
		{
			if (b.isNote == isNote && b.number == number && (b.channel < 0 || b.channel == ch))
			{
				interested = true;
				break;
			}
		}
	}

	if (!interested) { return false; }

	m_lastMidiDedupeKey.store(dedupeKey, std::memory_order_relaxed);
	m_lastMidiDedupeMs.store(nowMs, std::memory_order_relaxed);

	{
		std::lock_guard<std::mutex> cLock(m_commitMutex);
		if (m_pendingMidiControlEvents.size() < 256)
		{
			m_pendingMidiControlEvents.push_back({ch, isNote, number, pressed, nowMs});
			m_hasPendingMainEvents.store(true, std::memory_order_release);
		}
	}
	return true;
}

uint32_t LoopDeckEngine::addMidiBinding(const LoopMidiBinding& binding)
{
	uint32_t id = 0;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		// Replace any existing binding for the exact same (target, targetId)
		m_midiBindings.erase(
			std::remove_if(m_midiBindings.begin(), m_midiBindings.end(), [&](const LoopMidiBinding& existing) {
				return existing.target == binding.target && existing.targetId == binding.targetId;
			}),
			m_midiBindings.end());

		LoopMidiBinding copy = binding;
		id = m_nextBindingId++;
		copy.id = id;
		m_midiBindings.push_back(copy);
		refreshMidiInterestLocked();
	}
	emit midiBindingsChanged();
	return id;
}

bool LoopDeckEngine::removeMidiBinding(uint32_t bindingId)
{
	bool removed = false;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		auto it = std::remove_if(m_midiBindings.begin(), m_midiBindings.end(),
			[bindingId](const LoopMidiBinding& b) { return b.id == bindingId; });
		if (it != m_midiBindings.end())
		{
			m_midiBindings.erase(it, m_midiBindings.end());
			m_pedalStates.erase(bindingId);
			removed = true;
			refreshMidiInterestLocked();
		}
	}
	if (removed) { emit midiBindingsChanged(); }
	return removed;
}

void LoopDeckEngine::clearMidiBindings()
{
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		m_midiBindings.clear();
		m_pedalStates.clear();
		refreshMidiInterestLocked();
	}
	emit midiBindingsChanged();
}

std::vector<LoopMidiBinding> LoopDeckEngine::midiBindings() const
{
	std::lock_guard<std::mutex> lock(m_mutex);
	return m_midiBindings;
}

void LoopDeckEngine::beginMidiLearn(LoopBindingTarget target, uint32_t targetId)
{
	QString lbl;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		m_midiLearnTarget = target;
		m_midiLearnTargetId = targetId;
		m_midiLearnActive.store(true, std::memory_order_release);
		refreshMidiInterestLocked();
	}
	lbl = midiLearnTargetLabel();
	if (auto* imm = InteractionModeManager::instance())
	{
		imm->enterMode(
			InteractionMode::LoopDeckMidiLearn,
			this,
			tr("LoopDeck MIDI Learn: %1").arg(lbl),
			[this]() { cancelMidiLearn(); });
	}
	emit midiLearnChanged(true, lbl);
	emit statusMessage(tr("MIDI Learn active for %1 — press any footswitch, CC, or pad (Esc to cancel)").arg(lbl));
}

void LoopDeckEngine::cancelMidiLearn()
{
	const bool wasLearning = m_midiLearnActive.exchange(false, std::memory_order_acq_rel);
	if (auto* imm = InteractionModeManager::instance())
	{
		imm->leaveMode(InteractionMode::LoopDeckMidiLearn, this);
	}
	if (!wasLearning) { return; }
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		refreshMidiInterestLocked();
	}
	emit midiLearnChanged(false, QString());
}

QString LoopDeckEngine::midiLearnTargetLabel() const
{
	std::lock_guard<std::mutex> lock(m_mutex);
	switch (m_midiLearnTarget)
	{
		case LoopBindingTarget::LoopPrimaryPedal:
		{
			if (const LoopSlot* s = findSlotLocked(m_midiLearnTargetId))
			{
				return tr("%1 Pedal (Tap/2x/Hold)").arg(s->cfg.name);
			}
			return tr("Loop Pedal");
		}
		case LoopBindingTarget::LoopMute: return tr("Loop Mute");
		case LoopBindingTarget::LoopCommitRetro: return tr("Commit Retro");
		case LoopBindingTarget::RecallState:
		{
			if (const LoopDeckState* st = findStateLocked(m_midiLearnTargetId))
			{
				return tr("State '%1'").arg(st->name);
			}
			return tr("Recall State");
		}
		case LoopBindingTarget::MomentaryFill: return tr("Momentary Fill");
		case LoopBindingTarget::MomentaryWash: return tr("Momentary Wash");
		case LoopBindingTarget::MomentaryTapeStop: return tr("Momentary Tape Stop");
		case LoopBindingTarget::TogglePrintToSong: return tr("Print to Song");
	}
	return QString();
}

void LoopDeckEngine::dispatchBindingAction(const LoopMidiBinding& b, bool pressed, int64_t timestampMs, bool wallClock)
{
	switch (b.target)
	{
		case LoopBindingTarget::LoopPrimaryPedal:
			feedPedalGesture(b.id, b.targetId, pressed, timestampMs, wallClock);
			break;
		case LoopBindingTarget::LoopMute:
			if (pressed) { toggleMute(b.targetId); }
			break;
		case LoopBindingTarget::LoopCommitRetro:
			if (pressed) { commitRetrospective(b.targetId, 4.0); }
			break;
		case LoopBindingTarget::RecallState:
			if (pressed) { recallState(b.targetId); }
			break;
		case LoopBindingTarget::MomentaryFill:
			setMomentaryModifier(LoopMomentaryModifier::Fill, pressed);
			break;
		case LoopBindingTarget::MomentaryWash:
			setMomentaryModifier(LoopMomentaryModifier::Wash, pressed);
			break;
		case LoopBindingTarget::MomentaryTapeStop:
			setMomentaryModifier(LoopMomentaryModifier::TapeStop, pressed);
			break;
		case LoopBindingTarget::TogglePrintToSong:
			if (pressed) { setPrintToSongEnabled(!isPrintToSongEnabled()); }
			break;
	}
}

void LoopDeckEngine::feedPedalEvent(uint32_t bindingId, bool pressed, int64_t timestampMs)
{
	LoopMidiBinding found;
	bool ok = false;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		for (const auto& b : m_midiBindings)
		{
			if (b.id == bindingId)
			{
				found = b;
				ok = true;
				break;
			}
		}
	}
	if (!ok) { return; }
	dispatchBindingAction(found, pressed, timestampMs, false);
}

void LoopDeckEngine::feedPedalGesture(uint32_t bindingId, uint32_t targetLoopId, bool pressed, int64_t timestampMs, bool wallClock)
{
	if (targetLoopId == 0) { return; }

	enum class GestureAction { None, Tap, DoubleTap };
	GestureAction action = GestureAction::None;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		auto& ps = m_pedalStates[bindingId];
		if (pressed)
		{
			if (ps.isDown) { return; }
			ps.isDown = true;
			ps.holdFired = false;
			ps.wallClock = wallClock;
			ps.downMs = timestampMs;

			// Double-Tap within kDoubleTapWindowMs -> Stop Loop cleanly!
			if (timestampMs - ps.lastTapMs <= kDoubleTapWindowMs)
			{
				ps.lastTapMs = -10000;
				action = GestureAction::DoubleTap;
			}
			else
			{
				// Single Tap fires IMMEDIATELY on down-press for zero live-looping timing lag!
				ps.lastTapMs = timestampMs;
				action = GestureAction::Tap;
			}
		}
		else
		{
			ps.isDown = false;
			ps.holdFired = false;
		}
	}

	if (action == GestureAction::DoubleTap)
	{
		stopLoop(targetLoopId);
	}
	else if (action == GestureAction::Tap)
	{
		triggerPrimaryAction(targetLoopId);
	}
}

void LoopDeckEngine::tickPedalGestures(int64_t nowMs)
{
	tickPedalGesturesInternal(nowMs, false);
}

void LoopDeckEngine::tickPedalGesturesInternal(int64_t nowMs, bool wallClockOnly)
{
	std::vector<uint32_t> holdTriggeredLoops;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		for (auto& [bindingId, ps] : m_pedalStates)
		{
			if (wallClockOnly && !ps.wallClock) { continue; }
			if (ps.isDown && !ps.holdFired && (nowMs - ps.downMs) >= kHoldThresholdMs)
			{
				ps.holdFired = true;
				for (const auto& b : m_midiBindings)
				{
					if (b.id == bindingId && b.target == LoopBindingTarget::LoopPrimaryPedal)
					{
						holdTriggeredLoops.push_back(b.targetId);
						break;
					}
				}
			}
		}
	}

	for (uint32_t loopId : holdTriggeredLoops)
	{
		if (!undoLastLayer(loopId))
		{
			clearLoop(loopId);
		}
	}
}

// ============================================================================
// Phase 2: Silent Stage Tuner (YIN-style Normalized Autocorrelation Pitch Detector)
// ============================================================================

TunerReading LoopDeckEngine::detectPitch(const std::vector<SampleFrame>& samples, sample_rate_t sr)
{
	TunerReading r;
	if (sr <= 0 || samples.size() < 1024) { return r; }

	const size_t n = std::min<size_t>(samples.size(), 2048);
	const size_t offset = samples.size() - n;
	std::vector<float> mono(n);
	double energy = 0.0;
	for (size_t i = 0; i < n; ++i)
	{
		const float s = 0.5f * (samples[offset + i][0] + samples[offset + i][1]);
		mono[i] = s;
		energy += static_cast<double>(s) * static_cast<double>(s);
	}
	const double rms = std::sqrt(energy / static_cast<double>(n));
	if (rms < 0.006) { return r; } // Below noise gate

	const size_t half = n / 2;
	const size_t minLag = std::max<size_t>(16, static_cast<size_t>(sr / 1200)); // ~1200 Hz max
	const size_t maxLag = std::min<size_t>(half - 2, static_cast<size_t>(sr / 55)); // ~55 Hz min (A1)
	if (minLag >= maxLag) { return r; }

	// YIN difference function + cumulative mean normalized difference (CMNDF)
	std::vector<float> diff(maxLag + 2, 0.0f);
	std::vector<float> cmndf(maxLag + 2, 1.0f);
	double runningSum = 0.0;

	for (size_t tau = 1; tau <= maxLag + 1; ++tau)
	{
		double sum = 0.0;
		for (size_t j = 0; j < half; ++j)
		{
			const double d = static_cast<double>(mono[j]) - static_cast<double>(mono[j + tau]);
			sum += d * d;
		}
		diff[tau] = static_cast<float>(sum);
		runningSum += sum;
		cmndf[tau] = (runningSum > 1e-12) ? static_cast<float>(sum * static_cast<double>(tau) / runningSum) : 1.0f;
	}

	size_t bestLag = 0;
	float bestVal = 1.0f;
	constexpr float kYinThreshold = 0.18f;
	for (size_t tau = minLag; tau <= maxLag; ++tau)
	{
		if (cmndf[tau] < kYinThreshold)
		{
			while (tau + 1 <= maxLag && cmndf[tau + 1] < cmndf[tau])
			{
				++tau;
			}
			bestLag = tau;
			bestVal = cmndf[tau];
			break;
		}
		if (cmndf[tau] < bestVal)
		{
			bestVal = cmndf[tau];
			bestLag = tau;
		}
	}

	if (bestLag == 0 || bestVal > 0.35f) { return r; }

	// Parabolic interpolation around bestLag for sub-sample precision (< ±2 cents)
	double refinedLag = static_cast<double>(bestLag);
	if (bestLag > 1 && bestLag + 1 < cmndf.size())
	{
		const double y0 = cmndf[bestLag - 1];
		const double y1 = cmndf[bestLag];
		const double y2 = cmndf[bestLag + 1];
		const double denom = 2.0 * (y0 - 2.0 * y1 + y2);
		if (std::abs(denom) > 1e-9)
		{
			refinedLag += std::clamp((y0 - y2) / denom, -0.5, 0.5);
		}
	}

	const double freq = static_cast<double>(sr) / std::max(1.0, refinedLag);
	const double exactMidi = 69.0 + 12.0 * std::log2(freq / 440.0);
	const int nearestMidi = static_cast<int>(std::lround(exactMidi));
	const double cents = (exactMidi - static_cast<double>(nearestMidi)) * 100.0;

	static const char* kNoteNames[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
	const int pc = ((nearestMidi % 12) + 12) % 12;
	const int oct = (nearestMidi / 12) - 1;

	r.valid = true;
	r.frequencyHz = static_cast<float>(freq);
	r.midiNote = nearestMidi;
	r.cents = static_cast<float>(std::clamp(cents, -50.0, 50.0));
	r.noteName = QStringLiteral("%1%2").arg(QString::fromLatin1(kNoteNames[pc])).arg(oct);
	return r;
}

} // namespace lmms
