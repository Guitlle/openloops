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

void GrooveShaperCanvas::editNodeAt(const QPointF& pos)
{
	const QRectF box = rect().adjusted(kPad, kPad, -kPad, -kPad);
	if (box.width() <= 1.0 || box.height() <= 1.0) { return; }

	const double nx = std::clamp((pos.x() - box.left()) / box.width(), 0.0, 0.9999);
	const double ny = std::clamp(1.0 - (pos.y() - box.top()) / box.height(), 0.0, 1.0);
	const int idx = std::clamp(static_cast<int>(nx * GrooveShaperParams::kNumNodes), 0, GrooveShaperParams::kNumNodes - 1);
	m_controls->nodeModel(idx).setValue(static_cast<float>(ny));
}

void GrooveShaperCanvas::mousePressEvent(QMouseEvent* event)
{
	if (event->button() == Qt::LeftButton)
	{
		m_dragging = true;
		editNodeAt(event->position());
		event->accept();
		return;
	}
	QWidget::mousePressEvent(event);
}

void GrooveShaperCanvas::mouseMoveEvent(QMouseEvent* event)
{
	if (m_dragging)
	{
		editNodeAt(event->position());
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

	// Optional Time Shaper delay/pitch overlay (amber-orange dashed curve)
	if (params.timeMode != TimeShaperMode::Off)
	{
		QPainterPath timePath;
		constexpr int kSteps = 128;
		for (int i = 0; i <= kSteps; ++i)
		{
			const float u = static_cast<float>(i) / kSteps;
			const float delay = evalTimeDelayCycles(params.timeMode, u);
			const double normY = std::clamp(1.0 - static_cast<double>(delay) * 0.5, 0.0, 1.0);
			const QPointF pt(box.left() + u * box.width(), box.bottom() - normY * box.height());
			if (i == 0) { timePath.moveTo(pt); }
			else { timePath.lineTo(pt); }
		}
		p.setPen(QPen(QColor(255, 149, 62, 190), 2.0, Qt::DashLine));
		p.setBrush(Qt::NoBrush);
		p.drawPath(timePath);
	}

	// Effective Volume Shaper curve (scaled by volumeDepth)
	QPainterPath volPath;
	QPainterPath fillPath;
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
			fillPath.moveTo(box.left(), box.bottom());
			fillPath.lineTo(pt);
		}
		else
		{
			volPath.lineTo(pt);
			fillPath.lineTo(pt);
		}
	}
	fillPath.lineTo(box.right(), box.bottom());
	fillPath.closeSubpath();

	QLinearGradient grad(box.topLeft(), box.bottomLeft());
	grad.setColorAt(0.0, QColor(249, 200, 70, 90));
	grad.setColorAt(1.0, QColor(249, 200, 70, 10));
	p.setPen(Qt::NoPen);
	p.setBrush(grad);
	p.drawPath(fillPath);

	p.setPen(QPen(QColor(249, 200, 70), 2.2));
	p.setBrush(Qt::NoBrush);
	p.drawPath(volPath);

	// Draw editable node handles
	for (int i = 0; i < GrooveShaperParams::kNumNodes; ++i)
	{
		const double x = box.left() + (box.width() * i) / GrooveShaperParams::kNumNodes;
		const double y = box.bottom() - params.nodes[static_cast<size_t>(i)] * box.height();
		p.setPen(QPen(QColor(15, 23, 42), 1.2));
		p.setBrush(QColor(249, 200, 70));
		p.drawEllipse(QPointF(x, y), 4.0, 4.0);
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
	p.drawText(box.adjusted(8, 4, -8, -4), Qt::AlignTop | Qt::AlignLeft,
		tr("Click & drag to draw Volume Shaper curve (amber)  |  Time Shaper overlay (orange dashed)"));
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
		tr("Scratch")
	});
	topRow->addWidget(m_timeCombo);

	topRow->addWidget(new QLabel(tr("Rate:")));
	m_rateCombo = new QComboBox();
	m_rateCombo->addItems({tr("1/4 (1 Beat)"), tr("1/2 (2 Beats)"), tr("1 Bar"), tr("2 Bars")});
	topRow->addWidget(m_rateCombo);
	topRow->addStretch(1);
	root->addLayout(topRow);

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
			// Convenience: when switching to Half-Time/TapeStop from 1/4 beat, default to 1 Bar if user hasn't changed rate
			if (idx != 0 && m_controls->rateModel().value() == 0)
			{
				m_controls->rateModel().setValue(static_cast<int>(GrooveRate::OneBar));
			}
		}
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
	syncFromModels();
}

void GrooveShaperView::syncFromModels()
{
	m_syncing = true;
	m_rateCombo->setCurrentIndex(std::clamp(m_controls->rateModel().value(), 0, 3));
	m_timeCombo->setCurrentIndex(std::clamp(m_controls->timeModeModel().value(), 0, 5));
	m_depthSpin->setValue(m_controls->volumeDepthModel().value() * 100.0);
	m_timeMixSpin->setValue(m_controls->timeMixModel().value() * 100.0);
	m_smoothSpin->setValue(m_controls->smoothMsModel().value());
	m_scTrigCheck->setChecked(m_controls->sidechainTriggerModel().value());
	m_syncing = false;
}

} // namespace lmms::gui
