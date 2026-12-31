/*
 * LoopDeck.cpp - Core slot/layer lifecycle, transport, transforms & DSP helpers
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

#include "LoopDeckInternal.h"

namespace lmms
{

using namespace loopdeck_detail;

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

void LoopDeckEngine::syncMetronomeFromSong(bool enabled)
{
	const bool prev = m_metronomeEnabled.exchange(enabled, std::memory_order_release);
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		refreshActiveFlagLocked();
	}
	if (prev != enabled)
	{
		emit metronomeChanged(enabled);
	}
}

void LoopDeckEngine::setMetronomeEnabled(bool enabled)
{
	const bool prev = m_metronomeEnabled.exchange(enabled, std::memory_order_release);
	const bool songPlaying = Engine::getSong() && Engine::getSong()->isPlaying();
	if (enabled && !songPlaying && !m_running.load(std::memory_order_relaxed))
	{
		m_running.store(true, std::memory_order_release);
	}
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		refreshActiveFlagLocked();
	}
	if (auto* song = Engine::getSong(); song && song->metronome().active() != enabled)
	{
		song->setMetronomeActive(enabled);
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

void LoopDeckEngine::setFlowCaptureActive(bool active)
{
	m_flowCaptureActive.store(active, std::memory_order_release);
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		refreshActiveFlagLocked();
	}
	if (AudioRecorder* rec = Engine::audioEngine() ? Engine::audioEngine()->audioRecorder() : nullptr)
	{
		rec->setRetroCaptureEnabled(active);
	}
}

void LoopDeckEngine::refreshActiveFlagLocked() noexcept
{
	bool any = m_deckOpen.load(std::memory_order_relaxed)
		|| m_flowCaptureActive.load(std::memory_order_relaxed)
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
	if (auto* s = Engine::getSong(); s && s->metronome().active())
	{
		s->setMetronomeActive(false);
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


} // namespace lmms
