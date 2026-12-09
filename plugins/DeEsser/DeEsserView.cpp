/*
 * DeEsserView.cpp - Custom Qt UI for OpenLoops Vocal De-Esser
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

#include "DeEsserView.h"

#include <algorithm>
#include <array>
#include <cmath>

#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QVBoxLayout>

#include "ComboBox.h"
#include "DeEsserControls.h"
#include "DeEsserEffect.h"
#include "Knob.h"
#include "LedCheckBox.h"

namespace lmms::gui
{

class DeEsserTraceWidget : public QWidget
{
public:
	explicit DeEsserTraceWidget(QWidget* parent = nullptr)
		: QWidget(parent)
	{
		setMinimumSize(340, 86);
		setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
		m_grHistory.fill(0.0f);
		m_sibHistory.fill(-90.0f);
	}

	void pushSample(float grDb, float sibDb, float threshDb)
	{
		m_grHistory[m_head] = std::clamp(grDb, 0.0f, 24.0f);
		m_sibHistory[m_head] = std::clamp(sibDb, -60.0f, 0.0f);
		m_threshDb = std::clamp(threshDb, -60.0f, 0.0f);
		m_head = (m_head + 1) % kHistorySize;
		update();
	}

protected:
	void paintEvent(QPaintEvent*) override
	{
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing, true);
		p.fillRect(rect(), QColor(18, 22, 29));

		const int w = width();
		const int h = height();
		const double stepX = static_cast<double>(w) / static_cast<double>(kHistorySize);

		// Grid reference lines
		p.setPen(QPen(QColor(32, 39, 50), 1.0, Qt::DashLine));
		p.drawLine(0, h / 3, w, h / 3);
		p.drawLine(0, 2 * h / 3, w, 2 * h / 3);

		// Sibilance band level trace (bottom-up subtle cyan bars)
		for (size_t i = 0; i < kHistorySize; ++i)
		{
			const size_t idx = (m_head + i) % kHistorySize;
			const double norm = std::clamp((static_cast<double>(m_sibHistory[idx]) + 60.0) / 60.0, 0.0, 1.0);
			if (norm > 0.01)
			{
				const double barH = norm * static_cast<double>(h - 6);
				p.fillRect(QRectF(static_cast<double>(i) * stepX, h - barH, std::max(1.5, stepX), barH),
					QColor(56, 189, 248, 85));
			}
			// Top-down Gain Reduction bars (vivid rose/amber)
			const double grNorm = std::clamp(static_cast<double>(m_grHistory[idx]) / 24.0, 0.0, 1.0);
			if (grNorm > 0.005)
			{
				const double grH = grNorm * static_cast<double>(h - 6);
				p.fillRect(QRectF(static_cast<double>(i) * stepX, 0.0, std::max(1.5, stepX), grH),
					QColor(244, 63, 94, 215));
			}
		}

		// Threshold line
		const double thNorm = std::clamp((static_cast<double>(m_threshDb) + 60.0) / 60.0, 0.0, 1.0);
		const int thY = static_cast<int>(std::lround(h - thNorm * (h - 6)));
		p.setPen(QPen(QColor(250, 204, 21, 180), 1.0, Qt::DashLine));
		p.drawLine(0, thY, w, thY);

		p.setPen(QColor(148, 163, 184));
		QFont sf = font();
		sf.setPixelSize(9);
		p.setFont(sf);
		p.drawText(6, 12, QStringLiteral("GR (0 .. -24 dB)"));
		p.drawText(w - 86, h - 5, QStringLiteral("Sibilance Band"));
	}

private:
	static constexpr size_t kHistorySize = 128;
	std::array<float, kHistorySize> m_grHistory{};
	std::array<float, kHistorySize> m_sibHistory{};
	float m_threshDb = -24.0f;
	size_t m_head = 0;
};

DeEsserView::DeEsserView(DeEsserControls* controls)
	: EffectControlDialog(controls)
	, m_controls(controls)
{
	setFixedSize(384, 232);
	setStyleSheet(QStringLiteral(
		"QWidget { background: #161a21; color: #e2e8f0; }"
		"QLabel { color: #94a3b8; font-size: 10px; }"));

	auto* root = new QVBoxLayout(this);
	root->setContentsMargins(10, 8, 10, 8);
	root->setSpacing(8);

	auto* header = new QHBoxLayout();
	auto* title = new QLabel(tr("DE-ESSER"), this);
	title->setStyleSheet(QStringLiteral("color: #f8fafc; font-weight: bold; font-size: 11px; letter-spacing: 1px;"));
	header->addWidget(title);

	auto* modeCombo = new ComboBox(this);
	modeCombo->setModel(&controls->modeModel());
	modeCombo->setFixedWidth(122);
	header->addWidget(modeCombo);

	auto* listenLed = new LedCheckBox(tr("Listen"), this);
	listenLed->setModel(&controls->listenModel());
	header->addWidget(listenLed);

	header->addStretch(1);
	m_grLabel = new QLabel(QStringLiteral("GR: 0.0 dB"), this);
	m_grLabel->setStyleSheet(QStringLiteral("color: #fb7185; font-family: monospace; font-weight: bold; font-size: 11px;"));
	header->addWidget(m_grLabel);
	root->addLayout(header);

	m_trace = new DeEsserTraceWidget(this);
	root->addWidget(m_trace);

	auto* knobRow = new QHBoxLayout();
	knobRow->setSpacing(8);

	auto addKnob = [&](const QString& label, FloatModel& model, const QString& unit) {
		auto* col = new QVBoxLayout();
		col->setSpacing(2);
		auto* k = new Knob(KnobType::Bright26, this);
		k->setModel(&model);
		k->setHintText(label + QStringLiteral(":"), unit);
		auto* lbl = new QLabel(label, this);
		lbl->setAlignment(Qt::AlignCenter);
		col->addWidget(k, 0, Qt::AlignHCenter);
		col->addWidget(lbl);
		knobRow->addLayout(col);
	};

	addKnob(tr("FREQ"), controls->frequencyModel(), QStringLiteral(" Hz"));
	addKnob(tr("Q"), controls->bandwidthModel(), QStringLiteral(""));
	addKnob(tr("THRESH"), controls->thresholdModel(), QStringLiteral(" dB"));
	addKnob(tr("RANGE"), controls->rangeModel(), QStringLiteral(" dB"));
	addKnob(tr("REL"), controls->releaseModel(), QStringLiteral(" ms"));
	root->addLayout(knobRow);

	m_timer.setInterval(33);
	connect(&m_timer, &QTimer::timeout, this, &DeEsserView::updateMeters);
	m_timer.start();
}

void DeEsserView::updateMeters()
{
	if (!m_controls || !m_controls->effect()) { return; }
	const auto& dsp = m_controls->effect()->dsp();
	const float gr = dsp.gainReductionDb();
	const float sib = dsp.sibilanceLevelDb();
	m_trace->pushSample(gr, sib, m_controls->thresholdModel().value());
	m_grLabel->setText(QStringLiteral("GR: -%1 dB").arg(gr, 0, 'f', 1));
}

} // namespace lmms::gui
