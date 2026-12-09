/*
 * LimiterView.cpp - High-DPI UI for Unified True-Peak Limiter & LUFS Loudness Meter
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

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QVBoxLayout>

#include "LimiterControls.h"
#include "LimiterEffect.h"

namespace lmms::gui
{

LimiterCanvas::LimiterCanvas(LimiterControls* controls, QWidget* parent)
	: QWidget(parent)
	, m_controls(controls)
{
	setMinimumSize(580, 210);
	connect(m_controls, &LimiterControls::parametersChanged, this, QOverload<>::of(&QWidget::update));
	m_timer.setInterval(33);
	connect(&m_timer, &QTimer::timeout, this, [this]() {
		if (m_controls && m_controls->effect())
		{
			m_controls->effect()->dsp().historyTap().snapshot(m_history);
		}
		update();
	});
	m_timer.start();
}

void LimiterCanvas::paintEvent(QPaintEvent*)
{
	QPainter p(this);
	p.setRenderHint(QPainter::Antialiasing, true);

	const QRectF full = rect();
	p.fillRect(full, QColor(13, 17, 23));

	const StereoLimiterDsp::Params params = m_controls->currentParams();
	const LimiterEffect* fx = m_controls->effect();

	const double pad = 10.0;
	const double meterPanelW = 152.0;
	const QRectF graphRect(pad, pad, full.width() - meterPanelW - 3.0 * pad, full.height() - 2.0 * pad);
	const QRectF meterRect(graphRect.right() + pad, pad, meterPanelW, full.height() - 2.0 * pad);

	// 1. Scrolling Output & Gain Reduction Graph
	p.setPen(QPen(QColor(36, 46, 62), 1.0));
	p.setBrush(QColor(18, 24, 34));
	p.drawRoundedRect(graphRect, 6.0, 6.0);

	const double innerTop = graphRect.top() + 20.0;
	const double innerBot = graphRect.bottom() - 8.0;
	const double innerH = innerBot - innerTop;
	const double innerLeft = graphRect.left() + 6.0;
	const double innerW = graphRect.width() - 12.0;

	p.setFont(QFont(QStringLiteral("Sans"), 8));
	for (int db : {0, -6, -12, -18, -24})
	{
		const double norm = static_cast<double>(-db) / 30.0;
		const double y = innerTop + norm * innerH;
		p.setPen(QPen(QColor(38, 48, 64), 1.0, Qt::DotLine));
		p.drawLine(QPointF(innerLeft, y), QPointF(innerLeft + innerW, y));
	}

	const double colW = innerW / static_cast<double>(LimiterHistoryTap::kHistorySize);
	QPainterPath grPath;
	for (int i = 0; i < LimiterHistoryTap::kHistorySize; ++i)
	{
		const auto& bin = m_history[static_cast<size_t>(i)];
		const double x = innerLeft + i * colW;

		const float pkDb = (bin.outPeak > 1e-5f) ? (20.0f * std::log10(bin.outPeak)) : -48.0f;
		const double pkNorm = std::clamp((static_cast<double>(pkDb) + 36.0) / 36.0, 0.0, 1.0);
		if (pkNorm > 0.01)
		{
			const double h = pkNorm * innerH;
			p.fillRect(QRectF(x, innerBot - h, std::max(1.2, colW - 0.5), h), QColor(78, 205, 136, 150));
		}

		// Gain reduction magnitude (positive dB) hanging from top
		const double grNorm = std::clamp(static_cast<double>(bin.grDb) / 24.0, 0.0, 1.0);
		const double grY = innerTop + grNorm * innerH;
		if (i == 0) { grPath.moveTo(x, grY); }
		else { grPath.lineTo(x, grY); }
	}

	p.setPen(QPen(QColor(244, 91, 105), 2.0));
	p.setBrush(Qt::NoBrush);
	p.drawPath(grPath);

	// Ceiling dashed line
	const double ceilNorm = std::clamp((static_cast<double>(params.ceilingDb) + 36.0) / 36.0, 0.0, 1.0);
	const double ceilY = innerBot - ceilNorm * innerH;
	p.setPen(QPen(QColor(249, 200, 70, 220), 1.3, Qt::DashLine));
	p.drawLine(QPointF(innerLeft, ceilY), QPointF(innerLeft + innerW, ceilY));

	p.setPen(QColor(148, 163, 184));
	p.drawText(graphRect.adjusted(8, 4, -8, -4), Qt::AlignTop | Qt::AlignLeft,
		tr("Output / Gain Reduction  |  PDC: %1 smp").arg(fx ? fx->latencySamples() : 0));

	const float curGr = fx ? fx->dsp().gainReductionDb() : 0.0f;
	p.setPen(curGr > 0.2f ? QColor(244, 91, 105) : QColor(78, 205, 136));
	p.drawText(graphRect.adjusted(8, 4, -8, -4), Qt::AlignTop | Qt::AlignRight,
		tr("GR: -%1 dB").arg(curGr, 0, 'f', 1));

	// 2. ITU-R BS.1770 LUFS & True Peak Panel
	p.setPen(QPen(QColor(36, 46, 62), 1.0));
	p.setBrush(QColor(18, 24, 34));
	p.drawRoundedRect(meterRect, 6.0, 6.0);

	const float mLufs = fx ? fx->dsp().loudnessMeter().momentaryLufs() : -70.0f;
	const float sLufs = fx ? fx->dsp().loudnessMeter().shortTermLufs() : -70.0f;
	const float iLufs = fx ? fx->dsp().loudnessMeter().integratedLufs() : -70.0f;
	const float maxTp = fx ? fx->dsp().loudnessMeter().maxTruePeakDb() : -70.0f;

	auto fmtVal = [](float v, const QString& unit) {
		return (v <= -69.5f) ? QStringLiteral("-- ") + unit : QStringLiteral("%1 %2").arg(v, 0, 'f', 1).arg(unit);
	};

	auto drawRow = [&](double y, const QString& lbl, const QString& val, const QColor& col) {
		p.setPen(QColor(148, 163, 184));
		p.setFont(QFont(QStringLiteral("Sans"), 8));
		p.drawText(QRectF(meterRect.left() + 10, y, meterRect.width() - 20, 14), Qt::AlignLeft, lbl);

		p.setPen(col);
		p.setFont(QFont(QStringLiteral("Sans"), 11, QFont::Bold));
		p.drawText(QRectF(meterRect.left() + 10, y + 14, meterRect.width() - 20, 20), Qt::AlignLeft, val);
	};

	const double my = meterRect.top() + 10.0;
	drawRow(my,         tr("INTEGRATED"),    fmtVal(iLufs, QStringLiteral("LUFS")), QColor(78, 205, 136));
	drawRow(my + 42.0,  tr("SHORT-TERM"),    fmtVal(sLufs, QStringLiteral("LUFS")), QColor(56, 189, 248));
	drawRow(my + 84.0,  tr("MOMENTARY"),     fmtVal(mLufs, QStringLiteral("LUFS")), QColor(192, 132, 252));
	drawRow(my + 126.0, tr("MAX PEAK"),      fmtVal(maxTp, QStringLiteral("dBFS")),
		maxTp > -0.15f ? QColor(244, 91, 105) : QColor(249, 200, 70));
}

LimiterView::LimiterView(LimiterControls* controls)
	: EffectControlDialog(controls)
	, m_controls(controls)
{
	setWindowTitle(tr("True-Peak Limiter & LUFS Meter"));
	setStyleSheet(QStringLiteral(
		"QWidget { background: #10151E; color: #E2E8F0; font-size: 11px; }"
		"QComboBox, QDoubleSpinBox { background: #1A2230; color: #F8FAFC; border: 1px solid #334155; border-radius: 4px; padding: 2px 5px; }"
		"QPushButton { background: #1E293B; color: #E2E8F0; border: 1px solid #334155; border-radius: 4px; padding: 3px 9px; }"
		"QPushButton:hover { background: #293548; border-color: #4ECD88; }"));

	auto* root = new QVBoxLayout(this);
	root->setContentsMargins(10, 10, 10, 10);
	root->setSpacing(8);

	// Top bar
	auto* topRow = new QHBoxLayout();
	topRow->addWidget(new QLabel(tr("Mode:")));
	m_modeCombo = new QComboBox();
	m_modeCombo->addItems({tr("Brickwall (PDC)"), tr("Soft Clip"), tr("Warm Saturate")});
	topRow->addWidget(m_modeCombo);

	m_truePeakCheck = new QCheckBox(tr("4x True Peak"));
	m_autoRelCheck = new QCheckBox(tr("Auto Release"));
	topRow->addWidget(m_truePeakCheck);
	topRow->addWidget(m_autoRelCheck);
	topRow->addStretch(1);

	auto* resetMeterBtn = new QPushButton(tr("Reset LUFS"));
	connect(resetMeterBtn, &QPushButton::clicked, this, [this]() {
		if (m_controls->effect()) { m_controls->effect()->resetMeters(); }
	});
	topRow->addWidget(resetMeterBtn);
	root->addLayout(topRow);

	// Visual graph + LUFS meter
	m_canvas = new LimiterCanvas(m_controls, this);
	root->addWidget(m_canvas, 1);

	// Controls row
	auto* ctlRow = new QHBoxLayout();
	auto addSpin = [&](const QString& label, double mn, double mx, double step, int dec, const QString& suf) {
		ctlRow->addWidget(new QLabel(label));
		auto* s = new QDoubleSpinBox();
		s->setRange(mn, mx);
		s->setSingleStep(step);
		s->setDecimals(dec);
		if (!suf.isEmpty()) { s->setSuffix(suf); }
		s->setFixedWidth(86);
		ctlRow->addWidget(s);
		return s;
	};

	m_gainSpin = addSpin(tr("Gain:"), -12.0, 24.0, 0.5, 1, QStringLiteral(" dB"));
	m_ceilingSpin = addSpin(tr("Ceiling:"), -24.0, 0.0, 0.1, 1, QStringLiteral(" dB"));
	m_releaseSpin = addSpin(tr("Release:"), 5.0, 1000.0, 10.0, 0, QStringLiteral(" ms"));
	m_lookaheadSpin = addSpin(tr("Lookahead:"), 0.0, 10.0, 0.5, 1, QStringLiteral(" ms"));
	ctlRow->addStretch(1);
	root->addLayout(ctlRow);

	connect(m_modeCombo, &QComboBox::currentIndexChanged, this, [this](int idx) {
		if (!m_syncing && idx >= 0) { m_controls->modeModel().setValue(idx); }
	});
	connect(m_truePeakCheck, &QCheckBox::toggled, this, [this](bool v) {
		if (!m_syncing) { m_controls->truePeakModel().setValue(v); }
	});
	connect(m_autoRelCheck, &QCheckBox::toggled, this, [this](bool v) {
		if (!m_syncing) { m_controls->autoReleaseModel().setValue(v); }
	});
	connect(m_gainSpin, &QDoubleSpinBox::valueChanged, this, [this](double v) {
		if (!m_syncing) { m_controls->inputGainModel().setValue(static_cast<float>(v)); }
	});
	connect(m_ceilingSpin, &QDoubleSpinBox::valueChanged, this, [this](double v) {
		if (!m_syncing) { m_controls->ceilingModel().setValue(static_cast<float>(v)); }
	});
	connect(m_releaseSpin, &QDoubleSpinBox::valueChanged, this, [this](double v) {
		if (!m_syncing) { m_controls->releaseModel().setValue(static_cast<float>(v)); }
	});
	connect(m_lookaheadSpin, &QDoubleSpinBox::valueChanged, this, [this](double v) {
		if (!m_syncing) { m_controls->lookaheadModel().setValue(static_cast<float>(v)); }
	});

	connect(m_controls, &LimiterControls::parametersChanged, this, &LimiterView::syncFromModels);
	syncFromModels();
}

void LimiterView::syncFromModels()
{
	m_syncing = true;
	const int mode = std::clamp(m_controls->modeModel().value(), 0, 2);
	m_modeCombo->setCurrentIndex(mode);
	const bool isBrickwall = (mode == 0);
	m_truePeakCheck->setEnabled(isBrickwall);
	m_autoRelCheck->setEnabled(isBrickwall);
	m_lookaheadSpin->setEnabled(isBrickwall);

	m_truePeakCheck->setChecked(m_controls->truePeakModel().value());
	m_autoRelCheck->setChecked(m_controls->autoReleaseModel().value());
	m_gainSpin->setValue(m_controls->inputGainModel().value());
	m_ceilingSpin->setValue(m_controls->ceilingModel().value());
	m_releaseSpin->setValue(m_controls->releaseModel().value());
	m_lookaheadSpin->setValue(m_controls->lookaheadModel().value());
	m_syncing = false;
}

} // namespace lmms::gui
