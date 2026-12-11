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

#include <QCheckBox>
#include <QComboBox>
#include <QFrame>
#include <QHBoxLayout>
#include <QHideEvent>
#include <QLabel>
#include <QMenu>
#include <QMouseEvent>
#include <QPushButton>
#include <QScrollArea>
#include <QShowEvent>
#include <QSlider>
#include <QSpinBox>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

#include "AudioEngine.h"
#include "AudioRecorder.h"
#include "Engine.h"
#include "InstrumentTrack.h"
#include "Mixer.h"
#include "PatternStore.h"
#include "PhaseRingWidget.h"
#include "Song.h"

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

	// 1. Top global transport & performance strip
	auto* topBar = new QFrame(this);
	topBar->setObjectName(QStringLiteral("loopDeckTopBar"));
	topBar->setStyleSheet(QStringLiteral(
		"QFrame#loopDeckTopBar { background: #191F2C; border: 1px solid #283347; border-radius: 6px; }"));
	auto* topRow = new QHBoxLayout(topBar);
	topRow->setContentsMargins(8, 5, 8, 5);
	topRow->setSpacing(6);

	m_bpmBadge = new QLabel(QStringLiteral("120 BPM"), topBar);
	m_bpmBadge->setStyleSheet(QStringLiteral(
		"background: #101622; color: #38BDF8; border: 1px solid #263449; border-radius: 4px;"
		"padding: 2px 7px; font-size: 11px; font-weight: 700;"));
	topRow->addWidget(m_bpmBadge);

	m_clockCombo = new QComboBox(topBar);
	m_clockCombo->addItem(tr("Locked"), static_cast<int>(LoopClockMode::LockedToSong));
	m_clockCombo->addItem(tr("Free → Auto-BPM"), static_cast<int>(LoopClockMode::FreeFirstLoopSetsBpm));
	m_clockCombo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
	m_clockCombo->setMinimumContentsLength(8);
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

	m_retroBadge = new QLabel(tr("● Retro 0.0s"), topBar);
	m_retroBadge->setStyleSheet(QStringLiteral(
		"background: #14221F; color: #34D399; border: 1px solid #1E463B; border-radius: 4px;"
		"padding: 2px 6px; font-size: 10px; font-weight: 600;"));
	m_retroBadge->setToolTip(tr("Always-listening retrospective capture buffer available for Commit -4b"));
	topRow->addWidget(m_retroBadge);

	topRow->addStretch(1);

	m_printBtn = new QPushButton(tr("● Print to Song"), topBar);
	m_printBtn->setObjectName(QStringLiteral("printToSongBtn"));
	m_printBtn->setCheckable(true);
	m_printBtn->setToolTip(tr("Record your live Loop Deck performance directly onto the Song Editor timeline"));
	connect(m_printBtn, &QPushButton::toggled, this, [this](bool on) {
		if (m_updatingUi || !m_engine) { return; }
		m_engine->setPrintToSongEnabled(on);
	});
	topRow->addWidget(m_printBtn);

	m_addLoopBtn = new QPushButton(tr("+ Add Loop"), topBar);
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
	m_addLoopBtn->setMenu(addMenu);
	topRow->addWidget(m_addLoopBtn);

	root->addWidget(topBar);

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
	auto addLenBtn = [&](const QString& txt, double beats, int steps) {
		auto* b = new QPushButton(txt, m_inspectorFrame);
		b->setFixedHeight(21);
		connect(b, &QPushButton::clicked, this, [this, beats, steps]() {
			if (!m_engine || m_selectedLoopId == 0) { return; }
			LoopSlotConfig cfg;
			if (m_engine->getLoopConfig(m_selectedLoopId, cfg))
			{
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
	addLenBtn(QStringLiteral("7/16"), 1.75, 7);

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
	row2->setSpacing(6);

	m_inspGateCheck = new QCheckBox(tr("Euclidean Gate"), m_inspectorFrame);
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

	row2->addWidget(new QLabel(tr("Steps"), m_inspectorFrame));
	m_inspGateSteps = new QSpinBox(m_inspectorFrame);
	m_inspGateSteps->setRange(2, 16);
	m_inspGateSteps->setFixedWidth(44);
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

	row2->addWidget(new QLabel(tr("Hits"), m_inspectorFrame));
	m_inspGatePulses = new QSpinBox(m_inspectorFrame);
	m_inspGatePulses->setRange(1, 16);
	m_inspGatePulses->setFixedWidth(44);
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

	m_inspExportLanesBtn = new QPushButton(tr("Export Take Lanes"), m_inspectorFrame);
	m_inspExportLanesBtn->setFixedHeight(21);
	connect(m_inspExportLanesBtn, &QPushButton::clicked, this, [this]() {
		if (m_engine && m_selectedLoopId != 0) { m_engine->exportLoopToSong(m_selectedLoopId, TimePos(0), true, 1); }
	});
	row2->addWidget(m_inspExportLanesBtn);

	inspVBox->addLayout(row2);
	m_inspectorFrame->hide();
	root->addWidget(m_inspectorFrame);

	// 30Hz smooth phase ring & telemetry poll timer (runs only while visible)
	m_pollTimer = new QTimer(this);
	m_pollTimer->setInterval(33);
	connect(m_pollTimer, &QTimer::timeout, this, &LoopDeckView::pollTelemetry);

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
		connect(m_engine, &LoopDeckEngine::deckChanged, this, &LoopDeckView::rebuildDeck);
		connect(m_engine, &LoopDeckEngine::loopStateChanged, this, [this](uint32_t) { pollTelemetry(); refreshInspector(); });
		connect(m_engine, &LoopDeckEngine::printToSongChanged, this, [this](bool on) {
			m_updatingUi = true;
			if (m_printBtn) { m_printBtn->setChecked(on); }
			m_updatingUi = false;
		});
		connect(m_engine, &LoopDeckEngine::statusMessage, this, [this](const QString& msg) {
			if (!m_statusLabel) { return; }
			m_statusLabel->setText(msg);
			m_statusLabel->setVisible(!msg.isEmpty());
		});
	}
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
	}
}

void LoopDeckView::showEvent(QShowEvent* event)
{
	QWidget::showEvent(event);
	if (m_engine) { m_engine->setDeckOpen(true); }
	if (m_pollTimer) { m_pollTimer->start(); }
	pollTelemetry();
}

void LoopDeckView::hideEvent(QHideEvent* event)
{
	if (m_pollTimer) { m_pollTimer->stop(); }
	if (m_engine) { m_engine->setDeckOpen(false); }
	QWidget::hideEvent(event);
}

void LoopDeckView::rebuildDeck()
{
	if (!m_cardsLayout) { return; }

	m_ringWidgets.clear();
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
		m_cardsLayout->addStretch(1);
		return;
	}

	m_updatingUi = true;
	const int cIdx = m_clockCombo->findData(static_cast<int>(m_engine->clockMode()));
	if (cIdx >= 0) { m_clockCombo->setCurrentIndex(cIdx); }
	const int qIdx = m_quantCombo->findData(static_cast<int>(m_engine->quantizeMode()));
	if (qIdx >= 0) { m_quantCombo->setCurrentIndex(qIdx); }
	m_printBtn->setChecked(m_engine->isPrintToSongEnabled());
	m_updatingUi = false;

	const auto ids = m_engine->loopIds();
	if (ids.empty())
	{
		m_selectedLoopId = 0;
		auto* emptyCard = new QFrame(m_cardsContainer);
		emptyCard->setObjectName(QStringLiteral("loopDeckEmptyCard"));
		emptyCard->setStyleSheet(QStringLiteral(
			"QFrame#loopDeckEmptyCard { background: #181E2B; border: 1px dashed #334155; border-radius: 8px; }"));
		emptyCard->setMinimumWidth(340);
		emptyCard->setMaximumWidth(480);

		auto* eb = new QVBoxLayout(emptyCard);
		eb->setContentsMargins(16, 14, 16, 14);
		eb->setSpacing(6);

		auto* ttl = new QLabel(tr("OpenLoops Loop Deck"), emptyCard);
		ttl->setStyleSheet(QStringLiteral("color: #F1F5F9; font-size: 13px; font-weight: 700;"));
		auto* desc = new QLabel(
			tr("Click \"+ Add Loop\" to create live Audio or MIDI loops.\n\n"
			   "• Click a circular Phase Ring to Record → Play → Overdub peelable layers.\n"
			   "• Use \"Commit -4b\" to capture what you just played retroactively.\n"
			   "• Toggle \"Print to Song\" or \"Export to Song\" to turn jams into standard editable clips."),
			emptyCard);
		desc->setWordWrap(true);
		desc->setStyleSheet(QStringLiteral("color: #94A3B8; font-size: 11px;"));
		eb->addWidget(ttl);
		eb->addWidget(desc);

		m_cardsLayout->addWidget(emptyCard);
		m_cardsLayout->addStretch(1);
		m_inspectorFrame->hide();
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
	card->setFixedWidth(214);
	card->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);

	const QString accent = (cfg.kind == LoopKind::Audio) ? QStringLiteral("#10B981") : QStringLiteral("#8B5CF6");
	const QString borderCol = isSelected ? QStringLiteral("#38BDF8") : QStringLiteral("#293448");
	card->setStyleSheet(QStringLiteral(
		"QFrame#loopCard { background: #181E2B; border: 1px solid %1; border-top: 3px solid %2; border-radius: 6px; }")
		.arg(borderCol, accent));

	auto* vbox = new QVBoxLayout(card);
	vbox->setContentsMargins(8, 6, 8, 7);
	vbox->setSpacing(5);

	// Header row: Name (click to select), Kind/Length badge, Remove ×
	auto* hdr = new QHBoxLayout();
	hdr->setContentsMargins(0, 0, 0, 0);
	hdr->setSpacing(4);

	auto* nameBtn = new QPushButton(cfg.name, card);
	nameBtn->setStyleSheet(QStringLiteral(
		"QPushButton { background: transparent; border: none; color: #F1F5F9; font-size: 11px; font-weight: 700; text-align: left; padding: 0; }"));
	connect(nameBtn, &QPushButton::clicked, this, [this, loopId]() { selectLoop(loopId); });
	hdr->addWidget(nameBtn, 1);

	auto* lenBadge = new QLabel(formatCycleBadge(cfg.lengthBeats, m_engine->beatsPerBar()), card);
	lenBadge->setStyleSheet(QStringLiteral(
		"background: #101520; color: %1; border: 1px solid #283548; border-radius: 3px; padding: 1px 5px; font-size: 9px; font-weight: 700;")
		.arg(accent));
	hdr->addWidget(lenBadge);

	auto* delBtn = new QPushButton(QStringLiteral("×"), card);
	delBtn->setFixedSize(18, 18);
	delBtn->setStyleSheet(QStringLiteral("padding: 0; font-size: 11px; color: #94A3B8;"));
	delBtn->setToolTip(tr("Remove loop card"));
	connect(delBtn, &QPushButton::clicked, this, [this, loopId]() {
		if (m_engine) { m_engine->removeLoop(loopId); }
	});
	hdr->addWidget(delBtn);
	vbox->addLayout(hdr);

	// Target routing row (Mixer channel for Audio, InstrumentTrack for MIDI)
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
	vbox->addWidget(targetCb);

	// Centerpiece: Circular Phase Ring
	auto* ringRow = new QHBoxLayout();
	ringRow->setContentsMargins(0, 2, 0, 2);
	auto* ring = new PhaseRingWidget(card);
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
		if (m_engine) { m_engine->triggerPrimaryAction(loopId); }
	});
	connect(ring, &PhaseRingWidget::contextMenuRequested, this, [this, loopId](const QPoint& gp) {
		m_selectedLoopId = loopId;
		showCardContextMenu(loopId, gp);
	});
	m_ringWidgets.insert(loopId, ring);
	ringRow->addStretch(1);
	ringRow->addWidget(ring);
	ringRow->addStretch(1);
	vbox->addLayout(ringRow);

	// Peelable Overdub Layers stack (only displayed once at least 1 layer exists)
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

	vbox->addStretch(1);

	// Clean 1-row footer: Mute, Stop, Commit -4b
	auto* foot = new QHBoxLayout();
	foot->setContentsMargins(0, 2, 0, 0);
	foot->setSpacing(4);

	auto* muteBtn = new QPushButton(tr("Mute"), card);
	muteBtn->setFixedHeight(22);
	connect(muteBtn, &QPushButton::clicked, this, [this, loopId]() {
		if (m_engine) { m_engine->toggleMute(loopId); }
	});

	auto* stopBtn = new QPushButton(tr("Stop"), card);
	stopBtn->setFixedHeight(22);
	connect(stopBtn, &QPushButton::clicked, this, [this, loopId]() {
		if (m_engine) { m_engine->stopLoop(loopId); }
	});

	auto* commitBtn = new QPushButton(tr("Commit"), card);
	commitBtn->setFixedHeight(22);
	commitBtn->setToolTip(tr("Retrospective capture: commit the last 2 / 4 / 8 bars into this loop"));
	auto* commitMenu = new QMenu(commitBtn);
	for (double bars : {1.0, 2.0, 4.0, 8.0})
	{
		commitMenu->addAction(tr("Commit last %1 bar(s)").arg(bars), this, [this, loopId, bars]() {
			if (m_engine) { m_engine->commitRetrospective(loopId, bars); }
		});
	}
	commitBtn->setMenu(commitMenu);

	foot->addWidget(muteBtn);
	foot->addWidget(stopBtn);
	foot->addWidget(commitBtn, 1);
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
	row->setSpacing(4);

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
	nameLbl->setStyleSheet(QStringLiteral("color: %1; font-size: 10px; font-weight: 600;")
		.arg(layer.muted ? QStringLiteral("#64748B") : QStringLiteral("#E2E8F0")));

	auto* gainSlider = new QSlider(Qt::Horizontal, pill);
	gainSlider->setRange(0, 150);
	gainSlider->setValue(static_cast<int>(std::lround(layer.gain * 100.0f)));
	gainSlider->setFixedWidth(48);
	gainSlider->setToolTip(tr("Layer volume trim"));
	connect(gainSlider, &QSlider::valueChanged, this, [this, loopId, layerId](int v) {
		if (m_engine) { m_engine->setLayerGain(loopId, layerId, static_cast<float>(v) / 100.0f); }
	});

	auto* menuBtn = new QPushButton(QStringLiteral("⋯"), pill);
	menuBtn->setFixedSize(18, 16);
	menuBtn->setStyleSheet(QStringLiteral(
		"QPushButton { background: transparent; border: none; color: #94A3B8; padding: 0; font-weight: 700; }"
		"QPushButton:hover { color: #FFFFFF; }"
		"QPushButton::menu-indicator { image: none; width: 0px; }"));
	auto* lMenu = new QMenu(menuBtn);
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
	row->addWidget(menuBtn);
	return pill;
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
	nameLbl->setStyleSheet(QStringLiteral("color: %1; font-size: 10px; font-weight: 600;")
		.arg(layer.muted ? QStringLiteral("#64748B") : QStringLiteral("#E2E8F0")));

	auto* expBtn = new QPushButton(QStringLiteral("↗"), pill);
	expBtn->setFixedSize(18, 16);
	expBtn->setToolTip(tr("Export MIDI layer to Song Editor"));
	expBtn->setStyleSheet(QStringLiteral("QPushButton { background: transparent; border: none; color: #94A3B8; padding: 0; }"));
	connect(expBtn, &QPushButton::clicked, this, [this, loopId, layerId]() {
		if (m_engine) { m_engine->exportLayerToSong(loopId, layerId, TimePos(0)); }
	});

	auto* delBtn = new QPushButton(QStringLiteral("×"), pill);
	delBtn->setFixedSize(16, 16);
	delBtn->setStyleSheet(QStringLiteral("QPushButton { background: transparent; border: none; color: #64748B; padding: 0; }"));
	connect(delBtn, &QPushButton::clicked, this, [this, loopId, layerId]() {
		if (m_engine) { m_engine->removeLayer(loopId, layerId); }
	});

	row->addWidget(muteDot);
	row->addWidget(nameLbl, 1);
	row->addWidget(expBtn);
	row->addWidget(delBtn);
	return pill;
}

void LoopDeckView::showCardContextMenu(uint32_t loopId, const QPoint& globalPos)
{
	if (!m_engine) { return; }
	QMenu menu(this);
	menu.addAction(tr("Toggle Mute"), this, [this, loopId]() { m_engine->toggleMute(loopId); });
	menu.addAction(tr("Stop Loop"), this, [this, loopId]() { m_engine->stopLoop(loopId); });
	menu.addAction(tr("Undo Last Layer"), this, [this, loopId]() { m_engine->undoLastLayer(loopId); });
	menu.addAction(tr("Clear All Layers"), this, [this, loopId]() { m_engine->clearLoop(loopId); });
	menu.addSeparator();
	menu.addAction(tr("Commit Last 4 Bars (Retro)"), this, [this, loopId]() { m_engine->commitRetrospective(loopId, 4.0); });
	menu.addAction(tr("Export to Song Editor"), this, [this, loopId]() { m_engine->exportLoopToSong(loopId, TimePos(0), false, 1); });
	menu.addAction(tr("Export Layers as Take Lanes"), this, [this, loopId]() { m_engine->exportLoopToSong(loopId, TimePos(0), true, 1); });
	menu.exec(globalPos);
}

void LoopDeckView::refreshInspector()
{
	if (!m_inspectorFrame || !m_engine || m_selectedLoopId == 0)
	{
		if (m_inspectorFrame) { m_inspectorFrame->hide(); }
		return;
	}

	LoopSlotConfig cfg;
	if (!m_engine->getLoopConfig(m_selectedLoopId, cfg))
	{
		m_inspectorFrame->hide();
		return;
	}

	m_updatingUi = true;
	m_inspTitle->setText(QStringLiteral("%1 · %2").arg(cfg.name, formatCycleBadge(cfg.lengthBeats, m_engine->beatsPerBar())));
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
}

void LoopDeckView::pollTelemetry()
{
	if (!m_engine) { return; }

	if (Song* song = Engine::getSong(); song && m_bpmBadge)
	{
		m_bpmBadge->setText(QStringLiteral("%1 BPM").arg(song->getTempo()));
	}

	if (auto* ae = Engine::audioEngine(); ae && ae->audioRecorder() && m_retroBadge)
	{
		const double sec = ae->audioRecorder()->retroAvailableSeconds();
		m_retroBadge->setText(tr("● Retro %1s").arg(sec, 0, 'f', 1));
	}

	for (auto it = m_ringWidgets.begin(); it != m_ringWidgets.end(); ++it)
	{
		if (PhaseRingWidget* ring = it.value().data())
		{
			ring->updateTelemetry(m_engine->telemetry(it.key()));
		}
	}
}

} // namespace lmms::gui
