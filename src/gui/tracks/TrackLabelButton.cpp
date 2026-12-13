/*
 * TrackLabelButton.cpp - implementation of class trackLabelButton, a label
 *                          which is renamable by double-clicking it
 *
 * Copyright (c) 2004-2008 Tobias Doerffel <tobydox/at/users.sourceforge.net>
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


#include "TrackLabelButton.h"

#include <QMouseEvent>
#include <QPainter>
#include <QSizePolicy>

#include "ConfigManager.h"
#include "DeprecationHelper.h"
#include "embed.h"
#include "Instrument.h"
#include "InstrumentTrack.h"
#include "MidiRouter.h"
#include "RenameDialog.h"
#include "TrackFreezer.h"
#include "TrackRenameLineEdit.h"
#include "TrackView.h"
#include "Track.h"

namespace lmms::gui
{

TrackLabelButton::TrackLabelButton( TrackView * _tv, QWidget * _parent ) :
	QToolButton( _parent ),
	m_trackView( _tv ),
	m_iconName()
{
	setAcceptDrops( true );
	setFocusPolicy(Qt::NoFocus);
	setCursor(Qt::PointingHandCursor);
	setToolButtonStyle( Qt::ToolButtonTextBesideIcon );

	m_renameLineEdit = new TrackRenameLineEdit( this );
	m_renameLineEdit->hide();
	
	setFixedHeight(29);
	setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
	
	setIconSize( QSize( 24, 24 ) );
	connect(m_renameLineEdit, &TrackRenameLineEdit::editingFinished, this, &TrackLabelButton::renameFinished);
	connect( m_trackView->getTrack(), SIGNAL(dataChanged()), this, SLOT(update()));
	connect(MidiRouter::instance(), &MidiRouter::focusedTrackChanged, this, [this](InstrumentTrack*) { update(); });
	connect( m_trackView->getTrack()->getMutedModel(), SIGNAL(dataChanged()), this, SLOT(update()));
	connect( m_trackView->getTrack(), SIGNAL(nameChanged()), this, SLOT(nameChanged()));
}






void TrackLabelButton::rename()
{
	if (isInCompactMode())
	{
		QString txt = m_trackView->getTrack()->name();
		RenameDialog renameDlg( txt );
		renameDlg.exec();
		if( txt != text() )
		{
			m_trackView->getTrack()->setName( txt );
		}
	}
	else
	{
		const auto & trackName = m_trackView->getTrack()->name();
		m_renameLineEdit->setText(trackName);
		m_renameLineEdit->selectAll();
		m_renameLineEdit->setFocus();

		// Make sure that the rename line edit uses the same font as the widget
		// which is set via style sheets
		m_renameLineEdit->setFont(font());

		// Move the line edit to the correct position by taking the size of the
		// icon into account.
		const auto iconWidth = iconSize().width();
		m_renameLineEdit->move(iconWidth + 1, (height() / 2  - m_renameLineEdit->sizeHint().height() / 2) + 1);
		m_renameLineEdit->setFixedWidth(width() - (iconWidth + 6));

		m_renameLineEdit->show();
	}
}




void TrackLabelButton::renameFinished()
{
	if (!isInCompactMode())
	{
		m_renameLineEdit->clearFocus();
		m_renameLineEdit->hide();
		if( m_renameLineEdit->text() != "" )
		{
			if( m_renameLineEdit->text() != m_trackView->getTrack()->name() )
			{
				setText( elideName( m_renameLineEdit->text() ) );
				m_trackView->getTrack()->setName( m_renameLineEdit->text() );
			}
		}
	}
}




void TrackLabelButton::nameChanged()
{
	setText( elideName( m_trackView->getTrack()->name() ) );
}




void TrackLabelButton::dragEnterEvent( QDragEnterEvent * _dee )
{
	m_trackView->dragEnterEvent( _dee );
}




void TrackLabelButton::dropEvent( QDropEvent * _de )
{
	m_trackView->dropEvent( _de );
	setChecked( true );
}





void TrackLabelButton::mousePressEvent( QMouseEvent * _me )
{
	if( _me->button() == Qt::RightButton )
	{
		rename();
	}
	else
	{
		if( _me->button() == Qt::LeftButton )
		{
			if (auto* inst = dynamic_cast<InstrumentTrack*>(m_trackView->getTrack()))
			{
				MidiRouter::instance()->setFocusedTrack(inst);
			}
		}
		m_buttonRect = QRect( this->mapToGlobal( pos() ), size() );
		_me->ignore();
	}
}




void TrackLabelButton::mouseDoubleClickEvent( QMouseEvent * _me )
{
	rename();
}




void TrackLabelButton::mouseReleaseEvent( QMouseEvent *_me )
{
	const auto globalPos = globalPosition(_me);
	if (m_buttonRect.contains(globalPos, true) && m_renameLineEdit->isHidden())
	{
		QToolButton::mousePressEvent( _me );
	}
	QToolButton::mouseReleaseEvent( _me );
	_me->ignore();
}


void TrackLabelButton::paintEvent(QPaintEvent* pe)
{
	bool isFrozen = false;
	if (m_trackView->getTrack()->type() == Track::Type::Instrument)
	{
		auto it = dynamic_cast<InstrumentTrack*>(m_trackView->getTrack());
		if (it)
		{
			isFrozen = TrackFreezer::isFrozen(it);
		}
		const PixmapLoader* pl;
		auto get_logo = [](InstrumentTrack* it) -> const PixmapLoader*
		{
			return it->instrument()->key().isValid()
				? it->instrument()->key().logo()
				: it->instrument()->descriptor()->logo;
		};
		if (it && it->instrument() &&
			it->instrument()->descriptor() &&
			(pl = get_logo(it)))
		{
			if (pl->pixmapName() != m_iconName)
			{
				m_iconName = pl->pixmapName();
				setIcon(pl->pixmap());
			}
		}
	}
	QToolButton::paintEvent(pe);

	if (auto* inst = dynamic_cast<InstrumentTrack*>(m_trackView->getTrack());
		inst && MidiRouter::instance()->focusedTrack() == inst)
	{
		QPainter p(this);
		p.fillRect(0, 2, 3, height() - 4, QColor(QStringLiteral("#10B981")));
	}

	if (isFrozen && !isInCompactMode() && m_renameLineEdit->isHidden())
	{
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing, true);
		QFont badgeFont = font();
		badgeFont.setPixelSize(9);
		badgeFont.setBold(true);
		p.setFont(badgeFont);

		const QString badgeText = tr("FROZEN");
		const QFontMetrics fm(badgeFont);
		const int badgeW = fm.horizontalAdvance(badgeText) + 10;
		const int badgeH = 15;
		const QRect badgeRect(width() - badgeW - 4, (height() - badgeH) / 2, badgeW, badgeH);
		if (badgeRect.left() > iconSize().width() + 8)
		{
			p.setPen(QPen(QColor(56, 189, 248, 220), 1));
			p.setBrush(QColor(14, 48, 68, 232));
			p.drawRoundedRect(badgeRect, 3, 3);
			p.setPen(QColor(125, 211, 252));
			p.drawText(badgeRect, Qt::AlignCenter, badgeText);
		}
	}
}


void TrackLabelButton::resizeEvent(QResizeEvent *_re)
{
	setText( elideName( m_trackView->getTrack()->displayName() ) );
}




QString TrackLabelButton::elideName( const QString &name )
{
	const int spacing = 16;
	const int maxTextWidth = width() - spacing - iconSize().width();
	if( maxTextWidth < 1 )
	{
		setToolTip( m_trackView->getTrack()->displayName() );
		return QString( " " );
	}
	if (m_trackView->getTrack()->type() != Track::Type::LoopState)
	{
		setToolTip( "" );
	}
	QFontMetrics metrics( font() );
	QString elidedName = metrics.elidedText( name, Qt::ElideRight, maxTextWidth );
	return elidedName;
}

bool TrackLabelButton::isInCompactMode() const
{
	const int spacing = 16;
	const int maxTextWidth = width() - spacing - iconSize().width();
	return maxTextWidth < 1;
}

} // namespace lmms::gui
