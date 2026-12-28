/*
 * FlowRibbonPanel.cpp - Global collapsible bottom Audio + MIDI Flow Ribbon pane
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

#include "FlowRibbonPanel.h"

#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

#include "AudioEngine.h"
#include "AudioRecorder.h"
#include "Engine.h"
#include "FlowRibbonWidget.h"
#include "LoopDeck.h"
#include "MidiRouter.h"

namespace lmms::gui
{

FlowRibbonPanel::FlowRibbonPanel(QWidget* parent)
	: QFrame(parent)
{
	setObjectName(QStringLiteral("flowRibbonPanel"));
	setFrameShape(QFrame::NoFrame);
	setStyleSheet(QStringLiteral(
		"QFrame#flowRibbonPanel {"
		"  background: #0b101b;"
		"  border-top: 1px solid #1e293b;"
		"}"
		"QPushButton {"
		"  background: #141c2c;"
		"  color: #cbd5e1;"
		"  border: 1px solid #263349;"
		"  border-radius: 4px;"
		"  padding: 2px 7px;"
		"  font-size: 11px;"
		"  font-weight: 600;"
		"}"
		"QPushButton:hover { background: #1e293b; color: #f8fafc; border-color: #38bdf8; }"
		"QPushButton:checked { background: #0c4a6e; color: #e0f2fe; border-color: #38bdf8; }"
		"QPushButton:disabled { color: #475569; border-color: #1e293b; background: #0f1624; }"
		"QPushButton#extractBtn {"
		"  background: #0f2e27;"
		"  color: #6ee7b7;"
		"  border-color: #10b981;"
		"}"
		"QPushButton#extractBtn:hover { background: #065f46; color: #ecfdf5; }"
		"QPushButton#extractBtn:disabled { background: #0f1624; color: #475569; border-color: #1e293b; }"
		"QComboBox {"
		"  background: #141c2c;"
		"  color: #cbd5e1;"
		"  border: 1px solid #263349;"
		"  border-radius: 4px;"
		"  padding: 1px 6px;"
		"  font-size: 11px;"
		"}"
	));

	auto* vbox = new QVBoxLayout(this);
	vbox->setContentsMargins(6, 4, 6, 4);
	vbox->setSpacing(4);

	auto* bar = new QHBoxLayout();
	bar->setContentsMargins(0, 0, 0, 0);
	bar->setSpacing(4);

	m_statusLabel = new QLabel(tr("● FLOW 23m"), this);
	m_statusLabel->setStyleSheet(QStringLiteral(
		"color: #34d399; font-weight: 700; font-size: 11px; letter-spacing: 0.5px; padding-right: 4px;"));
	bar->addWidget(m_statusLabel);

	auto makeBtn = [this](const QString& text, const QString& tip, bool checkable = false, const QString& objName = QString()) {
		auto* b = new QPushButton(text, this);
		b->setFixedHeight(22);
		b->setToolTip(tip);
		b->setCheckable(checkable);
		if (!objName.isEmpty()) { b->setObjectName(objName); }
		return b;
	};

	m_prevIdeaBtn = makeBtn(QStringLiteral("⏮"), tr("Jump to previous audio/MIDI phrase"));
	m_panLeftBtn = makeBtn(QStringLiteral("◀"), tr("Pan view earlier"));
	m_panRightBtn = makeBtn(QStringLiteral("▶"), tr("Pan view later"));
	m_nextIdeaBtn = makeBtn(QStringLiteral("⏭"), tr("Jump to next audio/MIDI phrase"));
	m_zoomOutBtn = makeBtn(QStringLiteral("−"), tr("Zoom out"));
	m_zoomInBtn = makeBtn(QStringLiteral("+"), tr("Zoom in"));
	m_fitBtn = makeBtn(tr("Fit"), tr("Zoom to full captured 20+ min timeline"));

	m_freezeBtn = makeBtn(tr("Freeze"), tr("Freeze snapshot for calm editing, or click again to return to Live"), true);
	m_snapCombo = new QComboBox(this);
	m_snapCombo->setFixedHeight(22);
	m_snapCombo->addItem(tr("Snap: Bar"), static_cast<int>(FlowSnapMode::Bar));
	m_snapCombo->addItem(tr("Snap: Beat"), static_cast<int>(FlowSnapMode::Beat));
	m_snapCombo->addItem(tr("Snap: 1/8"), static_cast<int>(FlowSnapMode::Eighth));
	m_snapCombo->addItem(tr("Snap: 1/16"), static_cast<int>(FlowSnapMode::Sixteenth));
	m_snapCombo->addItem(tr("Snap: Free"), static_cast<int>(FlowSnapMode::Free));

	m_previewBtn = makeBtn(tr("▶ Preview"), tr("Audition highlighted Flow range in a loop (Space)"), true);

	m_sourceCombo = new QComboBox(this);
	m_sourceCombo->setFixedHeight(22);
	m_sourceCombo->setToolTip(tr("Choose what to extract to Song or Loop Deck: Auto, MIDI notes, or Audio"));
	m_sourceCombo->addItem(tr("Extract: Auto"), -1);
	m_sourceCombo->addItem(tr("Extract: MIDI"), 1);
	m_sourceCombo->addItem(tr("Extract: Audio"), 0);

	m_toSongBtn = makeBtn(tr("→ Song"), tr("Extract selected Audio or MIDI range to Song Editor"), false, QStringLiteral("extractBtn"));
	m_toPatternBtn = makeBtn(tr("→ Pattern"), tr("Extract selected MIDI notes into the active Pattern Editor clip"), false, QStringLiteral("extractBtn"));
	m_toLoopBtn = makeBtn(tr("→ Loop"), tr("Extract selected Audio or MIDI range into a new Loop Deck slot"), false, QStringLiteral("extractBtn"));

	m_pinBtn = makeBtn(QStringLiteral("📌"), tr("Pin Listen: keep retrospective capture running even when this pane is collapsed"), true);
	m_closeBtn = makeBtn(QStringLiteral("✕"), tr("Collapse Flow Ribbon pane and stop retrospective capture (F8)"));

	bar->addWidget(m_prevIdeaBtn);
	bar->addWidget(m_panLeftBtn);
	bar->addWidget(m_panRightBtn);
	bar->addWidget(m_nextIdeaBtn);
	bar->addSpacing(4);
	bar->addWidget(m_zoomOutBtn);
	bar->addWidget(m_zoomInBtn);
	bar->addWidget(m_fitBtn);
	bar->addSpacing(6);
	bar->addWidget(m_freezeBtn);
	bar->addWidget(m_snapCombo);
	bar->addWidget(m_previewBtn);
	bar->addStretch(1);
	bar->addWidget(m_sourceCombo);
	bar->addWidget(m_toSongBtn);
	bar->addWidget(m_toPatternBtn);
	bar->addWidget(m_toLoopBtn);
	bar->addSpacing(6);
	bar->addWidget(m_pinBtn);
	bar->addWidget(m_closeBtn);
	vbox->addLayout(bar);

	m_ribbon = new FlowRibbonWidget(this);
	m_ribbon->setWindowBars(16.0);
	vbox->addWidget(m_ribbon);

	m_refreshTimer = new QTimer(this);
	m_refreshTimer->setInterval(50); // 20 Hz lightweight peak/note refresh while expanded
	connect(m_refreshTimer, &QTimer::timeout, this, &FlowRibbonPanel::refreshLiveRibbon);

	connect(m_prevIdeaBtn, &QPushButton::clicked, this, [this]() { m_ribbon->jumpToActivity(-1); });
	connect(m_panLeftBtn, &QPushButton::clicked, this, [this]() { m_ribbon->panByFraction(-0.5); });
	connect(m_panRightBtn, &QPushButton::clicked, this, [this]() { m_ribbon->panByFraction(0.5); });
	connect(m_nextIdeaBtn, &QPushButton::clicked, this, [this]() { m_ribbon->jumpToActivity(1); });
	connect(m_zoomOutBtn, &QPushButton::clicked, this, [this]() { m_ribbon->zoomBy(1.5, 0.5); });
	connect(m_zoomInBtn, &QPushButton::clicked, this, [this]() { m_ribbon->zoomBy(0.65, 0.5); });
	connect(m_fitBtn, &QPushButton::clicked, this, [this]() { m_ribbon->zoomFitAll(); });

	connect(m_freezeBtn, &QPushButton::toggled, this, &FlowRibbonPanel::onFreezeToggled);
	connect(m_snapCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
		m_ribbon->setSnapMode(static_cast<FlowSnapMode>(m_snapCombo->itemData(idx).toInt()));
	});
	connect(m_previewBtn, &QPushButton::toggled, this, &FlowRibbonPanel::onPreviewToggled);

	connect(m_toSongBtn, &QPushButton::clicked, this, &FlowRibbonPanel::onExtractToSong);
	connect(m_toPatternBtn, &QPushButton::clicked, this, &FlowRibbonPanel::onExtractToPattern);
	connect(m_toLoopBtn, &QPushButton::clicked, this, &FlowRibbonPanel::onExtractToLoop);

	connect(m_pinBtn, &QPushButton::toggled, this, &FlowRibbonPanel::setPinnedListening);
	connect(m_closeBtn, &QPushButton::clicked, this, [this]() { setExpanded(false); });

	connect(m_ribbon, &FlowRibbonWidget::freezeRequested, this, [this]() {
		if (!m_ribbon->isFrozen())
		{
			m_freezeBtn->setChecked(true);
		}
	});
	connect(m_ribbon, &FlowRibbonWidget::selectionChanged, this, [this](bool hasSel, double s0, double s1) {
		if (auto* engine = (Engine::audioEngine() ? Engine::audioEngine()->loopDeck() : nullptr))
		{
			if (hasSel && engine->isFlowPreviewPlaying())
			{
				engine->updateFlowPreviewBounds(s0, s1);
			}
			else if (!hasSel && engine->isFlowPreviewPlaying())
			{
				engine->stopFlowPreview();
			}
		}
		updateActionButtons();
	});
	connect(m_ribbon, &FlowRibbonWidget::previewToggleRequested, this, [this]() {
		if (m_ribbon->hasSelection())
		{
			m_previewBtn->setChecked(!m_previewBtn->isChecked());
		}
	});

	setVisible(false);
	updateActionButtons();
}

FlowRibbonPanel::~FlowRibbonPanel()
{
	if (m_refreshTimer) { m_refreshTimer->stop(); }
}

void FlowRibbonPanel::setExpanded(bool expanded)
{
	if (m_expanded == expanded) { return; }
	m_expanded = expanded;
	setVisible(m_expanded);

	if (m_expanded)
	{
		syncCaptureState();
		m_refreshTimer->start();
		refreshLiveRibbon();
	}
	else
	{
		m_refreshTimer->stop();
		if (auto* engine = (Engine::audioEngine() ? Engine::audioEngine()->loopDeck() : nullptr); engine && engine->isFlowPreviewPlaying())
		{
			engine->stopFlowPreview();
		}
		{
			const QSignalBlocker b(m_previewBtn);
			m_previewBtn->setChecked(false);
		}
		syncCaptureState();
	}
	updateActionButtons();
	emit expandedChanged(m_expanded);
}

void FlowRibbonPanel::toggleExpanded()
{
	setExpanded(!m_expanded);
}

void FlowRibbonPanel::setPinnedListening(bool pinned)
{
	if (m_pinListen == pinned) { return; }
	m_pinListen = pinned;
	if (m_pinBtn)
	{
		const QSignalBlocker b(m_pinBtn);
		m_pinBtn->setChecked(m_pinListen);
	}
	syncCaptureState();
	updateActionButtons();
	emit pinnedListeningChanged(m_pinListen);
}

void FlowRibbonPanel::syncCaptureState()
{
	if (auto* engine = (Engine::audioEngine() ? Engine::audioEngine()->loopDeck() : nullptr))
	{
		engine->setFlowCaptureActive(m_expanded || m_pinListen);
	}
}

double FlowRibbonPanel::maxRetrospectiveBars(LoopDeckEngine* engine) const
{
	const double bpm = engine ? std::max(20.0, engine->tempoBpm()) : 120.0;
	const int bpb = engine ? std::max(1, engine->beatsPerBar()) : 4;
	sample_rate_t sr = 48000;
	if (auto* ae = Engine::audioEngine())
	{
		sr = ae->inputSampleRate() > 0 ? ae->inputSampleRate() : ae->outputSampleRate();
		if (sr <= 0) { sr = 48000; }
	}
	const double maxSec = static_cast<double>(AudioRecorder::kRetroRingCapacity - 16384) / static_cast<double>(sr);
	const double maxBars = (maxSec * (bpm / 60.0)) / static_cast<double>(bpb);
	return std::clamp(maxBars, 16.0, 800.0);
}

void FlowRibbonPanel::refreshLiveRibbon()
{
	auto* engine = (Engine::audioEngine() ? Engine::audioEngine()->loopDeck() : nullptr);
	if (!engine || !m_ribbon) { return; }

	if (m_ribbon->isFrozen())
	{
		const bool previewing = engine->isFlowPreviewPlaying();
		m_ribbon->setPreviewPlayhead(previewing, engine->flowPreviewPhase());
		if (m_previewBtn->isChecked() != previewing)
		{
			const QSignalBlocker b(m_previewBtn);
			m_previewBtn->setChecked(previewing);
		}
		return;
	}

	const int bpb = std::max(1, engine->beatsPerBar());
	const double winBars = std::clamp(m_ribbon->windowBars(), 2.0, 128.0);
	const double winBeats = winBars * static_cast<double>(bpb);
	double endBeat = 0.0;
	auto notes = engine->recentFlowMidiNotes(winBeats, &endBeat);

	std::vector<float> peaks;
	if (AudioRecorder* rec = Engine::audioEngine() ? Engine::audioEngine()->audioRecorder() : nullptr)
	{
		const double bpm = std::max(20.0, engine->tempoBpm());
		sample_rate_t sr = Engine::audioEngine()->inputSampleRate() > 0
			? Engine::audioEngine()->inputSampleRate()
			: Engine::audioEngine()->outputSampleRate();
		if (sr <= 0) { sr = 48000; }
		const double winSec = (winBeats / bpm) * 60.0;
		const f_cnt_t reqFrames = std::max<f_cnt_t>(
			256, static_cast<f_cnt_t>(std::llround(winSec * static_cast<double>(sr))));
		uint64_t endW = 0;
		rec->computeRetrospectivePeaks(peaks, 280, reqFrames, &sr, &endW);
		if (endW > 0)
		{
			const int64_t startW = static_cast<int64_t>(endW) - static_cast<int64_t>(reqFrames);
			auto spans = rec->snapshotFlowTagSpans(static_cast<uint64_t>(std::max<int64_t>(0, startW)), endW);
			m_ribbon->setTagSpans(std::move(spans), startW, static_cast<int64_t>(endW));
		}
	}

	m_ribbon->updateLiveData(std::move(peaks), std::move(notes), endBeat, bpb);
}

void FlowRibbonPanel::onFreezeToggled(bool frozen)
{
	auto* engine = (Engine::audioEngine() ? Engine::audioEngine()->loopDeck() : nullptr);
	if (!engine || !m_ribbon) { return; }

	if (frozen)
	{
		// Zero-stall lightweight snapshot across the full 23-min buffer (no 512 MiB PCM copy!)
		const double fullBars = maxRetrospectiveBars(engine);
		const FlowSnapshot snap = engine->captureFlowSnapshot(fullBars, /*includeAudioFrames=*/false);
		m_ribbon->setFrozenSnapshot(snap);
		m_freezeBtn->setText(tr("⏭ Live"));
	}
	else
	{
		if (engine->isFlowPreviewPlaying())
		{
			engine->stopFlowPreview();
		}
		{
			const QSignalBlocker b(m_previewBtn);
			m_previewBtn->setChecked(false);
		}
		m_ribbon->unfreeze();
		m_ribbon->setWindowBars(16.0);
		m_freezeBtn->setText(tr("Freeze"));
		refreshLiveRibbon();
	}
	updateActionButtons();
}

void FlowRibbonPanel::onPreviewToggled(bool on)
{
	auto* engine = (Engine::audioEngine() ? Engine::audioEngine()->loopDeck() : nullptr);
	if (!engine || !m_ribbon) { return; }

	if (on && m_ribbon->hasSelection())
	{
		const FlowSnapshot& snap = m_ribbon->frozenSnapshot();
		if (!engine->startFlowPreview(snap, m_ribbon->selectionStartBeat(), m_ribbon->selectionEndBeat(), -1))
		{
			const QSignalBlocker b(m_previewBtn);
			m_previewBtn->setChecked(false);
		}
	}
	else
	{
		engine->stopFlowPreview();
		m_ribbon->setPreviewPlayhead(false, 0.0f);
	}
}

void FlowRibbonPanel::onExtractToSong()
{
	auto* engine = (Engine::audioEngine() ? Engine::audioEngine()->loopDeck() : nullptr);
	if (!engine || !m_ribbon || !m_ribbon->hasSelection()) { return; }
	const int kindMode = m_sourceCombo ? m_sourceCombo->currentData().toInt() : -1;
	engine->stopFlowPreview();
	engine->extractFlowToSongTrack(
		m_ribbon->frozenSnapshot(),
		m_ribbon->selectionStartBeat(),
		m_ribbon->selectionEndBeat(),
		kindMode,
		nullptr,
		true);
}

void FlowRibbonPanel::onExtractToPattern()
{
	auto* engine = (Engine::audioEngine() ? Engine::audioEngine()->loopDeck() : nullptr);
	if (!engine || !m_ribbon || !m_ribbon->hasSelection()) { return; }
	engine->stopFlowPreview();
	engine->extractFlowToPattern(
		m_ribbon->frozenSnapshot(),
		m_ribbon->selectionStartBeat(),
		m_ribbon->selectionEndBeat(),
		nullptr);
}

void FlowRibbonPanel::onExtractToLoop()
{
	auto* engine = (Engine::audioEngine() ? Engine::audioEngine()->loopDeck() : nullptr);
	if (!engine || !m_ribbon || !m_ribbon->hasSelection()) { return; }
	const int kindMode = m_sourceCombo ? m_sourceCombo->currentData().toInt() : -1;
	engine->stopFlowPreview();
	engine->extractFlowToNewLoop(
		m_ribbon->frozenSnapshot(),
		m_ribbon->selectionStartBeat(),
		m_ribbon->selectionEndBeat(),
		kindMode,
		QString(),
		true);
}

void FlowRibbonPanel::updateActionButtons()
{
	const bool hasSel = m_ribbon && m_ribbon->hasSelection();
	const bool frozen = m_ribbon && m_ribbon->isFrozen();

	if (m_previewBtn) { m_previewBtn->setEnabled(hasSel); }
	if (m_toSongBtn) { m_toSongBtn->setEnabled(hasSel); }
	if (m_toPatternBtn) { m_toPatternBtn->setEnabled(hasSel); }
	if (m_toLoopBtn) { m_toLoopBtn->setEnabled(hasSel); }

	if (m_statusLabel)
	{
		if (frozen)
		{
			m_statusLabel->setText(tr("❄ FLOW FROZEN"));
			m_statusLabel->setStyleSheet(QStringLiteral(
				"color: #38bdf8; font-weight: 700; font-size: 11px; letter-spacing: 0.5px; padding-right: 4px;"));
		}
		else if (m_expanded || m_pinListen)
		{
			m_statusLabel->setText(tr("● FLOW 23m"));
			m_statusLabel->setStyleSheet(QStringLiteral(
				"color: #34d399; font-weight: 700; font-size: 11px; letter-spacing: 0.5px; padding-right: 4px;"));
		}
		else
		{
			m_statusLabel->setText(tr("⏸ FLOW OFF"));
			m_statusLabel->setStyleSheet(QStringLiteral(
				"color: #64748b; font-weight: 700; font-size: 11px; letter-spacing: 0.5px; padding-right: 4px;"));
		}
	}
}

} // namespace lmms::gui
