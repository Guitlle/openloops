/*
 * AutoFilterView.cpp - Custom UI for AutoFilter plugin with live modulated cutoff display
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

#include "AutoFilterView.h"

#include <algorithm>
#include <cmath>

#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QVBoxLayout>

#include "AutoFilterControls.h"
#include "AutoFilterDsp.h"
#include "AutoFilterEffect.h"
#include "Knob.h"

namespace lmms::gui
{

class FilterResponseDisplay : public QWidget
{
public:
	explicit FilterResponseDisplay(QWidget* parent = nullptr)
		: QWidget(parent)
	{
		setFixedHeight(70);
		setMinimumWidth(300);
	}

	void setState(AutoFilterType type, float baseCutoff, float effCutoff, float res)
	{
		m_type = type;
		m_baseCutoff = baseCutoff;
		m_effCutoff = effCutoff;
		m_res = res;
		update();
	}

protected:
	void paintEvent(QPaintEvent*) override
	{
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing, true);
		p.fillRect(rect(), QColor(18, 21, 27));

		const int w = width();
		const int h = height();
		const int midY = h / 2;

		p.setPen(QColor(38, 44, 56));
		p.drawLine(0, midY, w, midY);

		auto freqToX = [w](float hz) -> float {
			const float norm = (std::log10(std::clamp(hz, 20.0f, 20000.0f)) - std::log10(20.0f))
				/ (std::log10(20000.0f) - std::log10(20.0f));
			return norm * static_cast<float>(w);
		};

		// Draw live filter magnitude curve (analog SVF transfer function approximation)
		QPainterPath path;
		const float fc = std::max(20.0f, m_effCutoff);
		const float q = 1.0f / std::max(0.08f, 2.0f * (1.0f - m_res));
		const int stages = (m_type == AutoFilterType::LowPass24 || m_type == AutoFilterType::HighPass24) ? 2 : 1;

		for (int x = 0; x < w; ++x)
		{
			const float norm = static_cast<float>(x) / static_cast<float>(std::max(1, w - 1));
			const float f = 20.0f * std::pow(1000.0f, norm);
			const float r = f / fc;
			const float r2 = r * r;
			const float denom = std::sqrt((1.0f - r2) * (1.0f - r2) + (r / q) * (r / q));
			float mag = 1.0f;
			switch (m_type)
			{
			case AutoFilterType::HighPass12:
			case AutoFilterType::HighPass24:
				mag = r2 / std::max(1e-5f, denom);
				break;
			case AutoFilterType::BandPass12:
				mag = (r / q) / std::max(1e-5f, denom);
				break;
			case AutoFilterType::Notch:
				mag = std::abs(1.0f - r2) / std::max(1e-5f, denom);
				break;
			case AutoFilterType::LowPass12:
			case AutoFilterType::LowPass24:
			default:
				mag = 1.0f / std::max(1e-5f, denom);
				break;
			}
			if (stages == 2) { mag *= mag; }
			const float db = std::clamp(20.0f * std::log10(std::max(mag, 1e-4f)), -30.0f, 18.0f);
			const float y = static_cast<float>(h) * (1.0f - (db + 30.0f) / 48.0f);
			if (x == 0) { path.moveTo(x, y); }
			else { path.lineTo(x, y); }
		}

		p.setPen(QPen(QColor(56, 189, 248), 2.0));
		p.drawPath(path);

		// Base cutoff marker & modulated cutoff indicator
		const float baseX = freqToX(m_baseCutoff);
		const float effX = freqToX(m_effCutoff);
		p.setPen(QPen(QColor(148, 163, 184, 120), 1.0, Qt::DashLine));
		p.drawLine(QPointF(baseX, 2), QPointF(baseX, h - 2));
		p.setPen(QPen(QColor(250, 204, 21, 220), 1.5));
		p.drawLine(QPointF(effX, 2), QPointF(effX, h - 2));
	}

private:
	AutoFilterType m_type = AutoFilterType::LowPass12;
	float m_baseCutoff = 2000.0f;
	float m_effCutoff = 2000.0f;
	float m_res = 0.25f;
};

AutoFilterView::AutoFilterView(AutoFilterControls* controls)
	: EffectControlDialog(controls)
	, m_controls(controls)
{
	setFixedSize(410, 220);
	setStyleSheet(QStringLiteral(
		"QWidget { background: #191c22; color: #e2e8f0; }"
		"QComboBox { background: #232730; color: #e2e8f0; border: 1px solid #3b4252; border-radius: 4px; padding: 2px 6px; }"));

	auto* root = new QVBoxLayout(this);
	root->setContentsMargins(10, 10, 10, 10);
	root->setSpacing(8);

	auto* topRow = new QHBoxLayout();
	auto* title = new QLabel(tr("AUTO FILTER"), this);
	title->setStyleSheet(QStringLiteral("font-weight: bold; color: #38bdf8;"));

	m_typeCombo = new QComboBox(this);
	m_typeCombo->addItem(tr("LP 12dB"), 0);
	m_typeCombo->addItem(tr("LP 24dB"), 1);
	m_typeCombo->addItem(tr("HP 12dB"), 2);
	m_typeCombo->addItem(tr("HP 24dB"), 3);
	m_typeCombo->addItem(tr("BP 12dB"), 4);
	m_typeCombo->addItem(tr("Notch"), 5);
	m_typeCombo->setCurrentIndex(controls->typeModel().value());
	connect(m_typeCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
		m_controls->typeModel().setValue(idx);
	});

	m_shapeCombo = new QComboBox(this);
	m_shapeCombo->addItem(tr("Sine"), 0);
	m_shapeCombo->addItem(tr("Tri"), 1);
	m_shapeCombo->addItem(tr("Saw"), 2);
	m_shapeCombo->addItem(tr("S&H"), 3);
	m_shapeCombo->setCurrentIndex(controls->lfoShapeModel().value());
	connect(m_shapeCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
		m_controls->lfoShapeModel().setValue(idx);
	});

	m_cutoffLabel = new QLabel(QStringLiteral("2000 Hz"), this);
	m_cutoffLabel->setStyleSheet(QStringLiteral("font-family: monospace; color: #facc15; font-size: 11px;"));

	topRow->addWidget(title);
	topRow->addStretch(1);
	topRow->addWidget(m_typeCombo);
	topRow->addWidget(m_shapeCombo);
	topRow->addWidget(m_cutoffLabel);
	root->addLayout(topRow);

	m_display = new FilterResponseDisplay(this);
	root->addWidget(m_display);

	auto* knobRow = new QHBoxLayout();
	knobRow->setSpacing(10);
	auto addKnob = [&](FloatModel& model, const QString& label, const QString& unit) {
		auto* k = new Knob(KnobType::Bright26, label, this);
		k->setModel(&model);
		k->setHintText(label + QStringLiteral(":"), unit);
		knobRow->addWidget(k);
	};
	knobRow->addStretch(1);
	addKnob(controls->cutoffModel(), tr("CUTOFF"), QStringLiteral(" Hz"));
	addKnob(controls->resonanceModel(), tr("RES"), QStringLiteral("%"));
	addKnob(controls->driveModel(), tr("DRIVE"), QStringLiteral(" dB"));
	addKnob(controls->lfoRateModel(), tr("LFO HZ"), QStringLiteral(" Hz"));
	addKnob(controls->lfoDepthModel(), tr("LFO"), QStringLiteral("%"));
	addKnob(controls->envDepthModel(), tr("ENV"), QStringLiteral("%"));
	knobRow->addStretch(1);
	root->addLayout(knobRow);

	m_timer.setInterval(33);
	connect(&m_timer, &QTimer::timeout, this, &AutoFilterView::updateDisplay);
	m_timer.start();
}

void AutoFilterView::updateDisplay()
{
	if (!m_controls || !m_controls->effect()) { return; }
	const float eff = m_controls->effect()->dsp().effectiveCutoffHz();
	const auto type = static_cast<AutoFilterType>(std::clamp(m_controls->typeModel().value(), 0, 5));
	m_display->setState(type, m_controls->cutoffModel().value(), eff, m_controls->resonanceModel().value() * 0.01f);
	m_cutoffLabel->setText(eff >= 1000.0f
		? QStringLiteral("%1 kHz").arg(eff * 0.001f, 0, 'f', 2)
		: QStringLiteral("%1 Hz").arg(eff, 0, 'f', 0));
}

} // namespace lmms::gui
