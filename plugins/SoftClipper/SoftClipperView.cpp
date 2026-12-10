/*
 * SoftClipperView.cpp - High-DPI interactive UI for Soft Clipper & Saturator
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

#include "SoftClipperView.h"

#include <algorithm>
#include <cmath>

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QVBoxLayout>

#include "SoftClipperControls.h"
#include "SoftClipperEffect.h"

namespace lmms::gui
{

SoftClipperCanvas::SoftClipperCanvas(SoftClipperControls* controls, QWidget* parent)
	: QWidget(parent)
	, m_controls(controls)
{
	setMinimumSize(540, 210);
	connect(m_controls, &SoftClipperControls::parametersChanged, this, QOverload<>::of(&QWidget::update));
	m_timer.setInterval(33);
	connect(&m_timer, &QTimer::timeout, this, [this]() {
		if (m_controls && m_controls->effect())
		{
			m_controls->effect()->dsp().waveformTap().snapshot(m_history);
		}
		update();
	});
	m_timer.start();
}

void SoftClipperCanvas::paintEvent(QPaintEvent*)
{
	QPainter p(this);
	p.setRenderHint(QPainter::Antialiasing, true);

	const QRectF full = rect();
	p.fillRect(full, QColor(13, 17, 23));

	const SoftClipperParams params = m_controls->currentParams();
	const float ceilLin = std::pow(10.0f, std::clamp(params.ceilingDb, -24.0f, 0.0f) / 20.0f);

	// Split layout: left square transfer curve, right scrolling clipped waveform
	const double pad = 12.0;
	const double curveSide = std::min(full.height() - 2.0 * pad, full.width() * 0.36);
	const QRectF curveRect(pad, pad, curveSide, curveSide);
	const QRectF waveRect(curveRect.right() + pad, pad, full.width() - curveRect.right() - 2.0 * pad, curveSide);

	// 1. Transfer Curve Panel
	p.setPen(QPen(QColor(36, 46, 62), 1.0));
	p.setBrush(QColor(18, 24, 34));
	p.drawRoundedRect(curveRect, 6.0, 6.0);

	// Crosshair + diagonal unity line
	p.setPen(QPen(QColor(42, 54, 72), 1.0, Qt::DashLine));
	p.drawLine(QPointF(curveRect.left(), curveRect.center().y()), QPointF(curveRect.right(), curveRect.center().y()));
	p.drawLine(QPointF(curveRect.center().x(), curveRect.top()), QPointF(curveRect.center().x(), curveRect.bottom()));
	p.drawLine(curveRect.bottomLeft(), curveRect.topRight());

	// Ceiling horizontal guide lines on transfer plot (range [-1.5, +1.5])
	constexpr float kRange = 1.5f;
	auto mapX = [&](float v) { return curveRect.center().x() + (v / kRange) * (curveRect.width() * 0.46); };
	auto mapY = [&](float v) { return curveRect.center().y() - (v / kRange) * (curveRect.height() * 0.46); };

	p.setPen(QPen(QColor(244, 91, 105, 160), 1.0, Qt::DotLine));
	p.drawLine(QPointF(curveRect.left() + 4, mapY(ceilLin)), QPointF(curveRect.right() - 4, mapY(ceilLin)));
	p.drawLine(QPointF(curveRect.left() + 4, mapY(-ceilLin)), QPointF(curveRect.right() - 4, mapY(-ceilLin)));

	// Transfer curve path
	QPainterPath curvePath;
	constexpr int kSteps = 96;
	for (int i = 0; i <= kSteps; ++i)
	{
		const float t = -kRange + (2.0f * kRange) * (static_cast<float>(i) / kSteps);
		const float out = shapeClipSample(t, ceilLin, params.curve, params.knee);
		const QPointF pt(mapX(t), mapY(out));
		if (i == 0) { curvePath.moveTo(pt); }
		else { curvePath.lineTo(pt); }
	}
	p.setPen(QPen(QColor(255, 149, 62), 2.2));
	p.setBrush(Qt::NoBrush);
	p.drawPath(curvePath);

	p.setPen(QColor(148, 163, 184));
	p.setFont(QFont(QStringLiteral("Sans"), 8));
	p.drawText(curveRect.adjusted(6, 4, -6, -4), Qt::AlignTop | Qt::AlignLeft, tr("Transfer Curve"));
	if (isAirwindowsCurve(params.curve))
	{
		p.setPen(QColor(56, 217, 245, 210));
		p.setFont(QFont(QStringLiteral("Sans"), 7));
		p.drawText(curveRect.adjusted(6, 4, -6, -4), Qt::AlignBottom | Qt::AlignRight,
			tr("Airwindows (MIT) — Chris Johnson"));
	}

	// 2. Scrolling Waveform Panel
	p.setPen(QPen(QColor(36, 46, 62), 1.0));
	p.setBrush(QColor(18, 24, 34));
	p.drawRoundedRect(waveRect, 6.0, 6.0);

	const double waveBase = waveRect.bottom() - 8.0;
	const double waveH = waveRect.height() - 22.0;
	constexpr float kWaveMax = 1.6f;

	const double colW = (waveRect.width() - 12.0) / static_cast<double>(ClipWaveformTap::kHistorySize);
	for (int i = 0; i < ClipWaveformTap::kHistorySize; ++i)
	{
		const auto& bin = m_history[static_cast<size_t>(i)];
		const double x = waveRect.left() + 6.0 + i * colW;
		const double preH = std::min(1.0, static_cast<double>(bin.prePeak) / kWaveMax) * waveH;
		const double postH = std::min(1.0, static_cast<double>(bin.postPeak) / kWaveMax) * waveH;

		// Clipped (shaved off) region in warm red-orange
		if (preH > postH + 0.5)
		{
			p.fillRect(QRectF(x, waveBase - preH, std::max(1.2, colW - 0.5), preH - postH),
				QColor(244, 91, 105, 170));
		}
		// Retained post-clip signal in amber/emerald
		if (postH > 0.5)
		{
			p.fillRect(QRectF(x, waveBase - postH, std::max(1.2, colW - 0.5), postH),
				QColor(255, 149, 62, 210));
		}
	}

	// Ceiling threshold horizontal line
	const double ceilY = waveBase - std::min(1.0, static_cast<double>(ceilLin) / kWaveMax) * waveH;
	p.setPen(QPen(QColor(244, 91, 105, 220), 1.4, Qt::DashLine));
	p.drawLine(QPointF(waveRect.left() + 4, ceilY), QPointF(waveRect.right() - 4, ceilY));

	p.setPen(QColor(148, 163, 184));
	p.drawText(waveRect.adjusted(8, 4, -8, -4), Qt::AlignTop | Qt::AlignLeft,
		tr("Clip Monitor  |  Ceiling: %1 dB").arg(params.ceilingDb, 0, 'f', 1));

	if (m_controls->effect())
	{
		const float gr = m_controls->effect()->dsp().gainReductionDb();
		p.setPen(gr < -0.2f ? QColor(244, 91, 105) : QColor(78, 205, 136));
		p.drawText(waveRect.adjusted(8, 4, -8, -4), Qt::AlignTop | Qt::AlignRight,
			tr("GR: %1 dB").arg(gr, 0, 'f', 1));
	}
}

SoftClipperView::SoftClipperView(SoftClipperControls* controls)
	: EffectControlDialog(controls)
	, m_controls(controls)
{
	setWindowTitle(tr("Soft Clipper & Saturator"));
	setStyleSheet(QStringLiteral(
		"QWidget { background: #10151E; color: #E2E8F0; font-size: 11px; }"
		"QComboBox, QDoubleSpinBox { background: #1A2230; color: #F8FAFC; border: 1px solid #334155; border-radius: 4px; padding: 2px 5px; }"
		"QPushButton { background: #1E293B; color: #E2E8F0; border: 1px solid #334155; border-radius: 4px; padding: 3px 8px; }"
		"QPushButton:hover { background: #293548; border-color: #FF953E; }"
		"QCheckBox { spacing: 5px; }"));

	auto* root = new QVBoxLayout(this);
	root->setContentsMargins(10, 10, 10, 10);
	root->setSpacing(8);

	// Top bar: curve + oversampling + auto-gain + quick preset buttons
	auto* topRow = new QHBoxLayout();
	topRow->addWidget(new QLabel(tr("Curve:")));
	m_curveCombo = new QComboBox();
	m_curveCombo->addItems({
		tr("Soft (Tanh)"),
		tr("Hard Brickwall"),
		tr("Cubic"),
		tr("Tube (Asym)"),
		tr("Analog Tape"),
		tr("PurestDrive (Airwindows)"),
		tr("Mackity Crunch (Airwindows)"),
		tr("ClipOnly2 (Airwindows)")
	});
	m_curveCombo->setToolTip(tr(
		"Waveshaper / saturation character.\n"
		"Airwindows modes (PurestDrive, Mackity, ClipOnly2) are MIT-licensed algorithms by Chris Johnson."));
	topRow->addWidget(m_curveCombo);

	topRow->addWidget(new QLabel(tr("Oversample:")));
	m_osCombo = new QComboBox();
	m_osCombo->addItems({tr("1x (Off)"), tr("2x"), tr("4x"), tr("8x")});
	topRow->addWidget(m_osCombo);

	m_autoGainCheck = new QCheckBox(tr("Auto Gain"));
	topRow->addWidget(m_autoGainCheck);
	topRow->addStretch(1);

	auto* resetBtn = new QPushButton(tr("Reset"));
	connect(resetBtn, &QPushButton::clicked, this, [this]() {
		m_controls->driveModel().setValue(0.0f);
		m_controls->ceilingModel().setValue(-0.1f);
		m_controls->curveModel().setValue(0);
		m_controls->kneeModel().setValue(0.5f);
		m_controls->oversampleModel().setValue(1);
		m_controls->outputGainModel().setValue(0.0f);
		m_controls->autoGainModel().setValue(false);
		m_controls->mixModel().setValue(1.0f);
	});
	topRow->addWidget(resetBtn);
	root->addLayout(topRow);

	// Visual display
	m_canvas = new SoftClipperCanvas(m_controls, this);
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
		s->setFixedWidth(82);
		ctlRow->addWidget(s);
		return s;
	};

	m_driveSpin = addSpin(tr("Drive:"), -12.0, 24.0, 0.5, 1, QStringLiteral(" dB"));
	m_ceilingSpin = addSpin(tr("Ceiling:"), -24.0, 0.0, 0.1, 1, QStringLiteral(" dB"));
	m_kneeSpin = addSpin(tr("Knee:"), 0.0, 100.0, 5.0, 0, QStringLiteral(" %"));
	m_outGainSpin = addSpin(tr("Out:"), -24.0, 12.0, 0.5, 1, QStringLiteral(" dB"));
	m_mixSpin = addSpin(tr("Mix:"), 0.0, 100.0, 5.0, 0, QStringLiteral(" %"));
	ctlRow->addStretch(1);
	root->addLayout(ctlRow);

	// Connect widgets -> models
	connect(m_curveCombo, &QComboBox::currentIndexChanged, this, [this](int idx) {
		if (!m_syncing && idx >= 0) { m_controls->curveModel().setValue(idx); }
	});
	connect(m_osCombo, &QComboBox::currentIndexChanged, this, [this](int idx) {
		if (!m_syncing && idx >= 0) { m_controls->oversampleModel().setValue(idx); }
	});
	connect(m_autoGainCheck, &QCheckBox::toggled, this, [this](bool v) {
		if (!m_syncing) { m_controls->autoGainModel().setValue(v); }
	});
	connect(m_driveSpin, &QDoubleSpinBox::valueChanged, this, [this](double v) {
		if (!m_syncing) { m_controls->driveModel().setValue(static_cast<float>(v)); }
	});
	connect(m_ceilingSpin, &QDoubleSpinBox::valueChanged, this, [this](double v) {
		if (!m_syncing) { m_controls->ceilingModel().setValue(static_cast<float>(v)); }
	});
	connect(m_kneeSpin, &QDoubleSpinBox::valueChanged, this, [this](double v) {
		if (!m_syncing) { m_controls->kneeModel().setValue(static_cast<float>(v / 100.0)); }
	});
	connect(m_outGainSpin, &QDoubleSpinBox::valueChanged, this, [this](double v) {
		if (!m_syncing) { m_controls->outputGainModel().setValue(static_cast<float>(v)); }
	});
	connect(m_mixSpin, &QDoubleSpinBox::valueChanged, this, [this](double v) {
		if (!m_syncing) { m_controls->mixModel().setValue(static_cast<float>(v / 100.0)); }
	});

	connect(m_controls, &SoftClipperControls::parametersChanged, this, &SoftClipperView::syncFromModels);
	syncFromModels();
}

void SoftClipperView::syncFromModels()
{
	m_syncing = true;
	m_curveCombo->setCurrentIndex(
		std::clamp(m_controls->curveModel().value(), 0, std::max(0, m_curveCombo->count() - 1)));
	m_osCombo->setCurrentIndex(
		std::clamp(m_controls->oversampleModel().value(), 0, std::max(0, m_osCombo->count() - 1)));
	m_autoGainCheck->setChecked(m_controls->autoGainModel().value());
	m_driveSpin->setValue(m_controls->driveModel().value());
	m_ceilingSpin->setValue(m_controls->ceilingModel().value());
	m_kneeSpin->setValue(m_controls->kneeModel().value() * 100.0);
	m_outGainSpin->setValue(m_controls->outputGainModel().value());
	m_mixSpin->setValue(m_controls->mixModel().value() * 100.0);
	m_syncing = false;
}

} // namespace lmms::gui
