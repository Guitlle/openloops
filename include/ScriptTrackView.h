/*
 * ScriptTrackView.h - Song Editor TrackView & ClipView for Python Trigger Tracks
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

#ifndef OPENLOOPS_GUI_SCRIPT_TRACK_VIEW_H
#define OPENLOOPS_GUI_SCRIPT_TRACK_VIEW_H

#include <QPointer>
#include <QRect>

#include "ClipView.h"
#include "TrackView.h"

class QLabel;
class QPushButton;

namespace lmms
{

class ScriptClip;
class ScriptTrack;

namespace gui
{

class TrackLabelButton;

class ScriptClipView : public ClipView
{
	Q_OBJECT
public:
	ScriptClipView(ScriptClip* clip, TrackView* tv);
	~ScriptClipView() override = default;

	ScriptClip* scriptClip() const { return m_scriptClip.data(); }
	QRect runButtonRect() const;

public slots:
	void openEditDialog();
	void runTriggerNow();

protected:
	void paintEvent(QPaintEvent* pe) override;
	void mousePressEvent(QMouseEvent* me) override;
	void mouseDoubleClickEvent(QMouseEvent* me) override;
	void mouseMoveEvent(QMouseEvent* me) override;
	void leaveEvent(QEvent* ev) override;
	void constructContextMenu(QMenu* cm) override;

private:
	void refreshToolTip();

	QPointer<ScriptClip> m_scriptClip;
	bool m_hoverRunBtn = false;
};

class ScriptTrackView : public TrackView
{
	Q_OBJECT
public:
	ScriptTrackView(ScriptTrack* track, TrackContainerView* tcv);
	~ScriptTrackView() override = default;

	ScriptTrack* scriptTrack() const { return m_scriptTrack.data(); }

private slots:
	void addTriggerAtPlayhead();
	void refreshHeaderUi();

private:
	QPointer<ScriptTrack> m_scriptTrack;
	TrackLabelButton* m_trackLabel = nullptr;
	QLabel* m_countBadge = nullptr;
	QPushButton* m_addTrigBtn = nullptr;
};

} // namespace gui

} // namespace lmms

#endif // OPENLOOPS_GUI_SCRIPT_TRACK_VIEW_H
