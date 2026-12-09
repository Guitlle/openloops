/*
 * ChorusFlangerView.cpp - Custom UI for Chorus / Flanger / Phaser plugin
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

#include "ChorusFlangerView.h"

#include <algorithm>
#include <cmath>
#include <numbers>

#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QVBoxLayout>

#include "ChorusFlangerControls.h"
#include "ChorusFlangerEffect.h"
#include "Knob.h"

namespace lmms::gui
{

class ModulationPhaseWidget : public QWidget
{
public:
	explicit ModulationPhaseWidget(QWidget* parent = nullptr)
		: QWidget(parent)
	{
		setFixedHeight(42);
		setMinimumWidth(260);
	}

	void setState(float lfo, float depth, float spreadDeg)
	{
		m_lfo = lfo;
		m_depth = depth;
		m_spreadRad = spreadDeg * (std::numbers::pi_v<float> / 180.0f);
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
		const float midY = static_cast<float>(h) * 0.5f;
		const float amp = (midY - 6.0f) * std::clamp(m_depth, 0.1f, 1.0f);

		p.setPen(QColor(38, 44, 56));
		p.drawLine(0, static_cast<int>(midY), w, static_cast<int>(midY));

		const float basePhase = std::asin(std::clamp(m_lfo, -1.0f, 1.0f));
		auto drawWave = [&](float offsetRad, const QColor& col) {
			QPainterPath path;
			for (int x = 0; x < w; ++x)
			{
				const float t = (static_cast<float>(x) / static_cast<float>(std::max(1, w - 1)))
					* 2.0f * std::numbers::pi_v<float>;
				const float y = midY - amp * std::sin(t + basePhase + offsetRad);
				if (x == 0) { path.moveTo(x, y); }
				else { path.lineTo(x, y); }
			}
			p.setPen(QPen(col, 1.6));
			p.drawPath(path);
		};

		drawWave(0.0f, QColor(56, 189, 248));
		drawWave(m_spreadRad, QColor(168, 85, 247, 200));
	}

private:
	float m_lfo = 0.0f;
	float m_depth = 0.5f;
	float m_spreadRad = 1.57f;
};

ChorusFlangerView::ChorusFlangerView(ChorusFlangerControls* controls)
	: EffectControlDialog(controls)
	, m_controls(controls)
{
	setFixedSize(430, 196);
	setStyleSheet(QStringLiteral(
		"QWidget { background: #191c22; color: #e2e8f0; }"
		"QComboBox { background: #232730; color: #e2e8f0; border: 1px solid #3b4252; border-radius: 4px; padding: 2px 6px; }"));

	auto* root = new QVBoxLayout(this);
	root->setContentsMargins(10, 10, 10, 10);
	root->setSpacing(8);

	auto* topRow = new QHBoxLayout();
	auto* title = new QLabel(tr("MODULATION SUITE"), this);
	title->setStyleSheet(QStringLiteral("font-weight: bold; color: #a855f7;"));

	m_modeCombo = new QComboBox(this);
	m_modeCombo->addItem(tr("Chorus (3-Voice)"), 0);
	m_modeCombo->addItem(tr("Flanger"), 1);
	m_modeCombo->addItem(tr("Phaser (6-Stage)"), 2);
	m_modeCombo->addItem(tr("Dimension (4-Tap)"), 3);
	m_modeCombo->setCurrentIndex(controls->modeModel().value());
	connect(m_modeCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
		m_controls->modeModel().setValue(idx);
	});

	topRow->addWidget(title);
	topRow->addStretch(1);
	topRow->addWidget(m_modeCombo);
	root->addLayout(topRow);

	m_phaseWidget = new ModulationPhaseWidget(this);
	root->addWidget(m_phaseWidget);

	auto* knobRow = new QHBoxLayout();
	knobRow->setSpacing(10);
	auto addKnob = [&](FloatModel& model, const QString& label, const QString& unit) {
		auto* k = new Knob(KnobType::Bright26, label, this);
		k->setModel(&model);
		k->setHintText(label + QStringLiteral(":"), unit);
		knobRow->addWidget(k);
	};
	knobRow->addStretch(1);
	addKnob(controls->rateModel(), tr("RATE"), QStringLiteral(" Hz"));
	addKnob(controls->depthModel(), tr("DEPTH"), QStringLiteral("%"));
	addKnob(controls->feedbackModel(), tr("FDBK"), QStringLiteral("%"));
	addKnob(controls->spreadModel(), tr("SPREAD"), QStringLiteral("°"));
	addKnob(controls->toneModel(), tr("TONE"), QStringLiteral(" Hz"));
	addKnob(controls->mixModel(), tr("MIX"), QStringLiteral("%"));
	knobRow->addStretch(1);
	root->addLayout(knobRow);

	m_timer.setInterval(33);
	connect(&m_timer, &QTimer::timeout, this, &ChorusFlangerView::updateDisplay);
	m_timer.start();
}

void ChorusFlangerView::updateDisplay()
{
	if (!m_controls || !m_controls->effect()) { return; }
	m_phaseWidget->setState(
		m_controls->effect()->dsp().lfoIndicator(),
		m_controls->depthModel().value() * 0.01f,
		m_controls->spreadModel().value());
}

} // namespace lmms::gui
