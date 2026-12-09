/*
 * UtilityView.cpp - High-DPI interactive UI for Utility (Stereo & Gain Tool)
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

#include "UtilityView.h"

#include <algorithm>
#include <cmath>

#include <QCheckBox>
#include <QDoubleSpinBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPushButton>
#include <QVBoxLayout>

#include "UtilityControls.h"
#include "UtilityEffect.h"

namespace lmms::gui
{

UtilityMeterWidget::UtilityMeterWidget(UtilityControls* controls, QWidget* parent)
	: QWidget(parent)
	, m_controls(controls)
{
	setMinimumSize(460, 118);
	connect(m_controls, &UtilityControls::parametersChanged, this, QOverload<>::of(&QWidget::update));
	m_timer.setInterval(33);
	connect(&m_timer, &QTimer::timeout, this, QOverload<>::of(&QWidget::update));
	m_timer.start();
}

void UtilityMeterWidget::paintEvent(QPaintEvent*)
{
	QPainter p(this);
	p.setRenderHint(QPainter::Antialiasing, true);

	const QRectF r = rect();
	p.fillRect(r, QColor(13, 17, 23));

	const UtilityEffect* fx = m_controls ? m_controls->effect() : nullptr;
	const float peakL = fx ? fx->dsp().peakL() : 0.0f;
	const float peakR = fx ? fx->dsp().peakR() : 0.0f;
	const float corr = fx ? fx->dsp().correlation() : 1.0f;

	auto linToNorm = [](float lin) {
		const float db = (lin > 1e-6f) ? (20.0f * std::log10(lin)) : -60.0f;
		return std::clamp((db + 60.0f) / 60.0f, 0.0f, 1.0f);
	};

	const double pad = 12.0;
	const double barW = r.width() - 2.0 * pad - 34.0;
	p.setFont(QFont(QStringLiteral("Sans"), 8));

	// L / R peak bars
	auto drawBar = [&](double y, const QString& label, float peak) {
		p.setPen(QColor(148, 163, 184));
		p.drawText(QRectF(pad, y, 22, 16), Qt::AlignVCenter | Qt::AlignLeft, label);

		const QRectF track(pad + 26.0, y + 2.0, barW, 12.0);
		p.setPen(QPen(QColor(36, 46, 62), 1.0));
		p.setBrush(QColor(22, 30, 42));
		p.drawRoundedRect(track, 3.0, 3.0);

		const float norm = linToNorm(peak);
		if (norm > 0.005f)
		{
			const QColor col = (peak > 0.99f) ? QColor(244, 91, 105)
				: (peak > 0.7f ? QColor(249, 200, 70) : QColor(56, 189, 248));
			p.setPen(Qt::NoPen);
			p.setBrush(col);
			p.drawRoundedRect(QRectF(track.left(), track.top(), track.width() * norm, track.height()), 3.0, 3.0);
		}
	};

	drawBar(pad, QStringLiteral("L"), peakL);
	drawBar(pad + 22.0, QStringLiteral("R"), peakR);

	// Phase Correlation Meter (-1 .. +1)
	const double cy = pad + 56.0;
	p.setPen(QColor(148, 163, 184));
	p.drawText(QRectF(pad, cy - 2.0, r.width() - 2.0 * pad, 16), Qt::AlignLeft,
		tr("Phase Correlation: %1").arg(corr, 0, 'f', 2));

	const QRectF corrRect(pad, cy + 16.0, r.width() - 2.0 * pad, 16.0);
	p.setPen(QPen(QColor(36, 46, 62), 1.0));
	p.setBrush(QColor(22, 30, 42));
	p.drawRoundedRect(corrRect, 4.0, 4.0);

	const double midX = corrRect.center().x();
	const double posX = midX + std::clamp(static_cast<double>(corr), -1.0, 1.0) * (corrRect.width() * 0.48);
	const QColor corrCol = (corr < 0.0f) ? QColor(244, 91, 105)
		: (corr < 0.35f ? QColor(249, 200, 70) : QColor(78, 205, 136));
	p.setPen(Qt::NoPen);
	p.setBrush(corrCol);
	const double fillLeft = std::min(midX, posX);
	const double fillWidth = std::max(3.0, std::abs(posX - midX));
	p.drawRoundedRect(QRectF(fillLeft, corrRect.top() + 2.0, fillWidth, corrRect.height() - 4.0), 2.0, 2.0);

	p.setPen(QColor(100, 116, 139));
	p.drawLine(QPointF(midX, corrRect.top()), QPointF(midX, corrRect.bottom()));
	p.drawText(corrRect.adjusted(4, 18, -4, 18), Qt::AlignLeft, QStringLiteral("-1"));
	p.drawText(corrRect.adjusted(4, 18, -4, 18), Qt::AlignHCenter, QStringLiteral("0"));
	p.drawText(corrRect.adjusted(4, 18, -4, 18), Qt::AlignRight, QStringLiteral("+1"));
}

UtilityView::UtilityView(UtilityControls* controls)
	: EffectControlDialog(controls)
	, m_controls(controls)
{
	setWindowTitle(tr("Utility (Stereo & Gain)"));
	setStyleSheet(QStringLiteral(
		"QWidget { background: #10151E; color: #E2E8F0; font-size: 11px; }"
		"QDoubleSpinBox { background: #1A2230; color: #F8FAFC; border: 1px solid #334155; border-radius: 4px; padding: 2px 5px; }"
		"QPushButton { background: #1E293B; color: #E2E8F0; border: 1px solid #334155; border-radius: 4px; padding: 3px 9px; font-weight: bold; }"
		"QPushButton:checked { background: #38BDF8; color: #0F172A; border-color: #7DD3FC; }"
		"QPushButton:hover { border-color: #38BDF8; }"));

	auto* root = new QVBoxLayout(this);
	root->setContentsMargins(10, 10, 10, 10);
	root->setSpacing(8);

	// Toggle row: Invert L, Invert R, Swap L/R, Mono, Mute, Reset
	auto* btnRow = new QHBoxLayout();
	auto makeToggle = [&](const QString& text) {
		auto* b = new QPushButton(text);
		b->setCheckable(true);
		btnRow->addWidget(b);
		return b;
	};
	m_invLBtn = makeToggle(tr("Ø L"));
	m_invRBtn = makeToggle(tr("Ø R"));
	m_swapBtn = makeToggle(tr("Swap L/R"));
	m_monoBtn = makeToggle(tr("Mono"));
	m_muteBtn = makeToggle(tr("Mute"));
	btnRow->addStretch(1);

	auto* resetBtn = new QPushButton(tr("Reset"));
	connect(resetBtn, &QPushButton::clicked, this, [this]() {
		m_controls->gainModel().setValue(0.0f);
		m_controls->balanceModel().setValue(0.0f);
		m_controls->widthModel().setValue(1.0f);
		m_controls->bassMonoModel().setValue(false);
		m_controls->bassMonoFreqModel().setValue(120.0f);
		m_controls->widenerModel().setValue(0.0f);
		m_controls->invertLModel().setValue(false);
		m_controls->invertRModel().setValue(false);
		m_controls->swapLRModel().setValue(false);
		m_controls->monoSumModel().setValue(false);
		m_controls->muteModel().setValue(false);
	});
	btnRow->addWidget(resetBtn);
	root->addLayout(btnRow);

	// Meter display
	m_meter = new UtilityMeterWidget(m_controls, this);
	root->addWidget(m_meter);

	// Row 1: Gain, Balance, Stereo Width, Widener
	auto* row1 = new QHBoxLayout();
	auto addSpin = [&](QHBoxLayout* row, const QString& label, double mn, double mx, double step, int dec, const QString& suf) {
		row->addWidget(new QLabel(label));
		auto* s = new QDoubleSpinBox();
		s->setRange(mn, mx);
		s->setSingleStep(step);
		s->setDecimals(dec);
		if (!suf.isEmpty()) { s->setSuffix(suf); }
		s->setFixedWidth(84);
		row->addWidget(s);
		return s;
	};

	m_gainSpin = addSpin(row1, tr("Gain:"), -60.0, 24.0, 0.5, 1, QStringLiteral(" dB"));
	m_balanceSpin = addSpin(row1, tr("Balance:"), -100.0, 100.0, 5.0, 0, QStringLiteral(" %"));
	m_widthSpin = addSpin(row1, tr("Width:"), 0.0, 200.0, 5.0, 0, QStringLiteral(" %"));
	m_widenerSpin = addSpin(row1, tr("Widener:"), 0.0, 100.0, 5.0, 0, QStringLiteral(" %"));
	row1->addStretch(1);
	root->addLayout(row1);

	// Row 2: Bass Mono crossover
	auto* row2 = new QHBoxLayout();
	m_bassMonoCheck = new QCheckBox(tr("Bass Mono (24 dB/oct Side HPF)"));
	row2->addWidget(m_bassMonoCheck);
	m_bassFreqSpin = addSpin(row2, tr("Below:"), 20.0, 300.0, 5.0, 0, QStringLiteral(" Hz"));
	row2->addStretch(1);
	root->addLayout(row2);

	// Wire signals -> models
	connect(m_invLBtn, &QPushButton::toggled, this, [this](bool v) { if (!m_syncing) { m_controls->invertLModel().setValue(v); } });
	connect(m_invRBtn, &QPushButton::toggled, this, [this](bool v) { if (!m_syncing) { m_controls->invertRModel().setValue(v); } });
	connect(m_swapBtn, &QPushButton::toggled, this, [this](bool v) { if (!m_syncing) { m_controls->swapLRModel().setValue(v); } });
	connect(m_monoBtn, &QPushButton::toggled, this, [this](bool v) { if (!m_syncing) { m_controls->monoSumModel().setValue(v); } });
	connect(m_muteBtn, &QPushButton::toggled, this, [this](bool v) { if (!m_syncing) { m_controls->muteModel().setValue(v); } });

	connect(m_gainSpin, &QDoubleSpinBox::valueChanged, this, [this](double v) {
		if (!m_syncing) { m_controls->gainModel().setValue(static_cast<float>(v)); }
	});
	connect(m_balanceSpin, &QDoubleSpinBox::valueChanged, this, [this](double v) {
		if (!m_syncing) { m_controls->balanceModel().setValue(static_cast<float>(v / 100.0)); }
	});
	connect(m_widthSpin, &QDoubleSpinBox::valueChanged, this, [this](double v) {
		if (!m_syncing) { m_controls->widthModel().setValue(static_cast<float>(v / 100.0)); }
	});
	connect(m_widenerSpin, &QDoubleSpinBox::valueChanged, this, [this](double v) {
		if (!m_syncing) { m_controls->widenerModel().setValue(static_cast<float>(v / 100.0)); }
	});
	connect(m_bassMonoCheck, &QCheckBox::toggled, this, [this](bool v) {
		if (!m_syncing) { m_controls->bassMonoModel().setValue(v); }
	});
	connect(m_bassFreqSpin, &QDoubleSpinBox::valueChanged, this, [this](double v) {
		if (!m_syncing) { m_controls->bassMonoFreqModel().setValue(static_cast<float>(v)); }
	});

	connect(m_controls, &UtilityControls::parametersChanged, this, &UtilityView::syncFromModels);
	syncFromModels();
}

void UtilityView::syncFromModels()
{
	m_syncing = true;
	m_invLBtn->setChecked(m_controls->invertLModel().value());
	m_invRBtn->setChecked(m_controls->invertRModel().value());
	m_swapBtn->setChecked(m_controls->swapLRModel().value());
	m_monoBtn->setChecked(m_controls->monoSumModel().value());
	m_muteBtn->setChecked(m_controls->muteModel().value());
	m_gainSpin->setValue(m_controls->gainModel().value());
	m_balanceSpin->setValue(m_controls->balanceModel().value() * 100.0);
	m_widthSpin->setValue(m_controls->widthModel().value() * 100.0);
	m_widenerSpin->setValue(m_controls->widenerModel().value() * 100.0);
	const bool bm = m_controls->bassMonoModel().value();
	m_bassMonoCheck->setChecked(bm);
	m_bassFreqSpin->setEnabled(bm);
	m_bassFreqSpin->setValue(m_controls->bassMonoFreqModel().value());
	m_syncing = false;
}

} // namespace lmms::gui
