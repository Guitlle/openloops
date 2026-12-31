/*
 * LoopDeckView.cpp - Opt-in live looper workspace panel with Phase Rings,
 *                    peelable overdub layers, retrospective commit, and Song bridge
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

#include "LoopDeckView.h"
#include "StudioHelp.h"
#include <QToolButton>

#include <QAbstractSpinBox>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QFrame>
#include <QHBoxLayout>
#include <QHideEvent>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QPushButton>
#include <QScrollArea>
#include <QShortcut>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QSlider>
#include <QSpinBox>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

#include "AudioDevice.h"
#include "AudioEngine.h"
#include "AudioRecorder.h"
#include "Engine.h"
#include "FlowRibbonWidget.h"
#include "GuiApplication.h"
#include "InputMonitorPill.h"
#include "InstrumentTrack.h"
#include "MainWindow.h"
#include "Mixer.h"
#include "PatternStore.h"
#include "PatternTrack.h"
#include "PhaseRingWidget.h"
#include "PolarLayerGridWidget.h"
#include "SampleTrack.h"
#include "Song.h"
#include "StudioTheme.h"
#include "UiAnimationClock.h"

namespace lmms::gui
{

namespace
{

constexpr const char* kLoopCardProp = "loopDeckCard";

QString formatCycleBadge(double lengthBeats, int beatsPerBar)
{
	const int bpb = std::max(1, beatsPerBar);
	const double bars = lengthBeats / static_cast<double>(bpb);
	if (std::abs(bars - std::round(bars)) < 0.01 && bars >= 1.0)
	{
		const int b = static_cast<int>(std::lround(bars));
		return (b == 1) ? QStringLiteral("1 Bar") : QStringLiteral("%1 Bars").arg(b);
	}
	const int sixteenths = std::max(1, static_cast<int>(std::lround(lengthBeats * 4.0)));
	return QStringLiteral("%1/16").arg(sixteenths);
}

std::vector<InstrumentTrack*> allInstrumentTracks()
{
	std::vector<InstrumentTrack*> tracks;
	auto collect = [&](TrackContainer* tc) {
		if (!tc) { return; }
		for (Track* t : tc->tracks())
		{
			if (t && t->type() == Track::Type::Instrument)
			{
				tracks.push_back(static_cast<InstrumentTrack*>(t));
			}
		}
	};
	collect(Engine::getSong());
	collect(Engine::patternStore());
	return tracks;
}

} // namespace

LoopDeckView::LoopDeckView(LoopDeckEngine* engine, QWidget* parent)
	: QWidget(parent)
{
	setObjectName(QStringLiteral("LoopDeckView"));
	setWindowTitle(tr("Loop Deck"));
	setMinimumSize(360, 260);

	// Strictly scoped QSS selectors (never bare QFrame) + crisp QCheckBox indicators
	setStyleSheet(QStringLiteral(
		"#LoopDeckView { background: #131720; color: #E2E8F0; }"
		"#LoopDeckView QLabel { background: transparent; border: none; color: #94A3B8; font-size: 10px; }"
		"#LoopDeckView QPushButton {"
		"  background: #1E2534; color: #E2E8F0; border: 1px solid #303B50;"
		"  border-radius: 4px; padding: 3px 8px; font-size: 10px; font-weight: 600;"
		"}"
		"#LoopDeckView QPushButton:hover { background: #273145; border-color: #38BDF8; }"
		"#LoopDeckView QPushButton:checked { background: #0E3A4D; border-color: #38BDF8; color: #FFFFFF; }"
		"#LoopDeckView QPushButton:disabled { color: #5A6578; background: #171C26; border-color: #232B3A; }"
		"#LoopDeckView QPushButton#printToSongBtn:checked { background: #7F1D1D; border-color: #EF4444; color: #FEE2E2; }"
		"#LoopDeckView QComboBox, #LoopDeckView QSpinBox {"
		"  background: #0F131B; color: #E2E8F0; border: 1px solid #2A3448;"
		"  border-radius: 3px; padding: 2px 4px; font-size: 10px;"
		"}"
		"#LoopDeckView QCheckBox { color: #CBD5E1; font-size: 10px; spacing: 5px; background: transparent; border: none; }"
		"#LoopDeckView QCheckBox::indicator {"
		"  width: 12px; height: 12px; border: 1px solid #64748B; border-radius: 3px; background: #0F131B;"
		"}"
		"#LoopDeckView QCheckBox::indicator:hover { border-color: #7DD3FC; }"
		"#LoopDeckView QCheckBox::indicator:checked {"
		"  background: qradialgradient(cx:0.5, cy:0.5, radius:0.42, fx:0.5, fy:0.5,"
		"    stop:0 #FFFFFF, stop:0.62 #38BDF8, stop:0.75 #0284C7, stop:1 #0284C7);"
		"  border-color: #7DD3FC;"
		"}"
		"#LoopDeckView QScrollArea { border: none; background: transparent; }"
		"#LoopDeckView QScrollBar:horizontal { background: #0F131B; height: 8px; border-radius: 4px; }"
		"#LoopDeckView QScrollBar::handle:horizontal { background: #334155; min-width: 24px; border-radius: 4px; }"
		"#LoopDeckView QScrollBar::add-line:horizontal, #LoopDeckView QScrollBar::sub-line:horizontal { width: 0px; }"
		"#LoopDeckView QScrollBar:vertical { background: #0F131B; width: 7px; border-radius: 3px; }"
		"#LoopDeckView QScrollBar::handle:vertical { background: #334155; min-height: 20px; border-radius: 3px; }"
		"#LoopDeckView QScrollBar::add-line:vertical, #LoopDeckView QScrollBar::sub-line:vertical { height: 0px; }"
	));

	auto* root = new QVBoxLayout(this);
	root->setContentsMargins(8, 6, 8, 6);
	root->setSpacing(6);

	// 1. Top global transport & performance strip (hidden in Stage Mode)
	m_topBarFrame = new QFrame(this);
	auto* topBar = m_topBarFrame;
	topBar->setObjectName(QStringLiteral("loopDeckTopBar"));
	topBar->setStyleSheet(QStringLiteral(
		"QFrame#loopDeckTopBar { background: #191F2C; border: 1px solid #283347; border-radius: 6px; }"));
	auto* topRow = new QHBoxLayout(topBar);
	topRow->setContentsMargins(8, 5, 8, 5);
	topRow->setSpacing(6);

	m_playPauseBtn = new QPushButton(QStringLiteral("❚❚"), topBar);
	m_playPauseBtn->setCheckable(true);
	m_playPauseBtn->setChecked(true);
	m_playPauseBtn->setFixedWidth(26);
	m_playPauseBtn->setToolTip(tr("Start / pause the Loop Deck beat clock & metronome"));
	connect(m_playPauseBtn, &QPushButton::toggled, this, [this](bool on) {
		if (m_updatingUi || !m_engine) { return; }
		m_engine->setRunning(on);
		updateMetronomeUi();
	});
	topRow->addWidget(m_playPauseBtn);

	m_playAllBtn = new QPushButton(tr("▶ All"), topBar);
	m_playAllBtn->setToolTip(tr("Play all loops together in locked master phase sync"));
	connect(m_playAllBtn, &QPushButton::clicked, this, [this]() {
		if (m_engine) { m_engine->playAllLoops(); }
	});
	topRow->addWidget(m_playAllBtn);

	m_stopAllBtn = new QPushButton(tr("■ All"), topBar);
	m_stopAllBtn->setToolTip(tr("Stop all loops cleanly and reset to Beat 1"));
	connect(m_stopAllBtn, &QPushButton::clicked, this, [this]() {
		if (m_engine) { m_engine->stopAllLoops(); }
	});
	topRow->addWidget(m_stopAllBtn);

	m_bpmSpin = new QSpinBox(topBar);
	m_bpmSpin->setRange(30, 300);
	m_bpmSpin->setValue(120);
	m_bpmSpin->setSuffix(QStringLiteral(" BPM"));
	m_bpmSpin->setFixedWidth(82);
	m_bpmSpin->setToolTip(tr("Loop Deck & Song tempo (BPM)"));
	m_bpmSpin->setStyleSheet(QStringLiteral(
		"QSpinBox { background: #101622; color: #38BDF8; border: 1px solid #263449; border-radius: 4px;"
		"  padding: 2px 6px; font-size: 11px; font-weight: 700; }"));
	connect(m_bpmSpin, qOverload<int>(&QSpinBox::valueChanged), this, [this](int val) {
		if (m_updatingUi || !m_engine) { return; }
		m_engine->setTempoBpm(static_cast<double>(val));
	});
	topRow->addWidget(m_bpmSpin);

	m_tapTempoBtn = new QPushButton(tr("Tap"), topBar);
	m_tapTempoBtn->setToolTip(tr("Tap repeatedly in time to set BPM"));
	connect(m_tapTempoBtn, &QPushButton::clicked, this, &LoopDeckView::onTapTempoClicked);
	topRow->addWidget(m_tapTempoBtn);

	m_metronomeBtn = new QPushButton(tr("Click"), topBar);
	m_metronomeBtn->setCheckable(true);
	m_metronomeBtn->setContextMenuPolicy(Qt::CustomContextMenu);
	m_metronomeBtn->setToolTip(tr("Toggle unified Metronome click (synced with main toolbar; right-click for click volume)"));
	connect(m_metronomeBtn, &QPushButton::toggled, this, [this](bool on) {
		if (m_updatingUi || !m_engine) { return; }
		m_engine->setMetronomeEnabled(on);
		updateMetronomeUi();
	});
	connect(m_metronomeBtn, &QWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
		if (!m_engine) { return; }
		QMenu m(this);
		auto addGain = [&](const QString& lbl, float g) {
			QAction* act = m.addAction(lbl, this, [this, g]() {
				if (m_engine) { m_engine->setMetronomeGain(g); }
			});
			act->setCheckable(true);
			act->setChecked(std::abs(m_engine->metronomeGain() - g) < 0.12f);
		};
		addGain(tr("Click Volume: Soft (35%)"), 0.35f);
		addGain(tr("Click Volume: Medium (65%)"), 0.65f);
		addGain(tr("Click Volume: Loud (100%)"), 1.0f);
		m.exec(m_metronomeBtn->mapToGlobal(pos));
	});
	topRow->addWidget(m_metronomeBtn);

	m_beatPulseLabel = new QLabel(QStringLiteral("● ○ ○ ○"), topBar);
	m_beatPulseLabel->setToolTip(tr("Live beat pulse indicator (accented Beat 1 in cyan)"));
	m_beatPulseLabel->setStyleSheet(QStringLiteral(
		"background: #101622; color: #64748B; border: 1px solid #223044; border-radius: 4px;"
		"padding: 2px 6px; font-size: 11px; font-weight: 700;"));
	topRow->addWidget(m_beatPulseLabel);

	m_clockCombo = new QComboBox(topBar);
	m_clockCombo->addItem(tr("Locked"), static_cast<int>(LoopClockMode::LockedToSong));
	m_clockCombo->addItem(tr("Free → Auto-BPM"), static_cast<int>(LoopClockMode::FreeFirstLoopSetsBpm));
	m_clockCombo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
	m_clockCombo->setMinimumContentsLength(7);
	m_clockCombo->setToolTip(tr("Locked follows Song BPM; Free detects BPM from your first recorded loop"));
	connect(m_clockCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
		if (m_updatingUi || !m_engine) { return; }
		m_engine->setClockMode(static_cast<LoopClockMode>(m_clockCombo->itemData(idx).toInt()));
	});
	topRow->addWidget(m_clockCombo);

	topRow->addWidget(new QLabel(tr("Quant:"), topBar));
	m_quantCombo = new QComboBox(topBar);
	m_quantCombo->addItem(tr("Free"), static_cast<int>(LoopQuantizeMode::Free));
	m_quantCombo->addItem(tr("1 Beat"), static_cast<int>(LoopQuantizeMode::Beat));
	m_quantCombo->addItem(tr("1 Bar"), static_cast<int>(LoopQuantizeMode::Bar));
	m_quantCombo->addItem(tr("Cycle"), static_cast<int>(LoopQuantizeMode::Cycle));
	m_quantCombo->setCurrentIndex(2);
	m_quantCombo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
	m_quantCombo->setMinimumContentsLength(5);
	connect(m_quantCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
		if (m_updatingUi || !m_engine) { return; }
		m_engine->setQuantizeMode(static_cast<LoopQuantizeMode>(m_quantCombo->itemData(idx).toInt()));
	});
	topRow->addWidget(m_quantCombo);

	auto* capFrame = new QFrame(topBar);
	capFrame->setObjectName(QStringLiteral("loopCaptureModePill"));
	capFrame->setStyleSheet(QStringLiteral(
		"QFrame#loopCaptureModePill { background: #0E131D; border: 1px solid #263146; border-radius: 4px; }"));
	auto* capRow = new QHBoxLayout(capFrame);
	capRow->setContentsMargins(2, 2, 2, 2);
	capRow->setSpacing(2);
	struct CapSpec { const char* label; LoopCaptureMode mode; const char* tip; };
	const CapSpec capSpecs[3] = {
		{"T-1", LoopCaptureMode::RetroPrevCycle,
		 "Retrospective Previous Cycle (T-1): clicking a playing loop immediately captures the completed previous cycle as a new layer"},
		{"T", LoopCaptureMode::RetroCurrentCycle,
		 "Retrospective Current Cycle (T): clicking arms capture until the end of the current cycle, then repeats it from T+1"},
		{"T+1", LoopCaptureMode::Live,
		 "Live Overdub (T+1): classic forward recording / overdub at the next quantize boundary (default)"}
	};
	for (int i = 0; i < 3; ++i)
	{
		auto* b = new QPushButton(tr(capSpecs[i].label), capFrame);
		b->setCheckable(true);
		b->setCursor(Qt::PointingHandCursor);
		b->setFixedHeight(20);
		b->setToolTip(tr(capSpecs[i].tip));
		const LoopCaptureMode targetMode = capSpecs[i].mode;
		connect(b, &QPushButton::clicked, this, [this, targetMode]() {
			if (m_updatingUi || !m_engine) { return; }
			m_engine->setCaptureMode(targetMode);
			updateCaptureModeButtons();
		});
		capRow->addWidget(b);
		m_captureModeBtns[static_cast<size_t>(i)] = b;
	}
	topRow->addWidget(capFrame);
	updateCaptureModeButtons();

	m_retroBadge = new QLabel(tr("● Retro 0s"), topBar);
	m_retroBadge->setStyleSheet(QStringLiteral(
		"background: #14221F; color: #34D399; border: 1px solid #1E463B; border-radius: 4px;"
		"padding: 2px 6px; font-size: 10px; font-weight: 600;"));
	m_retroBadge->setToolTip(tr("Always-listening retrospective capture buffer available for Flow extraction & Commit"));
	topRow->addWidget(m_retroBadge);

	topRow->addStretch(1);

	m_midiLearnBtn = new QPushButton(tr("MIDI Learn"), topBar);
	m_midiLearnBtn->setCheckable(true);
	m_midiLearnBtn->setToolTip(tr("Bind hardware MIDI footswitches (Tap / Double-Tap / Hold) or pads to Loop Deck controls"));
	connect(m_midiLearnBtn, &QPushButton::toggled, this, [this](bool on) {
		if (m_updatingUi || !m_engine) { return; }
		if (on)
		{
			if (m_selectedLoopId != 0)
			{
				m_engine->beginMidiLearn(LoopBindingTarget::LoopPrimaryPedal, m_selectedLoopId);
			}
			else
			{
				m_engine->beginMidiLearn(LoopBindingTarget::MomentaryFill, 0);
			}
		}
		else
		{
			m_engine->cancelMidiLearn();
		}
	});
	topRow->addWidget(m_midiLearnBtn);

	StudioHelp::setDocTopic(this, QStringLiteral("workflows#loopdeck"));
	m_stageBtn = new QPushButton(tr("Stage"), topBar);
	m_stageBtn->setCheckable(true);
	StudioHelp::setTooltip(m_stageBtn, tr("Stage Mode"),
		tr("Distraction-free live performance view with giant Phase Rings, Bar/Beat counter, and Silent Pitch Tuner."),
		tr("Shortcut: F11"), QStringLiteral("workflows#loopdeck"));
	connect(m_stageBtn, &QPushButton::toggled, this, [this](bool on) {
		if (!m_updatingUi) { setStageMode(on); }
	});
	topRow->addWidget(m_stageBtn);

	m_printBtn = new QPushButton(tr("● Print"), topBar);
	m_printBtn->setObjectName(QStringLiteral("printToSongBtn"));
	m_printBtn->setCheckable(true);
	StudioHelp::setTooltip(m_printBtn, tr("Print Performance to Song Editor"),
		tr("Records your live Loop Deck state switches and layers directly onto the Song Editor timeline as arrangeable blocks."),
		QString(), QStringLiteral("workflows#loopdeck"));
	connect(m_printBtn, &QPushButton::toggled, this, [this](bool on) {
		if (m_updatingUi || !m_engine) { return; }
		m_engine->setPrintToSongEnabled(on);
	});
	topRow->addWidget(m_printBtn);

	topRow->addWidget(StudioHelp::makeHelpButton(
		QStringLiteral("workflows#loopdeck"),
		tr("Open the LoopDeck Guide (Live/Retro Capture, Flow Ribbon & States)"), topBar));

	m_addLoopBtn = new QPushButton(tr("+ Add Loop"), topBar);
	m_addLoopBtn->setStyleSheet(QStringLiteral(
		"QPushButton { padding: 4px 20px 4px 9px; }"
		"QPushButton::menu-indicator { subcontrol-position: right center; subcontrol-origin: padding; right: 5px; }"));
	auto* addMenu = new QMenu(m_addLoopBtn);
	addMenu->addAction(tr("Audio Loop (Live Input)"), this, [this]() {
		if (!m_engine) { return; }
		const uint32_t id = m_engine->addLoop(LoopKind::Audio, QString(), 4.0 * m_engine->beatsPerBar(), 0, nullptr);
		if (id != 0) { selectLoop(id); }
	});
	addMenu->addAction(tr("MIDI Loop (Instrument Track)"), this, [this]() {
		if (!m_engine) { return; }
		const uint32_t id = m_engine->addLoop(LoopKind::Midi, QString(), 2.0 * m_engine->beatsPerBar(), 0, nullptr);
		if (id != 0) { selectLoop(id); }
	});
	addMenu->addAction(tr("Pattern Loop (Pattern Editor)"), this, [this]() {
		if (!m_engine) { return; }
		const uint32_t id = m_engine->addLoop(LoopKind::Pattern, QString(), 1.0 * m_engine->beatsPerBar(), 0, nullptr);
		if (id != 0)
		{
			PatternTrack* defaultPt = nullptr;
			if (PatternStore* ps = Engine::patternStore())
			{
				defaultPt = PatternTrack::findPatternTrack(ps->currentPattern());
			}
			if (!defaultPt)
			{
				const auto pats = LoopDeckEngine::availablePatternTracks();
				if (!pats.empty()) { defaultPt = pats.front(); }
			}
			if (defaultPt)
			{
				m_engine->addPatternLayer(id, defaultPt);
			}
			selectLoop(id);
		}
	});
	m_addLoopBtn->setMenu(addMenu);
	topRow->addWidget(m_addLoopBtn);

	root->addWidget(topBar);

	// 1a-flow. Live Flow Ribbon (Scrolling Audio + MIDI idea stream up to 64 bars with snap, preview & extraction)
	m_flowBarFrame = new QFrame(this);
	m_flowBarFrame->setObjectName(QStringLiteral("loopFlowBar"));
	m_flowBarFrame->setStyleSheet(QStringLiteral(
		"QFrame#loopFlowBar { background: #151B27; border: 1px solid #243044; border-radius: 6px; }"));
	auto* flowVBox = new QVBoxLayout(m_flowBarFrame);
	flowVBox->setContentsMargins(8, 5, 8, 6);
	flowVBox->setSpacing(4);

	auto* flowHdr = new QHBoxLayout();
	flowHdr->setContentsMargins(0, 0, 0, 0);
	flowHdr->setSpacing(5);

	m_flowStatusBadge = new QLabel(tr("● FLOW LIVE"), m_flowBarFrame);
	m_flowStatusBadge->setStyleSheet(QStringLiteral(
		"background: #102A22; color: #34D399; border: 1px solid #1E5A46; border-radius: 4px;"
		"padding: 2px 7px; font-size: 10px; font-weight: 800;"));
	flowHdr->addWidget(m_flowStatusBadge);

	m_inputPill = new InputMonitorPill(m_flowBarFrame);
	flowHdr->addWidget(m_inputPill);

	m_inputDeviceCombo = new QComboBox(m_flowBarFrame);
	m_inputDeviceCombo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
	m_inputDeviceCombo->setMinimumContentsLength(8);
	m_inputDeviceCombo->setMaximumWidth(135);
	m_inputDeviceCombo->setToolTip(tr("Audio input capture device (auto-connected when Loop Deck opens)"));
	connect(m_inputDeviceCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, &LoopDeckView::onInputDeviceChanged);
	flowHdr->addWidget(m_inputDeviceCombo);

	m_flowSnapCombo = new QComboBox(m_flowBarFrame);
	m_flowSnapCombo->addItem(tr("Snap: Bar"), static_cast<int>(FlowSnapMode::Bar));
	m_flowSnapCombo->addItem(tr("Snap: Beat"), static_cast<int>(FlowSnapMode::Beat));
	m_flowSnapCombo->addItem(tr("Snap: 1/8"), static_cast<int>(FlowSnapMode::Eighth));
	m_flowSnapCombo->addItem(tr("Snap: 1/16"), static_cast<int>(FlowSnapMode::Sixteenth));
	m_flowSnapCombo->addItem(tr("Snap: Free"), static_cast<int>(FlowSnapMode::Free));
	m_flowSnapCombo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
	m_flowSnapCombo->setMinimumContentsLength(7);
	m_flowSnapCombo->setToolTip(tr("Flow selection snap grid (hold Shift for finer snap)"));
	connect(m_flowSnapCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
		if (m_flowRibbon)
		{
			m_flowRibbon->setSnapMode(static_cast<FlowSnapMode>(m_flowSnapCombo->itemData(idx).toInt()));
		}
	});
	flowHdr->addWidget(m_flowSnapCombo);

	m_flowKindCombo = new QComboBox(m_flowBarFrame);
	m_flowKindCombo->addItem(tr("Auto"), -1);
	m_flowKindCombo->addItem(tr("Audio"), 0);
	m_flowKindCombo->addItem(tr("MIDI"), 1);
	m_flowKindCombo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
	m_flowKindCombo->setMinimumContentsLength(4);
	m_flowKindCombo->setToolTip(tr("Source type when previewing or extracting from the Flow Ribbon"));
	flowHdr->addWidget(m_flowKindCombo);

	m_flowFreezeBtn = new QPushButton(tr("Freeze"), m_flowBarFrame);
	m_flowFreezeBtn->setCheckable(true);
	m_flowFreezeBtn->setToolTip(tr("Pause scrolling to zoom, preview & harvest multiple ideas from your jam"));
	connect(m_flowFreezeBtn, &QPushButton::toggled, this, &LoopDeckView::onFlowFreezeToggled);
	flowHdr->addWidget(m_flowFreezeBtn);

	flowHdr->addStretch(1);

	m_flowPreviewBtn = new QPushButton(tr("▶ Preview"), m_flowBarFrame);
	m_flowPreviewBtn->setCheckable(true);
	m_flowPreviewBtn->setEnabled(false);
	m_flowPreviewBtn->setToolTip(tr("Audition the selected Flow bars in a loop before extracting (Space)"));
	connect(m_flowPreviewBtn, &QPushButton::toggled, this, &LoopDeckView::onFlowPreviewToggled);
	flowHdr->addWidget(m_flowPreviewBtn);

	m_flowAlignBtn = new QPushButton(tr("Align"), m_flowBarFrame);
	m_flowAlignBtn->setCheckable(true);
	m_flowAlignBtn->setChecked(true);
	m_flowAlignBtn->setToolTip(tr("Align as Played: preserve exact recorded phase inside loops or exact recorded timeline position in Song Editor"));
	flowHdr->addWidget(m_flowAlignBtn);

	m_flowTargetCombo = new QComboBox(m_flowBarFrame);
	m_flowTargetCombo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
	m_flowTargetCombo->setMinimumContentsLength(12);
	m_flowTargetCombo->setMaximumWidth(190);
	m_flowTargetCombo->setToolTip(tr("Extraction destination: New Loop, a Layer in any Loop, New Song Track, or an existing Song Track"));
	flowHdr->addWidget(m_flowTargetCombo);

	m_flowExtractBtn = new QPushButton(tr("Extract"), m_flowBarFrame);
	m_flowExtractBtn->setEnabled(false);
	m_flowExtractBtn->setStyleSheet(QStringLiteral(
		"QPushButton { background: #0C4A6E; border-color: #38BDF8; color: #E0F2FE; }"
		"QPushButton:hover { background: #0369A1; }"
		"QPushButton:disabled { background: #171C26; border-color: #232B3A; color: #5A6578; }"));
	m_flowExtractBtn->setToolTip(tr("Extract the highlighted Flow selection to the chosen Loop or Song Editor destination"));
	connect(m_flowExtractBtn, &QPushButton::clicked, this, &LoopDeckView::onExtractFlow);
	flowHdr->addWidget(m_flowExtractBtn);

	m_flowClearSelBtn = new QPushButton(QStringLiteral("×"), m_flowBarFrame);
	m_flowClearSelBtn->setFixedWidth(22);
	m_flowClearSelBtn->setEnabled(false);
	m_flowClearSelBtn->setToolTip(tr("Clear Flow selection"));
	connect(m_flowClearSelBtn, &QPushButton::clicked, this, [this]() {
		if (m_engine) { m_engine->stopFlowPreview(); }
		if (m_flowRibbon) { m_flowRibbon->clearSelection(); }
	});
	flowHdr->addWidget(m_flowClearSelBtn);

	flowVBox->addLayout(flowHdr);

	m_flowRibbon = new FlowRibbonWidget(m_flowBarFrame);
	connect(m_flowRibbon, &FlowRibbonWidget::freezeRequested, this, [this]() {
		if (m_flowFreezeBtn && !m_flowFreezeBtn->isChecked())
		{
			m_flowFreezeBtn->setChecked(true);
		}
		else
		{
			onFlowFreezeToggled(true);
		}
	});
	connect(m_flowRibbon, &FlowRibbonWidget::selectionChanged, this, [this](bool hasSel, double s0, double s1) {
		if (m_engine && m_engine->isFlowPreviewPlaying())
		{
			if (hasSel) { m_engine->updateFlowPreviewBounds(s0, s1); }
			else { m_engine->stopFlowPreview(); }
		}
		updateFlowButtons();
	});
	connect(m_flowRibbon, &FlowRibbonWidget::tagSpanSelected, this, [this](uint32_t, const QString& stateName) {
		if (m_statusLabel && !stateName.isEmpty())
		{
			m_statusLabel->setText(tr("Selected tagged span \"%1\" — choose destination and click Extract").arg(stateName));
			m_statusLabel->setVisible(!m_stageMode);
		}
		updateFlowButtons();
	});
	connect(m_flowRibbon, &FlowRibbonWidget::previewToggleRequested, this, [this]() {
		if (m_flowPreviewBtn && m_flowPreviewBtn->isEnabled())
		{
			m_flowPreviewBtn->toggle();
		}
	});
	flowVBox->addWidget(m_flowRibbon);

	// The Flow Ribbon is now hosted globally in the collapsible bottom FlowRibbonPanel (F8).
	m_flowBarFrame->setVisible(false);
	root->addWidget(m_flowBarFrame);

	// 1b. Stage Mode Giant Header (hidden in Studio Split mode)
	m_stageHeader = new QFrame(this);
	m_stageHeader->setObjectName(QStringLiteral("stageHeader"));
	m_stageHeader->setStyleSheet(QStringLiteral(
		"QFrame#stageHeader { background: #0E131D; border: 1px solid #26364D; border-radius: 8px; }"));
	auto* stgRow = new QHBoxLayout(m_stageHeader);
	stgRow->setContentsMargins(14, 10, 14, 10);
	stgRow->setSpacing(14);

	m_stageBarBeatLbl = new QLabel(QStringLiteral("BAR 01 · BEAT 1"), m_stageHeader);
	m_stageBarBeatLbl->setStyleSheet(QStringLiteral(
		"color: #38BDF8; font-size: 24px; font-weight: 800; letter-spacing: 1px;"));
	stgRow->addWidget(m_stageBarBeatLbl);

	m_stageBpmLbl = new QLabel(QStringLiteral("120 BPM"), m_stageHeader);
	m_stageBpmLbl->setStyleSheet(QStringLiteral(
		"background: #162030; color: #E2E8F0; border: 1px solid #2B3B55; border-radius: 6px;"
		"padding: 4px 10px; font-size: 14px; font-weight: 700;"));
	stgRow->addWidget(m_stageBpmLbl);

	m_stageStateLbl = new QLabel(QString(), m_stageHeader);
	m_stageStateLbl->setStyleSheet(QStringLiteral(
		"background: #102A22; color: #34D399; border: 1px solid #1E5A46; border-radius: 6px;"
		"padding: 4px 12px; font-size: 13px; font-weight: 700;"));
	m_stageStateLbl->hide();
	stgRow->addWidget(m_stageStateLbl);

	stgRow->addStretch(1);

	m_stageClickBtn = new QPushButton(tr("Click"), m_stageHeader);
	m_stageClickBtn->setCheckable(true);
	m_stageClickBtn->setToolTip(tr("Toggle Loop Deck metronome click"));
	connect(m_stageClickBtn, &QPushButton::toggled, this, [this](bool on) {
		if (m_updatingUi || !m_engine) { return; }
		m_engine->setMetronomeEnabled(on);
		updateMetronomeUi();
	});
	stgRow->addWidget(m_stageClickBtn);

	m_stageTunerBtn = new QPushButton(tr("Tuner"), m_stageHeader);
	m_stageTunerBtn->setCheckable(true);
	m_stageTunerBtn->setToolTip(tr("Toggle Silent Stage Pitch Tuner (uses live audio input)"));
	connect(m_stageTunerBtn, &QPushButton::toggled, this, [this](bool on) { setTunerEnabled(on); });
	stgRow->addWidget(m_stageTunerBtn);

	m_stageTunerLbl = new QLabel(QStringLiteral("-- · --- Hz"), m_stageHeader);
	m_stageTunerLbl->setStyleSheet(QStringLiteral(
		"background: #111827; color: #F8FAFC; border: 1px solid #334155; border-radius: 6px;"
		"padding: 4px 10px; font-size: 14px; font-weight: 800; min-width: 138px;"));
	m_stageTunerLbl->setAlignment(Qt::AlignCenter);
	m_stageTunerLbl->hide();
	stgRow->addWidget(m_stageTunerLbl);

	m_stageExitBtn = new QPushButton(tr("Exit Stage (F11)"), m_stageHeader);
	connect(m_stageExitBtn, &QPushButton::clicked, this, [this]() { setStageMode(false); });
	stgRow->addWidget(m_stageExitBtn);

	m_stageHeader->hide();
	root->addWidget(m_stageHeader);

	// 1c. MIDI Learn Active Banner
	m_midiLearnBanner = new QFrame(this);
	m_midiLearnBanner->setObjectName(QStringLiteral("midiLearnBanner"));
	m_midiLearnBanner->setStyleSheet(QStringLiteral(
		"QFrame#midiLearnBanner { background: #0C2A42; border: 1px solid #38BDF8; border-radius: 5px; }"));
	auto* mlRow = new QHBoxLayout(m_midiLearnBanner);
	mlRow->setContentsMargins(8, 4, 8, 4);
	mlRow->setSpacing(8);
	m_midiLearnLabel = new QLabel(m_midiLearnBanner);
	m_midiLearnLabel->setStyleSheet(QStringLiteral("color: #E0F2FE; font-size: 10px; font-weight: 700;"));
	auto* cancelLearnBtn = new QPushButton(tr("Cancel (Esc)"), m_midiLearnBanner);
	connect(cancelLearnBtn, &QPushButton::clicked, this, [this]() {
		if (m_engine) { m_engine->cancelMidiLearn(); }
	});
	mlRow->addWidget(m_midiLearnLabel, 1);
	mlRow->addWidget(cancelLearnBtn);
	m_midiLearnBanner->hide();
	root->addWidget(m_midiLearnBanner);

	// 1d. Phase 2: Latched States & Momentary Performance Modifiers Strip
	m_statesBar = new QFrame(this);
	m_statesBar->setObjectName(QStringLiteral("loopStatesBar"));
	m_statesBar->setStyleSheet(QStringLiteral(
		"QFrame#loopStatesBar { background: #161C28; border: 1px solid #263144; border-radius: 6px; }"));
	auto* stOuter = new QHBoxLayout(m_statesBar);
	stOuter->setContentsMargins(8, 4, 8, 4);
	stOuter->setSpacing(6);

	m_statesRow = new QHBoxLayout();
	m_statesRow->setContentsMargins(0, 0, 0, 0);
	m_statesRow->setSpacing(4);
	stOuter->addLayout(m_statesRow, 1);

	auto* modLbl = new QLabel(tr("FX:"), m_statesBar);
	modLbl->setStyleSheet(QStringLiteral("color: #64748B; font-size: 10px; font-weight: 700;"));
	stOuter->addWidget(modLbl);

	auto makeMomentaryBtn = [&](const QString& text, LoopMomentaryModifier mod, LoopBindingTarget learnTarget, const QString& tip) {
		auto* b = new QPushButton(text, m_statesBar);
		b->setToolTip(tip);
		b->setContextMenuPolicy(Qt::CustomContextMenu);
		connect(b, &QPushButton::pressed, this, [this, mod, learnTarget]() {
			if (!m_engine) { return; }
			if (m_engine->isMidiLearning())
			{
				m_engine->beginMidiLearn(learnTarget, 0);
				return;
			}
			m_engine->setMomentaryModifier(mod, true);
		});
		connect(b, &QPushButton::released, this, [this, mod]() {
			if (m_engine && !m_engine->isMidiLearning())
			{
				m_engine->setMomentaryModifier(mod, false);
			}
		});
		connect(b, &QWidget::customContextMenuRequested, this, [this, b, learnTarget](const QPoint& p) {
			if (!m_engine) { return; }
			QMenu m(this);
			m.addAction(tr("MIDI Learn Footswitch / Pad"), this, [this, learnTarget]() {
				m_engine->beginMidiLearn(learnTarget, 0);
			});
			m.exec(b->mapToGlobal(p));
		});
		return b;
	};

	m_fillBtn = makeMomentaryBtn(tr("Fill"), LoopMomentaryModifier::Fill, LoopBindingTarget::MomentaryFill,
		tr("Hold to engage 16th-note rhythmic stutter Fill (snaps back on release)"));
	m_washBtn = makeMomentaryBtn(tr("Wash"), LoopMomentaryModifier::Wash, LoopBindingTarget::MomentaryWash,
		tr("Hold to bloom stereo feedback shimmer Wash (decays cleanly on release)"));
	m_tapeStopBtn = makeMomentaryBtn(tr("Tape Stop"), LoopMomentaryModifier::TapeStop, LoopBindingTarget::MomentaryTapeStop,
		tr("Hold for exponential Tape Brake stop (snaps back into phase on release)"));

	stOuter->addWidget(m_fillBtn);
	stOuter->addWidget(m_washBtn);
	stOuter->addWidget(m_tapeStopBtn);
	root->addWidget(m_statesBar);

	// Keyboard shortcuts:
	// - Space: Play / Stop loops in the current state (or preview selection when Flow Ribbon has focus)
	// - R: Record / overdub / commit retrospective layer on the selected (or first) loop
	// - F11: Toggle Stage Mode; Esc: Cancel MIDI Learn or exit Stage Mode
	auto isTextInputFocused = []() {
		QWidget* fw = QApplication::focusWidget();
		return fw && (qobject_cast<QLineEdit*>(fw) != nullptr || qobject_cast<QAbstractSpinBox*>(fw) != nullptr);
	};

	auto* playStopSc = new QShortcut(QKeySequence(Qt::Key_Space), this);
	playStopSc->setContext(Qt::WidgetWithChildrenShortcut);
	connect(playStopSc, &QShortcut::activated, this, [this, isTextInputFocused]() {
		if (!m_engine || isTextInputFocused()) { return; }
		if (m_flowRibbon && m_flowRibbon->hasFocus() && m_flowRibbon->hasSelection())
		{
			onFlowPreviewToggled(!m_engine->isFlowPreviewPlaying());
			return;
		}
		if (m_engine->isRunning())
		{
			m_engine->stopAllLoops();
		}
		else
		{
			m_engine->playAllLoops();
		}
		updateMetronomeUi();
	});

	auto* recSc = new QShortcut(QKeySequence(Qt::Key_R), this);
	recSc->setContext(Qt::WidgetWithChildrenShortcut);
	connect(recSc, &QShortcut::activated, this, [this, isTextInputFocused]() {
		if (!m_engine || isTextInputFocused()) { return; }
		uint32_t targetId = m_selectedLoopId;
		if (targetId == 0)
		{
			const auto ids = m_engine->loopIds();
			if (!ids.empty()) { targetId = ids.front(); }
		}
		if (targetId != 0)
		{
			m_engine->triggerPrimaryAction(targetId);
		}
	});

	auto* stageSc = new QShortcut(QKeySequence(Qt::Key_F11), this);
	stageSc->setContext(Qt::WidgetWithChildrenShortcut);
	connect(stageSc, &QShortcut::activated, this, [this]() { setStageMode(!m_stageMode); });

	auto* escSc = new QShortcut(QKeySequence(Qt::Key_Escape), this);
	escSc->setContext(Qt::WidgetWithChildrenShortcut);
	connect(escSc, &QShortcut::activated, this, [this]() {
		if (m_engine && m_engine->isMidiLearning())
		{
			m_engine->cancelMidiLearn();
		}
		else if (m_stageMode)
		{
			setStageMode(false);
		}
	});

	// Optional transient status feedback line
	m_statusLabel = new QLabel(this);
	m_statusLabel->setStyleSheet(QStringLiteral("background: transparent; color: #34D399; font-size: 10px;"));
	m_statusLabel->hide();
	root->addWidget(m_statusLabel);

	// 2. Horizontal scrollable Loop Cards deck
	m_cardsScroll = new QScrollArea(this);
	m_cardsScroll->setWidgetResizable(true);
	m_cardsScroll->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
	m_cardsScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);

	m_cardsContainer = new QWidget(m_cardsScroll);
	m_cardsContainer->setStyleSheet(QStringLiteral("background: transparent;"));
	m_cardsLayout = new QHBoxLayout(m_cardsContainer);
	m_cardsLayout->setContentsMargins(0, 2, 0, 2);
	m_cardsLayout->setSpacing(8);
	m_cardsLayout->addStretch(1);

	m_cardsScroll->setWidget(m_cardsContainer);
	root->addWidget(m_cardsScroll, 1);

	// 3. Bottom collapsible Selected-Loop Inspector Strip (keeps cards clean!)
	m_inspectorFrame = new QFrame(this);
	m_inspectorFrame->setObjectName(QStringLiteral("loopInspector"));
	m_inspectorFrame->setStyleSheet(QStringLiteral(
		"QFrame#loopInspector { background: #181E2B; border: 1px solid #283448; border-radius: 6px; }"));
	auto* inspVBox = new QVBoxLayout(m_inspectorFrame);
	inspVBox->setContentsMargins(8, 5, 8, 5);
	inspVBox->setSpacing(4);

	auto* row1 = new QHBoxLayout();
	row1->setContentsMargins(0, 0, 0, 0);
	row1->setSpacing(5);

	m_inspTitle = new QLabel(tr("Selected Loop"), m_inspectorFrame);
	m_inspTitle->setStyleSheet(QStringLiteral("color: #F1F5F9; font-size: 11px; font-weight: 700;"));
	row1->addWidget(m_inspTitle);

	row1->addWidget(new QLabel(tr("Len:"), m_inspectorFrame));
	m_inspAutoLenBtn = new QPushButton(tr("Auto"), m_inspectorFrame);
	m_inspAutoLenBtn->setCheckable(true);
	m_inspAutoLenBtn->setFixedHeight(21);
	m_inspAutoLenBtn->setToolTip(tr("Open-ended recording: adopt exact played bars instead of cropping to a fixed length"));
	connect(m_inspAutoLenBtn, &QPushButton::clicked, this, [this](bool on) {
		if (!m_engine || m_selectedLoopId == 0) { return; }
		LoopSlotConfig cfg;
		if (m_engine->getLoopConfig(m_selectedLoopId, cfg))
		{
			cfg.autoLength = on;
			m_engine->updateLoopConfig(m_selectedLoopId, cfg);
		}
	});
	row1->addWidget(m_inspAutoLenBtn);

	auto addLenBtn = [&](const QString& txt, double beats, int steps) {
		auto* b = new QPushButton(txt, m_inspectorFrame);
		b->setFixedHeight(21);
		b->setStyleSheet(QStringLiteral("padding: 2px 6px;"));
		connect(b, &QPushButton::clicked, this, [this, beats, steps]() {
			if (!m_engine || m_selectedLoopId == 0) { return; }
			LoopSlotConfig cfg;
			if (m_engine->getLoopConfig(m_selectedLoopId, cfg))
			{
				cfg.autoLength = false;
				cfg.lengthBeats = beats;
				cfg.stepsPerCycle = steps;
				m_engine->updateLoopConfig(m_selectedLoopId, cfg);
			}
		});
		row1->addWidget(b);
	};
	addLenBtn(QStringLiteral("1b"), 4.0, 16);
	addLenBtn(QStringLiteral("2b"), 8.0, 16);
	addLenBtn(QStringLiteral("4b"), 16.0, 16);
	addLenBtn(QStringLiteral("8b"), 32.0, 16);
	addLenBtn(QStringLiteral("16b"), 64.0, 16);
	addLenBtn(QStringLiteral("7/16"), 1.75, 7);

	m_inspBarsSpin = new QSpinBox(m_inspectorFrame);
	m_inspBarsSpin->setRange(1, 64);
	m_inspBarsSpin->setValue(4);
	m_inspBarsSpin->setSuffix(QStringLiteral("b"));
	m_inspBarsSpin->setFixedWidth(54);
	m_inspBarsSpin->setToolTip(tr("Custom fixed loop length in bars (1–64 Bars)"));
	connect(m_inspBarsSpin, qOverload<int>(&QSpinBox::valueChanged), this, [this](int bars) {
		if (m_updatingUi || !m_engine || m_selectedLoopId == 0) { return; }
		LoopSlotConfig cfg;
		if (m_engine->getLoopConfig(m_selectedLoopId, cfg))
		{
			const int bpb = std::max(1, m_engine->beatsPerBar());
			cfg.autoLength = false;
			cfg.lengthBeats = static_cast<double>(bars * bpb);
			cfg.stepsPerCycle = std::clamp(bars * bpb * 4, 4, 64);
			m_engine->updateLoopConfig(m_selectedLoopId, cfg);
		}
	});
	row1->addWidget(m_inspBarsSpin);

	m_inspHalfBtn = new QPushButton(QStringLiteral("1/2x"), m_inspectorFrame);
	m_inspHalfBtn->setCheckable(true);
	m_inspHalfBtn->setFixedHeight(21);
	connect(m_inspHalfBtn, &QPushButton::clicked, this, [this](bool on) {
		if (!m_engine || m_selectedLoopId == 0) { return; }
		LoopSlotConfig cfg;
		if (m_engine->getLoopConfig(m_selectedLoopId, cfg))
		{
			cfg.speedRatio = on ? 0.5f : 1.0f;
			m_engine->updateLoopConfig(m_selectedLoopId, cfg);
		}
	});
	row1->addWidget(m_inspHalfBtn);

	m_inspDoubleBtn = new QPushButton(QStringLiteral("2x"), m_inspectorFrame);
	m_inspDoubleBtn->setCheckable(true);
	m_inspDoubleBtn->setFixedHeight(21);
	connect(m_inspDoubleBtn, &QPushButton::clicked, this, [this](bool on) {
		if (!m_engine || m_selectedLoopId == 0) { return; }
		LoopSlotConfig cfg;
		if (m_engine->getLoopConfig(m_selectedLoopId, cfg))
		{
			cfg.speedRatio = on ? 2.0f : 1.0f;
			m_engine->updateLoopConfig(m_selectedLoopId, cfg);
		}
	});
	row1->addWidget(m_inspDoubleBtn);

	m_inspRevBtn = new QPushButton(tr("Rev"), m_inspectorFrame);
	m_inspRevBtn->setCheckable(true);
	m_inspRevBtn->setFixedHeight(21);
	connect(m_inspRevBtn, &QPushButton::clicked, this, [this](bool on) {
		if (!m_engine || m_selectedLoopId == 0) { return; }
		LoopSlotConfig cfg;
		if (m_engine->getLoopConfig(m_selectedLoopId, cfg))
		{
			cfg.reversed = on;
			m_engine->updateLoopConfig(m_selectedLoopId, cfg);
		}
	});
	row1->addWidget(m_inspRevBtn);

	m_inspUndoBtn = new QPushButton(tr("Undo Layer"), m_inspectorFrame);
	m_inspUndoBtn->setFixedHeight(21);
	connect(m_inspUndoBtn, &QPushButton::clicked, this, [this]() {
		if (m_engine && m_selectedLoopId != 0) { m_engine->undoLastLayer(m_selectedLoopId); }
	});
	row1->addWidget(m_inspUndoBtn);
	row1->addStretch(1);
	inspVBox->addLayout(row1);

	auto* row2 = new QHBoxLayout();
	row2->setContentsMargins(0, 0, 0, 0);
	row2->setSpacing(5);

	// Non-destructive Phase Slip / Rotate + Master Sync controls
	row2->addWidget(new QLabel(tr("Phase:"), m_inspectorFrame));
	auto addPhaseBtn = [&](const QString& txt, double deltaBeats, const QString& tip) {
		auto* b = new QPushButton(txt, m_inspectorFrame);
		b->setFixedHeight(21);
		b->setStyleSheet(QStringLiteral("padding: 2px 6px;"));
		b->setToolTip(tip);
		connect(b, &QPushButton::clicked, this, [this, deltaBeats]() {
			if (m_engine && m_selectedLoopId != 0)
			{
				m_engine->nudgeLoopPhase(m_selectedLoopId, deltaBeats);
			}
		});
		row2->addWidget(b);
	};
	addPhaseBtn(tr("◀ Beat"), 1.0, tr("Shift loop audio/MIDI 1 beat earlier (moves start forward by 1 beat)"));
	addPhaseBtn(tr("◀ Step"), 0.25, tr("Shift loop audio/MIDI 1/16th step earlier"));

	m_inspPhaseReadoutBtn = new QPushButton(QStringLiteral("0.00b"), m_inspectorFrame);
	m_inspPhaseReadoutBtn->setFixedHeight(21);
	m_inspPhaseReadoutBtn->setToolTip(tr("Current circular phase offset (click to reset to 0)"));
	m_inspPhaseReadoutBtn->setStyleSheet(QStringLiteral(
		"QPushButton { background: #101622; color: #38BDF8; border: 1px solid #263449; padding: 2px 6px; font-weight: 700; }"));
	connect(m_inspPhaseReadoutBtn, &QPushButton::clicked, this, [this]() {
		if (m_engine && m_selectedLoopId != 0)
		{
			m_engine->setLoopPhaseOffset(m_selectedLoopId, 0.0);
		}
	});
	row2->addWidget(m_inspPhaseReadoutBtn);

	addPhaseBtn(tr("Step ▶"), -0.25, tr("Shift loop audio/MIDI 1/16th step later"));
	addPhaseBtn(tr("Beat ▶"), -1.0, tr("Shift loop audio/MIDI 1 beat later"));

	auto* syncPhaseBtn = new QPushButton(tr("Sync"), m_inspectorFrame);
	syncPhaseBtn->setFixedHeight(21);
	syncPhaseBtn->setToolTip(tr("Re-lock this loop's playhead directly to the master bar clock"));
	connect(syncPhaseBtn, &QPushButton::clicked, this, [this]() {
		if (m_engine && m_selectedLoopId != 0)
		{
			m_engine->syncLoopPhase(m_selectedLoopId);
		}
	});
	row2->addWidget(syncPhaseBtn);

	m_inspPolarBtn = new QPushButton(tr("Polar Sync"), m_inspectorFrame);
	m_inspPolarBtn->setCheckable(true);
	m_inspPolarBtn->setFixedHeight(21);
	m_inspPolarBtn->setToolTip(tr("Open interactive concentric Polar Layer Grid — drag any layer ring to align by step/beat/bar"));
	connect(m_inspPolarBtn, &QPushButton::toggled, this, [this](bool on) {
		if (m_polarDrawer)
		{
			m_polarDrawer->setVisible(on && !m_stageMode && m_selectedLoopId != 0);
		}
		if (on && m_polarGrid && m_engine && m_selectedLoopId != 0)
		{
			m_polarGrid->setTarget(m_engine.data(), m_selectedLoopId);
		}
	});
	row2->addWidget(m_inspPolarBtn);

	m_inspGateCheck = new QCheckBox(tr("Gate"), m_inspectorFrame);
	m_inspGateCheck->setToolTip(tr("Real-time Euclidean rhythmic gate"));
	connect(m_inspGateCheck, &QCheckBox::toggled, this, [this](bool on) {
		if (m_updatingUi || !m_engine || m_selectedLoopId == 0) { return; }
		LoopSlotConfig cfg;
		if (m_engine->getLoopConfig(m_selectedLoopId, cfg))
		{
			cfg.gateEnabled = on;
			m_engine->updateLoopConfig(m_selectedLoopId, cfg);
		}
	});
	row2->addWidget(m_inspGateCheck);

	m_inspGateSteps = new QSpinBox(m_inspectorFrame);
	m_inspGateSteps->setRange(2, 16);
	m_inspGateSteps->setFixedWidth(42);
	m_inspGateSteps->setToolTip(tr("Euclidean Gate steps"));
	connect(m_inspGateSteps, qOverload<int>(&QSpinBox::valueChanged), this, [this](int v) {
		if (m_updatingUi || !m_engine || m_selectedLoopId == 0) { return; }
		LoopSlotConfig cfg;
		if (m_engine->getLoopConfig(m_selectedLoopId, cfg))
		{
			cfg.gateSteps = v;
			cfg.gatePulses = std::min(cfg.gatePulses, v);
			m_engine->updateLoopConfig(m_selectedLoopId, cfg);
		}
	});
	row2->addWidget(m_inspGateSteps);

	m_inspGatePulses = new QSpinBox(m_inspectorFrame);
	m_inspGatePulses->setRange(1, 16);
	m_inspGatePulses->setFixedWidth(42);
	m_inspGatePulses->setToolTip(tr("Euclidean Gate active pulses"));
	connect(m_inspGatePulses, qOverload<int>(&QSpinBox::valueChanged), this, [this](int v) {
		if (m_updatingUi || !m_engine || m_selectedLoopId == 0) { return; }
		LoopSlotConfig cfg;
		if (m_engine->getLoopConfig(m_selectedLoopId, cfg))
		{
			cfg.gatePulses = std::min(v, cfg.gateSteps);
			m_engine->updateLoopConfig(m_selectedLoopId, cfg);
		}
	});
	row2->addWidget(m_inspGatePulses);

	row2->addStretch(1);

	m_inspExportBtn = new QPushButton(tr("Export to Song"), m_inspectorFrame);
	m_inspExportBtn->setFixedHeight(21);
	connect(m_inspExportBtn, &QPushButton::clicked, this, [this]() {
		if (m_engine && m_selectedLoopId != 0) { m_engine->exportLoopToSong(m_selectedLoopId, TimePos(0), false, 1); }
	});
	row2->addWidget(m_inspExportBtn);

	m_inspExportLanesBtn = new QPushButton(tr("Export Lanes"), m_inspectorFrame);
	m_inspExportLanesBtn->setFixedHeight(21);
	connect(m_inspExportLanesBtn, &QPushButton::clicked, this, [this]() {
		if (m_engine && m_selectedLoopId != 0) { m_engine->exportLoopToSong(m_selectedLoopId, TimePos(0), true, 1); }
	});
	row2->addWidget(m_inspExportLanesBtn);

	inspVBox->addLayout(row2);

	// Collapsible Concentric Polar Layer Grid drawer (interactive step/beat/bar layer alignment)
	m_polarDrawer = new QFrame(this);
	m_polarDrawer->setObjectName(QStringLiteral("loopPolarDrawer"));
	m_polarDrawer->setStyleSheet(QStringLiteral(
		"QFrame#loopPolarDrawer { background: #141A26; border: 1px solid #263449; border-radius: 6px; }"));
	auto* polarVBox = new QVBoxLayout(m_polarDrawer);
	polarVBox->setContentsMargins(8, 5, 8, 6);
	polarVBox->setSpacing(4);

	auto* polarHdr = new QHBoxLayout();
	polarHdr->setContentsMargins(0, 0, 0, 0);
	polarHdr->setSpacing(6);
	auto* polarTitle = new QLabel(tr("Polar Layer Grid — drag any ring clockwise/CCW to slip phase (Shift = fine step, Right-click = reset 0)"), m_polarDrawer);
	polarTitle->setStyleSheet(QStringLiteral("color: #94A3B8; font-size: 10px; font-weight: 600;"));
	polarHdr->addWidget(polarTitle, 1);

	polarHdr->addWidget(new QLabel(tr("Grid:"), m_polarDrawer));
	m_polarGranCombo = new QComboBox(m_polarDrawer);
	m_polarGranCombo->addItem(tr("Auto"), static_cast<int>(PolarGridGranularity::Auto));
	m_polarGranCombo->addItem(tr("Steps"), static_cast<int>(PolarGridGranularity::Step));
	m_polarGranCombo->addItem(tr("Beats"), static_cast<int>(PolarGridGranularity::Beat));
	m_polarGranCombo->addItem(tr("Bars"), static_cast<int>(PolarGridGranularity::Bar));
	m_polarGranCombo->setFixedHeight(20);
	connect(m_polarGranCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
		if (m_polarGrid)
		{
			m_polarGrid->setGranularity(static_cast<PolarGridGranularity>(m_polarGranCombo->itemData(idx).toInt()));
		}
	});
	polarHdr->addWidget(m_polarGranCombo);

	auto* polarCloseBtn = new QPushButton(QStringLiteral("×"), m_polarDrawer);
	polarCloseBtn->setFixedSize(20, 20);
	polarCloseBtn->setStyleSheet(QStringLiteral("QPushButton { padding: 0; font-size: 11px; }"));
	connect(polarCloseBtn, &QPushButton::clicked, this, [this]() {
		if (m_inspPolarBtn) { m_inspPolarBtn->setChecked(false); }
	});
	polarHdr->addWidget(polarCloseBtn);
	polarVBox->addLayout(polarHdr);

	m_polarGrid = new PolarLayerGridWidget(m_polarDrawer);
	polarVBox->addWidget(m_polarGrid);
	m_polarDrawer->hide();
	root->addWidget(m_polarDrawer);

	m_inspectorFrame->hide();
	root->addWidget(m_inspectorFrame);

	// Keep loop card routing dropdowns and Flow destination dropdown live-synced with Mixer & Song tracks
	if (Mixer* mixer = Engine::mixer())
	{
		connect(mixer, &Mixer::channelCreated, this, [this](int) { refreshRoutingCombos(); });
		connect(mixer, &Mixer::channelDeleted, this, [this](int) { refreshRoutingCombos(); });
		connect(mixer, &Mixer::channelsSwapped, this, [this](int, int) { refreshRoutingCombos(); });
	}
	if (Song* song = Engine::getSong())
	{
		connect(song, &Song::trackAdded, this, [this](Track*) {
			refreshRoutingCombos();
			refreshFlowTargets();
		});
		connect(song, &Song::trackRemoved, this, [this]() {
			refreshRoutingCombos();
			refreshFlowTargets();
		});
	}
	if (PatternStore* ps = Engine::patternStore())
	{
		connect(ps, &PatternStore::trackAdded, this, [this](Track*) { refreshRoutingCombos(); });
		connect(ps, &PatternStore::trackRemoved, this, [this]() { refreshRoutingCombos(); });
	}

	// Subscribe to shared 30 Hz visibility-aware UI animation clock
	if (auto* clock = UiAnimationClock::instance())
	{
		clock->subscribe(this, [this](uint64_t) { pollTelemetry(); }, 1, true);
	}

	setEngine(engine);
}

void LoopDeckView::setEngine(LoopDeckEngine* engine)
{
	if (m_engine)
	{
		disconnect(m_engine, nullptr, this, nullptr);
	}
	m_engine = engine;
	m_selectedLoopId = 0;

	if (m_engine)
	{
		connect(m_engine, &LoopDeckEngine::deckChanged, this, [this]() {
			rebuildDeck();
			if (m_engine && !m_engine->states().empty()) { rebuildStatesStrip(); }
		});
		connect(m_engine, &LoopDeckEngine::statesChanged, this, &LoopDeckView::rebuildStatesStrip);
		connect(m_engine, &LoopDeckEngine::momentaryChanged, this, [this](int, bool) { updateMomentaryButtonStyles(); });
		connect(m_engine, &LoopDeckEngine::midiLearnChanged, this, &LoopDeckView::updateMidiLearnBanner);
		connect(m_engine, &LoopDeckEngine::metronomeChanged, this, [this](bool) { updateMetronomeUi(); });
		connect(m_engine, &LoopDeckEngine::flowPreviewChanged, this, [this](bool) { updateFlowButtons(); });
		connect(m_engine, &LoopDeckEngine::loopStateChanged, this, [this](uint32_t) {
			pollTelemetry();
			refreshInspector();
			if (m_engine && !m_engine->states().empty()) { rebuildStatesStrip(); }
		});
		connect(m_engine, &LoopDeckEngine::printToSongChanged, this, [this](bool on) {
			m_updatingUi = true;
			if (m_printBtn) { m_printBtn->setChecked(on); }
			m_updatingUi = false;
		});
		connect(m_engine, &LoopDeckEngine::statusMessage, this, [this](const QString& msg) {
			if (!m_statusLabel) { return; }
			m_statusLabel->setText(msg);
			m_statusLabel->setVisible(!msg.isEmpty() && !m_stageMode);
		});
	}
	rebuildStatesStrip();
	updateMomentaryButtonStyles();
	updateMetronomeUi();
	updateFlowButtons();
	rebuildDeck();
}

int LoopDeckView::loopCardCount() const
{
	if (!m_cardsLayout) { return 0; }
	int cnt = 0;
	for (int i = 0; i < m_cardsLayout->count(); ++i)
	{
		if (QLayoutItem* it = m_cardsLayout->itemAt(i))
		{
			if (QWidget* w = it->widget(); w && w->property(kLoopCardProp).toBool()) { ++cnt; }
		}
	}
	return cnt;
}

void LoopDeckView::selectLoop(uint32_t loopId)
{
	if (m_selectedLoopId != loopId)
	{
		m_selectedLoopId = loopId;
		rebuildDeck();
		updateFlowButtons();
	}
}

QComboBox* LoopDeckView::routingComboForLoop(uint32_t loopId) const
{
	return m_routingCombos.value(loopId).data();
}

void LoopDeckView::setStageMode(bool on)
{
	if (m_stageMode == on) { return; }
	m_stageMode = on;

	m_updatingUi = true;
	if (m_stageBtn) { m_stageBtn->setChecked(on); }
	m_updatingUi = false;

	if (m_topBarFrame) { m_topBarFrame->setVisible(!on); }
	if (m_flowBarFrame) { m_flowBarFrame->setVisible(!on); }
	if (m_stageHeader) { m_stageHeader->setVisible(on); }
	if (m_statusLabel && on) { m_statusLabel->hide(); }
	if (m_inspectorFrame && on) { m_inspectorFrame->hide(); }
	if (m_polarDrawer && on) { m_polarDrawer->hide(); }
	if (on && m_engine && m_engine->isFlowPreviewPlaying()) { m_engine->stopFlowPreview(); }

	rebuildStatesStrip();
	updateMomentaryButtonStyles();
	updateMetronomeUi();
	rebuildDeck();
	pollTelemetry();
}

void LoopDeckView::setTunerEnabled(bool on)
{
	m_tunerEnabled = on;
	if (m_stageTunerBtn && m_stageTunerBtn->isChecked() != on)
	{
		m_stageTunerBtn->setChecked(on);
	}
	if (m_stageTunerLbl)
	{
		m_stageTunerLbl->setVisible(on && m_stageMode);
	}
	if (on && m_stageMode)
	{
		m_tunerPollTick = 2; // Force immediate tuner evaluation on next poll
		pollTelemetry();
	}
}

void LoopDeckView::showEvent(QShowEvent* event)
{
	QWidget::showEvent(event);
	// Auto-connect live audio capture and enable rolling buffer as soon as the user opens Loop Deck
	refreshInputDevices();
	refreshRoutingCombos();
	refreshFlowTargets();
	if (m_engine) { m_engine->setDeckOpen(true); }
	pollTelemetry();
}

void LoopDeckView::hideEvent(QHideEvent* event)
{
	if (m_engine)
	{
		if (m_engine->isFlowPreviewPlaying()) { m_engine->stopFlowPreview(); }
		if (m_engine->isMidiLearning()) { m_engine->cancelMidiLearn(); }
		if (m_engine->isMomentaryActive(LoopMomentaryModifier::Fill))
		{
			m_engine->setMomentaryModifier(LoopMomentaryModifier::Fill, false);
		}
		if (m_engine->isMomentaryActive(LoopMomentaryModifier::Wash))
		{
			m_engine->setMomentaryModifier(LoopMomentaryModifier::Wash, false);
		}
		if (m_engine->isMomentaryActive(LoopMomentaryModifier::TapeStop))
		{
			m_engine->setMomentaryModifier(LoopMomentaryModifier::TapeStop, false);
		}
		m_engine->setDeckOpen(false);
	}
	QWidget::hideEvent(event);
}

void LoopDeckView::rebuildDeck()
{
	if (!m_cardsLayout) { return; }

	m_ringWidgets.clear();
	m_routingCombos.clear();
	while (QLayoutItem* item = m_cardsLayout->takeAt(0))
	{
		if (QWidget* w = item->widget())
		{
			w->hide();
			w->deleteLater();
		}
		delete item;
	}

	if (!m_engine)
	{
		m_inspectorFrame->hide();
		if (m_polarDrawer) { m_polarDrawer->hide(); }
		m_cardsLayout->addStretch(1);
		refreshFlowTargets();
		return;
	}

	m_updatingUi = true;
	const int cIdx = m_clockCombo->findData(static_cast<int>(m_engine->clockMode()));
	if (cIdx >= 0) { m_clockCombo->setCurrentIndex(cIdx); }
	const int qIdx = m_quantCombo->findData(static_cast<int>(m_engine->quantizeMode()));
	if (qIdx >= 0) { m_quantCombo->setCurrentIndex(qIdx); }
	m_printBtn->setChecked(m_engine->isPrintToSongEnabled());
	m_updatingUi = false;
	updateCaptureModeButtons();

	const auto ids = m_engine->loopIds();
	if (ids.empty())
	{
		m_selectedLoopId = 0;
		auto* emptyCard = new QFrame(m_cardsContainer);
		emptyCard->setObjectName(QStringLiteral("loopDeckEmptyCard"));
		emptyCard->setStyleSheet(StudioTheme::emptyStateCardStyle(QLatin1String("loopDeckEmptyCard"), 8));
		emptyCard->setMinimumWidth(340);
		emptyCard->setMaximumWidth(480);

		auto* eb = new QVBoxLayout(emptyCard);
		eb->setContentsMargins(16, 14, 16, 14);
		eb->setSpacing(6);

		auto* ttl = new QLabel(tr("OpenLoops Loop Deck"), emptyCard);
		ttl->setStyleSheet(QStringLiteral("color: %1; font-size: 13px; font-weight: 700;").arg(StudioTheme::kTextPrimary));
		auto* desc = new QLabel(
			tr("Click \"+ Add Loop\" to create live Audio or MIDI loops.\n\n"
			   "• Click a circular Phase Ring to Record → Play → Overdub peelable layers.\n"
			   "• Use \"Commit -4b\" to capture what you just played retroactively.\n"
			   "• Toggle \"Print to Song\" or \"Export to Song\" to turn jams into standard editable clips."),
			emptyCard);
		desc->setWordWrap(true);
		desc->setStyleSheet(QStringLiteral("color: %1; font-size: 11px;").arg(StudioTheme::kTextMuted));
		eb->addWidget(ttl);
		eb->addWidget(desc);

		m_cardsLayout->addWidget(emptyCard);
		m_cardsLayout->addStretch(1);
		m_inspectorFrame->hide();
		if (m_polarDrawer) { m_polarDrawer->hide(); }
		m_lastMixerSignature = computeMixerSignature();
		refreshFlowTargets();
		updateMetronomeUi();
		updateFlowButtons();
		return;
	}

	if (std::find(ids.begin(), ids.end(), m_selectedLoopId) == ids.end())
	{
		m_selectedLoopId = ids.front();
	}

	for (uint32_t id : ids)
	{
		m_cardsLayout->addWidget(createLoopCard(id));
	}
	m_cardsLayout->addStretch(1);

	m_lastMixerSignature = computeMixerSignature();
	refreshFlowTargets();
	updateMetronomeUi();
	updateFlowButtons();
	refreshInspector();
	pollTelemetry();
}

QWidget* LoopDeckView::createLoopCard(uint32_t loopId)
{
	LoopSlotConfig cfg;
	m_engine->getLoopConfig(loopId, cfg);
	const bool isSelected = (loopId == m_selectedLoopId);

	auto* card = new QFrame(m_cardsContainer);
	card->setObjectName(QStringLiteral("loopCard"));
	card->setProperty(kLoopCardProp, true);
	card->setFixedWidth(m_stageMode ? 244 : 214);
	card->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);

	const QString accent = (cfg.kind == LoopKind::Audio)
		? QStringLiteral("#10B981")
		: ((cfg.kind == LoopKind::Pattern) ? QStringLiteral("#F59E0B") : QStringLiteral("#8B5CF6"));
	const QString borderCol = isSelected ? QStringLiteral("#38BDF8") : QStringLiteral("#293448");
	card->setStyleSheet(QStringLiteral(
		"QFrame#loopCard { background: #181E2B; border: 1px solid %1; border-top: 3px solid %2; border-radius: 6px; }")
		.arg(borderCol, accent));

	auto* vbox = new QVBoxLayout(card);
	vbox->setContentsMargins(8, 6, 8, 7);
	vbox->setSpacing(m_stageMode ? 8 : 5);

	// Header row: Name (click to select), Kind/Length badge, Remove × (hidden in Stage Mode)
	auto* hdr = new QHBoxLayout();
	hdr->setContentsMargins(0, 0, 0, 0);
	hdr->setSpacing(4);

	auto* nameBtn = new QPushButton(cfg.name, card);
	nameBtn->setStyleSheet(QStringLiteral(
		"QPushButton { background: transparent; border: none; color: #F1F5F9; font-size: %1px; font-weight: 700; text-align: left; padding: 0; }")
		.arg(m_stageMode ? 14 : 11));
	connect(nameBtn, &QPushButton::clicked, this, [this, loopId]() { selectLoop(loopId); });
	hdr->addWidget(nameBtn, 1);

	auto* lenBadge = new QLabel(formatCycleBadge(cfg.lengthBeats, m_engine->beatsPerBar()), card);
	lenBadge->setStyleSheet(QStringLiteral(
		"background: #101520; color: %1; border: 1px solid #283548; border-radius: 3px; padding: 1px 5px; font-size: %2px; font-weight: 700;")
		.arg(accent).arg(m_stageMode ? 11 : 9));
	hdr->addWidget(lenBadge);

	if (!m_stageMode)
	{
		auto* delBtn = new QPushButton(QStringLiteral("×"), card);
		delBtn->setFixedSize(18, 18);
		delBtn->setStyleSheet(QStringLiteral("padding: 0; font-size: 11px; color: #94A3B8;"));
		delBtn->setToolTip(tr("Remove loop card"));
		connect(delBtn, &QPushButton::clicked, this, [this, loopId]() {
			if (m_engine) { m_engine->removeLoop(loopId); }
		});
		hdr->addWidget(delBtn);
	}
	vbox->addLayout(hdr);

	// Target routing row (Studio mode only — stripped in Stage Mode for glanceability)
	if (!m_stageMode)
	{
		auto* targetCb = new QComboBox(card);
		targetCb->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
		targetCb->setMinimumContentsLength(6);
		targetCb->setMaximumHeight(20);
		if (cfg.kind == LoopKind::Audio)
		{
			if (auto* mixer = Engine::mixer())
			{
				const int numCh = mixer->numChannels();
				for (int ch = 0; ch < numCh; ++ch)
				{
					targetCb->addItem(QStringLiteral("Ch %1 · %2").arg(ch).arg(mixer->mixerChannel(ch)->m_name), ch);
				}
			}
			else
			{
				targetCb->addItem(QStringLiteral("Ch 0 · Master"), 0);
			}
			const int idx = targetCb->findData(cfg.mixerChannel);
			if (idx >= 0) { targetCb->setCurrentIndex(idx); }
			connect(targetCb, qOverload<int>(&QComboBox::currentIndexChanged), this, [this, loopId, targetCb](int idx) {
				if (!m_engine) { return; }
				LoopSlotConfig c;
				if (m_engine->getLoopConfig(loopId, c))
				{
					c.mixerChannel = targetCb->itemData(idx).toInt();
					m_engine->updateLoopConfig(loopId, c);
				}
			});
		}
		else if (cfg.kind == LoopKind::Pattern)
		{
			targetCb->addItem(tr("+ Add Pattern Layer..."), -1);
			const auto pats = LoopDeckEngine::availablePatternTracks();
			for (PatternTrack* pt : pats)
			{
				if (pt)
				{
					targetCb->addItem(pt->name(), pt->patternIndex());
				}
			}
			targetCb->setCurrentIndex(0);
			connect(targetCb, qOverload<int>(&QComboBox::currentIndexChanged), this, [this, loopId, targetCb](int idx) {
				if (!m_engine || idx <= 0) { return; }
				const int patIdx = targetCb->itemData(idx).toInt();
				if (PatternTrack* pt = PatternTrack::findPatternTrack(patIdx))
				{
					m_engine->addPatternLayer(loopId, pt);
				}
				targetCb->setCurrentIndex(0);
			});
		}
		else
		{
			targetCb->addItem(tr("(Select Instrument Track)"), QString());
			const auto insts = allInstrumentTracks();
			int selIdx = 0;
			for (InstrumentTrack* it : insts)
			{
				targetCb->addItem(it->name(), it->name());
				if (cfg.instrumentTrack == it || (!cfg.instrumentTrackName.isEmpty() && cfg.instrumentTrackName == it->name()))
				{
					selIdx = targetCb->count() - 1;
				}
			}
			targetCb->setCurrentIndex(selIdx);
			connect(targetCb, qOverload<int>(&QComboBox::currentIndexChanged), this, [this, loopId, targetCb](int idx) {
				if (!m_engine) { return; }
				const QString tName = targetCb->itemData(idx).toString();
				InstrumentTrack* found = nullptr;
				for (InstrumentTrack* it : allInstrumentTracks())
				{
					if (it->name() == tName) { found = it; break; }
				}
				LoopSlotConfig c;
				if (m_engine->getLoopConfig(loopId, c))
				{
					c.instrumentTrack = found;
					c.instrumentTrackName = tName;
					m_engine->updateLoopConfig(loopId, c);
				}
			});
		}
		m_routingCombos.insert(loopId, targetCb);
		vbox->addWidget(targetCb);
	}

	// Centerpiece: Circular Phase Ring (126px Studio, 180px Stage Mode)
	auto* ringRow = new QHBoxLayout();
	ringRow->setContentsMargins(0, 2, 0, 2);
	auto* ring = new PhaseRingWidget(card);
	ring->setRingDiameter(m_stageMode ? 180 : 126);
	ring->setLoopKind(cfg.kind);
	ring->setStepsPerCycle(cfg.stepsPerCycle);
	if (cfg.kind == LoopKind::Audio)
	{
		std::vector<AudioLoopLayer> layers;
		if (m_engine->getAudioLayers(loopId, layers) && !layers.empty())
		{
			ring->setAudioOverview(layers.front().overview);
		}
	}
	connect(ring, &PhaseRingWidget::primaryClicked, this, [this, loopId]() {
		m_selectedLoopId = loopId;
		if (!m_engine) { return; }
		if (m_engine->isMidiLearning())
		{
			m_engine->beginMidiLearn(LoopBindingTarget::LoopPrimaryPedal, loopId);
			return;
		}
		m_engine->triggerPrimaryAction(loopId);
	});
	connect(ring, &PhaseRingWidget::contextMenuRequested, this, [this, loopId](const QPoint& gp) {
		m_selectedLoopId = loopId;
		showCardContextMenu(loopId, gp);
	});
	connect(ring, &PhaseRingWidget::phaseOffsetDragged, this, [this, loopId](double frac) {
		if (!m_engine) { return; }
		LoopSlotConfig c;
		if (m_engine->getLoopConfig(loopId, c))
		{
			m_engine->setLoopPhaseOffset(loopId, frac * c.lengthBeats);
		}
	});
	m_ringWidgets.insert(loopId, ring);
	ringRow->addStretch(1);
	ringRow->addWidget(ring);
	ringRow->addStretch(1);
	vbox->addLayout(ringRow);

	// Peelable Overdub Layers stack (Studio mode only; Stage mode keeps focus on giant Phase Rings)
	if (!m_stageMode)
	{
		if (cfg.kind == LoopKind::Audio)
		{
			std::vector<AudioLoopLayer> layers;
			m_engine->getAudioLayers(loopId, layers);
			if (!layers.empty())
			{
				auto* layersBox = new QVBoxLayout();
				layersBox->setContentsMargins(0, 0, 0, 0);
				layersBox->setSpacing(3);
				for (const auto& layer : layers)
				{
					layersBox->addWidget(createLayerPill(loopId, layer));
				}
				vbox->addLayout(layersBox);
			}
		}
		else if (cfg.kind == LoopKind::Pattern)
		{
			std::vector<PatternLoopLayer> layers;
			m_engine->getPatternLayers(loopId, layers);
			if (!layers.empty())
			{
				auto* layersBox = new QVBoxLayout();
				layersBox->setContentsMargins(0, 0, 0, 0);
				layersBox->setSpacing(3);
				for (const auto& layer : layers)
				{
					layersBox->addWidget(createPatternLayerPill(loopId, layer));
				}
				vbox->addLayout(layersBox);
			}
		}
		else
		{
			std::vector<MidiLoopLayer> layers;
			m_engine->getMidiLayers(loopId, layers);
			if (!layers.empty())
			{
				auto* layersBox = new QVBoxLayout();
				layersBox->setContentsMargins(0, 0, 0, 0);
				layersBox->setSpacing(3);
				for (const auto& layer : layers)
				{
					layersBox->addWidget(createMidiLayerPill(loopId, layer));
				}
				vbox->addLayout(layersBox);
			}
		}
	}

	vbox->addStretch(1);

	// Clean 1-row footer: Mute, Stop (plus Commit in Studio mode)
	auto* foot = new QHBoxLayout();
	foot->setContentsMargins(0, 2, 0, 0);
	foot->setSpacing(4);

	auto* muteBtn = new QPushButton(tr("Mute"), card);
	muteBtn->setFixedHeight(m_stageMode ? 28 : 22);
	connect(muteBtn, &QPushButton::clicked, this, [this, loopId]() {
		if (!m_engine) { return; }
		if (m_engine->isMidiLearning())
		{
			m_engine->beginMidiLearn(LoopBindingTarget::LoopMute, loopId);
			return;
		}
		m_engine->toggleMute(loopId);
	});

	auto* stopBtn = new QPushButton(tr("Stop"), card);
	stopBtn->setFixedHeight(m_stageMode ? 28 : 22);
	connect(stopBtn, &QPushButton::clicked, this, [this, loopId]() {
		if (m_engine) { m_engine->stopLoop(loopId); }
	});

	foot->addWidget(muteBtn, m_stageMode ? 1 : 0);
	foot->addWidget(stopBtn, m_stageMode ? 1 : 0);

	if (!m_stageMode)
	{
		if (cfg.kind == LoopKind::Pattern)
		{
			auto* addPatBtn = new QPushButton(tr("+ Pat"), card);
			addPatBtn->setFixedHeight(22);
			addPatBtn->setToolTip(tr("Stack another live-linked Pattern from Pattern Editor into this loop"));
			auto* patMenu = new QMenu(addPatBtn);
			const auto pats = LoopDeckEngine::availablePatternTracks();
			for (PatternTrack* pt : pats)
			{
				if (pt)
				{
					patMenu->addAction(pt->name(), this, [this, loopId, patIdx = pt->patternIndex()]() {
						if (m_engine)
						{
							if (PatternTrack* found = PatternTrack::findPatternTrack(patIdx))
							{
								m_engine->addPatternLayer(loopId, found);
							}
						}
					});
				}
			}
			addPatBtn->setMenu(patMenu);
			foot->addWidget(addPatBtn, 1);
		}
		else
		{
			auto* commitBtn = new QPushButton(tr("Commit"), card);
			commitBtn->setFixedHeight(22);
			commitBtn->setToolTip(tr("Retrospective capture: commit the last 2 / 4 / 8 / 16 bars into this loop"));
			auto* commitMenu = new QMenu(commitBtn);
			for (double bars : {1.0, 2.0, 4.0, 8.0, 16.0})
			{
				commitMenu->addAction(tr("Commit last %1 bar(s)").arg(bars), this, [this, loopId, bars]() {
					if (m_engine) { m_engine->commitRetrospective(loopId, bars); }
				});
			}
			commitBtn->setMenu(commitMenu);
			foot->addWidget(commitBtn, 1);
		}
	}
	vbox->addLayout(foot);

	return card;
}

QWidget* LoopDeckView::createLayerPill(uint32_t loopId, const AudioLoopLayer& layer)
{
	auto* pill = new QFrame(m_cardsContainer);
	pill->setObjectName(QStringLiteral("loopLayerPill"));
	pill->setStyleSheet(QStringLiteral(
		"QFrame#loopLayerPill { background: %1; border: 1px solid #293548; border-radius: 4px; }")
		.arg(layer.muted ? QStringLiteral("#121620") : QStringLiteral("#1D2636")));

	auto* row = new QHBoxLayout(pill);
	row->setContentsMargins(5, 2, 4, 2);
	row->setSpacing(3);

	auto* muteDot = new QPushButton(layer.muted ? QStringLiteral("○") : QStringLiteral("●"), pill);
	muteDot->setFixedSize(16, 16);
	muteDot->setStyleSheet(QStringLiteral(
		"QPushButton { background: transparent; border: none; color: %1; padding: 0; font-size: 10px; }")
		.arg(layer.muted ? QStringLiteral("#475569") : QStringLiteral("#10B981")));
	muteDot->setToolTip(layer.muted ? tr("Unmute layer") : tr("Mute layer"));
	const uint32_t layerId = layer.id;
	connect(muteDot, &QPushButton::clicked, this, [this, loopId, layerId, nextMute = !layer.muted]() {
		if (m_engine) { m_engine->setLayerMuted(loopId, layerId, nextMute); }
	});

	QString labelTxt = layer.name;
	if (layer.reversed) { labelTxt += QStringLiteral(" ·R"); }
	if (layer.speedRatio < 0.75f) { labelTxt += QStringLiteral(" ·½x"); }
	else if (layer.speedRatio > 1.5f) { labelTxt += QStringLiteral(" ·2x"); }

	auto* nameLbl = new QLabel(labelTxt, pill);
	nameLbl->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
	nameLbl->setStyleSheet(QStringLiteral("color: %1; font-size: 10px; font-weight: 600;")
		.arg(layer.muted ? QStringLiteral("#64748B") : QStringLiteral("#E2E8F0")));

	auto* gainSlider = new QSlider(Qt::Horizontal, pill);
	gainSlider->setRange(0, 150);
	gainSlider->setValue(static_cast<int>(std::lround(layer.gain * 100.0f)));
	gainSlider->setFixedWidth(40);
	gainSlider->setToolTip(tr("Layer volume trim"));
	connect(gainSlider, &QSlider::valueChanged, this, [this, loopId, layerId](int v) {
		if (m_engine) { m_engine->setLayerGain(loopId, layerId, static_cast<float>(v) / 100.0f); }
	});

	auto* editBtn = new QPushButton(QStringLiteral("↗"), pill);
	editBtn->setFixedSize(16, 16);
	editBtn->setToolTip(tr("Open audio layer in Audio Editor (live write-back with Undo/Redo)"));
	editBtn->setStyleSheet(QStringLiteral(
		"QPushButton { background: transparent; border: none; color: #7DD3FC; padding: 0; font-weight: 700; }"
		"QPushButton:hover { color: #FFFFFF; }"));
	connect(editBtn, &QPushButton::clicked, this, [this, loopId, layerId]() {
		if (m_engine && getGUI() && getGUI()->mainWindow())
		{
			getGUI()->mainWindow()->showAudioToolsForLoopLayer(m_engine.data(), loopId, layerId);
		}
	});

	auto* menuBtn = new QPushButton(QStringLiteral("⋯"), pill);
	menuBtn->setFixedSize(16, 16);
	menuBtn->setStyleSheet(QStringLiteral(
		"QPushButton { background: transparent; border: none; color: #94A3B8; padding: 0; font-weight: 700; }"
		"QPushButton:hover { color: #FFFFFF; }"
		"QPushButton::menu-indicator { image: none; width: 0px; }"));
	auto* lMenu = new QMenu(menuBtn);
	lMenu->addAction(tr("Open in Audio Editor..."), this, [this, loopId, layerId]() {
		if (m_engine && getGUI() && getGUI()->mainWindow())
		{
			getGUI()->mainWindow()->showAudioToolsForLoopLayer(m_engine.data(), loopId, layerId);
		}
	});
	lMenu->addSeparator();
	lMenu->addAction(tr("Slip Layer Earlier (-1 Step)"), this, [this, loopId, layerId]() {
		if (m_engine) { m_engine->nudgeLayerPhase(loopId, layerId, 0.25); }
	});
	lMenu->addAction(tr("Slip Layer Later (+1 Step)"), this, [this, loopId, layerId]() {
		if (m_engine) { m_engine->nudgeLayerPhase(loopId, layerId, -0.25); }
	});
	lMenu->addAction(tr("Reset Layer Phase (0)"), this, [this, loopId, layerId]() {
		if (m_engine) { m_engine->setLayerPhaseOffset(loopId, layerId, 0.0); }
	});
	lMenu->addSeparator();
	lMenu->addAction(layer.reversed ? tr("Un-Reverse Layer") : tr("Reverse Layer"), this,
		[this, loopId, layerId, nextRev = !layer.reversed]() {
			if (m_engine) { m_engine->setLayerReversed(loopId, layerId, nextRev); }
		});
	lMenu->addAction(tr("Half Speed (1/2x)"), this, [this, loopId, layerId]() {
		if (m_engine) { m_engine->setLayerSpeed(loopId, layerId, 0.5f); }
	});
	lMenu->addAction(tr("Normal Speed (1x)"), this, [this, loopId, layerId]() {
		if (m_engine) { m_engine->setLayerSpeed(loopId, layerId, 1.0f); }
	});
	lMenu->addAction(tr("Double Speed (2x)"), this, [this, loopId, layerId]() {
		if (m_engine) { m_engine->setLayerSpeed(loopId, layerId, 2.0f); }
	});
	lMenu->addSeparator();
	populateMoveToLoopMenu(lMenu, loopId, layerId, LoopKind::Audio);
	lMenu->addAction(tr("Split Layer to Song Track"), this, [this, loopId, layerId]() {
		if (m_engine) { m_engine->exportLayerToSong(loopId, layerId, TimePos(0)); }
	});
	lMenu->addAction(tr("Delete Layer"), this, [this, loopId, layerId]() {
		if (m_engine) { m_engine->removeLayer(loopId, layerId); }
	});
	menuBtn->setMenu(lMenu);

	row->addWidget(muteDot);
	row->addWidget(nameLbl, 1);
	row->addWidget(gainSlider);
	row->addWidget(editBtn);
	row->addWidget(menuBtn);
	return pill;
}

void LoopDeckView::populateMoveToLoopMenu(QMenu* parentMenu, uint32_t srcLoopId, uint32_t layerId, LoopKind kind)
{
	if (!parentMenu || !m_engine) { return; }
	auto* moveMenu = parentMenu->addMenu(tr("Move Layer to Loop"));
	for (uint32_t dstId : m_engine->loopIds())
	{
		if (dstId == srcLoopId) { continue; }
		LoopSlotConfig dstCfg;
		if (m_engine->getLoopConfig(dstId, dstCfg) && dstCfg.kind == kind)
		{
			moveMenu->addAction(dstCfg.name, this, [this, srcLoopId, layerId, dstId]() {
				if (m_engine)
				{
					const uint32_t targetId = m_engine->moveLayerToLoop(srcLoopId, layerId, dstId);
					if (targetId != 0) { selectLoop(targetId); }
				}
			});
		}
	}
	if (!moveMenu->isEmpty()) { moveMenu->addSeparator(); }
	moveMenu->addAction(tr("+ New Loop"), this, [this, srcLoopId, layerId]() {
		if (m_engine)
		{
			const uint32_t targetId = m_engine->moveLayerToLoop(srcLoopId, layerId, 0);
			if (targetId != 0) { selectLoop(targetId); }
		}
	});
}

QWidget* LoopDeckView::createMidiLayerPill(uint32_t loopId, const MidiLoopLayer& layer)
{
	auto* pill = new QFrame(m_cardsContainer);
	pill->setObjectName(QStringLiteral("loopLayerPill"));
	pill->setStyleSheet(QStringLiteral(
		"QFrame#loopLayerPill { background: %1; border: 1px solid #293548; border-radius: 4px; }")
		.arg(layer.muted ? QStringLiteral("#121620") : QStringLiteral("#1E2238")));

	auto* row = new QHBoxLayout(pill);
	row->setContentsMargins(5, 2, 4, 2);
	row->setSpacing(4);

	const uint32_t layerId = layer.id;
	auto* muteDot = new QPushButton(layer.muted ? QStringLiteral("○") : QStringLiteral("●"), pill);
	muteDot->setFixedSize(16, 16);
	muteDot->setStyleSheet(QStringLiteral(
		"QPushButton { background: transparent; border: none; color: %1; padding: 0; font-size: 10px; }")
		.arg(layer.muted ? QStringLiteral("#475569") : QStringLiteral("#A78BFA")));
	connect(muteDot, &QPushButton::clicked, this, [this, loopId, layerId, nextMute = !layer.muted]() {
		if (m_engine) { m_engine->setLayerMuted(loopId, layerId, nextMute); }
	});

	auto* nameLbl = new QLabel(QStringLiteral("%1 (%2n)").arg(layer.name).arg(layer.notes.size()), pill);
	nameLbl->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
	nameLbl->setStyleSheet(QStringLiteral("color: %1; font-size: 10px; font-weight: 600;")
		.arg(layer.muted ? QStringLiteral("#64748B") : QStringLiteral("#E2E8F0")));

	auto* menuBtn = new QPushButton(QStringLiteral("⋯"), pill);
	menuBtn->setFixedSize(16, 16);
	menuBtn->setStyleSheet(QStringLiteral(
		"QPushButton { background: transparent; border: none; color: #94A3B8; padding: 0; font-weight: 700; }"
		"QPushButton:hover { color: #FFFFFF; }"
		"QPushButton::menu-indicator { image: none; width: 0px; }"));
	auto* lMenu = new QMenu(menuBtn);
	lMenu->addAction(tr("Slip Layer Earlier (-1 Step)"), this, [this, loopId, layerId]() {
		if (m_engine) { m_engine->nudgeLayerPhase(loopId, layerId, 0.25); }
	});
	lMenu->addAction(tr("Slip Layer Later (+1 Step)"), this, [this, loopId, layerId]() {
		if (m_engine) { m_engine->nudgeLayerPhase(loopId, layerId, -0.25); }
	});
	lMenu->addAction(tr("Reset Layer Phase (0)"), this, [this, loopId, layerId]() {
		if (m_engine) { m_engine->setLayerPhaseOffset(loopId, layerId, 0.0); }
	});
	lMenu->addSeparator();
	populateMoveToLoopMenu(lMenu, loopId, layerId, LoopKind::Midi);
	lMenu->addAction(tr("Export MIDI Layer to Song Editor"), this, [this, loopId, layerId]() {
		if (m_engine) { m_engine->exportLayerToSong(loopId, layerId, TimePos(0)); }
	});
	lMenu->addAction(tr("Delete Layer"), this, [this, loopId, layerId]() {
		if (m_engine) { m_engine->removeLayer(loopId, layerId); }
	});
	menuBtn->setMenu(lMenu);

	row->addWidget(muteDot);
	row->addWidget(nameLbl, 1);
	row->addWidget(menuBtn);
	return pill;
}

QWidget* LoopDeckView::createPatternLayerPill(uint32_t loopId, const PatternLoopLayer& layer)
{
	auto* pill = new QFrame(m_cardsContainer);
	pill->setObjectName(QStringLiteral("loopLayerPill"));
	pill->setStyleSheet(QStringLiteral(
		"QFrame#loopLayerPill { background: %1; border: 1px solid #3A3220; border-radius: 4px; }")
		.arg(layer.muted ? QStringLiteral("#121620") : QStringLiteral("#262015")));

	auto* row = new QHBoxLayout(pill);
	row->setContentsMargins(5, 2, 4, 2);
	row->setSpacing(4);

	const uint32_t layerId = layer.id;
	auto* muteDot = new QPushButton(layer.muted ? QStringLiteral("○") : QStringLiteral("●"), pill);
	muteDot->setFixedSize(16, 16);
	muteDot->setStyleSheet(QStringLiteral(
		"QPushButton { background: transparent; border: none; color: %1; padding: 0; font-size: 10px; }")
		.arg(layer.muted ? QStringLiteral("#475569") : QStringLiteral("#F59E0B")));
	connect(muteDot, &QPushButton::clicked, this, [this, loopId, layerId, nextMute = !layer.muted]() {
		if (m_engine) { m_engine->setLayerMuted(loopId, layerId, nextMute); }
	});

	const QString displayName = layer.patternTrack
		? layer.patternTrack->name()
		: tr("%1 (deleted)").arg(layer.name.isEmpty() ? layer.patternName : layer.name);
	auto* nameLbl = new QLabel(displayName, pill);
	nameLbl->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
	nameLbl->setStyleSheet(QStringLiteral("color: %1; font-size: 10px; font-weight: 600;")
		.arg((layer.muted || !layer.patternTrack) ? QStringLiteral("#64748B") : QStringLiteral("#FEF3C7")));

	auto* menuBtn = new QPushButton(QStringLiteral("⋯"), pill);
	menuBtn->setFixedSize(16, 16);
	menuBtn->setStyleSheet(QStringLiteral(
		"QPushButton { background: transparent; border: none; color: #94A3B8; padding: 0; font-weight: 700; }"
		"QPushButton:hover { color: #FFFFFF; }"
		"QPushButton::menu-indicator { image: none; width: 0px; }"));
	auto* lMenu = new QMenu(menuBtn);
	lMenu->addAction(tr("Slip Layer Earlier (-1 Step)"), this, [this, loopId, layerId]() {
		if (m_engine) { m_engine->nudgeLayerPhase(loopId, layerId, 0.25); }
	});
	lMenu->addAction(tr("Slip Layer Later (+1 Step)"), this, [this, loopId, layerId]() {
		if (m_engine) { m_engine->nudgeLayerPhase(loopId, layerId, -0.25); }
	});
	lMenu->addAction(tr("Reset Layer Phase (0)"), this, [this, loopId, layerId]() {
		if (m_engine) { m_engine->setLayerPhaseOffset(loopId, layerId, 0.0); }
	});
	lMenu->addSeparator();
	lMenu->addAction(tr("Export Pattern Loop to Song Editor"), this, [this, loopId]() {
		if (m_engine) { m_engine->exportLoopToSong(loopId, TimePos(0), false, 1); }
	});
	lMenu->addAction(tr("Remove Pattern Layer"), this, [this, loopId, layerId]() {
		if (m_engine) { m_engine->removeLayer(loopId, layerId); }
	});
	menuBtn->setMenu(lMenu);

	row->addWidget(muteDot);
	row->addWidget(nameLbl, 1);
	row->addWidget(menuBtn);
	return pill;
}

void LoopDeckView::showCardContextMenu(uint32_t loopId, const QPoint& globalPos)
{
	if (!m_engine) { return; }
	QMenu menu(this);
	menu.addAction(tr("Toggle Mute"), this, [this, loopId]() { m_engine->toggleMute(loopId); });
	menu.addAction(tr("Stop Loop"), this, [this, loopId]() { m_engine->stopLoop(loopId); });
	menu.addAction(tr("Sync Phase to Master Clock"), this, [this, loopId]() { m_engine->syncLoopPhase(loopId); });
	menu.addAction(tr("Reset Phase Offset (0)"), this, [this, loopId]() { m_engine->setLoopPhaseOffset(loopId, 0.0); });
	menu.addAction(tr("Undo Last Layer"), this, [this, loopId]() { m_engine->undoLastLayer(loopId); });
	menu.addAction(tr("Clear All Layers"), this, [this, loopId]() { m_engine->clearLoop(loopId); });
	menu.addSeparator();
	menu.addAction(tr("MIDI Learn Pedal (Tap / 2x-Stop / Hold-Undo)"), this, [this, loopId]() {
		m_engine->beginMidiLearn(LoopBindingTarget::LoopPrimaryPedal, loopId);
	});
	menu.addAction(tr("MIDI Learn Mute Switch"), this, [this, loopId]() {
		m_engine->beginMidiLearn(LoopBindingTarget::LoopMute, loopId);
	});
	menu.addSeparator();
	menu.addAction(tr("Commit Last 4 Bars (Retro)"), this, [this, loopId]() { m_engine->commitRetrospective(loopId, 4.0); });
	menu.addAction(tr("Export to Song Editor"), this, [this, loopId]() { m_engine->exportLoopToSong(loopId, TimePos(0), false, 1); });
	menu.addAction(tr("Export Layers as Take Lanes"), this, [this, loopId]() { m_engine->exportLoopToSong(loopId, TimePos(0), true, 1); });
	menu.exec(globalPos);
}

void LoopDeckView::rebuildStatesStrip()
{
	if (!m_statesRow) { return; }

	while (QLayoutItem* item = m_statesRow->takeAt(0))
	{
		if (QWidget* w = item->widget())
		{
			w->hide();
			w->deleteLater();
		}
		delete item;
	}

	auto* lbl = new QLabel(tr("States:"), m_statesBar);
	lbl->setStyleSheet(QStringLiteral("color: #64748B; font-size: %1px; font-weight: 700;")
		.arg(m_stageMode ? 12 : 10));
	m_statesRow->addWidget(lbl);

	uint32_t activeId = 0;
	QString activeName;
	bool activeDirty = false;

	if (m_engine)
	{
		activeId = m_engine->activeStateId();
		const uint32_t queuedId = m_engine->queuedStateId();
		activeDirty = (activeId != 0) && m_engine->isActiveStateDirty();
		const auto stList = m_engine->states();
		m_cachedStates = stList;

		for (const auto& st : stList)
		{
			const uint32_t stId = st.id;
			const bool isActive = (stId == activeId);
			const bool isQueued = (stId == queuedId);
			if (isActive) { activeName = st.name; }

			QString text = st.name;
			if (isQueued) { text = QStringLiteral("◌ %1").arg(st.name); }
			else if (isActive) { text = activeDirty ? QStringLiteral("● %1*").arg(st.name) : QStringLiteral("● %1").arg(st.name); }

			auto* btn = new QPushButton(text, m_statesBar);
			btn->setObjectName(QStringLiteral("loopStatePill"));
			btn->setFixedHeight(m_stageMode ? 30 : 22);
			btn->setContextMenuPolicy(Qt::CustomContextMenu);
			btn->setToolTip(tr("Click to recall · Virtual Pattern row is live-linked in Song Editor · Right-click for options"));
			if (isQueued)
			{
				btn->setStyleSheet(QStringLiteral(
					"QPushButton { background: #0C3654; color: #7DD3FC; border: 1px solid #38BDF8; font-size: %1px; font-weight: 700; padding: 2px 9px; }")
					.arg(m_stageMode ? 12 : 10));
			}
			else if (isActive)
			{
				btn->setStyleSheet(QStringLiteral(
					"QPushButton { background: %1; color: %2; border: 1px solid %3; font-size: %4px; font-weight: 700; padding: 2px 9px; }")
					.arg(activeDirty ? QStringLiteral("#3B2608") : QStringLiteral("#0F3528"),
						 activeDirty ? QStringLiteral("#FCD34D") : QStringLiteral("#34D399"),
						 activeDirty ? QStringLiteral("#F59E0B") : QStringLiteral("#10B981"))
					.arg(m_stageMode ? 12 : 10));
			}
			else
			{
				btn->setStyleSheet(QStringLiteral(
					"QPushButton { background: #1E2636; color: #CBD5E1; border: 1px solid #313E55; font-size: %1px; font-weight: 600; padding: 2px 9px; }"
					"QPushButton:hover { border-color: #38BDF8; color: #FFFFFF; }")
					.arg(m_stageMode ? 12 : 10));
			}

			connect(btn, &QPushButton::clicked, this, [this, stId]() {
				if (!m_engine) { return; }
				if (m_engine->isMidiLearning())
				{
					m_engine->beginMidiLearn(LoopBindingTarget::RecallState, stId);
					return;
				}
				if (Song* song = Engine::getSong(); song && song->isPlaying())
				{
					song->stop();
				}
				m_engine->recallState(stId);
			});
			connect(btn, &QWidget::customContextMenuRequested, this, [this, btn, stId](const QPoint& p) {
				showStateContextMenu(stId, btn->mapToGlobal(p));
			});
			m_statesRow->addWidget(btn);
		}
	}

	if (!m_stageMode)
	{
		if (activeId != 0 && !activeName.isEmpty())
		{
			auto* saveBtn = new QPushButton(tr("Save \"%1\"").arg(activeName), m_statesBar);
			saveBtn->setObjectName(QStringLiteral("saveActiveStateBtn"));
			saveBtn->setFixedHeight(22);
			saveBtn->setEnabled(activeDirty);
			saveBtn->setToolTip(activeDirty
				? tr("Save current loop mutes, layer toggles, and transforms into \"%1\" (updates its Song Editor Virtual Pattern live)").arg(activeName)
				: tr("\"%1\" already matches the current loops").arg(activeName));
			if (activeDirty)
			{
				saveBtn->setStyleSheet(QStringLiteral(
					"QPushButton { background: #92400E; color: #FEF3C7; border: 1px solid #F59E0B; font-size: 10px; font-weight: 800; padding: 2px 9px; }"
					"QPushButton:hover { background: #B45309; }"));
			}
			connect(saveBtn, &QPushButton::clicked, this, [this, activeId]() {
				if (m_engine) { m_engine->updateStateFromCurrent(activeId); }
			});
			m_statesRow->addWidget(saveBtn);
		}

		auto* addStBtn = new QPushButton(tr("+ New State"), m_statesBar);
		addStBtn->setFixedHeight(22);
		addStBtn->setToolTip(tr("Create a new named State (Intro / Verse / Chorus / Bridge) and add its Virtual Pattern row to the Song Editor"));
		connect(addStBtn, &QPushButton::clicked, this, [this]() {
			if (m_engine) { m_engine->captureState(); }
		});
		m_statesRow->addWidget(addStBtn);
	}
	m_statesRow->addStretch(1);
}

void LoopDeckView::showStateContextMenu(uint32_t stateId, const QPoint& globalPos)
{
	if (!m_engine) { return; }
	QMenu menu(this);
	menu.addAction(tr("Update State from Current Loops"), this, [this, stateId]() {
		m_engine->updateStateFromCurrent(stateId);
	});
	menu.addAction(tr("Rename State..."), this, [this, stateId]() {
		bool ok = false;
		const QString next = QInputDialog::getText(this, tr("Rename State"), tr("State name:"), QLineEdit::Normal, QString(), &ok);
		if (ok && !next.trimmed().isEmpty()) { m_engine->renameState(stateId, next.trimmed()); }
	});
	menu.addAction(tr("MIDI Learn Footswitch / Pad"), this, [this, stateId]() {
		m_engine->beginMidiLearn(LoopBindingTarget::RecallState, stateId);
	});
	menu.addSeparator();
	menu.addAction(tr("Stamp to Song Tracks (Unpacked 4 Bars)"), this, [this, stateId]() {
		m_engine->stampStateToSong(stateId, TimePos(0), 4);
	});
	menu.addAction(tr("Stamp to Song Tracks (Unpacked 8 Bars)"), this, [this, stateId]() {
		m_engine->stampStateToSong(stateId, TimePos(0), 8);
	});
	menu.addSeparator();
	menu.addAction(tr("Delete State"), this, [this, stateId]() {
		m_engine->removeState(stateId);
	});
	menu.exec(globalPos);
}

void LoopDeckView::updateMidiLearnBanner(bool active, const QString& label)
{
	m_updatingUi = true;
	if (m_midiLearnBtn) { m_midiLearnBtn->setChecked(active); }
	m_updatingUi = false;

	if (!m_midiLearnBanner || !m_midiLearnLabel) { return; }
	if (active)
	{
		m_midiLearnLabel->setText(
			tr("● MIDI Learn [%1] — Press a footswitch/CC/pad, or click another Loop Ring / State / FX to target it").arg(label));
		m_midiLearnBanner->show();
	}
	else
	{
		m_midiLearnBanner->hide();
	}
}

void LoopDeckView::updateCaptureModeButtons()
{
	const LoopCaptureMode active = m_engine ? m_engine->captureMode() : LoopCaptureMode::Live;
	const QString inactiveStyle = QStringLiteral(
		"QPushButton { background: transparent; color: #94A3B8; border: none;"
		"  border-radius: 3px; padding: 0 6px; font-family: monospace; font-size: 10px; font-weight: 700; }"
		"QPushButton:hover { background: #1B2436; color: #E2E8F0; }");
	const QString activeStyles[3] = {
		QStringLiteral(
			"QPushButton { background: #064E3B; color: #6EE7B7; border: 1px solid #10B981;"
			"  border-radius: 3px; padding: 0 6px; font-family: monospace; font-size: 10px; font-weight: 700; }"),
		QStringLiteral(
			"QPushButton { background: #3B1764; color: #D8B4FE; border: 1px solid #A855F7;"
			"  border-radius: 3px; padding: 0 6px; font-family: monospace; font-size: 10px; font-weight: 700; }"),
		QStringLiteral(
			"QPushButton { background: #1E3A5F; color: #E0F2FE; border: 1px solid #38BDF8;"
			"  border-radius: 3px; padding: 0 6px; font-family: monospace; font-size: 10px; font-weight: 700; }")
	};
	for (int i = 0; i < 3; ++i)
	{
		QPushButton* btn = m_captureModeBtns[static_cast<size_t>(i)];
		if (!btn) { continue; }
		const bool isActive = (static_cast<int>(active) == i);
		QSignalBlocker sb(btn);
		btn->setChecked(isActive);
		btn->setStyleSheet(isActive ? activeStyles[i] : inactiveStyle);
	}
}

void LoopDeckView::updateMomentaryButtonStyles()
{
	if (!m_engine) { return; }
	const int h = m_stageMode ? 30 : 22;
	const int fs = m_stageMode ? 12 : 10;

	auto styleBtn = [h, fs](QPushButton* b, bool on, const QString& activeBg, const QString& activeBorder) {
		if (!b) { return; }
		b->setFixedHeight(h);
		if (on)
		{
			b->setStyleSheet(QStringLiteral(
				"QPushButton { background: %1; color: #FFFFFF; border: 1px solid %2; font-size: %3px; font-weight: 800; padding: 2px 10px; }")
				.arg(activeBg, activeBorder).arg(fs));
		}
		else
		{
			b->setStyleSheet(QStringLiteral(
				"QPushButton { background: #1E2534; color: #CBD5E1; border: 1px solid #303B50; font-size: %1px; font-weight: 600; padding: 2px 10px; }"
				"QPushButton:hover { border-color: #38BDF8; color: #FFFFFF; }")
				.arg(fs));
		}
	};

	styleBtn(m_fillBtn, m_engine->isMomentaryActive(LoopMomentaryModifier::Fill), QStringLiteral("#92400E"), QStringLiteral("#F59E0B"));
	styleBtn(m_washBtn, m_engine->isMomentaryActive(LoopMomentaryModifier::Wash), QStringLiteral("#0C4A6E"), QStringLiteral("#38BDF8"));
	styleBtn(m_tapeStopBtn, m_engine->isMomentaryActive(LoopMomentaryModifier::TapeStop), QStringLiteral("#7F1D1D"), QStringLiteral("#EF4444"));
}

void LoopDeckView::refreshInspector()
{
	if (!m_inspectorFrame || !m_engine || m_selectedLoopId == 0 || m_stageMode)
	{
		if (m_inspectorFrame) { m_inspectorFrame->hide(); }
		if (m_polarDrawer) { m_polarDrawer->hide(); }
		return;
	}

	LoopSlotConfig cfg;
	if (!m_engine->getLoopConfig(m_selectedLoopId, cfg))
	{
		m_inspectorFrame->hide();
		if (m_polarDrawer) { m_polarDrawer->hide(); }
		return;
	}

	m_updatingUi = true;
	const int bpb = std::max(1, m_engine->beatsPerBar());
	m_inspTitle->setText(QStringLiteral("%1 · %2").arg(cfg.name, formatCycleBadge(cfg.lengthBeats, bpb)));
	if (m_inspAutoLenBtn) { m_inspAutoLenBtn->setChecked(cfg.autoLength); }
	if (m_inspBarsSpin && !m_inspBarsSpin->hasFocus())
	{
		const int barsVal = std::clamp(static_cast<int>(std::lround(cfg.lengthBeats / static_cast<double>(bpb))), 1, 64);
		m_inspBarsSpin->setValue(barsVal);
	}
	if (m_inspPhaseReadoutBtn)
	{
		const double off = cfg.phaseOffsetBeats;
		const QString pTxt = (off < 0.005)
			? QStringLiteral("0.00b")
			: QStringLiteral("%1b").arg(off, 0, 'f', 2);
		m_inspPhaseReadoutBtn->setText(pTxt);
	}
	m_inspHalfBtn->setChecked(cfg.speedRatio < 0.75f);
	m_inspDoubleBtn->setChecked(cfg.speedRatio > 1.5f);
	m_inspRevBtn->setChecked(cfg.reversed);
	m_inspGateCheck->setChecked(cfg.gateEnabled);
	m_inspGateSteps->setValue(cfg.gateSteps);
	m_inspGatePulses->setMaximum(cfg.gateSteps);
	m_inspGatePulses->setValue(cfg.gatePulses);

	const bool isAudio = (cfg.kind == LoopKind::Audio);
	m_inspRevBtn->setVisible(isAudio);
	m_inspGateCheck->setVisible(isAudio);
	m_inspGateSteps->setVisible(isAudio);
	m_inspGatePulses->setVisible(isAudio);
	m_inspExportLanesBtn->setVisible(isAudio);
	m_updatingUi = false;

	m_inspectorFrame->show();
	if (m_polarDrawer && m_inspPolarBtn)
	{
		const bool showPolar = m_inspPolarBtn->isChecked() && !m_stageMode;
		m_polarDrawer->setVisible(showPolar);
		if (m_polarGrid)
		{
			m_polarGrid->setTarget(m_engine.data(), m_selectedLoopId);
		}
	}
}

QString LoopDeckView::computeMixerSignature() const
{
	QString sig;
	if (Mixer* mixer = Engine::mixer())
	{
		const int numCh = mixer->numChannels();
		sig.reserve(numCh * 16 + 128);
		for (int ch = 0; ch < numCh; ++ch)
		{
			sig += QString::number(ch);
			sig += QLatin1Char(':');
			sig += mixer->mixerChannel(ch)->m_name;
			sig += QLatin1Char('|');
		}
	}
	sig += QLatin1Char('#');
	if (Song* song = Engine::getSong())
	{
		for (Track* t : song->tracks())
		{
			if (!t) { continue; }
			if (t->type() == Track::Type::Sample || t->type() == Track::Type::Instrument)
			{
				sig += QString::number(reinterpret_cast<quintptr>(t), 16);
				sig += QLatin1Char(':');
				sig += t->name();
				sig += QLatin1Char('|');
			}
		}
	}
	sig += QLatin1Char('@');
	if (PatternStore* ps = Engine::patternStore())
	{
		for (Track* t : ps->tracks())
		{
			if (t && t->type() == Track::Type::Instrument)
			{
				sig += QString::number(reinterpret_cast<quintptr>(t), 16);
				sig += QLatin1Char(':');
				sig += t->name();
				sig += QLatin1Char('|');
			}
		}
	}
	return sig;
}

void LoopDeckView::refreshRoutingCombos()
{
	m_lastMixerSignature = computeMixerSignature();
	if (!m_engine || m_routingCombos.isEmpty()) { return; }

	const auto insts = allInstrumentTracks();
	Mixer* mixer = Engine::mixer();

	for (auto it = m_routingCombos.begin(); it != m_routingCombos.end(); ++it)
	{
		QComboBox* cb = it.value().data();
		if (!cb) { continue; }
		LoopSlotConfig cfg;
		if (!m_engine->getLoopConfig(it.key(), cfg)) { continue; }

		QSignalBlocker blocker(cb);
		cb->clear();
		if (cfg.kind == LoopKind::Audio)
		{
			if (mixer)
			{
				const int numCh = mixer->numChannels();
				for (int ch = 0; ch < numCh; ++ch)
				{
					cb->addItem(QStringLiteral("Ch %1 · %2").arg(ch).arg(mixer->mixerChannel(ch)->m_name), ch);
				}
			}
			else
			{
				cb->addItem(QStringLiteral("Ch 0 · Master"), 0);
			}
			const int idx = cb->findData(cfg.mixerChannel);
			cb->setCurrentIndex(idx >= 0 ? idx : 0);
		}
		else
		{
			cb->addItem(tr("(Select Instrument Track)"), QString());
			int selIdx = 0;
			for (InstrumentTrack* inst : insts)
			{
				cb->addItem(inst->name(), inst->name());
				if (cfg.instrumentTrack == inst || (!cfg.instrumentTrackName.isEmpty() && cfg.instrumentTrackName == inst->name()))
				{
					selIdx = cb->count() - 1;
				}
			}
			cb->setCurrentIndex(selIdx);
		}
	}
}

void LoopDeckView::refreshFlowTargets()
{
	if (!m_flowTargetCombo) { return; }
	const QString prevData = m_flowTargetCombo->currentData().toString();
	QSignalBlocker blocker(m_flowTargetCombo);
	m_flowTargetCombo->clear();

	m_flowTargetCombo->addItem(tr("→ New Loop"), QStringLiteral("new_loop"));
	if (m_engine)
	{
		for (uint32_t id : m_engine->loopIds())
		{
			LoopSlotConfig cfg;
			if (m_engine->getLoopConfig(id, cfg))
			{
				m_flowTargetCombo->addItem(
					tr("→ Layer: %1").arg(cfg.name),
					QStringLiteral("loop:%1").arg(id));
			}
		}
	}
	m_flowTargetCombo->addItem(tr("→ New Song Track"), QStringLiteral("new_song"));
	if (Song* song = Engine::getSong())
	{
		for (Track* t : song->tracks())
		{
			if (!t) { continue; }
			if (t->type() == Track::Type::Sample || t->type() == Track::Type::Instrument)
			{
				const QString kindTag = (t->type() == Track::Type::Sample) ? tr("Audio") : tr("MIDI");
				m_flowTargetCombo->addItem(
					tr("→ Song: %1 (%2)").arg(t->name(), kindTag),
					QStringLiteral("song:%1").arg(reinterpret_cast<quintptr>(t)));
			}
		}
	}

	const int prevIdx = prevData.isEmpty() ? -1 : m_flowTargetCombo->findData(prevData);
	if (prevIdx >= 0)
	{
		m_flowTargetCombo->setCurrentIndex(prevIdx);
	}
	else if (m_selectedLoopId != 0)
	{
		// Keep "→ New Loop" as clean default unless user previously picked a specific target
		m_flowTargetCombo->setCurrentIndex(0);
	}
}

void LoopDeckView::updateMetronomeUi()
{
	if (!m_engine) { return; }
	const bool running = m_engine->isRunning();
	const bool clickOn = m_engine->isMetronomeEnabled();

	m_updatingUi = true;
	if (m_playPauseBtn)
	{
		m_playPauseBtn->setChecked(running);
		m_playPauseBtn->setText(running ? QStringLiteral("❚❚") : QStringLiteral("▶"));
	}
	if (m_metronomeBtn)
	{
		m_metronomeBtn->setChecked(clickOn);
		if (clickOn)
		{
			m_metronomeBtn->setStyleSheet(QStringLiteral(
				"QPushButton { background: #0E3A4D; border-color: #38BDF8; color: #E0F2FE; font-weight: 800; }"));
		}
		else
		{
			m_metronomeBtn->setStyleSheet(QString());
		}
	}
	if (m_stageClickBtn)
	{
		m_stageClickBtn->setChecked(clickOn);
	}
	m_updatingUi = false;
}

void LoopDeckView::updateFlowButtons()
{
	const bool hasSel = m_flowRibbon && m_flowRibbon->hasSelection();
	const bool frozen = m_flowRibbon && m_flowRibbon->isFrozen();
	const bool previewing = m_engine && m_engine->isFlowPreviewPlaying();

	if (m_flowPreviewBtn)
	{
		QSignalBlocker b(m_flowPreviewBtn);
		m_flowPreviewBtn->setEnabled(hasSel);
		m_flowPreviewBtn->setChecked(previewing && hasSel);
		m_flowPreviewBtn->setText(previewing ? tr("■ Stop") : tr("▶ Preview"));
	}
	if (m_flowExtractBtn) { m_flowExtractBtn->setEnabled(hasSel); }
	if (m_flowClearSelBtn) { m_flowClearSelBtn->setEnabled(hasSel); }
	if (m_flowStatusBadge)
	{
		if (frozen)
		{
			m_flowStatusBadge->setText(previewing ? tr("▶ PREVIEWING") : tr("❄ FLOW FROZEN"));
			m_flowStatusBadge->setStyleSheet(QStringLiteral(
				"background: #0C3654; color: #7DD3FC; border: 1px solid #38BDF8; border-radius: 4px;"
				"padding: 2px 7px; font-size: 10px; font-weight: 800;"));
		}
		else
		{
			m_flowStatusBadge->setText(tr("● FLOW LIVE"));
			m_flowStatusBadge->setStyleSheet(QStringLiteral(
				"background: #102A22; color: #34D399; border: 1px solid #1E5A46; border-radius: 4px;"
				"padding: 2px 7px; font-size: 10px; font-weight: 800;"));
		}
	}
}

void LoopDeckView::refreshInputDevices()
{
	if (!m_inputDeviceCombo) { return; }
	QSignalBlocker b(m_inputDeviceCombo);
	m_inputDeviceCombo->clear();

	AudioEngine* ae = Engine::audioEngine();
	AudioDevice* dev = ae ? ae->audioDev() : nullptr;
	if (!ae || !dev)
	{
		m_inputDeviceCombo->addItem(tr("No Input"), QString());
		m_inputDeviceCombo->setEnabled(false);
		return;
	}

	// Auto-connect capture stream so audio flows into Loop Deck without needing to open Audio Recorder first
	if (!dev->supportsCapture())
	{
		dev->ensureCaptureReady();
	}
	if (AudioRecorder* rec = ae->audioRecorder(); rec && !rec->isRetroCaptureEnabled())
	{
		rec->setRetroCaptureEnabled(true);
	}

	const QStringList devices = dev->availableCaptureDevices();
	const bool capReady = dev->supportsCapture();
	m_inputDeviceCombo->setEnabled(capReady || !devices.isEmpty());
	m_inputDeviceCombo->addItem(capReady ? tr("Default Input") : tr("Input Offline"), QString());
	const QString currentDev = dev->currentCaptureDevice();
	int activeIdx = 0;
	for (const QString& d : devices)
	{
		m_inputDeviceCombo->addItem(d, d);
		if (!currentDev.isEmpty() && d == currentDev)
		{
			activeIdx = m_inputDeviceCombo->count() - 1;
		}
	}
	m_inputDeviceCombo->setCurrentIndex(activeIdx);
}

void LoopDeckView::onInputDeviceChanged(int index)
{
	if (!m_inputDeviceCombo || index < 0) { return; }
	AudioEngine* ae = Engine::audioEngine();
	AudioDevice* dev = ae ? ae->audioDev() : nullptr;
	if (!dev) { return; }
	const QString devName = m_inputDeviceCombo->itemData(index).toString();
	QString err;
	if (!dev->setCaptureDevice(devName, &err) && !err.isEmpty() && m_statusLabel)
	{
		m_statusLabel->setText(tr("Input error: %1").arg(err));
		m_statusLabel->setVisible(!m_stageMode);
	}
}

void LoopDeckView::onTapTempoClicked()
{
	if (!m_engine) { return; }
	if (!m_tapTimer.isValid()) { m_tapTimer.start(); }
	const qint64 nowMs = m_tapTimer.elapsed();

	if (!m_tapTimestamps.empty() && (nowMs - m_tapTimestamps.back()) > 2000)
	{
		m_tapTimestamps.clear();
	}
	m_tapTimestamps.push_back(nowMs);
	if (m_tapTimestamps.size() > 5)
	{
		m_tapTimestamps.erase(m_tapTimestamps.begin());
	}

	if (m_tapTimestamps.size() >= 2)
	{
		double sumMs = 0.0;
		for (size_t i = 1; i < m_tapTimestamps.size(); ++i)
		{
			sumMs += static_cast<double>(m_tapTimestamps[i] - m_tapTimestamps[i - 1]);
		}
		const double avgMs = sumMs / static_cast<double>(m_tapTimestamps.size() - 1);
		if (avgMs > 150.0 && avgMs < 2000.0)
		{
			const double bpm = std::clamp(60000.0 / avgMs, 30.0, 300.0);
			m_engine->setTempoBpm(bpm);
			if (m_bpmSpin)
			{
				m_updatingUi = true;
				m_bpmSpin->setValue(static_cast<int>(std::lround(bpm)));
				m_updatingUi = false;
			}
		}
	}
}

void LoopDeckView::onFlowFreezeToggled(bool frozen)
{
	if (!m_flowRibbon || !m_engine) { return; }
	if (frozen)
	{
		const double bars = m_flowRibbon ? m_flowRibbon->windowBars() : 64.0;
		const FlowSnapshot snap = m_engine->captureFlowSnapshot(bars);
		m_flowRibbon->setFrozenSnapshot(snap);
	}
	else
	{
		m_engine->stopFlowPreview();
		m_flowRibbon->unfreeze();
	}
	updateFlowButtons();
}

void LoopDeckView::onFlowPreviewToggled(bool on)
{
	if (!m_engine || !m_flowRibbon) { return; }
	if (on && m_flowRibbon->hasSelection())
	{
		const FlowSnapshot& snap = m_flowRibbon->frozenSnapshot();
		const int kindMode = m_flowKindCombo ? m_flowKindCombo->currentData().toInt() : -1;
		if (!m_engine->startFlowPreview(snap, m_flowRibbon->selectionStartBeat(), m_flowRibbon->selectionEndBeat(), kindMode))
		{
			updateFlowButtons();
		}
	}
	else
	{
		m_engine->stopFlowPreview();
	}
	updateFlowButtons();
}

void LoopDeckView::onExtractFlow()
{
	if (!m_engine || !m_flowRibbon || !m_flowRibbon->hasSelection()) { return; }
	const FlowSnapshot& snap = m_flowRibbon->frozenSnapshot();
	if (!snap.valid()) { return; }

	m_engine->stopFlowPreview();
	const double s0 = m_flowRibbon->selectionStartBeat();
	const double s1 = m_flowRibbon->selectionEndBeat();
	const int kindMode = m_flowKindCombo ? m_flowKindCombo->currentData().toInt() : -1;
	const bool alignAsPlayed = !m_flowAlignBtn || m_flowAlignBtn->isChecked();
	const uint32_t taggedStateId = m_flowRibbon->selectedTagStateId();
	const QString target = m_flowTargetCombo ? m_flowTargetCombo->currentData().toString() : QStringLiteral("new_loop");

	if (target.startsWith(QStringLiteral("loop:")))
	{
		const uint32_t dstLoopId = target.mid(5).toUInt();
		if (dstLoopId != 0)
		{
			if (m_engine->extractFlowToLoopLayer(dstLoopId, snap, s0, s1, alignAsPlayed, taggedStateId))
			{
				selectLoop(dstLoopId);
			}
		}
		return;
	}

	if (target == QStringLiteral("new_song"))
	{
		m_engine->extractFlowToSongTrack(snap, s0, s1, kindMode, nullptr, alignAsPlayed);
		refreshFlowTargets();
		return;
	}

	if (target.startsWith(QStringLiteral("song:")))
	{
		const quintptr rawPtr = target.mid(5).toULongLong();
		Track* foundTrack = nullptr;
		if (Song* song = Engine::getSong())
		{
			for (Track* t : song->tracks())
			{
				if (reinterpret_cast<quintptr>(t) == rawPtr)
				{
					foundTrack = t;
					break;
				}
			}
		}
		m_engine->extractFlowToSongTrack(snap, s0, s1, kindMode, foundTrack, alignAsPlayed);
		return;
	}

	// Default: "new_loop"
	const uint32_t newId = m_engine->extractFlowToNewLoop(snap, s0, s1, kindMode, QString(), alignAsPlayed);
	if (newId != 0)
	{
		selectLoop(newId);
	}
}

void LoopDeckView::pollTelemetry()
{
	if (!m_engine) { return; }

	// Catch mixer channel & Song/Pattern track renames / structural updates automatically
	if (!m_stageMode)
	{
		const QString curSig = computeMixerSignature();
		if (curSig != m_lastMixerSignature)
		{
			refreshRoutingCombos();
			refreshFlowTargets();
		}
	}

	const int bpm = static_cast<int>(std::lround(m_engine->tempoBpm()));
	if (m_bpmSpin && !m_bpmSpin->hasFocus() && m_bpmSpin->value() != bpm)
	{
		m_updatingUi = true;
		m_bpmSpin->setValue(bpm);
		m_updatingUi = false;
	}
	if (m_playPauseBtn && m_playPauseBtn->isChecked() != m_engine->isRunning())
	{
		updateMetronomeUi();
	}

	// Update visual beat pulse dots (● ○ ○ ○)
	const int bpb = std::max(1, m_engine->beatsPerBar());
	const int curBeat = std::clamp(m_engine->currentBeatInBar(), 0, bpb - 1);
	const float flash = m_engine->beatFlash();
	if (m_beatPulseLabel && !m_stageMode)
	{
		QString dots;
		for (int i = 0; i < bpb; ++i)
		{
			if (i > 0) { dots += QLatin1Char(' '); }
			dots += (i == curBeat && m_engine->isRunning()) ? QStringLiteral("●") : QStringLiteral("○");
		}
		const QLatin1String col = (!m_engine->isRunning())
			? StudioTheme::kBorderMuted
			: (curBeat == 0
				? (flash > 0.35f ? StudioTheme::kAccentSky : StudioTheme::kAccentSkyDark)
				: (flash > 0.35f ? StudioTheme::kAccentEmerald : StudioTheme::kAccentEmeraldDark));
		if (m_beatPulseLabel->text() != dots)
		{
			m_beatPulseLabel->setText(dots);
		}
		StudioTheme::setStyleSheetIfChanged(
			m_beatPulseLabel,
			StudioTheme::pillBadgeStyle(StudioTheme::kBgPanel, col, StudioTheme::kBorderSubtle, 4, 11, 2, 6, 700));
	}

	AudioRecorder* rec = (Engine::audioEngine()) ? Engine::audioEngine()->audioRecorder() : nullptr;
	if (rec && m_retroBadge)
	{
		const double sec = rec->retroAvailableSeconds();
		m_retroBadge->setText(sec >= 100.0
			? tr("● Retro %1s").arg(static_cast<int>(std::lround(sec)))
			: tr("● Retro %1s").arg(sec, 0, 'f', 1));
	}

	// Update Live Flow Ribbon waveform peaks, MIDI notes & Song State tag spans, or Preview playhead when frozen
	if (m_flowRibbon && !m_stageMode)
	{
		if (!m_flowRibbon->isFrozen())
		{
			const double winBars = m_flowRibbon->windowBars();
			const double winBeats = winBars * static_cast<double>(bpb);
			double winEndBeat = m_engine->masterBeat();
			auto midiNotes = m_engine->recentFlowMidiNotes(winBeats, &winEndBeat);

			std::vector<float> audioPeaks;
			std::vector<FlowTagSpan> tagSpans;
			int64_t winStartFrame = 0;
			int64_t winEndFrame = 0;
			if (rec)
			{
				const sample_rate_t sr = (Engine::audioEngine() && Engine::audioEngine()->inputSampleRate() > 0)
					? Engine::audioEngine()->inputSampleRate()
					: 48000;
				const double winSec = (winBeats / std::max(20.0, static_cast<double>(bpm))) * 60.0;
				const f_cnt_t winFrames = std::max<f_cnt_t>(
					256, static_cast<f_cnt_t>(std::llround(winSec * static_cast<double>(sr))));
				uint64_t endPosU = 0;
				rec->computeRetrospectivePeaks(audioPeaks, 260, winFrames, nullptr, &endPosU);
				winEndFrame = static_cast<int64_t>(endPosU);
				winStartFrame = winEndFrame - static_cast<int64_t>(winFrames);
				if (endPosU > 0)
				{
					const uint64_t queryStart = static_cast<uint64_t>(std::max<int64_t>(0, winStartFrame));
					tagSpans = rec->snapshotFlowTagSpans(queryStart, endPosU);
				}
			}
			m_flowRibbon->updateLiveData(std::move(audioPeaks), std::move(midiNotes), winEndBeat, bpb);
			m_flowRibbon->setTagSpans(std::move(tagSpans), winStartFrame, winEndFrame);
		}
		else
		{
			m_flowRibbon->setPreviewPlayhead(m_engine->isFlowPreviewPlaying(), m_engine->flowPreviewPhase());
		}
	}

	for (auto it = m_ringWidgets.begin(); it != m_ringWidgets.end(); ++it)
	{
		if (PhaseRingWidget* ring = it.value().data())
		{
			ring->updateTelemetry(m_engine->telemetry(it.key()));
		}
	}

	if (m_polarGrid && m_polarDrawer && m_polarDrawer->isVisible() && m_selectedLoopId != 0)
	{
		const auto tel = m_engine->telemetry(m_selectedLoopId);
		m_polarGrid->setPlayheadPhase(tel.phase);
	}

	// Stage Mode giant Bar/Beat counter, Active/Next Queued State, and Silent Pitch Tuner
	if (m_stageMode)
	{
		const double mBeat = std::max(0.0, m_engine->masterBeat());
		const int barNum = static_cast<int>(std::floor(mBeat / static_cast<double>(bpb))) + 1;
		const int beatInBar = (static_cast<int>(std::floor(mBeat)) % bpb) + 1;
		if (m_stageBarBeatLbl)
		{
			const QString barTxt = QStringLiteral("BAR %1 · BEAT %2")
				.arg(barNum, 2, 10, QLatin1Char('0')).arg(beatInBar);
			if (m_stageBarBeatLbl->text() != barTxt) { m_stageBarBeatLbl->setText(barTxt); }
		}
		if (m_stageBpmLbl)
		{
			const QString bpmTxt = QStringLiteral("%1 BPM").arg(bpm);
			if (m_stageBpmLbl->text() != bpmTxt) { m_stageBpmLbl->setText(bpmTxt); }
		}
		if (m_stageStateLbl)
		{
			const uint32_t actId = m_engine->activeStateId();
			const uint32_t qId = m_engine->queuedStateId();
			QString actName;
			QString qName;
			for (const auto& st : m_cachedStates)
			{
				if (st.id == actId) { actName = st.name; }
				if (st.id == qId) { qName = st.name; }
			}
			if (!qName.isEmpty())
			{
				const QString nextTxt = QStringLiteral("NEXT: %1 >%2b")
					.arg(qName.toUpper()).arg(m_engine->beatsUntilQueuedState(), 0, 'f', 1);
				if (m_stageStateLbl->text() != nextTxt) { m_stageStateLbl->setText(nextTxt); }
				StudioTheme::setStyleSheetIfChanged(
					m_stageStateLbl,
					StudioTheme::pillBadgeStyle(StudioTheme::kAccentSkyBg, StudioTheme::kAccentSkyBright, StudioTheme::kAccentSky));
				m_stageStateLbl->show();
			}
			else if (!actName.isEmpty())
			{
				const QString actTxt = QStringLiteral("STATE: %1").arg(actName.toUpper());
				if (m_stageStateLbl->text() != actTxt) { m_stageStateLbl->setText(actTxt); }
				StudioTheme::setStyleSheetIfChanged(
					m_stageStateLbl,
					StudioTheme::pillBadgeStyle(StudioTheme::kAccentEmeraldBg, StudioTheme::kAccentEmerald, StudioTheme::kAccentEmeraldBorder));
				m_stageStateLbl->show();
			}
			else
			{
				m_stageStateLbl->hide();
			}
		}

		// Silent Stage Tuner (~10 Hz off-RT using AudioRecorder's rolling input buffer)
		if (m_tunerEnabled && m_stageTunerLbl && (++m_tunerPollTick % 3 == 0))
		{
			if (rec)
			{
				std::vector<SampleFrame> buf;
				sample_rate_t sr = 48000;
				if (rec->copyRetrospectiveFrames(buf, 2048, &sr))
				{
					const auto reading = LoopDeckEngine::detectPitch(buf, sr);
					if (reading.valid)
					{
						const bool inTune = std::abs(reading.cents) <= 5.0f;
						const QString sign = (reading.cents >= 0.0f) ? QStringLiteral("+") : QString();
						m_stageTunerLbl->setText(QStringLiteral("%1 · %2%3¢")
							.arg(reading.noteName, sign).arg(static_cast<int>(std::lround(reading.cents))));
						StudioTheme::setStyleSheetIfChanged(
							m_stageTunerLbl,
							StudioTheme::pillBadgeStyle(
								StudioTheme::kBgInput,
								inTune ? StudioTheme::kAccentEmerald : StudioTheme::kAccentAmber,
								inTune ? StudioTheme::kAccentEmeraldMid : StudioTheme::kAccentAmberDark,
								6, 14, 4, 10, 800, 138));
					}
					else
					{
						m_stageTunerLbl->setText(QStringLiteral("-- · ---¢"));
					}
				}
			}
		}
	}
}

} // namespace lmms::gui
