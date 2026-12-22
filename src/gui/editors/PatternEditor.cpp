/*
 * PatternEditor.cpp - basic main-window for editing patterns
 *
 * Copyright (c) 2004-2008 Tobias Doerffel <tobydox/at/users.sourceforge.net>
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

#include "PatternEditor.h"
#include "StudioHelp.h"
#include <QToolButton>

#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QDomElement>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QResizeEvent>
#include <QSpinBox>
#include <QTextEdit>
#include <QToolButton>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>
#include <cstdint>

#include "AutomationTrackView.h"
#include "ClipView.h"
#include "ComboBox.h"
#include "DataFile.h"
#include "embed.h"
#include "GrooveGenerator.h"
#include "GuiApplication.h"
#include "InstrumentTrack.h"
#include "MainWindow.h"
#include "MidiClip.h"
#include "MidiClipView.h"
#include "PatternStore.h"
#include "PatternTrack.h"
#include "ProjectJournal.h"
#include "Song.h"
#include "StringPairDrag.h"
#include "TimeLineWidget.h"
#include "TrackView.h"


namespace lmms::gui
{

namespace
{

constexpr int kPitchMinRel = -12;
constexpr int kPitchMaxRel = 24;

QString laneTabStyle()
{
	return QStringLiteral(
		"QPushButton { background: #1B2230; color: #94A3B8; border: 1px solid #334155; "
		"border-radius: 3px; padding: 1px 8px; font-size: 11px; font-weight: 600; }"
		"QPushButton:hover { color: #E2E8F0; border-color: #475569; }"
		"QPushButton:checked { background: #0284C7; color: #F8FAFC; border-color: #38BDF8; }");
}

QString compactActionBtnStyle()
{
	return QStringLiteral(
		"QPushButton { background: #1B2230; color: #CBD5E1; border: 1px solid #334155; "
		"border-radius: 3px; padding: 1px 7px; font-size: 11px; }"
		"QPushButton:hover { background: #263244; color: #F8FAFC; border-color: #38BDF8; }");
}

} // namespace


// ============================================================================
// StepGraphDrawer — Inline per-step Velocity / Pan / Pitch / Shift editor
//                   + adaptive Live-Code Companion Bar for `</>` Code rows
// ============================================================================

StepGraphDrawer::StepGraphDrawer(PatternEditor* editor, QWidget* parent) :
	QWidget(parent),
	m_editor(editor)
{
	setFixedHeight(124);
	setMouseTracking(true);

	m_headerWidget = new QWidget(this);
	m_headerWidget->setGeometry(0, 0, width(), canvasTop());
	m_headerWidget->setStyleSheet(QStringLiteral(
		"QWidget { background: #141923; border-top: 1px solid #2A3548; border-bottom: 1px solid #242E3F; }"));

	auto* hbox = new QHBoxLayout(m_headerWidget);
	hbox->setContentsMargins(8, 2, 8, 2);
	hbox->setSpacing(6);

	m_trackLabel = new QLabel(tr("No track selected"), m_headerWidget);
	m_trackLabel->setStyleSheet(QStringLiteral(
		"QLabel { color: #38BDF8; font-weight: 700; font-size: 11px; border: none; background: transparent; }"));
	m_trackLabel->setMinimumWidth(90);
	m_trackLabel->setMaximumWidth(160);
	hbox->addWidget(m_trackLabel);

	auto makeLaneBtn = [this](const QString& text, Lane lane) {
		auto* btn = new QPushButton(text, m_headerWidget);
		btn->setCheckable(true);
		btn->setFixedHeight(20);
		btn->setStyleSheet(laneTabStyle());
		connect(btn, &QPushButton::clicked, this, [this, lane]() { setLane(lane); });
		return btn;
	};
	m_velBtn = makeLaneBtn(tr("Velocity"), Lane::Velocity);
	m_panBtn = makeLaneBtn(tr("Pan"), Lane::Pan);
	m_pitchBtn = makeLaneBtn(tr("Pitch"), Lane::Pitch);
	m_shiftBtn = makeLaneBtn(tr("Shift"), Lane::Shift);
	m_velBtn->setChecked(true);

	hbox->addWidget(m_velBtn);
	hbox->addWidget(m_panBtn);
	hbox->addWidget(m_pitchBtn);
	hbox->addWidget(m_shiftBtn);

	m_stepsLabel = new QLabel(tr("Steps:"), m_headerWidget);
	m_stepsLabel->setStyleSheet(QStringLiteral("QLabel { color: #94A3B8; font-size: 11px; border: none; background: transparent; }"));
	hbox->addWidget(m_stepsLabel);

	m_stepsSpin = new QSpinBox(m_headerWidget);
	m_stepsSpin->setRange(1, 64);
	m_stepsSpin->setValue(16);
	m_stepsSpin->setFixedSize(48, 20);
	m_stepsSpin->setStyleSheet(QStringLiteral(
		"QSpinBox { background: #1B2230; color: #E2E8F0; border: 1px solid #334155; border-radius: 3px; font-size: 11px; padding: 0 3px; }"));
	connect(m_stepsSpin, qOverload<int>(&QSpinBox::valueChanged), this, [this](int val) {
		if (m_updatingControls || !m_clip) { return; }
		m_clip->setStepCount(val);
		Engine::getSong()->setModified();
		m_editor->updateMaxSteps();
		update();
	});
	hbox->addWidget(m_stepsSpin);

	m_divCombo = new QComboBox(m_headerWidget);
	m_divCombo->setFixedSize(64, 20);
	m_divCombo->setStyleSheet(QStringLiteral(
		"QComboBox { background: #1B2230; color: #E2E8F0; border: 1px solid #334155; border-radius: 3px; font-size: 11px; padding: 0 4px; }"));
	const MidiClip::StepDivision allDivs[] = {
		MidiClip::StepDivision::Eighth,
		MidiClip::StepDivision::EighthTriplet,
		MidiClip::StepDivision::Sixteenth,
		MidiClip::StepDivision::SixteenthTriplet,
		MidiClip::StepDivision::ThirtySecond,
		MidiClip::StepDivision::Quintuplet,
		MidiClip::StepDivision::Septuplet,
	};
	for (MidiClip::StepDivision div : allDivs)
	{
		m_divCombo->addItem(MidiClip::stepDivisionLabel(div), static_cast<int>(div));
	}
	connect(m_divCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
		if (m_updatingControls || !m_clip || idx < 0) { return; }
		const auto div = static_cast<MidiClip::StepDivision>(m_divCombo->itemData(idx).toInt());
		m_clip->setStepDivision(div, true);
		Engine::getSong()->setModified();
		syncHeaderControls();
		m_editor->updateMaxSteps();
		update();
	});
	hbox->addWidget(m_divCombo);

	m_humanizeBtn = new QPushButton(tr("Humanize"), m_headerWidget);
	m_humanizeBtn->setFixedHeight(20);
	m_humanizeBtn->setStyleSheet(compactActionBtnStyle());
	connect(m_humanizeBtn, &QPushButton::clicked, this, [this]() {
		if (!m_clip) { return; }
		m_clip->humanizeSteps(16, 2);
		Engine::getSong()->setModified();
		m_editor->updatePosition();
		update();
	});
	hbox->addWidget(m_humanizeBtn);

	m_resetBtn = new QPushButton(tr("Reset"), m_headerWidget);
	m_resetBtn->setFixedHeight(20);
	m_resetBtn->setStyleSheet(compactActionBtnStyle());
	connect(m_resetBtn, &QPushButton::clicked, this, [this]() {
		if (!m_clip) { return; }
		m_clip->addJournalCheckPoint();
		for (int s = 0; s < m_clip->stepCount(); ++s)
		{
			Note* n = m_clip->noteAtStep(s);
			if (!n) { continue; }
			switch (m_lane)
			{
				case Lane::Velocity: n->setVolume(DefaultVolume); break;
				case Lane::Pan:      n->setPanning(DefaultPanning); break;
				case Lane::Pitch:    n->setKey(DefaultKey); break;
				case Lane::Shift:    m_clip->setStepShiftTicks(s, 0); break;
			}
		}
		Engine::getSong()->setModified();
		m_editor->updatePosition();
		update();
	});
	hbox->addWidget(m_resetBtn);

	hbox->addStretch(1);

	m_readoutLabel = new QLabel(m_headerWidget);
	m_readoutLabel->setStyleSheet(QStringLiteral(
		"QLabel { color: #CBD5E1; font-family: monospace; font-size: 11px; border: none; background: transparent; }"));
	hbox->addWidget(m_readoutLabel);

	buildCodeCompanionWidget();
}


void StepGraphDrawer::buildCodeCompanionWidget()
{
	m_codeCompanionWidget = new QWidget(this);
	m_codeCompanionWidget->setStyleSheet(QStringLiteral(
		"QWidget { background: #0F131B; }"));

	auto* vbox = new QVBoxLayout(m_codeCompanionWidget);
	vbox->setContentsMargins(10, 8, 10, 8);
	vbox->setSpacing(6);

	auto* row1 = new QHBoxLayout();
	row1->setSpacing(6);

	const QString lblStyle = QStringLiteral(
		"QLabel { color: #94A3B8; font-size: 11px; font-weight: 600; background: transparent; border: none; }");
	const QString editStyle = QStringLiteral(
		"QLineEdit { background: #141B26; color: #E2E8F0; border: 1px solid #334155; border-radius: 3px; "
		"padding: 2px 6px; font-family: monospace; font-size: 11px; }"
		"QLineEdit:focus { border-color: #38BDF8; }");
	const QString spinStyle = QStringLiteral(
		"QSpinBox { background: #141B26; color: #E2E8F0; border: 1px solid #334155; border-radius: 3px; "
		"padding: 1px 4px; font-size: 11px; }");

	auto addLaneEdit = [&](const QString& label, const QString& placeholder, QLineEdit*& outEdit, int minW) {
		auto* lbl = new QLabel(label, m_codeCompanionWidget);
		lbl->setStyleSheet(lblStyle);
		row1->addWidget(lbl);
		outEdit = new QLineEdit(m_codeCompanionWidget);
		outEdit->setPlaceholderText(placeholder);
		outEdit->setStyleSheet(editStyle);
		outEdit->setFixedHeight(24);
		outEdit->setMinimumWidth(minW);
		row1->addWidget(outEdit, 1);
	};

	addLaneEdit(tr("Dur:"), QStringLiteral("1 or 1 0.5 0.5"), m_codeDurEdit, 80);
	addLaneEdit(tr("Oct:"), QStringLiteral("0 or 0 0 1 -1"), m_codeOctEdit, 80);
	addLaneEdit(tr("Vel:"), QStringLiteral("100 or 120 75 95"), m_codeVelEdit, 95);

	auto* gateLbl = new QLabel(tr("Gate:"), m_codeCompanionWidget);
	gateLbl->setStyleSheet(lblStyle);
	row1->addWidget(gateLbl);
	m_codeGateSpin = new QSpinBox(m_codeCompanionWidget);
	m_codeGateSpin->setRange(10, 150);
	m_codeGateSpin->setSuffix(QStringLiteral("%"));
	m_codeGateSpin->setFixedSize(58, 24);
	m_codeGateSpin->setStyleSheet(spinStyle);
	row1->addWidget(m_codeGateSpin);

	auto* swingLbl = new QLabel(tr("Swing:"), m_codeCompanionWidget);
	swingLbl->setStyleSheet(lblStyle);
	row1->addWidget(swingLbl);
	m_codeSwingSpin = new QSpinBox(m_codeCompanionWidget);
	m_codeSwingSpin->setRange(0, 75);
	m_codeSwingSpin->setSuffix(QStringLiteral("%"));
	m_codeSwingSpin->setFixedSize(54, 24);
	m_codeSwingSpin->setStyleSheet(spinStyle);
	row1->addWidget(m_codeSwingSpin);

	m_codeBakeBtn = new QPushButton(tr("Bake to Notes"), m_codeCompanionWidget);
	m_codeBakeBtn->setFixedHeight(24);
	m_codeBakeBtn->setStyleSheet(QStringLiteral(
		"QPushButton { background: #1E293B; color: #7DD3FC; border: 1px solid #38BDF8; "
		"border-radius: 3px; padding: 1px 9px; font-size: 11px; font-weight: 600; }"
		"QPushButton:hover { background: #0284C7; color: #FFFFFF; }"));
	connect(m_codeBakeBtn, &QPushButton::clicked, this, [this]() {
		if (!m_clip) { return; }
		m_clip->bakeCodeToNotes(true);
		Engine::getSong()->setModified();
		m_editor->updateMaxSteps();
		refreshFromClip();
	});
	row1->addWidget(m_codeBakeBtn);

	vbox->addLayout(row1);

	auto* row2 = new QHBoxLayout();
	row2->setSpacing(10);

	m_codeDiagLabel = new QLabel(m_codeCompanionWidget);
	m_codeDiagLabel->setStyleSheet(QStringLiteral(
		"QLabel { color: #34D399; font-family: monospace; font-size: 11px; font-weight: 600; background: transparent; border: none; }"));
	row2->addWidget(m_codeDiagLabel);

	auto* syntaxHint = new QLabel(
		tr("Syntax:  bd sd hh oh cp rim lt mt ht cr rd  ·  X/x/o  ·  | layers  ·  [sub]  ·  <alt>  ·  (0,2,4) chord  ·  0(3,8) Euclid  ·  ? prob  ·  /2 slow  ·  '/` oct  ·  Ctrl+Space play  ·  Ctrl+M hush"),
		m_codeCompanionWidget);
	syntaxHint->setStyleSheet(QStringLiteral(
		"QLabel { color: #64748B; font-size: 10px; background: transparent; border: none; }"));
	row2->addWidget(syntaxHint, 1);

	vbox->addLayout(row2);
	vbox->addStretch(1);

	auto applyCompanion = [this]() {
		if (m_updatingControls || !m_clip || !m_clip->isCodeMode()) { return; }
		MidiFxDeviceConfig cfg = m_clip->codeConfig();
		cfg.patternDur = m_codeDurEdit->text();
		cfg.patternOct = m_codeOctEdit->text();
		cfg.patternVel = m_codeVelEdit->text();
		cfg.patternGate = static_cast<float>(m_codeGateSpin->value());
		cfg.patternSwing = static_cast<float>(m_codeSwingSpin->value());
		m_clip->setCodeConfig(cfg, true);
		Engine::getSong()->setModified();
		syncCodeCompanionControls();
	};
	connect(m_codeDurEdit, &QLineEdit::textEdited, this, applyCompanion);
	connect(m_codeOctEdit, &QLineEdit::textEdited, this, applyCompanion);
	connect(m_codeVelEdit, &QLineEdit::textEdited, this, applyCompanion);
	connect(m_codeGateSpin, qOverload<int>(&QSpinBox::valueChanged), this, applyCompanion);
	connect(m_codeSwingSpin, qOverload<int>(&QSpinBox::valueChanged), this, applyCompanion);

	m_codeCompanionWidget->hide();
}


void StepGraphDrawer::syncCodeCompanionControls()
{
	if (!m_codeCompanionWidget) { return; }
	const bool isCode = (m_clip && m_clip->isCodeMode());
	m_codeCompanionWidget->setVisible(isCode);
	if (!isCode) { return; }

	m_codeCompanionWidget->setGeometry(0, canvasTop(), width(), std::max(1, height() - canvasTop()));

	m_updatingControls = true;
	const MidiFxDeviceConfig& cfg = m_clip->codeConfig();
	if (m_codeDurEdit->text() != cfg.patternDur) { m_codeDurEdit->setText(cfg.patternDur); }
	if (m_codeOctEdit->text() != cfg.patternOct) { m_codeOctEdit->setText(cfg.patternOct); }
	if (m_codeVelEdit->text() != cfg.patternVel) { m_codeVelEdit->setText(cfg.patternVel); }
	m_codeGateSpin->setValue(std::clamp(static_cast<int>(std::lround(cfg.patternGate)), 10, 150));
	m_codeSwingSpin->setValue(std::clamp(static_cast<int>(std::lround(cfg.patternSwing)), 0, 75));

	const auto& diag = m_clip->codeDiagnostics();
	if (diag.valid)
	{
		m_codeDiagLabel->setText(QStringLiteral("✓ %1").arg(diag.summary));
		m_codeDiagLabel->setStyleSheet(QStringLiteral(
			"QLabel { color: #34D399; font-family: monospace; font-size: 11px; font-weight: 600; background: transparent; border: none; }"));
	}
	else
	{
		m_codeDiagLabel->setText(QStringLiteral("✕ %1").arg(diag.error));
		m_codeDiagLabel->setStyleSheet(QStringLiteral(
			"QLabel { color: #F87171; font-family: monospace; font-size: 11px; font-weight: 600; background: transparent; border: none; }"));
	}
	m_updatingControls = false;
}


void StepGraphDrawer::resizeEvent(QResizeEvent* event)
{
	QWidget::resizeEvent(event);
	if (m_headerWidget)
	{
		m_headerWidget->setGeometry(0, 0, width(), canvasTop());
	}
	if (m_codeCompanionWidget)
	{
		m_codeCompanionWidget->setGeometry(0, canvasTop(), width(), std::max(1, height() - canvasTop()));
	}
}


void StepGraphDrawer::setClip(MidiClip* clip)
{
	if (m_clip == clip)
	{
		syncHeaderControls();
		update();
		return;
	}
	if (m_clip)
	{
		disconnect(m_clip, nullptr, this, nullptr);
	}
	m_clip = clip;
	m_dragging = false;
	if (m_clip)
	{
		connect(m_clip, &MidiClip::dataChanged, this, &StepGraphDrawer::refreshFromClip);
		connect(m_clip, &MidiClip::codeChanged, this, &StepGraphDrawer::refreshFromClip);
		connect(m_clip, &QObject::destroyed, this, [this]() {
			m_clip = nullptr;
			m_dragging = false;
			syncHeaderControls();
			update();
		});
	}
	syncHeaderControls();
	update();
}


MidiClip* StepGraphDrawer::clip() const
{
	return m_clip.data();
}


void StepGraphDrawer::setLane(Lane lane)
{
	m_lane = lane;
	m_velBtn->setChecked(lane == Lane::Velocity);
	m_panBtn->setChecked(lane == Lane::Pan);
	m_pitchBtn->setChecked(lane == Lane::Pitch);
	m_shiftBtn->setChecked(lane == Lane::Shift);
	m_readoutLabel->clear();
	update();
}


void StepGraphDrawer::refreshFromClip()
{
	syncHeaderControls();
	update();
}


void StepGraphDrawer::syncHeaderControls()
{
	m_updatingControls = true;
	const bool isCode = (m_clip && m_clip->isCodeMode());
	m_velBtn->setVisible(!isCode);
	m_panBtn->setVisible(!isCode);
	m_pitchBtn->setVisible(!isCode);
	m_shiftBtn->setVisible(!isCode);
	if (m_stepsLabel) { m_stepsLabel->setVisible(!isCode); }
	m_stepsSpin->setVisible(!isCode);
	m_divCombo->setVisible(!isCode);
	if (m_humanizeBtn) { m_humanizeBtn->setVisible(!isCode); }
	if (m_resetBtn) { m_resetBtn->setVisible(!isCode); }

	if (m_clip)
	{
		const QString trackName = m_clip->instrumentTrack() ? m_clip->instrumentTrack()->name() : m_clip->name();
		const QString baseTitle = trackName.isEmpty() ? tr("Step Track") : trackName;
		m_trackLabel->setText(isCode ? QStringLiteral("</> %1").arg(baseTitle) : baseTitle);
		if (isCode)
		{
			m_readoutLabel->setText(tr("Live-Code Companion · %1 · %2")
				.arg(m_clip->codeScaleBadgeText(), m_clip->codeRateBadgeText()));
		}
		else
		{
			m_stepsSpin->setEnabled(true);
			m_divCombo->setEnabled(true);
			m_stepsSpin->setValue(std::clamp(m_clip->stepCount(), 1, 64));
			const int divInt = static_cast<int>(m_clip->stepDivision());
			const int idx = m_divCombo->findData(divInt);
			if (idx >= 0) { m_divCombo->setCurrentIndex(idx); }
		}
	}
	else
	{
		m_trackLabel->setText(tr("No track selected"));
		m_stepsSpin->setEnabled(false);
		m_divCombo->setEnabled(false);
		m_readoutLabel->clear();
	}
	m_updatingControls = false;
	syncCodeCompanionControls();
}


QRect StepGraphDrawer::stepAreaRect() const
{
	const int left = m_editor->trackHeadWidth() + ClipView::BORDER_WIDTH;
	const int top = canvasTop() + 4;
	const int h = std::max(24, height() - top - 6);
	int gridW = std::max(32, width() - left - MidiClipView::StepPillWidth - 8);
	if (m_clip)
	{
		const double tpb = static_cast<double>(std::max<tick_t>(1, TimePos::ticksPerBar()));
		gridW = std::max(32, static_cast<int>(std::llround(
			static_cast<double>(m_clip->stepLoopTicks()) * m_editor->pixelsPerBar() / tpb)));
	}
	return QRect(left, top, gridW, h);
}


int StepGraphDrawer::stepAtX(int x) const
{
	if (!m_clip) { return -1; }
	const QRect area = stepAreaRect();
	if (x < area.left() || x >= area.right() + 1 || area.width() <= 0) { return -1; }
	const int steps = std::max(1, m_clip->stepCount());
	const int step = static_cast<int>((static_cast<int64_t>(x - area.left()) * steps) / area.width());
	return std::clamp(step, 0, steps - 1);
}


QString StepGraphDrawer::formatStepValue(int step) const
{
	if (!m_clip || step < 0 || step >= m_clip->stepCount()) { return {}; }
	const Note* n = m_clip->noteAtStep(step);
	if (!n)
	{
		return tr("Step %1 · (rest)").arg(step + 1);
	}
	switch (m_lane)
	{
		case Lane::Velocity:
			return tr("Step %1 · Vel %2%").arg(step + 1).arg(n->getVolume());
		case Lane::Pan:
		{
			const int p = n->getPanning();
			return tr("Step %1 · Pan %2").arg(step + 1)
				.arg(p == 0 ? tr("C") : (p > 0 ? tr("R%1").arg(p) : tr("L%1").arg(-p)));
		}
		case Lane::Pitch:
		{
			const int rel = n->key() - DefaultKey;
			return tr("Step %1 · Pitch %2 st").arg(step + 1)
				.arg(rel >= 0 ? QStringLiteral("+%1").arg(rel) : QString::number(rel));
		}
		case Lane::Shift:
		{
			const int sh = m_clip->stepShiftTicks(step);
			return tr("Step %1 · Shift %2 ticks").arg(step + 1)
				.arg(sh >= 0 ? QStringLiteral("+%1").arg(sh) : QString::number(sh));
		}
	}
	return {};
}


void StepGraphDrawer::applyPaintAt(const QPoint& pos, bool isInitialClick)
{
	if (!m_clip) { return; }
	const QRect area = stepAreaRect();
	const int step = stepAtX(pos.x());
	if (step < 0 || step >= m_clip->stepCount() || area.height() <= 0) { return; }

	const double normY = std::clamp(1.0 - static_cast<double>(pos.y() - area.top()) / area.height(), 0.0, 1.0);
	Note* n = m_clip->noteAtStep(step);

	if (isInitialClick)
	{
		m_clip->addJournalCheckPoint();
	}

	if (m_lane == Lane::Velocity)
	{
		const int vol = std::clamp(static_cast<int>(std::lround(normY * MaxVolume)), static_cast<int>(MinVolume), static_cast<int>(MaxVolume));
		if (!n && vol > 0)
		{
			n = m_clip->addStepNote(step);
		}
		if (n)
		{
			n->setVolume(static_cast<volume_t>(vol));
		}
	}
	else if (n)
	{
		switch (m_lane)
		{
			case Lane::Pan:
			{
				const int pan = std::clamp(static_cast<int>(std::lround((normY * 2.0 - 1.0) * PanningRight)),
					static_cast<int>(PanningLeft), static_cast<int>(PanningRight));
				n->setPanning(static_cast<panning_t>(pan));
				break;
			}
			case Lane::Pitch:
			{
				const int rel = std::clamp(static_cast<int>(std::lround(kPitchMinRel + normY * (kPitchMaxRel - kPitchMinRel))),
					kPitchMinRel, kPitchMaxRel);
				n->setKey(std::clamp(DefaultKey + rel, 0, NumKeys - 1));
				break;
			}
			case Lane::Shift:
			{
				const int maxS = std::max(1, m_clip->maxStepShiftTicks());
				const int sh = std::clamp(static_cast<int>(std::lround((normY * 2.0 - 1.0) * maxS)), -maxS, maxS);
				m_clip->setStepShiftTicks(step, sh);
				break;
			}
			case Lane::Velocity:
				break;
		}
	}

	m_hoverStep = step;
	m_readoutLabel->setText(formatStepValue(step));
	Engine::getSong()->setModified();
	m_editor->updatePosition();
	update();
}


void StepGraphDrawer::paintEvent(QPaintEvent*)
{
	if (m_headerWidget)
	{
		m_headerWidget->setGeometry(0, 0, width(), canvasTop());
	}
	if (m_clip && m_clip->isCodeMode())
	{
		if (m_codeCompanionWidget)
		{
			m_codeCompanionWidget->setGeometry(0, canvasTop(), width(), std::max(1, height() - canvasTop()));
		}
		return;
	}

	QPainter p(this);
	p.setRenderHint(QPainter::Antialiasing, true);

	// Background below header
	p.fillRect(0, canvasTop(), width(), height() - canvasTop(), QColor(0x0F, 0x13, 0x1B));

	// Left axis gutter aligned to track head
	const int gutterW = m_editor->trackHeadWidth();
	p.fillRect(0, canvasTop(), gutterW, height() - canvasTop(), QColor(0x13, 0x18, 0x22));
	p.setPen(QColor(0x26, 0x31, 0x43));
	p.drawLine(gutterW - 1, canvasTop(), gutterW - 1, height());

	const QRect area = stepAreaRect();

	// Axis scale labels in left gutter
	QFont axisFont = font();
	axisFont.setPixelSize(10);
	p.setFont(axisFont);
	p.setPen(QColor(0x64, 0x74, 0x8B));

	QString topLbl, midLbl, botLbl;
	switch (m_lane)
	{
		case Lane::Velocity: topLbl = QStringLiteral("200%"); midLbl = QStringLiteral("100%"); botLbl = QStringLiteral("0%"); break;
		case Lane::Pan:      topLbl = QStringLiteral("Right"); midLbl = QStringLiteral("Center"); botLbl = QStringLiteral("Left"); break;
		case Lane::Pitch:    topLbl = QStringLiteral("+24 st"); midLbl = QStringLiteral("0 st"); botLbl = QStringLiteral("-12 st"); break;
		case Lane::Shift:
		{
			const int maxS = m_clip ? std::max(1, m_clip->maxStepShiftTicks()) : 5;
			topLbl = QStringLiteral("+%1t").arg(maxS);
			midLbl = QStringLiteral("0t");
			botLbl = QStringLiteral("-%1t").arg(maxS);
			break;
		}
	}
	const int lblRight = gutterW - 8;
	p.drawText(QRect(4, area.top() - 2, lblRight - 4, 14), Qt::AlignRight | Qt::AlignTop, topLbl);
	p.drawText(QRect(4, area.center().y() - 7, lblRight - 4, 14), Qt::AlignRight | Qt::AlignVCenter, midLbl);
	p.drawText(QRect(4, area.bottom() - 12, lblRight - 4, 14), Qt::AlignRight | Qt::AlignBottom, botLbl);

	if (!m_clip)
	{
		p.setPen(QColor(0x64, 0x74, 0x8B));
		p.drawText(area, Qt::AlignCenter, tr("Click any track's step pads to edit Velocity, Pan, Pitch & Micro-Shift"));
		return;
	}

	const int steps = std::max(1, m_clip->stepCount());
	const int groupSize = std::max(1, m_clip->beatGroupSize());

	// Alternating beat-group column backdrop
	for (int s = 0; s < steps; ++s)
	{
		const int x0 = area.left() + static_cast<int>(std::llround(static_cast<double>(s) * area.width() / steps));
		const int x1 = area.left() + static_cast<int>(std::llround(static_cast<double>(s + 1) * area.width() / steps));
		const bool oddGroup = ((s / groupSize) % 2) == 1;
		QColor colBg = oddGroup ? QColor(0x1A, 0x17, 0x22) : QColor(0x14, 0x19, 0x23);
		if (s == m_hoverStep)
		{
			colBg = colBg.lighter(130);
		}
		p.fillRect(QRect(x0, area.top(), std::max(1, x1 - x0), area.height()), colBg);
	}

	// Reference horizontal line (100% for Velocity, 0-line for Pan/Pitch/Shift)
	int zeroY = area.center().y();
	if (m_lane == Lane::Velocity)
	{
		zeroY = area.bottom() - static_cast<int>(std::llround(area.height() * 0.5));
	}
	else if (m_lane == Lane::Pitch)
	{
		const double zeroNorm = static_cast<double>(0 - kPitchMinRel) / (kPitchMaxRel - kPitchMinRel);
		zeroY = area.bottom() - static_cast<int>(std::llround(area.height() * zeroNorm));
	}
	p.setPen(QPen(QColor(0x33, 0x41, 0x55), 1.0, Qt::DashLine));
	p.drawLine(area.left(), zeroY, area.right(), zeroY);

	// Draw per-step bars
	for (int s = 0; s < steps; ++s)
	{
		const int x0 = area.left() + static_cast<int>(std::llround(static_cast<double>(s) * area.width() / steps));
		const int x1 = area.left() + static_cast<int>(std::llround(static_cast<double>(s + 1) * area.width() / steps));
		const double cellW = static_cast<double>(std::max(3, x1 - x0));
		const double padX = (cellW >= 14.0) ? 2.5 : 1.0;
		const double barX = x0 + padX;
		const double barW = std::max(2.0, cellW - 2.0 * padX);

		const Note* n = m_clip->noteAtStep(s);
		if (!n)
		{
			// Subtle dim slot indicator
			p.setPen(Qt::NoPen);
			p.setBrush(QColor(0x28, 0x33, 0x44, 110));
			p.drawRoundedRect(QRectF(barX, area.bottom() - 3.0, barW, 2.5), 1.0, 1.0);
			continue;
		}

		QColor barColor(0x38, 0xBD, 0xF8);
		QRectF barRect;

		switch (m_lane)
		{
			case Lane::Velocity:
			{
				const int vol = std::clamp(static_cast<int>(n->getVolume()), 0, static_cast<int>(MaxVolume));
				const double norm = static_cast<double>(vol) / MaxVolume;
				const double h = std::max(3.0, area.height() * norm);
				barRect = QRectF(barX, area.bottom() - h, barW, h);
				if (vol >= 120) { barColor = QColor(0xF5, 0x9E, 0x0B); }
				else if (vol <= 65) { barColor = QColor(0x60, 0xA5, 0xFA); }
				break;
			}
			case Lane::Pan:
			{
				const double norm = static_cast<double>(n->getPanning()) / PanningRight;
				const double yVal = zeroY - norm * (area.height() * 0.5);
				const double topY = std::min(static_cast<double>(zeroY), yVal);
				const double h = std::max(3.0, std::abs(yVal - zeroY));
				barRect = QRectF(barX, topY, barW, h);
				barColor = (norm >= 0.0) ? QColor(0x34, 0xD3, 0x99) : QColor(0x38, 0xBD, 0xF8);
				break;
			}
			case Lane::Pitch:
			{
				const int rel = std::clamp(n->key() - DefaultKey, kPitchMinRel, kPitchMaxRel);
				const double norm = static_cast<double>(rel - kPitchMinRel) / (kPitchMaxRel - kPitchMinRel);
				const double yVal = area.bottom() - norm * area.height();
				const double topY = std::min(static_cast<double>(zeroY), yVal);
				const double h = std::max(3.0, std::abs(yVal - zeroY));
				barRect = QRectF(barX, topY, barW, h);
				barColor = QColor(0xA7, 0x8B, 0xFA);
				break;
			}
			case Lane::Shift:
			{
				const int maxS = std::max(1, m_clip->maxStepShiftTicks());
				const double norm = static_cast<double>(m_clip->stepShiftTicks(s)) / maxS;
				const double yVal = zeroY - norm * (area.height() * 0.5);
				const double topY = std::min(static_cast<double>(zeroY), yVal);
				const double h = std::max(3.0, std::abs(yVal - zeroY));
				barRect = QRectF(barX, topY, barW, h);
				barColor = (norm >= 0.0) ? QColor(0xFB, 0xBF, 0x24) : QColor(0x38, 0xBD, 0xF8);
				break;
			}
		}

		p.setPen(Qt::NoPen);
		p.setBrush(s == m_hoverStep ? barColor.lighter(120) : barColor);
		p.drawRoundedRect(barRect, 2.0, 2.0);
	}

	// Border around step bar area
	p.setPen(QColor(0x2A, 0x35, 0x48));
	p.setBrush(Qt::NoBrush);
	p.drawRect(area);
}


void StepGraphDrawer::mousePressEvent(QMouseEvent* event)
{
	if (event->button() == Qt::LeftButton && event->position().y() >= canvasTop())
	{
		m_dragging = true;
		applyPaintAt(event->position().toPoint(), true);
		event->accept();
		return;
	}
	QWidget::mousePressEvent(event);
}


void StepGraphDrawer::mouseMoveEvent(QMouseEvent* event)
{
	const QPoint pt = event->position().toPoint();
	if (m_dragging && (event->buttons() & Qt::LeftButton))
	{
		applyPaintAt(pt, false);
		event->accept();
		return;
	}
	if (pt.y() >= canvasTop())
	{
		const int step = stepAtX(pt.x());
		if (step != m_hoverStep)
		{
			m_hoverStep = step;
			m_readoutLabel->setText(step >= 0 ? formatStepValue(step) : QString());
			update();
		}
	}
	QWidget::mouseMoveEvent(event);
}


void StepGraphDrawer::mouseReleaseEvent(QMouseEvent* event)
{
	if (m_dragging && event->button() == Qt::LeftButton)
	{
		m_dragging = false;
		event->accept();
		return;
	}
	QWidget::mouseReleaseEvent(event);
}


void StepGraphDrawer::leaveEvent(QEvent* event)
{
	if (m_hoverStep != -1)
	{
		m_hoverStep = -1;
		m_readoutLabel->clear();
		update();
	}
	QWidget::leaveEvent(event);
}


// ============================================================================
// PatternEditor
// ============================================================================

PatternEditor::PatternEditor(PatternStore* ps) :
	TrackContainerView(ps),
	m_ps(ps),
	m_addTrackFooter(nullptr),
	m_stepGraphDrawer(nullptr),
	m_maxClipLength(TimePos::ticksPerBar())
{
	setModel(ps);

	m_timeLine = new TimeLineWidget(trackHeadWidth(), 32, pixelsPerBar(),
		Engine::getSong()->getTimeline(Song::PlayMode::Pattern),
		m_currentPosition, this
	);
	connect(m_timeLine->timeline(), &Timeline::positionChanged, this, &PatternEditor::updatePosition);
	connect(this, &TrackContainerView::trackHeadWidthChanged, m_timeLine, [this](int width){
		m_timeLine->setXOffset(width);
		updatePixelsPerBar();
		if (m_stepGraphDrawer) { m_stepGraphDrawer->update(); }
	});

	auto* mainLayout = static_cast<QVBoxLayout*>(layout());
	mainLayout->insertWidget(0, m_timeLine);

	// Compact "+ Add Instrument / Track" footer bar beneath the track list
	m_addTrackFooter = new QWidget(this);
	m_addTrackFooter->setFixedHeight(32);
	m_addTrackFooter->setStyleSheet(QStringLiteral(
		"QWidget { background: #12161F; border-top: 1px solid #242E3F; }"));
	auto* footerLayout = new QHBoxLayout(m_addTrackFooter);
	footerLayout->setContentsMargins(10, 4, 12, 4);
	footerLayout->setSpacing(10);

	auto* addTrackBtn = new QToolButton(m_addTrackFooter);
	addTrackBtn->setText(tr("+ Add Instrument / Track ▾"));
	addTrackBtn->setPopupMode(QToolButton::InstantPopup);
	addTrackBtn->setFixedHeight(23);
	addTrackBtn->setStyleSheet(QStringLiteral(
		"QToolButton { background: #1E293B; color: #E2E8F0; border: 1px solid #38BDF8; "
		"border-radius: 4px; padding: 2px 10px; font-weight: 600; font-size: 11px; }"
		"QToolButton:hover { background: #0284C7; color: #F8FAFC; }"
		"QToolButton::menu-indicator { image: none; width: 0px; }"));

	auto* addMenu = new QMenu(addTrackBtn);
	const std::pair<QString, QString> instruments[] = {
		{tr("DrumRack (Multi-Pad Drum Kit)"),      QStringLiteral("drumrack")},
		{tr("WaveForge (Wavetable / Granular)"),   QStringLiteral("waveforge")},
		{tr("MultiSampler (SFZ / Acoustic)"),      QStringLiteral("multisampler")},
		{tr("Kicker (Drum Synth)"),                QStringLiteral("kicker")},
		{tr("AudioFileProcessor (Sampler)"),       QStringLiteral("audiofileprocessor")},
		{tr("SlicerT (Beat Slicer)"),              QStringLiteral("slicert")},
		{tr("TripleOscillator (Synth)"),           QStringLiteral("tripleoscillator")},
		{tr("LB302 (Acid Bass)"),                  QStringLiteral("lb302")},
		{tr("Monstro (3-Osc Synth)"),              QStringLiteral("monstro")},
		{tr("SF2 Player (SoundFont)"),             QStringLiteral("sf2player")},
	};
	for (const auto& [label, pluginName] : instruments)
	{
		addMenu->addAction(label, this, [this, pluginName]() { addInstrumentTrack(pluginName); });
	}
	addMenu->addSeparator();
	addMenu->addAction(tr("Sample Track"), this, &PatternEditor::addSampleTrack);
	addMenu->addAction(tr("Automation Track"), this, &PatternEditor::addAutomationTrack);
	addTrackBtn->setMenu(addMenu);
	footerLayout->addWidget(addTrackBtn);

	auto* hintLabel = new QLabel(
		tr("Drag pads to paint · Wheel adjusts velocity · Click </> on any row for Live-Code drums & melodies"),
		m_addTrackFooter);
	hintLabel->setStyleSheet(QStringLiteral(
		"QLabel { color: #64748B; font-size: 11px; border: none; background: transparent; }"));
	footerLayout->addWidget(hintLabel, 1);

	mainLayout->addWidget(m_addTrackFooter);

	// Inline Step Graph Editor drawer (hidden by default; toggled via toolbar "Graph" button)
	m_stepGraphDrawer = new StepGraphDrawer(this, this);
	m_stepGraphDrawer->hide();
	mainLayout->addWidget(m_stepGraphDrawer);

	connect(m_ps, &PatternStore::trackUpdated, this, &PatternEditor::updateMaxSteps);
	connect(m_ps, &TrackContainer::trackAdded, this, [this](Track*) { updateMaxSteps(); });
	connect(m_ps, &TrackContainer::trackRemoved, this, [this]() { updateMaxSteps(); });

	setFocusPolicy(Qt::StrongFocus);
	setFocus();
}


MidiClip* PatternEditor::findDefaultStepClip() const
{
	const int curPat = m_ps->currentPattern();
	for (Track* track : model()->tracks())
	{
		if (track->type() == Track::Type::Instrument && curPat < track->numOfClips())
		{
			if (auto* mc = dynamic_cast<MidiClip*>(track->getClip(curPat)))
			{
				return mc;
			}
		}
	}
	return nullptr;
}


void PatternEditor::setActiveStepClip(MidiClip* clip)
{
	if (m_stepGraphDrawer)
	{
		m_stepGraphDrawer->setClip(clip);
	}
}


MidiClip* PatternEditor::activeStepClip() const
{
	return m_stepGraphDrawer ? m_stepGraphDrawer->clip() : nullptr;
}


bool PatternEditor::isStepGraphVisible() const
{
	return m_stepGraphDrawer && m_stepGraphDrawer->isVisible();
}


void PatternEditor::setStepGraphVisible(bool visible)
{
	if (!m_stepGraphDrawer) { return; }
	if (visible && !m_stepGraphDrawer->clip())
	{
		m_stepGraphDrawer->setClip(findDefaultStepClip());
	}
	m_stepGraphDrawer->setVisible(visible);
	if (visible)
	{
		m_stepGraphDrawer->refreshFromClip();
	}
}


bool PatternEditor::anyCodeRowInCurrentPattern() const
{
	const int curPat = m_ps->currentPattern();
	for (Track* track : model()->tracks())
	{
		if (track->type() == Track::Type::Instrument && curPat >= 0 && curPat < track->numOfClips())
		{
			if (const auto* mc = dynamic_cast<MidiClip*>(track->getClip(curPat)); mc && mc->isCodeMode())
			{
				return true;
			}
		}
	}
	return false;
}


void PatternEditor::togglePatternCodeMode()
{
	const int curPat = m_ps->currentPattern();
	std::vector<MidiClip*> clips;
	bool anyNonCode = false;
	for (Track* track : model()->tracks())
	{
		if (track->type() == Track::Type::Instrument && curPat >= 0 && curPat < track->numOfClips())
		{
			if (auto* mc = dynamic_cast<MidiClip*>(track->getClip(curPat)))
			{
				clips.push_back(mc);
				if (!mc->isCodeMode()) { anyNonCode = true; }
			}
		}
	}
	if (clips.empty()) { return; }

	const bool targetCode = anyNonCode;
	if (auto* journal = Engine::projectJournal())
	{
		journal->beginMacro(
			targetCode ? tr("Enable Live-Code on Pattern") : tr("Switch Pattern to Grid"),
			QStringLiteral("Pattern"));
	}
	for (MidiClip* mc : clips)
	{
		mc->setCodeMode(targetCode, true);
	}
	if (auto* journal = Engine::projectJournal())
	{
		journal->endMacro();
	}
	Engine::getSong()->setModified();
	updateMaxSteps();
	updatePosition();
}


QString PatternEditor::stepSummaryText() const
{
	const int curPat = m_ps->currentPattern();
	int minSteps = std::numeric_limits<int>::max();
	int maxSteps = 0;
	int codeRows = 0;
	bool anyPolyDiv = false;
	for (Track* track : model()->tracks())
	{
		if (track->type() == Track::Type::Instrument && curPat < track->numOfClips())
		{
			if (const auto* mc = dynamic_cast<MidiClip*>(track->getClip(curPat)))
			{
				if (mc->isCodeMode())
				{
					++codeRows;
					continue;
				}
				minSteps = std::min(minSteps, mc->stepCount());
				maxSteps = std::max(maxSteps, mc->stepCount());
				if (mc->stepDivision() != MidiClip::StepDivision::Sixteenth)
				{
					anyPolyDiv = true;
				}
			}
		}
	}
	if (codeRows > 0 && maxSteps == 0)
	{
		return tr("%1 </> rows").arg(codeRows);
	}
	if (maxSteps == 0)
	{
		return tr("%1 steps").arg(TimePos::stepsPerBar());
	}
	const QString gridStr = (minSteps != maxSteps)
		? tr("%1–%2 steps (Poly)").arg(minSteps).arg(maxSteps)
		: (anyPolyDiv ? tr("%1 steps (Poly)").arg(maxSteps) : tr("%1 steps").arg(maxSteps));
	return codeRows > 0
		? tr("%1 </> · %2").arg(codeRows).arg(gridStr)
		: gridStr;
}




void PatternEditor::addSteps()
{
	makeSteps( false );
}

void PatternEditor::cloneSteps()
{
	makeSteps( true );
}




void PatternEditor::removeSteps()
{
	const TrackContainer::TrackList& tl = model()->tracks();
	const int curPat = m_ps->currentPattern();

	for (const auto& track : tl)
	{
		if (track->type() == Track::Type::Instrument && curPat >= 0 && curPat < track->numOfClips())
		{
			if (auto* p = dynamic_cast<MidiClip*>(track->getClip(curPat)))
			{
				p->removeSteps();
			}
		}
	}
	updateMaxSteps();
}




void PatternEditor::addSampleTrack()
{
	(void) Track::create( Track::Type::Sample, model() );
	updateMaxSteps();
}




void PatternEditor::addAutomationTrack()
{
	(void) Track::create( Track::Type::Automation, model() );
	updateMaxSteps();
}


void PatternEditor::addInstrumentTrack(const QString& pluginName)
{
	auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, model()));
	if (track && !pluginName.isEmpty())
	{
		track->loadInstrument(pluginName);
	}
	updateMaxSteps();
}




void PatternEditor::removeViewsForPattern(int pattern)
{
	for( TrackView* view : trackViews() )
	{
		view->getTrackContentWidget()->removeClipView(pattern);
	}
}



void PatternEditor::saveSettings(QDomDocument& doc, QDomElement& element)
{
	MainWindow::saveWidgetState( parentWidget(), element );
	element.setAttribute("trackheadwidth", trackHeadWidth());
}

void PatternEditor::loadSettings(const QDomElement& element)
{
	MainWindow::restoreWidgetState(parentWidget(), element);
	setTrackHeadWidth(element.attribute("trackheadwidth", QString::number(trackHeadWidth())).toInt());
	updateMaxSteps();
}




void PatternEditor::dropEvent(QDropEvent* de)
{
	QString type = StringPairDrag::decodeKey( de );
	QString value = StringPairDrag::decodeValue( de );

	if( type.left( 6 ) == "track_" )
	{
		DataFile dataFile( value.toUtf8() );
		Track * t = Track::create( dataFile.content().firstChild().toElement(), model() );

		// Ensure pattern clips exist
		bool hasValidPatternClips = false;
		if (t->getClips().size() == static_cast<std::size_t>(m_ps->numOfPatterns()))
		{
			hasValidPatternClips = true;
			for (auto i = std::size_t{0}; i < t->getClips().size(); ++i)
			{
				if (t->getClips()[i]->startPosition() != TimePos(i, 0))
				{
					hasValidPatternClips = false;
					break;
				}
			}
		}
		if (!hasValidPatternClips)
		{
			t->deleteClips();
			t->createClipsForPattern(m_ps->numOfPatterns() - 1);
		}
		m_ps->updateAfterTrackAdd();

		de->accept();
	}
	else
	{
		TrackContainerView::dropEvent( de );
	}
	updateMaxSteps();
}


void PatternEditor::resizeEvent(QResizeEvent* re)
{
	TrackContainerView::resizeEvent(re);
	updatePixelsPerBar();
	setMaxTrackHeadWidth(width() - MinPatternWidthPixels - 2 * ClipView::BORDER_WIDTH);
	if (m_stepGraphDrawer)
	{
		m_stepGraphDrawer->update();
	}
}


void PatternEditor::setCodeBarQuantized(bool enabled)
{
	if (m_codeBarQuantize == enabled) { return; }
	m_codeBarQuantize = enabled;
	updatePosition();
}


void PatternEditor::updatePosition()
{
	for (const auto& trackView : trackViews())
	{
		trackView->update();
		if (auto* tcw = trackView->getTrackContentWidget())
		{
			for (QObject* child : tcw->children())
			{
				if (auto* mcv = qobject_cast<MidiClipView*>(child); mcv && mcv->isVisible())
				{
					mcv->pollQueuedCodePromotion();
					mcv->update();
				}
				else if (auto* w = qobject_cast<QWidget*>(child); w && w->isVisible())
				{
					w->update();
				}
			}
		}
	}
	if (m_stepGraphDrawer && m_stepGraphDrawer->isVisible())
	{
		m_stepGraphDrawer->update();
	}
	emit positionChanged(m_currentPosition);
}

void PatternEditor::updatePixelsPerBar()
{
	const int pillReserve = MidiClipView::StepPillWidth + 2 * ClipView::BORDER_WIDTH + 16;
	const int avail = std::max(128, width() - trackHeadWidth() - pillReserve);
	const int rawPpb = m_maxClipLength != 0
		? static_cast<int>((static_cast<int64_t>(avail) * TimePos::ticksPerBar()) / m_maxClipLength)
		: avail;
	constexpr int kMinPatternPixelsPerBar = 128;
	constexpr int kMaxPatternPixelsPerBar = 512;
	setPixelsPerBar(std::clamp(rawPpb, kMinPatternPixelsPerBar, kMaxPatternPixelsPerBar));
	m_timeLine->setPixelsPerBar(pixelsPerBar());

	for (const auto& trackView : trackViews())
	{
		trackView->getTrackContentWidget()->update();
	}
	if (m_stepGraphDrawer && m_stepGraphDrawer->isVisible())
	{
		m_stepGraphDrawer->update();
	}
}

void PatternEditor::updateMaxSteps()
{
	const TrackContainer::TrackList& tl = model()->tracks();
	const int curPat = m_ps->currentPattern();

	m_maxClipLength = TimePos::ticksPerBar();
	for (const auto& track : tl)
	{
		if (curPat >= track->numOfClips()) { continue; }
		auto clip = track->getClip(curPat);
		if (track->type() == Track::Type::Automation || track->type() == Track::Type::Sample)
		{
			// The length of automation and sample clips is updated to match the pattern length.
			clip->updateLength();
		}
		if (const auto* mc = dynamic_cast<MidiClip*>(clip);
			mc && (mc->type() == MidiClip::Type::BeatClip || mc->isCodeMode()))
		{
			m_maxClipLength = std::max(m_maxClipLength, mc->stepLoopTicks());
		}
		else
		{
			m_maxClipLength = std::max(m_maxClipLength, static_cast<tick_t>(clip->length()));
		}
	}
	updatePixelsPerBar();

	// Keep the StepGraphDrawer synced to the current pattern
	if (m_stepGraphDrawer)
	{
		MidiClip* curClip = m_stepGraphDrawer->clip();
		if (!curClip || curClip->startPosition().getBar() != curPat)
		{
			m_stepGraphDrawer->setClip(findDefaultStepClip());
		}
		else
		{
			m_stepGraphDrawer->refreshFromClip();
		}
	}

	emit stepSummaryChanged(stepSummaryText());
}


void PatternEditor::makeSteps( bool clone )
{
	const TrackContainer::TrackList& tl = model()->tracks();
	const int curPat = m_ps->currentPattern();

	for (const auto& track : tl)
	{
		if (track->type() == Track::Type::Instrument && curPat >= 0 && curPat < track->numOfClips())
		{
			if (auto* p = dynamic_cast<MidiClip*>(track->getClip(curPat)))
			{
				if (clone)
				{
					p->cloneSteps();
				}
				else
				{
					p->addSteps();
				}
			}
		}
	}
	updateMaxSteps();
}

// Creates a clone of the current pattern track with the same content, but no clips in the song editor
// TODO: Avoid repeated code from cloneTrack and clearTrack in TrackOperationsWidget somehow
void PatternEditor::cloneClip()
{
	// Get the current PatternTrack id
	auto ps = static_cast<PatternStore*>(model());
	const int currentPattern = ps->currentPattern();

	PatternTrack* pt = PatternTrack::findPatternTrack(currentPattern);

	if (pt)
	{
		// Clone the track
		Track* newTrack = pt->clone();
		ps->setCurrentPattern(static_cast<PatternTrack*>(newTrack)->patternIndex());

		// Track still have the clips which is undesirable in this case, clear the track
		newTrack->lock();
		newTrack->deleteClips();
		newTrack->unlock();
	}
}




PatternEditorWindow::PatternEditorWindow(PatternStore* ps) :
	Editor(false),
	m_editor(new PatternEditor(ps))
{
	setWindowIcon(embed::getIconPixmap("pattern_track_btn"));
	setWindowTitle(tr("Pattern Editor"));
	setCentralWidget(m_editor);

	setAcceptDrops(true);
	m_toolBar->setAcceptDrops(true);
	connect(m_toolBar, SIGNAL(dragEntered(QDragEnterEvent*)), m_editor, SLOT(dragEnterEvent(QDragEnterEvent*)));
	connect(m_toolBar, SIGNAL(dropped(QDropEvent*)), m_editor, SLOT(dropEvent(QDropEvent*)));

	setMinimumWidth(MINIMUM_TRACK_WIDTH + 2 * ClipView::BORDER_WIDTH + PatternEditor::MinPatternWidthPixels);

	m_playAction->setToolTip(tr("Play/pause current pattern (Space)"));
	m_stopAction->setToolTip(tr("Stop playback of current pattern (Space)"));


	// Pattern selector
	DropToolBar* patternSelectionToolBar = addDropToolBarToTop(tr("Pattern selector"));

	m_patternComboBox = new ComboBox(m_toolBar);
	m_patternComboBox->setFixedSize(160, ComboBox::DEFAULT_HEIGHT);
	m_patternComboBox->setModel(&ps->m_patternComboBoxModel);

	patternSelectionToolBar->addWidget(m_patternComboBox);


	// Track & groove actions
	DropToolBar* trackAndStepActionsToolBar = addDropToolBarToTop(tr("Track and step actions"));

	trackAndStepActionsToolBar->addAction(embed::getIconPixmap("add_pattern_track"), tr("New pattern"),
						Engine::getSong(), SLOT(addPatternTrack()));
	trackAndStepActionsToolBar->addAction(embed::getIconPixmap("clone_pattern_track_clip"), tr("Clone pattern"),
						m_editor, SLOT(cloneClip()));
	trackAndStepActionsToolBar->addAction(embed::getIconPixmap("add_sample_track"),	tr("Add sample-track"),
						m_editor, SLOT(addSampleTrack()));
	trackAndStepActionsToolBar->addAction(embed::getIconPixmap("add_automation"), tr("Add automation-track"),
						m_editor, SLOT(addAutomationTrack()));

	m_autoRecBtn = new QToolButton(m_toolBar);
	m_autoRecBtn->setCheckable(true);
	m_autoRecBtn->setFixedHeight(24);
	m_autoRecBtn->setContextMenuPolicy(Qt::CustomContextMenu);
	m_autoRecBtn->setStyleSheet(QStringLiteral(
		"QToolButton { background: #1B2230; color: #F87171; border: 1px solid #475569; "
		"border-radius: 4px; padding: 0px 5px; font-weight: 700; font-size: 11px; }"
		"QToolButton:hover { border-color: #EF4444; color: #FFFFFF; }"
		"QToolButton:checked { background: #DC2626; color: #FFFFFF; border-color: #FCA5A5; }"));
	auto syncAutoRecUi = [this](int modeInt) {
		if (!m_autoRecBtn) { return; }
		const auto mode = static_cast<Song::AutomationRecordMode>(modeInt);
		QSignalBlocker b(m_autoRecBtn);
		m_autoRecBtn->setChecked(mode != Song::AutomationRecordMode::Off);
		if (mode == Song::AutomationRecordMode::Touch)
		{
			m_autoRecBtn->setText(tr("●T"));
			m_autoRecBtn->setToolTip(tr("Automation Record: TOUCH — move any knob (mouse, keyboard, CLAP, or MIDI) during playback; releases back to curve on let-go.\nRight-click to switch Latch / Touch."));
		}
		else if (mode == Song::AutomationRecordMode::Latch)
		{
			m_autoRecBtn->setText(tr("●L"));
			m_autoRecBtn->setToolTip(tr("Automation Record: LATCH — move any knob (mouse, keyboard, CLAP, or MIDI) during playback to record continuously until Stop.\nRight-click to switch Latch / Touch."));
		}
		else
		{
			m_autoRecBtn->setText(tr("●A"));
			m_autoRecBtn->setToolTip(tr("Arm Live Automation Recording (mouse, keyboard, CLAP UI, or MIDI controller).\nLeft-click to arm/disarm, Right-click to choose Latch or Touch mode."));
		}
	};
	connect(m_autoRecBtn, &QToolButton::clicked, this, []() {
		if (auto* song = Engine::getSong()) { song->toggleAutomationRecord(); }
	});
	connect(m_autoRecBtn, &QToolButton::customContextMenuRequested, this, [this](const QPoint&) {
		auto* song = Engine::getSong();
		if (!song) { return; }
		QMenu menu(m_autoRecBtn);
		const auto cur = song->automationRecordMode();
		auto* actOff = menu.addAction(tr("Off"));
		actOff->setCheckable(true);
		actOff->setChecked(cur == Song::AutomationRecordMode::Off);
		connect(actOff, &QAction::triggered, this, [song]() { song->setAutomationRecordMode(Song::AutomationRecordMode::Off); });

		auto* actLatch = menu.addAction(tr("Latch (record continuously once touched until Stop)"));
		actLatch->setCheckable(true);
		actLatch->setChecked(cur == Song::AutomationRecordMode::Latch);
		connect(actLatch, &QAction::triggered, this, [song]() { song->setAutomationRecordMode(Song::AutomationRecordMode::Latch); });

		auto* actTouch = menu.addAction(tr("Touch (record while moving/holding, release back to curve)"));
		actTouch->setCheckable(true);
		actTouch->setChecked(cur == Song::AutomationRecordMode::Touch);
		connect(actTouch, &QAction::triggered, this, [song]() { song->setAutomationRecordMode(Song::AutomationRecordMode::Touch); });

		menu.exec(m_autoRecBtn->mapToGlobal(QPoint(0, m_autoRecBtn->height())));
	});
	if (auto* song = Engine::getSong())
	{
		connect(song, &Song::automationRecordModeChanged, this, syncAutoRecUi);
		syncAutoRecUi(static_cast<int>(song->automationRecordMode()));
	}
	trackAndStepActionsToolBar->addWidget(m_autoRecBtn);

	m_toggleLanesBtn = new QPushButton(tr("A▾"), m_toolBar);
	m_toggleLanesBtn->setFixedSize(26, 24);
	m_toggleLanesBtn->setStyleSheet(QStringLiteral(
		"QPushButton { background: #1B2230; color: #38BDF8; border: 1px solid #334155; "
		"border-radius: 4px; padding: 0px; font-weight: 700; font-size: 11px; }"
		"QPushButton:hover { background: #263244; color: #F8FAFC; border-color: #38BDF8; }"));
	m_toggleLanesBtn->setToolTip(tr("Expand / collapse all track automation sub-lanes in Pattern Editor"));
	connect(m_toggleLanesBtn, &QPushButton::clicked, m_editor, &TrackContainerView::toggleAllAutomationLanes);
	trackAndStepActionsToolBar->addWidget(m_toggleLanesBtn);

	trackAndStepActionsToolBar->addSeparator();

	const QString patternToolBtnStyle = QStringLiteral(
		"QToolButton, QPushButton { background: #1E293B; color: #E2E8F0; border: 1px solid #38BDF8; "
		"border-radius: 4px; padding: 2px 7px; font-weight: 600; font-size: 11px; }"
		"QToolButton:hover, QPushButton:hover { background: #0EA5E9; color: #0F172A; }"
		"QPushButton:checked { background: #0284C7; color: #F8FAFC; border-color: #7DD3FC; }"
		"QToolButton::menu-indicator { image: none; width: 0px; }");

	auto* kitBtn = new QToolButton(m_toolBar);
	kitBtn->setText(tr("Kit ▾"));
	kitBtn->setToolTip(tr("Load a style-matched 5-track drum kit (Electronic, Hip-Hop, Acoustic) into the Pattern Editor"));
	kitBtn->setPopupMode(QToolButton::InstantPopup);
	kitBtn->setStyleSheet(patternToolBtnStyle);
	kitBtn->setFixedHeight(24);

	auto* kitMenu = new QMenu(kitBtn);
	for (const auto& styleInfo : GrooveGenerator::styles())
	{
		const auto preset = GrooveGenerator::kitPresetForStyle(styleInfo.style);
		const GrooveStyle style = styleInfo.style;
		kitMenu->addAction(
			tr("%1 (%2)").arg(preset.kitName, styleInfo.displayName),
			this,
			[this, ps, style]() {
				GrooveGenerator::loadStyleDrumKit(ps, style, false);
				m_editor->updateMaxSteps();
			});
	}
	kitBtn->setMenu(kitMenu);
	trackAndStepActionsToolBar->addWidget(kitBtn);

	auto* grooveBtn = new QPushButton(tr("Groove"), m_toolBar);
	grooveBtn->setToolTip(tr("Open Rhythm & Groove Designer for the Pattern Editor (Ctrl+Shift+G)"));
	grooveBtn->setStyleSheet(patternToolBtnStyle);
	grooveBtn->setFixedHeight(24);
	connect(grooveBtn, &QPushButton::clicked, this, &PatternEditorWindow::openGrooveDesigner);
	trackAndStepActionsToolBar->addWidget(grooveBtn);

	m_autoLastTouchedBtn = new QPushButton(tr("+A"), m_toolBar);
	m_autoLastTouchedBtn->setStyleSheet(patternToolBtnStyle);
	m_autoLastTouchedBtn->setFixedHeight(24);
	m_autoLastTouchedBtn->setMaximumWidth(86);
	m_autoLastTouchedBtn->setToolTip(
		tr("Automate Last Touched Parameter — turn any synth, FX, or CLAP knob, then click to open its collapsible lane"));
	connect(m_autoLastTouchedBtn, &QPushButton::clicked, this, [this]() {
		AutomationTrackView::automateLastTouched(nullptr, this);
	});
	auto updateAutoLastBtn = [this](AutomatableModel* m) {
		if (!m_autoLastTouchedBtn) { return; }
		if (m && !m->displayName().isEmpty())
		{
			QString shortName = m->displayName();
			if (shortName.size() > 8) { shortName = shortName.left(7) + QStringLiteral("…"); }
			m_autoLastTouchedBtn->setText(tr("+%1").arg(shortName));
			m_autoLastTouchedBtn->setToolTip(
				tr("Show collapsible automation lane for last-touched parameter: %1").arg(m->fullDisplayName()));
		}
		else
		{
			m_autoLastTouchedBtn->setText(tr("+A"));
			m_autoLastTouchedBtn->setToolTip(
				tr("Automate Last Touched Parameter — turn any synth, FX, or CLAP knob, then click to open its collapsible lane"));
		}
	};
	if (auto* song = Engine::getSong())
	{
		connect(song, &Song::lastTouchedModelChanged, this, updateAutoLastBtn);
	}
	updateAutoLastBtn(AutomatableModel::lastTouchedModel());
	trackAndStepActionsToolBar->addWidget(m_autoLastTouchedBtn);

	trackAndStepActionsToolBar->addSeparator();

	// Global Pattern Swing control (0..100%)
	auto* swingLabel = new QLabel(tr(" Swing "), m_toolBar);
	swingLabel->setStyleSheet(QStringLiteral("QLabel { color: #94A3B8; font-size: 11px; font-weight: 600; }"));
	trackAndStepActionsToolBar->addWidget(swingLabel);

	m_swingSpin = new QSpinBox(m_toolBar);
	m_swingSpin->setRange(0, 100);
	m_swingSpin->setSuffix(QStringLiteral("%"));
	m_swingSpin->setValue(static_cast<int>(std::lround(ps->swingPercent())));
	m_swingSpin->setFixedSize(56, 24);
	m_swingSpin->setToolTip(tr("Pattern Swing (0% = straight, 100% = triplet shuffle on off-beat steps)"));
	m_swingSpin->setStyleSheet(QStringLiteral(
		"QSpinBox { background: #1B2230; color: #F8FAFC; border: 1px solid #334155; border-radius: 4px; padding: 0 4px; font-size: 11px; }"));
	connect(m_swingSpin, qOverload<int>(&QSpinBox::valueChanged), this, [ps](int val) {
		ps->setSwingPercent(static_cast<float>(val));
		Engine::getSong()->setModified();
	});
	connect(ps->swingModel(), &FloatModel::dataChanged, this, [this, ps]() {
		const int v = static_cast<int>(std::lround(ps->swingPercent()));
		if (m_swingSpin && m_swingSpin->value() != v)
		{
			m_swingSpin->blockSignals(true);
			m_swingSpin->setValue(v);
			m_swingSpin->blockSignals(false);
		}
	});
	trackAndStepActionsToolBar->addWidget(m_swingSpin);

	// Pattern-wide `</>` Live-Code quick toggle (also toggleable per row via each row's `</>` button)
	m_codeModeBtn = new QPushButton(tr("</>"), m_toolBar);
	m_codeModeBtn->setCheckable(true);
	m_codeModeBtn->setChecked(m_editor->anyCodeRowInCurrentPattern());
	StudioHelp::setTooltip(m_codeModeBtn, tr("Pattern Live-Coding (</>)"),
		tr("Switch rows between step-button grid and live-coded mini-notation for drums, melodies, chords, and multi-voice counterpoint (|)."),
		tr("Operators: ~ rest · _ hold · [subdiv] · <alt> · *N /N · ? prob · | stack"), QStringLiteral("live-coding#operators"));
	m_codeModeBtn->setStyleSheet(patternToolBtnStyle);
	m_codeModeBtn->setFixedHeight(24);
	connect(m_codeModeBtn, &QPushButton::clicked, m_editor, &PatternEditor::togglePatternCodeMode);
	connect(m_editor, &PatternEditor::stepSummaryChanged, this, [this]() {
		if (!m_codeModeBtn) { return; }
		QSignalBlocker b(m_codeModeBtn);
		m_codeModeBtn->setChecked(m_editor->anyCodeRowInCurrentPattern());
	});
	trackAndStepActionsToolBar->addWidget(m_codeModeBtn);
	trackAndStepActionsToolBar->addWidget(StudioHelp::makeHelpButton(
		QStringLiteral("live-coding#operators"),
		tr("Open the </> Live-Coding & Counterpoint Cheat Sheet"), m_toolBar));

	// Live / Bar-quantized evaluation mode toggle for `</>` Live-Code rows
	m_codeEvalModeBtn = new QPushButton(tr("Live"), m_toolBar);
	m_codeEvalModeBtn->setCheckable(true);
	m_codeEvalModeBtn->setChecked(m_editor->isCodeBarQuantized());
	m_codeEvalModeBtn->setFixedHeight(24);
	m_codeEvalModeBtn->setStyleSheet(QStringLiteral(
		"QPushButton { background: #1B2230; color: #94A3B8; border: 1px solid #334155; "
		"border-radius: 4px; padding: 2px 7px; font-weight: 600; font-size: 11px; }"
		"QPushButton:hover { border-color: #38BDF8; color: #F8FAFC; }"
		"QPushButton:checked { background: #78350F; color: #FDE68A; border-color: #F59E0B; }"));
	m_codeEvalModeBtn->setToolTip(tr(
		"Live-Code Eval Timing:\n"
		"• Live — every keystroke hot-swaps immediately (phase-locked)\n"
		"• Bar — edits stay as amber draft; press Enter/Ctrl+Enter to queue for next bar downbeat (Esc cancels)"));
	connect(m_codeEvalModeBtn, &QPushButton::toggled, this, [this](bool barQuantized) {
		m_editor->setCodeBarQuantized(barQuantized);
		m_codeEvalModeBtn->setText(barQuantized ? tr("Bar") : tr("Live"));
	});
	trackAndStepActionsToolBar->addWidget(m_codeEvalModeBtn);

	// Inline Step Graph Editor / Live-Code Companion drawer toggle
	m_graphToggleBtn = new QPushButton(tr("Graph"), m_toolBar);
	m_graphToggleBtn->setCheckable(true);
	m_graphToggleBtn->setToolTip(tr("Toggle Inline Step Graph / Live-Code Companion Drawer (Velocity, Pan, Pitch, Shift, or Dur/Oct/Vel/Gate/Swing)"));
	m_graphToggleBtn->setStyleSheet(patternToolBtnStyle);
	m_graphToggleBtn->setFixedHeight(24);
	connect(m_graphToggleBtn, &QPushButton::toggled, m_editor, &PatternEditor::setStepGraphVisible);
	trackAndStepActionsToolBar->addWidget(m_graphToggleBtn);

	trackAndStepActionsToolBar->addSeparator();

	// Step length summary & quick bar controls (no expanding overflow spacer!)
	m_stepsBadgeLabel = new QLabel(m_editor->stepSummaryText(), m_toolBar);
	m_stepsBadgeLabel->setStyleSheet(QStringLiteral(
		"QLabel { background: #141923; color: #CBD5E1; border: 1px solid #334155; border-radius: 4px; "
		"padding: 2px 7px; font-size: 11px; font-weight: 600; }"));
	m_stepsBadgeLabel->setFixedHeight(24);
	connect(m_editor, &PatternEditor::stepSummaryChanged, m_stepsBadgeLabel, &QLabel::setText);
	trackAndStepActionsToolBar->addWidget(m_stepsBadgeLabel);

	trackAndStepActionsToolBar->addAction(embed::getIconPixmap("step_btn_remove"), tr("Remove 1 bar of steps"),
						m_editor, SLOT(removeSteps()));
	trackAndStepActionsToolBar->addAction(embed::getIconPixmap("step_btn_add"), tr("Add 1 bar of steps"),
						m_editor, SLOT(addSteps()));
	trackAndStepActionsToolBar->addAction(embed::getIconPixmap("step_btn_duplicate"), tr("Double / Clone steps (×2)"),
						m_editor, SLOT(cloneSteps()));

	connect(&ps->m_patternComboBoxModel, SIGNAL(dataChanged()),
			m_editor, SLOT(updatePosition()));
	connect(&ps->m_patternComboBoxModel, &ComboBoxModel::dataChanged, m_editor, &PatternEditor::updateMaxSteps);
}


void PatternEditorWindow::keyPressEvent(QKeyEvent* ke)
{
	// Only switch patterns on +/- when not typing inside a text input (e.g. Live-Code negative degrees `-1`)
	if (ke && !ke->modifiers())
	{
		QWidget* fw = QApplication::focusWidget();
		const bool inTextInput = (qobject_cast<QLineEdit*>(fw) != nullptr)
			|| (qobject_cast<QPlainTextEdit*>(fw) != nullptr)
			|| (qobject_cast<QTextEdit*>(fw) != nullptr)
			|| (qobject_cast<QAbstractSpinBox*>(fw) != nullptr);
		if (!inTextInput)
		{
			if (ke->key() == Qt::Key_Plus && m_patternComboBox)
			{
				m_patternComboBox->selectNext();
				ke->accept();
				return;
			}
			if (ke->key() == Qt::Key_Minus && m_patternComboBox)
			{
				m_patternComboBox->selectPrevious();
				ke->accept();
				return;
			}
		}
	}
	Editor::keyPressEvent(ke);
}


QSize PatternEditorWindow::sizeHint() const
{
	return {m_editor->trackHeadWidth() + 2 * ClipView::BORDER_WIDTH + PatternEditor::MinPatternWidthPixels + MidiClipView::StepPillWidth + 24, 340};
}


void PatternEditorWindow::play()
{
	if (Engine::getSong()->playMode() != Song::PlayMode::Pattern)
	{
		Engine::getSong()->playPattern();
	}
	else
	{
		Engine::getSong()->togglePause();
	}
}


void PatternEditorWindow::stop()
{
	Engine::getSong()->stop();
}


void PatternEditorWindow::openGrooveDesigner()
{
	if (auto* mw = getGUI()->mainWindow())
	{
		mw->showGrooveDesigner();
	}
}


} // namespace lmms::gui
