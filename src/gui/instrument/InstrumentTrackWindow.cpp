/*
 * InstrumentTrackWindow.cpp - implementation of InstrumentTrackWindow class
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

#include "InstrumentTrackWindow.h"

#include <QComboBox>
#include <QDir>
#include <QDropEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPushButton>
#include <QSignalBlocker>
#include <QVBoxLayout>

#include "AutomatableButton.h"
#include "ComboBox.h"
#include "ConfigManager.h"
#include "DataFile.h"
#include "EffectRackView.h"
#include "embed.h"
#include "Engine.h"
#include "FileBrowser.h"
#include "FileDialog.h"
#include "GroupBox.h"
#include "MixerChannelLcdSpinBox.h"
#include "GuiApplication.h"
#include "Instrument.h"
#include "InstrumentMidiIOView.h"
#include "InstrumentCodeView.h"
#include "InstrumentTuningView.h"
#include "InstrumentSoundShapingView.h"
#include "InstrumentTrack.h"
#include "InstrumentTrackView.h"
#include "Knob.h"
#include "LcdSpinBox.h"
#include "LedCheckBox.h"
#include "LeftRightNav.h"
#include "MainWindow.h"
#include "MidiFxChainView.h"
#include "MidiRouter.h"
#include "ModulatorRackView.h"
#include "PianoView.h"
#include "PluginFactory.h"
#include "PluginView.h"
#include "Song.h"
#include "StringPairDrag.h"
#include "StudioDockWorkspace.h"
#include "SubWindow.h"
#include "TabWidget.h"
#include "TrackContainerView.h"
#include "TrackLabelButton.h"


namespace lmms::gui
{


const int INSTRUMENT_WIDTH	= 254;
const int INSTRUMENT_HEIGHT	= INSTRUMENT_WIDTH;
const int PIANO_HEIGHT		= 86;


InstrumentTrackWindow::InstrumentTrackWindow( InstrumentTrackView * _itv ) :
	QWidget(),
	ModelView( nullptr, this ),
	m_track( _itv->model() ),
	m_itv( _itv ),
	m_instrumentView( nullptr )
{
	setAcceptDrops( true );

	// init own layout + widgets
	setFocusPolicy( Qt::StrongFocus );
	auto vlayout = new QVBoxLayout(this);
	vlayout->setContentsMargins(0, 0, 0, 0);
	vlayout->setSpacing( 0 );

	m_generalSettingsWidget = new QWidget(this);
	auto generalSettingsWidget = m_generalSettingsWidget;
	auto generalSettingsLayout = new QVBoxLayout(generalSettingsWidget);

	auto nameAndChangeTrackWidget = new QWidget(generalSettingsWidget);
	auto nameAndChangeTrackLayout = new QHBoxLayout(nameAndChangeTrackWidget);
	nameAndChangeTrackLayout->setContentsMargins( 0, 0, 0, 0 );
	nameAndChangeTrackLayout->setSpacing( 2 );

	// setup line edit for changing instrument track name
	m_nameLineEdit = new QLineEdit;
	connect( m_nameLineEdit, SIGNAL( textChanged( const QString& ) ),
				this, SLOT( textChanged( const QString& ) ) );

	m_nameLineEdit->setSizePolicy(QSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed));
	nameAndChangeTrackLayout->addWidget(m_nameLineEdit, 1);


	// set up left/right arrows for changing instrument
	m_leftRightNav = new LeftRightNav(this);
	connect( m_leftRightNav, SIGNAL(onNavLeft()), this,
						SLOT(viewPrevInstrument()));
	connect( m_leftRightNav, SIGNAL(onNavRight()), this,
						SLOT(viewNextInstrument()));
	// m_leftRightNav->setShortcuts();
	nameAndChangeTrackLayout->addWidget(m_leftRightNav);

	nameAndChangeTrackWidget->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
	generalSettingsLayout->addWidget( nameAndChangeTrackWidget );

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
	m_muteBtn->setCheckable(true);
	m_muteBtn->setObjectName("btn-mute");
	m_muteBtn->setToolTip(tr("Mute this instrument"));
	soloMuteLayout->addWidget(m_muteBtn, 0, widgetAlignment);

	m_soloBtn = new AutomatableButton(this, tr("Solo"));
	m_soloBtn->setModel(&m_track->m_soloModel);
	m_soloBtn->setCheckable(true);
	m_soloBtn->setObjectName("btn-solo");
	m_soloBtn->setToolTip(tr("Solo this instrument"));
	soloMuteLayout->addWidget(m_soloBtn, 0, widgetAlignment);

	basicControlsLayout->addLayout(soloMuteLayout, 0, 0, 2, 1, widgetAlignment);

	// set up volume knob
	m_volumeKnob = new VolumeKnob(KnobType::Bright26, nullptr, tr("Volume"));
	m_volumeKnob->setHintText( tr( "Volume:" ), "%" );

	basicControlsLayout->addWidget(m_volumeKnob, 0, 1);
	basicControlsLayout->setAlignment( m_volumeKnob, widgetAlignment );

	auto label = new QLabel(tr("VOL"), this);
	label->setStyleSheet(labelStyleSheet);
	basicControlsLayout->addWidget(label, 1, 1);
	basicControlsLayout->setAlignment(label, labelAlignment);

	// set up panning knob
	m_panningKnob = new Knob( KnobType::Bright26, nullptr, tr( "Panning" ) );
	m_panningKnob->setHintText( tr( "Panning:" ), "" );

	basicControlsLayout->addWidget(m_panningKnob, 0, 2);
	basicControlsLayout->setAlignment( m_panningKnob, widgetAlignment );

	label = new QLabel( tr( "PAN" ), this );
	label->setStyleSheet( labelStyleSheet );
	basicControlsLayout->addWidget(label, 1, 2);
	basicControlsLayout->setAlignment( label, labelAlignment );

	basicControlsLayout->setColumnStretch(3, 1);

	// set up pitch knob
	m_pitchKnob = new Knob( KnobType::Bright26, nullptr, tr( "Pitch" ) );
	m_pitchKnob->setHintText( tr( "Pitch:" ), " " + tr( "cents" ) );

	basicControlsLayout->addWidget(m_pitchKnob, 0, 4);
	basicControlsLayout->setAlignment( m_pitchKnob, widgetAlignment );

	m_pitchLabel = new QLabel( tr( "PITCH" ), this );
	m_pitchLabel->setStyleSheet( labelStyleSheet );
	basicControlsLayout->addWidget(m_pitchLabel, 1, 4);
	basicControlsLayout->setAlignment( m_pitchLabel, labelAlignment );

	// set up pitch range knob
	m_pitchRangeSpinBox= new LcdSpinBox( 2, nullptr, tr( "Pitch range (semitones)" ) );

	basicControlsLayout->addWidget(m_pitchRangeSpinBox, 0, 5);
	basicControlsLayout->setAlignment( m_pitchRangeSpinBox, widgetAlignment );

	m_pitchRangeLabel = new QLabel( tr( "RANGE" ), this );
	m_pitchRangeLabel->setStyleSheet( labelStyleSheet );
	basicControlsLayout->addWidget(m_pitchRangeLabel, 1, 5);
	basicControlsLayout->setAlignment( m_pitchRangeLabel, labelAlignment );

	basicControlsLayout->setColumnStretch(6, 1);

	// setup spinbox for selecting Mixer-channel
	m_mixerChannelNumber = new MixerChannelLcdSpinBox(2, nullptr, tr("Mixer channel"), m_itv);

	basicControlsLayout->addWidget(m_mixerChannelNumber, 0, 7);
	basicControlsLayout->setAlignment( m_mixerChannelNumber, widgetAlignment );

	label = new QLabel(tr("CHAN"), this);
	label->setStyleSheet( labelStyleSheet );
	basicControlsLayout->addWidget(label, 1, 7);
	basicControlsLayout->setAlignment( label, labelAlignment );

	auto saveSettingsBtn = new QPushButton(embed::getIconPixmap("project_save"), QString());
	saveSettingsBtn->setMinimumSize( 32, 32 );

	connect( saveSettingsBtn, SIGNAL(clicked()), this, SLOT(saveSettingsBtnClicked()));

	saveSettingsBtn->setToolTip(tr("Save current instrument track settings in a preset file"));

	basicControlsLayout->addWidget(saveSettingsBtn, 0, 8);

	label = new QLabel( tr( "SAVE" ), this );
	label->setStyleSheet( labelStyleSheet );
	basicControlsLayout->addWidget(label, 1, 8);
	basicControlsLayout->setAlignment( label, labelAlignment );

	// Bitwig-style inline Modulators drawer toggle pill
	m_modToggleBtn = new QPushButton(tr("MOD"), this);
	m_modToggleBtn->setCheckable(true);
	m_modToggleBtn->setMinimumSize(38, 32);
	m_modToggleBtn->setToolTip(tr("Toggle inline Bitwig-style Modulators bay (LFO, Macro, Env Follower, Step Seq, Random)"));
	basicControlsLayout->addWidget(m_modToggleBtn, 0, 9);

	label = new QLabel(tr("MOD"), this);
	label->setStyleSheet(labelStyleSheet);
	basicControlsLayout->addWidget(label, 1, 9);
	basicControlsLayout->setAlignment(label, labelAlignment);

	generalSettingsLayout->addLayout( basicControlsLayout );


	m_tabWidget = new TabWidget( "", this, true, true );
	// "-1" :
	// in "TabWidget::addTab", under "Position tab's window", the widget is
	// moved up by 1 pixel
	m_tabWidget->setMinimumHeight( INSTRUMENT_HEIGHT + GRAPHIC_TAB_HEIGHT - 4 - 1 );


	// create tab-widgets
	m_ssView = new InstrumentSoundShapingView( m_tabWidget );

	// MIDI FX tab (replaces legacy FUNC chord/arpeggio tab)
	m_midiFxView = new MidiFxChainView(m_track, m_tabWidget);

	// MIDI tab
	m_midiView = new InstrumentMidiIOView(m_tabWidget);

	// FX tab
	m_effectView = new EffectRackView(m_track->m_audioBusHandle.effects(), m_tabWidget);

	// Tuning tab
	m_tuningView = new InstrumentTuningView(m_track, m_tabWidget);

	// Code / Advanced Config tab
	m_codeView = new InstrumentCodeView(m_track, m_tabWidget);


	m_tabWidget->addTab(m_ssView, tr("Envelope, filter & LFO"), "env_lfo_tab", 1);
	m_tabWidget->addTab(m_midiFxView, tr("MIDI FX"), "func_tab", 2);
	m_tabWidget->addTab(m_effectView, tr("Effects"), "fx_tab", 3);
	m_tabWidget->addTab(m_midiView, tr("MIDI"), "midi_tab", 4);
	m_tabWidget->addTab(m_tuningView, tr("Tuning and transposition"), "tuning_tab", 5);
	m_tabWidget->addTab(m_codeView, tr("Code / Advanced Config"), "misc_tab", 6);

	// Bitwig-style collapsible inline Modulator bay (visible across ALL tabs so you can map directly onto Plugin/Env/FX knobs!)
	m_modulatorRackView = new ModulatorRackView(m_track, this);
	m_modulatorRackView->hide();
	connect(m_modToggleBtn, &QPushButton::toggled, this, [this](bool on) {
		if (m_modulatorRackView)
		{
			m_modulatorRackView->setVisible(on);
			updateSubWindow();
		}
		updateModToggleBadge();
	});

	// setup piano-widget
	m_pianoView = new PianoView( this );
	m_pianoView->setMinimumHeight( PIANO_HEIGHT );
	m_pianoView->setMaximumHeight( PIANO_HEIGHT );

	// setup sizes and policies
	generalSettingsWidget->setMaximumHeight(90);
	generalSettingsWidget->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
	m_tabWidget->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);

	// Compact native .xpf Preset Bar (shown for TripleOscillator, Kicker, LB302, Monstro, AFP)
	m_presetBar = new QWidget(this);
	m_presetBar->setObjectName(QStringLiteral("nativePresetBar"));
	m_presetBar->setFixedHeight(26);
	m_presetBar->setStyleSheet(QStringLiteral(
		"#nativePresetBar { background: #141923; border-top: 1px solid #222B3A; border-bottom: 1px solid #222B3A; }"
		"#nativePresetBar QPushButton { background: #1E2532; color: #CBD5E1; border: 1px solid #2E3A4E;"
		"  border-radius: 3px; font-size: 10px; font-weight: 700; padding: 0px 4px; }"
		"#nativePresetBar QPushButton:hover { background: #283347; border-color: #38BDF8; color: #FFFFFF; }"
		"#nativePresetBar QComboBox { background: #10141B; color: #E2E8F0; border: 1px solid #253042;"
		"  border-radius: 3px; padding: 1px 6px; font-size: 10px; }"));
	auto* presetLayout = new QHBoxLayout(m_presetBar);
	presetLayout->setContentsMargins(6, 2, 6, 2);
	presetLayout->setSpacing(4);

	m_presetPrevBtn = new QPushButton(QStringLiteral("◀"), m_presetBar);
	m_presetPrevBtn->setFixedSize(20, 20);
	m_presetPrevBtn->setToolTip(tr("Previous factory/user preset"));
	m_presetCombo = new QComboBox(m_presetBar);
	m_presetCombo->setFixedHeight(20);
	m_presetCombo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
	m_presetNextBtn = new QPushButton(QStringLiteral("▶"), m_presetBar);
	m_presetNextBtn->setFixedSize(20, 20);
	m_presetNextBtn->setToolTip(tr("Next factory/user preset"));

	connect(m_presetPrevBtn, &QPushButton::clicked, this, [this]() {
		if (!m_presetCombo || m_presetCombo->count() <= 1) { return; }
		const int cur = m_presetCombo->currentIndex();
		const int next = (cur <= 1) ? (m_presetCombo->count() - 1) : (cur - 1);
		m_presetCombo->setCurrentIndex(next);
		loadPresetAtIndex(next);
	});
	connect(m_presetNextBtn, &QPushButton::clicked, this, [this]() {
		if (!m_presetCombo || m_presetCombo->count() <= 1) { return; }
		const int cur = m_presetCombo->currentIndex();
		const int next = (cur <= 0 || cur + 1 >= m_presetCombo->count()) ? 1 : (cur + 1);
		m_presetCombo->setCurrentIndex(next);
		loadPresetAtIndex(next);
	});
	connect(m_presetCombo, QOverload<int>::of(&QComboBox::activated), this, &InstrumentTrackWindow::loadPresetAtIndex);

	presetLayout->addWidget(m_presetPrevBtn);
	presetLayout->addWidget(m_presetCombo, 1);
	presetLayout->addWidget(m_presetNextBtn);
	m_presetBar->hide();

	vlayout->addWidget( generalSettingsWidget );
	vlayout->addWidget( m_presetBar );
	// Use QWidgetItem explicitly to make the size hint change on instrument changes
	// QLayout::addWidget() uses QWidgetItemV2 with size hint caching
	vlayout->insertItem(2, new QWidgetItem(m_tabWidget));
	vlayout->addWidget(m_modulatorRackView);
	vlayout->addWidget( m_pianoView );
	setModel( _itv->model() );

	QMdiSubWindow* subWin = getGUI()->mainWindow()->addWindowedWidget( this );

	updateInstrumentView();

	// The previous call should have given us a sub window parent. Therefore
	// we can reuse this method.
	updateSubWindow();

	subWin->hide();
}

void InstrumentTrackWindow::resizeEvent(QResizeEvent * event) {
	/* m_instrumentView->resize(QSize(size().width()-1, maxHeight)); */
	adjustTabSize(m_instrumentView);
	adjustTabSize(m_midiFxView);
	adjustTabSize(m_ssView);
	adjustTabSize(m_effectView);
	adjustTabSize(m_midiView);
	adjustTabSize(m_tuningView);
}



InstrumentTrackWindow::~InstrumentTrackWindow()
{
	if (auto* gui = getGUI(); gui && gui->mainWindow() && gui->mainWindow()->dockWorkspace())
	{
		gui->mainWindow()->dockWorkspace()->removePluginWidget(this);
	}

	delete m_instrumentView;

	if (auto* sub = qobject_cast<SubWindow*>(parentWidget()))
	{
		sub->hide();
		sub->deleteLater();
	}
}




void InstrumentTrackWindow::setInstrumentTrackView( InstrumentTrackView* view )
{
	if( m_itv && view )
	{
		m_itv->m_tlb->setChecked( false );
	}

	m_itv = view;
	m_mixerChannelNumber->setTrackView(m_itv);
}




void InstrumentTrackWindow::modelChanged()
{
	m_track = castModel<InstrumentTrack>();

	m_nameLineEdit->setText( m_track->name() );

	m_track->disconnect( SIGNAL(nameChanged()), this );
	m_track->disconnect( SIGNAL(instrumentChanged()), this );

	connect( m_track, SIGNAL(nameChanged()),
			this, SLOT(updateName()));
	connect( m_track, SIGNAL(instrumentChanged()),
			this, SLOT(updateInstrumentView()));

	m_volumeKnob->setModel( &m_track->m_volumeModel );
	m_panningKnob->setModel( &m_track->m_panningModel );
	m_mixerChannelNumber->setModel( &m_track->m_mixerChannelModel );
	m_pianoView->setModel( &m_track->m_piano );

	if (m_track->instrument() && m_track->instrument()->isBendable())
	{
		m_pitchKnob->setModel( &m_track->m_pitchModel );
		m_pitchRangeSpinBox->setModel( &m_track->m_pitchRangeModel );
		m_pitchKnob->show();
		m_pitchLabel->show();
		m_pitchRangeSpinBox->show();
		m_pitchRangeLabel->show();
	}
	else
	{
		m_pitchKnob->hide();
		m_pitchLabel->hide();
		m_pitchKnob->setModel( nullptr );
		m_pitchRangeSpinBox->hide();
		m_pitchRangeLabel->hide();
	}

	if (m_track->instrument() && m_track->instrument()->isMidiBased())
	{
		m_tuningView->microtunerNotSupportedLabel()->show();
		m_tuningView->microtunerGroupBox()->hide();
		m_track->m_microtuner.enabledModel()->setValue(false);
	}
	else
	{
		m_tuningView->microtunerNotSupportedLabel()->hide();
		m_tuningView->microtunerGroupBox()->show();
	}

	m_ssView->setModel(&m_track->m_soundShaping);
	m_midiFxView->setTrack(m_track);
	if (m_codeView)
	{
		m_codeView->setTrack(m_track);
	}
	if (m_modulatorRackView)
	{
		m_modulatorRackView->setTrack(m_track);
	}
	QObject::disconnect(m_modRackConn);
	if (auto* rack = m_track->modulatorRack())
	{
		m_modRackConn = connect(rack, &ModulatorRack::rackChanged, this, [this]() {
			updateModToggleBadge();
		});
	}
	updateModToggleBadge();
	m_midiView->setModel(&m_track->m_midiPort);
	m_effectView->setModel(m_track->m_audioBusHandle.effects());
	m_tuningView->pitchGroupBox()->setModel(&m_track->m_useMasterPitchModel);
	m_tuningView->microtunerGroupBox()->setModel(m_track->m_microtuner.enabledModel());
	m_tuningView->scaleCombo()->setModel(m_track->m_microtuner.scaleModel());
	m_tuningView->keymapCombo()->setModel(m_track->m_microtuner.keymapModel());
	m_tuningView->rangeImportCheckbox()->setModel(m_track->m_microtuner.keyRangeImportModel());
	updateName();

	updateSubWindow();
}




void InstrumentTrackWindow::saveSettingsBtnClicked()
{
	FileDialog sfd(this, tr("Save preset"), "", tr("XML preset file (*.xpf)"));

	QString presetRoot = ConfigManager::inst()->userPresetsDir();
	if(!QDir(presetRoot).exists())
	{
		QDir().mkdir(presetRoot);
	}
	if(!QDir(presetRoot + m_track->instrumentName()).exists())
	{
		QDir(presetRoot).mkdir(m_track->instrumentName());
	}

	sfd.setAcceptMode(FileDialog::AcceptSave);
	sfd.setDirectory(presetRoot + m_track->instrumentName());
	sfd.setFileMode( FileDialog::AnyFile );
	QString fname = m_track->name();
	sfd.selectFile(fname.remove(QRegularExpression(FILENAME_FILTER)));
	sfd.setDefaultSuffix( "xpf");

	if( sfd.exec() == QDialog::Accepted &&
		!sfd.selectedFiles().isEmpty() &&
		!sfd.selectedFiles().first().isEmpty() )
	{
		DataFile dataFile(DataFile::Type::InstrumentTrackSettings);
		QDomElement& content(dataFile.content());

		m_track->savePreset(dataFile, content);
		//We don't want to save muted & solo settings when we're saving a preset
		content.setAttribute("muted", 0);
		content.setAttribute("solo", 0);
		content.setAttribute("mutedBeforeSolo", 0);
		QString f = sfd.selectedFiles()[0];
		dataFile.writeFile(f);
	}
}





void InstrumentTrackWindow::updateName()
{
	setWindowTitle( m_track->name().length() > 25 ? ( m_track->name().left(24)+"..." ) : m_track->name() );

	if( m_nameLineEdit->text() != m_track->name() )
	{
		m_nameLineEdit->setText( m_track->name() );
	}
}





void InstrumentTrackWindow::updateInstrumentView()
{
	if (m_instrumentViewHost)
	{
		delete m_instrumentViewHost;
		m_instrumentViewHost = nullptr;
		m_instrumentView = nullptr;
	}
	else
	{
		delete m_instrumentView;
		m_instrumentView = nullptr;
	}
	if( m_track->m_instrument != nullptr )
	{
		m_instrumentView = m_track->m_instrument->createView( m_tabWidget );

		// If instrument is resizable, unset size constraints on tabs.
		// Otherwise, match the wider of the instrument view and the top control bar
		// (so the tab bar and tabs like MIDI FX fill the window cleanly with no dead strip),
		// while centering fixed-art views inside a dark card so their bitmap never tiles.
		const int headerW = m_generalSettingsWidget
			? m_generalSettingsWidget->sizeHint().width()
			: INSTRUMENT_WIDTH;
		const QPixmap bgTex = m_instrumentView->palette().brush(QPalette::Window).texture();
		const int artW = !bgTex.isNull()
			? bgTex.width()
			: std::max({INSTRUMENT_WIDTH - 4, m_instrumentView->minimumWidth(), m_instrumentView->sizeHint().width()});
		const int artH = !bgTex.isNull()
			? bgTex.height()
			: std::max({INSTRUMENT_HEIGHT - 4, m_instrumentView->minimumHeight(), m_instrumentView->sizeHint().height()});
		const int targetWidth = std::max({INSTRUMENT_WIDTH, artW + 4, headerW});
		const int targetTabHeight = std::max(
			INSTRUMENT_HEIGHT + GRAPHIC_TAB_HEIGHT - 4 - 1,
			std::max(artH, m_instrumentView->maximumHeight() < QWIDGETSIZE_MAX ? m_instrumentView->maximumHeight() : artH) + GRAPHIC_TAB_HEIGHT - 1);
		const int targetChildHeight = std::max(120, targetTabHeight - GRAPHIC_TAB_HEIGHT);

		QWidget* pluginTabPage = m_instrumentView;
		if (!m_instrumentView->isResizable() && artW > 0 && artH > 0 && artW < targetWidth - 4)
		{
			auto* host = new QWidget(m_tabWidget);
			host->setObjectName(QStringLiteral("instrumentArtworkCard"));
			host->setAutoFillBackground(true);
			host->setStyleSheet(QStringLiteral("QWidget#instrumentArtworkCard { background: #141923; }"));
			auto* hostLayout = new QVBoxLayout(host);
			hostLayout->setContentsMargins(0, 0, 0, 0);
			hostLayout->setSpacing(0);
			hostLayout->setAlignment(Qt::AlignCenter);
			m_instrumentView->setParent(host);
			m_instrumentView->setFixedSize(artW, artH);
			hostLayout->addWidget(m_instrumentView, 0, Qt::AlignCenter);
			m_instrumentViewHost = host;
			pluginTabPage = host;
		}

		m_tabWidget->addTab( pluginTabPage, tr( "Plugin" ), "plugin_tab", 0 );
		m_tabWidget->setActiveTab( 0 );

		const auto tabMaxSize = m_instrumentView->isResizable()
			? QSize{QWIDGETSIZE_MAX, QWIDGETSIZE_MAX}
			: QSize{targetWidth, targetTabHeight};
		const auto childMaxSize = m_instrumentView->isResizable()
			? QSize{QWIDGETSIZE_MAX, QWIDGETSIZE_MAX}
			: QSize{targetWidth - 4, targetChildHeight};

		m_tabWidget->setMaximumSize(tabMaxSize);
		// Individual tabs must also have their maximum widths set,
		// otherwise they will remain wide, and their overflowing contents
		// will get clipped.
		m_ssView->setMaximumSize(childMaxSize);
		m_midiFxView->setMaximumSize(childMaxSize);
		m_effectView->setMaximumSize(childMaxSize);
		m_midiView->setMaximumSize(childMaxSize);
		m_tuningView->setMaximumSize(childMaxSize);

		const bool singleStreamed = m_track->m_instrument->isSingleStreamed();
		m_ssView->setFunctionsHidden(singleStreamed);
		if (singleStreamed)
		{
			m_tabWidget->removeTab(1);
		}
		else
		{
			m_tabWidget->addTab(m_ssView, tr("Envelope, filter & LFO"), "env_lfo_tab", 1);
		}

		modelChanged(); 		// Get the instrument window to refresh
		m_track->dataChanged(); // Get the text on the trackButton to change

		refreshPresetBar();
		m_pianoView->setVisible(m_track->m_instrument->hasNoteInput());
		// adjust window size
		adjustTabSize(pluginTabPage);
		adjustTabSize(m_midiFxView);
		adjustTabSize(m_ssView);
		adjustTabSize(m_effectView);
		adjustTabSize(m_midiView);
		adjustTabSize(m_tuningView);
		updateSubWindow();
		update();
		m_instrumentView->update();
	}
	else
	{
		refreshPresetBar();
		updateSubWindow();
	}
}

void InstrumentTrackWindow::refreshPresetBar()
{
	if (!m_presetBar || !m_presetCombo) { return; }
	m_loadingPresetBar = true;
	const QSignalBlocker blocker(m_presetCombo);
	m_presetCombo->clear();

	const QString pluginName = (m_track && m_track->m_instrument)
		? m_track->m_instrument->nodeName()
		: QString();
	const auto presets = InstrumentTrack::findPresetsForInstrument(pluginName);
	if (presets.isEmpty())
	{
		m_presetBar->hide();
		m_loadingPresetBar = false;
		return;
	}

	m_presetCombo->addItem(tr("Presets (%1)...").arg(presets.size()), QString());
	int activeIdx = 0;
	for (int i = 0; i < presets.size(); ++i)
	{
		m_presetCombo->addItem(presets[i].first, presets[i].second);
		if (!m_currentPresetPath.isEmpty() && presets[i].second == m_currentPresetPath)
		{
			activeIdx = i + 1;
		}
	}
	m_presetCombo->setCurrentIndex(activeIdx);
	m_presetBar->show();
	m_loadingPresetBar = false;
}

void InstrumentTrackWindow::loadPresetAtIndex(int comboIndex)
{
	if (m_loadingPresetBar || !m_presetCombo || !m_track || comboIndex <= 0) { return; }
	const QString path = m_presetCombo->itemData(comboIndex).toString();
	if (path.isEmpty()) { return; }
	m_currentPresetPath = path;
	m_track->loadPresetFile(path, /*preserveTrackName=*/true);
}




void InstrumentTrackWindow::textChanged( const QString& newName )
{
	m_track->setName( newName );
}




void InstrumentTrackWindow::toggleVisibility( bool on )
{
	if (auto* gui = getGUI(); gui && gui->mainWindow() && gui->mainWindow()->isDockedWorkspace()
		&& gui->mainWindow()->dockWorkspace())
	{
		auto* dock = gui->mainWindow()->dockWorkspace();
		if (on)
		{
			dock->openPluginWidget(
				this,
				qobject_cast<SubWindow*>(parentWidget()),
				windowTitle(),
				windowIcon(),
				StudioDockWorkspace::Pane::Right,
				[this]() {
					if (m_itv && m_itv->m_tlb)
					{
						m_itv->m_tlb->setChecked(false);
					}
				});
		}
		else
		{
			dock->hidePluginWidget(this);
		}
		return;
	}

	if( on )
	{
		show();
		if (parentWidget())
		{
			parentWidget()->show();
			parentWidget()->raise();
		}
	}
	else
	{
		if (parentWidget()) { parentWidget()->hide(); }
		hide();
	}
}




void InstrumentTrackWindow::closeEvent( QCloseEvent* event )
{
	m_itv->setFocus();
	m_itv->m_tlb->setChecked(false);
}




void InstrumentTrackWindow::focusInEvent( QFocusEvent* )
{
	if (model())
	{
		MidiRouter::instance()->setFocusedTrack(model());
	}
	if(m_pianoView->isVisible()) {
		m_pianoView->setFocus();
	}
}




void InstrumentTrackWindow::dragEnterEventGeneric( QDragEnterEvent* event )
{
	StringPairDrag::processDragEnterEvent( event, "instrument,presetfile,pluginpresetfile" );
}




void InstrumentTrackWindow::dragEnterEvent( QDragEnterEvent* event )
{
	dragEnterEventGeneric( event );
}




void InstrumentTrackWindow::dropEvent( QDropEvent* event )
{
	QString type = StringPairDrag::decodeKey( event );
	QString value = StringPairDrag::decodeValue( event );

	if( type == "instrument" )
	{
		m_track->loadInstrument( value, nullptr, true /* DnD */ );

		Engine::getSong()->setModified();

		event->accept();
		setFocus();
	}
	else if( type == "presetfile" )
	{
		DataFile dataFile(value);
		m_track->replaceInstrument(dataFile);
		event->accept();
		setFocus();
	}
	else if( type == "pluginpresetfile" )
	{
		const QString ext = FileItem::extension( value );
		Instrument * i = m_track->instrument();

		if( !i->descriptor()->supportsFileType( ext ) )
		{
			PluginFactory::PluginInfoAndKey piakn =
				getPluginFactory()->pluginSupportingExtension(ext);
			i = m_track->loadInstrument(piakn.info.name(), &piakn.key);
		}

		i->loadFile( value );

		event->accept();
		setFocus();
	}
	updateSubWindow();
}




void InstrumentTrackWindow::saveSettings( QDomDocument& doc, QDomElement & thisElement )
{
	thisElement.setAttribute( "tab", m_tabWidget->activeTab() );
	MainWindow::saveWidgetState( this, thisElement );
}




void InstrumentTrackWindow::loadSettings( const QDomElement& thisElement )
{
	m_tabWidget->setActiveTab( thisElement.attribute( "tab" ).toInt() );
	MainWindow::restoreWidgetState( this, thisElement );
	if( isVisible() )
	{
		m_itv->m_tlb->setChecked( true );
	}
}

void InstrumentTrackWindow::viewInstrumentInDirection(int d)
{
	// helper routine for viewNextInstrument, viewPrevInstrument
	// d=-1 to view the previous instrument,
	// d=+1 to view the next instrument

	const QList<TrackView *> &trackViews = m_itv->trackContainerView()->trackViews();
	int idxOfMe = trackViews.indexOf(m_itv);

	// search for the next InstrumentTrackView (i.e. skip AutomationViews, etc)
	// sometimes, the next InstrumentTrackView may already be open, in which case
	//   replace our window contents with the *next* closed Instrument Track and
	//   give focus to the InstrumentTrackView we skipped.
	int idxOfNext = idxOfMe;
	InstrumentTrackView *newView = nullptr;
	InstrumentTrackView *bringToFront = nullptr;
	do
	{
		idxOfNext = (idxOfNext + d + trackViews.size()) % trackViews.size();
		newView = dynamic_cast<InstrumentTrackView*>(trackViews[idxOfNext]);
		// the window that should be brought to focus is the FIRST InstrumentTrackView that comes after us
		if (bringToFront == nullptr && newView != nullptr)
		{
			bringToFront = newView;
		}
		// if the next instrument doesn't have an active window, then exit loop & load that one into our window.
		if (newView != nullptr && !newView->m_tlb->isChecked())
		{
			break;
		}
	} while (idxOfNext != idxOfMe);

	// avoid reloading the window if there is only one instrument, as that will just change the active tab
	if (idxOfNext != idxOfMe)
	{
		const auto sourceSubwin = static_cast<SubWindow*>(parentWidget());
		const auto targetSubwin = static_cast<SubWindow*>(newView->getInstrumentTrackWindow()->parentWidget());
		QWidget* sourceWidget;
		QWidget* targetWidget;

		// set widgets we move and get our position from
		if (sourceSubwin->isDetached())
		{
			sourceWidget = this;
			targetWidget = newView->getInstrumentTrackWindow();
		}
		else
		{
			sourceWidget = parentWidget();
			targetWidget = newView->getInstrumentTrackWindow()->parentWidget();
		}

		// save current window pos and then hide the window by unchecking its button in the track list
		QPoint curPos = sourceWidget->pos();
		m_itv->m_tlb->setChecked(false);

		// enable the new window by checking its track list button & moving it to where our window just was
		newView->m_tlb->setChecked(true);

		// sync detached state with current widget like we do with position
		targetSubwin->setDetached(sourceSubwin->isDetached());

		targetWidget->move(curPos);

		// scroll the SongEditor/PatternEditor to make sure the new trackview label is visible
		bringToFront->trackContainerView()->scrollToTrackView(bringToFront);

		// get the instrument window to refresh
		modelChanged();
	}
	Q_ASSERT(bringToFront);
	bringToFront->getInstrumentTrackWindow()->setFocus();

	updateSubWindow();
}

void InstrumentTrackWindow::viewNextInstrument()
{
	viewInstrumentInDirection(+1);
}
void InstrumentTrackWindow::viewPrevInstrument()
{
	viewInstrumentInDirection(-1);
}

void InstrumentTrackWindow::adjustTabSize(QWidget *w)
{
	if (!w) { return; }
	const int targetW = (m_tabWidget && m_tabWidget->maximumWidth() < QWIDGETSIZE_MAX)
		? std::min(width(), m_tabWidget->maximumWidth())
		: width();
	const int tabContentW = std::max(0, targetW - 4);
	// Subtract visible ModulatorRackView and PresetBar heights so tab contents never overflow behind the piano
	const int modHeight = (m_modulatorRackView && m_modulatorRackView->isVisible())
		? std::max(m_modulatorRackView->height(), m_modulatorRackView->sizeHint().height())
		: 0;
	const int presetHeight = (m_presetBar && !m_presetBar->isHidden())
		? m_presetBar->height()
		: 0;
	const int tabContentH = (m_tabWidget && m_tabWidget->height() > GRAPHIC_TAB_HEIGHT + 20)
		? (m_tabWidget->height() - GRAPHIC_TAB_HEIGHT - 2)
		: std::max(120, height() - 186 - modHeight - presetHeight);
	w->resize(tabContentW, tabContentH);
	// Center narrower fixed-size tab widgets (e.g. classic 250px instrument artwork) horizontally
	const int xOff = (w->width() < tabContentW) ? (2 + (tabContentW - w->width()) / 2) : 2;
	w->move(xOff, GRAPHIC_TAB_HEIGHT - 1);
	w->update();
}

QMdiSubWindow* InstrumentTrackWindow::findSubWindowInParents()
{
	// TODO Move to helper? Does not seem to be provided by Qt.
	auto p = parentWidget();

	while (p != nullptr)
	{
		auto mdiSubWindow = dynamic_cast<QMdiSubWindow*>(p);
		if (mdiSubWindow)
		{
			return mdiSubWindow;
		}
		else
		{
			p = p->parentWidget();
		}
	}

	return nullptr;
}

void InstrumentTrackWindow::updateModToggleBadge()
{
	if (!m_modToggleBtn) { return; }
	const size_t n = (m_track && m_track->modulatorRack()) ? m_track->modulatorRack()->modulatorCount() : 0;
	const bool checked = m_modToggleBtn->isChecked();
	m_modToggleBtn->setText(n > 0 ? QStringLiteral("MOD·%1").arg(n) : tr("MOD"));
	if (checked || n > 0)
	{
		m_modToggleBtn->setStyleSheet(QStringLiteral(
			"QPushButton { background: %1; color: %2; border: 1px solid #38BDF8; border-radius: 4px; font-size: 9px; font-weight: 700; padding: 2px 4px; }")
			.arg(checked ? QStringLiteral("#0284C7") : QStringLiteral("#152538"),
				 checked ? QStringLiteral("#FFFFFF") : QStringLiteral("#38BDF8")));
	}
	else
	{
		m_modToggleBtn->setStyleSheet(QStringLiteral(
			"QPushButton { background: #1B2230; color: #94A3B8; border: 1px solid #2D384C; border-radius: 4px; font-size: 9px; font-weight: 700; padding: 2px 4px; }"
			"QPushButton:hover { border-color: #38BDF8; color: #E2E8F0; }"));
	}
}

void InstrumentTrackWindow::updateSubWindow()
{
	if (layout())
	{
		layout()->invalidate();
		layout()->activate();
	}
	updateGeometry();

	const int modExtraH = (m_modulatorRackView && m_modulatorRackView->isVisible())
		? m_modulatorRackView->sizeHint().height()
		: 0;
	const int presetExtraH = (m_presetBar && !m_presetBar->isHidden())
		? m_presetBar->height()
		: 0;

	auto subWindow = findSubWindowInParents();
	if (subWindow && m_instrumentView)
	{
		const auto instrumentViewResizable = m_instrumentView->isResizable();

		if (instrumentViewResizable)
		{
			// TODO As of writing SlicerT is the only resizable instrument. Is this code specific to SlicerT?
			// TODO Expand extraSpace in terms of specific widget sizes or replace with QLayout::setSizeConstraint.
			const auto extraSpace = QSize(12, 208 + modExtraH + presetExtraH);
			setMaximumSize(m_instrumentView->maximumSize() + extraSpace);
			setMinimumSize(m_instrumentView->minimumSize() + extraSpace);
		}
		else
		{
			setMinimumSize(0, 0);
			setMaximumSize(QWIDGETSIZE_MAX, QWIDGETSIZE_MAX);
			if (layout()) { layout()->activate(); }
			setFixedSize(sizeHint());

			// The sub window might be reused from an instrument that was maximized. Show the sub window
			// as normal, i.e. not maximized, if the instrument view is not resizable.
			if (subWindow->isMaximized())
			{
				subWindow->showNormal();
			}
		}

		subWindow->setWindowFlag(Qt::WindowMaximizeButtonHint, instrumentViewResizable);

		// TODO This is only needed if the sub window is implemented with LMMS' own SubWindow class.
		// If an QMdiSubWindow is used everything works automatically. It seems that SubWindow is
		// missing some implementation details that QMdiSubWindow has.
		auto subWin = dynamic_cast<SubWindow*>(subWindow);
		if (subWin)
		{
			subWin->updateTitleBar();
		}
	}
	else if (m_instrumentView && !m_instrumentView->isResizable())
	{
		setMinimumSize(0, 0);
		setMaximumSize(QWIDGETSIZE_MAX, QWIDGETSIZE_MAX);
		if (layout()) { layout()->activate(); }
		const QSize sh = sizeHint();
		setMinimumSize(sh);
		resize(sh);
		if (QWidget* parent = parentWidget())
		{
			parent->adjustSize();
		}
	}
}

} // namespace lmms::gui
