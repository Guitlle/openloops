/*
 * AutomationTrack.cpp - AutomationTrack handles automation of objects without
 *                       a track
 *
 * Copyright (c) 2008-2014 Tobias Doerffel <tobydox/at/users.sourceforge.net>
 * Copyright (c) 2006-2008 Javier Serrano Polo <jasp00/at/users.sourceforge.net>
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

#include "AutomationTrack.h"

#include <QDomElement>

#include "AutomationTrackView.h"
#include "AutomationClip.h"
#include "AutomatableModel.h"
#include "Engine.h"
#include "PatternStore.h"
#include "ProjectJournal.h"
#include "Song.h"
#include "TrackContainer.h"

namespace lmms
{

namespace
{
JournallingObject* resolveJournalId(jo_id_t id)
{
	auto* journal = Engine::projectJournal();
	if (!journal || id == 0) { return nullptr; }

	if (auto* obj = journal->journallingObject(id))
	{
		return obj;
	}
	if (auto* obj = journal->journallingObject(ProjectJournal::idFromSave(id)))
	{
		return obj;
	}
	return journal->journallingObject(ProjectJournal::idToSave(id));
}
} // namespace


AutomationTrack::AutomationTrack( TrackContainer* tc, bool _hidden ) :
	Track( _hidden ? Type::HiddenAutomation : Type::Automation, tc )
{
	setName( tr( "Automation track" ) );
}

AutomationTrack::~AutomationTrack()
{
	if (auto* owner = m_ownerTrack.data())
	{
		m_ownerTrack = nullptr;
		owner->notifyAutomationLanesChanged();
	}
}

bool AutomationTrack::play( const TimePos & time_start, const f_cnt_t _frames,
							const f_cnt_t _frame_base, int _clip_num )
{
	return false;
}




gui::TrackView* AutomationTrack::createView( gui::TrackContainerView* tcv )
{
	return new gui::AutomationTrackView( this, tcv );
}




Clip* AutomationTrack::createClip(const TimePos & pos)
{
	auto p = new AutomationClip(this);
	p->movePosition(pos);

	const auto* song = Engine::getSong();
	const auto* journal = Engine::projectJournal();
	const bool isRestoring = (song && song->isLoadingProject())
		|| (journal && journal->isApplyingHistory());

	if (m_targetModel && !isRestoring)
	{
		p->setProgressionType(AutomationClip::ProgressionType::Linear);
		p->addObject(m_targetModel.data(), false);
		if (!name().isEmpty())
		{
			p->setName(name());
		}
		if (trackContainer() != Engine::patternStore())
		{
			const float initVal = m_targetModel->inverseScaledValue(m_targetModel->value<float>());
			const TimePos defaultLen(1, 0);
			p->putValue(TimePos(0), initVal, false, true);
			p->putValue(defaultLen, initVal, false, true);
			p->changeLength(defaultLen);
			p->setAutoResize(false);
		}
	}

	return p;
}


void AutomationTrack::setOwnerTrack(Track* owner)
{
	if (owner && (!owner->canOwnAutomationLanes() || owner->trackContainer() != trackContainer()))
	{
		owner = nullptr;
	}
	if (m_ownerTrack == owner)
	{
		return;
	}
	Track* oldOwner = m_ownerTrack.data();
	m_ownerTrack = owner;
	m_pendingOwnerTrackId = 0;

	if (oldOwner)
	{
		oldOwner->notifyAutomationLanesChanged();
	}
	if (owner)
	{
		owner->notifyAutomationLanesChanged();
	}
	emit ownerTrackChanged();
}


void AutomationTrack::setTargetModel(AutomatableModel* model)
{
	if (m_targetModel == model)
	{
		return;
	}
	m_targetModel = model;
	m_pendingTargetModelId = 0;
	emit targetModelChanged();
}


void AutomationTrack::saveTrackSpecificSettings(QDomDocument& doc, QDomElement& _this, bool presetMode)
{
	Q_UNUSED(doc);
	if (presetMode) { return; }

	if (m_ownerTrack)
	{
		_this.setAttribute("owner_track_id", ProjectJournal::idToSave(m_ownerTrack->id()));
	}
	if (m_targetModel)
	{
		_this.setAttribute("target_model_id", ProjectJournal::idToSave(m_targetModel->id()));
	}
}




void AutomationTrack::loadTrackSpecificSettings( const QDomElement & _this )
{
	// just in case something somehow wrent wrong...
	if( type() == Type::HiddenAutomation )
	{
		setMuted( false );
	}

	m_ownerTrack = nullptr;
	m_pendingOwnerTrackId = _this.hasAttribute("owner_track_id")
		? _this.attribute("owner_track_id").toInt()
		: 0;

	m_targetModel = nullptr;
	m_pendingTargetModelId = _this.hasAttribute("target_model_id")
		? _this.attribute("target_model_id").toInt()
		: 0;
}


void AutomationTrack::resolveAllOwners()
{
	auto resolveContainer = [](TrackContainer* tc) {
		if (!tc) { return; }
		for (Track* track : tc->tracks())
		{
			auto* at = dynamic_cast<AutomationTrack*>(track);
			if (!at) { continue; }

			if (at->m_pendingTargetModelId != 0)
			{
				if (auto* mod = dynamic_cast<AutomatableModel*>(resolveJournalId(at->m_pendingTargetModelId)))
				{
					at->setTargetModel(mod);
				}
				at->m_pendingTargetModelId = 0;
			}

			// Fallback: infer targetModel from first clip's linked object if not explicitly set
			if (!at->m_targetModel)
			{
				for (Clip* clip : at->getClips())
				{
					if (auto* ac = dynamic_cast<AutomationClip*>(clip);
						ac && !ac->objects().empty() && ac->objects().front())
					{
						at->setTargetModel(ac->objects().front().data());
						break;
					}
				}
			}

			if (at->m_pendingOwnerTrackId != 0)
			{
				Track* resolvedOwner = dynamic_cast<Track*>(resolveJournalId(at->m_pendingOwnerTrackId));
				if (!resolvedOwner && at->m_targetModel)
				{
					resolvedOwner = AutomationClip::findOwnerTrackForModel(at->m_targetModel.data());
				}
				if (resolvedOwner && resolvedOwner->canOwnAutomationLanes() && resolvedOwner->trackContainer() == tc)
				{
					at->setOwnerTrack(resolvedOwner);
				}
				at->m_pendingOwnerTrackId = 0;
			}
		}
	};

	resolveContainer(Engine::getSong());
	resolveContainer(Engine::patternStore());
}


} // namespace lmms
