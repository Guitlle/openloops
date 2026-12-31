/*
 * LoopDeckRt.cpp - Lock-free RT audio/MIDI block engine, metronome & main-thread event drain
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
#include <QMetaObject>

namespace lmms
{

using namespace loopdeck_detail;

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
	const bool running = m_running.load(std::memory_order_relaxed);
	const bool flowActive = m_flowCaptureActive.load(std::memory_order_relaxed);
	if (!m_active.load(std::memory_order_relaxed) || (!running && !flowActive))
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

	if (!running)
	{
		return; // Flow MIDI clock kept advancing; skip Loop Deck slot playback & metronome while stopped
	}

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

	// Unified Metronome click: Song::processMetronome owns clicks whenever Song/Pattern/MidiClip
	// transport is playing; LoopDeck synthesizes the click only while Song transport is stopped.
	const bool songIsPlaying = Engine::getSong() && Engine::getSong()->isPlaying();
	if (mixer && m_metronomeEnabled.load(std::memory_order_relaxed) && !songIsPlaying)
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
	if (ev.source() == MidiEvent::Source::Internal) { return; } // Avoid feedback loop from our own playback!

	const bool isSustainCc = (ev.type() == MidiControlChange && ev.controllerNumber() == MidiControllerSustain);
	if (!isSustainCc && ev.type() != MidiNoteOn && ev.type() != MidiNoteOff) { return; }

	const double nowBeat = m_masterBeat.load(std::memory_order_relaxed);
	if (isSustainCc)
	{
		if (m_flowCaptureActive.load(std::memory_order_relaxed) || m_deckOpen.load(std::memory_order_relaxed))
		{
			m_retroMidiRing.push(RetroMidiEvent{
				nowBeat, track, MidiControllerSustain, ev.controllerValue(), ev.controllerValue() >= 64, true
			});
		}
		return;
	}

	const bool isNoteOn = (ev.type() == MidiNoteOn && ev.velocity() > 0);

	// 1. Push into lock-free MIDI retrospective ring only when Flow capture or Loop Deck is active
	if (m_flowCaptureActive.load(std::memory_order_relaxed) || m_deckOpen.load(std::memory_order_relaxed))
	{
		m_retroMidiRing.push(RetroMidiEvent{
			nowBeat, track, ev.key(), ev.velocity(), isNoteOn, false
		});
	}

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


} // namespace lmms
