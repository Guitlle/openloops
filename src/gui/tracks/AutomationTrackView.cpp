/*
 * AutomationTrackView.cpp
 *
 * Copyright (c) 2008-2014 Tobias Doerffel <tobydox/at/users.sourceforge.net>
 * Copyright (c) 2006-2008 Javier Serrano Polo <jasp00/at/users.sourceforge.net>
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
 
#include "AutomationTrackView.h"

#include <QApplication>
#include <QLabel>
#include <QLayout>
#include <QMenu>
#include <QPainter>
#include <QToolButton>
#include <unordered_set>

#include "AudioBusHandle.h"
#include "AutomatableModel.h"
#include "AutomationClip.h"
#include "AutomationTrack.h"
#include "DeprecationHelper.h"
#include "Effect.h"
#include "EffectChain.h"
#include "EffectControls.h"
#include "embed.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "Instrument.h"
#include "InstrumentSoundShaping.h"
#include "InstrumentTrack.h"
#include "MainWindow.h"
#include "PatternEditor.h"
#include "PatternStore.h"
#include "ProjectJournal.h"
#include "SampleTrack.h"
#include "Song.h"
#include "SongEditor.h"
#include "StringPairDrag.h"
#include "StudioDockWorkspace.h"
#include "TextFloat.h"
#include "TrackContainerView.h"
#include "TrackLabelButton.h"

namespace lmms::gui
{

namespace
{

QString subLaneActionBtnStyle()
{
	return QStringLiteral(
		"QToolButton { background: #1e2633; color: #94a3b8; border: 1px solid #334155; "
		"border-radius: 3px; font-weight: 700; font-size: 11px; padding: 0px; }"
		"QToolButton:hover { background: #0284c7; color: #f8fafc; border-color: #38bdf8; }");
}

QString subLaneRemoveBtnStyle()
{
	return QStringLiteral(
		"QToolButton { background: #1e2633; color: #94a3b8; border: 1px solid #334155; "
		"border-radius: 3px; font-weight: 700; font-size: 11px; padding: 0px; }"
		"QToolButton:hover { background: #dc2626; color: #ffffff; border-color: #f87171; }");
}

QString compactParamLabel(const AutomatableModel* model, const Track* owner)
{
	if (!model) { return {}; }
	QString label = model->displayName();
	if (label.isEmpty())
	{
		label = model->fullDisplayName();
	}
	if (owner && !owner->name().isEmpty())
	{
		const QString prefix = owner->name() + QStringLiteral(">");
		if (label.startsWith(prefix))
		{
			label = label.mid(prefix.size()).trimmed();
		}
	}
	return label.isEmpty() ? QObject::tr("Parameter") : label;
}

} // namespace


AutomationTrackView::AutomationTrackView( AutomationTrack * _at, TrackContainerView* tcv ) :
	TrackView( _at, tcv )
{
	setFixedHeight( 32 );

	m_indentBadge = new QLabel(QStringLiteral("↳"), getTrackSettingsWidget());
	m_indentBadge->setFixedWidth(12);
	m_indentBadge->setAlignment(Qt::AlignCenter);
	m_indentBadge->setStyleSheet(QStringLiteral(
		"QLabel { color: #38bdf8; font-weight: 700; font-size: 12px; background: transparent; border: none; }"));
	m_indentBadge->hide();

	m_tlb = new TrackLabelButton(this, getTrackSettingsWidget());
	m_tlb->setIcon(embed::getIconPixmap("automation_track"));
	m_tlb->show();

	m_addLaneBtn = new QToolButton(getTrackSettingsWidget());
	m_addLaneBtn->setText(QStringLiteral("+"));
	m_addLaneBtn->setFixedSize(18, 18);
	m_addLaneBtn->setToolTip(tr("Add another automation lane to this track"));
	m_addLaneBtn->setStyleSheet(subLaneActionBtnStyle());
	m_addLaneBtn->hide();
	connect(m_addLaneBtn, &QToolButton::clicked, this, [this]() {
		auto* at = dynamic_cast<AutomationTrack*>(getTrack());
		if (!at || !at->ownerTrack()) { return; }
		QMenu* menu = buildAddAutomationLaneMenu(at->ownerTrack(), m_addLaneBtn);
		menu->exec(m_addLaneBtn->mapToGlobal(QPoint(0, m_addLaneBtn->height())));
		menu->deleteLater();
	});

	m_removeLaneBtn = new QToolButton(getTrackSettingsWidget());
	m_removeLaneBtn->setText(QStringLiteral("×"));
	m_removeLaneBtn->setFixedSize(18, 18);
	m_removeLaneBtn->setToolTip(tr("Remove this automation lane"));
	m_removeLaneBtn->setStyleSheet(subLaneRemoveBtnStyle());
	m_removeLaneBtn->hide();
	connect(m_removeLaneBtn, &QToolButton::clicked, this, [this]() {
		if (auto* tcvPtr = trackContainerView())
		{
			QMetaObject::invokeMethod(tcvPtr, [tcvPtr, safeThis = QPointer<TrackView>(this)]() {
				if (safeThis) { tcvPtr->deleteTrackView(safeThis.data()); }
			}, Qt::QueuedConnection);
		}
	});

	auto masterLayout = new QVBoxLayout(getTrackSettingsWidget());
	masterLayout->setContentsMargins(0, 1, 0, 0);
	auto layout = new QHBoxLayout();
	layout->setContentsMargins(0, 0, 0, 0);
	layout->setSpacing(3);
	layout->addWidget(m_indentBadge);
	layout->addWidget(m_tlb, 1);
	layout->addWidget(m_addLaneBtn);
	layout->addWidget(m_removeLaneBtn);
	layout->addSpacing(4);
	masterLayout->addLayout(layout);
	masterLayout->addSpacerItem(new QSpacerItem(0, 0, QSizePolicy::Minimum, QSizePolicy::Expanding));

	connect(_at, &AutomationTrack::ownerTrackChanged, this, &AutomationTrackView::updateSubLaneAppearance);
	connect(_at, &AutomationTrack::targetModelChanged, this, &AutomationTrackView::updateSubLaneAppearance);

	setModel(_at);
	updateSubLaneAppearance();
}


void AutomationTrackView::updateSubLaneAppearance()
{
	auto* at = dynamic_cast<AutomationTrack*>(getTrack());
	const bool subLane = at && at->isSubLane();

	m_indentBadge->setVisible(subLane);
	m_addLaneBtn->setVisible(subLane);
	m_removeLaneBtn->setVisible(subLane);

	QWidget* settingsW = getTrackSettingsWidget();
	if (settingsW->objectName().isEmpty())
	{
		settingsW->setObjectName(QStringLiteral("autoSubLaneSettings"));
	}

	if (subLane)
	{
		// Give sub-lanes comfortable room for inline node & curve editing unless user customized height
		if (at->getHeight() <= DEFAULT_TRACK_HEIGHT)
		{
			setFixedHeight(SubLaneDefaultHeight);
		}
		QPalette pal = palette();
		pal.setColor(backgroundRole(), QColor(23, 28, 36));
		setPalette(pal);
		settingsW->setStyleSheet(QStringLiteral(
			"QWidget#autoSubLaneSettings { background-color: #171c24; border-left: 3px solid #38bdf8; }"));
		if (auto* target = at->targetModel())
		{
			m_tlb->setToolTip(tr("Automation lane: %1\nDrag nodes or curve handles inline; Alt+Double-Click to insert a point")
				.arg(target->fullDisplayName()));
		}
	}
	else
	{
		setFixedHeight(at ? at->getHeight() : DEFAULT_TRACK_HEIGHT);
		QPalette pal = palette();
		pal.setColor(backgroundRole(), QColor(32, 36, 40));
		setPalette(pal);
		settingsW->setStyleSheet(QString());
	}

	update();
}


void AutomationTrackView::paintEvent(QPaintEvent* pe)
{
	TrackView::paintEvent(pe);
	auto* at = dynamic_cast<AutomationTrack*>(getTrack());
	if (at && at->isSubLane())
	{
		QPainter p(this);
		p.setPen(QColor(0x24, 0x30, 0x42));
		p.drawLine(0, height() - 1, width(), height() - 1);
	}
}


void AutomationTrackView::dragEnterEvent( QDragEnterEvent * _dee )
{
	StringPairDrag::processDragEnterEvent( _dee, "automatable_model" );
}




void AutomationTrackView::dropEvent( QDropEvent * _de )
{
	QString type = StringPairDrag::decodeKey( _de );
	QString val = StringPairDrag::decodeValue( _de );
	if( type == "automatable_model" )
	{
		auto mod = dynamic_cast<AutomatableModel*>(Engine::projectJournal()->journallingObject(val.toInt()));
		if( mod != nullptr )
		{
			const int deX = position(_de).x();
			TimePos pos = TimePos(trackContainerView()->currentPosition()
				+ (deX - getTrackContentWidget()->x()) * TimePos::ticksPerBar()
				/ static_cast<int>(trackContainerView()->pixelsPerBar())).toAbsoluteBar();

			if( pos.getTicks() < 0 )
			{
				pos.setTicks( 0 );
			}

			Clip * clip = getTrack()->createClip( pos );
			auto autoClip = dynamic_cast<AutomationClip*>(clip);
			autoClip->addObject( mod );
		}
	}

	update();
}


void AutomationTrackView::revealAutomationLane(AutomationTrack* lane)
{
	if (!lane) { return; }

	if (Track* owner = lane->ownerTrack())
	{
		owner->setAutomationLanesExpanded(true);
	}

	auto* guiApp = getGUI();
	if (!guiApp) { return; }

	const bool inPatternStore = (lane->trackContainer() == Engine::patternStore());
	TrackContainerView* tcv = nullptr;

	if (inPatternStore)
	{
		if (auto* mw = guiApp->mainWindow())
		{
			if (mw->isDockedWorkspace() && mw->dockWorkspace())
			{
				mw->dockWorkspace()->showPanel(StudioDockWorkspace::PanelId::PatternEditor);
			}
			else
			{
				mw->togglePatternEditorWin(true);
			}
		}
		if (auto* peWin = guiApp->patternEditor(); peWin && peWin->m_editor)
		{
			tcv = peWin->m_editor;
			peWin->m_editor->updateMaxSteps();
		}
	}
	else
	{
		if (auto* mw = guiApp->mainWindow())
		{
			if (mw->isDockedWorkspace() && mw->dockWorkspace())
			{
				mw->dockWorkspace()->showPanel(StudioDockWorkspace::PanelId::SongEditor);
			}
			else
			{
				mw->toggleSongEditorWin(true);
			}
		}
		if (auto* seWin = guiApp->songEditor(); seWin && seWin->m_editor)
		{
			tcv = seWin->m_editor;
		}
	}

	if (tcv)
	{
		// Ensure view exists synchronously if trackAdded queued connection hasn't fired yet
		TrackView* tv = tcv->createTrackView(lane);
		tcv->syncAutomationSubLanes();
		if (tv && tv->isVisible())
		{
			tcv->scrollToTrackView(tv);
		}
	}
}


AutomationTrack* AutomationTrackView::automateLastTouched(Track* preferredOwner, QWidget* feedbackParent)
{
	Q_UNUSED(feedbackParent);
	AutomatableModel* lastModel = AutomatableModel::lastTouchedModel();
	if (!lastModel)
	{
		TextFloat::displayMessage(
			tr("No Parameter Touched Yet"),
			tr("Turn or click any synth, FX, CLAP, or mixer knob first, then click Automate Last Touched."),
			embed::getIconPixmap("automation"), 2800);
		return nullptr;
	}

	Track* detectedOwner = AutomationClip::findOwnerTrackForModel(lastModel);
	Track* owner = detectedOwner ? detectedOwner : preferredOwner;
	AutomationTrack* lane = AutomationClip::ensureAutomationLaneForModel(lastModel, owner, true);
	if (lane)
	{
		revealAutomationLane(lane);
		const QString where = (lane->trackContainer() == Engine::patternStore())
			? tr("Pattern Editor")
			: tr("Song Editor");
		TextFloat::displayMessage(
			tr("Automation Lane Ready"),
			tr("Showing \"%1\" in %2 (drag nodes or curve handles inline)").arg(lane->name(), where),
			embed::getIconPixmap("automation"), 2400);
	}
	return lane;
}


QMenu* AutomationTrackView::buildAddAutomationLaneMenu(Track* track, QWidget* parent)
{
	auto* menu = new QMenu(parent);
	if (!track) { return menu; }

	auto addParamAction = [](QMenu* targetMenu, const QString& label, AutomatableModel* model, Track* explicitOwner) {
		if (!model) { return; }
		const bool alreadyHasLane = (AutomationClip::findAutomationLaneForModel(model, explicitOwner) != nullptr);
		QAction* act = targetMenu->addAction(
			embed::getIconPixmap("automation", 14, 14),
			alreadyHasLane ? tr("%1 (Show)").arg(label) : label);
		QObject::connect(act, &QAction::triggered, targetMenu, [model = QPointer<AutomatableModel>(model), owner = QPointer<Track>(explicitOwner)]() {
			if (!model) { return; }
			if (auto* lane = AutomationClip::ensureAutomationLaneForModel(model.data(), owner.data(), true))
			{
				revealAutomationLane(lane);
			}
		});
	};

	// 1. Last Touched Parameter quick action at the very top
	if (AutomatableModel* lastModel = AutomatableModel::lastTouchedModel())
	{
		Track* lastOwner = AutomationClip::findOwnerTrackForModel(lastModel);
		const bool belongsHere = (lastOwner == track);
		const QString name = belongsHere
			? compactParamLabel(lastModel, track)
			: (!lastModel->fullDisplayName().isEmpty() ? lastModel->fullDisplayName() : lastModel->displayName());
		addParamAction(
			menu,
			tr("Last Touched: %1").arg(name),
			lastModel,
			belongsHere ? track : lastOwner);
		menu->addSeparator();
	}

	// 2. Track Core Controls
	if (auto* it = dynamic_cast<InstrumentTrack*>(track))
	{
		addParamAction(menu, tr("Volume"), it->volumeModel(), track);
		addParamAction(menu, tr("Panning"), it->panningModel(), track);
		addParamAction(menu, tr("Pitch"), it->pitchModel(), track);
		if (auto* ss = it->soundShaping())
		{
			addParamAction(menu, tr("Filter Cutoff"), &ss->getFilterCutModel(), track);
			addParamAction(menu, tr("Filter Resonance"), &ss->getFilterResModel(), track);
		}
		addParamAction(menu, tr("Mute"), it->getMutedModel(), track);

		// 3. Instrument / Plugin Parameters
		if (Instrument* inst = it->instrument())
		{
			const auto rawModels = inst->findChildren<AutomatableModel*>();
			std::vector<AutomatableModel*> validModels;
			std::unordered_set<const AutomatableModel*> seen;
			for (AutomatableModel* m : rawModels)
			{
				if (!m || m->isDefaultConstructed() || m->displayName().isEmpty() || !seen.insert(m).second)
				{
					continue;
				}
				validModels.push_back(m);
			}
			if (!validModels.empty())
			{
				menu->addSeparator();
				QMenu* instMenu = menu->addMenu(
					embed::getIconPixmap("instrument_track", 14, 14),
					tr("Instrument: %1 (%2)").arg(inst->displayName()).arg(validModels.size()));
				constexpr std::size_t kMaxMenuParams = 48;
				const std::size_t count = std::min(validModels.size(), kMaxMenuParams);
				for (std::size_t i = 0; i < count; ++i)
				{
					addParamAction(instMenu, compactParamLabel(validModels[i], track), validModels[i], track);
				}
				if (validModels.size() > kMaxMenuParams)
				{
					instMenu->addSeparator();
					QAction* hint = instMenu->addAction(
						tr("Tip: Tweak any knob in the plugin UI, then use \"Last Touched\""));
					hint->setEnabled(false);
				}
			}
		}

		// 4. Track FX Chain Parameters
		if (auto* fxChain = it->audioBusHandle() ? it->audioBusHandle()->effects() : nullptr;
			fxChain && !fxChain->effects().empty())
		{
			QMenu* fxRoot = menu->addMenu(embed::getIconPixmap("effects", 14, 14), tr("Track FX"));
			for (Effect* fx : fxChain->effects())
			{
				if (!fx) { continue; }
				QMenu* fxMenu = fxRoot->addMenu(fx->displayName());
				addParamAction(fxMenu, tr("Wet / Dry"), fx->wetDryModel(), track);
				addParamAction(fxMenu, tr("Decay"), fx->autoQuitModel(), track);
				if (EffectControls* ctrl = fx->controls())
				{
					const auto fxModels = ctrl->findChildren<AutomatableModel*>();
					std::unordered_set<const AutomatableModel*> seen;
					std::size_t added = 0;
					for (AutomatableModel* m : fxModels)
					{
						if (!m || m->isDefaultConstructed() || m->displayName().isEmpty() || !seen.insert(m).second)
						{
							continue;
						}
						if (added == 0) { fxMenu->addSeparator(); }
						addParamAction(fxMenu, m->displayName(), m, track);
						if (++added >= 40) { break; }
					}
				}
			}
		}
	}
	else if (auto* st = dynamic_cast<SampleTrack*>(track))
	{
		addParamAction(menu, tr("Volume"), st->volumeModel(), track);
		addParamAction(menu, tr("Panning"), st->panningModel(), track);
		addParamAction(menu, tr("Mute"), st->getMutedModel(), track);

		if (auto* fxChain = st->audioBusHandle() ? st->audioBusHandle()->effects() : nullptr;
			fxChain && !fxChain->effects().empty())
		{
			menu->addSeparator();
			QMenu* fxRoot = menu->addMenu(embed::getIconPixmap("effects", 14, 14), tr("Track FX"));
			for (Effect* fx : fxChain->effects())
			{
				if (!fx) { continue; }
				QMenu* fxMenu = fxRoot->addMenu(fx->displayName());
				addParamAction(fxMenu, tr("Wet / Dry"), fx->wetDryModel(), track);
				addParamAction(fxMenu, tr("Decay"), fx->autoQuitModel(), track);
				if (EffectControls* ctrl = fx->controls())
				{
					const auto fxModels = ctrl->findChildren<AutomatableModel*>();
					std::unordered_set<const AutomatableModel*> seen;
					std::size_t added = 0;
					for (AutomatableModel* m : fxModels)
					{
						if (!m || m->isDefaultConstructed() || m->displayName().isEmpty() || !seen.insert(m).second)
						{
							continue;
						}
						if (added == 0) { fxMenu->addSeparator(); }
						addParamAction(fxMenu, m->displayName(), m, track);
						if (++added >= 40) { break; }
					}
				}
			}
		}
	}

	// 5. Collapse / Expand existing lanes
	const auto owned = track->ownedAutomationTracks();
	if (!owned.empty())
	{
		menu->addSeparator();
		const QString toggleTxt = track->automationLanesExpanded()
			? tr("Collapse %1 Automation Lane(s)").arg(owned.size())
			: tr("Expand %1 Automation Lane(s)").arg(owned.size());
		QAction* toggleAct = menu->addAction(toggleTxt);
		QObject::connect(toggleAct, &QAction::triggered, menu, [t = QPointer<Track>(track)]() {
			if (t) { t->setAutomationLanesExpanded(!t->automationLanesExpanded()); }
		});
	}

	return menu;
}


} // namespace lmms::gui
