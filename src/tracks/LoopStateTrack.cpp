/*
 * LoopStateTrack.cpp - Song Editor track hosting live-linked Loop Deck State blocks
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

#include "LoopStateTrack.h"

#include <QDomElement>
#include <algorithm>
#include <cmath>

#include "AudioEngine.h"
#include "Engine.h"
#include "LoopDeck.h"
#include "LoopStateClip.h"
#include "LoopStateTrackView.h"
#include "Song.h"

namespace lmms
{

LoopStateTrack::LoopStateTrack(TrackContainer* tc)
	: Track(Track::Type::LoopState, tc)
{
	setName(tr("Loop Deck"));
	if (auto* song = dynamic_cast<Song*>(tc))
	{
		song->registerLoopStateTrack();
		m_registeredWithSong = true;
	}
}

LoopStateTrack::~LoopStateTrack()
{
	if (m_registeredWithSong)
	{
		if (auto* song = dynamic_cast<Song*>(trackContainer()))
		{
			song->unregisterLoopStateTrack();
		}
		m_registeredWithSong = false;
	}
}

bool LoopStateTrack::play(const TimePos& /*start*/, const f_cnt_t /*frames*/,
	const f_cnt_t /*frameBase*/, int /*clipNum*/)
{
	// Sample-accurate Song timeline playback for LoopStateTrack is driven
	// per-frame-segment in Song::collectLoopStateSlicesRT() so sub-tick
	// audio periods never drop frames.
	return false;
}

gui::TrackView* LoopStateTrack::createView(gui::TrackContainerView* tcv)
{
	return new gui::LoopStateTrackView(this, tcv);
}

Clip* LoopStateTrack::createClip(const TimePos& pos)
{
	auto* clip = new LoopStateClip(this);
	clip->saveJournallingState(false);
	clip->movePosition(pos);

	uint32_t defaultStateId = 0;
	QString defaultStateName;
	if (auto* ae = Engine::audioEngine(); ae && ae->loopDeck())
	{
		auto* deck = ae->loopDeck();
		defaultStateId = deck->activeStateId();
		const auto stList = deck->states();
		if (defaultStateId == 0 && !stList.empty())
		{
			defaultStateId = stList.front().id;
		}
		for (const auto& st : stList)
		{
			if (st.id == defaultStateId)
			{
				defaultStateName = st.name;
				break;
			}
		}
	}
	int defaultBars = 4;
	if (defaultStateId != 0)
	{
		clip->setState(defaultStateId, defaultStateName);
		if (auto* ae = Engine::audioEngine(); ae && ae->loopDeck())
		{
			defaultBars = ae->loopDeck()->recommendedBarsForState(defaultStateId);
		}
	}
	clip->changeLength(TimePos(std::max(1, defaultBars), 0));
	clip->restoreJournallingState();
	return clip;
}

void LoopStateTrack::saveTrackSpecificSettings(QDomDocument& /*doc*/, QDomElement& /*parent*/, bool /*presetMode*/)
{
	// Track-specific metadata is carried by individual <loopstateclip> children.
}

void LoopStateTrack::loadTrackSpecificSettings(const QDomElement& /*element*/)
{
}

LoopStateClip* LoopStateTrack::addStateClip(uint32_t stateId, const TimePos& pos, int bars)
{
	auto* clip = new LoopStateClip(this);
	clip->saveJournallingState(false);
	clip->movePosition(pos);
	clip->changeLength(TimePos(std::max(1, bars), 0));

	QString stName;
	if (auto* ae = Engine::audioEngine(); ae && ae->loopDeck())
	{
		for (const auto& st : ae->loopDeck()->states())
		{
			if (st.id == stateId)
			{
				stName = st.name;
				break;
			}
		}
	}
	clip->setState(stateId, stName);
	clip->restoreJournallingState();
	return clip;
}

TimePos LoopStateTrack::nextFreeBarPos() const
{
	tick_t maxEnd = 0;
	for (const Clip* c : getClips())
	{
		if (c)
		{
			maxEnd = std::max(maxEnd, c->endPosition().getTicks());
		}
	}
	const tick_t tpb = std::max<tick_t>(1, TimePos::ticksPerBar());
	const bar_t nextBar = (maxEnd + tpb - 1) / tpb;
	return TimePos(nextBar, 0);
}

LoopStateTrack* LoopStateTrack::findOrCreate(Song* song)
{
	if (!song) { return nullptr; }
	for (Track* t : song->tracks())
	{
		if (t && t->type() == Track::Type::LoopState)
		{
			return static_cast<LoopStateTrack*>(t);
		}
	}
	return dynamic_cast<LoopStateTrack*>(Track::create(Track::Type::LoopState, song));
}

} // namespace lmms
