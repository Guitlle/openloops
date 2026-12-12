/*
 * SampleTrackView.cpp
 *
 * Copyright (c) 2005-2014 Tobias Doerffel <tobydox/at/users.sourceforge.net>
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

#include "SampleTrackView.h"

#include <QApplication>
#include <QHBoxLayout>
#include <QMenu>
#include <QSpacerItem>
#include <QToolButton>
#include <QVBoxLayout>

#include "AutomationTrackView.h"
#include "ClipView.h"
#include "ConfigManager.h"
#include "DeprecationHelper.h"
#include "MainWindow.h"
#include "embed.h"
#include "Engine.h"
#include "FadeButton.h"
#include "Mixer.h"
#include "MixerChannelLcdSpinBox.h"
#include "MixerView.h"
#include "GuiApplication.h"
#include "Knob.h"
#include "SampleClip.h"
#include "SampleTrackWindow.h"
#include "SongEditor.h"
#include "StringPairDrag.h"
#include "TrackContainerView.h"
#include "TrackLabelButton.h"


namespace lmms::gui
{


SampleTrackView::SampleTrackView( SampleTrack * _t, TrackContainerView* tcv ) :
	TrackView( _t, tcv )
{
	setFixedHeight( 32 );

	m_tlb = new TrackLabelButton(this, getTrackSettingsWidget());
	m_tlb->setCheckable(true);
	connect(m_tlb, SIGNAL(clicked(bool)),
			this, SLOT(showEffects()));
	m_tlb->setIcon(embed::getIconPixmap("sample_track"));
	m_tlb->show();

	m_mixerChannelNumber = new MixerChannelLcdSpinBox(2, getTrackSettingsWidget(), tr("Mixer channel"), this);
	m_mixerChannelNumber->setVisible(trackContainerView()->trackHeadWidth() >= COMPACT_TRACK_WIDTH);
	connect(trackContainerView(), &TrackContainerView::trackHeadWidthChanged, this, [this](int width) {
		m_mixerChannelNumber->setVisible(trackContainerView()->trackHeadWidth() >= COMPACT_TRACK_WIDTH);
	});

	m_volumeKnob = new VolumeKnob(KnobType::Small17, tr("VOL"), getTrackSettingsWidget(), Knob::LabelRendering::LegacyFixedFontSize, tr("Track volume"));
	m_volumeKnob->setModel( &_t->m_volumeModel );
	m_volumeKnob->setHintText(tr("Volume:"), "%");
	m_volumeKnob->show();

	m_panningKnob = new Knob(KnobType::Small17, tr("PAN"), getTrackSettingsWidget(), Knob::LabelRendering::LegacyFixedFontSize, tr("Panning"));
	m_panningKnob->setModel( &_t->m_panningModel );
	m_panningKnob->setHintText( tr( "Panning:" ), "%" );
	m_panningKnob->show();

	m_activityIndicator = new FadeButton(getTrackSettingsWidget());
	m_activityIndicator->setFixedSize(8, 28);
	m_activityIndicator->show();

	m_armButton = new QToolButton(getTrackSettingsWidget());
	m_armButton->setText(tr("R"));
	m_armButton->setCheckable(true);
	m_armButton->setChecked(_t->isRecordArmed());
	m_armButton->setFixedSize(18, 18);
	m_armButton->setToolTip(tr("Arm this audio track for live recording"));
	m_armButton->setStyleSheet(QStringLiteral(
		"QToolButton { background: #2a2e35; color: #9ea6b2; border: 1px solid #404752; border-radius: 3px; font-weight: bold; font-size: 10px; padding: 0px; }"
		"QToolButton:hover { border-color: #d9534f; color: #ffffff; }"
		"QToolButton:checked { background: #d63031; color: #ffffff; border-color: #ff6b6b; }"));
	connect(m_armButton, &QToolButton::toggled, this, [this](bool checked) {
		if (auto* st = model()) { st->setRecordArmed(checked); }
	});
	connect(_t, &SampleTrack::recordArmedChanged, m_armButton, [this](bool armed) {
		if (m_armButton->isChecked() != armed)
		{
			QSignalBlocker b(m_armButton);
			m_armButton->setChecked(armed);
		}
	});
	m_armButton->show();

	m_monitorButton = new QToolButton(getTrackSettingsWidget());
	m_monitorButton->setText(tr("M"));
	m_monitorButton->setCheckable(true);
	m_monitorButton->setChecked(_t->isMonitorInput());
	m_monitorButton->setFixedSize(18, 18);
	m_monitorButton->setToolTip(tr("Live input monitoring (hear input through track & mixer FX when armed)"));
	m_monitorButton->setStyleSheet(QStringLiteral(
		"QToolButton { background: #2a2e35; color: #9ea6b2; border: 1px solid #404752; border-radius: 3px; font-weight: bold; font-size: 10px; padding: 0px; }"
		"QToolButton:hover { border-color: #f39c12; color: #ffffff; }"
		"QToolButton:checked { background: #e67e22; color: #ffffff; border-color: #f8c471; }"));
	connect(m_monitorButton, &QToolButton::toggled, this, [this](bool checked) {
		if (auto* st = model()) { st->setMonitorInput(checked); }
	});
	connect(_t, &SampleTrack::monitorInputChanged, m_monitorButton, [this](bool monitor) {
		if (m_monitorButton->isChecked() != monitor)
		{
			QSignalBlocker b(m_monitorButton);
			m_monitorButton->setChecked(monitor);
		}
	});
	m_monitorButton->show();

	m_takeLanesButton = new QToolButton(getTrackSettingsWidget());
	m_takeLanesButton->setText(tr("T"));
	m_takeLanesButton->setCheckable(true);
	m_takeLanesButton->setChecked(_t->takeLanesExpanded());
	m_takeLanesButton->setFixedSize(18, 18);
	m_takeLanesButton->setToolTip(tr("Expand/collapse Take Lanes for swipe comping (Shift+Drag on takes)"));
	m_takeLanesButton->setStyleSheet(QStringLiteral(
		"QToolButton { background: #2a2e35; color: #9ea6b2; border: 1px solid #404752; border-radius: 3px; font-weight: bold; font-size: 10px; padding: 0px; }"
		"QToolButton:hover { border-color: #38bdf8; color: #ffffff; }"
		"QToolButton:checked { background: #0284c7; color: #ffffff; border-color: #38bdf8; }"));
	connect(m_takeLanesButton, &QToolButton::toggled, this, [this](bool checked) {
		if (auto* st = model()) { st->setTakeLanesExpanded(checked); }
	});
	connect(_t, &SampleTrack::takeLanesChanged, this, &SampleTrackView::updateTakeLanesLayout);
	m_takeLanesButton->show();

	m_autoLanesButton = new QToolButton(getTrackSettingsWidget());
	m_autoLanesButton->setText(tr("A"));
	m_autoLanesButton->setCheckable(true);
	m_autoLanesButton->setChecked(_t->automationLanesExpanded());
	m_autoLanesButton->setFixedHeight(18);
	m_autoLanesButton->setMinimumWidth(18);
	m_autoLanesButton->setContextMenuPolicy(Qt::CustomContextMenu);
	m_autoLanesButton->setToolTip(tr("Automation Lanes — Left-click to toggle (or add first lane), Right-click to add parameter lane"));
	connect(m_autoLanesButton, &QToolButton::clicked, this, [this]() {
		Track* track = model();
		if (!track) { return; }
		if (track->ownedAutomationTracks().empty())
		{
			updateAutomationLanesButton();
			QMenu* menu = AutomationTrackView::buildAddAutomationLaneMenu(track, m_autoLanesButton);
			menu->exec(m_autoLanesButton->mapToGlobal(QPoint(0, m_autoLanesButton->height())));
			menu->deleteLater();
		}
		else
		{
			track->setAutomationLanesExpanded(!track->automationLanesExpanded());
		}
	});
	connect(m_autoLanesButton, &QToolButton::customContextMenuRequested, this, [this](const QPoint&) {
		Track* track = model();
		if (!track) { return; }
		QMenu* menu = AutomationTrackView::buildAddAutomationLaneMenu(track, m_autoLanesButton);
		menu->exec(m_autoLanesButton->mapToGlobal(QPoint(0, m_autoLanesButton->height())));
		menu->deleteLater();
	});
	connect(_t, &Track::automationLanesChanged, this, &SampleTrackView::updateAutomationLanesButton);
	m_autoLanesButton->show();

	auto masterLayout = new QVBoxLayout(getTrackSettingsWidget());
	masterLayout->setContentsMargins(0, 1, 0, 0);
	auto layout = new QHBoxLayout();
	layout->setContentsMargins(0, 0, 0, 0);
	layout->setSpacing(3);
	layout->addWidget(m_tlb);
	layout->addWidget(m_armButton);
	layout->addWidget(m_monitorButton);
	layout->addWidget(m_takeLanesButton);
	layout->addWidget(m_autoLanesButton);
	layout->addWidget(m_mixerChannelNumber);
	layout->addWidget(m_activityIndicator);
	layout->addWidget(m_volumeKnob);
	layout->addWidget(m_panningKnob);
	layout->addSpacing(4);
	masterLayout->addLayout(layout);
	masterLayout->addSpacerItem(new QSpacerItem(0, 0, QSizePolicy::Minimum, QSizePolicy::Expanding));

	connect(_t, SIGNAL(playingChanged()), this, SLOT(updateIndicator()));
	connect(_t, &Track::clipAdded, this, [this](Clip*) { updateTakeLanesLayout(); }, Qt::QueuedConnection);
	connect(getGUI()->mainWindow(), &MainWindow::periodicUpdate, this, &SampleTrackView::corruptStateUpdate);

	setModel( _t );

	m_window = new SampleTrackWindow(this);
	m_window->toggleVisibility(false);
	updateTakeLanesLayout();
	updateAutomationLanesButton();
}




void SampleTrackView::updateIndicator()
{
	if (model()->isPlaying()) { m_activityIndicator->activateOnce(); }
	else { m_activityIndicator->noteEnd(); }
}




SampleTrackView::~SampleTrackView()
{
	if(m_window != nullptr)
	{
		m_window->setSampleTrackView(nullptr);
		m_window->parentWidget()->hide();
	}
	m_window = nullptr;
}



//FIXME: This is identical to InstrumentTrackView::createMixerMenu
QMenu * SampleTrackView::createMixerMenu(QString title, QString newMixerLabel)
{
	int channelIndex = model()->mixerChannelModel()->value();

	MixerChannel *mixerChannel = Engine::mixer()->mixerChannel(channelIndex);

	// If title allows interpolation, pass channel index and name
	if (title.contains("%2"))
	{
		title = title.arg(channelIndex).arg(mixerChannel->m_name);
	}

	auto mixerMenu = new QMenu(title);

	mixerMenu->addAction(newMixerLabel, this, SLOT(createMixerLine()));
	mixerMenu->addSeparator();

	for (int i = 0; i < Engine::mixer()->numChannels(); ++i)
	{
		MixerChannel * currentChannel = Engine::mixer()->mixerChannel(i);

		if (currentChannel != mixerChannel)
		{
			const auto index = currentChannel->index();
			QString label = tr("%1: %2").arg(index).arg(currentChannel->m_name);
			mixerMenu->addAction(label, [this, index](){
				assignMixerLine(index);
			});
		}
	}

	return mixerMenu;
}




void SampleTrackView::showEffects()
{
	m_window->toggleVisibility(m_window->parentWidget()->isHidden());
}



void SampleTrackView::modelChanged()
{
	auto st = castModel<SampleTrack>();
	m_volumeKnob->setModel(&st->m_volumeModel);
	m_mixerChannelNumber->setModel(&st->m_mixerChannelModel);

	TrackView::modelChanged();
}




void SampleTrackView::dragEnterEvent(QDragEnterEvent *dee)
{
	StringPairDrag::processDragEnterEvent(dee, QString("samplefile"));
}




void SampleTrackView::dropEvent(QDropEvent *de)
{
	QString type  = StringPairDrag::decodeKey(de);
	QString value = StringPairDrag::decodeValue(de);

	if (type == "samplefile")
	{
		int trackHeadWidth = trackContainerView()->trackHeadWidth();

		const int deX = position(de).x();
		int xPos = deX < trackHeadWidth
				? trackHeadWidth
				: deX;

		const float snapSize = getGUI()->songEditor()->m_editor->getSnapSize();
		TimePos clipPos = trackContainerView()->fixedClips()
				? TimePos(0)
				: TimePos(((xPos - trackHeadWidth) / trackContainerView()->pixelsPerBar()
							* TimePos::ticksPerBar()) + trackContainerView()->currentPosition()
						).quantize(snapSize, true);

		auto sClip = static_cast<SampleClip*>(getTrack()->createClip(clipPos));
		if (sClip) { sClip->setSampleFile(value); }
	}
}




void SampleTrackView::createMixerLine()
{
	int channelIndex = getGUI()->mixerView()->addNewChannel();
	auto channel = Engine::mixer()->mixerChannel(channelIndex);

	channel->m_name = getTrack()->name();
	channel->setColor(getTrack()->color());

	assignMixerLine(channelIndex);
}




void SampleTrackView::assignMixerLine(int channelIndex)
{
	model()->mixerChannelModel()->setValue(channelIndex);

	getGUI()->mixerView()->setCurrentMixerChannel(channelIndex);
}

void SampleTrackView::corruptStateUpdate()
{
	if (model()->audioBusHandle()->isCorrupted())
	{
		m_activityIndicator->setState(FadeButton::State::Corrupted);
		m_activityIndicator->setToolTip(tr("Corrupted audio detected: muting affected channels"));
	}
	else
	{
		m_activityIndicator->setState(FadeButton::State::Normal);
		m_activityIndicator->setToolTip(QString{});
	}
}

void SampleTrackView::updateTakeLanesLayout()
{
	auto* st = model();
	if (!st) { return; }

	const int takeCount = st->numTakeLanes();
	const bool expanded = st->takeLanesExpanded() && takeCount > 0;
	if (m_takeLanesButton && m_takeLanesButton->isChecked() != st->takeLanesExpanded())
	{
		QSignalBlocker b(m_takeLanesButton);
		m_takeLanesButton->setChecked(st->takeLanesExpanded());
	}

	constexpr int kLaneHeight = 32;
	const int targetHeight = expanded ? kLaneHeight * (1 + takeCount) : kLaneHeight;
	if (height() != targetHeight)
	{
		setFixedHeight(targetHeight);
		getTrackContentWidget()->setFixedHeight(targetHeight);
		getTrackSettingsWidget()->setFixedHeight(targetHeight);
	}

	for (ClipView* cv : getTrackContentWidget()->findChildren<ClipView*>())
	{
		auto* sc = dynamic_cast<SampleClip*>(cv->getClip());
		if (!sc) { continue; }
		const int lane = sc->takeLane();
		if (lane == 0)
		{
			cv->setVisible(true);
			cv->move(cv->x(), 1);
			cv->setFixedHeight(kLaneHeight - 2);
		}
		else if (expanded)
		{
			cv->setVisible(true);
			cv->move(cv->x(), lane * kLaneHeight + 1);
			cv->setFixedHeight(kLaneHeight - 2);
		}
		else
		{
			cv->setVisible(false);
		}
		cv->update();
	}
	update();
}


void SampleTrackView::updateAutomationLanesButton()
{
	if (!m_autoLanesButton) { return; }
	Track* track = model();
	const int laneCount = track ? static_cast<int>(track->ownedAutomationTracks().size()) : 0;
	const bool expanded = track && track->automationLanesExpanded() && laneCount > 0;

	QSignalBlocker b(m_autoLanesButton);
	m_autoLanesButton->setChecked(expanded);
	if (laneCount > 0)
	{
		m_autoLanesButton->setText(QStringLiteral("A%1").arg(laneCount));
		m_autoLanesButton->setFixedSize(24, 18);
		m_autoLanesButton->setStyleSheet(QStringLiteral(
			"QToolButton { background: #1e293b; color: #38bdf8; border: 1px solid #38bdf8; border-radius: 3px; font-weight: bold; font-size: 9px; padding: 0px; }"
			"QToolButton:hover { background: #0369a1; color: #ffffff; }"
			"QToolButton:checked { background: #0284c7; color: #ffffff; border-color: #7dd3fc; }"));
		m_autoLanesButton->setToolTip(
			tr("%1 Automation Lane(s) — Left-click to %2, Right-click to add another parameter")
				.arg(laneCount)
				.arg(expanded ? tr("collapse") : tr("expand")));
	}
	else
	{
		m_autoLanesButton->setText(tr("A"));
		m_autoLanesButton->setFixedSize(18, 18);
		m_autoLanesButton->setStyleSheet(QStringLiteral(
			"QToolButton { background: #2a2e35; color: #9ea6b2; border: 1px solid #404752; border-radius: 3px; font-weight: bold; font-size: 10px; padding: 0px; }"
			"QToolButton:hover { border-color: #38bdf8; color: #ffffff; }"
			"QToolButton:checked { background: #0284c7; color: #ffffff; border-color: #38bdf8; }"));
		m_autoLanesButton->setToolTip(
			tr("Automation Lanes — Click to add an automation sub-lane for this track"));
	}
}


} // namespace lmms::gui
