/*
 * LimiterView.cpp - Custom UI for Limiter / Soft Clipper effect plugin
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

#include "LimiterView.h"

#include <algorithm>
#include <cmath>

#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QVBoxLayout>

#include "Knob.h"
#include "LimiterControls.h"
#include "LimiterEffect.h"

namespace lmms::gui
{

class LimiterMeterWidget : public QWidget
{
public:
	explicit LimiterMeterWidget(QWidget* parent = nullptr)
		: QWidget(parent)
	{
		setFixedHeight(44);
		setMinimumWidth(260);
	}

	void setValues(float outL, float outR, float grDb)
	{
		m_outL = std::max(outL, m_outL * 0.85f);
		m_outR = std::max(outR, m_outR * 0.85f);
		m_grDb = std::max(grDb, m_grDb * 0.82f);
		update();
	}

protected:
	void paintEvent(QPaintEvent*) override
	{
		QPainter p(this);
		p.fillRect(rect(), QColor(18, 21, 27));

		const int w = width() - 8;
		auto ampToNorm = [](float a) -> float {
			const float db = a > 1e-6f ? 20.0f * std::log10(a) : -60.0f;
			return std::clamp((db + 60.0f) / 60.0f, 0.0f, 1.0f);
		};

		// Output L/R bars
		p.fillRect(4, 4, w, 9, QColor(32, 36, 44));
		p.fillRect(4, 4, static_cast<int>(w * ampToNorm(m_outL)), 9, QColor(56, 189, 248));
		p.fillRect(4, 15, w, 9, QColor(32, 36, 44));
		p.fillRect(4, 15, static_cast<int>(w * ampToNorm(m_outR)), 9, QColor(56, 189, 248));

		// Gain Reduction bar (draws from right to left in amber/red)
		p.fillRect(4, 28, w, 11, QColor(32, 36, 44));
		const float grNorm = std::clamp(m_grDb / 24.0f, 0.0f, 1.0f);
		const int grW = static_cast<int>(w * grNorm);
		if (grW > 0)
		{
			p.fillRect(4 + (w - grW), 28, grW, 11, QColor(245, 158, 11));
		}
	}

private:
	float m_outL = 0.0f;
	float m_outR = 0.0f;
	float m_grDb = 0.0f;
};

LimiterView::LimiterView(LimiterControls* controls)
	: EffectControlDialog(controls)
	, m_controls(controls)
{
	setFixedSize(340, 178);
	setStyleSheet(QStringLiteral(
		"QWidget { background: #191c22; color: #e2e8f0; }"
		"QComboBox { background: #232730; color: #e2e8f0; border: 1px solid #3b4252; border-radius: 4px; padding: 2px 6px; }"));

	auto* root = new QVBoxLayout(this);
	root->setContentsMargins(10, 10, 10, 10);
	root->setSpacing(8);

	auto* topRow = new QHBoxLayout();
	auto* title = new QLabel(tr("LIMITER / SOFT CLIP"), this);
	title->setStyleSheet(QStringLiteral("font-weight: bold; color: #38bdf8; letter-spacing: 0.5px;"));
	m_modeCombo = new QComboBox(this);
	m_modeCombo->addItem(tr("Brickwall"), 0);
	m_modeCombo->addItem(tr("Soft Clip"), 1);
	m_modeCombo->addItem(tr("Warm Sat"), 2);
	m_modeCombo->setCurrentIndex(controls->modeModel().value());
	connect(m_modeCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
		m_controls->modeModel().setValue(idx);
	});
	m_grLabel = new QLabel(QStringLiteral("GR: 0.0 dB"), this);
	m_grLabel->setStyleSheet(QStringLiteral("font-family: monospace; color: #f59e0b; font-weight: bold;"));

	topRow->addWidget(title);
	topRow->addStretch(1);
	topRow->addWidget(m_modeCombo);
	topRow->addWidget(m_grLabel);
	root->addLayout(topRow);

	m_meter = new LimiterMeterWidget(this);
	root->addWidget(m_meter);

	auto* knobRow = new QHBoxLayout();
	knobRow->setSpacing(12);
	auto makeKnob = [&](FloatModel& model, const QString& label, const QString& unit) -> Knob* {
		auto* k = new Knob(KnobType::Bright26, label, this);
		k->setModel(&model);
		k->setHintText(label + QStringLiteral(":"), unit);
		return k;
	};
	m_gainKnob = makeKnob(controls->inputGainModel(), tr("GAIN"), QStringLiteral(" dB"));
	m_ceilingKnob = makeKnob(controls->ceilingModel(), tr("CEIL"), QStringLiteral(" dB"));
	m_releaseKnob = makeKnob(controls->releaseModel(), tr("REL"), QStringLiteral(" ms"));
	m_lookaheadKnob = makeKnob(controls->lookaheadModel(), tr("LOOK"), QStringLiteral(" ms"));

	knobRow->addStretch(1);
	knobRow->addWidget(m_gainKnob);
	knobRow->addWidget(m_ceilingKnob);
	knobRow->addWidget(m_releaseKnob);
	knobRow->addWidget(m_lookaheadKnob);
	knobRow->addStretch(1);
	root->addLayout(knobRow);

	m_timer.setInterval(33);
	connect(&m_timer, &QTimer::timeout, this, &LimiterView::updateMeters);
	m_timer.start();
}

void LimiterView::updateMeters()
{
	if (!m_controls || !m_controls->effect()) { return; }
	const auto& dsp = m_controls->effect()->dsp();
	const float gr = dsp.gainReductionDb();
	m_meter->setValues(dsp.outputPeakLeft(), dsp.outputPeakRight(), gr);
	m_grLabel->setText(QStringLiteral("GR: -%1 dB").arg(gr, 0, 'f', 1));
}

} // namespace lmms::gui
