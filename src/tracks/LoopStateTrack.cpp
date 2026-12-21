/*
 * LoopStateTrack.cpp - Song Editor Virtual Pattern track mapped 1:1 to a Loop Deck State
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
#include <vector>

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
	setName(tr("Loop State"));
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
			song->updateLoopStateSoloState();
		}
		m_registeredWithSong = false;
	}
}

void LoopStateTrack::setName(const QString& newName)
{
	const QString trimmed = newName.trimmed();
	if (trimmed.isEmpty())
	{
		return;
	}
	Track::setName(trimmed);
	if (!m_syncingFromDeck && m_stateId != 0 && trimmed != m_stateName)
	{
		m_stateName = trimmed;
		for (Clip* c : getClips())
		{
			if (auto* lsc = dynamic_cast<LoopStateClip*>(c))
			{
				lsc->setState(m_stateId, m_stateName);
			}
		}
		if (auto* ae = Engine::audioEngine(); ae && ae->loopDeck())
		{
			m_syncingFromDeck = true;
			ae->loopDeck()->renameState(m_stateId, trimmed);
			m_syncingFromDeck = false;
		}
	}
}

void LoopStateTrack::bindState(uint32_t stateId, const QString& stateName)
{
	m_stateId = stateId;
	if (!stateName.trimmed().isEmpty())
	{
		m_stateName = stateName.trimmed();
	}
	else if (auto* ae = Engine::audioEngine(); ae && ae->loopDeck())
	{
		for (const auto& st : ae->loopDeck()->states())
		{
			if (st.id == stateId)
			{
				m_stateName = st.name;
				break;
			}
		}
	}

	const QString display = m_stateName.isEmpty() ? tr("Loop State") : m_stateName;
	if (name() != display)
	{
		m_syncingFromDeck = true;
		Track::setName(display);
		m_syncingFromDeck = false;
	}
	if (!color().has_value() && stateId != 0)
	{
		setColor(LoopStateClip::defaultColorForState(stateId));
	}

	for (Clip* c : getClips())
	{
		if (auto* lsc = dynamic_cast<LoopStateClip*>(c))
		{
			lsc->setState(m_stateId, m_stateName);
		}
	}
	emit dataChanged();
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

	uint32_t targetId = m_stateId;
	QString targetName = m_stateName;
	int defaultBars = 4;

	if (auto* ae = Engine::audioEngine(); ae && ae->loopDeck())
	{
		auto* deck = ae->loopDeck();
		if (targetId == 0)
		{
			targetId = deck->activeStateId();
			const auto stList = deck->states();
			if (targetId == 0 && !stList.empty())
			{
				targetId = stList.front().id;
			}
		}
		if (targetName.isEmpty() && targetId != 0)
		{
			for (const auto& st : deck->states())
			{
				if (st.id == targetId)
				{
					targetName = st.name;
					break;
				}
			}
		}
		if (targetId != 0)
		{
			defaultBars = deck->recommendedBarsForState(targetId);
		}
	}

	if (targetId != 0)
	{
		clip->setState(targetId, targetName);
	}
	clip->changeLength(TimePos(std::max(1, defaultBars), 0));
	clip->restoreJournallingState();
	return clip;
}

void LoopStateTrack::saveTrackSpecificSettings(QDomDocument& /*doc*/, QDomElement& parent, bool /*presetMode*/)
{
	parent.setAttribute(QStringLiteral("stateid"), static_cast<qulonglong>(m_stateId));
	parent.setAttribute(QStringLiteral("statename"), m_stateName);
}

void LoopStateTrack::loadTrackSpecificSettings(const QDomElement& element)
{
	m_stateId = static_cast<uint32_t>(element.attribute(QStringLiteral("stateid"), QStringLiteral("0")).toULongLong());
	m_stateName = element.attribute(QStringLiteral("statename"), name());
	if (!m_stateName.isEmpty() && name() != m_stateName)
	{
		m_syncingFromDeck = true;
		Track::setName(m_stateName);
		m_syncingFromDeck = false;
	}
}

LoopStateClip* LoopStateTrack::addStateClip(uint32_t stateId, const TimePos& pos, int bars)
{
	const uint32_t effId = (stateId != 0) ? stateId : m_stateId;
	QString stName = (effId == m_stateId) ? m_stateName : QString();
	int effBars = bars;

	if (auto* ae = Engine::audioEngine(); ae && ae->loopDeck())
	{
		auto* deck = ae->loopDeck();
		if (stName.isEmpty())
		{
			for (const auto& st : deck->states())
			{
				if (st.id == effId)
				{
					stName = st.name;
					break;
				}
			}
		}
		if (effBars <= 0 && effId != 0)
		{
			effBars = deck->recommendedBarsForState(effId);
		}
	}
	if (effBars <= 0) { effBars = 4; }

	auto* clip = new LoopStateClip(this);
	clip->saveJournallingState(false);
	clip->movePosition(pos);
	clip->changeLength(TimePos(std::clamp(effBars, 1, 64), 0));
	clip->setState(effId, stName);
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

LoopStateTrack* LoopStateTrack::findForState(Song* song, uint32_t stateId)
{
	if (!song || stateId == 0) { return nullptr; }
	for (Track* t : song->tracks())
	{
		if (t && t->type() == Track::Type::LoopState)
		{
			auto* lst = static_cast<LoopStateTrack*>(t);
			if (lst->stateId() == stateId)
			{
				return lst;
			}
		}
	}
	return nullptr;
}

LoopStateTrack* LoopStateTrack::findOrCreateForState(Song* song, uint32_t stateId, const QString& stateName)
{
	if (!song || stateId == 0) { return nullptr; }
	if (LoopStateTrack* existing = findForState(song, stateId))
	{
		if (!stateName.trimmed().isEmpty() && existing->stateName() != stateName.trimmed())
		{
			existing->bindState(stateId, stateName);
		}
		return existing;
	}
	auto* created = dynamic_cast<LoopStateTrack*>(Track::create(Track::Type::LoopState, song));
	if (created)
	{
		created->bindState(stateId, stateName);
	}
	return created;
}

void LoopStateTrack::removeForState(Song* song, uint32_t stateId)
{
	if (!song || stateId == 0 || !song->hasLoopStateTracks()) { return; }
	std::vector<LoopStateTrack*> toDelete;
	for (Track* t : song->tracks())
	{
		if (t && t->type() == Track::Type::LoopState)
		{
			auto* lst = static_cast<LoopStateTrack*>(t);
			if (lst->stateId() == stateId)
			{
				toDelete.push_back(lst);
			}
		}
	}
	if (toDelete.empty()) { return; }
	if (AudioEngine* ae = Engine::audioEngine())
	{
		auto guard = ae->requestChangesGuard();
		for (LoopStateTrack* lst : toDelete)
		{
			song->removeTrack(lst);
			delete lst;
		}
	}
	else
	{
		for (LoopStateTrack* lst : toDelete)
		{
			song->removeTrack(lst);
			delete lst;
		}
	}
}

void LoopStateTrack::removeAllFromSong(Song* song)
{
	if (!song || !song->hasLoopStateTracks()) { return; }
	std::vector<LoopStateTrack*> toDelete;
	for (Track* t : song->tracks())
	{
		if (t && t->type() == Track::Type::LoopState)
		{
			toDelete.push_back(static_cast<LoopStateTrack*>(t));
		}
	}
	if (toDelete.empty()) { return; }
	if (AudioEngine* ae = Engine::audioEngine())
	{
		auto guard = ae->requestChangesGuard();
		for (LoopStateTrack* lst : toDelete)
		{
			song->removeTrack(lst);
			delete lst;
		}
	}
	else
	{
		for (LoopStateTrack* lst : toDelete)
		{
			song->removeTrack(lst);
			delete lst;
		}
	}
}

} // namespace lmms
