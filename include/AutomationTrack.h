/*
 * AutomationTrack.h - declaration of class AutomationTrack, which handles
 *                     automation of objects without a track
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

#ifndef LMMS_AUTOMATION_TRACK_H
#define LMMS_AUTOMATION_TRACK_H

#include <QPointer>

#include "Track.h"

namespace lmms
{

class AutomatableModel;

namespace gui
{
class AutomationTrackView;
}

class LMMS_EXPORT AutomationTrack : public Track
{
	Q_OBJECT
public:
	AutomationTrack( TrackContainer* tc, bool _hidden = false );
	~AutomationTrack() override;

	bool play( const TimePos & _start, const f_cnt_t _frames,
						const f_cnt_t _frame_base, int _clip_num = -1 ) override;

	QString nodeName() const override
	{
		return "automationtrack";
	}

	gui::TrackView * createView( gui::TrackContainerView* ) override;
	Clip* createClip(const TimePos & pos) override;

	void saveTrackSpecificSettings(QDomDocument& doc, QDomElement& parent, bool presetMode) override;
	void loadTrackSpecificSettings( const QDomElement & _this ) override;

	//! @brief Optional parent track (InstrumentTrack/SampleTrack) when displayed as a collapsible sub-lane
	Track* ownerTrack() const { return m_ownerTrack.data(); }
	void setOwnerTrack(Track* owner);
	bool isSubLane() const { return !m_ownerTrack.isNull(); }

	//! @brief Primary target parameter for this lane (auto-attached to newly created clips)
	AutomatableModel* targetModel() const { return m_targetModel.data(); }
	void setTargetModel(AutomatableModel* model);

	//! @brief Resolves pending owner_track_id and target_model_id attributes after XML restore
	static void resolveAllOwners();

signals:
	void ownerTrackChanged();
	void targetModelChanged();

private:
	QPointer<Track> m_ownerTrack;
	jo_id_t m_pendingOwnerTrackId = 0;
	QString m_pendingOwnerTrackUid;
	QPointer<AutomatableModel> m_targetModel;
	jo_id_t m_pendingTargetModelId = 0;
	QString m_pendingTargetPath;
	QString m_pendingTargetRel;

	friend class Track;
	friend class gui::AutomationTrackView;

} ;


} // namespace lmms

#endif // LMMS_AUTOMATION_TRACK_H
