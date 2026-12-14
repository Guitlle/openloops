/*
 * FolderTrack.h - Collapsible Song Editor Folder / Bus Track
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

#ifndef OPENLOOPS_FOLDER_TRACK_H
#define OPENLOOPS_FOLDER_TRACK_H

#include <QColor>
#include <vector>

#include "AutomatableModel.h"
#include "Track.h"

namespace lmms
{

namespace gui
{
class FolderTrackView;
}

class LMMS_EXPORT FolderTrack : public Track
{
	Q_OBJECT
public:
	explicit FolderTrack(TrackContainer* tc);
	~FolderTrack() override;

	bool play(const TimePos& /*start*/, const f_cnt_t /*frames*/,
		const f_cnt_t /*frameBase*/, int /*clipNum*/ = -1) override
	{
		return false;
	}

	QString nodeName() const override { return QStringLiteral("foldertrack"); }
	gui::TrackView* createView(gui::TrackContainerView* tcv) override;
	Clip* createClip(const TimePos& /*pos*/) override { return nullptr; }

	void saveTrackSpecificSettings(QDomDocument& doc, QDomElement& parent, bool presetMode) override;
	void loadTrackSpecificSettings(const QDomElement& elem) override;

	int ownFolderId() const noexcept { return m_ownFolderId; }

	bool isExpanded() const noexcept { return m_expanded; }
	void setExpanded(bool expanded);

	int busChannel() const { return m_busChannelModel.value(); }
	void setBusChannel(int channel);
	IntModel* busChannelModel() { return &m_busChannelModel; }

	QColor accentColor() const { return m_accentColor; }
	void setAccentColor(const QColor& color);

	//! All tracks in this TrackContainer whose folderId() == ownFolderId().
	std::vector<Track*> childTracks() const;

	//! Assign `track` into this folder and optionally route its mixer channel to busChannel().
	void addChildTrack(Track* track, bool routeToBus = true);
	void removeChildTrack(Track* track);
	void ungroupAllChildren();

	//! Allocate a fresh Mixer bus channel named after this folder and assign it as busChannel().
	int ensureBusChannel();

	//! Look up a FolderTrack in `tc` by its ownFolderId.
	static FolderTrack* findByFolderId(const TrackContainer* tc, int folderId);

signals:
	void folderStateChanged();
	void busChannelChanged(int channel);

private slots:
	void onBusChannelModelChanged();
	void onMuteChanged();
	void onSoloChanged();
	void onNameChanged();

private:
	static int allocateNextFolderId();
	static QColor defaultColorForId(int id);

	int m_ownFolderId = 0;
	bool m_expanded = true;
	IntModel m_busChannelModel;
	QColor m_accentColor;
	bool m_syncingBus = false;
};

} // namespace lmms

#endif // OPENLOOPS_FOLDER_TRACK_H
