/*
 * LoopStateClip.h - Song Editor clip referencing a live Loop Deck State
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

#ifndef OPENLOOPS_LOOP_STATE_CLIP_H
#define OPENLOOPS_LOOP_STATE_CLIP_H

#include <QColor>
#include <QString>
#include <atomic>
#include <cstdint>

#include "Clip.h"

namespace lmms
{

namespace gui
{
class LoopStateClipView;
} // namespace gui

/*! \brief Live-linked Loop Deck State block on the Song Editor timeline.
 *
 *  References a LoopDeckState by ID (with name fallback after reload).
 *  Editing and saving the state in the Loop Deck immediately updates every
 *  linked LoopStateClip on the timeline.
 */
class LMMS_EXPORT LoopStateClip : public Clip
{
	Q_OBJECT
public:
	explicit LoopStateClip(Track* track);
	LoopStateClip(const LoopStateClip& other);
	~LoopStateClip() override = default;

	uint32_t stateId() const noexcept { return m_stateId.load(std::memory_order_relaxed); }
	QString stateName() const { return m_stateName; }

	//! Point this clip at a Loop Deck State (updates display name and default color).
	void setState(uint32_t stateId, const QString& stateName = QString());

	//! Resolve the active state ID in LoopDeckEngine (falls back to matching m_stateName if IDs changed).
	uint32_t resolvedStateId() const;

	//! Unique lightweight tag for RT timeline slice coalescing.
	uint32_t clipTag() const noexcept { return m_clipTag; }

	//! Default accent color derived deterministically from stateId.
	static QColor defaultColorForState(uint32_t stateId);

	void saveSettings(QDomDocument& doc, QDomElement& element) override;
	void loadSettings(const QDomElement& element) override;

	QString nodeName() const override
	{
		return QStringLiteral("loopstateclip");
	}

	gui::ClipView* createView(gui::TrackView* tv) override;

	LoopStateClip* clone() override
	{
		return new LoopStateClip(*this);
	}

private:
	std::atomic<uint32_t> m_stateId{0};
	QString m_stateName;
	uint32_t m_clipTag = 0;

	friend class gui::LoopStateClipView;
};

} // namespace lmms

#endif // OPENLOOPS_LOOP_STATE_CLIP_H
