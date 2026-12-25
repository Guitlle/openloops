/*
 * LoopDeckStates.cpp - Latched Performance States & Song Timeline LoopStateTrack RT engine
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


} // namespace lmms
