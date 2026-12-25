/*
 * LoopDeckInternal.h - Shared internal helpers across LoopDeck core units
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

#ifndef OPENLOOPS_LOOP_DECK_INTERNAL_H
#define OPENLOOPS_LOOP_DECK_INTERNAL_H

#include "LoopDeck.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <numbers>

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

namespace lmms::loopdeck_detail
{

inline constexpr double kMinLoopBeats = 0.25;
inline constexpr double kMaxLoopBeats = 512.0; // Supports 64+ bar loops even in wide time signatures
inline constexpr double kEpsilonBeats = 1e-6;

inline double wrapPositive(double val, double period) noexcept
{
	if (period <= 1e-9) { return 0.0; }
	double r = std::fmod(val, period);
	if (r < 0.0) { r += period; }
	return r;
}

inline int64_t monotonicMs() noexcept
{
	return std::chrono::duration_cast<std::chrono::milliseconds>(
		std::chrono::steady_clock::now().time_since_epoch()).count();
}

inline InstrumentTrack* findInstrumentTrackByName(const QString& name)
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

inline SampleTrack* findOrCreateSampleTrack(const QString& name, int mixerCh)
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

} // namespace lmms::loopdeck_detail

#endif // OPENLOOPS_LOOP_DECK_INTERNAL_H
