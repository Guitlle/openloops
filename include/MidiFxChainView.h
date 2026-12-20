/*
 * MidiFxChainView.h - Compact inline stackable MIDI FX rack widget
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

#ifndef OPENLOOPS_GUI_MIDI_FX_CHAIN_VIEW_H
#define OPENLOOPS_GUI_MIDI_FX_CHAIN_VIEW_H

#include <QPointer>
#include <QWidget>

#include "MidiFx.h"
#include "lmms_export.h"

class QLabel;
class QPushButton;
class QScrollArea;
class QTimer;
class QVBoxLayout;

namespace lmms
{

class InstrumentTrack;

namespace gui
{

class LMMS_EXPORT MidiFxChainView : public QWidget
{
	Q_OBJECT
public:
	explicit MidiFxChainView(InstrumentTrack* track, QWidget* parent = nullptr);
	~MidiFxChainView() override = default;

	void setTrack(InstrumentTrack* track);
	InstrumentTrack* track() const { return m_track.data(); }

	int deviceCardCount() const;

public slots:
	void rebuildCards();
	void bakeTrackClips();

private:
	struct LivePatternBadgeEntry
	{
		size_t index = 0;
		QPointer<QLabel> badge;
	};

	QWidget* createDeviceCard(size_t index, const MidiFxDeviceConfig& cfg);
	void updateToolbarState();
	void pollLivePatternStatus();

	QPointer<InstrumentTrack> m_track;
	QPointer<MidiFxChain> m_chain;
	bool m_updatingFromUi = false;

	QPushButton* m_addBtn = nullptr;
	QPushButton* m_bakeBtn = nullptr;
	QPushButton* m_clearBtn = nullptr;
	QLabel* m_statusLabel = nullptr;

	QScrollArea* m_scrollArea = nullptr;
	QWidget* m_cardsContainer = nullptr;
	QVBoxLayout* m_cardsLayout = nullptr;
	QTimer* m_liveStatusTimer = nullptr;
	std::vector<LivePatternBadgeEntry> m_patternBadges;
};

} // namespace gui

} // namespace lmms

#endif // OPENLOOPS_GUI_MIDI_FX_CHAIN_VIEW_H
