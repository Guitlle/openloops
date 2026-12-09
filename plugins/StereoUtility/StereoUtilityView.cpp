/*
 * StereoUtilityView.cpp - Custom UI for Stereo Utility plugin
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

#include "StereoUtilityView.h"

#include <algorithm>

#include <QCheckBox>
#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QVBoxLayout>

#include "Knob.h"
#include "StereoUtilityControls.h"
#include "StereoUtilityEffect.h"

namespace lmms::gui
{

class CorrelationMeterWidget : public QWidget
{
public:
	explicit CorrelationMeterWidget(QWidget* parent = nullptr)
		: QWidget(parent)
	{
		setFixedHeight(22);
		setMinimumWidth(260);
	}

	void setCorrelation(float corr)
	{
		m_corr = m_corr * 0.75f + std::clamp(corr, -1.0f, 1.0f) * 0.25f;
		update();
	}

protected:
	void paintEvent(QPaintEvent*) override
	{
		QPainter p(this);
		p.fillRect(rect(), QColor(18, 21, 27));

		const int midX = width() / 2;
		const int barH = height() - 6;
		p.fillRect(4, 3, width() - 8, barH, QColor(32, 36, 44));

		// Center tick
		p.setPen(QColor(100, 116, 139));
		p.drawLine(midX, 2, midX, height() - 2);

		const int halfW = (width() - 8) / 2;
		const int px = static_cast<int>(m_corr * static_cast<float>(halfW));
		if (px >= 0)
		{
			p.fillRect(midX, 4, std::max(2, px), barH - 2, QColor(46, 204, 113));
		}
		else
		{
			p.fillRect(midX + px, 4, std::max(2, -px), barH - 2, QColor(231, 76, 60));
		}
	}

private:
	float m_corr = 1.0f;
};

StereoUtilityView::StereoUtilityView(StereoUtilityControls* controls)
	: EffectControlDialog(controls)
	, m_controls(controls)
{
	setFixedSize(405, 202);
	setStyleSheet(QStringLiteral(
		"QWidget { background: #191c22; color: #e2e8f0; }"
		"QComboBox { background: #232730; color: #e2e8f0; border: 1px solid #3b4252; border-radius: 4px; padding: 2px 6px; }"
		"QCheckBox { color: #cbd5e1; spacing: 4px; }"));

	auto* root = new QVBoxLayout(this);
	root->setContentsMargins(10, 10, 10, 10);
	root->setSpacing(8);

	auto* topRow = new QHBoxLayout();
	auto* title = new QLabel(tr("STEREO & GAIN UTILITY"), this);
	title->setStyleSheet(QStringLiteral("font-weight: bold; color: #38bdf8; letter-spacing: 0.5px;"));
	m_listenCombo = new QComboBox(this);
	m_listenCombo->addItem(tr("Stereo"), 0);
	m_listenCombo->addItem(tr("Mid Only"), 1);
	m_listenCombo->addItem(tr("Side Only"), 2);
	m_listenCombo->addItem(tr("Mono"), 3);
	m_listenCombo->setCurrentIndex(controls->listenModeModel().value());
	connect(m_listenCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
		m_controls->listenModeModel().setValue(idx);
	});
	m_corrLabel = new QLabel(QStringLiteral("Corr: +1.00"), this);
	m_corrLabel->setStyleSheet(QStringLiteral("font-family: monospace; color: #2ecc71; font-size: 11px;"));

	topRow->addWidget(title);
	topRow->addStretch(1);
	topRow->addWidget(m_listenCombo);
	root->addLayout(topRow);

	auto* corrRow = new QHBoxLayout();
	m_corrMeter = new CorrelationMeterWidget(this);
	corrRow->addWidget(m_corrMeter, 1);
	corrRow->addWidget(m_corrLabel);
	root->addLayout(corrRow);

	auto* knobRow = new QHBoxLayout();
	knobRow->setSpacing(10);
	auto makeKnob = [&](FloatModel& model, const QString& label, const QString& unit) -> Knob* {
		auto* k = new Knob(KnobType::Bright26, label, this);
		k->setModel(&model);
		k->setHintText(label + QStringLiteral(":"), unit);
		return k;
	};
	m_gainKnob = makeKnob(controls->gainModel(), tr("GAIN"), QStringLiteral(" dB"));
	m_panKnob = makeKnob(controls->panModel(), tr("PAN"), QStringLiteral("%"));
	m_widthKnob = makeKnob(controls->widthModel(), tr("WIDTH"), QStringLiteral("%"));
	m_monoBassKnob = makeKnob(controls->monoBassModel(), tr("MONO B"), QStringLiteral(" Hz"));
	m_widenerKnob = makeKnob(controls->widenerModel(), tr("WIDEN"), QStringLiteral("%"));

	knobRow->addStretch(1);
	knobRow->addWidget(m_gainKnob);
	knobRow->addWidget(m_panKnob);
	knobRow->addWidget(m_widthKnob);
	knobRow->addWidget(m_monoBassKnob);
	knobRow->addWidget(m_widenerKnob);
	knobRow->addStretch(1);
	root->addLayout(knobRow);

	auto* checkRow = new QHBoxLayout();
	m_invLCheck = new QCheckBox(tr("Invert L (Ø)"), this);
	m_invLCheck->setChecked(controls->invertLeftModel().value());
	connect(m_invLCheck, &QCheckBox::toggled, this, [this](bool c) { m_controls->invertLeftModel().setValue(c); });

	m_invRCheck = new QCheckBox(tr("Invert R (Ø)"), this);
	m_invRCheck->setChecked(controls->invertRightModel().value());
	connect(m_invRCheck, &QCheckBox::toggled, this, [this](bool c) { m_controls->invertRightModel().setValue(c); });

	m_swapCheck = new QCheckBox(tr("Swap L↔R"), this);
	m_swapCheck->setChecked(controls->swapLRModel().value());
	connect(m_swapCheck, &QCheckBox::toggled, this, [this](bool c) { m_controls->swapLRModel().setValue(c); });

	m_muteCheck = new QCheckBox(tr("Mute"), this);
	m_muteCheck->setChecked(controls->muteModel().value());
	connect(m_muteCheck, &QCheckBox::toggled, this, [this](bool c) { m_controls->muteModel().setValue(c); });

	checkRow->addStretch(1);
	checkRow->addWidget(m_invLCheck);
	checkRow->addWidget(m_invRCheck);
	checkRow->addWidget(m_swapCheck);
	checkRow->addWidget(m_muteCheck);
	checkRow->addStretch(1);
	root->addLayout(checkRow);

	m_timer.setInterval(33);
	connect(&m_timer, &QTimer::timeout, this, &StereoUtilityView::updateMeters);
	m_timer.start();
}

void StereoUtilityView::updateMeters()
{
	if (!m_controls || !m_controls->effect()) { return; }
	const float corr = m_controls->effect()->dsp().correlation();
	m_corrMeter->setCorrelation(corr);
	m_corrLabel->setText(QStringLiteral("Corr: %1%2")
		.arg(corr >= 0.0f ? QStringLiteral("+") : QStringLiteral(""))
		.arg(corr, 0, 'f', 2));
}

} // namespace lmms::gui
