/*
 * AutomationTrackView.h - declaration of class AutomationTrackView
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

#ifndef LMMS_GUI_AUTOMATION_TRACK_VIEW_H
#define LMMS_GUI_AUTOMATION_TRACK_VIEW_H

#include "TrackView.h"

class QLabel;
class QMenu;
class QToolButton;

namespace lmms
{

class AutomatableModel;
class AutomationTrack;
class Track;

namespace gui
{

class TrackLabelButton;

class AutomationTrackView : public TrackView
{
	Q_OBJECT
public:
	AutomationTrackView( AutomationTrack* at, TrackContainerView* tcv );
	~AutomationTrackView() override = default;

	void dragEnterEvent( QDragEnterEvent * _dee ) override;
	void dropEvent( QDropEvent * _de ) override;

	//! @brief Builds a popup menu for adding/revealing automation sub-lanes on an InstrumentTrack or SampleTrack
	static QMenu* buildAddAutomationLaneMenu(Track* track, QWidget* parent);

	//! @brief Reveals an AutomationTrack in Song Editor or Pattern Editor and scrolls it into view
	static void revealAutomationLane(AutomationTrack* lane);

	//! @brief One-click helper to automate the globally most-recently-tweaked parameter
	static AutomationTrack* automateLastTouched(Track* preferredOwner = nullptr, QWidget* feedbackParent = nullptr);

protected:
	void paintEvent(QPaintEvent* pe) override;

private slots:
	void updateSubLaneAppearance();

private:
	static constexpr int SubLaneDefaultHeight = 48;

	TrackLabelButton* m_tlb = nullptr;
	QLabel* m_indentBadge = nullptr;
	QToolButton* m_addLaneBtn = nullptr;
	QToolButton* m_removeLaneBtn = nullptr;
} ;


} // namespace gui

} // namespace lmms

#endif // LMMS_GUI_AUTOMATION_TRACK_VIEW_H
