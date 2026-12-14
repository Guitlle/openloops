/*
 * TrackOperationsWidget.cpp - implementation of TrackOperationsWidget class
 *
 * Copyright (c) 2004-2014 Tobias Doerffel <tobydox/at/users.sourceforge.net>
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public
 * License along with this program (see COPYING); if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 *
 */

#include "TrackOperationsWidget.h"

#include <QCheckBox>
#include <QHBoxLayout>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>

#include "AutomatableButton.h"
#include "AutomationClip.h"
#include "AutomationTrackView.h"
#include "ColorChooser.h"
#include "ConfigManager.h"
#include "embed.h"
#include "Engine.h"
#include "InstrumentTrack.h"
#include "InstrumentTrackView.h"
#include "lmms_math.h"
#include "KeyboardShortcuts.h"
#include "FolderTrack.h"
#include "FolderTrackView.h"
#include "LoopStateTrackView.h"
#include "Song.h"
#include "StringPairDrag.h"
#include "Track.h"
#include "TrackContainerView.h"
#include "TrackFreezer.h"
#include "TrackGrip.h"
#include "TrackView.h"

namespace lmms::gui
{

TrackOperationsWidget::TrackOperationsWidget(TrackView* parent)
	: QWidget(parent)
	, m_trackView(parent)
{
	setToolTip(tr("Press <%1> while clicking on move-grip "
				"to begin a new drag'n'drop action." ).arg(UI_CTRL_KEY) );

	auto toMenu = new QMenu(this);
	connect( toMenu, SIGNAL(aboutToShow()), this, SLOT(updateMenu()));


	setObjectName( "automationEnabled" );

	auto layout = new QHBoxLayout(this);
	layout->setContentsMargins(0, 0, 0, 0);
	layout->setSpacing(0);
	layout->setAlignment(Qt::AlignTop);

	m_trackGrip = new TrackGrip(m_trackView, this);
	layout->addWidget(m_trackGrip);

	// This widget holds the gear icon and the mute and solo
	// buttons in a layout.
	auto operationsWidget = new QWidget(this);
	auto operationsLayout = new QHBoxLayout(operationsWidget);
	operationsLayout->setContentsMargins(2, 6, 0, 6);
	operationsLayout->setSpacing(2);

	m_trackOps = new QPushButton(operationsWidget);
	m_trackOps->setFocusPolicy( Qt::NoFocus );
	m_trackOps->setMenu( toMenu );
	m_trackOps->setToolTip(tr("Actions"));
	m_trackOps->setCursor(Qt::PointingHandCursor);

	m_muteBtn = new AutomatableButton(operationsWidget, tr("Mute"));
	m_muteBtn->setCheckable(true);
	m_muteBtn->setToolTip(tr("Mute"));
	m_muteBtn->setObjectName("btn-mute");
	m_soloBtn = new AutomatableButton(operationsWidget, tr("Solo"));
	m_soloBtn->setCheckable(true);
	m_soloBtn->setToolTip(tr("Solo"));
	m_soloBtn->setObjectName("btn-solo");

	operationsLayout->addWidget(m_trackOps);
	operationsLayout->addWidget(m_muteBtn);
	operationsLayout->addWidget(m_soloBtn);

	layout->addWidget(operationsWidget, 0, Qt::AlignTop | Qt::AlignLeading);

	connect( this, SIGNAL(trackRemovalScheduled(lmms::gui::TrackView*)),
			m_trackView->trackContainerView(),
				SLOT(deleteTrackView(lmms::gui::TrackView*)),
							Qt::QueuedConnection );

	connect( m_trackView->getTrack()->getMutedModel(), SIGNAL(dataChanged()),
			this, SLOT(update()));

	connect(m_trackView->getTrack(), SIGNAL(colorChanged()), this, SLOT(update()));
	connect(m_trackView->getTrack(), &Track::folderMembershipChanged, this, [this]() { update(); });
}


void TrackOperationsWidget::paintEvent(QPaintEvent*)
{
	QPainter p( this );

	p.fillRect(rect(), palette().brush(QPalette::Window));

	if (Track* trk = m_trackView ? m_trackView->getTrack() : nullptr; trk && trk->folderId() > 0)
	{
		if (const auto* ft = FolderTrack::findByFolderId(trk->trackContainer(), trk->folderId()))
		{
			p.fillRect(0, 0, 4, height(), ft->accentColor());
		}
	}
}


bool TrackOperationsWidget::confirmRemoval()
{
	bool needConfirm = ConfigManager::inst()->value("ui", "trackdeletionwarning", "1").toInt();
	if (!needConfirm){ return true; }
	
	QString messageRemoveTrack = tr("After removing a track, it can not "
					"be recovered. Are you sure you want to remove track \"%1\"?")
					.arg(m_trackView->getTrack()->name());
	QString messageTitleRemoveTrack = tr("Confirm removal");
	QString askAgainText = tr("Don't ask again");
	auto askAgainCheckBox = new QCheckBox(askAgainText, nullptr);
	auto onCheckedStateChanged = [](auto state){
		// Invert button state, if it's checked we *shouldn't* ask again
		ConfigManager::inst()->setValue("ui", "trackdeletionwarning", state != Qt::Unchecked ? "0" : "1");
	};

#if (QT_VERSION >= QT_VERSION_CHECK(6, 7, 0))
	connect(askAgainCheckBox, &QCheckBox::checkStateChanged, onCheckedStateChanged);
#else
	connect(askAgainCheckBox, &QCheckBox::stateChanged, onCheckedStateChanged);
#endif

	QMessageBox mb;
	mb.setText(messageRemoveTrack);
	mb.setWindowTitle(messageTitleRemoveTrack);
	mb.setIcon(QMessageBox::Warning);
	mb.addButton(QMessageBox::Cancel);
	mb.addButton(QMessageBox::Ok);
	mb.setCheckBox(askAgainCheckBox);
	mb.setDefaultButton(QMessageBox::Cancel);

	return mb.exec() == QMessageBox::Ok;
}


void TrackOperationsWidget::cloneTrack()
{
	if (m_trackView->getTrack()->type() == Track::Type::LoopState)
	{
		return;
	}

	TrackContainerView *tcView = m_trackView->trackContainerView();

	Track *newTrack = m_trackView->getTrack()->clone();
	TrackView *newTrackView = tcView->createTrackView( newTrack );

	int index = tcView->trackViews().indexOf( m_trackView );
	int i = tcView->trackViews().size();
	while ( i != index + 1 )
	{
		tcView->moveTrackView( newTrackView, i - 1 );
		i--;
	}

	if (m_soloBtn->model()->value())
	{
		// if this track was solo, make the new track the new solo
		newTrack->toggleSolo();
	}
}


void TrackOperationsWidget::clearTrack()
{
	Track * t = m_trackView->getTrack();
	t->addJournalCheckPoint();
	t->lock();
	t->deleteClips();
	t->unlock();
}


void TrackOperationsWidget::removeTrack()
{
	if (m_trackView->getTrack()->type() == Track::Type::LoopState)
	{
		return;
	}

	if (confirmRemoval())
	{
		emit trackRemovalScheduled(m_trackView);
	}
}

void TrackOperationsWidget::selectTrackColor()
{
	const auto newColor = ColorChooser{this}
		.withPalette(ColorChooser::Palette::Track)
		->getColor(m_trackView->getTrack()->color().value_or(Qt::white));

	if (!newColor.isValid()) { return; }

	const auto track = m_trackView->getTrack();
	track->addJournalCheckPoint();
	track->setColor(newColor);
	Engine::getSong()->setModified();
}

void TrackOperationsWidget::resetTrackColor()
{
	auto track = m_trackView->getTrack();
	track->addJournalCheckPoint();
	track->setColor(std::nullopt);
	Engine::getSong()->setModified();
}

void TrackOperationsWidget::randomizeTrackColor()
{
	QColor buffer = ColorChooser::getPalette(ColorChooser::Palette::Track)[fastRand(48)];
	auto track = m_trackView->getTrack();
	track->addJournalCheckPoint();
	track->setColor(buffer);
	Engine::getSong()->setModified();
}

void TrackOperationsWidget::resetClipColors()
{
	auto track = m_trackView->getTrack();
	track->addJournalCheckPoint();
	for (auto clip : track->getClips())
	{
		clip->setColor(std::nullopt);
	}
	Engine::getSong()->setModified();
}


void TrackOperationsWidget::updateMenu()
{
	QMenu * toMenu = m_trackOps->menu();
	toMenu->clear();
	const bool isLoopState = (m_trackView->getTrack()->type() == Track::Type::LoopState);
	const bool isFolder = (m_trackView->getTrack()->type() == Track::Type::Folder);
	if (isLoopState)
	{
		if (auto* lstv = dynamic_cast<LoopStateTrackView*>(m_trackView))
		{
			toMenu->addAction(embed::getIconPixmap("loop_point", 16, 16),
				tr("Edit State in Loop Deck"),
				lstv, SLOT(onTrackLabelClicked()));
		}
	}
	else if (isFolder)
	{
		if (auto* ftv = dynamic_cast<FolderTrackView*>(m_trackView); ftv && ftv->folderTrack())
		{
			FolderTrack* ft = ftv->folderTrack();
			toMenu->addAction(
				ft->isExpanded() ? tr("Collapse Folder") : tr("Expand Folder"),
				ftv, SLOT(toggleExpanded()));
			toMenu->addAction(tr("Open Bus Mixer Channel"), ftv, SLOT(openBusMixerChannel()));
			toMenu->addAction(tr("Ungroup (Keep Child Tracks)"), this, [this, ft]() {
				ft->ungroupAllChildren();
				if (auto* tcv = m_trackView->trackContainerView()) { tcv->realignTracks(); }
				removeTrack();
			});
			toMenu->addSeparator();
			toMenu->addAction(embed::getIconPixmap("cancel", 16, 16),
				tr("Remove Folder"), this, SLOT(removeTrack()));
		}
	}
	else
	{
		toMenu->addAction( embed::getIconPixmap( "edit_copy", 16, 16 ),
							tr( "Clone this track" ),
							this, SLOT(cloneTrack()));
		toMenu->addAction( embed::getIconPixmap( "cancel", 16, 16 ),
							tr( "Remove this track" ),
							this, SLOT(removeTrack()));
	}

	if( !isFolder && ! m_trackView->trackContainerView()->fixedClips() )
	{
		toMenu->addAction( tr( "Clear this track" ), this, SLOT(clearTrack()));
	}
	if (QMenu *mixerMenu = m_trackView->createMixerMenu(tr("Channel %1: %2"), tr("Assign to new Mixer Channel")))
	{
		toMenu->addMenu(mixerMenu);
	}

	// Folder / Bus Track grouping submenu for Song Editor tracks
	if (Track* track = m_trackView->getTrack();
		track && track->trackContainer() == Engine::getSong()
		&& (track->type() == Track::Type::Instrument || track->type() == Track::Type::Sample))
	{
		auto* folderMenu = toMenu->addMenu(tr("Folder / Bus"));
		folderMenu->addAction(tr("Move to New Folder Bus"), this, [this, track]() {
			Song* song = Engine::getSong();
			if (!song) { return; }
			auto* ft = dynamic_cast<FolderTrack*>(Track::create(Track::Type::Folder, song));
			if (!ft) { return; }
			ft->setName(tr("%1 Bus").arg(track->name()));
			ft->ensureBusChannel();
			ft->addChildTrack(track, true);
			if (auto* tcv = m_trackView->trackContainerView())
			{
				// Place the new FolderTrack directly above this track
				const auto& views = tcv->trackViews();
				int trackIdx = views.indexOf(m_trackView);
				TrackView* folderView = nullptr;
				for (TrackView* tv : views)
				{
					if (tv && tv->getTrack() == ft) { folderView = tv; break; }
				}
				if (folderView && trackIdx >= 0)
				{
					tcv->moveTrackView(folderView, trackIdx);
				}
				tcv->realignTracks();
			}
		});

		bool anyExisting = false;
		for (Track* t : Engine::getSong()->tracks())
		{
			auto* ft = dynamic_cast<FolderTrack*>(t);
			if (!ft) { continue; }
			if (!anyExisting)
			{
				folderMenu->addSeparator();
				anyExisting = true;
			}
			auto* act = folderMenu->addAction(
				tr("%1 (Bus Ch %2)").arg(ft->name()).arg(ft->busChannel()),
				this, [this, track, ft]() {
					ft->addChildTrack(track, true);
					if (auto* tcv = m_trackView->trackContainerView())
					{
						const auto& views = tcv->trackViews();
						int folderIdx = -1;
						for (int i = 0; i < views.size(); ++i)
						{
							if (views[i] && views[i]->getTrack() == ft) { folderIdx = i; break; }
						}
						if (folderIdx >= 0)
						{
							tcv->moveTrackView(m_trackView, std::min(folderIdx + 1, static_cast<int>(views.size()) - 1));
						}
						tcv->realignTracks();
					}
				});
			act->setCheckable(true);
			act->setChecked(track->folderId() == ft->ownFolderId());
		}

		if (track->folderId() > 0)
		{
			folderMenu->addSeparator();
			folderMenu->addAction(tr("Remove from Folder"), this, [this, track]() {
				if (auto* ft = FolderTrack::findByFolderId(track->trackContainer(), track->folderId()))
				{
					ft->removeChildTrack(track);
				}
				else
				{
					track->setFolderId(0);
				}
				if (auto* tcv = m_trackView->trackContainerView()) { tcv->realignTracks(); }
			});
		}
	}

	if (Track* track = m_trackView->getTrack(); track && track->canOwnAutomationLanes())
	{
		QMenu* autoMenu = AutomationTrackView::buildAddAutomationLaneMenu(track, toMenu);
		autoMenu->setTitle(tr("Automation Lanes"));
		autoMenu->setIcon(embed::getIconPixmap("automation", 16, 16));
		toMenu->addMenu(autoMenu);
	}

	if (auto trackView = dynamic_cast<InstrumentTrackView*>(m_trackView))
	{
		if (auto* instTrack = dynamic_cast<InstrumentTrack*>(m_trackView->getTrack());
			instTrack && instTrack->trackContainer() == Engine::getSong())
		{
			toMenu->addSeparator();
			if (TrackFreezer::isFrozen(instTrack))
			{
				toMenu->addAction(tr("Unfreeze track"), this, [this, instTrack]() {
					if (!TrackFreezer::unfreezeTrack(instTrack))
					{
						QMessageBox::warning(this, tr("Unfreeze Track"),
							tr("Could not unfreeze track \"%1\".").arg(instTrack->name()));
					}
				});
				toMenu->addAction(tr("Re-freeze track (bounce to audio)"), this, [this, instTrack]() {
					const auto res = TrackFreezer::freezeTrack(instTrack);
					if (!res.ok)
					{
						QMessageBox::warning(this, tr("Freeze Track"),
							tr("Failed to freeze track \"%1\": %2").arg(instTrack->name(), res.error));
					}
				});
			}
			else
			{
				toMenu->addAction(tr("Freeze track (bounce to audio)"), this, [this, instTrack]() {
					const auto res = TrackFreezer::freezeTrack(instTrack);
					if (!res.ok)
					{
						QMessageBox::warning(this, tr("Freeze Track"),
							tr("Failed to freeze track \"%1\": %2").arg(instTrack->name(), res.error));
					}
				});
			}
		}
		toMenu->addSeparator();
		toMenu->addMenu(trackView->midiMenu());
	}
	if( dynamic_cast<AutomationTrackView *>( m_trackView ) )
	{
		toMenu->addAction( tr( "Turn all recording on" ), this, SLOT(recordingOn()));
		toMenu->addAction( tr( "Turn all recording off" ), this, SLOT(recordingOff()));
	}

	toMenu->addSeparator();

	QMenu* colorMenu = toMenu->addMenu(tr("Track color"));
	colorMenu->setIcon(embed::getIconPixmap("colorize"));
	colorMenu->addAction(tr("Change"), this, SLOT(selectTrackColor()));
	colorMenu->addAction(tr("Reset"), this, SLOT(resetTrackColor()));
	colorMenu->addAction(tr("Pick random"), this, SLOT(randomizeTrackColor()));
	colorMenu->addSeparator();
	colorMenu->addAction(tr("Reset clip colors"), this, SLOT(resetClipColors()));
}


void TrackOperationsWidget::toggleRecording( bool on )
{
	auto atv = dynamic_cast<AutomationTrackView*>(m_trackView);
	if( atv )
	{
		for( Clip * clip : atv->getTrack()->getClips() )
		{
			auto ap = dynamic_cast<AutomationClip*>(clip);
			if( ap ) { ap->setRecording( on ); }
		}
		atv->update();
	}
}


void TrackOperationsWidget::recordingOn()
{
	toggleRecording( true );
}


void TrackOperationsWidget::recordingOff()
{
	toggleRecording( false );
}


} // namespace lmms::gui
