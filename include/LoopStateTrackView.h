/*
 * LoopStateTrackView.h - Song Editor track view for LoopStateTrack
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

#ifndef OPENLOOPS_LOOP_STATE_TRACK_VIEW_H
#define OPENLOOPS_LOOP_STATE_TRACK_VIEW_H

#include "TrackView.h"

namespace lmms
{
class LoopStateTrack;

namespace gui
{

class TrackLabelButton;

class LoopStateTrackView : public TrackView
{
	Q_OBJECT
public:
	LoopStateTrackView(LoopStateTrack* track, TrackContainerView* tcv);
	~LoopStateTrackView() override = default;

	LoopStateTrack* loopStateTrack() const { return m_loopStateTrack; }

private slots:
	void onTrackLabelClicked();

private:
	LoopStateTrack* m_loopStateTrack = nullptr;
	TrackLabelButton* m_trackLabel = nullptr;
};

} // namespace gui
} // namespace lmms

#endif // OPENLOOPS_LOOP_STATE_TRACK_VIEW_H
