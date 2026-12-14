/*
 * TrackContainerView.cpp - view-component for TrackContainer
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

#include "TrackContainerView.h"


#include <algorithm>

#include <QLayout>
#include <QPointer>
#include <QScrollBar>
#include <QWheelEvent>

#include "TrackContainer.h"
#include "AudioEngine.h"
#include "AutomationClip.h"
#include "AutomationTrack.h"
#include "FolderTrack.h"
#include "FolderTrackView.h"
#include "DataFile.h"
#include "MainWindow.h"
#include "FileBrowser.h"
#include "ImportFilter.h"
#include "Instrument.h"
#include "InstrumentTrack.h"
#include "PatternTrack.h"
#include "ProjectJournal.h"
#include "Song.h"
#include "StringPairDrag.h"
#include "TrackView.h"
#include "GuiApplication.h"
#include "PluginFactory.h"

namespace lmms
{

using namespace std;


InstrumentLoaderThread::InstrumentLoaderThread( QObject *parent, InstrumentTrack *it, QString name ) :
	QThread( parent ),
	m_it( it ),
	m_name( name )
{
	m_containerThread = thread();
}




void InstrumentLoaderThread::run()
{
	Instrument *i = m_it->loadInstrument(m_name, nullptr,
										 true /*always DnD*/);
	QObject *parent = i->parent();
	i->setParent( 0 );
	i->moveToThread( m_containerThread );
	i->setParent( parent );
}

namespace gui
{

TrackContainerView::TrackContainerView( TrackContainer * _tc ) :
	QWidget(),
	ModelView( nullptr, this ),
	JournallingObject(),
	SerializingObjectHook(),
	m_currentPosition( 0, 0 ),
	m_tc( _tc ),
	m_trackViews(),
	m_scrollArea( new scrollArea( this ) ),
	m_ppb( DEFAULT_PIXELS_PER_BAR ),
	m_trackHeadWidth(ConfigManager::inst()->value("ui", "compacttrackbuttons").toInt() ? COMPACT_TRACK_WIDTH : DEFAULT_TRACK_WIDTH),
	m_rubberBand( new RubberBand( m_scrollArea ) )
{
	m_tc->setHook( this );
	//keeps the direction of the widget, undepended on the locale
	setLayoutDirection( Qt::LeftToRight );

	// The main layout - by default it only contains the scroll area,
	// but SongEditor uses the layout to add a TimeLineWidget on top
	auto layout = new QVBoxLayout(this);
	layout->setContentsMargins(0, 0, 0, 0);
	layout->setSpacing( 0 );
	layout->addWidget( m_scrollArea );

	setAutoFillBackground(true);
	m_scrollArea->setAutoFillBackground(true);
	if (m_scrollArea->viewport())
	{
		m_scrollArea->viewport()->setAutoFillBackground(true);
	}

	// The widget that will contain all TrackViews
	auto scrollContent = new QWidget;
	scrollContent->setAutoFillBackground(true);
	m_scrollLayout = new QVBoxLayout( scrollContent );
	m_scrollLayout->setContentsMargins(0, 0, 0, 0);
	m_scrollLayout->setSpacing( 0 );
	m_scrollLayout->setSizeConstraint( QLayout::SetMinAndMaxSize );

	m_scrollArea->setWidget( scrollContent );
	m_scrollArea->setWidgetResizable(true);

	m_scrollArea->show();
	m_rubberBand->hide();
	m_rubberBand->setEnabled( false );

	setAcceptDrops( true );

	connect( Engine::getSong(), SIGNAL(timeSignatureChanged(int,int)),
						this, SLOT(realignTracks()));
	connect( m_tc, SIGNAL(trackAdded(lmms::Track*)),
			this, SLOT(createTrackView(lmms::Track*)),
			Qt::QueuedConnection );
}




TrackContainerView::~TrackContainerView()
{
	while( !m_trackViews.empty() )
	{
		delete m_trackViews.takeLast();
	}
}





void TrackContainerView::saveSettings( QDomDocument & _doc,
							QDomElement & _this )
{
	MainWindow::saveWidgetState( this, _this );
}




void TrackContainerView::loadSettings( const QDomElement & _this )
{
	MainWindow::restoreWidgetState( this, _this );
}




TrackView * TrackContainerView::addTrackView( TrackView * _tv )
{
	m_trackViews.push_back( _tv );
	m_scrollLayout->addWidget( _tv );
	connect(this, &TrackContainerView::positionChanged,
		_tv->getTrackContentWidget(), &TrackContentWidget::changePosition);
	if (Track* track = _tv->getTrack())
	{
		if (track->canOwnAutomationLanes())
		{
			connect(track, &Track::automationLanesChanged,
				this, &TrackContainerView::syncAutomationSubLanes, Qt::UniqueConnection);
		}
		if (auto* at = dynamic_cast<AutomationTrack*>(track))
		{
			connect(at, &AutomationTrack::ownerTrackChanged,
				this, &TrackContainerView::syncAutomationSubLanes, Qt::UniqueConnection);
		}
	}
	syncAutomationSubLanes();
	return( _tv );
}




void TrackContainerView::removeTrackView( TrackView * _tv )
{
	int index = m_trackViews.indexOf( _tv );
	if( index != -1 )
	{
		m_trackViews.removeAt( index );

		disconnect(_tv->getTrackContentWidget());
		m_scrollLayout->removeWidget( _tv );

		realignTracks();
		if( Engine::getSong() )
		{
			Engine::getSong()->setModified();
		}
	}
}




void TrackContainerView::moveTrackView( TrackView * trackView, int indexTo )
{
	// Can't move out of bounds
	if ( indexTo >= m_trackViews.size() || indexTo < 0 ) { return; }

	// Does not need to move to itself
	int indexFrom = m_trackViews.indexOf( trackView );
	if ( indexFrom == indexTo ) { return; }

	// Sub-lanes stay anchored inside their owner track's contiguous sub-lane block
	if (auto* movingAt = dynamic_cast<AutomationTrack*>(trackView->getTrack());
		movingAt && movingAt->isSubLane())
	{
		Track* owner = movingAt->ownerTrack();
		int blockStart = -1;
		int blockEnd = -1;
		for (int i = 0; i < m_trackViews.size(); ++i)
		{
			if (auto* at = dynamic_cast<AutomationTrack*>(m_trackViews[i]->getTrack());
				at && at->ownerTrack() == owner)
			{
				if (blockStart < 0) { blockStart = i; }
				blockEnd = i;
			}
		}
		if (blockStart < 0 || indexTo < blockStart || indexTo > blockEnd)
		{
			return;
		}
	}
	else
	{
		// When moving a top-level track across another track that has sub-lanes,
		// leap cleanly past that neighbor's sub-lane group so sub-lanes stay paired.
		if (indexTo > indexFrom)
		{
			while (indexTo < m_trackViews.size() - 1)
			{
				auto* at = dynamic_cast<AutomationTrack*>(m_trackViews[indexTo]->getTrack());
				if (at && at->isSubLane() && at->ownerTrack() != trackView->getTrack())
				{
					++indexTo;
				}
				else
				{
					break;
				}
			}
		}
		else if (indexTo < indexFrom)
		{
			while (indexTo > 0)
			{
				auto* at = dynamic_cast<AutomationTrack*>(m_trackViews[indexTo]->getTrack());
				if (at && at->isSubLane())
				{
					--indexTo;
				}
				else
				{
					break;
				}
			}
		}
	}

	if (indexFrom == indexTo) { return; }

	PatternTrack::swapPatternTracks( trackView->getTrack(),
			m_trackViews[indexTo]->getTrack() );

	m_tc->moveTrack(trackView->getTrack(), indexTo);

	m_scrollLayout->removeWidget( trackView );
	m_scrollLayout->insertWidget( indexTo, trackView );

	m_trackViews.move( indexFrom, indexTo );

	syncAutomationSubLanes();
}




void TrackContainerView::moveTrackViewUp( TrackView * trackView )
{
	int index = m_trackViews.indexOf( trackView );

	moveTrackView( trackView, index - 1 );
}




void TrackContainerView::moveTrackViewDown( TrackView * trackView )
{
	int index = m_trackViews.indexOf( trackView );

	moveTrackView( trackView, index + 1 );
}

void TrackContainerView::scrollToTrackView( TrackView * _tv )
{
	if (!m_trackViews.contains(_tv))
	{
		qWarning("TrackContainerView::scrollToTrackView: TrackView is not owned by this");
	}
	else
	{
		int currentScrollTop = m_scrollArea->verticalScrollBar()->value();
		int scrollAreaHeight = m_scrollArea->size().height();
		int trackViewTop = _tv->pos().y();
		int trackViewBottom = trackViewTop + _tv->size().height();

		// displayed_location = widget_location - currentScrollTop
		// want to make sure that the widget top has displayed location > 0,
		// and widget bottom < scrollAreaHeight
		// trackViewTop - scrollY > 0 && trackViewBottom - scrollY < scrollAreaHeight
		// therefore scrollY < trackViewTop && scrollY > trackViewBottom - scrollAreaHeight
		int newScroll = std::max( trackViewBottom-scrollAreaHeight, std::min(currentScrollTop, trackViewTop) );
		m_scrollArea->verticalScrollBar()->setValue(newScroll);
	}
}




void TrackContainerView::realignTracks()
{
	auto isHiddenByFolder = [this](const Track* t) -> bool {
		if (!t || t->folderId() <= 0) { return false; }
		if (const auto* ft = FolderTrack::findByFolderId(m_tc, t->folderId()))
		{
			return !ft->isExpanded();
		}
		return false;
	};

	for (const auto& trackView : m_trackViews)
	{
		Track* trk = trackView->getTrack();
		if (auto* at = dynamic_cast<AutomationTrack*>(trk);
			at && at->isSubLane())
		{
			Track* owner = at->ownerTrack();
			const bool shouldShow = owner && owner->automationLanesExpanded() && !isHiddenByFolder(owner);
			trackView->setVisible(shouldShow);
			if (shouldShow)
			{
				trackView->update();
			}
		}
		else if (isHiddenByFolder(trk))
		{
			trackView->hide();
		}
		else
		{
			trackView->show();
			trackView->update();
		}
	}

	emit tracksRealigned();
}


void TrackContainerView::syncAutomationSubLanes()
{
	if (m_syncingSubLanes) { return; }
	m_syncingSubLanes = true;

	// Build desired grouping: each non-sub-lane TrackView followed immediately by its owned AutomationTrackViews
	QList<TrackView*> desired;
	desired.reserve(m_trackViews.size());
	QList<TrackView*> placedSubLanes;

	for (TrackView* tv : m_trackViews)
	{
		if (!tv) { continue; }
		auto* at = dynamic_cast<AutomationTrack*>(tv->getTrack());
		if (at && at->isSubLane())
		{
			continue;
		}
		desired.push_back(tv);
		Track* owner = tv->getTrack();
		if (owner && owner->canOwnAutomationLanes())
		{
			for (TrackView* subTv : m_trackViews)
			{
				if (!subTv) { continue; }
				if (auto* subAt = dynamic_cast<AutomationTrack*>(subTv->getTrack());
					subAt && subAt->ownerTrack() == owner)
				{
					desired.push_back(subTv);
					placedSubLanes.push_back(subTv);
				}
			}
		}
	}

	// Preserve any sub-lane whose owner view has not yet been constructed
	for (TrackView* tv : m_trackViews)
	{
		if (tv && !desired.contains(tv) && !placedSubLanes.contains(tv))
		{
			desired.push_back(tv);
		}
	}

	if (desired != m_trackViews)
	{
		m_trackViews = desired;
		for (int i = 0; i < m_trackViews.size(); ++i)
		{
			TrackView* tv = m_trackViews[i];
			m_scrollLayout->removeWidget(tv);
			m_scrollLayout->insertWidget(i, tv);
			if (m_tc && tv->getTrack())
			{
				const auto& tracks = m_tc->tracks();
				auto it = std::find(tracks.begin(), tracks.end(), tv->getTrack());
				if (it != tracks.end())
				{
					const int curIdx = static_cast<int>(std::distance(tracks.begin(), it));
					const int clampedTarget = std::clamp(i, 0, static_cast<int>(tracks.size()) - 1);
					if (curIdx != clampedTarget)
					{
						m_tc->moveTrack(tv->getTrack(), clampedTarget);
					}
				}
			}
		}
	}

	m_syncingSubLanes = false;
	realignTracks();
}


void TrackContainerView::toggleAllAutomationLanes()
{
	if (!m_tc) { return; }

	bool anyExpanded = false;
	bool anyWithLanes = false;
	for (Track* track : m_tc->tracks())
	{
		if (track && track->canOwnAutomationLanes() && !track->ownedAutomationTracks().empty())
		{
			anyWithLanes = true;
			if (track->automationLanesExpanded())
			{
				anyExpanded = true;
			}
		}
	}
	if (!anyWithLanes) { return; }

	const bool targetExpanded = !anyExpanded;
	for (Track* track : m_tc->tracks())
	{
		if (track && track->canOwnAutomationLanes() && !track->ownedAutomationTracks().empty())
		{
			track->setAutomationLanesExpanded(targetExpanded);
		}
	}
}




TrackView * TrackContainerView::createTrackView( Track * _t )
{
	if (!_t || !m_tc || !getGUI() || !getGUI()->songEditor()) { return nullptr; }

	// Guard against stale queued trackAdded(Track*) signals if the track was deleted
	// before Qt delivered the queued event (e.g. rapid Undo -> Redo of track deletion).
	const auto& tracks = m_tc->tracks();
	if (std::find(tracks.begin(), tracks.end(), _t) == tracks.end())
	{
		return nullptr;
	}

	// Avoid duplicating track views
	for (const auto& trackView : m_trackViews)
	{
		if (trackView->getTrack() == _t) { return trackView; }
	}

	return _t->createView( this );
}




void TrackContainerView::deleteTrackView( TrackView * _tv )
{
	if (!_tv) { return; }
	Track * t = _tv->getTrack();
	QPointer<TrackContainer> safeTc(m_tc);
	QPointer<TrackContainerView> safeView(this);

	bool recordUndo = false;
	DataFile savedTrack(DataFile::Type::JournalData);
	QString trackName;
	if (t && m_tc && Engine::projectJournal() && Engine::projectJournal()->isJournalling()
		&& !Engine::projectJournal()->isApplyingHistory())
	{
		trackName = t->name();
		t->saveState(savedTrack, savedTrack.content());
		if (t->canOwnAutomationLanes())
		{
			for (AutomationTrack* subLane : t->ownedAutomationTracks())
			{
				if (subLane)
				{
					subLane->saveState(savedTrack, savedTrack.content());
				}
			}
		}
		recordUndo = !savedTrack.content().firstChildElement().isNull();
	}

	removeTrackView( _tv );
	delete _tv;

	if (auto* ae = Engine::audioEngine()) { ae->requestChangeInModel(); }
	delete t;
	if (auto* ae = Engine::audioEngine()) { ae->doneChangeInModel(); }

	if (recordUndo)
	{
		auto restoredPtr = std::make_shared<QPointer<Track>>();
		const QString label = trackName.isEmpty()
			? tr("Delete Track")
			: tr("Delete Track — %1").arg(trackName);
		Engine::projectJournal()->pushCommand(
			label,
			[safeTc, savedTrack, restoredPtr]() mutable {
				if (!safeTc) { return; }
				QDomElement el = savedTrack.content().firstChildElement();
				if (el.isNull()) { return; }
				Track* primary = nullptr;
				while (!el.isNull())
				{
					Track* recreated = Track::create(el, safeTc.data());
					if (!primary) { primary = recreated; }
					el = el.nextSiblingElement();
				}
				AutomationClip::resolveAllIDs();
				*restoredPtr = primary;
			},
			[safeTc, safeView, restoredPtr]() {
				if (!safeTc || !(*restoredPtr)) { return; }
				Track* trk = restoredPtr->data();
				*restoredPtr = nullptr;
				if (safeView)
				{
					for (TrackView* tv : safeView->trackViews())
					{
						if (tv && tv->getTrack() == trk)
						{
							safeView->removeTrackView(tv);
							delete tv;
							break;
						}
					}
				}
				if (auto* ae = Engine::audioEngine()) { ae->requestChangeInModel(); }
				delete trk;
				if (auto* ae = Engine::audioEngine()) { ae->doneChangeInModel(); }
			},
			QStringLiteral("Track"));
	}
}




const TrackView * TrackContainerView::trackViewAt( const int _y ) const
{
	const int abs_y = _y + m_scrollArea->verticalScrollBar()->value();
	int y_cnt = 0;

//	debug code
//	qDebug( "abs_y %d", abs_y );

	for (const auto& trackView : m_trackViews)
	{
		if (trackView->isHidden()) { continue; }
		const int y_cnt1 = y_cnt;
		y_cnt += trackView->height();
		if (abs_y >= y_cnt1 && abs_y < y_cnt) { return trackView; }
	}
	return( nullptr );
}




bool TrackContainerView::allowRubberband() const
{
	return( false );
}




bool TrackContainerView::knifeMode() const
{
	return false;
}




void TrackContainerView::setPixelsPerBar( int ppb )
{
	m_ppb = ppb;

	// tell all TrackContentWidgets to update their background tile pixmap
	for (const auto& trackView : m_trackViews)
	{
		trackView->getTrackContentWidget()->updateBackground();
	}
}



void TrackContainerView::setTrackHeadWidth(int width)
{
	m_trackHeadWidth = m_maxTrackHeadWidth > 0
		? std::clamp(width, MINIMUM_TRACK_WIDTH, m_maxTrackHeadWidth)
		: std::max(width, MINIMUM_TRACK_WIDTH);
	emit trackHeadWidthChanged(m_trackHeadWidth);
}

void TrackContainerView::setMaxTrackHeadWidth(int maxWidth)
{
	m_maxTrackHeadWidth = std::max(maxWidth, MINIMUM_TRACK_WIDTH);
	// Update width
	setTrackHeadWidth(m_trackHeadWidth);
}



void TrackContainerView::clearAllTracks()
{
	while( !m_trackViews.empty() )
	{
		TrackView * tv = m_trackViews.takeLast();
		Track * t = tv->getTrack();
		delete tv;
		delete t;
	}
}




void TrackContainerView::dragEnterEvent( QDragEnterEvent * _dee )
{
	StringPairDrag::processDragEnterEvent( _dee,
		QString( "presetfile,pluginpresetfile,samplefile,instrument,"
				"importedproject,soundfontfile,patchfile,vstpluginfile,projectfile,"
				"track_%1,track_%2" ).
						arg( static_cast<int>(Track::Type::Instrument) ).
						arg( static_cast<int>(Track::Type::Sample) ) );
}




void TrackContainerView::stopRubberBand()
{
	m_rubberBand->hide();
	m_rubberBand->setEnabled( false );
}




void TrackContainerView::dropEvent( QDropEvent * _de )
{
	QString type = StringPairDrag::decodeKey( _de );
	QString value = StringPairDrag::decodeValue( _de );
	if( type == "instrument" )
	{
		auto it = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, m_tc));
		if (value == "clapinstrument" || value == "vst3instrument")
		{
			// Per CLAP and VST3 specs, plugin create/init/activate/controller MUST run on the main GUI thread
			it->loadInstrument(value, nullptr, true /* DnD */);
		}
		else
		{
			auto ilt = new InstrumentLoaderThread(this, it, value);
			ilt->start();
		}
		//it->toggledInstrumentTrackButton( true );
		_de->accept();
	}
	else if( type == "samplefile" || type == "pluginpresetfile"
		|| type == "soundfontfile" || type == "vstpluginfile"
		|| type == "patchfile" )
	{
		auto it = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, m_tc));
		PluginFactory::PluginInfoAndKey piakn =
			getPluginFactory()->pluginSupportingExtension(FileItem::extension(value));
		Instrument * i = it->loadInstrument(piakn.info.name(), &piakn.key);
		i->loadFile( value );
		//it->toggledInstrumentTrackButton( true );
		_de->accept();
	}
	else if( type == "presetfile" )
	{
		DataFile dataFile( value );
		auto it = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, m_tc));
		it->loadPreset(dataFile.content().toElement());

		//it->toggledInstrumentTrackButton( true );
		_de->accept();
	}
	else if( type == "importedproject" )
	{
		ImportFilter::import( value, m_tc );
		_de->accept();
	}

	else if( type == "projectfile")
	{
		if( getGUI()->mainWindow()->mayChangeProject(true) )
		{
			Engine::getSong()->loadProject( value );
		}
		_de->accept();
	}

	else if( type.left( 6 ) == "track_" )
	{
		DataFile dataFile( value.toUtf8() );
		Track::create( dataFile.content().firstChild().toElement(), m_tc );
		_de->accept();
	}
}




RubberBand *TrackContainerView::rubberBand() const
{
	return m_rubberBand;
}




TrackContainerView::scrollArea::scrollArea( TrackContainerView * _parent ) :
	QScrollArea( _parent ),
	m_trackContainerView( _parent )
{
	setFrameStyle( QFrame::NoFrame );
	setHorizontalScrollBarPolicy( Qt::ScrollBarAlwaysOff );
}




void TrackContainerView::scrollArea::wheelEvent( QWheelEvent * _we )
{
	// always pass wheel-event to parent-widget (song-editor
	// pattern-editor etc.) because they might want to use it for zooming
	// or scrolling left/right if a modifier-key is pressed, otherwise
	// they do not accept it and we pass it up to QScrollArea
	m_trackContainerView->wheelEvent( _we );
	if( !_we->isAccepted() )
	{
		QScrollArea::wheelEvent( _we );
	}
}




unsigned int TrackContainerView::totalHeightOfTracks() const
{
	unsigned int heightSum = 0;
	for (auto & trackView : m_trackViews)
	{
		if (trackView->isHidden()) { continue; }
		heightSum += trackView->height();
	}
	return heightSum;
}

} // namespace gui


} // namespace lmms
