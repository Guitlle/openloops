/*
 * PatternStore.cpp - model-component of Pattern Editor
 *
 * Copyright (c) 2004-2014 Tobias Doerffel <tobydox/at/users.sourceforge.net>
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public
 * License along with this program (see COPYING); if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 *
 */


#include "PatternStore.h"

#include <algorithm>
#include <QDomElement>

#include "Clip.h"
#include "Engine.h"
#include "MidiClip.h"
#include "PatternTrack.h"
#include "Song.h"

namespace lmms
{


PatternStore::PatternStore() :
	TrackContainer(),
	m_patternComboBoxModel(this),
	m_swingModel(0.0f, 0.0f, 100.0f, 1.0f, this, tr("Swing"))
{
	setType(Type::Pattern);
}


void PatternStore::saveSettings(QDomDocument& doc, QDomElement& parent)
{
	TrackContainer::saveSettings(doc, parent);
	if (m_swingModel.value() > 0.0f)
	{
		parent.setAttribute("swing", m_swingModel.value());
	}
}


void PatternStore::loadSettings(const QDomElement& el)
{
	m_swingModel.setValue(std::clamp(el.attribute("swing", "0").toFloat(), 0.0f, 100.0f));
	TrackContainer::loadSettings(el);
}


void PatternStore::setSwingPercent(float percent)
{
	m_swingModel.setValue(std::clamp(percent, 0.0f, 100.0f));
}




bool PatternStore::play(TimePos start, f_cnt_t frames, f_cnt_t offset, int clipNum)
{
	bool notePlayed = false;

	const bar_t patBars = lengthOfPattern(clipNum);
	if (patBars <= 0)
	{
		return false;
	}

	const tick_t patLenTicks = patBars * TimePos::ticksPerBar();
	const tick_t rawTicks = start.getTicks();
	const tick_t wrappedDefault = ((rawTicks % patLenTicks) + patLenTicks) % patLenTicks;

	const TrackList& tl = tracks();
	for (Track* t : tl)
	{
		TimePos trackStart(wrappedDefault);
		if (clipNum >= 0 && t->type() == Track::Type::Instrument && clipNum < t->numOfClips())
		{
			if (const auto* mc = dynamic_cast<MidiClip*>(t->getClip(clipNum));
				mc && (mc->type() == MidiClip::Type::BeatClip || mc->isCodeMode()))
			{
				const tick_t loopTicks = mc->stepLoopTicks();
				if (loopTicks > 0)
				{
					const tick_t wrapped = ((rawTicks % loopTicks) + loopTicks) % loopTicks;
					trackStart = TimePos(wrapped);
				}
			}
		}

		if (t->play(trackStart, frames, offset, clipNum))
		{
			notePlayed = true;
		}
	}

	return notePlayed;
}




void PatternStore::updateAfterTrackAdd()
{
	if (numOfPatterns() == 0 && !Engine::getSong()->isLoadingProject())
	{
		Engine::getSong()->addPatternTrack();
	}
}




bar_t PatternStore::lengthOfPattern(int pattern) const
{
	TimePos maxLength = TimePos::ticksPerBar();

	const TrackList & tl = tracks();
	for (Track * t : tl)
	{
		// Don't create Clips here if they don't exist, and only takes into account MIDI clips
		// because the length of Automation / Sample clips is defined based on this method's output.
		if (pattern < t->numOfClips() && t->type() == Track::Type::Instrument)
		{
			maxLength = std::max(maxLength, t->getClip(pattern)->length());
		}
	}

	return maxLength.nextFullBar();
}




int PatternStore::numOfPatterns() const
{
	return Engine::getSong()->countTracks(Track::Type::Pattern);
}




void PatternStore::removePattern(int pattern)
{
	const TrackList& tl = tracks();
	for (Track * t : tl)
	{
		delete t->getClip(pattern);
		t->removeBar(pattern * DefaultTicksPerBar);
	}
	if (pattern <= currentPattern())
	{
		setCurrentPattern(std::max(currentPattern() - 1, 0));
	}
}




void PatternStore::swapPattern(int pattern1, int pattern2)
{
	const TrackList& tl = tracks();
	for (Track * t : tl)
	{
		t->swapPositionOfClips(pattern1, pattern2);
	}
	updateComboBox();
}




void PatternStore::updatePatternTrack(Clip* clip)
{
	PatternTrack * t = PatternTrack::findPatternTrack(clip->startPosition() / DefaultTicksPerBar);
	if (t != nullptr)
	{
		t->dataChanged();
	}
	emit trackUpdated();
}




void PatternStore::fixIncorrectPositions()
{
	const TrackList& tl = tracks();
	for (Track * t : tl)
	{
		for (int i = 0; i < numOfPatterns(); ++i)
		{
			t->getClip(i)->movePosition(TimePos(i, 0));
		}
	}
}




void PatternStore::play()
{
	if (Engine::getSong()->playMode() != Song::PlayMode::Pattern)
	{
		Engine::getSong()->playPattern();
	}
	else
	{
		Engine::getSong()->togglePause();
	}
}




void PatternStore::stop()
{
	Engine::getSong()->stop();
}




void PatternStore::updateComboBox()
{
	const int curPattern = currentPattern();

	m_patternComboBoxModel.clear();

	for (int i = 0; i < numOfPatterns(); ++i)
	{
		PatternTrack* pt = PatternTrack::findPatternTrack(i);
		m_patternComboBoxModel.addItem(pt->name());
	}
	setCurrentPattern(curPattern);
}




void PatternStore::createClipsForPattern(int pattern)
{
	const TrackList& tl = tracks();
	for (Track * t : tl)
	{
		t->createClipsForPattern(pattern);
	}
}

AutomatedValueMap PatternStore::automatedValuesAt(TimePos time, int clipNum) const
{
	Q_ASSERT(clipNum >= 0);
	Q_ASSERT(time.getTicks() >= 0);

	auto lengthBars = lengthOfPattern(clipNum);
	auto lengthTicks = lengthBars * TimePos::ticksPerBar();
	if (time > lengthTicks)
	{
		time = lengthTicks;
	}

	return TrackContainer::automatedValuesAt(time + (TimePos::ticksPerBar() * clipNum), clipNum);
}


} // namespace lmms
