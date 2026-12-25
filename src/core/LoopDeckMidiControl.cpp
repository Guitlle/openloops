/*
 * LoopDeckMidiControl.cpp - Momentary FX modifiers, MIDI bindings/pedal gestures & YIN stage tuner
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
