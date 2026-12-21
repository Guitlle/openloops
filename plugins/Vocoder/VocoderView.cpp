/*
 * VocoderView.cpp - Modern Qt 6 Studio UI for 32-Band Vocoder plugin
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

#include "VocoderView.h"

#include <algorithm>
#include <cmath>

#include <QComboBox>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLinearGradient>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QSignalBlocker>
#include <QToolTip>
#include <QVBoxLayout>

#include "Knob.h"
#include "VocoderDsp.h"
#include "VocoderEffect.h"

namespace lmms::gui
{

namespace
{

constexpr double kSpecPadL = 28.0;
constexpr double kSpecPadR = 10.0;
constexpr double kSpecPadT = 12.0;
constexpr double kSpecPadB = 18.0;

QString hzToLabel(float hz)
{
	if (hz >= 1000.0f)
	{
		return QStringLiteral("%1k").arg(hz / 1000.0f, 0, 'f', 1);
	}
	return QStringLiteral("%1 Hz").arg(hz, 0, 'f', 0);
}

QString midiNoteName(float hz)
{
	if (hz < 30.0f) { return QString(); }
	static constexpr const char* kNames[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
	const int midi = std::clamp(static_cast<int>(std::lround(69.0f + 12.0f * std::log2(hz / 440.0f))), 0, 127);
	const int oct = (midi / 12) - 1;
	return QStringLiteral("%1%2").arg(QLatin1String(kNames[midi % 12])).arg(oct);
}

} // namespace

// ============================================================================
// VocoderSpectrumWidget
// ============================================================================

VocoderSpectrumWidget::VocoderSpectrumWidget(VocoderControls* controls, QWidget* parent)
	: QWidget(parent)
	, m_controls(controls)
{
	setFixedHeight(162);
	setMinimumWidth(720);
	setMouseTracking(true);
	if (m_controls)
	{
		connect(m_controls, &VocoderControls::parametersChanged, this, QOverload<>::of(&QWidget::update));
	}
}

int VocoderSpectrumWidget::bandAtX(double x, int bands) const
{
	const QRectF area = rect().adjusted(kSpecPadL, kSpecPadT, -kSpecPadR, -kSpecPadB);
	if (area.width() <= 1.0 || bands <= 0) { return 0; }
	const double norm = std::clamp((x - area.left()) / area.width(), 0.0, 0.9999);
	return std::clamp(static_cast<int>(norm * bands), 0, bands - 1);
}

void VocoderSpectrumWidget::paintEqAt(const QPointF& pos, bool resetToZero)
{
	if (!m_controls) { return; }
	const QRectF area = rect().adjusted(kSpecPadL, kSpecPadT, -kSpecPadR, -kSpecPadB);
	if (area.width() <= 1.0 || area.height() <= 1.0) { return; }

	const int bands = m_controls->bandCount();
	const int bandIdx = bandAtX(pos.x(), bands);
	const double ny = std::clamp(1.0 - (pos.y() - area.top()) / area.height(), 0.0, 1.0);
	const float db = resetToZero ? 0.0f : static_cast<float>(-24.0 + ny * 36.0);

	// Smooth interpolation across fast mouse drags; distribute across 32-band array
	auto writeBand = [&](int uiBand, float gainDb) {
		const float clamped = std::clamp(gainDb, -24.0f, 12.0f);
		// Map logical UI band [0..bands-1] onto underlying 32-slot EQ storage seamlessly
		const int s0 = (uiBand * VocoderDsp::kMaxBands) / bands;
		const int s1 = std::max(s0 + 1, ((uiBand + 1) * VocoderDsp::kMaxBands) / bands);
		for (int k = s0; k < std::min(s1, VocoderDsp::kMaxBands); ++k)
		{
			m_controls->bandEqModel(k).setValue(clamped);
		}
	};

	if (m_lastBand >= 0 && std::abs(bandIdx - m_lastBand) > 1)
	{
		const int step = (bandIdx > m_lastBand) ? 1 : -1;
		const int dist = std::abs(bandIdx - m_lastBand);
		for (int b = m_lastBand + step; b != bandIdx; b += step)
		{
			const float t = static_cast<float>(std::abs(b - m_lastBand)) / static_cast<float>(dist);
			writeBand(b, m_lastDb + (db - m_lastDb) * t);
		}
	}
	writeBand(bandIdx, db);
	m_lastBand = bandIdx;
	m_lastDb = db;
	update();
}

void VocoderSpectrumWidget::mousePressEvent(QMouseEvent* event)
{
	if (event->button() == Qt::LeftButton)
	{
		m_draggingLeft = true;
		m_lastBand = -1;
		paintEqAt(event->position(), false);
		event->accept();
		return;
	}
	if (event->button() == Qt::RightButton)
	{
		m_draggingRight = true;
		m_lastBand = -1;
		paintEqAt(event->position(), true);
		event->accept();
		return;
	}
	QWidget::mousePressEvent(event);
}

void VocoderSpectrumWidget::mouseMoveEvent(QMouseEvent* event)
{
	const int prevHover = m_hoverBand;
	if (m_controls)
	{
		const int bands = m_controls->bandCount();
		m_hoverBand = bandAtX(event->position().x(), bands);
		if (m_hoverBand != prevHover || m_draggingLeft || m_draggingRight)
		{
			if (auto* fx = m_controls->effect())
			{
				const float fc = fx->dsp().bandCenterHz(m_hoverBand);
				const float eq = m_controls->activeBandEqDb(m_hoverBand);
				QToolTip::showText(event->globalPosition().toPoint(),
					tr("Band %1 (%2): %3%4 dB")
						.arg(m_hoverBand + 1)
						.arg(hzToLabel(fc))
						.arg(eq > 0.05f ? QStringLiteral("+") : QString())
						.arg(eq, 0, 'f', 1),
					this);
			}
		}
	}
	if (m_draggingLeft)
	{
		paintEqAt(event->position(), false);
		event->accept();
		return;
	}
	if (m_draggingRight)
	{
		paintEqAt(event->position(), true);
		event->accept();
		return;
	}
	if (m_hoverBand != prevHover)
	{
		update();
	}
}

void VocoderSpectrumWidget::mouseReleaseEvent(QMouseEvent* event)
{
	if (event->button() == Qt::LeftButton) { m_draggingLeft = false; m_lastBand = -1; }
	if (event->button() == Qt::RightButton) { m_draggingRight = false; m_lastBand = -1; }
	QWidget::mouseReleaseEvent(event);
}

void VocoderSpectrumWidget::leaveEvent(QEvent* event)
{
	if (m_hoverBand != -1)
	{
		m_hoverBand = -1;
		update();
	}
	QWidget::leaveEvent(event);
}

void VocoderSpectrumWidget::paintEvent(QPaintEvent*)
{
	QPainter p(this);
	p.setRenderHint(QPainter::Antialiasing, true);

	// Outer dark card frame
	p.setPen(QPen(QColor(42, 53, 72), 1.0));
	p.setBrush(QColor(14, 18, 26));
	p.drawRoundedRect(rect().adjusted(0, 0, -1, -1), 6, 6);

	if (!m_controls) { return; }

	const QRectF area = rect().adjusted(kSpecPadL, kSpecPadT, -kSpecPadR, -kSpecPadB);
	const int bands = m_controls->bandCount();
	const bool frozen = m_controls->freezeModel().value();
	const VocoderDsp* dsp = m_controls->effect() ? &m_controls->effect()->dsp() : nullptr;

	// Horizontal dB grid lines (+12, 0, -12, -24 dB)
	auto dbToY = [&](float db) -> double {
		const double norm = std::clamp((db + 24.0) / 36.0, 0.0, 1.0);
		return area.bottom() - norm * area.height();
	};

	QFont gridFont = p.font();
	gridFont.setPointSize(7);
	p.setFont(gridFont);

	const float eqTicks[4] = {12.0f, 0.0f, -12.0f, -24.0f};
	for (float db : eqTicks)
	{
		const double y = dbToY(db);
		const bool isZero = std::abs(db) < 0.1f;
		p.setPen(QPen(isZero ? QColor(71, 85, 105, 180) : QColor(30, 41, 59, 140),
			isZero ? 1.0 : 0.75,
			isZero ? Qt::DashLine : Qt::SolidLine));
		p.drawLine(QPointF(area.left(), y), QPointF(area.right(), y));
		p.setPen(QColor(100, 116, 139));
		p.drawText(QRectF(2.0, y - 6.0, kSpecPadL - 5.0, 12.0), Qt::AlignRight | Qt::AlignVCenter,
			db > 0 ? QStringLiteral("+12") : (db == 0.0f ? QStringLiteral("0dB") : QString::number(static_cast<int>(db))));
	}

	// Band columns: Modulator Ghost (Amber) + Vocoded Output (Cyan/Ice)
	const double colW = area.width() / static_cast<double>(std::max(1, bands));
	const double gap = (bands >= 24) ? 1.5 : 2.5;
	const double barW = std::max(3.0, colW - gap);

	QPainterPath eqPath;
	for (int b = 0; b < bands; ++b)
	{
		const double x0 = area.left() + b * colW + gap * 0.5;
		const double cx = x0 + barW * 0.5;

		const float modLvl = dsp ? dsp->modBandLevel(b) : 0.0f;
		const float outLvl = dsp ? dsp->outBandLevel(b) : 0.0f;

		// Modulator envelope background ghost bar (amber)
		if (modLvl > 0.004f)
		{
			const double modH = std::max(2.0, static_cast<double>(modLvl) * area.height() * 0.92);
			p.fillRect(QRectF(x0, area.bottom() - modH, barW, modH), QColor(245, 158, 11, 70));
		}

		// Vocoded output meter bar (cyan/emerald or icy blue when frozen)
		const double outH = std::max(outLvl > 0.004f ? 2.5 : 2.0, static_cast<double>(outLvl) * area.height() * 0.95);
		QLinearGradient grad(x0, area.bottom() - outH, x0, area.bottom());
		if (frozen)
		{
			grad.setColorAt(0.0, QColor(186, 230, 253, 240));
			grad.setColorAt(1.0, QColor(56, 189, 248, 130));
		}
		else if (b == m_hoverBand)
		{
			grad.setColorAt(0.0, QColor(125, 211, 252, 245));
			grad.setColorAt(1.0, QColor(14, 165, 233, 160));
		}
		else
		{
			grad.setColorAt(0.0, QColor(56, 189, 248, 230));
			grad.setColorAt(1.0, QColor(16, 185, 129, 135));
		}
		p.setPen(Qt::NoPen);
		p.setBrush(grad);
		p.drawRoundedRect(QRectF(x0, area.bottom() - outH, barW, outH), 1.5, 1.5);

		// Subtle base cap for band slot visibility when idle
		p.fillRect(QRectF(x0, area.bottom() - 2.0, barW, 2.0),
			b == m_hoverBand ? QColor(56, 189, 248, 180) : QColor(45, 58, 80, 150));

		const float eqDb = m_controls->activeBandEqDb(b);
		const double eqY = dbToY(eqDb);
		if (b == 0) { eqPath.moveTo(cx, eqY); }
		else { eqPath.lineTo(cx, eqY); }
	}

	// Draw Paintable Band EQ curve + node dots
	p.setBrush(Qt::NoBrush);
	p.setPen(QPen(QColor(248, 250, 252, 215), 1.8));
	p.drawPath(eqPath);

	for (int b = 0; b < bands; ++b)
	{
		const double x0 = area.left() + b * colW + gap * 0.5;
		const double cx = x0 + barW * 0.5;
		const float eqDb = m_controls->activeBandEqDb(b);
		const double eqY = dbToY(eqDb);
		const bool nonZero = std::abs(eqDb) > 0.25f;
		p.setPen(QPen(QColor(15, 23, 42), 1.0));
		p.setBrush(nonZero ? QColor(250, 204, 21) : QColor(56, 189, 248, 200));
		const double r = (b == m_hoverBand) ? 4.0 : (nonZero ? 3.2 : 2.3);
		p.drawEllipse(QPointF(cx, eqY), r, r);
	}

	// Frequency axis labels along bottom edge
	static constexpr const char* kFreqLabels[5] = {"80 Hz", "300 Hz", "1 kHz", "3.5 kHz", "10 kHz"};
	p.setPen(QColor(100, 116, 139));
	for (int i = 0; i < 5; ++i)
	{
		const double fx = area.left() + (static_cast<double>(i) / 4.0) * area.width();
		const int align = (i == 0) ? Qt::AlignLeft : ((i == 4) ? Qt::AlignRight : Qt::AlignHCenter);
		const double lx = (i == 0) ? fx : ((i == 4) ? fx - 44.0 : fx - 22.0);
		p.drawText(QRectF(lx, area.bottom() + 2.0, 44.0, 13.0), align | Qt::AlignVCenter, QLatin1String(kFreqLabels[i]));
	}

	// Legend / Frozen badge overlay
	if (frozen)
	{
		const QRectF pill(area.right() - 122.0, area.top() + 2.0, 116.0, 18.0);
		p.setPen(QPen(QColor(125, 211, 252, 220), 1.0));
		p.setBrush(QColor(12, 74, 110, 210));
		p.drawRoundedRect(pill, 4, 4);
		p.setPen(QColor(224, 242, 254));
		p.drawText(pill, Qt::AlignCenter, QStringLiteral("❄ FROZEN SPECTRUM"));
	}
	else
	{
		const auto mode = static_cast<VocoderRoutingMode>(std::clamp(m_controls->routingModeModel().value(), 0, 3));
		QString hint;
		switch (mode)
		{
			case VocoderRoutingMode::LiveMicToTrack:
				hint = tr("Mod: Live Mic (Mixer IN) → Car: This Synth Track · Hold notes & speak (Mute IN Direct MON)");
				break;
			case VocoderRoutingMode::SidechainToTrack:
				hint = tr("Mod: Aux 3/4 Sidechain → Car: This Track · Route voice track to Aux 3/4");
				break;
			case VocoderRoutingMode::TrackToSidechain:
				hint = tr("Mod: This Track (Voice) → Car: Aux 3/4 Sidechain · Route synth to Aux 3/4");
				break;
			case VocoderRoutingMode::InternalCarrier:
				hint = tr("Mod: This Track (Voice/Audio) → Car: Built-in Synth · Drag curve to paint EQ");
				break;
		}
		p.setPen(QColor(148, 163, 184, 195));
		p.drawText(QRectF(area.left() + 4.0, area.top() + 1.0, std::max(320.0, area.width() - 8.0), 14.0),
			Qt::AlignLeft | Qt::AlignVCenter, hint);
	}
}

// ============================================================================
// VocoderView
// ============================================================================

VocoderView::VocoderView(VocoderControls* controls)
	: EffectControlDialog(controls)
	, m_controls(controls)
{
	setObjectName(QStringLiteral("VocoderRoot"));
	setAttribute(Qt::WA_StyledBackground, true);
	setFixedSize(760, 372);
	setStyleSheet(QStringLiteral(
		"#VocoderRoot { background: #141820; color: #e2e8f0; }"
		"#VocoderRoot QLabel { background: transparent; color: #e2e8f0; border: none; }"
		"#VocoderRoot QFrame#VocoderCard { background: #18202c; border: 1px solid #263245; border-radius: 6px; }"
		"#VocoderRoot QWidget#VocoderCarrierBox { background: transparent; border: none; }"
		"#VocoderRoot QComboBox { background: #1e2736; color: #e2e8f0; border: 1px solid #334155; border-radius: 4px; "
		"padding: 2px 6px; font-size: 10px; min-height: 20px; }"
		"#VocoderRoot QComboBox:disabled { background: #161c26; color: #64748b; border-color: #253042; }"
		"#VocoderRoot QComboBox::drop-down { border: none; width: 14px; }"
		"#VocoderRoot QComboBox QAbstractItemView { background: #1b2230; color: #e2e8f0; selection-background-color: #0284c7; }"
		"#VocoderRoot QPushButton { background: #1e2736; color: #cbd5e1; border: 1px solid #334155; border-radius: 4px; "
		"padding: 2px 8px; font-size: 10px; font-weight: bold; }"
		"#VocoderRoot QPushButton:hover { background: #293548; color: #f8fafc; }"));

	auto* root = new QVBoxLayout(this);
	root->setContentsMargins(10, 8, 10, 8);
	root->setSpacing(6);

	// ---- Header Row ----
	auto* headerRow = new QHBoxLayout();
	headerRow->setSpacing(6);

	auto* title = new QLabel(QStringLiteral("VOCODER"), this);
	title->setStyleSheet(QStringLiteral("font-weight: bold; font-size: 13px; color: #38bdf8; letter-spacing: 0.8px;"));
	headerRow->addWidget(title);

	m_statusPill = new QLabel(QStringLiteral("LIVE MIC"), this);
	m_statusPill->setStyleSheet(QStringLiteral(
		"background: #0f172a; color: #94a3b8; border: 1px solid #334155; border-radius: 9px; "
		"padding: 1px 8px; font-size: 10px; font-family: monospace;"));
	headerRow->addWidget(m_statusPill);

	headerRow->addStretch(1);

	m_presetCombo = new QComboBox(this);
	m_presetCombo->setMinimumWidth(134);
	m_presetCombo->setPlaceholderText(tr("Presets ▾"));
	m_presetCombo->addItems({
		tr("Classic Robot (16B)"),
		tr("Daft Punk SuperSaw"),
		tr("Lush Stereo Choir"),
		tr("Deep Monster Formant"),
		tr("Crisp Whisper"),
		tr("8-Bit Retro Talkbox"),
		tr("Auto-Harmony Vocals"),
		tr("Djesse Jazz Maj9 Choir")
	});
	m_presetCombo->setCurrentIndex(-1);
	connect(m_presetCombo, qOverload<int>(&QComboBox::activated), this, [this](int idx) {
		if (m_controls && idx >= 0)
		{
			m_controls->applyPreset(idx);
			syncFromModels();
		}
	});
	headerRow->addWidget(m_presetCombo);

	m_routingCombo = new QComboBox(this);
	m_routingCombo->setMinimumWidth(132);
	m_routingCombo->addItems({
		tr("Live Mic → Track"),
		tr("Aux 3/4 → Track"),
		tr("Track → Aux 3/4"),
		tr("Internal Carrier")
	});
	m_routingCombo->setToolTip(tr("Modulator & Carrier Signal Routing"));
	connect(m_routingCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
		if (m_controls)
		{
			m_controls->routingModeModel().setValue(idx);
			syncFromModels();
		}
	});
	headerRow->addWidget(m_routingCombo);

	m_bandsCombo = new QComboBox(this);
	m_bandsCombo->setMinimumWidth(78);
	m_bandsCombo->addItems({tr("8 Bands"), tr("16 Bands"), tr("24 Bands"), tr("32 Bands")});
	connect(m_bandsCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
		if (m_controls) { m_controls->bandCountIdxModel().setValue(idx); }
	});
	headerRow->addWidget(m_bandsCombo);

	m_freezeBtn = new QPushButton(tr("❄ FREEZE"), this);
	m_freezeBtn->setCheckable(true);
	m_freezeBtn->setFixedHeight(22);
	m_freezeBtn->setStyleSheet(QStringLiteral(
		"QPushButton { background: #1e2736; color: #94a3b8; border: 1px solid #334155; border-radius: 4px; padding: 0 9px; font-weight: bold; }"
		"QPushButton:hover { background: #293548; color: #e2e8f0; }"
		"QPushButton:checked { background: #0c4a6e; color: #e0f2fe; border: 1px solid #38bdf8; }"));
	connect(m_freezeBtn, &QPushButton::toggled, this, [this](bool on) {
		if (m_controls) { m_controls->freezeModel().setValue(on); }
	});
	headerRow->addWidget(m_freezeBtn);
	root->addLayout(headerRow);

	// ---- Interactive 32-Band Dual-Spectrum + Paintable EQ ----
	m_spectrum = new VocoderSpectrumWidget(controls, this);
	root->addWidget(m_spectrum);

	// ---- EQ Utility & Sibilance Bar ----
	auto* eqRowWidget = new QWidget(this);
	eqRowWidget->setFixedHeight(24);
	eqRowWidget->setObjectName(QStringLiteral("VocoderCarrierBox"));
	auto* eqBar = new QHBoxLayout(eqRowWidget);
	eqBar->setContentsMargins(0, 0, 0, 0);
	eqBar->setSpacing(5);
	auto* eqLbl = new QLabel(tr("EQ CURVES:"), eqRowWidget);
	eqLbl->setStyleSheet(QStringLiteral("color: #64748b; font-size: 9px; font-weight: bold;"));
	eqBar->addWidget(eqLbl);

	auto makeEqBtn = [&](const QString& text, auto fn) {
		auto* b = new QPushButton(text, eqRowWidget);
		b->setFixedHeight(20);
		connect(b, &QPushButton::clicked, this, [this, fn]() {
			if (m_controls) { ((*m_controls).*fn)(); }
		});
		eqBar->addWidget(b);
	};
	makeEqBtn(tr("Flat"), &VocoderControls::setBandEqFlat);
	makeEqBtn(tr("Vocal Clarity"), &VocoderControls::setBandEqVocalClarity);
	makeEqBtn(tr("Bright Tilt"), &VocoderControls::setBandEqBrightTilt);
	makeEqBtn(tr("Smile"), &VocoderControls::setBandEqSmile);

	eqBar->addStretch(1);
	m_sibMeterLabel = new QLabel(QStringLiteral("SIB: 0%"), eqRowWidget);
	m_sibMeterLabel->setStyleSheet(QStringLiteral("color: #f59e0b; font-family: monospace; font-size: 10px; font-weight: bold;"));
	eqBar->addWidget(m_sibMeterLabel);
	root->addWidget(eqRowWidget);

	// ---- Bottom Two-Card Controls Deck ----
	auto* deckRow = new QHBoxLayout();
	deckRow->setSpacing(8);

	// Left Card: Vocoder Engine (7 knobs)
	auto* engineCard = new QFrame(this);
	engineCard->setObjectName(QStringLiteral("VocoderCard"));
	auto* engineLayout = new QVBoxLayout(engineCard);
	engineLayout->setContentsMargins(8, 6, 8, 6);
	engineLayout->setSpacing(6);

	auto* engineHdr = new QLabel(tr("VOCODER ENGINE"), engineCard);
	engineHdr->setStyleSheet(QStringLiteral("color: #38bdf8; font-size: 10px; font-weight: bold; letter-spacing: 0.6px;"));
	engineLayout->addWidget(engineHdr);

	auto* engineKnobs = new QHBoxLayout();
	engineKnobs->setSpacing(6);
	auto addKnob = [](QWidget* parent, QHBoxLayout* row, FloatModel& model, const QString& label, const QString& unit) {
		auto* k = new Knob(KnobType::Bright26, label, parent);
		k->setModel(&model);
		k->setHintText(label + QStringLiteral(":"), unit);
		row->addWidget(k);
		return k;
	};
	addKnob(engineCard, engineKnobs, controls->formantModel(), tr("FORMANT"), QStringLiteral(" st"));
	addKnob(engineCard, engineKnobs, controls->bandwidthModel(), tr("BW / Q"), QStringLiteral("x"));
	addKnob(engineCard, engineKnobs, controls->attackModel(), tr("ATTACK"), QStringLiteral(" ms"));
	addKnob(engineCard, engineKnobs, controls->releaseModel(), tr("RELEASE"), QStringLiteral(" ms"));
	addKnob(engineCard, engineKnobs, controls->sibilanceModel(), tr("SIB"), QStringLiteral("%"));
	addKnob(engineCard, engineKnobs, controls->spreadModel(), tr("SPREAD"), QStringLiteral("%"));
	addKnob(engineCard, engineKnobs, controls->driveModel(), tr("DRIVE"), QStringLiteral(" dB"));
	engineLayout->addLayout(engineKnobs);
	engineLayout->addStretch(1);
	deckRow->addWidget(engineCard, 4);

	// Right Card: Built-in Carrier + Output Gain
	auto* carrierCard = new QFrame(this);
	carrierCard->setObjectName(QStringLiteral("VocoderCard"));
	auto* carrierLayout = new QVBoxLayout(carrierCard);
	carrierLayout->setContentsMargins(8, 6, 8, 6);
	carrierLayout->setSpacing(6);

	auto* carrierHdr = new QLabel(tr("INTERNAL CARRIER & OUTPUT"), carrierCard);
	carrierHdr->setStyleSheet(QStringLiteral("color: #f59e0b; font-size: 10px; font-weight: bold; letter-spacing: 0.6px;"));
	carrierLayout->addWidget(carrierHdr);

	auto* carrierBody = new QHBoxLayout();
	carrierBody->setSpacing(6);

	m_carrierControlsBox = new QWidget(carrierCard);
	m_carrierControlsBox->setObjectName(QStringLiteral("VocoderCarrierBox"));
	auto* cGrid = new QGridLayout(m_carrierControlsBox);
	cGrid->setContentsMargins(0, 0, 0, 0);
	cGrid->setHorizontalSpacing(4);
	cGrid->setVerticalSpacing(4);

	m_waveCombo = new QComboBox(m_carrierControlsBox);
	m_waveCombo->addItems({tr("SuperSaw"), tr("Pulse"), tr("ChordPad"), tr("Whisper")});
	connect(m_waveCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
		if (m_controls) { m_controls->carrierWaveModel().setValue(idx); }
	});

	m_pitchModeCombo = new QComboBox(m_carrierControlsBox);
	m_pitchModeCombo->addItems({tr("Auto-Track"), tr("Fixed Chord")});
	connect(m_pitchModeCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
		if (m_controls) { m_controls->pitchModeModel().setValue(idx); }
	});

	m_keyCombo = new QComboBox(m_carrierControlsBox);
	m_keyCombo->addItems({"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"});
	connect(m_keyCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
		if (m_controls) { m_controls->rootKeyModel().setValue(idx); }
	});

	m_chordCombo = new QComboBox(m_carrierControlsBox);
	m_chordCombo->addItems({tr("Unison"), tr("Oct+5th"), tr("Major"), tr("Minor"), tr("Maj7"), tr("Min7"), tr("Sus4"), tr("Maj9"), tr("Min9")});
	connect(m_chordCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
		if (m_controls) { m_controls->chordTypeModel().setValue(idx); }
	});

	m_scaleCombo = new QComboBox(m_carrierControlsBox);
	m_scaleCombo->addItems({tr("Chrom"), tr("Major"), tr("Minor"), tr("Penta"), tr("Dorian")});
	connect(m_scaleCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
		if (m_controls) { m_controls->scaleTypeModel().setValue(idx); }
	});

	cGrid->addWidget(m_waveCombo, 0, 0);
	cGrid->addWidget(m_pitchModeCombo, 0, 1);
	cGrid->addWidget(m_keyCombo, 1, 0);
	cGrid->addWidget(m_chordCombo, 1, 1);
	cGrid->addWidget(m_scaleCombo, 2, 0, 1, 2);
	carrierBody->addWidget(m_carrierControlsBox, 1);

	auto* rightKnobs = new QHBoxLayout();
	rightKnobs->setSpacing(6);
	m_detuneKnob = addKnob(carrierCard, rightKnobs, controls->carrierDetuneModel(), tr("DETUNE"), QStringLiteral("%"));
	addKnob(carrierCard, rightKnobs, controls->outputGainModel(), tr("OUTPUT"), QStringLiteral(" dB"));
	carrierBody->addLayout(rightKnobs);

	carrierLayout->addLayout(carrierBody);
	deckRow->addWidget(carrierCard, 3);
	root->addLayout(deckRow);

	if (m_controls)
	{
		connect(m_controls, &VocoderControls::parametersChanged, this, &VocoderView::syncFromModels);
	}
	syncFromModels();

	m_timer.setInterval(33);
	connect(&m_timer, &QTimer::timeout, this, &VocoderView::updateTelemetry);
	if (isVisible())
	{
		m_timer.start();
	}
}

VocoderView::~VocoderView()
{
	m_timer.stop();
}

void VocoderView::showEvent(QShowEvent* ev)
{
	EffectControlDialog::showEvent(ev);
	if (!m_timer.isActive())
	{
		m_timer.start();
	}
	updateTelemetry();
}

void VocoderView::hideEvent(QHideEvent* ev)
{
	m_timer.stop();
	EffectControlDialog::hideEvent(ev);
}

void VocoderView::syncFromModels()
{
	if (!m_controls) { return; }

	{
		QSignalBlocker b1(m_routingCombo);
		m_routingCombo->setCurrentIndex(std::clamp(m_controls->routingModeModel().value(), 0, 3));
	}
	{
		QSignalBlocker b2(m_bandsCombo);
		m_bandsCombo->setCurrentIndex(std::clamp(m_controls->bandCountIdxModel().value(), 0, 3));
	}
	{
		QSignalBlocker b3(m_freezeBtn);
		m_freezeBtn->setChecked(m_controls->freezeModel().value());
	}
	{
		QSignalBlocker b4(m_waveCombo);
		m_waveCombo->setCurrentIndex(std::clamp(m_controls->carrierWaveModel().value(), 0, 3));
	}
	{
		QSignalBlocker b5(m_pitchModeCombo);
		m_pitchModeCombo->setCurrentIndex(std::clamp(m_controls->pitchModeModel().value(), 0, 1));
	}
	{
		QSignalBlocker b6(m_keyCombo);
		m_keyCombo->setCurrentIndex(std::clamp(m_controls->rootKeyModel().value(), 0, 11));
	}
	{
		QSignalBlocker b7(m_chordCombo);
		m_chordCombo->setCurrentIndex(std::clamp(m_controls->chordTypeModel().value(), 0, 8));
	}
	{
		QSignalBlocker b8(m_scaleCombo);
		m_scaleCombo->setCurrentIndex(std::clamp(m_controls->scaleTypeModel().value(), 0, 4));
	}

	const bool internalMode = (m_controls->routingModeModel().value() == static_cast<int>(VocoderRoutingMode::InternalCarrier));
	if (m_carrierControlsBox) { m_carrierControlsBox->setEnabled(internalMode); }
	if (m_detuneKnob) { m_detuneKnob->setEnabled(internalMode); }

	if (m_spectrum) { m_spectrum->update(); }
}

void VocoderView::updateTelemetry()
{
	if (!m_controls || !isVisible()) { return; }

	auto* fx = m_controls->effect();
	if (!fx) { return; }
	const VocoderDsp& dsp = fx->dsp();

	const int bands = dsp.activeBands();
	bool hasMeterActivity = m_controls->freezeModel().value();
	if (!hasMeterActivity)
	{
		for (int b = 0; b < bands; ++b)
		{
			if (dsp.modBandLevel(b) > 0.004f || dsp.outBandLevel(b) > 0.004f)
			{
				hasMeterActivity = true;
				break;
			}
		}
	}
	if (m_spectrum && (hasMeterActivity || !m_spectrumIdle))
	{
		m_spectrum->update();
		m_spectrumIdle = !hasMeterActivity;
	}

	const float modPeak = dsp.modInputPeak();
	const float pitchHz = dsp.detectedPitchHz();
	const int sibPct = static_cast<int>(std::lround(dsp.sibilanceActivity() * 100.0f));
	if (m_sibMeterLabel && sibPct != m_lastSibPct)
	{
		m_lastSibPct = sibPct;
		m_sibMeterLabel->setText(QStringLiteral("SIB: %1%").arg(sibPct));
	}

	const auto mode = static_cast<VocoderRoutingMode>(std::clamp(m_controls->routingModeModel().value(), 0, 3));
	if (m_statusPill)
	{
		QString text;
		int styleId = 0;
		if (m_controls->freezeModel().value())
		{
			text = QStringLiteral("❄ FROZEN");
			styleId = 3;
		}
		else if (mode == VocoderRoutingMode::InternalCarrier && pitchHz > 40.0f)
		{
			text = QStringLiteral("PITCH: %1 %2 Hz").arg(midiNoteName(pitchHz)).arg(pitchHz, 0, 'f', 0);
			styleId = 2;
		}
		else
		{
			const char* modeTag = (mode == VocoderRoutingMode::LiveMicToTrack) ? "LIVE MIC"
				: (mode == VocoderRoutingMode::SidechainToTrack) ? "AUX 3/4 IN"
				: (mode == VocoderRoutingMode::TrackToSidechain) ? "AUX 3/4 CAR"
				: "INTERNAL";
			text = QStringLiteral("%1 · %2%").arg(QLatin1String(modeTag)).arg(static_cast<int>(std::lround(modPeak * 100.0f)));
			styleId = (modPeak > 0.02f) ? 1 : 0;
		}

		if (styleId != m_lastPillStyle)
		{
			m_lastPillStyle = styleId;
			switch (styleId)
			{
				case 3:
					m_statusPill->setStyleSheet(QStringLiteral(
						"background: #0c4a6e; color: #e0f2fe; border: 1px solid #38bdf8; border-radius: 9px; "
						"padding: 1px 8px; font-size: 10px; font-family: monospace;"));
					break;
				case 2:
					m_statusPill->setStyleSheet(QStringLiteral(
						"background: #064e3b; color: #a7f3d0; border: 1px solid #10b981; border-radius: 9px; "
						"padding: 1px 8px; font-size: 10px; font-family: monospace;"));
					break;
				case 1:
					m_statusPill->setStyleSheet(QStringLiteral(
						"background: #451a03; color: #fde68a; border: 1px solid #f59e0b; border-radius: 9px; "
						"padding: 1px 8px; font-size: 10px; font-family: monospace;"));
					break;
				default:
					m_statusPill->setStyleSheet(QStringLiteral(
						"background: #0f172a; color: #94a3b8; border: 1px solid #334155; border-radius: 9px; "
						"padding: 1px 8px; font-size: 10px; font-family: monospace;"));
					break;
			}
		}
		if (text != m_lastPillText)
		{
			m_lastPillText = text;
			m_statusPill->setText(text);
		}
	}
}

} // namespace lmms::gui
