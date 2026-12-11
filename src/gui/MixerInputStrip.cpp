/*
 * MixerInputStrip.cpp - Dedicated pre-capture Audio Input channel strip in the Mixer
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

#include "MixerInputStrip.h"

#include <QComboBox>
#include <QDoubleSpinBox>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLinearGradient>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>

#include "AudioEngine.h"
#include "AudioRecorder.h"
#include "EffectRackView.h"
#include "Engine.h"
#include "MixerView.h"

namespace lmms::gui
{

class MixerInputStrip::StereoMeterWidget : public QWidget
{
public:
	explicit StereoMeterWidget(QWidget* parent = nullptr)
		: QWidget(parent)
	{
		setMinimumHeight(48);
		setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
	}

	void setLevels(float l, float r)
	{
		const float cl = std::clamp(l, 0.0f, 1.2f);
		const float cr = std::clamp(r, 0.0f, 1.2f);
		if (std::abs(cl - m_left) > 0.004f || std::abs(cr - m_right) > 0.004f)
		{
			m_left = cl;
			m_right = cr;
			update();
		}
	}

protected:
	void paintEvent(QPaintEvent*) override
	{
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing, true);

		const QRect r = rect().adjusted(2, 2, -2, -2);
		p.fillRect(r, QColor(QStringLiteral("#0B111E")));
		p.setPen(QColor(QStringLiteral("#233044")));
		p.drawRect(r);

		const int innerH = std::max(4, r.height() - 4);
		const int barW = std::max(4, (r.width() - 9) / 2);
		const int xL = r.left() + 3;
		const int xR = xL + barW + 3;

		auto drawBar = [&](int x, float peak) {
			p.fillRect(QRect(x, r.top() + 2, barW, innerH), QColor(QStringLiteral("#131C2E")));
			// Perceptual dB scale: -48 dB .. 0 dB
			const float db = peak > 1e-5f ? 20.0f * std::log10(peak) : -60.0f;
			const float norm = std::clamp((db + 48.0f) / 48.0f, 0.0f, 1.0f);
			const int fillH = static_cast<int>(std::lround(norm * static_cast<float>(innerH)));
			if (fillH > 0)
			{
				QLinearGradient grad(x, r.bottom() - 2, x, r.top() + 2);
				grad.setColorAt(0.0, QColor(QStringLiteral("#10B981")));
				grad.setColorAt(0.72, QColor(QStringLiteral("#34D399")));
				grad.setColorAt(0.88, QColor(QStringLiteral("#F59E0B")));
				grad.setColorAt(1.0, QColor(QStringLiteral("#EF4444")));
				p.fillRect(QRect(x, r.bottom() - 2 - fillH, barW, fillH), grad);
			}
			if (peak >= 0.99f)
			{
				p.fillRect(QRect(x, r.top() + 2, barW, 3), QColor(QStringLiteral("#EF4444")));
			}
		};

		drawBar(xL, m_left);
		drawBar(xR, m_right);
	}

private:
	float m_left = 0.0f;
	float m_right = 0.0f;
};

MixerInputStrip::MixerInputStrip(QWidget* parent, MixerView* mixerView)
	: QFrame(parent)
	, m_mixerView(mixerView)
{
	setObjectName(QStringLiteral("mixerInputStrip"));
	setFixedWidth(78);
	setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);

	auto* ae = Engine::audioEngine();
	auto* rec = ae ? ae->audioRecorder() : nullptr;

	if (rec && rec->inputFxChain())
	{
		m_effectRackView = new EffectRackView(rec->inputFxChain(), mixerView);
		m_effectRackView->setFixedSize(245, 242);
	}

	auto* root = new QVBoxLayout(this);
	root->setContentsMargins(4, 5, 4, 5);
	root->setSpacing(4);

	m_headerBtn = new QPushButton(tr("IN"), this);
	m_headerBtn->setFocusPolicy(Qt::NoFocus);
	m_headerBtn->setFixedHeight(22);
	m_headerBtn->setCursor(Qt::PointingHandCursor);
	m_headerBtn->setToolTip(tr("Audio Input Strip (pre-capture conditioning & Input FX) — click to edit Input FX Rack"));
	connect(m_headerBtn, &QPushButton::clicked, this, [this]() { emit stripSelected(); });
	root->addWidget(m_headerBtn);

	m_modeCombo = new QComboBox(this);
	m_modeCombo->setFocusPolicy(Qt::NoFocus);
	m_modeCombo->setFixedHeight(20);
	m_modeCombo->addItem(tr("Stereo"), static_cast<int>(InputChannelMode::Stereo));
	m_modeCombo->addItem(tr("Mono L"), static_cast<int>(InputChannelMode::MonoLeft));
	m_modeCombo->addItem(tr("Mono R"), static_cast<int>(InputChannelMode::MonoRight));
	m_modeCombo->addItem(tr("Sum"), static_cast<int>(InputChannelMode::MonoSum));
	m_modeCombo->setToolTip(tr("Hardware input channel mapping"));
	connect(m_modeCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
		if (m_syncing) { return; }
		if (auto* a = Engine::audioEngine(); a && a->audioRecorder())
		{
			a->audioRecorder()->setInputChannelMode(static_cast<InputChannelMode>(m_modeCombo->itemData(idx).toInt()));
		}
	});
	root->addWidget(m_modeCombo);

	m_meter = new StereoMeterWidget(this);
	root->addWidget(m_meter, 1);

	m_gainSpin = new QDoubleSpinBox(this);
	m_gainSpin->setRange(-24.0, 24.0);
	m_gainSpin->setSingleStep(1.0);
	m_gainSpin->setDecimals(1);
	m_gainSpin->setSuffix(tr("dB"));
	m_gainSpin->setFixedHeight(20);
	m_gainSpin->setToolTip(tr("Pre-capture input gain"));
	connect(m_gainSpin, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [this](double val) {
		if (m_syncing) { return; }
		if (auto* a = Engine::audioEngine(); a && a->audioRecorder())
		{
			a->audioRecorder()->setInputGainDb(static_cast<float>(val));
		}
	});
	root->addWidget(m_gainSpin);

	auto* condGrid = new QGridLayout();
	condGrid->setContentsMargins(0, 0, 0, 0);
	condGrid->setSpacing(3);

	auto makeToggle = [&](const QString& label, const QString& tip) {
		auto* btn = new QPushButton(label, this);
		btn->setCheckable(true);
		btn->setFocusPolicy(Qt::NoFocus);
		btn->setFixedHeight(19);
		btn->setCursor(Qt::PointingHandCursor);
		btn->setToolTip(tip);
		return btn;
	};

	m_dcBtn = makeToggle(tr("DC"), tr("DC Offset Removal (6 Hz 1-pole high-pass before capture)"));
	m_hpfBtn = makeToggle(tr("HPF"), tr("Rumble High-Pass Filter (click to cycle Off / 40 / 80 / 120 Hz)"));
	m_phaseBtn = makeToggle(QStringLiteral("Ø"), tr("Invert input polarity (180°)"));
	m_monitorBtn = makeToggle(tr("MON"), tr("Direct live input monitoring (hear conditioned + Input FX signal)"));

	connect(m_dcBtn, &QPushButton::toggled, this, [this](bool on) {
		if (m_syncing) { return; }
		if (auto* a = Engine::audioEngine(); a && a->audioRecorder())
		{
			a->audioRecorder()->setDcOffsetFilterEnabled(on);
		}
	});
	connect(m_hpfBtn, &QPushButton::clicked, this, [this]() {
		if (m_syncing) { return; }
		if (auto* a = Engine::audioEngine(); a && a->audioRecorder())
		{
			const int cur = a->audioRecorder()->hpfFreqHz();
			const int next = (cur == 0) ? 40 : (cur <= 40 ? 80 : (cur <= 80 ? 120 : 0));
			a->audioRecorder()->setHpfFreqHz(next);
		}
	});
	connect(m_phaseBtn, &QPushButton::toggled, this, [this](bool on) {
		if (m_syncing) { return; }
		if (auto* a = Engine::audioEngine(); a && a->audioRecorder())
		{
			a->audioRecorder()->setPhaseInvertEnabled(on);
		}
	});
	connect(m_monitorBtn, &QPushButton::toggled, this, [this](bool on) {
		if (m_syncing) { return; }
		if (auto* a = Engine::audioEngine(); a && a->audioRecorder())
		{
			a->audioRecorder()->setDirectMonitorEnabled(on);
		}
	});

	condGrid->addWidget(m_dcBtn, 0, 0);
	condGrid->addWidget(m_hpfBtn, 0, 1);
	condGrid->addWidget(m_phaseBtn, 1, 0);
	condGrid->addWidget(m_monitorBtn, 1, 1);
	root->addLayout(condGrid);

	m_latCompBtn = makeToggle(tr("Lat Auto"), tr("Round-trip hardware latency compensation on recording & retro capture"));
	connect(m_latCompBtn, &QPushButton::toggled, this, [this](bool on) {
		if (m_syncing) { return; }
		if (auto* a = Engine::audioEngine(); a && a->audioRecorder())
		{
			a->audioRecorder()->setLatencyCompEnabled(on);
		}
	});
	root->addWidget(m_latCompBtn);

	m_latMsSpin = new QDoubleSpinBox(this);
	m_latMsSpin->setRange(-200.0, 200.0);
	m_latMsSpin->setSingleStep(1.0);
	m_latMsSpin->setDecimals(1);
	m_latMsSpin->setSuffix(tr("ms"));
	m_latMsSpin->setFixedHeight(20);
	m_latMsSpin->setToolTip(tr("Custom manual recording latency offset (ms)"));
	connect(m_latMsSpin, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [this](double val) {
		if (m_syncing) { return; }
		if (auto* a = Engine::audioEngine(); a && a->audioRecorder())
		{
			a->audioRecorder()->setLatencyOffsetMs(static_cast<float>(val));
		}
	});
	root->addWidget(m_latMsSpin);

	if (rec)
	{
		connect(rec, &AudioRecorder::inputSettingsChanged, this, &MixerInputStrip::syncFromRecorder);
	}

	applyStripStyle();
	syncFromRecorder();
}

void MixerInputStrip::setSelected(bool selected)
{
	if (m_selected == selected) { return; }
	m_selected = selected;
	applyStripStyle();
}

void MixerInputStrip::applyStripStyle()
{
	const QString border = m_selected ? QStringLiteral("#22D3EE") : QStringLiteral("#1E3A5F");
	const QString headerBg = m_selected ? QStringLiteral("#0891B2") : QStringLiteral("#0E7490");
	setStyleSheet(QStringLiteral(
		"QFrame#mixerInputStrip { background: #101827; border: 1px solid %1; border-radius: 4px; }"
		"QFrame#mixerInputStrip QPushButton { background: #1E293B; color: #CBD5E1; border: 1px solid #334155;"
		"  border-radius: 3px; font-size: 9px; font-weight: 600; padding: 0px 2px; }"
		"QFrame#mixerInputStrip QPushButton:checked { background: #0E7490; color: #F8FAFC; border-color: #22D3EE; }"
		"QFrame#mixerInputStrip QComboBox, QFrame#mixerInputStrip QDoubleSpinBox {"
		"  background: #0F172A; color: #E2E8F0; border: 1px solid #334155; border-radius: 3px; font-size: 9px; padding: 0px 2px; }")
		.arg(border));
	if (m_headerBtn)
	{
		m_headerBtn->setStyleSheet(QStringLiteral(
			"QPushButton { background: %1; color: #F8FAFC; border: 1px solid #22D3EE; border-radius: 3px; font-size: 10px; font-weight: 700; }")
			.arg(headerBg));
	}
	if (m_monitorBtn)
	{
		m_monitorBtn->setStyleSheet(QStringLiteral(
			"QPushButton { background: #1E293B; color: #CBD5E1; border: 1px solid #334155; border-radius: 3px; font-size: 9px; font-weight: 600; }"
			"QPushButton:checked { background: #059669; color: #F8FAFC; border-color: #34D399; }"));
	}
}

void MixerInputStrip::syncFromRecorder()
{
	auto* ae = Engine::audioEngine();
	auto* rec = ae ? ae->audioRecorder() : nullptr;
	if (!rec) { return; }

	m_syncing = true;
	const int modeIdx = m_modeCombo->findData(static_cast<int>(rec->inputChannelMode()));
	if (modeIdx >= 0) { m_modeCombo->setCurrentIndex(modeIdx); }
	m_gainSpin->setValue(static_cast<double>(rec->inputGainDb()));
	m_dcBtn->setChecked(rec->isDcOffsetFilterEnabled());
	const int hpf = rec->hpfFreqHz();
	m_hpfBtn->setChecked(hpf > 0);
	m_hpfBtn->setText(hpf > 0 ? QStringLiteral("%1").arg(hpf) : tr("HPF"));
	m_phaseBtn->setChecked(rec->isPhaseInvertEnabled());
	m_monitorBtn->setChecked(rec->isDirectMonitorEnabled());
	m_latCompBtn->setChecked(rec->isLatencyCompEnabled());
	m_latMsSpin->setValue(static_cast<double>(rec->latencyOffsetMs()));
	m_latMsSpin->setEnabled(rec->isLatencyCompEnabled());
	m_syncing = false;
}

void MixerInputStrip::updateMeter()
{
	auto* ae = Engine::audioEngine();
	auto* rec = ae ? ae->audioRecorder() : nullptr;
	if (rec && m_meter)
	{
		m_meter->setLevels(rec->livePeakLeft(), rec->livePeakRight());
	}
}

void MixerInputStrip::mousePressEvent(QMouseEvent* event)
{
	if (event->button() == Qt::LeftButton)
	{
		emit stripSelected();
	}
	QFrame::mousePressEvent(event);
}

} // namespace lmms::gui
