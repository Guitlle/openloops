/*
 * GrooveDesignerDialog.cpp - Simplified </> Live-Code Rhythm & Groove Designer UI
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
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPlainTextEdit>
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
	setMinimumSize(200, 170);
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

	p.setPen(QPen(QColor(56, 211, 159, 100), 1, Qt::DashLine));
	p.drawLine(QPointF(px, r.top() + 4), QPointF(px, r.bottom() - 4));
	p.drawLine(QPointF(r.left() + 4, py), QPointF(r.right() - 4, py));

	p.setPen(Qt::NoPen);
	p.setBrush(QColor(56, 211, 159, 55));
	p.drawEllipse(QPointF(px, py), 15.0, 15.0);

	p.setPen(QPen(QColor(235, 255, 248), 2.0));
	p.setBrush(QColor(46, 204, 150));
	p.drawEllipse(QPointF(px, py), 8.0, 8.0);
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
// GrooveDesignerDialog
// ============================================================================

GrooveDesignerDialog::GrooveDesignerDialog(QWidget* parent)
	: QDialog(parent)
{
	setWindowTitle(tr("Groove Designer (</>)"));
	resize(540, 440);

	auto* root = new QVBoxLayout(this);
	root->setSpacing(8);

	// Row 1: Target Pattern + Target Track (kit is handled inside DrumRack)
	auto* targetRow = new QHBoxLayout();
	targetRow->setSpacing(6);

	m_patternCombo = new QComboBox(this);
	m_patternCombo->setToolTip(tr("Target Pattern in the Pattern Editor"));
	targetRow->addWidget(new QLabel(tr("Pattern:"), this));
	targetRow->addWidget(m_patternCombo, 1);

	targetRow->addSpacing(8);
	m_drumTrackCombo = new QComboBox(this);
	m_drumTrackCombo->setToolTip(tr("Target DrumRack or instrument track in the Pattern Editor (select kits in DrumRack)"));
	targetRow->addWidget(new QLabel(tr("Track:"), this));
	targetRow->addWidget(m_drumTrackCombo, 1);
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

	styleRow->addSpacing(8);
	m_sectionCombo = new QComboBox(this);
	for (const auto& sinfo : GrooveGenerator::sections())
	{
		m_sectionCombo->addItem(sinfo.displayName, static_cast<int>(sinfo.section));
	}
	styleRow->addWidget(new QLabel(tr("Section:"), this));
	styleRow->addWidget(m_sectionCombo, 1);
	root->addLayout(styleRow);

	m_styleDescLabel = new QLabel(this);
	m_styleDescLabel->setStyleSheet(QStringLiteral("color: #9aa4b6; font-size: 11px;"));
	root->addWidget(m_styleDescLabel);

	// Middle: X/Y Feel Pad (left) + Simple Controls (right)
	auto* midRow = new QHBoxLayout();
	midRow->setSpacing(10);

	auto* padCol = new QVBoxLayout();
	m_xyPad = new GrooveXYPad(this);
	m_feelReadout = new QLabel(this);
	m_feelReadout->setAlignment(Qt::AlignCenter);
	m_feelReadout->setStyleSheet(QStringLiteral("color: #9aa4b6; font-size: 11px;"));
	padCol->addWidget(m_xyPad, 1);
	padCol->addWidget(m_feelReadout);
	midRow->addLayout(padCol, 1);

	auto* ctrlCol = new QVBoxLayout();
	ctrlCol->setSpacing(8);

	// Swing row
	auto* swingRow = new QHBoxLayout();
	swingRow->addWidget(new QLabel(tr("Swing:"), this));
	m_swingSlider = new QSlider(Qt::Horizontal, this);
	m_swingSlider->setRange(0, 60);
	m_swingSlider->setValue(8);
	m_swingValueLabel = new QLabel(QStringLiteral("8%"), this);
	m_swingValueLabel->setFixedWidth(30);
	m_swingValueLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
	swingRow->addWidget(m_swingSlider, 1);
	swingRow->addWidget(m_swingValueLabel);
	ctrlCol->addLayout(swingRow);

	// Variation button
	m_mutateBtn = new QPushButton(tr("Variation (Seed #1)"), this);
	m_mutateBtn->setToolTip(tr("Cycle groove variation seed"));
	ctrlCol->addWidget(m_mutateBtn);

	// Active Voices (2x2)
	auto* voiceBox = new QGroupBox(tr("Voices"), this);
	auto* voiceGrid = new QGridLayout(voiceBox);
	voiceGrid->setContentsMargins(8, 6, 8, 6);
	m_kickCheck = new QCheckBox(tr("Kick"), this);
	m_snareCheck = new QCheckBox(tr("Snare"), this);
	m_hatsCheck = new QCheckBox(tr("Hats"), this);
	m_percCheck = new QCheckBox(tr("Perc"), this);
	m_kickCheck->setChecked(true);
	m_snareCheck->setChecked(true);
	m_hatsCheck->setChecked(true);
	m_percCheck->setChecked(true);
	voiceGrid->addWidget(m_kickCheck, 0, 0);
	voiceGrid->addWidget(m_snareCheck, 0, 1);
	voiceGrid->addWidget(m_hatsCheck, 1, 0);
	voiceGrid->addWidget(m_percCheck, 1, 1);
	ctrlCol->addWidget(voiceBox);
	ctrlCol->addStretch(1);

	midRow->addLayout(ctrlCol, 1);
	root->addLayout(midRow, 1);

	// Live </> Text Pattern Preview (editable before applying)
	auto* codeLabel = new QLabel(tr("</> Pattern (editable):"), this);
	codeLabel->setStyleSheet(QStringLiteral("color: #7dd3fc; font-size: 11px; font-weight: 600;"));
	root->addWidget(codeLabel);

	m_codePreviewEdit = new QPlainTextEdit(this);
	m_codePreviewEdit->setFixedHeight(64);
	m_codePreviewEdit->setStyleSheet(QStringLiteral(
		"QPlainTextEdit { background: #141821; color: #e2e8f0; border: 1px solid #334155;"
		" border-radius: 5px; padding: 4px 6px; font-family: monospace; font-size: 11px; }"));
	root->addWidget(m_codePreviewEdit);

	// Bottom row
	auto* bottomRow = new QHBoxLayout();
	m_statusLabel = new QLabel(this);
	m_statusLabel->setStyleSheet(QStringLiteral("color: #9aa4b6; font-size: 11px;"));
	bottomRow->addWidget(m_statusLabel, 1);

	m_playBtn = new QPushButton(tr("Play Pattern"), this);
	m_applyBtn = new QPushButton(tr("Apply </> Pattern"), this);
	auto* closeBtn = new QPushButton(tr("Close"), this);
	m_applyBtn->setDefault(true);
	m_applyBtn->setStyleSheet(QStringLiteral(
		"QPushButton { background: #1E3A5F; color: #E2E8F0; border: 1px solid #38BDF8;"
		" border-radius: 4px; padding: 4px 12px; font-weight: 600; }"
		"QPushButton:hover { background: #264B7A; color: #FFFFFF; }"));

	bottomRow->addWidget(m_playBtn);
	bottomRow->addWidget(m_applyBtn);
	bottomRow->addWidget(closeBtn);
	root->addLayout(bottomRow);

	// Wire signals
	connect(m_patternCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
		this, &GrooveDesignerDialog::onPatternChanged);
	connect(m_styleCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
		this, &GrooveDesignerDialog::onStyleChanged);
	connect(m_sectionCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
		this, &GrooveDesignerDialog::onParamsEdited);
	connect(m_xyPad, &GrooveXYPad::feelChanged, this, [this](float, float) { onParamsEdited(); });
	connect(m_swingSlider, &QSlider::valueChanged, this, [this](int v) {
		if (m_swingValueLabel) { m_swingValueLabel->setText(QStringLiteral("%1%").arg(v)); }
		onParamsEdited();
	});
	connect(m_mutateBtn, &QPushButton::clicked, this, &GrooveDesignerDialog::onMutateClicked);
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

	const auto style = static_cast<GrooveStyle>(m_styleCombo->currentData().toInt());
	const auto info = GrooveGenerator::styleInfo(style);
	m_styleDescLabel->setText(info.description);
	m_updatingUi = true;
	const int defSwing = static_cast<int>(std::lround(info.defaultSwing * 100.0f));
	m_swingSlider->setValue(defSwing);
	m_swingValueLabel->setText(QStringLiteral("%1%").arg(defSwing));
	m_updatingUi = false;
	refreshPreview();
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
	p.humanize = 0.0f;
	p.fillAmount = 0.45f;
	p.bars = 2;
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

	if (auto* ps = Engine::patternStore())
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
		// Prefer DrumRack tracks first, then any other instrument tracks in Pattern Editor
		std::vector<InstrumentTrack*> drumTracks;
		std::vector<InstrumentTrack*> otherTracks;
		for (Track* t : ps->tracks())
		{
			if (!t || t->type() != Track::Type::Instrument) { continue; }
			auto* it = static_cast<InstrumentTrack*>(t);
			const bool isDrumRack = it->instrument()
				&& it->instrument()->descriptor()
				&& it->instrument()->descriptor()->name
				&& QLatin1String(it->instrument()->descriptor()->name) == QLatin1String("drumrack");
			if (isDrumRack) { drumTracks.push_back(it); }
			else { otherTracks.push_back(it); }
		}

		auto addTrack = [&](InstrumentTrack* it) {
			const int row = m_drumTrackCombo->count();
			m_drumTrackCombo->addItem(it->name(), QVariant::fromValue(reinterpret_cast<quintptr>(it)));
			if (selectTrack && it == selectTrack) { selectIdx = row; }
		};
		for (auto* it : drumTracks) { addTrack(it); }
		for (auto* it : otherTracks) { addTrack(it); }

		if (m_drumTrackCombo->count() == 0)
		{
			m_drumTrackCombo->addItem(tr("(Add a DrumRack in Pattern Editor)"), QVariant::fromValue(quintptr{0}));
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

void GrooveDesignerDialog::onStyleChanged(int)
{
	const auto style = static_cast<GrooveStyle>(m_styleCombo->currentData().toInt());
	const auto info = GrooveGenerator::styleInfo(style);
	m_styleDescLabel->setText(info.description);

	m_updatingUi = true;
	const int defSwing = static_cast<int>(std::lround(info.defaultSwing * 100.0f));
	m_swingSlider->setValue(defSwing);
	m_swingValueLabel->setText(QStringLiteral("%1%").arg(defSwing));
	m_updatingUi = false;

	onParamsEdited();
}

void GrooveDesignerDialog::onParamsEdited()
{
	if (m_updatingUi) { return; }
	refreshPreview();
}

void GrooveDesignerDialog::onMutateClicked()
{
	++m_seed;
	if (m_mutateBtn)
	{
		m_mutateBtn->setText(tr("Variation (Seed #%1)").arg(m_seed));
	}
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
		if (auto* ps = Engine::patternStore())
		{
			if (InstrumentTrack* track = selectedDrumTrack())
			{
				const QString text = m_codePreviewEdit ? m_codePreviewEdit->toPlainText().trimmed() : QString();
				GrooveGenerator::applyCodeToPatternDrumRack(
					ps, std::max(0, ps->currentPattern()), track, currentParams(), text);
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
		m_statusLabel->setText(tr("Add a DrumRack track in the Pattern Editor first"));
		return;
	}

	const int pat = std::max(0, ps->currentPattern());
	const QString text = m_codePreviewEdit ? m_codePreviewEdit->toPlainText().trimmed() : QString();
	const bool ok = GrooveGenerator::applyCodeToPatternDrumRack(ps, pat, track, currentParams(), text);
	m_statusLabel->setText(ok
		? tr("Applied </> pattern to Pattern %1 on '%2'").arg(pat).arg(track->name())
		: tr("Pattern applied with syntax warning — check </> text"));
}

void GrooveDesignerDialog::refreshPreview()
{
	const GrooveParams params = currentParams();
	const GrooveCodePattern code = GrooveGenerator::generateCodePattern(params);
	if (m_codePreviewEdit)
	{
		m_codePreviewEdit->setPlainText(code.notes);
	}
	m_feelReadout->setText(
		tr("Complexity: %1%  ·  Intensity: %2%")
			.arg(static_cast<int>(std::lround(params.complexity * 100.0f)))
			.arg(static_cast<int>(std::lround(params.intensity * 100.0f))));
}

} // namespace lmms::gui
