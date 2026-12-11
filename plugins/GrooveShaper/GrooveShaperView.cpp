/*
 * GrooveShaperView.cpp - Interactive drawable curve UI for GrooveShaper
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

#include "GrooveShaperView.h"

#include <algorithm>
#include <cmath>

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLinearGradient>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QVBoxLayout>

#include "GrooveShaperControls.h"
#include "GrooveShaperEffect.h"

namespace lmms::gui
{

namespace
{
constexpr double kPad = 14.0;
}

GrooveShaperCanvas::GrooveShaperCanvas(GrooveShaperControls* controls, QWidget* parent)
	: QWidget(parent)
	, m_controls(controls)
{
	setMinimumSize(560, 210);
	setMouseTracking(true);
	connect(m_controls, &GrooveShaperControls::parametersChanged, this, QOverload<>::of(&QWidget::update));
	m_timer.setInterval(33);
	connect(&m_timer, &QTimer::timeout, this, QOverload<>::of(&QWidget::update));
	m_timer.start();
}

void GrooveShaperCanvas::setEditLane(EditLane lane)
{
	if (m_editLane != lane)
	{
		m_editLane = lane;
		update();
	}
}

void GrooveShaperCanvas::editNodeAt(const QPointF& pos, bool resetToDefault)
{
	const QRectF box = rect().adjusted(kPad, kPad, -kPad, -kPad);
	if (box.width() <= 1.0 || box.height() <= 1.0) { return; }

	const double nx = std::clamp((pos.x() - box.left()) / box.width(), 0.0, 1.0);
	const double ny = std::clamp(1.0 - (pos.y() - box.top()) / box.height(), 0.0, 1.0);

	if (m_editLane == EditLane::Volume)
	{
		const int idx = std::clamp(
			static_cast<int>(std::min(nx, 0.9999) * GrooveShaperParams::kNumNodes),
			0,
			GrooveShaperParams::kNumNodes - 1);
		const float val = resetToDefault ? 1.0f : static_cast<float>(ny);
		if (m_lastEditIdx >= 0 && std::abs(idx - m_lastEditIdx) > 1)
		{
			const int step = (idx > m_lastEditIdx) ? 1 : -1;
			const int dist = std::abs(idx - m_lastEditIdx);
			for (int k = m_lastEditIdx + step; k != idx; k += step)
			{
				const float t = static_cast<float>(std::abs(k - m_lastEditIdx)) / static_cast<float>(dist);
				m_controls->nodeModel(k).setValue(m_lastEditVal + (val - m_lastEditVal) * t);
			}
		}
		m_controls->nodeModel(idx).setValue(val);
		m_lastEditIdx = idx;
		m_lastEditVal = val;
		return;
	}

	// Time lane: auto-seed Custom curve from currently active built-in Time preset on first edit
	const auto curMode = static_cast<TimeShaperMode>(std::clamp(m_controls->timeModeModel().value(), 0, 6));
	if (curMode != TimeShaperMode::Custom)
	{
		m_controls->copyTimePresetToCustom(curMode);
	}

	const bool stepMode = m_controls->timeStepModeModel().value();
	const int idx = stepMode
		? std::clamp(static_cast<int>(std::min(nx, 0.9999) * GrooveShaperParams::kNumNodes),
			0, GrooveShaperParams::kNumNodes - 1)
		: std::clamp(static_cast<int>(std::round(nx * GrooveShaperParams::kNumNodes)),
			0, GrooveShaperParams::kNumTimeNodes - 1);

	float delay = resetToDefault
		? 0.0f
		: static_cast<float>((1.0 - ny) * GrooveShaperParams::kMaxTimeDelayCycles);
	if (delay < 0.03f) { delay = 0.0f; }
	delay = std::clamp(delay, 0.0f, GrooveShaperParams::kMaxTimeDelayCycles);

	if (m_lastEditIdx >= 0 && std::abs(idx - m_lastEditIdx) > 1)
	{
		const int step = (idx > m_lastEditIdx) ? 1 : -1;
		const int dist = std::abs(idx - m_lastEditIdx);
		for (int k = m_lastEditIdx + step; k != idx; k += step)
		{
			const float t = static_cast<float>(std::abs(k - m_lastEditIdx)) / static_cast<float>(dist);
			m_controls->timeNodeModel(k).setValue(m_lastEditVal + (delay - m_lastEditVal) * t);
		}
	}
	m_controls->timeNodeModel(idx).setValue(delay);
	m_lastEditIdx = idx;
	m_lastEditVal = delay;
}

void GrooveShaperCanvas::mousePressEvent(QMouseEvent* event)
{
	if (event->button() == Qt::LeftButton)
	{
		m_dragging = true;
		m_lastEditIdx = -1;
		editNodeAt(event->position(), false);
		event->accept();
		return;
	}
	if (event->button() == Qt::RightButton)
	{
		m_rightDragging = true;
		m_lastEditIdx = -1;
		editNodeAt(event->position(), true);
		event->accept();
		return;
	}
	QWidget::mousePressEvent(event);
}

void GrooveShaperCanvas::mouseMoveEvent(QMouseEvent* event)
{
	if (m_dragging)
	{
		editNodeAt(event->position(), false);
		event->accept();
		return;
	}
	if (m_rightDragging)
	{
		editNodeAt(event->position(), true);
		event->accept();
		return;
	}
	QWidget::mouseMoveEvent(event);
}

void GrooveShaperCanvas::mouseReleaseEvent(QMouseEvent* event)
{
	if (event->button() == Qt::LeftButton)
	{
		m_dragging = false;
		m_lastEditIdx = -1;
	}
	else if (event->button() == Qt::RightButton)
	{
		m_rightDragging = false;
		m_lastEditIdx = -1;
	}
	QWidget::mouseReleaseEvent(event);
}

void GrooveShaperCanvas::paintEvent(QPaintEvent*)
{
	QPainter p(this);
	p.setRenderHint(QPainter::Antialiasing, true);

	const QRectF full = rect();
	p.fillRect(full, QColor(13, 17, 23));

	const QRectF box = full.adjusted(kPad, kPad, -kPad, -kPad);
	p.setPen(QPen(QColor(36, 46, 62), 1.0));
	p.setBrush(QColor(18, 24, 34));
	p.drawRoundedRect(box, 6.0, 6.0);

	// 16-step vertical grid & 4 horizontal gridlines
	for (int i = 1; i < GrooveShaperParams::kNumNodes; ++i)
	{
		const double x = box.left() + (box.width() * i) / GrooveShaperParams::kNumNodes;
		const bool major = (i % 4 == 0);
		p.setPen(QPen(major ? QColor(56, 70, 92) : QColor(30, 39, 54), 1.0));
		p.drawLine(QPointF(x, box.top()), QPointF(x, box.bottom()));
	}
	for (int j = 1; j < 4; ++j)
	{
		const double y = box.top() + (box.height() * j) / 4.0;
		p.setPen(QPen(QColor(30, 39, 54), 1.0, Qt::DotLine));
		p.drawLine(QPointF(box.left(), y), QPointF(box.right(), y));
	}

	const GrooveShaperParams params = m_controls->currentParams();
	const bool editingTime = (m_editLane == EditLane::Time);

	// Effective Volume Shaper curve (scaled by volumeDepth)
	QPainterPath volPath;
	QPainterPath volFillPath;
	constexpr int kCurveSteps = 128;
	for (int i = 0; i <= kCurveSteps; ++i)
	{
		const float u = static_cast<float>(i) / kCurveSteps;
		const float raw = evalVolumeCurve(params.nodes, u);
		const float eff = 1.0f - params.volumeDepth * (1.0f - raw);
		const QPointF pt(box.left() + u * box.width(), box.bottom() - eff * box.height());
		if (i == 0)
		{
			volPath.moveTo(pt);
			volFillPath.moveTo(box.left(), box.bottom());
			volFillPath.lineTo(pt);
		}
		else
		{
			volPath.lineTo(pt);
			volFillPath.lineTo(pt);
		}
	}
	volFillPath.lineTo(box.right(), box.bottom());
	volFillPath.closeSubpath();

	if (!editingTime)
	{
		QLinearGradient grad(box.topLeft(), box.bottomLeft());
		grad.setColorAt(0.0, QColor(249, 200, 70, 90));
		grad.setColorAt(1.0, QColor(249, 200, 70, 10));
		p.setPen(Qt::NoPen);
		p.setBrush(grad);
		p.drawPath(volFillPath);

		p.setPen(QPen(QColor(249, 200, 70), 2.2));
		p.setBrush(Qt::NoBrush);
		p.drawPath(volPath);
	}
	else
	{
		// Dimmed volume curve in background when editing Time lane
		p.setPen(QPen(QColor(249, 200, 70, 80), 1.4, Qt::DotLine));
		p.setBrush(Qt::NoBrush);
		p.drawPath(volPath);
	}

	// Time Shaper delay/pitch curve (orange)
	const bool showTimeCurve = editingTime || (params.timeMode != TimeShaperMode::Off);
	if (showTimeCurve)
	{
		QPainterPath timePath;
		QPainterPath timeFillPath;
		constexpr int kSteps = 160;
		for (int i = 0; i <= kSteps; ++i)
		{
			const float u = (i == kSteps) ? 0.9999f : (static_cast<float>(i) / kSteps);
			const float delay = evalTimeDelayCycles(params, u);
			const double normY = std::clamp(
				1.0 - static_cast<double>(delay) / static_cast<double>(GrooveShaperParams::kMaxTimeDelayCycles),
				0.0, 1.0);
			const QPointF pt(
				box.left() + (static_cast<double>(i) / kSteps) * box.width(),
				box.bottom() - normY * box.height());
			if (i == 0)
			{
				timePath.moveTo(pt);
				timeFillPath.moveTo(box.left(), box.top());
				timeFillPath.lineTo(pt);
			}
			else
			{
				timePath.lineTo(pt);
				timeFillPath.lineTo(pt);
			}
		}
		timeFillPath.lineTo(box.right(), box.top());
		timeFillPath.closeSubpath();

		if (editingTime)
		{
			QLinearGradient tGrad(box.topLeft(), box.bottomLeft());
			tGrad.setColorAt(0.0, QColor(255, 149, 62, 20));
			tGrad.setColorAt(1.0, QColor(255, 149, 62, 95));
			p.setPen(Qt::NoPen);
			p.setBrush(tGrad);
			p.drawPath(timeFillPath);

			p.setPen(QPen(QColor(255, 149, 62), 2.4));
			p.setBrush(Qt::NoBrush);
			p.drawPath(timePath);
		}
		else
		{
			p.setPen(QPen(QColor(255, 149, 62, 190), 2.0, Qt::DashLine));
			p.setBrush(Qt::NoBrush);
			p.drawPath(timePath);
		}
	}

	// Draw editable node handles for the active lane
	if (!editingTime)
	{
		for (int i = 0; i < GrooveShaperParams::kNumNodes; ++i)
		{
			const double x = box.left() + (box.width() * i) / GrooveShaperParams::kNumNodes;
			const double y = box.bottom() - params.nodes[static_cast<size_t>(i)] * box.height();
			p.setPen(QPen(QColor(15, 23, 42), 1.2));
			p.setBrush(QColor(249, 200, 70));
			p.drawEllipse(QPointF(x, y), 4.0, 4.0);
		}
	}
	else
	{
		const bool isCustom = (params.timeMode == TimeShaperMode::Custom);
		const bool stepMode = isCustom && params.timeStepMode;
		const int handleCount = stepMode ? GrooveShaperParams::kNumNodes : GrooveShaperParams::kNumTimeNodes;
		for (int i = 0; i < handleCount; ++i)
		{
			const double x = stepMode
				? box.left() + (box.width() * (i + 0.5)) / GrooveShaperParams::kNumNodes
				: box.left() + (box.width() * i) / GrooveShaperParams::kNumNodes;
			const float delay = isCustom
				? params.timeNodes[static_cast<size_t>(i)]
				: evalTimeDelayCycles(
					params.timeMode,
					(i == GrooveShaperParams::kNumNodes)
						? 0.9999f
						: static_cast<float>(i) / static_cast<float>(GrooveShaperParams::kNumNodes));
			const double normY = std::clamp(
				1.0 - static_cast<double>(delay) / static_cast<double>(GrooveShaperParams::kMaxTimeDelayCycles),
				0.0, 1.0);
			const double y = box.bottom() - normY * box.height();
			p.setPen(QPen(QColor(15, 23, 42), 1.2));
			p.setBrush(QColor(255, 149, 62));
			p.drawEllipse(QPointF(x, y), 4.2, 4.2);
		}

		// Subtle delay axis labels on the right side
		p.setPen(QColor(148, 163, 184, 180));
		p.setFont(QFont(QStringLiteral("Sans"), 7));
		p.drawText(box.adjusted(0, 2, -6, 0), Qt::AlignTop | Qt::AlignRight, tr("Live (0)"));
		p.drawText(box.adjusted(0, 0, -6, 0), Qt::AlignVCenter | Qt::AlignRight, tr("-1 cyc"));
		p.drawText(box.adjusted(0, 0, -6, -2), Qt::AlignBottom | Qt::AlignRight, tr("-2 cyc"));
	}

	// Live moving playhead line
	if (m_controls->effect())
	{
		const float ph = m_controls->effect()->dsp().visualPhase();
		const double px = box.left() + ph * box.width();
		p.setPen(QPen(QColor(56, 189, 248, 220), 1.6));
		p.drawLine(QPointF(px, box.top()), QPointF(px, box.bottom()));
	}

	p.setPen(QColor(148, 163, 184));
	p.setFont(QFont(QStringLiteral("Sans"), 8));
	const QString hint = editingTime
		? tr("Time Curve: left-drag to draw delay (down = slower/reverse, step = stutter)  |  right-click = reset to Live")
		: tr("Volume Curve: left-drag to draw gain (amber)  |  right-click = reset  |  Time overlay (orange dashed)");
	p.drawText(box.adjusted(8, 4, -8, -4), Qt::AlignTop | Qt::AlignLeft, hint);
}

GrooveShaperView::GrooveShaperView(GrooveShaperControls* controls)
	: EffectControlDialog(controls)
	, m_controls(controls)
{
	setWindowTitle(tr("GrooveShaper (Volume & Time Shaper)"));
	setStyleSheet(QStringLiteral(
		"QWidget { background: #10151E; color: #E2E8F0; font-size: 11px; }"
		"QComboBox, QDoubleSpinBox { background: #1A2230; color: #F8FAFC; border: 1px solid #334155; border-radius: 4px; padding: 2px 5px; }"
		"QPushButton { background: #1E293B; color: #E2E8F0; border: 1px solid #334155; border-radius: 4px; padding: 3px 8px; }"
		"QPushButton:hover { background: #293548; border-color: #F9C846; }"));

	auto* root = new QVBoxLayout(this);
	root->setContentsMargins(10, 10, 10, 10);
	root->setSpacing(8);

	// Top bar: Volume presets + Time Shaper mode + Rate
	auto* topRow = new QHBoxLayout();
	topRow->addWidget(new QLabel(tr("Volume Preset:")));
	m_volPresetCombo = new QComboBox();
	m_volPresetCombo->addItems({
		tr("Flat (Off)"),
		tr("4/4 Sidechain Pump"),
		tr("Tight Duck"),
		tr("Trance Gate 1/8"),
		tr("1/16 Stutter Gate"),
		tr("Offbeat Swell")
	});
	m_volPresetCombo->setCurrentIndex(1);
	topRow->addWidget(m_volPresetCombo);

	topRow->addWidget(new QLabel(tr("Time Shaper:")));
	m_timeCombo = new QComboBox();
	m_timeCombo->addItems({
		tr("Off (1x)"),
		tr("Half-Time (0.5x)"),
		tr("Tape Stop"),
		tr("Reverse"),
		tr("Stutter 1/8"),
		tr("Scratch"),
		tr("Custom")
	});
	topRow->addWidget(m_timeCombo);

	topRow->addWidget(new QLabel(tr("Rate:")));
	m_rateCombo = new QComboBox();
	m_rateCombo->addItems({tr("1/4 (1 Beat)"), tr("1/2 (2 Beats)"), tr("1 Bar"), tr("2 Bars")});
	topRow->addWidget(m_rateCombo);
	topRow->addStretch(1);
	root->addLayout(topRow);

	// Edit lane bar (Volume vs Custom Time curve + Stutter Step mode & Flat reset)
	auto* laneRow = new QHBoxLayout();
	laneRow->addWidget(new QLabel(tr("Edit Lane:")));
	m_volLaneBtn = new QPushButton(tr("Volume"));
	m_volLaneBtn->setCheckable(true);
	m_volLaneBtn->setChecked(true);
	m_timeLaneBtn = new QPushButton(tr("Time"));
	m_timeLaneBtn->setCheckable(true);
	laneRow->addWidget(m_volLaneBtn);
	laneRow->addWidget(m_timeLaneBtn);

	m_timeStepCheck = new QCheckBox(tr("Step (Stutter)"));
	m_timeStepCheck->setToolTip(tr("Hold each 1/16th step flat for crisp beat-repeat/stutter jumps; uncheck for smooth reverse/scratch ramps"));
	laneRow->addWidget(m_timeStepCheck);

	m_timeResetBtn = new QPushButton(tr("Flat (1x)"));
	m_timeResetBtn->setToolTip(tr("Reset Custom Time curve to live 1x playback (0 delay)"));
	laneRow->addWidget(m_timeResetBtn);
	laneRow->addStretch(1);
	root->addLayout(laneRow);

	// Drawable curve canvas
	m_canvas = new GrooveShaperCanvas(m_controls, this);
	root->addWidget(m_canvas, 1);

	// Bottom controls row
	auto* ctlRow = new QHBoxLayout();
	auto addSpin = [&](const QString& label, double mn, double mx, double step, int dec, const QString& suf) {
		ctlRow->addWidget(new QLabel(label));
		auto* s = new QDoubleSpinBox();
		s->setRange(mn, mx);
		s->setSingleStep(step);
		s->setDecimals(dec);
		if (!suf.isEmpty()) { s->setSuffix(suf); }
		s->setFixedWidth(84);
		ctlRow->addWidget(s);
		return s;
	};

	m_depthSpin = addSpin(tr("Vol Depth:"), 0.0, 100.0, 5.0, 0, QStringLiteral(" %"));
	m_timeMixSpin = addSpin(tr("Time Mix:"), 0.0, 100.0, 5.0, 0, QStringLiteral(" %"));
	m_smoothSpin = addSpin(tr("Smooth:"), 0.5, 30.0, 0.5, 1, QStringLiteral(" ms"));
	m_scTrigCheck = new QCheckBox(tr("Aux 3/4 Sidechain Trigger"));
	ctlRow->addWidget(m_scTrigCheck);
	ctlRow->addStretch(1);
	root->addLayout(ctlRow);

	// Wire widgets -> models
	connect(m_volPresetCombo, &QComboBox::currentIndexChanged, this, [this](int idx) {
		if (!m_syncing && idx >= 0)
		{
			m_controls->applyVolumePreset(static_cast<VolumePreset>(idx));
		}
	});
	connect(m_timeCombo, &QComboBox::currentIndexChanged, this, [this](int idx) {
		if (!m_syncing && idx >= 0)
		{
			m_controls->timeModeModel().setValue(idx);
			// Convenience: when switching to Half-Time/TapeStop/Custom from 1/4 beat, default to 1 Bar
			if (idx != 0 && m_controls->rateModel().value() == 0)
			{
				m_controls->rateModel().setValue(static_cast<int>(GrooveRate::OneBar));
			}
			if (idx == static_cast<int>(TimeShaperMode::Custom))
			{
				setEditLane(GrooveShaperCanvas::EditLane::Time);
			}
		}
	});
	connect(m_volLaneBtn, &QPushButton::clicked, this, [this]() {
		setEditLane(GrooveShaperCanvas::EditLane::Volume);
	});
	connect(m_timeLaneBtn, &QPushButton::clicked, this, [this]() {
		setEditLane(GrooveShaperCanvas::EditLane::Time);
	});
	connect(m_timeStepCheck, &QCheckBox::toggled, this, [this](bool v) {
		if (!m_syncing)
		{
			const auto curMode = static_cast<TimeShaperMode>(std::clamp(m_controls->timeModeModel().value(), 0, 6));
			if (curMode != TimeShaperMode::Custom)
			{
				m_controls->copyTimePresetToCustom(curMode);
			}
			m_controls->timeStepModeModel().setValue(v);
		}
	});
	connect(m_timeResetBtn, &QPushButton::clicked, this, [this]() {
		m_controls->resetCustomTimeNodes();
		m_controls->timeModeModel().setValue(static_cast<int>(TimeShaperMode::Custom));
		setEditLane(GrooveShaperCanvas::EditLane::Time);
	});
	connect(m_rateCombo, &QComboBox::currentIndexChanged, this, [this](int idx) {
		if (!m_syncing && idx >= 0) { m_controls->rateModel().setValue(idx); }
	});
	connect(m_depthSpin, &QDoubleSpinBox::valueChanged, this, [this](double v) {
		if (!m_syncing) { m_controls->volumeDepthModel().setValue(static_cast<float>(v / 100.0)); }
	});
	connect(m_timeMixSpin, &QDoubleSpinBox::valueChanged, this, [this](double v) {
		if (!m_syncing) { m_controls->timeMixModel().setValue(static_cast<float>(v / 100.0)); }
	});
	connect(m_smoothSpin, &QDoubleSpinBox::valueChanged, this, [this](double v) {
		if (!m_syncing) { m_controls->smoothMsModel().setValue(static_cast<float>(v)); }
	});
	connect(m_scTrigCheck, &QCheckBox::toggled, this, [this](bool v) {
		if (!m_syncing) { m_controls->sidechainTriggerModel().setValue(v); }
	});

	connect(m_controls, &GrooveShaperControls::parametersChanged, this, &GrooveShaperView::syncFromModels);
	setEditLane(
		m_controls->timeModeModel().value() == static_cast<int>(TimeShaperMode::Custom)
			? GrooveShaperCanvas::EditLane::Time
			: GrooveShaperCanvas::EditLane::Volume);
	syncFromModels();
}

void GrooveShaperView::setEditLane(GrooveShaperCanvas::EditLane lane)
{
	const bool isTime = (lane == GrooveShaperCanvas::EditLane::Time);
	m_volLaneBtn->setChecked(!isTime);
	m_timeLaneBtn->setChecked(isTime);
	m_volLaneBtn->setStyleSheet(!isTime
		? QStringLiteral("QPushButton { background: #3A3018; color: #F9C846; border: 1px solid #F9C846; border-radius: 4px; padding: 3px 10px; font-weight: 600; }")
		: QString());
	m_timeLaneBtn->setStyleSheet(isTime
		? QStringLiteral("QPushButton { background: #3D2614; color: #FF953E; border: 1px solid #FF953E; border-radius: 4px; padding: 3px 10px; font-weight: 600; }")
		: QString());
	m_timeStepCheck->setVisible(isTime);
	m_timeResetBtn->setVisible(isTime);
	m_canvas->setEditLane(lane);
}

void GrooveShaperView::syncFromModels()
{
	m_syncing = true;
	m_rateCombo->setCurrentIndex(std::clamp(m_controls->rateModel().value(), 0, 3));
	m_timeCombo->setCurrentIndex(std::clamp(m_controls->timeModeModel().value(), 0, 6));
	m_timeStepCheck->setChecked(m_controls->timeStepModeModel().value());
	m_depthSpin->setValue(m_controls->volumeDepthModel().value() * 100.0);
	m_timeMixSpin->setValue(m_controls->timeMixModel().value() * 100.0);
	m_smoothSpin->setValue(m_controls->smoothMsModel().value());
	m_scTrigCheck->setChecked(m_controls->sidechainTriggerModel().value());
	m_syncing = false;
}

} // namespace lmms::gui
