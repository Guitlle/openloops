/*
 * MidiFxDevices.cpp - Real-time MIDI FX processors (Scale Lock, Chord/Strum, Arp, Prob/Humanize, Echo, Stutter, Follow)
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


} // namespace lmms
