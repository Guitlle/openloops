/*
 * DelayControlsDialog.cpp - Modern Dark Qt 6 Studio UI for OpenLoops Studio Delay
 *
 * Copyright (c) 2014 David French <dave/dot/french3/at/googlemail/dot/com>
 * Copyright (c) 2026 OpenLoops Studio Contributors
 *
 * This file is part of OpenLoops Studio (forked from LMMS).
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 */

#include "DelayControlsDialog.h"

#include <algorithm>
#include <cmath>

#include <QComboBox>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QSignalBlocker>
#include <QVBoxLayout>

#include "DelayControls.h"
#include "DelayEffect.h"
#include "Engine.h"
#include "Knob.h"
#include "Song.h"
#include "StereoDelay.h"

namespace lmms::gui
{

namespace
{

constexpr int kDelayUiWidth = 486;
constexpr int kDelayUiHeight = 332;

Knob* makeDelayKnob(QWidget* parent, QHBoxLayout* row, FloatModel& model, const QString& label, const QString& unit)
{
	auto* k = new Knob(KnobType::Bright26, label, parent);
	k->setModel(&model);
	k->setHintText(label + QStringLiteral(":"), unit);
	row->addWidget(k);
	return k;
}

QString formatHz(float hz)
{
	if (hz >= 1000.0f) { return QStringLiteral("%1k").arg(hz / 1000.0f, 0, 'f', 1); }
	return QStringLiteral("%1 Hz").arg(static_cast<int>(std::lround(hz)));
}

} // namespace

// ============================================================================
// DelayTapVisualizer (Interactive Live Stereo Echo Tap & Decay Display)
// ============================================================================

DelayTapVisualizer::DelayTapVisualizer(DelayControls* controls, QWidget* parent)
	: QWidget(parent)
	, m_controls(controls)
{
	setFixedHeight(86);
	setCursor(Qt::CrossCursor);
	setToolTip(tr("Live L (cyan) / R (emerald) echo taps · Drag vertically to adjust Feedback, horizontally to scrub Free Time"));
}

void DelayTapVisualizer::handleDrag(const QPointF& pt)
{
	if (!m_controls) { return; }
	const QRectF area = rect().adjusted(10.0, 18.0, -10.0, -12.0);
	if (area.width() <= 1.0 || area.height() <= 1.0) { return; }

	const float fb = std::clamp(static_cast<float>(1.0 - (pt.y() - area.top()) / area.height()), 0.0f, 0.92f);
	m_controls->m_feedbackModel.setValue(fb);

	if (!m_controls->m_syncEnabledModel.value())
	{
		const float nx = std::clamp(static_cast<float>((pt.x() - area.left()) / area.width()), 0.0f, 1.0f);
		// Map x smoothly from 10 ms to 1500 ms (exponential feel)
		const float ms = 10.0f * std::pow(150.0f, nx);
		m_controls->m_delayTimeMsLModel.setValue(std::clamp(ms, 1.0f, 2000.0f));
	}
	update();
}

void DelayTapVisualizer::mousePressEvent(QMouseEvent* event)
{
	if (event->button() == Qt::LeftButton)
	{
		m_dragging = true;
		handleDrag(event->position());
		event->accept();
		return;
	}
	QWidget::mousePressEvent(event);
}

void DelayTapVisualizer::mouseMoveEvent(QMouseEvent* event)
{
	if (m_dragging)
	{
		handleDrag(event->position());
		event->accept();
		return;
	}
	QWidget::mouseMoveEvent(event);
}

void DelayTapVisualizer::mouseReleaseEvent(QMouseEvent* event)
{
	if (event->button() == Qt::LeftButton) { m_dragging = false; }
	QWidget::mouseReleaseEvent(event);
}

void DelayTapVisualizer::paintEvent(QPaintEvent*)
{
	QPainter p(this);
	p.setRenderHint(QPainter::Antialiasing, true);

	const QRectF box = rect().adjusted(0.5, 0.5, -0.5, -0.5);
	p.setPen(QPen(QColor(38, 50, 69), 1.0));
	p.setBrush(QColor(11, 15, 22));
	p.drawRoundedRect(box, 6, 6);

	if (!m_controls) { return; }

	const auto routing = static_cast<DelayRoutingMode>(std::clamp(m_controls->m_routingModeModel.value(), 0, 2));
	const bool syncOn = m_controls->m_syncEnabledModel.value();
	const float bpm = Engine::getSong()
		? std::clamp(static_cast<float>(Engine::getSong()->getTempo()), 20.0f, 400.0f)
		: 120.0f;
	const float secPerBeat = 60.0f / bpm;

	float msL = m_controls->m_delayTimeMsLModel.value();
	float msR = m_controls->m_delayTimeMsRModel.value();
	if (syncOn)
	{
		msL = std::min(8000.0f, StereoDelay::syncDivisionBeats(m_controls->m_syncDivLModel.value()) * secPerBeat * 1000.0f);
		msR = std::min(8000.0f, StereoDelay::syncDivisionBeats(m_controls->m_syncDivRModel.value()) * secPerBeat * 1000.0f);
	}
	if (routing != DelayRoutingMode::DualLR) { msR = msL; }

	const float fb = std::clamp(m_controls->m_feedbackModel.value(), 0.0f, 0.96f);
	const float wet = m_controls->delayEffect() ? m_controls->delayEffect()->wetLevel() : 0.32f;

	const QRectF area = box.adjusted(10.0, 18.0, -10.0, -12.0);
	const double midY = area.center().y();
	const double halfH = area.height() * 0.46;

	// Choose timeline span nicely around active delay times (at least 4 repeats or 1000 ms)
	const float maxTapMs = std::max(msL, msR);
	const float spanMs = std::clamp(std::max(1000.0f, maxTapMs * 5.2f), 500.0f, 4000.0f);

	// Subtle grid lines
	p.setPen(QPen(QColor(30, 41, 59, 150), 0.75));
	for (int g = 1; g <= 4; ++g)
	{
		const double gx = area.left() + area.width() * (static_cast<double>(g) / 4.0);
		p.drawLine(QPointF(gx, area.top()), QPointF(gx, area.bottom()));
	}
	// Center L / R divider
	p.setPen(QPen(QColor(51, 65, 85, 180), 1.0));
	p.drawLine(QPointF(area.left(), midY), QPointF(area.right(), midY));

	// Draw dry input stem at t=0
	p.setPen(QPen(QColor(226, 232, 240, 210), 2.2, Qt::SolidLine, Qt::RoundCap));
	p.drawLine(QPointF(area.left() + 2.0, midY - halfH * 0.88), QPointF(area.left() + 2.0, midY + halfH * 0.88));

	const QColor colL(56, 189, 248); // Cyan = Left
	const QColor colR(16, 185, 129); // Emerald = Right

	auto drawTap = [&](double timeMs, float amp, bool isRight) {
		if (timeMs <= 0.5 || timeMs > spanMs || amp < 0.02f) { return; }
		const double x = area.left() + 2.0 + (timeMs / spanMs) * (area.width() - 4.0);
		const double h = std::max(3.0, static_cast<double>(amp) * halfH * 0.92);
		QColor c = isRight ? colR : colL;
		c.setAlpha(static_cast<int>(90 + std::clamp(amp, 0.0f, 1.0f) * 165.0f));
		p.setPen(QPen(c, 3.0, Qt::SolidLine, Qt::RoundCap));
		if (!isRight)
		{
			p.drawLine(QPointF(x, midY - 1.5), QPointF(x, midY - h));
		}
		else
		{
			p.drawLine(QPointF(x, midY + 1.5), QPointF(x, midY + h));
		}
	};

	const float baseAmp = std::clamp(0.35f + wet * 0.65f, 0.25f, 1.0f);
	if (routing == DelayRoutingMode::PingPong)
	{
		float a = baseAmp;
		for (int tap = 1; tap <= 16; ++tap)
		{
			const bool isRight = ((tap % 2) == 0);
			drawTap(static_cast<double>(tap) * msL, a, isRight);
			a *= fb;
		}
	}
	else
	{
		float aL = baseAmp;
		float aR = baseAmp;
		for (int tap = 1; tap <= 14; ++tap)
		{
			drawTap(static_cast<double>(tap) * msL, aL, false);
			drawTap(static_cast<double>(tap) * msR, aR, true);
			aL *= fb;
			aR *= fb;
		}
	}

	// Top telemetry labels
	QFont f = p.font();
	f.setPointSize(7);
	p.setFont(f);

	const QStringList divs = DelayControls::syncDivisionNames();
	const QString lTxt = syncOn
		? QStringLiteral("%1 (%2 ms)").arg(divs.value(m_controls->m_syncDivLModel.value()), QString::number(std::lround(msL)))
		: QStringLiteral("%1 ms").arg(std::lround(msL));
	const QString rTxt = syncOn
		? QStringLiteral("%1 (%2 ms)").arg(divs.value(m_controls->m_syncDivRModel.value()), QString::number(std::lround(msR)))
		: QStringLiteral("%1 ms").arg(std::lround(msR));

	const QString leftInfo = (routing == DelayRoutingMode::DualLR)
		? QStringLiteral("L: %1  ·  R: %2").arg(lTxt, rTxt)
		: QStringLiteral("TIME: %1").arg(lTxt);

	p.setPen(QColor(186, 230, 253));
	p.drawText(QRectF(box.left() + 8.0, box.top() + 3.0, 240.0, 13.0), Qt::AlignLeft | Qt::AlignVCenter, leftInfo);

	const QString rightInfo = QStringLiteral("FB %1% · %2–%3")
		.arg(static_cast<int>(std::lround(fb * 100.0f)))
		.arg(formatHz(m_controls->m_hpFreqModel.value()), formatHz(m_controls->m_lpFreqModel.value()));
	p.setPen(QColor(148, 163, 184));
	p.drawText(QRectF(box.right() - 210.0, box.top() + 3.0, 202.0, 13.0), Qt::AlignRight | Qt::AlignVCenter, rightInfo);

	// Subtle L / R lane indicators
	p.setPen(QColor(56, 189, 248, 160));
	p.drawText(QRectF(area.left() + 6.0, area.top(), 14.0, 12.0), Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("L"));
	p.setPen(QColor(16, 185, 129, 160));
	p.drawText(QRectF(area.left() + 6.0, area.bottom() - 11.0, 14.0, 12.0), Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("R"));

	// Live ducking attenuation meter strip along bottom edge when ducking is engaged
	const float duckGain = m_controls->m_liveDuckGain.load(std::memory_order_relaxed);
	if (duckGain < 0.98f)
	{
		const double gr = std::clamp(1.0 - static_cast<double>(duckGain), 0.0, 1.0);
		p.setPen(Qt::NoPen);
		p.setBrush(QColor(245, 158, 11, 200));
		p.drawRoundedRect(QRectF(area.left(), box.bottom() - 5.0, area.width() * gr, 3.0), 1.5, 1.5);
	}
}

// ============================================================================
// DelayControlsDialog (Main Studio Delay Dialog)
// ============================================================================

DelayControlsDialog::DelayControlsDialog(DelayControls* controls)
	: EffectControlDialog(controls)
	, m_controls(controls)
{
	setObjectName(QStringLiteral("DelayRoot"));
	setAttribute(Qt::WA_StyledBackground, true);
	setFixedSize(kDelayUiWidth, kDelayUiHeight);
	setStyleSheet(QStringLiteral(
		"#DelayRoot { background: #12161f; color: #e2e8f0; }"
		"#DelayRoot QLabel { background: transparent; color: #e2e8f0; border: none; }"
		"#DelayRoot QFrame#DCard { background: #171e2b; border: 1px solid #263245; border-radius: 6px; }"
		"#DelayRoot QComboBox { background: #1e2736; color: #e2e8f0; border: 1px solid #334155; border-radius: 4px; "
		"padding: 1px 5px; font-size: 10px; min-height: 20px; }"
		"#DelayRoot QComboBox::drop-down { border: none; width: 14px; }"
		"#DelayRoot QComboBox QAbstractItemView { background: #1b2230; color: #e2e8f0; selection-background-color: #0284c7; }"
		"#DelayRoot QPushButton { background: #1e2736; color: #cbd5e1; border: 1px solid #334155; border-radius: 4px; "
		"padding: 1px 7px; font-size: 10px; font-weight: bold; }"
		"#DelayRoot QPushButton:hover { background: #293548; color: #f8fafc; border-color: #38bdf8; }"
		"#DelayRoot QPushButton:checked { background: #0c4a6e; color: #e0f2fe; border-color: #38bdf8; }"));

	auto* root = new QVBoxLayout(this);
	root->setContentsMargins(8, 7, 8, 7);
	root->setSpacing(6);

	// 1. Header Strip: Brand | 12 Studio Presets | Character Mode
	auto* hdrRow = new QHBoxLayout();
	hdrRow->setSpacing(6);

	auto* title = new QLabel(QStringLiteral("DELAY"), this);
	title->setStyleSheet(QStringLiteral("font-weight: bold; font-size: 13px; color: #38bdf8; letter-spacing: 0.9px;"));
	hdrRow->addWidget(title);

	m_presetCombo = new QComboBox(this);
	for (int i = 0; i < controls->m_presetModel.size(); ++i)
	{
		m_presetCombo->addItem(controls->m_presetModel.itemText(i));
	}
	m_presetCombo->setToolTip(tr("Load a ready-to-play traditional studio delay preset"));
	connect(m_presetCombo, qOverload<int>(&QComboBox::activated), this, [this](int idx) {
		if (!m_controls) { return; }
		if (m_controls->m_presetModel.value() != idx)
		{
			m_controls->m_presetModel.setValue(idx);
		}
		else
		{
			m_controls->applyPreset(idx);
		}
	});
	hdrRow->addWidget(m_presetCombo, 1);

	m_charCombo = new QComboBox(this);
	m_charCombo->addItems(DelayControls::charModeNames());
	m_charCombo->setFixedWidth(104);
	m_charCombo->setToolTip(tr("Feedback character: transparent Digital, warm Tape saturation, or dark Analog BBD"));
	connect(m_charCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
		if (m_controls) { m_controls->m_charModeModel.setValue(idx); }
	});
	hdrRow->addWidget(m_charCombo);

	root->addLayout(hdrRow);

	// 2. Interactive Live Stereo Tap Visualizer
	m_visualizer = new DelayTapVisualizer(controls, this);
	root->addWidget(m_visualizer);

	// 3. Timing, Routing & Core Feedback/Mix Card
	auto* timeCard = new QFrame(this);
	timeCard->setObjectName(QStringLiteral("DCard"));
	auto* timeLay = new QVBoxLayout(timeCard);
	timeLay->setContentsMargins(8, 6, 8, 6);
	timeLay->setSpacing(6);

	auto* modeRow = new QHBoxLayout();
	modeRow->setSpacing(4);

	const QString routingLabels[3] = {tr("STEREO"), tr("DUAL L/R"), tr("PING-PONG")};
	for (int r = 0; r < 3; ++r)
	{
		auto* b = new QPushButton(routingLabels[r], timeCard);
		b->setCheckable(true);
		b->setFixedHeight(21);
		m_routingBtns[static_cast<size_t>(r)] = b;
		connect(b, &QPushButton::clicked, this, [this, r]() {
			if (m_controls) { m_controls->m_routingModeModel.setValue(r); }
		});
		modeRow->addWidget(b);
	}

	modeRow->addStretch(1);

	m_syncBtn = new QPushButton(tr("BPM SYNC"), timeCard);
	m_syncBtn->setCheckable(true);
	m_syncBtn->setFixedHeight(21);
	m_syncBtn->setToolTip(tr("Lock delay times to project tempo (supports straight, dotted & triplet divisions)"));
	connect(m_syncBtn, &QPushButton::toggled, this, [this](bool on) {
		if (m_controls) { m_controls->m_syncEnabledModel.setValue(on); }
	});
	modeRow->addWidget(m_syncBtn);
	timeLay->addLayout(modeRow);

	auto* coreRow = new QHBoxLayout();
	coreRow->setSpacing(10);

	// Left Time column (Division combo when synced, ms Knob when free)
	auto* leftCol = new QVBoxLayout();
	leftCol->setContentsMargins(0, 0, 0, 0);
	leftCol->setSpacing(2);
	auto* lLbl = new QLabel(tr("TIME L"), timeCard);
	lLbl->setAlignment(Qt::AlignCenter);
	lLbl->setStyleSheet(QStringLiteral("color: #38bdf8; font-size: 9px; font-weight: bold;"));
	leftCol->addWidget(lLbl);

	m_divLCombo = new QComboBox(timeCard);
	m_divLCombo->addItems(DelayControls::syncDivisionNames());
	m_divLCombo->setFixedWidth(74);
	connect(m_divLCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
		if (m_controls) { m_controls->m_syncDivLModel.setValue(idx); }
		if (m_visualizer) { m_visualizer->update(); }
	});
	leftCol->addWidget(m_divLCombo, 0, Qt::AlignHCenter);

	auto* tLBox = new QHBoxLayout();
	tLBox->setContentsMargins(0, 0, 0, 0);
	m_timeLKnob = makeDelayKnob(timeCard, tLBox, controls->m_delayTimeMsLModel, tr("MS L"), QStringLiteral(" ms"));
	leftCol->addLayout(tLBox);
	coreRow->addLayout(leftCol);

	// Right Time column (enabled in Dual L/R mode)
	auto* rightCol = new QVBoxLayout();
	rightCol->setContentsMargins(0, 0, 0, 0);
	rightCol->setSpacing(2);
	m_rightLbl = new QLabel(tr("TIME R"), timeCard);
	m_rightLbl->setAlignment(Qt::AlignCenter);
	m_rightLbl->setStyleSheet(QStringLiteral("color: #10b981; font-size: 9px; font-weight: bold;"));
	rightCol->addWidget(m_rightLbl);

	m_divRCombo = new QComboBox(timeCard);
	m_divRCombo->addItems(DelayControls::syncDivisionNames());
	m_divRCombo->setFixedWidth(74);
	connect(m_divRCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
		if (m_controls) { m_controls->m_syncDivRModel.setValue(idx); }
		if (m_visualizer) { m_visualizer->update(); }
	});
	rightCol->addWidget(m_divRCombo, 0, Qt::AlignHCenter);

	auto* tRBox = new QHBoxLayout();
	tRBox->setContentsMargins(0, 0, 0, 0);
	m_timeRKnob = makeDelayKnob(timeCard, tRBox, controls->m_delayTimeMsRModel, tr("MS R"), QStringLiteral(" ms"));
	rightCol->addLayout(tRBox);
	coreRow->addLayout(rightCol);

	coreRow->addStretch(1);

	makeDelayKnob(timeCard, coreRow, controls->m_feedbackModel, tr("FEEDBACK"), QString());
	makeDelayKnob(timeCard, coreRow, controls->m_widthModel, tr("WIDTH"), QStringLiteral("%"));
	makeDelayKnob(timeCard, coreRow, controls->m_duckingModel, tr("DUCK"), QString());
	if (controls->delayEffect())
	{
		makeDelayKnob(timeCard, coreRow, *controls->delayEffect()->wetDryModel(), tr("MIX"), QString());
	}

	timeLay->addLayout(coreRow);
	root->addWidget(timeCard);

	// 4. Tone, Tape/BBD Character & Modulation Card
	auto* toneCard = new QFrame(this);
	toneCard->setObjectName(QStringLiteral("DCard"));
	auto* toneRow = new QHBoxLayout(toneCard);
	toneRow->setContentsMargins(10, 6, 10, 6);
	toneRow->setSpacing(8);

	makeDelayKnob(toneCard, toneRow, controls->m_hpFreqModel, tr("HP CUT"), QStringLiteral(" Hz"));
	makeDelayKnob(toneCard, toneRow, controls->m_lpFreqModel, tr("LP CUT"), QStringLiteral(" Hz"));

	auto* div1 = new QFrame(toneCard);
	div1->setFrameShape(QFrame::VLine);
	div1->setStyleSheet(QStringLiteral("color: #263245;"));
	toneRow->addWidget(div1);

	makeDelayKnob(toneCard, toneRow, controls->m_modDepthModel, tr("MOD"), QStringLiteral("%"));
	makeDelayKnob(toneCard, toneRow, controls->m_modRateModel, tr("RATE"), QStringLiteral(" Hz"));
	makeDelayKnob(toneCard, toneRow, controls->m_driveModel, tr("DRIVE"), QStringLiteral("%"));

	auto* div2 = new QFrame(toneCard);
	div2->setFrameShape(QFrame::VLine);
	div2->setStyleSheet(QStringLiteral("color: #263245;"));
	toneRow->addWidget(div2);

	makeDelayKnob(toneCard, toneRow, controls->m_outGainModel, tr("OUT"), QStringLiteral(" dB"));

	root->addWidget(toneCard);

	connect(controls, &DelayControls::controlsReloaded, this, &DelayControlsDialog::syncFromModels);
	connect(&controls->m_routingModeModel, &Model::dataChanged, this, &DelayControlsDialog::syncFromModels);
	connect(&controls->m_charModeModel, &Model::dataChanged, this, &DelayControlsDialog::syncFromModels);
	connect(&controls->m_syncEnabledModel, &Model::dataChanged, this, &DelayControlsDialog::syncFromModels);
	connect(&controls->m_syncDivLModel, &Model::dataChanged, this, &DelayControlsDialog::syncFromModels);
	connect(&controls->m_syncDivRModel, &Model::dataChanged, this, &DelayControlsDialog::syncFromModels);
	connect(&controls->m_hpFreqModel, &Model::dataChanged, m_visualizer, qOverload<>(&QWidget::update));
	connect(&controls->m_lpFreqModel, &Model::dataChanged, m_visualizer, qOverload<>(&QWidget::update));
	syncFromModels();

	m_timer.setInterval(50);
	connect(&m_timer, &QTimer::timeout, this, [this]() {
		if (!m_controls || !m_visualizer || !isVisible()) { return; }
		const float msL = m_controls->m_liveMsL.load(std::memory_order_relaxed);
		const float msR = m_controls->m_liveMsR.load(std::memory_order_relaxed);
		const float duck = m_controls->m_liveDuckGain.load(std::memory_order_relaxed);
		const float fb = m_controls->m_feedbackModel.value();
		const float wet = m_controls->delayEffect() ? m_controls->delayEffect()->wetLevel() : 0.32f;
		const int routing = m_controls->m_routingModeModel.value();
		if (std::abs(msL - m_lastVizMsL) > 0.2f || std::abs(msR - m_lastVizMsR) > 0.2f
			|| std::abs(duck - m_lastVizDuck) > 0.005f || std::abs(fb - m_lastVizFb) > 0.002f
			|| std::abs(wet - m_lastVizWet) > 0.002f || routing != m_lastVizRouting)
		{
			m_lastVizMsL = msL;
			m_lastVizMsR = msR;
			m_lastVizDuck = duck;
			m_lastVizFb = fb;
			m_lastVizWet = wet;
			m_lastVizRouting = routing;
			m_visualizer->update();
		}
	});
}

DelayControlsDialog::~DelayControlsDialog()
{
	m_timer.stop();
}

void DelayControlsDialog::showEvent(QShowEvent* event)
{
	EffectControlDialog::showEvent(event);
	if (!m_timer.isActive()) { m_timer.start(); }
}

void DelayControlsDialog::hideEvent(QHideEvent* event)
{
	m_timer.stop();
	EffectControlDialog::hideEvent(event);
}

void DelayControlsDialog::syncFromModels()
{
	if (!m_controls) { return; }

	const int routing = std::clamp(m_controls->m_routingModeModel.value(), 0, 2);
	const bool syncOn = m_controls->m_syncEnabledModel.value();
	const bool dualMode = (routing == static_cast<int>(DelayRoutingMode::DualLR));

	for (int r = 0; r < 3; ++r)
	{
		if (auto* b = m_routingBtns[static_cast<size_t>(r)])
		{
			QSignalBlocker blk(b);
			b->setChecked(r == routing);
		}
	}

	if (m_charCombo)
	{
		QSignalBlocker blk(m_charCombo);
		m_charCombo->setCurrentIndex(std::clamp(m_controls->m_charModeModel.value(), 0, m_charCombo->count() - 1));
	}
	if (m_presetCombo)
	{
		QSignalBlocker blk(m_presetCombo);
		m_presetCombo->setCurrentIndex(std::clamp(m_controls->m_presetModel.value(), 0, m_presetCombo->count() - 1));
	}
	if (m_syncBtn)
	{
		QSignalBlocker blk(m_syncBtn);
		m_syncBtn->setChecked(syncOn);
	}

	if (m_divLCombo)
	{
		QSignalBlocker blk(m_divLCombo);
		m_divLCombo->setCurrentIndex(std::clamp(m_controls->m_syncDivLModel.value(), 0, m_divLCombo->count() - 1));
		m_divLCombo->setVisible(syncOn);
	}
	if (m_divRCombo)
	{
		QSignalBlocker blk(m_divRCombo);
		m_divRCombo->setCurrentIndex(std::clamp(m_controls->m_syncDivRModel.value(), 0, m_divRCombo->count() - 1));
		m_divRCombo->setVisible(syncOn);
		m_divRCombo->setEnabled(dualMode);
	}
	if (m_timeLKnob) { m_timeLKnob->setVisible(!syncOn); }
	if (m_timeRKnob)
	{
		m_timeRKnob->setVisible(!syncOn);
		m_timeRKnob->setEnabled(dualMode);
	}
	if (m_rightLbl)
	{
		m_rightLbl->setStyleSheet(dualMode
			? QStringLiteral("color: #10b981; font-size: 9px; font-weight: bold;")
			: QStringLiteral("color: #475569; font-size: 9px; font-weight: bold;"));
	}
	if (m_visualizer) { m_visualizer->update(); }
}

} // namespace lmms::gui