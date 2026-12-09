/*
 * NoiseGateView.cpp - Custom Qt UI for OpenLoops Noise Gate & Expander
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

#include "NoiseGateView.h"

#include <algorithm>
#include <cmath>

#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QVBoxLayout>

#include "Knob.h"
#include "LedCheckBox.h"
#include "NoiseGateControls.h"
#include "NoiseGateEffect.h"

namespace lmms::gui
{

class NoiseGateCurveWidget : public QWidget
{
public:
	explicit NoiseGateCurveWidget(NoiseGateControls* controls, QWidget* parent = nullptr)
		: QWidget(parent)
		, m_controls(controls)
	{
		setMinimumSize(320, 108);
		setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
	}

	void setLiveMetrics(float grDb, GateState state)
	{
		m_grDb = grDb;
		m_state = state;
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
		const int grBarW = 20;
		const int plotW = std::max(40, w - grBarW - 14);
		const int pad = 8;

		// Grid
		p.setPen(QColor(34, 42, 54));
		for (int i = 1; i < 4; ++i)
		{
			const int gx = pad + (plotW - 2 * pad) * i / 4;
			const int gy = pad + (h - 2 * pad) * i / 4;
			p.drawLine(gx, pad, gx, h - pad);
			p.drawLine(pad, gy, plotW - pad, gy);
		}

		// Unity reference diagonal
		p.setPen(QPen(QColor(60, 72, 90), 1.0, Qt::DashLine));
		p.drawLine(pad, h - pad, plotW - pad, pad);

		const float threshDb = m_controls->thresholdModel().value();
		const float hystDb = m_controls->hysteresisModel().value();
		const float closeDb = threshDb - hystDb;
		const float floorDb = m_controls->floorModel().value();
		const float ratio = m_controls->ratioModel().value();
		const bool hardGate = ratio >= 18.0f;

		auto dbToX = [&](float db) {
			const float n = std::clamp((db + 80.0f) / 80.0f, 0.0f, 1.0f);
			return static_cast<double>(pad) + n * static_cast<double>(plotW - 2 * pad);
		};
		auto dbToY = [&](float db) {
			const float n = std::clamp((db + 80.0f) / 80.0f, 0.0f, 1.0f);
			return static_cast<double>(h - pad) - n * static_cast<double>(h - 2 * pad);
		};

		// Transfer curve
		QPainterPath path;
		bool first = true;
		for (int step = 0; step <= 80; ++step)
		{
			const float inDb = -80.0f + static_cast<float>(step);
			float outDb = inDb;
			if (inDb < closeDb)
			{
				if (hardGate)
				{
					outDb = std::max(-80.0f, inDb + floorDb);
				}
				else
				{
					const float atten = std::min(-floorDb, (closeDb - inDb) * (ratio - 1.0f));
					outDb = std::max(-80.0f, inDb - atten);
				}
			}
			const QPointF pt(dbToX(inDb), dbToY(outDb));
			if (first) { path.moveTo(pt); first = false; }
			else { path.lineTo(pt); }
		}

		p.setPen(QPen(QColor(56, 189, 248), 2.0));
		p.drawPath(path);

		// Open & close hysteresis lines
		const double tx = dbToX(threshDb);
		const double cx = dbToX(closeDb);
		p.setPen(QPen(QColor(46, 204, 113, 190), 1.0));
		p.drawLine(QPointF(tx, pad), QPointF(tx, h - pad));
		if (hystDb > 0.2f)
		{
			p.setPen(QPen(QColor(251, 191, 36, 160), 1.0, Qt::DashLine));
			p.drawLine(QPointF(cx, pad), QPointF(cx, h - pad));
		}

		// Live Gate State badge
		QColor badgeColor = QColor(239, 68, 68);
		QString badgeText = QStringLiteral("CLOSED");
		if (m_state == GateState::Open)
		{
			badgeColor = QColor(34, 197, 94);
			badgeText = QStringLiteral("OPEN");
		}
		else if (m_state == GateState::Hold)
		{
			badgeColor = QColor(245, 158, 11);
			badgeText = QStringLiteral("HOLD");
		}
		p.setBrush(badgeColor);
		p.setPen(Qt::NoPen);
		p.drawRoundedRect(pad + 4, pad + 3, 56, 17, 4, 4);
		p.setPen(QColor(15, 23, 42));
		QFont bf = font();
		bf.setPixelSize(10);
		bf.setBold(true);
		p.setFont(bf);
		p.drawText(QRect(pad + 4, pad + 3, 56, 17), Qt::AlignCenter, badgeText);

		// GR Meter Bar on right
		const int barX = plotW + 4;
		const int barH = h - 2 * pad;
		p.fillRect(barX, pad, grBarW, barH, QColor(28, 34, 44));
		const float grNorm = std::clamp(m_grDb / 60.0f, 0.0f, 1.0f);
		const int grPx = static_cast<int>(std::lround(grNorm * static_cast<float>(barH)));
		if (grPx > 0)
		{
			p.fillRect(barX + 2, pad, grBarW - 4, grPx, QColor(249, 115, 22));
		}
		p.setPen(QColor(148, 163, 184));
		QFont sf = font();
		sf.setPixelSize(9);
		p.setFont(sf);
		p.drawText(QRect(barX - 2, h - pad - 12, grBarW + 4, 12), Qt::AlignCenter, QStringLiteral("GR"));
	}

private:
	NoiseGateControls* m_controls;
	float m_grDb = 0.0f;
	GateState m_state = GateState::Closed;
};

NoiseGateView::NoiseGateView(NoiseGateControls* controls)
	: EffectControlDialog(controls)
	, m_controls(controls)
{
	setFixedSize(368, 250);
	setStyleSheet(QStringLiteral(
		"QWidget { background: #161a21; color: #e2e8f0; }"
		"QLabel { color: #94a3b8; font-size: 10px; }"));

	auto* root = new QVBoxLayout(this);
	root->setContentsMargins(10, 8, 10, 8);
	root->setSpacing(6);

	auto* header = new QHBoxLayout();
	auto* title = new QLabel(tr("NOISE GATE / EXPANDER"), this);
	title->setStyleSheet(QStringLiteral("color: #f8fafc; font-weight: bold; font-size: 11px; letter-spacing: 1px;"));
	header->addWidget(title);
	header->addStretch(1);

	auto* extScCheck = new LedCheckBox(tr("Aux 3/4 SC"), this, QStringLiteral("Aux 3/4 SC"), LedCheckBox::LedColor::Green);
	extScCheck->setModel(&controls->extSidechainModel());
	header->addWidget(extScCheck);
	root->addLayout(header);

	m_curveWidget = new NoiseGateCurveWidget(controls, this);
	root->addWidget(m_curveWidget);

	auto* grid = new QGridLayout();
	grid->setHorizontalSpacing(8);
	grid->setVerticalSpacing(2);

	auto addKnob = [&](int col, int row, const QString& label, FloatModel* model, const QString& hint) {
		auto* box = new QVBoxLayout();
		box->setSpacing(1);
		box->setAlignment(Qt::AlignHCenter);
		auto* k = new Knob(KnobType::Bright26, this);
		k->setModel(model);
		k->setHintText(hint, QString());
		auto* lbl = new QLabel(label, this);
		lbl->setAlignment(Qt::AlignCenter);
		box->addWidget(k, 0, Qt::AlignHCenter);
		box->addWidget(lbl);
		grid->addLayout(box, row, col);
	};

	addKnob(0, 0, tr("THRESH"), &controls->thresholdModel(), tr("Threshold (dBFS): "));
	addKnob(1, 0, tr("HYST"), &controls->hysteresisModel(), tr("Hysteresis (dB): "));
	addKnob(2, 0, tr("FLOOR"), &controls->floorModel(), tr("Floor Attenuation (dB): "));
	addKnob(3, 0, tr("RATIO"), &controls->ratioModel(), tr("Expander Ratio: "));

	addKnob(0, 1, tr("ATTACK"), &controls->attackModel(), tr("Attack (ms): "));
	addKnob(1, 1, tr("HOLD"), &controls->holdModel(), tr("Hold (ms): "));
	addKnob(2, 1, tr("RELEASE"), &controls->releaseModel(), tr("Release (ms): "));
	addKnob(3, 1, tr("SC HPF"), &controls->scHpfModel(), tr("Sidechain HPF (Hz): "));

	root->addLayout(grid);

	m_meterTimer.setInterval(33);
	connect(&m_meterTimer, &QTimer::timeout, this, &NoiseGateView::onMeterTick);
	m_meterTimer.start();
}

void NoiseGateView::onMeterTick()
{
	if (m_curveWidget && m_controls && m_controls->effect())
	{
		const auto& d = m_controls->effect()->dsp();
		m_curveWidget->setLiveMetrics(d.gainReductionDb(), d.gateState());
	}
}

} // namespace lmms::gui
