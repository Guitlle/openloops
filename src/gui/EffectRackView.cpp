/*
 * EffectRackView.cpp - view for effectChain model
 *
 * Copyright (c) 2006-2007 Danny McRae <khjklujn@netscape.net>
 * Copyright (c) 2008-2014 Tobias Doerffel <tobydox/at/users.sourceforge.net>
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

#include "EffectRackView.h"

#include <QApplication>
#include <QAction>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QVBoxLayout>

#include <algorithm>

#include "AudioEngine.h"
#include "AutomationClip.h"
#include "DataFile.h"
#include "DeprecationHelper.h"
#include "EffectSelectDialog.h"
#include "EffectView.h"
#include "Engine.h"
#include "GroupBox.h"
#include "ProjectJournal.h"


namespace lmms::gui
{

namespace
{

DataFile snapshotEffectChain(EffectChain* chain)
{
	DataFile df(DataFile::Type::JournalData);
	if (chain)
	{
		chain->saveState(df, df.content());
	}
	return df;
}

void pushEffectChainUndo(EffectChain* chain, const QString& label, DataFile before)
{
	auto* journal = Engine::projectJournal();
	if (!chain || !journal || !journal->isJournalling() || journal->isApplyingHistory())
	{
		return;
	}
	DataFile after = snapshotEffectChain(chain);
	QPointer<EffectChain> safeChain(chain);
	journal->pushCommand(
		label,
		[safeChain, before]() mutable {
			if (!safeChain) { return; }
			if (auto* ae = Engine::audioEngine()) { ae->requestChangeInModel(); }
			safeChain->restoreState(before.content().firstChildElement());
			AutomationClip::resolveAllIDs();
			if (auto* ae = Engine::audioEngine()) { ae->doneChangeInModel(); }
		},
		[safeChain, after]() mutable {
			if (!safeChain) { return; }
			if (auto* ae = Engine::audioEngine()) { ae->requestChangeInModel(); }
			safeChain->restoreState(after.content().firstChildElement());
			AutomationClip::resolveAllIDs();
			if (auto* ae = Engine::audioEngine()) { ae->doneChangeInModel(); }
		},
		QStringLiteral("FX"));
}

} // namespace

EffectRackView::EffectRackView( EffectChain* model, QWidget* parent ) :
	QWidget( parent ),
	ModelView( nullptr, this )
{
	auto mainLayout = new QVBoxLayout(this);
	mainLayout->setContentsMargins(5, 5, 5, 5);

	m_effectsGroupBox = new GroupBox( tr( "EFFECTS CHAIN" ) );
	mainLayout->addWidget( m_effectsGroupBox );

	auto effectsLayout = new QVBoxLayout(m_effectsGroupBox);
	effectsLayout->setSpacing( 0 );
	effectsLayout->setContentsMargins( 2, m_effectsGroupBox->titleBarHeight() + 2, 2, 2 );

	m_scrollArea = new QScrollArea;
	m_scrollArea->setVerticalScrollBarPolicy( Qt::ScrollBarAlwaysOn );
	m_scrollArea->setHorizontalScrollBarPolicy( Qt::ScrollBarAlwaysOff );
	m_scrollArea->setPalette( QApplication::palette( m_scrollArea ) );
	m_scrollArea->setFrameStyle( QFrame::NoFrame );
	m_scrollArea->setWidget( new QWidget );

	effectsLayout->addWidget( m_scrollArea );

	auto addButton = new QPushButton;
	addButton->setText( tr( "Add effect" ) );
	addButton->setFocusPolicy(Qt::NoFocus);

	effectsLayout->addWidget( addButton );

	connect( addButton, SIGNAL(clicked()), this, SLOT(addEffect()));


	m_lastY = 0;

	setModel( model );
}



EffectRackView::~EffectRackView()
{
	clearViews();
}





void EffectRackView::clearViews()
{
	while( m_effectViews.size() )
	{
		EffectView * e = m_effectViews[m_effectViews.size() - 1];
		m_effectViews.pop_back();
		delete e;
	}
}




void EffectRackView::moveUp( EffectView* view )
{
	if (!view || m_effectViews.isEmpty() || view == m_effectViews.first())
	{
		return;
	}
	int i = 0;
	for (QVector<EffectView *>::Iterator it = m_effectViews.begin();
				it != m_effectViews.end(); it++, i++)
	{
		if (*it == view)
		{
			break;
		}
	}
	if (i <= 0 || i >= m_effectViews.size())
	{
		return;
	}

	DataFile before = snapshotEffectChain(fxChain());
	const QString fxName = view->effect() ? view->effect()->displayName() : tr("Effect");
	if (auto* ae = Engine::audioEngine()) { ae->requestChangeInModel(); }
	fxChain()->moveUp( view->effect() );
	if (auto* ae = Engine::audioEngine()) { ae->doneChangeInModel(); }

	EffectView * temp = m_effectViews[ i - 1 ];

	m_effectViews[i - 1] = view;
	m_effectViews[i] = temp;

	update();
	pushEffectChainUndo(fxChain(), tr("Reorder FX: %1").arg(fxName), std::move(before));
}




void EffectRackView::moveDown( EffectView* view )
{
	if (!view || m_effectViews.isEmpty() || view == m_effectViews.last())
	{
		return;
	}
	auto it = std::ranges::find(m_effectViews, view);
	if (it != m_effectViews.end() && std::next(it) != m_effectViews.end())
	{
		// moving next effect up is the same
		moveUp(*std::next(it));
	}
}




void EffectRackView::deletePlugin( EffectView* view )
{
	if (!view) { return; }
	auto it = std::ranges::find(m_effectViews, view);
	if (it == m_effectViews.end()) { return; }

	Effect * e = view->effect();
	DataFile before = snapshotEffectChain(fxChain());
	const QString fxName = e ? e->displayName() : tr("Effect");
	auto* journal = Engine::projectJournal();
	const bool wasJournalling = journal && journal->isJournalling();
	if (journal) { journal->setJournalling(false); }

	m_effectViews.erase(it);
	delete view;
	fxChain()->removeEffect( e );
	if (e) { e->deleteLater(); }
	update();

	if (journal) { journal->setJournalling(wasJournalling); }
	pushEffectChainUndo(fxChain(), tr("Remove FX: %1").arg(fxName), std::move(before));
}




void EffectRackView::update()
{
	QWidget * w = m_scrollArea->widget();
	QVector<bool> view_map( qMax<int>( fxChain()->m_effects.size(),
						m_effectViews.size() ), false );

	for (const auto& effect : fxChain()->m_effects)
	{
		int i = 0;
		for (const auto& effectView : m_effectViews)
		{
			if (effectView->model() == effect)
			{
				view_map[i] = true;
				break;
			}
			++i;
		}
		if( i >= m_effectViews.size() )
		{
			auto view = new EffectView(effect, w);
			connect(view, &EffectView::movedUp, this, &EffectRackView::moveUp);
			connect(view, &EffectView::movedDown, this, &EffectRackView::moveDown);
			connect(view, &EffectView::deletedPlugin, this, &EffectRackView::deletePlugin, Qt::QueuedConnection);

			QAction* moveUpAction = new QAction(view);
			moveUpAction->setShortcut(keySequence(Qt::Key_Up, Qt::AltModifier));
			moveUpAction->setShortcutContext(Qt::WidgetShortcut);
			connect(moveUpAction, &QAction::triggered, view, &EffectView::moveUp);
			view->addAction(moveUpAction);

			QAction* moveDownAction = new QAction(view);
			moveDownAction->setShortcut(keySequence(Qt::Key_Down, Qt::AltModifier));
			moveDownAction->setShortcutContext(Qt::WidgetShortcut);
			connect(moveDownAction, &QAction::triggered, view, &EffectView::moveDown);
			view->addAction(moveDownAction);

			view->show();
			m_effectViews.append( view );
			if( i < view_map.size() )
			{
				view_map[i] = true;
			}
			else
			{
				view_map.append( true );
			}

		}
	}

	int i = 0, nView = 0;

	const int EffectViewMargin = 3;
	m_lastY = EffectViewMargin;

	for( QVector<EffectView *>::Iterator it = m_effectViews.begin(); 
					it != m_effectViews.end(); i++ )
	{
		if( i < view_map.size() && view_map[i] == false )
		{
			delete m_effectViews[nView];
			it = m_effectViews.erase( it );
		}
		else
		{
			( *it )->move( EffectViewMargin, m_lastY );
			m_lastY += ( *it )->height();
			++nView;
			++it;
		}
	}

	w->setFixedSize(EffectView::DEFAULT_WIDTH + 2 * EffectViewMargin, m_lastY);

	QWidget::update();
}




void EffectRackView::addEffect()
{
	EffectSelectDialog esd( this );
	esd.exec();

	if( esd.result() == QDialog::Rejected )
	{
		return;
	}

	DataFile before = snapshotEffectChain(fxChain());
	auto* journal = Engine::projectJournal();
	const bool wasJournalling = journal && journal->isJournalling();
	if (journal) { journal->setJournalling(false); }

	Effect * fx = esd.instantiateSelectedPlugin( fxChain() );
	if (!fx)
	{
		if (journal) { journal->setJournalling(wasJournalling); }
		return;
	}
	const QString fxName = fx->displayName();

	fxChain()->appendEffect( fx );
	update();

	if (journal) { journal->setJournalling(wasJournalling); }
	pushEffectChainUndo(fxChain(), tr("Add FX: %1").arg(fxName), std::move(before));

	// Find the effectView, and show the controls
	for (const auto& effectView : m_effectViews)
	{
		if (effectView->effect() == fx)
		{
			effectView->editControls();
			break;
		}
	}


}




void EffectRackView::modelChanged()
{
	//clearViews();
	m_effectsGroupBox->setModel( &fxChain()->m_enabledModel );
	connect( fxChain(), SIGNAL(aboutToClear()), this, SLOT(clearViews()));
	update();
}




QSize EffectRackView::sizeHint() const
{
	// Use the formula from InstrumentTrackWindow.cpp
	return QSize{EffectRackView::DEFAULT_WIDTH, 254 /* INSTRUMENT_HEIGHT */ - 4 - 1};
}




} // namespace lmms::gui
