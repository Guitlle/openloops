/*
 * GrooveDesignerDialog.cpp - Pattern-Editor-first Rhythm & Groove Designer UI with X/Y Feel Pad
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

#include "GrooveDesignerDialog.h"

#include <algorithm>
#include <cmath>

#include <QCheckBox>
#include <QComboBox>
#include <QFileInfo>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QShowEvent>
#include <QSlider>
#include <QSpinBox>
#include <QVBoxLayout>

#include "ConfigManager.h"
#include "Engine.h"
#include "InstrumentTrack.h"
#include "PatternStore.h"
#include "Song.h"
#include "Track.h"

namespace lmms::gui
{

namespace
{

const char* roleDisplayLabel(DrumRole role)
{
	switch (role)
	{
		case DrumRole::Kick:      return "Kick:";
		case DrumRole::Snare:     return "Snare / Clap:";
		case DrumRole::ClosedHat: return "Closed Hat:";
		case DrumRole::OpenHat:   return "Open Hat:";
		case DrumRole::Perc:      return "Perc / Tom:";
	}
	return "Track:";
}

} // namespace

// ============================================================================
// GrooveXYPad
// ============================================================================

GrooveXYPad::GrooveXYPad(QWidget* parent)
	: QWidget(parent)
{
	setMinimumSize(220, 200);
	setCursor(Qt::CrossCursor);
}

void GrooveXYPad::setFeel(float complexity, float intensity)
{
	m_complexity = std::clamp(complexity, 0.0f, 1.0f);
	m_intensity = std::clamp(intensity, 0.0f, 1.0f);
	update();
}

void GrooveXYPad::paintEvent(QPaintEvent*)
{
	QPainter p(this);
	p.setRenderHint(QPainter::Antialiasing, true);

	const QRectF r = rect().adjusted(2, 2, -2, -2);
	p.setPen(QPen(QColor(68, 76, 92), 1.5));
	p.setBrush(QColor(22, 26, 34));
	p.drawRoundedRect(r, 8, 8);

	// Subtle 4x4 grid
	p.setPen(QPen(QColor(42, 49, 62), 1));
	for (int i = 1; i < 4; ++i)
	{
		const qreal gx = r.left() + r.width() * i / 4.0;
		const qreal gy = r.top() + r.height() * i / 4.0;
		p.drawLine(QPointF(gx, r.top() + 4), QPointF(gx, r.bottom() - 4));
		p.drawLine(QPointF(r.left() + 4, gy), QPointF(r.right() - 4, gy));
	}

	// Axis labels
	QFont f = font();
	f.setPointSize(8);
	f.setBold(true);
	p.setFont(f);
	p.setPen(QColor(135, 148, 170));
	p.drawText(r.adjusted(8, 6, -8, -6), Qt::AlignTop | Qt::AlignHCenter, tr("LOUD"));
	p.drawText(r.adjusted(8, 6, -8, -6), Qt::AlignBottom | Qt::AlignHCenter, tr("SOFT"));
	p.drawText(r.adjusted(8, 6, -8, -6), Qt::AlignVCenter | Qt::AlignLeft, tr("SIMPLE"));
	p.drawText(r.adjusted(8, 6, -8, -6), Qt::AlignVCenter | Qt::AlignRight, tr("COMPLEX"));

	// Puck coordinates (X = complexity, Y = 1 - intensity so Loud is at top)
	const qreal margin = 16.0;
	const qreal px = r.left() + margin + m_complexity * (r.width() - 2.0 * margin);
	const qreal py = r.bottom() - margin - m_intensity * (r.height() - 2.0 * margin);

	// Crosshair lines to puck
	p.setPen(QPen(QColor(56, 211, 159, 100), 1, Qt::DashLine));
	p.drawLine(QPointF(px, r.top() + 4), QPointF(px, r.bottom() - 4));
	p.drawLine(QPointF(r.left() + 4, py), QPointF(r.right() - 4, py));

	// Outer glow + puck
	p.setPen(Qt::NoPen);
	p.setBrush(QColor(56, 211, 159, 55));
	p.drawEllipse(QPointF(px, py), 16.0, 16.0);

	p.setPen(QPen(QColor(235, 255, 248), 2.0));
	p.setBrush(QColor(46, 204, 150));
	p.drawEllipse(QPointF(px, py), 8.5, 8.5);
}

void GrooveXYPad::mousePressEvent(QMouseEvent* event)
{
	if (event->button() == Qt::LeftButton)
	{
		updateFromPos(event->position());
	}
}

void GrooveXYPad::mouseMoveEvent(QMouseEvent* event)
{
	if (event->buttons() & Qt::LeftButton)
	{
		updateFromPos(event->position());
	}
}

void GrooveXYPad::updateFromPos(const QPointF& pos)
{
	const qreal margin = 16.0;
	const qreal w = std::max<qreal>(1.0, width() - 2.0 * margin);
	const qreal h = std::max<qreal>(1.0, height() - 2.0 * margin);

	const float cx = std::clamp(static_cast<float>((pos.x() - margin) / w), 0.0f, 1.0f);
	const float cy = std::clamp(static_cast<float>((height() - margin - pos.y()) / h), 0.0f, 1.0f);

	m_complexity = cx;
	m_intensity = cy;
	update();
	emit feelChanged(m_complexity, m_intensity);
}

// ============================================================================
// GroovePreviewStrip
// ============================================================================

GroovePreviewStrip::GroovePreviewStrip(QWidget* parent)
	: QWidget(parent)
{
	setMinimumHeight(74);
	setMaximumHeight(88);
}

void GroovePreviewStrip::setNotes(const std::vector<GrooveNote>& notes, int bars)
{
	m_notes = notes;
	m_bars = std::max(1, bars);
	update();
}

void GroovePreviewStrip::paintEvent(QPaintEvent*)
{
	QPainter p(this);
	p.setRenderHint(QPainter::Antialiasing, true);

	const QRectF r = rect().adjusted(1, 1, -1, -1);
	p.setPen(QPen(QColor(58, 65, 79), 1));
	p.setBrush(QColor(18, 21, 28));
	p.drawRoundedRect(r, 6, 6);

	const qreal labelW = 46.0;
	const QRectF grid = r.adjusted(labelW, 4, -6, -4);
	const qreal rowH = grid.height() / 4.0;
	const int totalTicks = m_bars * DefaultTicksPerBar;

	static const char* kLabels[4] = { "Hats", "Perc", "Snare", "Kick" };
	static const QColor kColors[4] = {
		QColor(82, 196, 255),
		QColor(186, 130, 255),
		QColor(255, 176, 56),
		QColor(56, 211, 159)
	};

	QFont f = font();
	f.setPointSize(8);
	p.setFont(f);

	for (int row = 0; row < 4; ++row)
	{
		const qreal y = grid.top() + row * rowH;
		p.setPen(QColor(145, 155, 172));
		p.drawText(QRectF(r.left() + 5, y, labelW - 8, rowH), Qt::AlignVCenter | Qt::AlignLeft, kLabels[row]);
		if (row > 0)
		{
			p.setPen(QColor(34, 40, 52));
			p.drawLine(QPointF(grid.left(), y), QPointF(grid.right(), y));
		}
	}

	// Bar & beat guide lines
	for (int beat = 1; beat < m_bars * 4; ++beat)
	{
		const qreal x = grid.left() + (grid.width() * beat) / (m_bars * 4.0);
		p.setPen(QColor(beat % 4 == 0 ? 72 : 34, beat % 4 == 0 ? 82 : 40, beat % 4 == 0 ? 100 : 52));
		p.drawLine(QPointF(x, grid.top()), QPointF(x, grid.bottom()));
	}

	// Draw velocity-scaled note pills
	for (const GrooveNote& n : m_notes)
	{
		int row = 1;
		if (n.key == GmDrumKey::Kick) { row = 3; }
		else if (n.key == GmDrumKey::Snare || n.key == GmDrumKey::Clap) { row = 2; }
		else if (n.key == GmDrumKey::ClosedHat || n.key == GmDrumKey::OpenHat || n.key == GmDrumKey::Crash) { row = 0; }

		const qreal x = grid.left() + (grid.width() * n.startTick) / std::max(1, totalTicks);
		const qreal w = std::max<qreal>(3.0, (grid.width() * n.lengthTicks) / std::max(1, totalTicks) - 1.5);
		const qreal velFrac = std::clamp(static_cast<qreal>(n.volume) / 150.0, 0.25, 1.0);
		const qreal h = std::max<qreal>(4.0, (rowH - 4.0) * velFrac);
		const qreal y = grid.top() + row * rowH + (rowH - h) * 0.5;

		QColor col = kColors[row];
		col.setAlphaF(0.45 + 0.55 * velFrac);
		p.setPen(Qt::NoPen);
		p.setBrush(col);
		p.drawRoundedRect(QRectF(x, y, w, h), 2.0, 2.0);
	}
}

// ============================================================================
// GrooveDesignerDialog
// ============================================================================

GrooveDesignerDialog::GrooveDesignerDialog(QWidget* parent)
	: QDialog(parent)
{
	setWindowTitle(tr("OpenLoops Rhythm & Groove Designer"));
	resize(640, 580);

	auto* root = new QVBoxLayout(this);
	root->setSpacing(9);

	// Top row: Target Mode + Style
	auto* topRow = new QHBoxLayout();
	m_targetModeCombo = new QComboBox(this);
	m_targetModeCombo->addItem(tr("Pattern Editor (Multi-Track Steps)"), static_cast<int>(TargetMode::PatternEditor));
	m_targetModeCombo->addItem(tr("Song Editor (Single GM Drum Track)"), static_cast<int>(TargetMode::SongEditorGmTrack));
	topRow->addWidget(new QLabel(tr("Target:"), this));
	topRow->addWidget(m_targetModeCombo, 1);

	m_styleCombo = new QComboBox(this);
	for (const auto& info : GrooveGenerator::styles())
	{
		m_styleCombo->addItem(
			QStringLiteral("%1 (%2 BPM)").arg(info.displayName).arg(info.suggestedBpm),
			static_cast<int>(info.style));
	}
	topRow->addWidget(new QLabel(tr("Style:"), this));
	topRow->addWidget(m_styleCombo, 1);
	root->addLayout(topRow);

	m_styleDescLabel = new QLabel(this);
	m_styleDescLabel->setStyleSheet(QStringLiteral("color: #9aa4b6; font-size: 11px;"));
	root->addWidget(m_styleDescLabel);

	// Pattern Editor Multi-Track Mapping Box (default visible)
	m_patternMapBox = new QGroupBox(tr("Pattern Editor Drum Tracks"), this);
	auto* mapOuter = new QVBoxLayout(m_patternMapBox);
	mapOuter->setSpacing(6);

	auto* mapHeader = new QHBoxLayout();
	m_patternInfoLabel = new QLabel(this);
	m_patternInfoLabel->setStyleSheet(QStringLiteral("color: #38BDF8; font-weight: 600;"));
	mapHeader->addWidget(m_patternInfoLabel, 1);

	m_autoMapBtn = new QPushButton(tr("Auto-Map Tracks"), this);
	m_autoMapBtn->setToolTip(tr("Auto-detect Kick, Snare, Hi-Hat, and Perc tracks currently in the Pattern Editor"));
	mapHeader->addWidget(m_autoMapBtn);

	m_loadKitBtn = new QPushButton(tr("Load Style Drum Kit"), this);
	m_loadKitBtn->setStyleSheet(QStringLiteral(
		"QPushButton { background: #1E3A5F; color: #E2E8F0; border: 1px solid #38BDF8; border-radius: 4px; padding: 3px 10px; font-weight: 600; }"
		"QPushButton:hover { background: #264B7A; color: #FFFFFF; }"));
	mapHeader->addWidget(m_loadKitBtn);
	mapOuter->addLayout(mapHeader);

	auto* mapGrid = new QGridLayout();
	mapGrid->setHorizontalSpacing(10);
	mapGrid->setVerticalSpacing(4);
	for (int i = 0; i < kDrumRoleCount; ++i)
	{
		const auto role = static_cast<DrumRole>(i);
		const int row = i / 2;
		const int col = (i % 2) * 2;
		auto* lbl = new QLabel(tr(roleDisplayLabel(role)), this);
		auto* combo = new QComboBox(this);
		m_roleCombos[i] = combo;
		mapGrid->addWidget(lbl, row, col);
		mapGrid->addWidget(combo, row, col + 1);
		connect(combo, QOverload<int>::of(&QComboBox::currentIndexChanged),
			this, &GrooveDesignerDialog::onParamsEdited);
	}
	mapGrid->setColumnStretch(1, 1);
	mapGrid->setColumnStretch(3, 1);
	mapOuter->addLayout(mapGrid);
	root->addWidget(m_patternMapBox);

	// Optional Song Editor single GM track bar (hidden in Pattern Editor mode)
	m_songTargetWidget = new QWidget(this);
	auto* songRow = new QHBoxLayout(m_songTargetWidget);
	songRow->setContentsMargins(0, 0, 0, 0);
	m_songTrackCombo = new QComboBox(this);
	m_newGmTrackBtn = new QPushButton(tr("New GM Track + Apply"), this);
	songRow->addWidget(new QLabel(tr("Song Track:"), this));
	songRow->addWidget(m_songTrackCombo, 1);
	songRow->addWidget(m_newGmTrackBtn);
	m_songTargetWidget->setVisible(false);
	root->addWidget(m_songTargetWidget);

	// Middle area: X/Y Pad on left, Feel controls + Lane toggles on right
	auto* midRow = new QHBoxLayout();
	midRow->setSpacing(12);

	auto* padCol = new QVBoxLayout();
	m_xyPad = new GrooveXYPad(this);
	m_feelReadout = new QLabel(this);
	m_feelReadout->setAlignment(Qt::AlignCenter);
	m_feelReadout->setStyleSheet(QStringLiteral("color: #9aa4b6; font-size: 11px;"));
	padCol->addWidget(m_xyPad, 1);
	padCol->addWidget(m_feelReadout);
	midRow->addLayout(padCol, 1);

	auto* ctrlCol = new QVBoxLayout();
	auto* feelBox = new QGroupBox(tr("Groove Feel"), this);
	auto* feelForm = new QFormLayout(feelBox);

	m_swingSlider = new QSlider(Qt::Horizontal, this);
	m_swingSlider->setRange(0, 60);
	m_swingSlider->setValue(8);
	feelForm->addRow(tr("Swing:"), m_swingSlider);

	m_humanizeSlider = new QSlider(Qt::Horizontal, this);
	m_humanizeSlider->setRange(0, 100);
	m_humanizeSlider->setValue(12);
	feelForm->addRow(tr("Humanize:"), m_humanizeSlider);

	m_fillSlider = new QSlider(Qt::Horizontal, this);
	m_fillSlider->setRange(0, 100);
	m_fillSlider->setValue(50);
	feelForm->addRow(tr("Fills:"), m_fillSlider);

	auto* barRow = new QHBoxLayout();
	m_barsCombo = new QComboBox(this);
	m_barsCombo->addItem(QStringLiteral("1 bar (16 steps)"), 1);
	m_barsCombo->addItem(QStringLiteral("2 bars (32 steps)"), 2);
	m_barsCombo->addItem(QStringLiteral("4 bars (64 steps)"), 4);
	m_barsCombo->addItem(QStringLiteral("8 bars (128 steps)"), 8);
	m_barsCombo->setCurrentIndex(0);
	barRow->addWidget(m_barsCombo);

	m_startBarSpin = new QSpinBox(this);
	m_startBarSpin->setRange(1, 128);
	m_startBarSpin->setValue(1);
	m_startBarSpin->setPrefix(tr("At bar "));
	m_startBarSpin->setVisible(false);
	barRow->addWidget(m_startBarSpin);
	feelForm->addRow(tr("Length:"), barRow);

	auto* mutateBtn = new QPushButton(tr("Variation (Seed #1)"), this);
	connect(mutateBtn, &QPushButton::clicked, this, [this, mutateBtn]() {
		onMutateClicked();
		mutateBtn->setText(tr("Variation (Seed #%1)").arg(m_seed));
	});
	feelForm->addRow(mutateBtn);
	ctrlCol->addWidget(feelBox);

	auto* kitBox = new QGroupBox(tr("Active Voices"), this);
	auto* kitRow = new QHBoxLayout(kitBox);
	m_kickCheck = new QCheckBox(tr("Kick"), this);
	m_snareCheck = new QCheckBox(tr("Snare"), this);
	m_hatsCheck = new QCheckBox(tr("Hats"), this);
	m_percCheck = new QCheckBox(tr("Perc"), this);
	m_kickCheck->setChecked(true);
	m_snareCheck->setChecked(true);
	m_hatsCheck->setChecked(true);
	m_percCheck->setChecked(true);
	kitRow->addWidget(m_kickCheck);
	kitRow->addWidget(m_snareCheck);
	kitRow->addWidget(m_hatsCheck);
	kitRow->addWidget(m_percCheck);
	ctrlCol->addWidget(kitBox);

	m_liveApplyCheck = new QCheckBox(tr("Live-update Pattern steps while dragging"), this);
	m_liveApplyCheck->setChecked(true);
	ctrlCol->addWidget(m_liveApplyCheck);
	ctrlCol->addStretch(1);

	midRow->addLayout(ctrlCol, 1);
	root->addLayout(midRow, 1);

	// Live pattern preview strip
	m_previewStrip = new GroovePreviewStrip(this);
	root->addWidget(m_previewStrip);

	// Bottom buttons
	auto* bottomRow = new QHBoxLayout();
	m_statusLabel = new QLabel(this);
	m_statusLabel->setStyleSheet(QStringLiteral("color: #9aa4b6;"));
	bottomRow->addWidget(m_statusLabel, 1);

	m_playBtn = new QPushButton(tr("Play Pattern"), this);
	m_applyBtn = new QPushButton(tr("Apply to Pattern"), this);
	auto* closeBtn = new QPushButton(tr("Close"), this);
	m_applyBtn->setDefault(true);

	bottomRow->addWidget(m_playBtn);
	bottomRow->addWidget(m_applyBtn);
	bottomRow->addWidget(closeBtn);
	root->addLayout(bottomRow);

	// Wire signals
	connect(m_targetModeCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
		this, &GrooveDesignerDialog::onTargetModeChanged);
	connect(m_styleCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
		this, &GrooveDesignerDialog::onStyleChanged);
	connect(m_xyPad, &GrooveXYPad::feelChanged, this, [this](float, float) { onParamsEdited(); });
	connect(m_swingSlider, &QSlider::valueChanged, this, &GrooveDesignerDialog::onParamsEdited);
	connect(m_humanizeSlider, &QSlider::valueChanged, this, &GrooveDesignerDialog::onParamsEdited);
	connect(m_fillSlider, &QSlider::valueChanged, this, &GrooveDesignerDialog::onParamsEdited);
	connect(m_barsCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
		this, &GrooveDesignerDialog::onParamsEdited);
	connect(m_kickCheck, &QCheckBox::toggled, this, &GrooveDesignerDialog::onParamsEdited);
	connect(m_snareCheck, &QCheckBox::toggled, this, &GrooveDesignerDialog::onParamsEdited);
	connect(m_hatsCheck, &QCheckBox::toggled, this, &GrooveDesignerDialog::onParamsEdited);
	connect(m_percCheck, &QCheckBox::toggled, this, &GrooveDesignerDialog::onParamsEdited);
	connect(m_loadKitBtn, &QPushButton::clicked, this, &GrooveDesignerDialog::onLoadStyleKitClicked);
	connect(m_autoMapBtn, &QPushButton::clicked, this, &GrooveDesignerDialog::onAutoMapClicked);
	connect(m_playBtn, &QPushButton::clicked, this, &GrooveDesignerDialog::onPlayToggleClicked);
	connect(m_applyBtn, &QPushButton::clicked, this, &GrooveDesignerDialog::onApplyClicked);
	connect(m_newGmTrackBtn, &QPushButton::clicked, this, &GrooveDesignerDialog::onNewSongGmTrackClicked);
	connect(closeBtn, &QPushButton::clicked, this, &QDialog::close);

	if (auto* song = Engine::getSong())
	{
		connect(song, &Song::playbackStateChanged, this, &GrooveDesignerDialog::updatePlayButtonState);
	}
	if (auto* ps = Engine::patternStore())
	{
		connect(ps, &PatternStore::trackUpdated, this, [this]() {
			if (isVisible() && !m_updatingUi) { refreshPatternTrackCombos(); }
		});
	}

	refreshSources();
	onStyleChanged(0);
	updatePlayButtonState();
}

void GrooveDesignerDialog::showEvent(QShowEvent* event)
{
	QDialog::showEvent(event);
	refreshSources();
	updatePlayButtonState();
}

GrooveDesignerDialog::TargetMode GrooveDesignerDialog::currentTargetMode() const
{
	return static_cast<TargetMode>(m_targetModeCombo->currentData().toInt());
}

GrooveParams GrooveDesignerDialog::currentParams() const
{
	GrooveParams p;
	p.style = static_cast<GrooveStyle>(m_styleCombo->currentData().toInt());
	p.complexity = m_xyPad->complexity();
	p.intensity = m_xyPad->intensity();
	p.swing = static_cast<float>(m_swingSlider->value()) / 100.0f;
	p.humanize = static_cast<float>(m_humanizeSlider->value()) / 100.0f;
	p.fillAmount = static_cast<float>(m_fillSlider->value()) / 100.0f;
	p.bars = m_barsCombo->currentData().toInt();
	p.seed = m_seed;
	p.enableKick = m_kickCheck->isChecked();
	p.enableSnare = m_snareCheck->isChecked();
	p.enableHats = m_hatsCheck->isChecked();
	p.enablePerc = m_percCheck->isChecked();
	return p;
}

PatternDrumMapping GrooveDesignerDialog::currentPatternMapping() const
{
	PatternDrumMapping mapping;
	auto* ps = Engine::patternStore();
	if (!ps) { return mapping; }

	const auto& tracks = ps->tracks();
	for (int i = 0; i < kDrumRoleCount; ++i)
	{
		QComboBox* combo = m_roleCombos[i];
		if (!combo || combo->count() == 0) { continue; }
		const quintptr ptr = combo->currentData().value<quintptr>();
		auto* candidate = reinterpret_cast<InstrumentTrack*>(ptr);
		if (candidate && std::ranges::find(tracks, static_cast<Track*>(candidate)) != tracks.end())
		{
			mapping.setTrackForRole(static_cast<DrumRole>(i), candidate);
		}
	}
	return mapping;
}

void GrooveDesignerDialog::refreshSources()
{
	refreshPatternTrackCombos();
	refreshSongTrackList();
}

void GrooveDesignerDialog::refreshPatternTrackCombos(const PatternDrumMapping* overrideMapping)
{
	auto* ps = Engine::patternStore();
	if (!ps) { return; }

	m_updatingUi = true;

	const int curPat = std::max(0, ps->currentPattern());
	m_patternInfoLabel->setText(tr("Active Pattern: Pattern %1").arg(curPat));

	// Preserve current selections unless an explicit overrideMapping is supplied or nothing is mapped yet
	PatternDrumMapping desired = overrideMapping ? *overrideMapping : currentPatternMapping();
	if (!overrideMapping && !desired.hasAnyTrack())
	{
		desired = GrooveGenerator::autoDetectPatternTracks(ps);
	}

	std::vector<InstrumentTrack*> patternTracks;
	for (Track* t : ps->tracks())
	{
		if (t && t->type() == Track::Type::Instrument)
		{
			patternTracks.push_back(static_cast<InstrumentTrack*>(t));
		}
	}

	for (int i = 0; i < kDrumRoleCount; ++i)
	{
		QComboBox* combo = m_roleCombos[i];
		if (!combo) { continue; }
		combo->clear();
		combo->addItem(tr("(None / Skip)"), QVariant::fromValue<quintptr>(0));

		InstrumentTrack* target = desired.trackForRole(static_cast<DrumRole>(i));
		int selectIdx = 0;
		for (InstrumentTrack* it : patternTracks)
		{
			const int row = combo->count();
			combo->addItem(it->name(), QVariant::fromValue(reinterpret_cast<quintptr>(it)));
			if (target && it == target)
			{
				selectIdx = row;
			}
		}
		combo->setCurrentIndex(selectIdx);
	}

	m_updatingUi = false;
}

void GrooveDesignerDialog::refreshSongTrackList(InstrumentTrack* selectTrack)
{
	m_updatingUi = true;
	m_songTrackCombo->clear();
	auto* song = Engine::getSong();
	if (song)
	{
		int selectIdx = 0;
		for (Track* t : song->tracks())
		{
			if (t && t->type() == Track::Type::Instrument)
			{
				auto* it = static_cast<InstrumentTrack*>(t);
				const int row = m_songTrackCombo->count();
				m_songTrackCombo->addItem(it->name(), QVariant::fromValue(reinterpret_cast<quintptr>(it)));
				if (selectTrack && it == selectTrack) { selectIdx = row; }
			}
		}
		if (m_songTrackCombo->count() > 0)
		{
			m_songTrackCombo->setCurrentIndex(selectIdx);
		}
	}
	m_updatingUi = false;
}

InstrumentTrack* GrooveDesignerDialog::selectedSongTrack() const
{
	if (m_songTrackCombo->count() == 0) { return nullptr; }
	const quintptr ptr = m_songTrackCombo->currentData().value<quintptr>();
	auto* target = reinterpret_cast<InstrumentTrack*>(ptr);
	auto* song = Engine::getSong();
	if (!song) { return nullptr; }
	for (Track* t : song->tracks())
	{
		if (t == target) { return target; }
	}
	return nullptr;
}

void GrooveDesignerDialog::updateStyleKitButtonLabel()
{
	const auto style = static_cast<GrooveStyle>(m_styleCombo->currentData().toInt());
	const auto preset = GrooveGenerator::kitPresetForStyle(style);
	m_loadKitBtn->setText(tr("Load %1").arg(preset.kitName));
	m_loadKitBtn->setToolTip(
		tr("Load 5 bundled %1 drum samples into the Pattern Editor and map all Groove Designer lanes")
			.arg(preset.category));
}

void GrooveDesignerDialog::onTargetModeChanged(int)
{
	const bool isPattern = (currentTargetMode() == TargetMode::PatternEditor);
	m_patternMapBox->setVisible(isPattern);
	m_songTargetWidget->setVisible(!isPattern);
	m_startBarSpin->setVisible(!isPattern);
	m_playBtn->setVisible(isPattern);
	m_applyBtn->setText(isPattern ? tr("Apply to Pattern") : tr("Apply to Track"));
	m_liveApplyCheck->setText(isPattern
		? tr("Live-update Pattern steps while dragging")
		: tr("Live-update selected Song track while dragging"));
	refreshSources();
}

void GrooveDesignerDialog::onStyleChanged(int)
{
	const auto style = static_cast<GrooveStyle>(m_styleCombo->currentData().toInt());
	const auto info = GrooveGenerator::styleInfo(style);
	m_styleDescLabel->setText(info.description);
	updateStyleKitButtonLabel();

	m_updatingUi = true;
	m_swingSlider->setValue(static_cast<int>(std::lround(info.defaultSwing * 100.0f)));
	m_updatingUi = false;

	onParamsEdited();
}

void GrooveDesignerDialog::onParamsEdited()
{
	if (m_updatingUi) { return; }
	refreshPreview();

	if (m_liveApplyCheck && m_liveApplyCheck->isChecked())
	{
		if (currentTargetMode() == TargetMode::PatternEditor)
		{
			auto* ps = Engine::patternStore();
			const PatternDrumMapping mapping = currentPatternMapping();
			if (ps && mapping.hasAnyTrack())
			{
				const int pat = std::max(0, ps->currentPattern());
				const int hits = GrooveGenerator::applyToPattern(ps, pat, currentParams(), mapping);
				m_statusLabel->setText(tr("Live-updated Pattern %1 (%2 step hits)").arg(pat).arg(hits));
			}
			else
			{
				m_statusLabel->setText(tr("Map Pattern tracks above or click '%1'").arg(m_loadKitBtn->text()));
			}
		}
		else if (InstrumentTrack* track = selectedSongTrack())
		{
			const int count = GrooveGenerator::applyToTrack(track, currentParams(), m_startBarSpin->value() - 1);
			m_statusLabel->setText(tr("Live-updated '%1' (%2 hits)").arg(track->name()).arg(count));
		}
	}
}

void GrooveDesignerDialog::onMutateClicked()
{
	++m_seed;
	onParamsEdited();
}

void GrooveDesignerDialog::onLoadStyleKitClicked()
{
	auto* ps = Engine::patternStore();
	if (!ps) { return; }

	const GrooveParams params = currentParams();
	const auto preset = GrooveGenerator::kitPresetForStyle(params.style);
	const PatternDrumMapping mapping = GrooveGenerator::loadStyleDrumKit(ps, params.style, false);
	refreshPatternTrackCombos(&mapping);

	const int pat = std::max(0, ps->currentPattern());
	const int hits = GrooveGenerator::applyToPattern(ps, pat, params, mapping);
	m_statusLabel->setText(
		tr("Loaded %1 into Pattern %2 (%3 step hits)").arg(preset.kitName).arg(pat).arg(hits));
}

void GrooveDesignerDialog::onAutoMapClicked()
{
	auto* ps = Engine::patternStore();
	if (!ps) { return; }

	const PatternDrumMapping detected = GrooveGenerator::autoDetectPatternTracks(ps);
	refreshPatternTrackCombos(&detected);

	int mappedCount = 0;
	for (int i = 0; i < kDrumRoleCount; ++i)
	{
		if (detected.trackForRole(static_cast<DrumRole>(i)) != nullptr) { ++mappedCount; }
	}
	m_statusLabel->setText(tr("Auto-mapped %1 Pattern track(s)").arg(mappedCount));
	onParamsEdited();
}

void GrooveDesignerDialog::onPlayToggleClicked()
{
	auto* song = Engine::getSong();
	if (!song) { return; }

	if (song->isPlaying() && song->playMode() == Song::PlayMode::Pattern)
	{
		song->stop();
	}
	else
	{
		// Ensure Pattern Editor has the current groove applied before starting audition
		if (currentTargetMode() == TargetMode::PatternEditor)
		{
			auto* ps = Engine::patternStore();
			const PatternDrumMapping mapping = currentPatternMapping();
			if (ps && mapping.hasAnyTrack())
			{
				GrooveGenerator::applyToPattern(ps, std::max(0, ps->currentPattern()), currentParams(), mapping);
			}
		}
		song->playPattern();
	}
	updatePlayButtonState();
}

void GrooveDesignerDialog::updatePlayButtonState()
{
	if (!m_playBtn) { return; }
	auto* song = Engine::getSong();
	const bool playingPattern = song && song->isPlaying() && song->playMode() == Song::PlayMode::Pattern;
	m_playBtn->setText(playingPattern ? tr("Stop Pattern") : tr("Play Pattern"));
}

void GrooveDesignerDialog::onApplyClicked()
{
	if (currentTargetMode() == TargetMode::PatternEditor)
	{
		auto* ps = Engine::patternStore();
		if (!ps) { return; }

		PatternDrumMapping mapping = currentPatternMapping();
		if (!mapping.hasAnyTrack())
		{
			onLoadStyleKitClicked();
			return;
		}
		const int pat = std::max(0, ps->currentPattern());
		const int hits = GrooveGenerator::applyToPattern(ps, pat, currentParams(), mapping);
		m_statusLabel->setText(tr("Applied %1 step hits to Pattern %2").arg(hits).arg(pat));
	}
	else
	{
		InstrumentTrack* track = selectedSongTrack();
		if (!track)
		{
			onNewSongGmTrackClicked();
			return;
		}
		const int count = GrooveGenerator::applyToTrack(track, currentParams(), m_startBarSpin->value() - 1);
		m_statusLabel->setText(tr("Applied %1 hits to '%2'").arg(count).arg(track->name()));
	}
}

void GrooveDesignerDialog::onNewSongGmTrackClicked()
{
	auto* song = Engine::getSong();
	if (!song) { return; }

	auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
	if (!track) { return; }

	const GrooveParams params = currentParams();
	const auto info = GrooveGenerator::styleInfo(params.style);

	const QString sf2 = ConfigManager::inst()->sf2File();
	if (!sf2.isEmpty() && QFileInfo::exists(sf2))
	{
		track->loadInstrument(QStringLiteral("sf2player"));
	}
	else
	{
		track->loadInstrument(QStringLiteral("kicker"));
	}
	track->setName(tr("%1 Drums").arg(info.displayName));

	const int count = GrooveGenerator::applyToTrack(track, params, m_startBarSpin->value() - 1);
	refreshSongTrackList(track);
	m_statusLabel->setText(tr("Created '%1' with %2 hits").arg(track->name()).arg(count));
}

void GrooveDesignerDialog::refreshPreview()
{
	const GrooveParams params = currentParams();
	const auto notes = GrooveGenerator::generate(params);
	m_previewStrip->setNotes(notes, params.bars);
	m_feelReadout->setText(
		tr("Complexity: %1%  |  Intensity: %2%  |  %3 hits")
			.arg(static_cast<int>(std::lround(params.complexity * 100.0f)))
			.arg(static_cast<int>(std::lround(params.intensity * 100.0f)))
			.arg(notes.size()));
}

} // namespace lmms::gui
