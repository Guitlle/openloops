/*
 * LoFiColorView.cpp - High-DPI 5-module UI for Lo-Fi Color (Tape / Vinyl / Crush)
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

#include "LoFiColorView.h"

#include <algorithm>
#include <cmath>
#include <numbers>

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QVBoxLayout>

#include "LoFiColorControls.h"
#include "LoFiColorEffect.h"

namespace lmms::gui
{

LoFiVisualizer::LoFiVisualizer(LoFiColorControls* controls, QWidget* parent)
	: QWidget(parent)
	, m_controls(controls)
{
	setMinimumSize(600, 96);
	connect(m_controls, &LoFiColorControls::parametersChanged, this, QOverload<>::of(&QWidget::update));
	m_timer.setInterval(33);
	connect(&m_timer, &QTimer::timeout, this, [this]() {
		const float rate = m_controls ? m_controls->wobbleRateModel().value() : 1.0f;
		m_spinAngle += 0.06f + rate * 0.02f;
		if (m_spinAngle > 6.2831853f) { m_spinAngle -= 6.2831853f; }
		update();
	});
	m_timer.start();
}

void LoFiVisualizer::paintEvent(QPaintEvent*)
{
	QPainter p(this);
	p.setRenderHint(QPainter::Antialiasing, true);
	const QRectF full = rect();
	p.fillRect(full, QColor(13, 17, 23));

	const QRectF box = full.adjusted(8, 8, -8, -8);
	p.setPen(QPen(QColor(36, 46, 62), 1.0));
	p.setBrush(QColor(18, 24, 34));
	p.drawRoundedRect(box, 6.0, 6.0);

	const LoFiColorParams params = m_controls->currentParams();
	const LoFiColorEffect* fx = m_controls->effect();
	const float liveWob = fx ? fx->dsp().visualWobble() : 0.0f;

	// Left: spinning vinyl/tape reel emblem
	const double r = std::min(box.height() * 0.36, 30.0);
	const QPointF center(box.left() + r + 18.0, box.center().y());
	p.setPen(QPen(QColor(244, 114, 182, 200), 1.6));
	p.setBrush(QColor(14, 18, 26));
	p.drawEllipse(center, r, r);
	p.setPen(QPen(QColor(249, 200, 70, 150), 1.0));
	p.drawEllipse(center, r * 0.62, r * 0.62);
	p.setBrush(QColor(244, 91, 105));
	p.drawEllipse(center, 4.5, 4.5);
	const double spokeA = m_spinAngle + liveWob * 0.4;
	p.setPen(QPen(QColor(249, 200, 70, 210), 1.5));
	p.drawLine(center, center + QPointF(std::cos(spokeA) * r * 0.85, std::sin(spokeA) * r * 0.85));

	// Right: stylized tone-bandpass + wobble curve preview
	const QRectF waveBox(center.x() + r + 18.0, box.top() + 8.0, box.right() - (center.x() + r + 28.0), box.height() - 16.0);
	const double midY = waveBox.center().y();
	QPainterPath path;
	constexpr int kSteps = 120;
	const float qStep = (params.bitDepth < 15.9f) ? std::pow(2.0f, std::min(6.0f, params.bitDepth - 1.0f)) : 0.0f;
	for (int i = 0; i <= kSteps; ++i)
	{
		const double t = static_cast<double>(i) / kSteps;
		const double x = waveBox.left() + t * waveBox.width();
		double yNorm = std::sin(t * 6.0 * std::numbers::pi + m_spinAngle * 0.8 + params.wobbleAmount * std::sin(t * 14.0) * 1.4);
		if (qStep > 0.0f)
		{
			yNorm = std::round(yNorm * qStep) / qStep;
		}
		if (params.drive > 0.05f)
		{
			yNorm = std::tanh(yNorm * (1.0 + params.drive * 3.0));
		}
		const double y = midY - yNorm * (waveBox.height() * 0.36);
		if (i == 0) { path.moveTo(x, y); }
		else { path.lineTo(x, y); }
	}
	p.setPen(QPen(QColor(244, 114, 182), 2.0));
	p.setBrush(Qt::NoBrush);
	p.drawPath(path);

	p.setPen(QColor(148, 163, 184));
	p.setFont(QFont(QStringLiteral("Sans"), 8));
	p.drawText(waveBox, Qt::AlignTop | Qt::AlignRight,
		tr("Tone: %1 Hz – %2 Hz  |  %3-bit / %4x")
			.arg(params.hpFreqHz, 0, 'f', 0)
			.arg(params.lpFreqHz, 0, 'f', 0)
			.arg(params.bitDepth, 0, 'f', 1)
			.arg(params.downsample, 0, 'f', 1));
}

LoFiColorView::LoFiColorView(LoFiColorControls* controls)
	: EffectControlDialog(controls)
	, m_controls(controls)
{
	setWindowTitle(tr("Lo-Fi Color (Tape / Vinyl / Crush)"));
	setStyleSheet(QStringLiteral(
		"QWidget { background: #10151E; color: #E2E8F0; font-size: 11px; }"
		"QFrame#card { background: #161D2A; border: 1px solid #2A364B; border-radius: 6px; }"
		"QComboBox, QDoubleSpinBox { background: #1E2738; color: #F8FAFC; border: 1px solid #334155; border-radius: 4px; padding: 2px 5px; }"));

	auto* root = new QVBoxLayout(this);
	root->setContentsMargins(10, 10, 10, 10);
	root->setSpacing(8);

	// Top bar: Preset picker + Global Mix & Out Gain
	auto* topRow = new QHBoxLayout();
	topRow->addWidget(new QLabel(tr("Preset:")));
	m_presetCombo = new QComboBox();
	m_presetCombo->addItems({tr("Vinyl Dusty"), tr("VHS Cassette"), tr("8-Bit Retro"), tr("Lo-Fi Keys"), tr("Radio Phone")});
	topRow->addWidget(m_presetCombo);
	topRow->addStretch(1);

	auto makeSpin = [](double mn, double mx, double step, int dec, const QString& suf, int w = 78) {
		auto* s = new QDoubleSpinBox();
		s->setRange(mn, mx);
		s->setSingleStep(step);
		s->setDecimals(dec);
		if (!suf.isEmpty()) { s->setSuffix(suf); }
		s->setFixedWidth(w);
		return s;
	};

	topRow->addWidget(new QLabel(tr("Mix:")));
	m_mixSpin = makeSpin(0.0, 100.0, 5.0, 0, QStringLiteral(" %"), 72);
	topRow->addWidget(m_mixSpin);

	topRow->addWidget(new QLabel(tr("Out:")));
	m_outGainSpin = makeSpin(-18.0, 12.0, 0.5, 1, QStringLiteral(" dB"), 78);
	topRow->addWidget(m_outGainSpin);
	root->addLayout(topRow);

	// Visualizer
	m_vis = new LoFiVisualizer(m_controls, this);
	root->addWidget(m_vis);

	// 5 Module Cards row: Wobble | Noise | Crush | Drive | Tone/Space
	auto* cardsRow = new QHBoxLayout();
	cardsRow->setSpacing(6);

	auto makeCard = [&](const QString& title, const QString& accentHex) {
		auto* frame = new QFrame();
		frame->setObjectName(QStringLiteral("card"));
		auto* lay = new QVBoxLayout(frame);
		lay->setContentsMargins(8, 6, 8, 8);
		lay->setSpacing(5);
		auto* lbl = new QLabel(title);
		lbl->setStyleSheet(QStringLiteral("font-weight: bold; color: %1;").arg(accentHex));
		lay->addWidget(lbl);
		cardsRow->addWidget(frame);
		return lay;
	};

	auto addRow = [](QVBoxLayout* lay, const QString& text, QWidget* w) {
		auto* r = new QHBoxLayout();
		r->addWidget(new QLabel(text));
		r->addStretch(1);
		r->addWidget(w);
		lay->addLayout(r);
	};

	// Card 1: Wobble
	auto* c1 = makeCard(tr("WOBBLE"), QStringLiteral("#F472B6"));
	m_wobbleSpin = makeSpin(0.0, 100.0, 5.0, 0, QStringLiteral(" %"));
	m_wobbleRateSpin = makeSpin(0.2, 8.0, 0.1, 1, QStringLiteral(" Hz"));
	m_flutterSpin = makeSpin(0.0, 100.0, 5.0, 0, QStringLiteral(" %"));
	addRow(c1, tr("Wow:"), m_wobbleSpin);
	addRow(c1, tr("Rate:"), m_wobbleRateSpin);
	addRow(c1, tr("Flut:"), m_flutterSpin);
	c1->addStretch(1);

	// Card 2: Noise
	auto* c2 = makeCard(tr("NOISE"), QStringLiteral("#F9C846"));
	m_noiseSpin = makeSpin(0.0, 100.0, 5.0, 0, QStringLiteral(" %"));
	m_noiseFollowCheck = new QCheckBox(tr("Follow Signal"));
	addRow(c2, tr("Level:"), m_noiseSpin);
	c2->addWidget(m_noiseFollowCheck);
	c2->addStretch(1);

	// Card 3: Crush
	auto* c3 = makeCard(tr("CRUSH"), QStringLiteral("#38BDF8"));
	m_bitsSpin = makeSpin(2.0, 16.0, 0.5, 1, QStringLiteral(" b"));
	m_dsSpin = makeSpin(1.0, 32.0, 0.5, 1, QStringLiteral("x"));
	addRow(c3, tr("Bits:"), m_bitsSpin);
	addRow(c3, tr("Rate:"), m_dsSpin);
	c3->addStretch(1);

	// Card 4: Drive
	auto* c4 = makeCard(tr("DRIVE"), QStringLiteral("#FF953E"));
	m_driveSpin = makeSpin(0.0, 100.0, 5.0, 0, QStringLiteral(" %"));
	addRow(c4, tr("Sat:"), m_driveSpin);
	c4->addStretch(1);

	// Card 5: Tone / Space
	auto* c5 = makeCard(tr("TONE & SPACE"), QStringLiteral("#4ECD88"));
	m_hpSpin = makeSpin(20.0, 2000.0, 20.0, 0, QStringLiteral(" Hz"), 84);
	m_lpSpin = makeSpin(800.0, 20000.0, 200.0, 0, QStringLiteral(" Hz"), 84);
	m_spaceSpin = makeSpin(0.0, 100.0, 5.0, 0, QStringLiteral(" %"), 84);
	addRow(c5, tr("HP:"), m_hpSpin);
	addRow(c5, tr("LP:"), m_lpSpin);
	addRow(c5, tr("Space:"), m_spaceSpin);
	c5->addStretch(1);

	root->addLayout(cardsRow);

	// Wire widgets -> models
	connect(m_presetCombo, &QComboBox::activated, this, [this](int idx) {
		if (!m_syncing && idx >= 0) { m_controls->applyPreset(static_cast<LoFiPreset>(idx)); }
	});
	connect(m_wobbleSpin, &QDoubleSpinBox::valueChanged, this, [this](double v) {
		if (!m_syncing) { m_controls->wobbleAmountModel().setValue(static_cast<float>(v / 100.0)); }
	});
	connect(m_wobbleRateSpin, &QDoubleSpinBox::valueChanged, this, [this](double v) {
		if (!m_syncing) { m_controls->wobbleRateModel().setValue(static_cast<float>(v)); }
	});
	connect(m_flutterSpin, &QDoubleSpinBox::valueChanged, this, [this](double v) {
		if (!m_syncing) { m_controls->flutterModel().setValue(static_cast<float>(v / 100.0)); }
	});
	connect(m_noiseSpin, &QDoubleSpinBox::valueChanged, this, [this](double v) {
		if (!m_syncing) { m_controls->noiseAmountModel().setValue(static_cast<float>(v / 100.0)); }
	});
	connect(m_noiseFollowCheck, &QCheckBox::toggled, this, [this](bool v) {
		if (!m_syncing) { m_controls->noiseFollowModel().setValue(v); }
	});
	connect(m_bitsSpin, &QDoubleSpinBox::valueChanged, this, [this](double v) {
		if (!m_syncing) { m_controls->bitDepthModel().setValue(static_cast<float>(v)); }
	});
	connect(m_dsSpin, &QDoubleSpinBox::valueChanged, this, [this](double v) {
		if (!m_syncing) { m_controls->downsampleModel().setValue(static_cast<float>(v)); }
	});
	connect(m_driveSpin, &QDoubleSpinBox::valueChanged, this, [this](double v) {
		if (!m_syncing) { m_controls->driveModel().setValue(static_cast<float>(v / 100.0)); }
	});
	connect(m_hpSpin, &QDoubleSpinBox::valueChanged, this, [this](double v) {
		if (!m_syncing) { m_controls->hpFreqModel().setValue(static_cast<float>(v)); }
	});
	connect(m_lpSpin, &QDoubleSpinBox::valueChanged, this, [this](double v) {
		if (!m_syncing) { m_controls->lpFreqModel().setValue(static_cast<float>(v)); }
	});
	connect(m_spaceSpin, &QDoubleSpinBox::valueChanged, this, [this](double v) {
		if (!m_syncing) { m_controls->spaceModel().setValue(static_cast<float>(v / 100.0)); }
	});
	connect(m_mixSpin, &QDoubleSpinBox::valueChanged, this, [this](double v) {
		if (!m_syncing) { m_controls->mixModel().setValue(static_cast<float>(v / 100.0)); }
	});
	connect(m_outGainSpin, &QDoubleSpinBox::valueChanged, this, [this](double v) {
		if (!m_syncing) { m_controls->outputGainModel().setValue(static_cast<float>(v)); }
	});

	connect(m_controls, &LoFiColorControls::parametersChanged, this, &LoFiColorView::syncFromModels);
	syncFromModels();
}

void LoFiColorView::syncFromModels()
{
	m_syncing = true;
	m_wobbleSpin->setValue(m_controls->wobbleAmountModel().value() * 100.0);
	m_wobbleRateSpin->setValue(m_controls->wobbleRateModel().value());
	m_flutterSpin->setValue(m_controls->flutterModel().value() * 100.0);
	m_noiseSpin->setValue(m_controls->noiseAmountModel().value() * 100.0);
	m_noiseFollowCheck->setChecked(m_controls->noiseFollowModel().value());
	m_bitsSpin->setValue(m_controls->bitDepthModel().value());
	m_dsSpin->setValue(m_controls->downsampleModel().value());
	m_driveSpin->setValue(m_controls->driveModel().value() * 100.0);
	m_hpSpin->setValue(m_controls->hpFreqModel().value());
	m_lpSpin->setValue(m_controls->lpFreqModel().value());
	m_spaceSpin->setValue(m_controls->spaceModel().value() * 100.0);
	m_mixSpin->setValue(m_controls->mixModel().value() * 100.0);
	m_outGainSpin->setValue(m_controls->outputGainModel().value());
	m_syncing = false;
}

} // namespace lmms::gui
