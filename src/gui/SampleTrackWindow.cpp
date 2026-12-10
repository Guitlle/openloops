/*
 * SampleTrackWindow.cpp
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

#include "SampleTrackWindow.h"

#include <QCloseEvent>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPushButton>
#include <QVBoxLayout>

#include "AutomatableButton.h"
#include "EffectRackView.h"
#include "embed.h"
#include "GuiApplication.h"
#include "Knob.h"
#include "MainWindow.h"
#include "MixerChannelLcdSpinBox.h"
#include "SampleTrackView.h"
#include "SubWindow.h"
#include "TrackLabelButton.h"

namespace lmms::gui
{


SampleTrackWindow::SampleTrackWindow(SampleTrackView* stv)
	: QWidget{}
	, ModelView{nullptr, this}
	, m_track{stv->model()}
	, m_stv{stv}
{
	// init own layout + widgets
	setFocusPolicy(Qt::StrongFocus);
	auto vlayout = new QVBoxLayout(this);
	vlayout->setContentsMargins(0, 0, 0, 0);
	vlayout->setSpacing(0);

	auto generalSettingsWidget = new QWidget(this);
	auto generalSettingsLayout = new QVBoxLayout(generalSettingsWidget);

	auto nameWidget = new QWidget(generalSettingsWidget);
	auto nameLayout = new QHBoxLayout(nameWidget);
	nameLayout->setContentsMargins(0, 0, 0, 0);
	nameLayout->setSpacing(2);

	// setup line edit for changing sample track name
	m_nameLineEdit = new QLineEdit;
	connect(m_nameLineEdit, SIGNAL(textChanged(const QString&)),
				this, SLOT(textChanged(const QString&)));

	m_nameLineEdit->setSizePolicy(QSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred));
	nameLayout->addWidget(m_nameLineEdit);


	generalSettingsLayout->addWidget(nameWidget);

	auto basicControlsLayout = new QGridLayout;
	basicControlsLayout->setHorizontalSpacing(3);
	basicControlsLayout->setVerticalSpacing(0);
	basicControlsLayout->setContentsMargins(0, 0, 0, 0);

	QString labelStyleSheet = "font-size: 10px;";
	Qt::Alignment labelAlignment = Qt::AlignHCenter | Qt::AlignTop;
	Qt::Alignment widgetAlignment = Qt::AlignHCenter | Qt::AlignCenter;
	
	auto soloMuteLayout = new QVBoxLayout();
	soloMuteLayout->setContentsMargins(0, 0, 2, 0);
	soloMuteLayout->setSpacing(2);

	m_muteBtn = new AutomatableButton(this, tr("Mute"));
	m_muteBtn->setModel(&m_track->m_mutedModel);
	m_muteBtn->setObjectName("btn-mute");
	m_muteBtn->setCheckable(true);
	m_muteBtn->setToolTip(tr("Mute this sample track"));
	soloMuteLayout->addWidget(m_muteBtn, 0, widgetAlignment);

	m_soloBtn = new AutomatableButton(this, tr("Solo"));
	m_soloBtn->setModel(&m_track->m_soloModel);
	m_soloBtn->setObjectName("btn-solo");
	m_soloBtn->setCheckable(true);
	m_soloBtn->setToolTip(tr("Solo this sample track"));
	soloMuteLayout->addWidget(m_soloBtn, 0, widgetAlignment);

	basicControlsLayout->addLayout(soloMuteLayout, 0, 0, 2, 1, widgetAlignment);

	// set up volume knob
	m_volumeKnob = new VolumeKnob(KnobType::Bright26, nullptr, tr("Sample volume"));
	m_volumeKnob->setHintText(tr("Volume:"), "%");

	basicControlsLayout->addWidget(m_volumeKnob, 0, 1);
	basicControlsLayout->setAlignment(m_volumeKnob, widgetAlignment);

	auto label = new QLabel(tr("VOL"), this);
	label->setStyleSheet(labelStyleSheet);
	basicControlsLayout->addWidget(label, 1, 1);
	basicControlsLayout->setAlignment(label, labelAlignment);

	// set up panning knob
	m_panningKnob = new Knob(KnobType::Bright26, nullptr, tr("Panning"));
	m_panningKnob->setHintText(tr("Panning:"), "");

	basicControlsLayout->addWidget(m_panningKnob, 0, 2);
	basicControlsLayout->setAlignment(m_panningKnob, widgetAlignment);

	label = new QLabel(tr("PAN"),this);
	label->setStyleSheet(labelStyleSheet);
	basicControlsLayout->addWidget(label, 1, 2);
	basicControlsLayout->setAlignment(label, labelAlignment);

	basicControlsLayout->setColumnStretch(3, 1);


	// setup spinbox for selecting Mixer-channel
	m_mixerChannelNumber = new MixerChannelLcdSpinBox(2, nullptr, tr("Mixer channel"), m_stv);

	basicControlsLayout->addWidget(m_mixerChannelNumber, 0, 4);
	basicControlsLayout->setAlignment(m_mixerChannelNumber, widgetAlignment);

	label = new QLabel(tr("CHAN"), this);
	label->setStyleSheet(labelStyleSheet);
	basicControlsLayout->addWidget(label, 1, 4);
	basicControlsLayout->setAlignment(label, labelAlignment);

	generalSettingsLayout->addLayout(basicControlsLayout);

	// Compact recording control strip above the FX rack
	auto* recStripLayout = new QHBoxLayout();
	recStripLayout->setContentsMargins(0, 4, 0, 0);
	recStripLayout->setSpacing(4);

	m_recordArmBtn = new QPushButton(tr("[R] Arm"), generalSettingsWidget);
	m_recordArmBtn->setCheckable(true);
	m_recordArmBtn->setFixedHeight(22);
	m_recordArmBtn->setToolTip(tr("Arm this audio track for live recording"));
	m_recordArmBtn->setStyleSheet(QStringLiteral(
		"QPushButton { background: #262b34; color: #cbd5e1; border: 1px solid #3b4252; border-radius: 3px; padding: 1px 6px; font-size: 11px; font-weight: 600; }"
		"QPushButton:hover { background: #323946; }"
		"QPushButton:checked { background: #c0392b; color: #ffffff; border-color: #ef4444; }"));
	connect(m_recordArmBtn, &QPushButton::toggled, this, [this](bool armed) {
		if (m_track && m_track->isRecordArmed() != armed)
		{
			m_track->setRecordArmed(armed);
		}
	});
	recStripLayout->addWidget(m_recordArmBtn);

	m_monitorBtn = new QPushButton(tr("[M] Mon"), generalSettingsWidget);
	m_monitorBtn->setCheckable(true);
	m_monitorBtn->setFixedHeight(22);
	m_monitorBtn->setToolTip(tr("Monitor live audio input through this track and its FX rack"));
	m_monitorBtn->setStyleSheet(QStringLiteral(
		"QPushButton { background: #262b34; color: #cbd5e1; border: 1px solid #3b4252; border-radius: 3px; padding: 1px 6px; font-size: 11px; font-weight: 600; }"
		"QPushButton:hover { background: #323946; }"
		"QPushButton:checked { background: #0284c7; color: #f8fafc; border-color: #38bdf8; }"));
	connect(m_monitorBtn, &QPushButton::toggled, this, [this](bool mon) {
		if (m_track && m_track->isMonitorInput() != mon)
		{
			m_track->setMonitorInput(mon);
		}
	});
	recStripLayout->addWidget(m_monitorBtn);

	m_openRecorderBtn = new QPushButton(tr("● Recorder..."), generalSettingsWidget);
	m_openRecorderBtn->setFixedHeight(22);
	m_openRecorderBtn->setToolTip(tr("Open the Audio Recorder & Clip Editor pre-selected to this track"));
	m_openRecorderBtn->setStyleSheet(QStringLiteral(
		"QPushButton { background: #1e293b; color: #e2e8f0; border: 1px solid #475569; border-radius: 3px; padding: 1px 8px; font-size: 11px; font-weight: 600; }"
		"QPushButton:hover { background: #334155; border-color: #38bdf8; }"));
	connect(m_openRecorderBtn, &QPushButton::clicked, this, [this]() {
		if (auto* mw = getGUI() ? getGUI()->mainWindow() : nullptr)
		{
			mw->showAudioTools(nullptr, m_track);
		}
	});
	recStripLayout->addWidget(m_openRecorderBtn, 1);

	generalSettingsLayout->addLayout(recStripLayout);

	m_effectRack = new EffectRackView(stv->model()->audioBusHandle()->effects());
	m_effectRack->setFixedSize(EffectRackView::DEFAULT_WIDTH, 242);

	vlayout->addWidget(generalSettingsWidget);
	vlayout->addWidget(m_effectRack);


	setModel(stv->model());

	QMdiSubWindow * subWin = getGUI()->mainWindow()->addWindowedWidget(this);
	Qt::WindowFlags flags = subWin->windowFlags();
	flags |= Qt::MSWindowsFixedSizeDialogHint;  // resizing is disabled regardless, this makes SubWindow hide related actions
	flags &= ~Qt::WindowMaximizeButtonHint;
	subWin->setWindowFlags(flags);

	// better than `setFixedSize` because it still responds to layout changes
	layout()->setSizeConstraint(QLayout::SetFixedSize);

	setWindowIcon(embed::getIconPixmap("sample_track"));
	subWin->hide();
}


void SampleTrackWindow::setSampleTrackView(SampleTrackView* tv)
{
	if(m_stv && tv)
	{
		m_stv->m_tlb->setChecked(false);
	}

	m_stv = tv;
}



void SampleTrackWindow::modelChanged()
{
	if (m_track)
	{
		disconnect(m_track, &SampleTrack::recordArmedChanged, this, nullptr);
		disconnect(m_track, &SampleTrack::monitorInputChanged, this, nullptr);
	}

	m_track = castModel<SampleTrack>();
	if (!m_track) { return; }

	m_nameLineEdit->setText(m_track->name());

	m_track->disconnect(SIGNAL(nameChanged()), this);

	connect(m_track, SIGNAL(nameChanged()),
			this, SLOT(updateName()));
	connect(m_track, &SampleTrack::recordArmedChanged, this, [this](bool) { syncRecordingControls(); });
	connect(m_track, &SampleTrack::monitorInputChanged, this, [this](bool) { syncRecordingControls(); });

	m_volumeKnob->setModel(&m_track->m_volumeModel);
	m_panningKnob->setModel(&m_track->m_panningModel);
	m_mixerChannelNumber->setModel(&m_track->m_mixerChannelModel);

	syncRecordingControls();
	updateName();
}


void SampleTrackWindow::syncRecordingControls()
{
	if (!m_track) { return; }
	if (m_recordArmBtn)
	{
		QSignalBlocker b(m_recordArmBtn);
		m_recordArmBtn->setChecked(m_track->isRecordArmed());
	}
	if (m_monitorBtn)
	{
		QSignalBlocker b(m_monitorBtn);
		m_monitorBtn->setChecked(m_track->isMonitorInput());
	}
}




void SampleTrackWindow::updateName()
{
	if (!m_track) { return; }
	setWindowTitle(m_track->name().length() > 25 ? (m_track->name().left(24) + "...") : m_track->name());

	if(m_nameLineEdit->text() != m_track->name())
	{
		m_nameLineEdit->setText(m_track->name());
	}
}



void SampleTrackWindow::textChanged(const QString& new_name)
{
	if (!m_track) { return; }
	m_track->setName(new_name);
}



void SampleTrackWindow::toggleVisibility(bool on)
{
	if(on)
	{
		show();
		if (parentWidget())
		{
			parentWidget()->show();
			parentWidget()->raise();
		}
	}
	else if (parentWidget())
	{
		parentWidget()->hide();
	}
}




void SampleTrackWindow::closeEvent(QCloseEvent* ce)
{
	Q_UNUSED(ce);
	if (m_stv)
	{
		m_stv->setFocus();
		if (m_stv->m_tlb)
		{
			m_stv->m_tlb->setChecked(false);
		}
	}
}



void SampleTrackWindow::saveSettings(QDomDocument& doc, QDomElement& element)
{
	MainWindow::saveWidgetState(this, element);
}



void SampleTrackWindow::loadSettings(const QDomElement& element)
{
	MainWindow::restoreWidgetState(this, element);
	if(isVisible())
	{
		m_stv->m_tlb->setChecked(true);
	}
}


} // namespace lmms::gui
