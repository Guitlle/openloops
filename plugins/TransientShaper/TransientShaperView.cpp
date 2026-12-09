/*
 * TransientShaperView.cpp - Custom Qt UI for OpenLoops Transient Shaper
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

#include "TransientShaperView.h"

#include <algorithm>
#include <array>
#include <cmath>

#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QVBoxLayout>

#include "Knob.h"
#include "LedCheckBox.h"
#include "TransientShaperControls.h"
#include "TransientShaperEffect.h"

namespace lmms::gui
{

class TransientTraceWidget : public QWidget
{
public:
	explicit TransientTraceWidget(QWidget* parent = nullptr)
		: QWidget(parent)
	{
		setMinimumSize(320, 96);
		setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
		m_history.fill(0.0f);
	}

	void pushGainDb(float db)
	{
		m_history[m_head] = std::clamp(db, -18.0f, 18.0f);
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
		const double midY = static_cast<double>(h) * 0.5;

		// Reference lines (+12, 0, -12 dB)
		p.setPen(QColor(38, 46, 58));
		p.drawLine(0, static_cast<int>(midY), w, static_cast<int>(midY));
		p.setPen(QPen(QColor(30, 36, 46), 1.0, Qt::DashLine));
		p.drawLine(0, h / 4, w, h / 4);
		p.drawLine(0, 3 * h / 4, w, 3 * h / 4);

		// Scrolling bipolar gain bars (cyan = attack/sustain boost, amber = cut)
		const double stepX = static_cast<double>(w) / static_cast<double>(kHistorySize);
		for (size_t i = 0; i < kHistorySize; ++i)
		{
			const float db = m_history[(m_head + i) % kHistorySize];
			if (std::abs(db) < 0.05f) { continue; }
			const double x = static_cast<double>(i) * stepX;
			const double barH = (static_cast<double>(db) / 18.0) * (midY - 6.0);
			const QColor col = db >= 0.0f ? QColor(56, 189, 248, 210) : QColor(245, 158, 11, 210);
			if (barH >= 0.0)
			{
				p.fillRect(QRectF(x, midY - barH, std::max(1.5, stepX), barH), col);
			}
			else
			{
				p.fillRect(QRectF(x, midY, std::max(1.5, stepX), -barH), col);
			}
		}

		p.setPen(QColor(148, 163, 184));
		QFont sf = font();
		sf.setPixelSize(9);
		p.setFont(sf);
		p.drawText(6, 13, QStringLiteral("+18 dB"));
		p.drawText(6, h - 5, QStringLiteral("-18 dB"));
	}

private:
	static constexpr size_t kHistorySize = 128;
	std::array<float, kHistorySize> m_history{};
	size_t m_head = 0;
};

TransientShaperView::TransientShaperView(TransientShaperControls* controls)
	: EffectControlDialog(controls)
	, m_controls(controls)
{
	setFixedSize(360, 216);
	setStyleSheet(QStringLiteral(
		"QWidget { background: #161a21; color: #e2e8f0; }"
		"QLabel { color: #94a3b8; font-size: 10px; }"));

	auto* root = new QVBoxLayout(this);
	root->setContentsMargins(10, 8, 10, 8);
	root->setSpacing(8);

	auto* header = new QHBoxLayout();
	auto* title = new QLabel(tr("TRANSIENT SHAPER"), this);
	title->setStyleSheet(QStringLiteral("color: #f8fafc; font-weight: bold; font-size: 11px; letter-spacing: 1px;"));
	header->addWidget(title);
	header->addStretch(1);

	auto* clipCheck = new LedCheckBox(tr("Soft Clip"), this, QStringLiteral("Soft Clip"), LedCheckBox::LedColor::Green);
	clipCheck->setModel(&controls->softClipModel());
	header->addWidget(clipCheck);
	root->addLayout(header);

	m_traceWidget = new TransientTraceWidget(this);
	root->addWidget(m_traceWidget);

	auto* row = new QHBoxLayout();
	row->setSpacing(10);

	auto addKnob = [&](const QString& label, FloatModel* model, const QString& hint) {
		auto* box = new QVBoxLayout();
		box->setSpacing(2);
		box->setAlignment(Qt::AlignHCenter);
		auto* k = new Knob(KnobType::Bright26, this);
		k->setModel(model);
		k->setHintText(hint, QString());
		auto* lbl = new QLabel(label, this);
		lbl->setAlignment(Qt::AlignCenter);
		box->addWidget(k, 0, Qt::AlignHCenter);
		box->addWidget(lbl);
		row->addLayout(box);
	};

	addKnob(tr("ATTACK"), &controls->attackModel(), tr("Attack Punch (%): "));
	addKnob(tr("SUSTAIN"), &controls->sustainModel(), tr("Sustain Body (%): "));
	addKnob(tr("SPEED"), &controls->speedModel(), tr("Attack Speed (ms): "));
	addKnob(tr("RELEASE"), &controls->releaseModel(), tr("Sustain Release (ms): "));
	addKnob(tr("OUTPUT"), &controls->outputGainModel(), tr("Output Gain (dB): "));

	root->addLayout(row);

	m_meterTimer.setInterval(33);
	connect(&m_meterTimer, &QTimer::timeout, this, &TransientShaperView::onMeterTick);
	m_meterTimer.start();
}

void TransientShaperView::onMeterTick()
{
	if (m_traceWidget && m_controls && m_controls->effect())
	{
		m_traceWidget->pushGainDb(m_controls->effect()->dsp().lastGainDb());
	}
}

} // namespace lmms::gui
