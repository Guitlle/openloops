/*
 * FolderTrackView.cpp - Song Editor view for collapsible FolderTrack (Bus Track)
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

#include "FolderTrackView.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QPushButton>

#include "Engine.h"
#include "FolderTrack.h"
#include "GuiApplication.h"
#include "Knob.h"
#include "MainWindow.h"
#include "Mixer.h"
#include "MixerChannelLcdSpinBox.h"
#include "MixerView.h"
#include "TrackContainer.h"
#include "TrackContainerView.h"
#include "TrackContentWidget.h"
#include "TrackLabelButton.h"
#include "embed.h"

namespace lmms::gui
{

FolderTrackView::FolderTrackView(FolderTrack* track, TrackContainerView* tcv)
	: TrackView(track, tcv)
	, m_folderTrack(track)
{
	setFixedHeight(32);

	auto* settings = getTrackSettingsWidget();
	settings->setStyleSheet(QStringLiteral("background: #1c2432;"));

	auto* row = new QHBoxLayout(settings);
	row->setContentsMargins(0, 0, 4, 0);
	row->setSpacing(3);

	m_accentBar = new QWidget(settings);
	m_accentBar->setFixedWidth(4);
	row->addWidget(m_accentBar);

	m_expandBtn = new QPushButton(QStringLiteral("▾"), settings);
	m_expandBtn->setFixedSize(18, 22);
	m_expandBtn->setToolTip(tr("Collapse / Expand Folder tracks"));
	m_expandBtn->setStyleSheet(QStringLiteral(
		"QPushButton { background: #263142; color: #e2e8f0; border: 1px solid #334155; border-radius: 3px; font-weight: bold; padding: 0; }"
		"QPushButton:hover { background: #334155; }"));
	connect(m_expandBtn, &QPushButton::clicked, this, &FolderTrackView::toggleExpanded);
	row->addWidget(m_expandBtn);

	m_trackLabel = new TrackLabelButton(this, settings);
	m_trackLabel->setIcon(embed::getIconPixmap("project_open"));
	m_trackLabel->setMinimumWidth(60);
	row->addWidget(m_trackLabel, 1);

	m_countBadge = new QLabel(QStringLiteral("0"), settings);
	m_countBadge->setAlignment(Qt::AlignCenter);
	m_countBadge->setFixedHeight(16);
	m_countBadge->setMinimumWidth(16);
	m_countBadge->setStyleSheet(QStringLiteral(
		"QLabel { background: #0f172a; color: #94a3b8; border: 1px solid #334155; border-radius: 8px; "
		"font-size: 10px; font-weight: bold; padding: 0 4px; }"));
	row->addWidget(m_countBadge);

	m_fxBtn = new QPushButton(tr("BUS"), settings);
	m_fxBtn->setFixedSize(26, 20);
	m_fxBtn->setToolTip(tr("Open this Folder's Bus channel in the Mixer (shared FX, automation & sends)"));
	m_fxBtn->setStyleSheet(QStringLiteral(
		"QPushButton { background: #0c4a6e; color: #e0f2fe; border: 1px solid #0284c7; border-radius: 3px; font-size: 9px; font-weight: bold; padding: 0; }"
		"QPushButton:hover { background: #0369a1; }"));
	connect(m_fxBtn, &QPushButton::clicked, this, &FolderTrackView::openBusMixerChannel);
	row->addWidget(m_fxBtn);

	m_busLcd = new MixerChannelLcdSpinBox(2, settings, tr("Bus Mixer Channel"), this);
	m_busLcd->setModel(track->busChannelModel());
	row->addWidget(m_busLcd);

	m_busVolKnob = new VolumeKnob(KnobType::Small17, tr("VOL"), settings, Knob::LabelRendering::WidgetFont);
	m_busVolKnob->setFixedWidth(26);
	m_busVolKnob->setHintText(tr("Bus Volume:"), QStringLiteral("%"));
	row->addWidget(m_busVolKnob);

	connect(track, &FolderTrack::folderStateChanged, this, &FolderTrackView::refreshFolderUi);
	connect(track, &FolderTrack::busChannelChanged, this, &FolderTrackView::refreshFolderUi);
	if (auto* tc = track->trackContainer())
	{
		connect(tc, &TrackContainer::trackAdded, this, &FolderTrackView::refreshFolderUi, Qt::QueuedConnection);
	}

	refreshFolderUi();
}

void FolderTrackView::toggleExpanded()
{
	if (!m_folderTrack) { return; }
	m_folderTrack->setExpanded(!m_folderTrack->isExpanded());
}

void FolderTrackView::openBusMixerChannel()
{
	if (!m_folderTrack) { return; }
	const int ch = m_folderTrack->ensureBusChannel();
	if (auto* app = getGUI())
	{
		if (auto* mv = app->mixerView())
		{
			if (auto* mw = app->mainWindow())
			{
				if (!mv->isVisible()) { mw->toggleMixerWin(); }
			}
			mv->setCurrentMixerChannel(ch);
		}
	}
	refreshFolderUi();
}

void FolderTrackView::refreshFolderUi()
{
	if (!m_folderTrack) { return; }

	const QColor accent = m_folderTrack->accentColor();
	if (m_accentBar)
	{
		m_accentBar->setStyleSheet(QStringLiteral("background: %1;").arg(accent.name()));
	}
	if (m_expandBtn)
	{
		m_expandBtn->setText(m_folderTrack->isExpanded() ? QStringLiteral("▾") : QStringLiteral("▸"));
	}
	const auto children = m_folderTrack->childTracks();
	if (m_countBadge)
	{
		m_countBadge->setText(QString::number(children.size()));
		m_countBadge->setToolTip(tr("%1 track(s) in this folder").arg(children.size()));
	}

	// Bind Bus Volume Knob to linked Mixer Bus Channel volume model
	if (m_busVolKnob && Engine::mixer())
	{
		const int ch = m_folderTrack->busChannel();
		if (ch >= 0 && ch < Engine::mixer()->numChannels())
		{
			if (auto* mc = Engine::mixer()->mixerChannel(ch))
			{
				m_busVolKnob->setModel(&mc->m_volumeModel);
				m_busVolKnob->setEnabled(true);
			}
		}
		else
		{
			m_busVolKnob->setEnabled(false);
		}
	}

	if (auto* tcv = trackContainerView())
	{
		tcv->realignTracks();
	}
	if (auto* tcw = getTrackContentWidget())
	{
		tcw->update();
	}
}

QMenu* FolderTrackView::createMixerMenu(QString title, QString newMixerLabel)
{
	auto* mixerMenu = new QMenu(tr("Bus Mixer Channel"), this);
	mixerMenu->addAction(newMixerLabel, this, SLOT(createNewMixerChannel()));
	mixerMenu->addSeparator();
	if (Mixer* mixer = Engine::mixer())
	{
		for (int i = 0; i < mixer->numChannels(); ++i)
		{
			const QString label = title.arg(i).arg(mixer->mixerChannel(i)->m_name);
			auto* act = mixerMenu->addAction(label, this, [this, i]() { assignMixerChannel(i); });
			act->setCheckable(true);
			act->setChecked(m_folderTrack && m_folderTrack->busChannel() == i);
		}
	}
	return mixerMenu;
}

void FolderTrackView::assignMixerChannel(int channelIndex)
{
	if (!m_folderTrack) { return; }
	m_folderTrack->setBusChannel(channelIndex);
}

void FolderTrackView::createNewMixerChannel()
{
	if (!m_folderTrack || !Engine::mixer()) { return; }
	const int chIdx = (getGUI() && getGUI()->mixerView())
		? getGUI()->mixerView()->addNewChannel()
		: Engine::mixer()->createChannel();
	if (chIdx > 0 && chIdx < Engine::mixer()->numChannels())
	{
		if (auto* mc = Engine::mixer()->mixerChannel(chIdx))
		{
			mc->m_name = m_folderTrack->name();
		}
		if (getGUI() && getGUI()->mixerView())
		{
			getGUI()->mixerView()->refreshDisplay();
		}
		m_folderTrack->setBusChannel(chIdx);
	}
}

} // namespace lmms::gui
