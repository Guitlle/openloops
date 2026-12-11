/*
 * LoopStateTrackView.cpp - Song Editor Virtual Pattern track view for LoopStateTrack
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

#include "LoopStateTrackView.h"

#include <QHBoxLayout>
#include <QSpacerItem>
#include <QVBoxLayout>

#include "AudioEngine.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "LoopDeck.h"
#include "LoopStateTrack.h"
#include "MainWindow.h"
#include "TrackLabelButton.h"
#include "embed.h"

namespace lmms::gui
{

LoopStateTrackView::LoopStateTrackView(LoopStateTrack* track, TrackContainerView* tcv)
	: TrackView(track, tcv)
	, m_loopStateTrack(track)
{
	setFixedHeight(32);
	setAcceptDrops(false);

	m_trackLabel = new TrackLabelButton(this, getTrackSettingsWidget());
	m_trackLabel->setIcon(embed::getIconPixmap("loop_point"));
	m_trackLabel->setToolTip(tr("Virtual Pattern linked to Loop Deck State — click to recall and edit in Loop Deck"));
	m_trackLabel->show();

	auto* masterLayout = new QVBoxLayout(getTrackSettingsWidget());
	masterLayout->setContentsMargins(0, 1, 0, 0);
	auto* layout = new QHBoxLayout();
	layout->setContentsMargins(0, 0, 0, 0);
	layout->addWidget(m_trackLabel);
	layout->addSpacing(4);
	masterLayout->addLayout(layout);
	masterLayout->addSpacerItem(new QSpacerItem(0, 0, QSizePolicy::Minimum, QSizePolicy::Expanding));

	connect(m_trackLabel, &QToolButton::clicked, this, &LoopStateTrackView::onTrackLabelClicked);
	setModel(track);
}

void LoopStateTrackView::onTrackLabelClicked()
{
	if (m_loopStateTrack && m_loopStateTrack->stateId() != 0)
	{
		if (auto* ae = Engine::audioEngine(); ae && ae->loopDeck())
		{
			ae->loopDeck()->recallState(m_loopStateTrack->stateId());
		}
	}
	if (getGUI() && getGUI()->mainWindow())
	{
		getGUI()->mainWindow()->showLoopDeckWin();
	}
}

} // namespace lmms::gui
