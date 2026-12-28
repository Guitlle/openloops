/*
 * LoopDeckCapture.cpp - Retrospective capture, Flow Ribbon extraction/preview & Song export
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
#include <QDateTime>
#include <QDir>
#include <QFileInfo>

namespace lmms
{

using namespace loopdeck_detail;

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

		struct RetroOpenNote
		{
			int key = 60;
			int velocity = 100;
			double startBeat = 0.0;
			bool sustained = false;
		};
		std::vector<RetroOpenNote> openNotes;
		std::vector<MidiLoopNote> captured;
		bool sustainDown = false;
		for (uint64_t i = 0; i < avail; ++i)
		{
			RetroMidiEvent ev{};
			if (!m_retroMidiRing.tryRead(startIdx + i, ev)) { continue; }
			if (cfg.instrumentTrack && ev.track && ev.track != cfg.instrumentTrack.data()) { continue; }
			if (ev.isSustain)
			{
				if (ev.beat > nowBeat + 0.01) { continue; }
				sustainDown = ev.isNoteOn;
				if (!sustainDown && ev.beat >= windowStart)
				{
					const double relBeat = std::clamp(ev.beat - windowStart, 0.0, targetBeats);
					for (auto it = openNotes.begin(); it != openNotes.end();)
					{
						if (it->sustained)
						{
							MidiLoopNote n;
							n.key = it->key;
							n.velocity = it->velocity;
							n.startBeat = it->startBeat;
							n.lengthBeats = std::max(0.0625, relBeat - it->startBeat);
							captured.push_back(n);
							it = openNotes.erase(it);
						}
						else
						{
							++it;
						}
					}
				}
				continue;
			}
			if (ev.beat < windowStart) { continue; }
			const double relBeat = std::clamp(ev.beat - windowStart, 0.0, targetBeats - 1e-4);
			if (ev.isNoteOn)
			{
				// Close any previously sustained note on the same key before re-striking
				for (auto it = openNotes.begin(); it != openNotes.end();)
				{
					if (it->sustained && it->key == ev.key)
					{
						MidiLoopNote n;
						n.key = it->key;
						n.velocity = it->velocity;
						n.startBeat = it->startBeat;
						n.lengthBeats = std::max(0.0625, relBeat - it->startBeat);
						captured.push_back(n);
						it = openNotes.erase(it);
					}
					else
					{
						++it;
					}
				}
				openNotes.push_back({ev.key, ev.velocity, relBeat, false});
			}
			else
			{
				for (auto it = openNotes.begin(); it != openNotes.end(); ++it)
				{
					if (!it->sustained && it->key == ev.key)
					{
						if (sustainDown)
						{
							it->sustained = true;
						}
						else
						{
							MidiLoopNote n;
							n.key = it->key;
							n.velocity = it->velocity;
							n.startBeat = it->startBeat;
							n.lengthBeats = std::max(0.0625, relBeat - it->startBeat);
							captured.push_back(n);
							openNotes.erase(it);
						}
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

		struct RetroOpenNote
		{
			int key = 60;
			int velocity = 100;
			double startBeat = 0.0;
			bool sustained = false;
		};
		std::vector<RetroOpenNote> openNotes;
		std::vector<MidiLoopNote> captured;
		bool sustainDown = false;
		for (uint64_t i = 0; i < avail; ++i)
		{
			RetroMidiEvent ev{};
			if (!m_retroMidiRing.tryRead(startIdx + i, ev)) { continue; }
			if (cfg.instrumentTrack && ev.track && ev.track != cfg.instrumentTrack.data()) { continue; }
			if (ev.isSustain)
			{
				if (ev.beat > windowEndBeat + 0.01) { continue; }
				sustainDown = ev.isNoteOn;
				if (!sustainDown && ev.beat >= windowStartBeat - kPickupGraceBeats)
				{
					const double relEnd = std::clamp(ev.beat - windowStartBeat, 0.0, cycleBeats);
					for (auto it = openNotes.begin(); it != openNotes.end();)
					{
						if (it->sustained)
						{
							MidiLoopNote n;
							n.key = it->key;
							n.velocity = it->velocity;
							n.startBeat = it->startBeat;
							n.lengthBeats = std::max(0.0625, relEnd - it->startBeat);
							captured.push_back(n);
							it = openNotes.erase(it);
						}
						else
						{
							++it;
						}
					}
				}
				continue;
			}
			if (ev.beat < windowStartBeat - kPickupGraceBeats || ev.beat > windowEndBeat + 0.01) { continue; }

			if (ev.isNoteOn)
			{
				if (ev.beat >= windowEndBeat - 1e-4) { continue; }
				const double relStart = std::clamp(ev.beat - windowStartBeat, 0.0, cycleBeats - 1e-4);
				for (auto it = openNotes.begin(); it != openNotes.end();)
				{
					if (it->sustained && it->key == ev.key)
					{
						MidiLoopNote n;
						n.key = it->key;
						n.velocity = it->velocity;
						n.startBeat = it->startBeat;
						n.lengthBeats = std::max(0.0625, relStart - it->startBeat);
						captured.push_back(n);
						it = openNotes.erase(it);
					}
					else
					{
						++it;
					}
				}
				openNotes.push_back({ev.key, ev.velocity, relStart, false});
			}
			else
			{
				const double relEnd = std::clamp(ev.beat - windowStartBeat, 0.0, cycleBeats);
				for (auto it = openNotes.begin(); it != openNotes.end(); ++it)
				{
					if (!it->sustained && it->key == ev.key)
					{
						if (sustainDown)
						{
							it->sustained = true;
						}
						else
						{
							MidiLoopNote n;
							n.key = it->key;
							n.velocity = it->velocity;
							n.startBeat = it->startBeat;
							n.lengthBeats = std::max(0.0625, relEnd - it->startBeat);
							captured.push_back(n);
							openNotes.erase(it);
						}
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
		bool sustained = false; // Released by finger while CC 64 pedal is held
	};
	std::vector<OpenFlowNote> openNotes;
	std::unordered_map<InstrumentTrack*, bool> sustainHeldByTrack;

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

	auto finishNote = [&](const OpenFlowNote& n, double endBeat) {
		FlowMidiNote fn;
		fn.key = n.key;
		fn.velocity = n.velocity;
		fn.startBeat = n.startBeat;
		fn.endBeat = std::max(n.startBeat + 0.0625, std::min(nowBeat, endBeat));
		fn.track = resolveLiveTrack(n.track);
		notes.push_back(fn);
	};

	for (uint64_t i = 0; i < avail; ++i)
	{
		RetroMidiEvent ev{};
		if (!m_retroMidiRing.tryRead(startIdx + i, ev)) { continue; }
		if (ev.beat < windowStart - 4.0 || ev.beat > nowBeat + 0.01) { continue; }

		if (ev.isSustain)
		{
			const bool down = ev.isNoteOn;
			sustainHeldByTrack[ev.track] = down;
			if (!down)
			{
				// Pedal released: end all finger-released sustained notes for this track
				for (auto it = openNotes.begin(); it != openNotes.end();)
				{
					if (it->sustained && (!ev.track || !it->track || it->track == ev.track))
					{
						finishNote(*it, ev.beat);
						it = openNotes.erase(it);
					}
					else
					{
						++it;
					}
				}
			}
			continue;
		}

		if (ev.isNoteOn)
		{
			// If the same key was already sustained by pedal, close the previous note cleanly before re-striking
			for (auto it = openNotes.begin(); it != openNotes.end();)
			{
				if (it->sustained && it->key == ev.key && (!ev.track || !it->track || it->track == ev.track))
				{
					finishNote(*it, ev.beat);
					it = openNotes.erase(it);
				}
				else
				{
					++it;
				}
			}
			if (ev.beat >= windowStart - 0.125)
			{
				openNotes.push_back({ev.key, ev.velocity, std::max(windowStart, ev.beat), ev.track, false});
			}
		}
		else
		{
			const bool pedalDown = sustainHeldByTrack[ev.track];
			for (auto it = openNotes.begin(); it != openNotes.end(); ++it)
			{
				if (!it->sustained && it->key == ev.key && (!ev.track || !it->track || it->track == ev.track))
				{
					if (pedalDown)
					{
						it->sustained = true;
					}
					else
					{
						finishNote(*it, ev.beat);
						openNotes.erase(it);
					}
					break;
				}
			}
		}
	}

	for (const auto& open : openNotes)
	{
		finishNote(open, nowBeat);
	}
	return notes;
}

namespace
{
// Item 2: When jamming freely with transport stopped, trim leading empty silence (>= 2 beats)
// so the extracted MIDI phrase starts cleanly near Beat 0 while preserving sub-beat pickup timing.
void trimStoppedPhraseLeadingSilence(std::vector<MidiLoopNote>& midiSlice, double& selBeats)
{
	if (midiSlice.empty()) { return; }
	if (Song* song = Engine::getSong(); song && song->isPlaying()) { return; }
	double minStart = midiSlice.front().startBeat;
	for (const auto& n : midiSlice)
	{
		minStart = std::min(minStart, n.startBeat);
	}
	if (minStart < 2.0) { return; }
	const double shiftBeats = std::floor(minStart);
	if (shiftBeats <= 0.0 || shiftBeats >= selBeats - 0.25) { return; }
	for (auto& n : midiSlice)
	{
		n.startBeat = std::max(0.0, n.startBeat - shiftBeats);
	}
	selBeats = std::max(0.25, selBeats - shiftBeats);
}
bool sliceFlowSnapshotAudio(
	const FlowSnapshot& snap,
	double s0,
	double s1,
	std::vector<SampleFrame>& outSlice,
	float& outPeak)
{
	outSlice.clear();
	outPeak = 0.0f;
	const double winBeats = snap.windowBeats();
	const double selBeats = s1 - s0;
	if (winBeats <= 1e-6 || selBeats <= 0.0) { return false; }

	const double normStart = std::clamp((s0 - snap.windowStartBeat) / winBeats, 0.0, 1.0);
	const double normEnd = std::clamp((s1 - snap.windowStartBeat) / winBeats, 0.0, 1.0);
	const double selSec = (selBeats / std::max(20.0, snap.bpm)) * 60.0;
	const sample_rate_t effSr = std::max<sample_rate_t>(8000, snap.sampleRate);
	const size_t targetFrames = std::max<size_t>(
		256, static_cast<size_t>(std::llround(selSec * static_cast<double>(effSr))));

	if (!snap.audioFrames.empty())
	{
		const size_t total = snap.audioFrames.size();
		const size_t f0 = std::min(total, static_cast<size_t>(std::llround(normStart * static_cast<double>(total))));
		const size_t f1 = std::min(total, static_cast<size_t>(std::llround(normEnd * static_cast<double>(total))));
		outSlice.assign(targetFrames, SampleFrame{0.0f, 0.0f});
		if (f1 > f0)
		{
			const size_t copyCount = std::min(targetFrames, f1 - f0);
			for (size_t i = 0; i < copyCount; ++i)
			{
				const SampleFrame sf = snap.audioFrames[f0 + i];
				outSlice[i] = sf;
				outPeak = std::max(outPeak, std::max(std::abs(sf[0]), std::abs(sf[1])));
			}
		}
		return true;
	}

	// Lightweight snapshot path: copy ONLY the selected range directly from AudioRecorder's ring
	if (snap.retroEndWritePos > snap.retroStartWritePos)
	{
		if (AudioRecorder* rec = Engine::audioEngine() ? Engine::audioEngine()->audioRecorder() : nullptr)
		{
			const double winFrames = static_cast<double>(snap.retroEndWritePos - snap.retroStartWritePos);
			const int64_t f0 = snap.retroStartWritePos + static_cast<int64_t>(std::llround(normStart * winFrames));
			const int64_t f1 = snap.retroStartWritePos + static_cast<int64_t>(std::llround(normEnd * winFrames));
			if (f1 > f0)
			{
				std::vector<SampleFrame> raw;
				if (rec->copyRetrospectiveRange(raw, static_cast<uint64_t>(std::max<int64_t>(0, f0)), static_cast<uint64_t>(f1)))
				{
					outSlice.assign(targetFrames, SampleFrame{0.0f, 0.0f});
					const size_t copyCount = std::min(targetFrames, raw.size());
					for (size_t i = 0; i < copyCount; ++i)
					{
						const SampleFrame sf = raw[i];
						outSlice[i] = sf;
						outPeak = std::max(outPeak, std::max(std::abs(sf[0]), std::abs(sf[1])));
					}
					return true;
				}
			}
		}
	}
	return false;
}
} // namespace

FlowSnapshot LoopDeckEngine::captureFlowSnapshot(double windowBars, bool includeAudioFrames) const
{
	FlowSnapshot snap;
	const double clampedBars = std::clamp(windowBars, 1.0, 800.0);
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
		const int64_t reqFrames64 = std::max<int64_t>(
			256, static_cast<int64_t>(std::llround(winSec * static_cast<double>(sr > 0 ? sr : 48000))));
		const int64_t maxSafe = static_cast<int64_t>(AudioRecorder::kRetroRingCapacity - 16384);
		const int64_t clampedReq = std::min(reqFrames64, maxSafe);
		uint64_t endW = rec->retroWritePos();
		if (includeAudioFrames && clampedBars <= 64.0)
		{
			rec->copyRetrospectiveFrames(snap.audioFrames, static_cast<f_cnt_t>(clampedReq), &sr, &endW);
		}
		snap.retroEndWritePos = static_cast<int64_t>(endW);
		snap.retroStartWritePos = snap.retroEndWritePos - clampedReq;
		rec->computeRetrospectivePeaksRange(snap.overviewPeaks, 1024, snap.retroStartWritePos, snap.retroEndWritePos);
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

	// Gather audio frames inside selection (zero-stall range copy for lightweight snapshots)
	std::vector<SampleFrame> audioSlice;
	float audioPeak = 0.0f;
	sliceFlowSnapshotAudio(snap, s0, s1, audioSlice, audioPeak);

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
		// Auto mode: prefer MIDI when MIDI notes exist unless audio has a strong intentional signal (> -28 dBFS)
		if (!midiSlice.empty() && audioPeak < 0.04f) { chosenKind = LoopKind::Midi; }
		else if (audioPeak >= 1e-4f) { chosenKind = LoopKind::Audio; }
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
		const sample_rate_t effSr = std::max<sample_rate_t>(8000, snap.sampleRate);
		std::vector<SampleFrame> audioSlice;
		float audioPeak = 0.0f;
		if (!sliceFlowSnapshotAudio(snap, s0, s1, audioSlice, audioPeak))
		{
			emit statusMessage(tr("Flow snapshot has no audio to extract"));
			return false;
		}
		const size_t targetFrames = audioSlice.size();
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
	sliceFlowSnapshotAudio(snap, s0, s1, audioSlice, audioPeak);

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
		// Auto mode: prefer MIDI when MIDI notes exist unless audio has a strong intentional signal (> -28 dBFS)
		if (!midiSlice.empty() && audioPeak < 0.04f)
		{
			chosenKind = LoopKind::Midi;
		}
		else
		{
			chosenKind = (audioPeak >= 1e-4f || midiSlice.empty()) ? LoopKind::Audio : LoopKind::Midi;
		}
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
		double trimmedBeats = selBeats;
		trimStoppedPhraseLeadingSilence(midiSlice, trimmedBeats);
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

LoopExportResult LoopDeckEngine::extractFlowToPattern(
	const FlowSnapshot& snap,
	double selStartBeat,
	double selEndBeat,
	InstrumentTrack* targetTrack)
{
	LoopExportResult res;
	if (!snap.valid() || selEndBeat <= selStartBeat + 0.24)
	{
		res.message = QStringLiteral("Invalid Flow selection");
		return res;
	}
	PatternStore* ps = Engine::patternStore();
	if (!ps)
	{
		res.message = QStringLiteral("Pattern store unavailable");
		return res;
	}

	const double s0 = std::clamp(selStartBeat, snap.windowStartBeat, snap.windowEndBeat);
	const double s1 = std::clamp(selEndBeat, snap.windowStartBeat, snap.windowEndBeat);
	const double selBeats = s1 - s0;
	if (selBeats < 0.24)
	{
		res.message = QStringLiteral("Selection too short");
		return res;
	}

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
		if (fn.track) { trackVotes[fn.track.data()]++; }
	}
	if (midiSlice.empty())
	{
		res.message = QStringLiteral("Selected Flow range has no MIDI notes for Pattern");
		emit statusMessage(res.message);
		return res;
	}
	double trimmedBeats = selBeats;
	trimStoppedPhraseLeadingSilence(midiSlice, trimmedBeats);

	// Pick target InstrumentTrack inside PatternStore (prefer voted track if in PatternStore, else first PatternStore track)
	InstrumentTrack* dstTrack = targetTrack;
	if (!dstTrack)
	{
		InstrumentTrack* voted = nullptr;
		int bestVotes = 0;
		for (const auto& [trPtr, cnt] : trackVotes)
		{
			if (trPtr && trPtr->trackContainer() == ps && cnt > bestVotes)
			{
				voted = trPtr;
				bestVotes = cnt;
			}
		}
		dstTrack = voted;
	}
	if (!dstTrack)
	{
		for (Track* t : ps->tracks())
		{
			if (auto* it = dynamic_cast<InstrumentTrack*>(t))
			{
				dstTrack = it;
				break;
			}
		}
	}
	if (!dstTrack)
	{
		res.message = QStringLiteral("No Instrument Track found in Pattern Editor");
		emit statusMessage(res.message);
		return res;
	}

	const int curPat = std::max(0, ps->currentPattern());
	auto* clip = dynamic_cast<MidiClip*>(dstTrack->getClip(curPat));
	if (!clip)
	{
		clip = dynamic_cast<MidiClip*>(dstTrack->createClip(TimePos(curPat, 0)));
	}
	if (!clip)
	{
		res.message = QStringLiteral("Could not access target Pattern clip");
		return res;
	}

	const int bpb = std::max(1, snap.beatsPerBar);
	const double ticksPerBeat = static_cast<double>(DefaultTicksPerBar) / static_cast<double>(bpb);
	clip->clearNotes();
	for (const auto& n : midiSlice)
	{
		const tick_t posTick = std::max<tick_t>(0, static_cast<tick_t>(std::llround(n.startBeat * ticksPerBeat)));
		const tick_t lenTick = std::max<tick_t>(6, static_cast<tick_t>(std::llround(n.lengthBeats * ticksPerBeat)));
		const int vol = std::clamp(static_cast<int>(std::lround(static_cast<double>(n.velocity) * 100.0 / 127.0)), 1, 200);
		clip->addNote(Note(TimePos(lenTick), TimePos(posTick), n.key, vol), false);
	}
	clip->rearrangeAllNotes();
	clip->updateLength();

	if (Song* song = Engine::getSong()) { song->setModified(); }

	res.ok = true;
	res.clipsCreated = 1;
	const double bars = selBeats / static_cast<double>(bpb);
	res.message = tr("Extracted %1 MIDI notes (%2 bars) -> Pattern %3 (%4)")
		.arg(midiSlice.size()).arg(bars, 0, 'g', 3).arg(curPat).arg(dstTrack->name());
	emit statusMessage(res.message);
	return res;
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
	if (kindMode != 1)
	{
		std::vector<SampleFrame> slice;
		if (sliceFlowSnapshotAudio(snapCopy, s0, s1, slice, audioPeak) && audioPeak >= 1e-6f)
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


} // namespace lmms
