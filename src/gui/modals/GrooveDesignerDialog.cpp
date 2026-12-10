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
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QShowEvent>
#include <QSlider>
#include <QVBoxLayout>

#include "Engine.h"
#include "Instrument.h"
#include "InstrumentTrack.h"
#include "PatternStore.h"
#include "PatternTrack.h"
#include "Plugin.h"
#include "Song.h"
#include "Track.h"

namespace lmms::gui
{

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
		else if (n.key == GmDrumKey::Snare || n.key == GmDrumKey::Clap || n.key == GmDrumKey::GhostSnare) { row = 2; }
		else if (n.key == GmDrumKey::ClosedHat || n.key == GmDrumKey::OpenHat
			|| n.key == GmDrumKey::PedalHat || n.key == GmDrumKey::Crash || n.key == GmDrumKey::Ride) { row = 0; }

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
	resize(640, 520);

	auto* root = new QVBoxLayout(this);
	root->setSpacing(9);

	const QString accentBtnStyle = QStringLiteral(
		"QPushButton { background: #1E3A5F; color: #E2E8F0; border: 1px solid #38BDF8; border-radius: 4px; padding: 3px 10px; font-weight: 600; }"
		"QPushButton:hover { background: #264B7A; color: #FFFFFF; }");

	// Row 1: Pattern selector + New Pattern + DrumRack track selector + New DrumRack
	auto* targetRow = new QHBoxLayout();
	targetRow->setSpacing(6);

	m_patternCombo = new QComboBox(this);
	m_patternCombo->setToolTip(tr("Active Pattern in the Pattern Editor (repeatable in Song Editor)"));
	m_newPatternBtn = new QPushButton(tr("+ New Pattern"), this);
	m_newPatternBtn->setStyleSheet(accentBtnStyle);
	m_newPatternBtn->setToolTip(tr("Create a new Pattern for the current section and apply this groove"));

	targetRow->addWidget(new QLabel(tr("Pattern:"), this));
	targetRow->addWidget(m_patternCombo, 1);
	targetRow->addWidget(m_newPatternBtn);

	m_drumTrackCombo = new QComboBox(this);
	m_drumTrackCombo->setToolTip(tr("DrumRack instrument track inside the Pattern Editor"));
	m_newDrumRackBtn = new QPushButton(tr("+ New DrumRack"), this);
	m_newDrumRackBtn->setStyleSheet(accentBtnStyle);
	m_newDrumRackBtn->setToolTip(tr("Add a new DrumRack with a style-matched kit to the Pattern Editor"));

	targetRow->addSpacing(8);
	targetRow->addWidget(new QLabel(tr("DrumRack:"), this));
	targetRow->addWidget(m_drumTrackCombo, 1);
	targetRow->addWidget(m_newDrumRackBtn);
	root->addLayout(targetRow);

	// Row 2: Style + Section
	auto* styleRow = new QHBoxLayout();
	styleRow->setSpacing(6);

	m_styleCombo = new QComboBox(this);
	for (const auto& info : GrooveGenerator::styles())
	{
		m_styleCombo->addItem(
			QStringLiteral("%1 (%2 BPM)").arg(info.displayName).arg(info.suggestedBpm),
			static_cast<int>(info.style));
	}
	styleRow->addWidget(new QLabel(tr("Style:"), this));
	styleRow->addWidget(m_styleCombo, 1);

	m_sectionCombo = new QComboBox(this);
	for (const auto& sinfo : GrooveGenerator::sections())
	{
		m_sectionCombo->addItem(sinfo.displayName, static_cast<int>(sinfo.section));
	}
	m_sectionCombo->setToolTip(tr("Song section feel: Verse/Main, Intro, Chorus, Bridge, Breakdown, or Transition/Build"));
	styleRow->addSpacing(8);
	styleRow->addWidget(new QLabel(tr("Section:"), this));
	styleRow->addWidget(m_sectionCombo, 1);
	root->addLayout(styleRow);

	m_styleDescLabel = new QLabel(this);
	m_styleDescLabel->setStyleSheet(QStringLiteral("color: #9aa4b6; font-size: 11px;"));
	root->addWidget(m_styleDescLabel);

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

	m_barsCombo = new QComboBox(this);
	m_barsCombo->addItem(QStringLiteral("1 bar"), 1);
	m_barsCombo->addItem(QStringLiteral("2 bars"), 2);
	m_barsCombo->addItem(QStringLiteral("4 bars"), 4);
	m_barsCombo->addItem(QStringLiteral("8 bars"), 8);
	m_barsCombo->setCurrentIndex(1); // Default 2 bars for A/B phrasing
	feelForm->addRow(tr("Length:"), m_barsCombo);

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

	m_liveApplyCheck = new QCheckBox(tr("Live-update Pattern while dragging"), this);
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
	connect(m_patternCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
		this, &GrooveDesignerDialog::onPatternChanged);
	connect(m_newPatternBtn, &QPushButton::clicked, this, &GrooveDesignerDialog::onNewPatternClicked);
	connect(m_newDrumRackBtn, &QPushButton::clicked, this, &GrooveDesignerDialog::onNewDrumRackClicked);
	connect(m_styleCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
		this, &GrooveDesignerDialog::onStyleChanged);
	connect(m_sectionCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
		this, &GrooveDesignerDialog::onParamsEdited);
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
	connect(m_playBtn, &QPushButton::clicked, this, &GrooveDesignerDialog::onPlayToggleClicked);
	connect(m_applyBtn, &QPushButton::clicked, this, &GrooveDesignerDialog::onApplyClicked);
	connect(closeBtn, &QPushButton::clicked, this, &QDialog::close);

	if (auto* song = Engine::getSong())
	{
		connect(song, &Song::playbackStateChanged, this, &GrooveDesignerDialog::updatePlayButtonState);
	}
	if (auto* ps = Engine::patternStore())
	{
		connect(ps, &PatternStore::trackUpdated, this, [this]() {
			if (isVisible() && !m_updatingUi) { refreshSources(); }
		});
	}

	refreshSources();

	// Initialize style readout & preview without writing to any track on open
	{
		const auto style = static_cast<GrooveStyle>(m_styleCombo->currentData().toInt());
		const auto info = GrooveGenerator::styleInfo(style);
		m_styleDescLabel->setText(info.description);
		m_updatingUi = true;
		m_swingSlider->setValue(static_cast<int>(std::lround(info.defaultSwing * 100.0f)));
		m_updatingUi = false;
		refreshPreview();
	}
	updatePlayButtonState();
}

void GrooveDesignerDialog::selectDrumTrack(InstrumentTrack* track)
{
	refreshPatternList();
	refreshDrumTrackList(track);
}

void GrooveDesignerDialog::showEvent(QShowEvent* event)
{
	QDialog::showEvent(event);
	refreshSources();
	updatePlayButtonState();
}

GrooveParams GrooveDesignerDialog::currentParams() const
{
	GrooveParams p;
	p.style = static_cast<GrooveStyle>(m_styleCombo->currentData().toInt());
	p.section = static_cast<GrooveSection>(m_sectionCombo->currentData().toInt());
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

void GrooveDesignerDialog::refreshSources()
{
	refreshPatternList();
	refreshDrumTrackList(selectedDrumTrack());
}

void GrooveDesignerDialog::refreshPatternList(int selectPattern)
{
	m_updatingUi = true;
	m_patternCombo->clear();

	auto* ps = Engine::patternStore();
	if (ps)
	{
		const int count = std::max(1, ps->numOfPatterns());
		const int current = (selectPattern >= 0) ? selectPattern : std::clamp(ps->currentPattern(), 0, count - 1);
		for (int i = 0; i < count; ++i)
		{
			QString label = tr("Pattern %1").arg(i);
			if (auto* pt = PatternTrack::findPatternTrack(i); pt && !pt->name().isEmpty())
			{
				label = pt->name();
			}
			m_patternCombo->addItem(label, i);
		}
		m_patternCombo->setCurrentIndex(std::clamp(current, 0, m_patternCombo->count() - 1));
	}
	m_updatingUi = false;
}

void GrooveDesignerDialog::refreshDrumTrackList(InstrumentTrack* selectTrack)
{
	m_updatingUi = true;
	m_drumTrackCombo->clear();

	if (auto* ps = Engine::patternStore())
	{
		int selectIdx = -1;
		for (Track* t : ps->tracks())
		{
			if (!t || t->type() != Track::Type::Instrument) { continue; }
			auto* it = static_cast<InstrumentTrack*>(t);
			const bool isDrumRack = it->instrument()
				&& it->instrument()->descriptor()
				&& it->instrument()->descriptor()->name
				&& QLatin1String(it->instrument()->descriptor()->name) == QLatin1String("drumrack");
			if (!isDrumRack) { continue; }

			const int row = m_drumTrackCombo->count();
			m_drumTrackCombo->addItem(it->name(), QVariant::fromValue(reinterpret_cast<quintptr>(it)));
			if (selectTrack && it == selectTrack) { selectIdx = row; }
		}
		if (m_drumTrackCombo->count() == 0)
		{
			m_drumTrackCombo->addItem(tr("(No DrumRack — click + New DrumRack)"), QVariant::fromValue(quintptr{0}));
		}
		else
		{
			m_drumTrackCombo->setCurrentIndex(selectIdx >= 0 ? selectIdx : 0);
		}
	}
	m_updatingUi = false;
}

InstrumentTrack* GrooveDesignerDialog::selectedDrumTrack() const
{
	if (!m_drumTrackCombo || m_drumTrackCombo->count() == 0) { return nullptr; }
	const quintptr ptr = m_drumTrackCombo->currentData().value<quintptr>();
	if (ptr == 0) { return nullptr; }
	auto* target = reinterpret_cast<InstrumentTrack*>(ptr);
	auto* ps = Engine::patternStore();
	if (!ps) { return nullptr; }
	for (Track* t : ps->tracks())
	{
		if (t == target) { return target; }
	}
	return nullptr;
}

void GrooveDesignerDialog::onPatternChanged(int)
{
	if (m_updatingUi) { return; }
	auto* ps = Engine::patternStore();
	if (!ps || m_patternCombo->count() == 0) { return; }
	const int pat = std::max(0, m_patternCombo->currentData().toInt());
	ps->setCurrentPattern(pat);
}

void GrooveDesignerDialog::onNewPatternClicked()
{
	auto* song = Engine::getSong();
	auto* ps = Engine::patternStore();
	if (!song || !ps) { return; }

	song->addPatternTrack();
	const int newPat = std::max(0, ps->numOfPatterns() - 1);
	const GrooveParams params = currentParams();
	const auto secInfo = GrooveGenerator::sectionInfo(params.section);
	if (auto* pt = PatternTrack::findPatternTrack(newPat))
	{
		pt->setName(QStringLiteral("Pattern %1 - %2").arg(newPat).arg(secInfo.displayName));
	}
	ps->setCurrentPattern(newPat);
	refreshPatternList(newPat);

	InstrumentTrack* track = selectedDrumTrack();
	if (!track)
	{
		track = GrooveGenerator::createPatternDrumRackTrack(ps, params.style);
		refreshDrumTrackList(track);
	}
	if (track)
	{
		const int count = GrooveGenerator::applyToPatternDrumRack(ps, newPat, track, params);
		m_statusLabel->setText(tr("Created Pattern %1 (%2) with %3 hits")
			.arg(newPat).arg(secInfo.displayName).arg(count));
	}
}

void GrooveDesignerDialog::onStyleChanged(int)
{
	const auto style = static_cast<GrooveStyle>(m_styleCombo->currentData().toInt());
	const auto info = GrooveGenerator::styleInfo(style);
	m_styleDescLabel->setText(info.description);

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
		auto* ps = Engine::patternStore();
		if (ps)
		{
			if (InstrumentTrack* track = selectedDrumTrack())
			{
				const int pat = std::max(0, ps->currentPattern());
				const int count = GrooveGenerator::applyToPatternDrumRack(ps, pat, track, currentParams());
				m_statusLabel->setText(tr("Live-updated Pattern %1 on '%2' (%3 hits)")
					.arg(pat).arg(track->name()).arg(count));
			}
			else
			{
				m_statusLabel->setText(tr("Click '+ New DrumRack' or 'Apply to Pattern' to create a DrumRack"));
			}
		}
	}
}

void GrooveDesignerDialog::onMutateClicked()
{
	++m_seed;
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
		auto* ps = Engine::patternStore();
		if (ps)
		{
			if (InstrumentTrack* track = selectedDrumTrack())
			{
				GrooveGenerator::applyToPatternDrumRack(ps, std::max(0, ps->currentPattern()), track, currentParams());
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
	auto* ps = Engine::patternStore();
	if (!ps) { return; }

	InstrumentTrack* track = selectedDrumTrack();
	if (!track)
	{
		onNewDrumRackClicked();
		return;
	}
	const int pat = std::max(0, ps->currentPattern());
	const int count = GrooveGenerator::applyToPatternDrumRack(ps, pat, track, currentParams());
	m_statusLabel->setText(tr("Applied %1 hits to Pattern %2 on '%3'").arg(count).arg(pat).arg(track->name()));
}

void GrooveDesignerDialog::onNewDrumRackClicked()
{
	auto* ps = Engine::patternStore();
	if (!ps) { return; }

	const GrooveParams params = currentParams();
	InstrumentTrack* track = GrooveGenerator::createPatternDrumRackTrack(ps, params.style);
	if (!track) { return; }

	const int pat = std::max(0, ps->currentPattern());
	const int count = GrooveGenerator::applyToPatternDrumRack(ps, pat, track, params);
	refreshPatternList(pat);
	refreshDrumTrackList(track);
	m_statusLabel->setText(tr("Created '%1' in Pattern Editor (%2 hits on Pattern %3)")
		.arg(track->name()).arg(count).arg(pat));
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
