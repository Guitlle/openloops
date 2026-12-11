/*
 * LoopStateTrack.h - Song Editor Virtual Pattern track mapped 1:1 to a Loop Deck State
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

#include <QString>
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

/*! Virtual Pattern track in the Song Editor mapped 1:1 to a Loop Deck State
 *  (Intro, Verse, Chorus, Bridge, etc.). Clicking any bar on this row places
 *  a live-linked block of that State, just like a classic PatternTrack.
 */
class LMMS_EXPORT LoopStateTrack : public Track
{
	Q_OBJECT
public:
	explicit LoopStateTrack(TrackContainer* tc);
	~LoopStateTrack() override;

	uint32_t stateId() const noexcept { return m_stateId; }
	QString stateName() const { return m_stateName; }

	//! Bind this Virtual Pattern track row to a Loop Deck State (syncs name, color, and clips).
	void bindState(uint32_t stateId, const QString& stateName);

	//! Sync Song Editor inline renames back to the linked Loop Deck State.
	void setName(const QString& newName) override;

	bool play(const TimePos& start, const f_cnt_t frames,
		const f_cnt_t frameBase, int clipNum = -1) override;

	gui::TrackView* createView(gui::TrackContainerView* tcv) override;
	Clip* createClip(const TimePos& pos) override;

	void saveTrackSpecificSettings(QDomDocument& doc, QDomElement& parent, bool presetMode) override;
	void loadTrackSpecificSettings(const QDomElement& element) override;

	//! Create a linked LoopStateClip on this track at pos (defaults to this track's bound state).
	LoopStateClip* addStateClip(uint32_t stateId, const TimePos& pos, int bars = 0);

	//! Compute the next unoccupied bar position on this track (rounded up to full bars).
	TimePos nextFreeBarPos() const;

	//! Find the Virtual Pattern track bound to stateId in song (or nullptr if none).
	static LoopStateTrack* findForState(Song* song, uint32_t stateId);

	//! Find or create the Virtual Pattern track row for a specific Loop Deck State.
	static LoopStateTrack* findOrCreateForState(Song* song, uint32_t stateId, const QString& stateName);

	//! Remove and delete the Virtual Pattern track bound to stateId (if present in song).
	static void removeForState(Song* song, uint32_t stateId);

	//! Remove all LoopStateTracks from song (safe no-op if song has none).
	static void removeAllFromSong(Song* song);

protected:
	QString nodeName() const override
	{
		return QStringLiteral("loopstatetrack");
	}

private:
	uint32_t m_stateId = 0;
	QString m_stateName;
	bool m_registeredWithSong = false;
	bool m_syncingFromDeck = false;

	friend class gui::LoopStateTrackView;
};

} // namespace lmms

#endif // OPENLOOPS_LOOP_STATE_TRACK_H
