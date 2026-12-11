/*
 * LoopStateClipView.h - Visual Song Editor block for a live-linked Loop Deck State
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

#ifndef OPENLOOPS_LOOP_STATE_CLIP_VIEW_H
#define OPENLOOPS_LOOP_STATE_CLIP_VIEW_H

#include <QPixmap>

#include "ClipView.h"

namespace lmms
{
class LoopStateClip;

namespace gui
{

class LoopStateClipView : public ClipView
{
	Q_OBJECT
public:
	LoopStateClipView(Clip* clip, TrackView* tv);
	~LoopStateClipView() override = default;

protected:
	void paintEvent(QPaintEvent* pe) override;
	void mouseDoubleClickEvent(QMouseEvent* me) override;
	void constructContextMenu(QMenu* cm) override;

private slots:
	void openStateInLoopDeck();
	void unpackToEditableTracks();
	void onLoopDeckChanged();

private:
	LoopStateClip* m_loopStateClip = nullptr;
	QPixmap m_paintPixmap;
};

} // namespace gui
} // namespace lmms

#endif // OPENLOOPS_LOOP_STATE_CLIP_VIEW_H
