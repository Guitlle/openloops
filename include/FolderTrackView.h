/*
 * FolderTrackView.h - Song Editor view for collapsible FolderTrack (Bus Track)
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

#ifndef OPENLOOPS_FOLDER_TRACK_VIEW_H
#define OPENLOOPS_FOLDER_TRACK_VIEW_H

#include <QPointer>

#include "FolderTrack.h"
#include "TrackView.h"

class QLabel;
class QPushButton;
class QWidget;

namespace lmms
{

class FolderTrack;

namespace gui
{

class MixerChannelLcdSpinBox;
class TrackLabelButton;
class VolumeKnob;

class FolderTrackView : public TrackView
{
	Q_OBJECT
public:
	FolderTrackView(FolderTrack* track, TrackContainerView* tcv);
	~FolderTrackView() override = default;

	FolderTrack* folderTrack() const { return m_folderTrack.data(); }
	QMenu* createMixerMenu(QString title, QString newMixerLabel) override;

public slots:
	void toggleExpanded();
	void openBusMixerChannel();
	void refreshFolderUi();

private slots:
	void assignMixerChannel(int channelIndex);
	void createNewMixerChannel();

private:
	QPointer<FolderTrack> m_folderTrack;
	QWidget* m_accentBar = nullptr;
	QPushButton* m_expandBtn = nullptr;
	TrackLabelButton* m_trackLabel = nullptr;
	QLabel* m_countBadge = nullptr;
	QPushButton* m_fxBtn = nullptr;
	MixerChannelLcdSpinBox* m_busLcd = nullptr;
	VolumeKnob* m_busVolKnob = nullptr;
};

} // namespace gui
} // namespace lmms

#endif // OPENLOOPS_FOLDER_TRACK_VIEW_H
