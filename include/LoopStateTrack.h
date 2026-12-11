/*
 * LoopStateTrack.h - Song Editor track hosting live-linked Loop Deck State blocks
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

#ifndef OPENLOOPS_LOOP_STATE_TRACK_H
#define OPENLOOPS_LOOP_STATE_TRACK_H

#include <cstdint>

#include "Track.h"

namespace lmms
{

class LoopStateClip;
class Song;
class TrackContainer;

namespace gui
{
class LoopStateTrackView;
} // namespace gui

/*! Track type used in the Song Editor to arrange live-linked Loop Deck States
 *  (Intro, Verse, Chorus, Bridge, etc.) as resizable, non-destructive blocks.
 */
class LMMS_EXPORT LoopStateTrack : public Track
{
	Q_OBJECT
public:
	explicit LoopStateTrack(TrackContainer* tc);
	~LoopStateTrack() override;

	bool play(const TimePos& start, const f_cnt_t frames,
		const f_cnt_t frameBase, int clipNum = -1) override;

	gui::TrackView* createView(gui::TrackContainerView* tcv) override;
	Clip* createClip(const TimePos& pos) override;

	void saveTrackSpecificSettings(QDomDocument& doc, QDomElement& parent, bool presetMode) override;
	void loadTrackSpecificSettings(const QDomElement& element) override;

	//! Create a linked LoopStateClip referencing a specific Loop Deck State at pos.
	LoopStateClip* addStateClip(uint32_t stateId, const TimePos& pos, int bars = 4);

	//! Compute the next unoccupied bar position on this track (rounded up to full bars).
	TimePos nextFreeBarPos() const;

	//! Find an existing LoopStateTrack in song or create one named "Loop Deck".
	static LoopStateTrack* findOrCreate(Song* song);

protected:
	QString nodeName() const override
	{
		return QStringLiteral("loopstatetrack");
	}

private:
	bool m_registeredWithSong = false;

	friend class gui::LoopStateTrackView;
};

} // namespace lmms

#endif // OPENLOOPS_LOOP_STATE_TRACK_H
