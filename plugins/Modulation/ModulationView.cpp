/*
 * ModulationView.cpp - High-DPI UI for 4-in-1 Modulation FX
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

#include "ModulationView.h"

#include <algorithm>
#include <cmath>
#include <numbers>

#include <QDoubleSpinBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QVBoxLayout>

#include "ModulationControls.h"
#include "ModulationEffect.h"

namespace lmms::gui
{

namespace
{

QColor modeAccent(ModulationMode mode)
{
	switch (mode)
	{
	case ModulationMode::Chorus:    return QColor(192, 132, 252); // Soft Violet
	case ModulationMode::Dimension: return QColor( 56, 189, 248); // Sky Cyan
	case ModulationMode::Flanger:   return QColor(244, 114, 182); // Magenta
	case ModulationMode::Phaser:    return QColor( 78, 205, 136); // Emerald
	}
	return QColor(192, 132, 252);
}

} // namespace

ModulationVisualizer::ModulationVisualizer(ModulationControls* controls, QWidget* parent)
	: QWidget(parent)
	, m_controls(controls)
{
	setMinimumSize(500, 140);
	connect(m_controls, &ModulationControls::parametersChanged, this, QOverload<>::of(&QWidget::update));
	m_timer.setInterval(33);
	connect(&m_timer, &QTimer::timeout, this, [this]() {
		if (m_controls)
		{
			const float rate = m_controls->rateModel().value();
			m_animPhase += rate * 0.033f;
			if (m_animPhase >= 1.0f) { m_animPhase -= std::floor(m_animPhase); }
		}
		update();
	});
	m_timer.start();
}

void ModulationVisualizer::paintEvent(QPaintEvent*)
{
	QPainter p(this);
	p.setRenderHint(QPainter::Antialiasing, true);

	const QRectF r = rect();
	p.fillRect(r, QColor(13, 17, 23));

	const ModulationParams params = m_controls->currentParams();
	const QColor accent = modeAccent(params.mode);

	const QRectF box = r.adjusted(10, 10, -10, -10);
	p.setPen(QPen(QColor(36, 46, 62), 1.0));
	p.setBrush(QColor(18, 24, 34));
	p.drawRoundedRect(box, 6.0, 6.0);

	// Center line
	p.setPen(QPen(QColor(42, 54, 72), 1.0, Qt::DashLine));
	p.drawLine(QPointF(box.left() + 6, box.center().y()), QPointF(box.right() - 6, box.center().y()));

	// Draw L and R LFO modulation curves showing stereo spread and depth
	constexpr int kSteps = 128;
	const double amp = (box.height() * 0.36) * std::max(0.08f, params.depth);
	const double spread = static_cast<double>(params.stereoPhase) * std::numbers::pi;
	const double phaseRad = static_cast<double>(m_animPhase) * 2.0 * std::numbers::pi;

	QPainterPath pathL, pathR;
	for (int i = 0; i <= kSteps; ++i)
	{
		const double t = static_cast<double>(i) / kSteps;
		const double x = box.left() + 8.0 + t * (box.width() - 16.0);
		const double angle = t * 4.0 * std::numbers::pi - phaseRad;
		const double yL = box.center().y() - std::sin(angle) * amp;
		const double yR = box.center().y() - std::sin(angle + spread) * amp;
		if (i == 0)
		{
			pathL.moveTo(x, yL);
			pathR.moveTo(x, yR);
		}
		else
		{
			pathL.lineTo(x, yL);
			pathR.lineTo(x, yR);
		}
	}

	QColor rCol = accent.lighter(135);
	rCol.setAlpha(155);
	p.setBrush(Qt::NoBrush);
	p.setPen(QPen(rCol, 1.6, Qt::DashLine));
	p.drawPath(pathR);
	p.setPen(QPen(accent, 2.2));
	p.drawPath(pathL);

	p.setPen(QColor(148, 163, 184));
	p.setFont(QFont(QStringLiteral("Sans"), 8));
	const char* modeTitle = (params.mode == ModulationMode::Chorus) ? "Vintage BBD Chorus"
		: (params.mode == ModulationMode::Dimension) ? "4-Tap Dimension Expander"
		: (params.mode == ModulationMode::Flanger) ? "Resonant Stereo Flanger"
		: "6-Stage Allpass Phaser";
	p.drawText(box.adjusted(8, 5, -8, -5), Qt::AlignTop | Qt::AlignLeft,
		tr("%1  |  %2 Hz  |  Spread: %3°")
			.arg(QString::fromLatin1(modeTitle))
			.arg(params.rateHz, 0, 'f', 2)
			.arg(params.stereoPhase * 180.0f, 0, 'f', 0));
}

ModulationView::ModulationView(ModulationControls* controls)
	: EffectControlDialog(controls)
	, m_controls(controls)
{
	setWindowTitle(tr("Modulation Suite"));
	setStyleSheet(QStringLiteral(
		"QWidget { background: #10151E; color: #E2E8F0; font-size: 11px; }"
		"QDoubleSpinBox { background: #1A2230; color: #F8FAFC; border: 1px solid #334155; border-radius: 4px; padding: 2px 5px; }"
		"QPushButton { background: #1E293B; color: #E2E8F0; border: 1px solid #334155; border-radius: 4px; padding: 4px 12px; font-weight: bold; }"));

	auto* root = new QVBoxLayout(this);
	root->setContentsMargins(10, 10, 10, 10);
	root->setSpacing(8);

	// Mode selector tabs
	auto* modeRow = new QHBoxLayout();
	const std::array<QString, 4> modeNames = {tr("Chorus"), tr("Dimension"), tr("Flanger"), tr("Phaser")};
	for (int i = 0; i < 4; ++i)
	{
		auto* btn = new QPushButton(modeNames[static_cast<size_t>(i)]);
		btn->setCheckable(true);
		connect(btn, &QPushButton::clicked, this, [this, i]() {
			m_controls->modeModel().setValue(i);
		});
		m_modeButtons[static_cast<size_t>(i)] = btn;
		modeRow->addWidget(btn);
	}
	modeRow->addStretch(1);
	root->addLayout(modeRow);

	// Visualizer
	m_vis = new ModulationVisualizer(m_controls, this);
	root->addWidget(m_vis, 1);

	// Controls row
	auto* row1 = new QHBoxLayout();
	auto addSpin = [&](QHBoxLayout* row, const QString& label, double mn, double mx, double step, int dec, const QString& suf, QLabel** outLbl = nullptr) {
		auto* lbl = new QLabel(label);
		if (outLbl) { *outLbl = lbl; }
		row->addWidget(lbl);
		auto* s = new QDoubleSpinBox();
		s->setRange(mn, mx);
		s->setSingleStep(step);
		s->setDecimals(dec);
		if (!suf.isEmpty()) { s->setSuffix(suf); }
		s->setFixedWidth(86);
		row->addWidget(s);
		return s;
	};

	m_rateSpin = addSpin(row1, tr("Rate:"), 0.05, 10.0, 0.1, 2, QStringLiteral(" Hz"));
	m_depthSpin = addSpin(row1, tr("Depth:"), 0.0, 100.0, 5.0, 0, QStringLiteral(" %"));
	m_fbSpin = addSpin(row1, tr("Feedback:"), -90.0, 90.0, 5.0, 0, QStringLiteral(" %"), &m_fbLabel);
	row1->addStretch(1);
	root->addLayout(row1);

	auto* row2 = new QHBoxLayout();
	m_spreadSpin = addSpin(row2, tr("Spread:"), 0.0, 180.0, 10.0, 0, QStringLiteral("°"));
	m_toneSpin = addSpin(row2, tr("Tone:"), 800.0, 20000.0, 250.0, 0, QStringLiteral(" Hz"));
	m_mixSpin = addSpin(row2, tr("Mix:"), 0.0, 100.0, 5.0, 0, QStringLiteral(" %"));
	row2->addStretch(1);
	root->addLayout(row2);

	// Wire spins -> models
	connect(m_rateSpin, &QDoubleSpinBox::valueChanged, this, [this](double v) {
		if (!m_syncing) { m_controls->rateModel().setValue(static_cast<float>(v)); }
	});
	connect(m_depthSpin, &QDoubleSpinBox::valueChanged, this, [this](double v) {
		if (!m_syncing) { m_controls->depthModel().setValue(static_cast<float>(v / 100.0)); }
	});
	connect(m_fbSpin, &QDoubleSpinBox::valueChanged, this, [this](double v) {
		if (!m_syncing) { m_controls->feedbackModel().setValue(static_cast<float>(v / 100.0)); }
	});
	connect(m_spreadSpin, &QDoubleSpinBox::valueChanged, this, [this](double v) {
		if (!m_syncing) { m_controls->stereoPhaseModel().setValue(static_cast<float>(v / 180.0)); }
	});
	connect(m_toneSpin, &QDoubleSpinBox::valueChanged, this, [this](double v) {
		if (!m_syncing) { m_controls->toneModel().setValue(static_cast<float>(v)); }
	});
	connect(m_mixSpin, &QDoubleSpinBox::valueChanged, this, [this](double v) {
		if (!m_syncing) { m_controls->mixModel().setValue(static_cast<float>(v / 100.0)); }
	});

	connect(m_controls, &ModulationControls::parametersChanged, this, &ModulationView::syncFromModels);
	syncFromModels();
}

void ModulationView::syncFromModels()
{
	m_syncing = true;
	const int modeIdx = std::clamp(m_controls->modeModel().value(), 0, 3);
	const auto mode = static_cast<ModulationMode>(modeIdx);
	for (int i = 0; i < 4; ++i)
	{
		QPushButton* b = m_modeButtons[static_cast<size_t>(i)];
		const bool sel = (i == modeIdx);
		const QColor c = modeAccent(static_cast<ModulationMode>(i));
		b->setChecked(sel);
		b->setStyleSheet(QStringLiteral(
			"QPushButton { background: %1; color: %2; border: 1px solid %3; border-radius: 4px; padding: 4px 12px; font-weight: bold; }")
			.arg(sel ? c.name() : QStringLiteral("#1E293B"))
			.arg(sel ? QStringLiteral("#0F172A") : QStringLiteral("#CBD5E1"))
			.arg(sel ? c.lighter(120).name() : QStringLiteral("#334155")));
	}
	m_fbLabel->setText(mode == ModulationMode::Dimension ? tr("Size:") : tr("Feedback:"));

	m_rateSpin->setValue(m_controls->rateModel().value());
	m_depthSpin->setValue(m_controls->depthModel().value() * 100.0);
	m_fbSpin->setValue(m_controls->feedbackModel().value() * 100.0);
	m_spreadSpin->setValue(m_controls->stereoPhaseModel().value() * 180.0);
	m_toneSpin->setValue(m_controls->toneModel().value());
	m_mixSpin->setValue(m_controls->mixModel().value() * 100.0);
	m_syncing = false;
}

} // namespace lmms::gui
