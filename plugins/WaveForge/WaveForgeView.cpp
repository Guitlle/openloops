/*
 * WaveForgeView.cpp - Modern Dark Qt 6 Studio UI for WaveForge Wavetable Synth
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

#include "WaveForgeView.h"

#include <algorithm>
#include <cmath>

#include <QAction>
#include <QComboBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLinearGradient>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QRadialGradient>
#include <QSignalBlocker>
#include <QStackedWidget>
#include <QVBoxLayout>
#include <QWheelEvent>

#include "Knob.h"

namespace lmms::gui
{

namespace
{

constexpr int kWaveForgeUiWidth = 780;
constexpr int kWaveForgeUiHeight = 352;

void configureComboNoScroll(QComboBox* cb)
{
	cb->setFocusPolicy(Qt::StrongFocus);
}

Knob* makeKnob(QWidget* parent, QHBoxLayout* row, FloatModel& model, const QString& label, const QString& unit)
{
	auto* k = new Knob(KnobType::Bright26, label, parent);
	k->setModel(&model);
	k->setHintText(label + QStringLiteral(":"), unit);
	row->addWidget(k);
	return k;
}

} // namespace

// ============================================================================
// WaveForgeWaterfallWidget (2.5D Multi-Frame Wavetable Visualizer)
// ============================================================================

WaveForgeWaterfallWidget::WaveForgeWaterfallWidget(
	WaveForgeInstrument* inst, int oscSlot, const QColor& accent, QWidget* parent)
	: QWidget(parent)
	, m_inst(inst)
	, m_oscSlot(oscSlot)
	, m_accent(accent)
{
	setFixedHeight(76);
	setCursor(Qt::SizeVerCursor);
	setToolTip(tr("Drag vertically to scrub Wavetable Frame Position"));
}

void WaveForgeWaterfallWidget::scrubPosition(double yPos)
{
	if (!m_inst) { return; }
	const double h = std::max(1.0, static_cast<double>(height() - 12));
	const float pos = std::clamp(static_cast<float>(1.0 - (yPos - 6.0) / h), 0.0f, 1.0f);
	if (m_oscSlot == 0) { m_inst->oscAPosModel().setValue(pos); }
	else { m_inst->oscBPosModel().setValue(pos); }
	update();
}

void WaveForgeWaterfallWidget::mousePressEvent(QMouseEvent* event)
{
	if (event->button() == Qt::LeftButton)
	{
		m_dragging = true;
		scrubPosition(event->position().y());
		event->accept();
		return;
	}
	QWidget::mousePressEvent(event);
}

void WaveForgeWaterfallWidget::mouseMoveEvent(QMouseEvent* event)
{
	if (m_dragging)
	{
		scrubPosition(event->position().y());
		event->accept();
		return;
	}
	QWidget::mouseMoveEvent(event);
}

void WaveForgeWaterfallWidget::mouseReleaseEvent(QMouseEvent* event)
{
	if (event->button() == Qt::LeftButton) { m_dragging = false; }
	QWidget::mouseReleaseEvent(event);
}

void WaveForgeWaterfallWidget::paintEvent(QPaintEvent*)
{
	QPainter p(this);
	p.setRenderHint(QPainter::Antialiasing, true);

	const QRectF box = rect().adjusted(0.5, 0.5, -0.5, -0.5);
	p.setPen(QPen(QColor(38, 50, 69), 1.0));
	p.setBrush(QColor(11, 15, 22));
	p.drawRoundedRect(box, 5, 5);

	if (!m_inst) { return; }
	const WaveForgeWavetableBank* bank = m_inst->activeBank(m_oscSlot);
	if (!bank) { return; }

	const float basePos = (m_oscSlot == 0) ? m_inst->oscAPosModel().baseValue() : m_inst->oscBPosModel().baseValue();
	const float livePos = (m_oscSlot == 0) ? m_inst->dsp().livePosA() : m_inst->dsp().livePosB();
	const int numFrames = WaveForgeWavetableBank::kNumFrames;
	const int activeIdx = std::clamp(static_cast<int>(std::lround(livePos * static_cast<float>(numFrames - 1))), 0, numFrames - 1);

	const double padL = 8.0;
	const double padR = 8.0;
	const double padT = 10.0;
	const double padB = 10.0;
	const double drawW = box.width() - padL - padR;
	const double drawH = box.height() - padT - padB;

	// Draw 8 isometric background slices (back to front) for 2.5D waterfall depth
	constexpr int kSlices = 8;
	for (int s = kSlices - 1; s >= 0; --s)
	{
		const float depth = static_cast<float>(s) / static_cast<float>(kSlices - 1); // 0=front, 1=back
		const int fIdx = std::clamp(static_cast<int>(std::lround(depth * static_cast<float>(numFrames - 1))), 0, numFrames - 1);
		const double xShift = depth * 12.0;
		const double yBase = box.bottom() - padB - 14.0 - depth * (drawH - 28.0);
		const double sliceW = std::max(40.0, drawW - 14.0);
		const double amp = 13.0 * (1.0 - depth * 0.25);

		QPainterPath path;
		constexpr int kPts = 64;
		for (int i = 0; i < kPts; ++i)
		{
			const int idx = (i * WaveForgeWavetableBank::kTableSize) / kPts;
			const float sample = bank->rawFrames[static_cast<size_t>(fIdx)][static_cast<size_t>(idx)];
			const double x = box.left() + padL + xShift + (static_cast<double>(i) / static_cast<double>(kPts - 1)) * sliceW;
			const double y = yBase - static_cast<double>(sample) * amp;
			if (i == 0) { path.moveTo(x, y); }
			else { path.lineTo(x, y); }
		}
		QColor c = m_accent;
		c.setAlpha(static_cast<int>(28 + (1.0f - depth) * 44));
		p.setPen(QPen(c, 1.0));
		p.setBrush(Qt::NoBrush);
		p.drawPath(path);
	}

	// Highlight active/morphed wavetable frame prominently
	const double activeDepth = livePos;
	const double axShift = activeDepth * 12.0;
	const double ayBase = box.bottom() - padB - 14.0 - activeDepth * (drawH - 28.0);
	const double sliceW = std::max(40.0, drawW - 14.0);
	const double amp = 15.5;

	const float fScaled = std::clamp(livePos, 0.0f, 1.0f) * static_cast<float>(numFrames - 1);
	const int f0 = std::clamp(static_cast<int>(fScaled), 0, numFrames - 1);
	const int f1 = std::min(f0 + 1, numFrames - 1);
	const float frac = fScaled - static_cast<float>(f0);

	QPainterPath activePath;
	constexpr int kPts = 96;
	for (int i = 0; i < kPts; ++i)
	{
		const int idx = (i * WaveForgeWavetableBank::kTableSize) / kPts;
		const float s0 = bank->rawFrames[static_cast<size_t>(f0)][static_cast<size_t>(idx)];
		const float s1 = bank->rawFrames[static_cast<size_t>(f1)][static_cast<size_t>(idx)];
		const float s = s0 + (s1 - s0) * frac;
		const double x = box.left() + padL + axShift + (static_cast<double>(i) / static_cast<double>(kPts - 1)) * sliceW;
		const double y = ayBase - static_cast<double>(s) * amp;
		if (i == 0) { activePath.moveTo(x, y); }
		else { activePath.lineTo(x, y); }
	}

	QColor glow = m_accent;
	glow.setAlpha(65);
	p.setPen(QPen(glow, 4.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
	p.drawPath(activePath);

	p.setPen(QPen(m_accent.lighter(125), 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
	p.drawPath(activePath);

	// Right-edge vertical position track showing base vs live modulated frame
	const double trackX = box.right() - 5.0;
	p.setPen(QPen(QColor(51, 65, 85), 2.0));
	p.drawLine(QPointF(trackX, box.top() + 8.0), QPointF(trackX, box.bottom() - 8.0));
	const double baseY = box.bottom() - 8.0 - static_cast<double>(basePos) * (box.height() - 16.0);
	const double liveY = box.bottom() - 8.0 - static_cast<double>(livePos) * (box.height() - 16.0);
	p.setPen(Qt::NoPen);
	p.setBrush(QColor(248, 250, 252, 200));
	p.drawEllipse(QPointF(trackX, baseY), 2.5, 2.5);
	p.setBrush(m_accent);
	p.drawEllipse(QPointF(trackX, liveY), 3.0, 3.0);

	// Frame index overlay badge
	QFont f = p.font();
	f.setPointSize(7);
	p.setFont(f);
	p.setPen(QColor(148, 163, 184, 200));
	p.drawText(QRectF(box.left() + 6.0, box.top() + 3.0, 90.0, 12.0),
		Qt::AlignLeft | Qt::AlignVCenter,
		QStringLiteral("FRM %1/16").arg(activeIdx + 1));
}

// ============================================================================
// WaveForgeMorphPadWidget (Interactive 2D X/Y Vector & Spectral Morph Pad)
// ============================================================================

WaveForgeMorphPadWidget::WaveForgeMorphPadWidget(WaveForgeInstrument* inst, QWidget* parent)
	: QWidget(parent)
	, m_inst(inst)
{
	setFixedHeight(76);
	setCursor(Qt::CrossCursor);
	setToolTip(tr("Drag 2D Morph Pad (use MORPH X / MORPH Y knobs below for MOD LFO mapping & automation)"));
}

void WaveForgeMorphPadWidget::setFromPoint(const QPointF& pt)
{
	if (!m_inst) { return; }
	const QRectF pad = rect().adjusted(6.0, 6.0, -6.0, -6.0);
	if (pad.width() <= 1.0 || pad.height() <= 1.0) { return; }
	const float nx = std::clamp(static_cast<float>((pt.x() - pad.left()) / pad.width()), 0.0f, 1.0f);
	const float ny = std::clamp(static_cast<float>((pt.y() - pad.top()) / pad.height()), 0.0f, 1.0f);
	m_inst->morphXModel().setValue(nx);
	m_inst->morphYModel().setValue(ny);
	update();
}

void WaveForgeMorphPadWidget::mousePressEvent(QMouseEvent* event)
{
	if (event->button() == Qt::LeftButton)
	{
		m_dragging = true;
		setFromPoint(event->position());
		event->accept();
		return;
	}
	if (event->button() == Qt::RightButton && m_inst)
	{
		m_inst->morphXModel().setValue(0.5f);
		m_inst->morphYModel().setValue(0.5f);
		update();
		event->accept();
		return;
	}
	QWidget::mousePressEvent(event);
}

void WaveForgeMorphPadWidget::mouseMoveEvent(QMouseEvent* event)
{
	if (m_dragging)
	{
		setFromPoint(event->position());
		event->accept();
		return;
	}
	QWidget::mouseMoveEvent(event);
}

void WaveForgeMorphPadWidget::mouseReleaseEvent(QMouseEvent* event)
{
	if (event->button() == Qt::LeftButton) { m_dragging = false; }
	QWidget::mouseReleaseEvent(event);
}

void WaveForgeMorphPadWidget::paintEvent(QPaintEvent*)
{
	QPainter p(this);
	p.setRenderHint(QPainter::Antialiasing, true);

	const QRectF box = rect().adjusted(0.5, 0.5, -0.5, -0.5);
	p.setPen(QPen(QColor(42, 56, 78), 1.0));
	p.setBrush(QColor(11, 15, 22));
	p.drawRoundedRect(box, 6, 6);

	if (!m_inst) { return; }
	const QRectF pad = box.adjusted(6.0, 6.0, -6.0, -6.0);

	// Subtle 4-corner ambient radial glow field
	const float baseX = std::clamp(m_inst->morphXModel().baseValue(), 0.0f, 1.0f);
	const float baseY = std::clamp(m_inst->morphYModel().baseValue(), 0.0f, 1.0f);
	const float liveX = std::clamp(m_inst->morphXModel().value(), 0.0f, 1.0f);
	const float liveY = std::clamp(m_inst->morphYModel().value(), 0.0f, 1.0f);

	const QPointF livePt(pad.left() + liveX * pad.width(), pad.top() + liveY * pad.height());
	const QPointF basePt(pad.left() + baseX * pad.width(), pad.top() + baseY * pad.height());

	QRadialGradient glowGrad(livePt, pad.width() * 0.58);
	glowGrad.setColorAt(0.0, QColor(56, 189, 248, 65));
	glowGrad.setColorAt(0.55, QColor(16, 185, 129, 26));
	glowGrad.setColorAt(1.0, QColor(11, 15, 22, 0));
	p.fillRect(pad, glowGrad);

	// Grid lines (quarters + dashed center cross)
	p.setPen(QPen(QColor(30, 41, 59, 150), 0.75));
	for (int i = 1; i <= 3; ++i)
	{
		const double gx = pad.left() + pad.width() * (static_cast<double>(i) / 4.0);
		const double gy = pad.top() + pad.height() * (static_cast<double>(i) / 4.0);
		p.drawLine(QPointF(gx, pad.top()), QPointF(gx, pad.bottom()));
		p.drawLine(QPointF(pad.left(), gy), QPointF(pad.right(), gy));
	}
	p.setPen(QPen(QColor(71, 85, 105, 150), 1.0, Qt::DashLine));
	p.drawLine(QPointF(pad.center().x(), pad.top()), QPointF(pad.center().x(), pad.bottom()));
	p.drawLine(QPointF(pad.left(), pad.center().y()), QPointF(pad.right(), pad.center().y()));

	// Corner labels based on active Morph Mode
	const int mode = m_inst->morphModeModel().value();
	const char* nw = (mode == 0) ? "A BRIGHT" : (mode == 1 ? "A- / B+" : "WARP- / OPEN");
	const char* ne = (mode == 0) ? "B WARP"   : (mode == 1 ? "A+ / B+" : "WARP+ / OPEN");
	const char* sw = (mode == 0) ? "SUB WARM" : (mode == 1 ? "A- / B-" : "WARP- / DARK");
	const char* se = (mode == 0) ? "DUAL FULL": (mode == 1 ? "A+ / B-" : "WARP+ / DARK");

	QFont f = p.font();
	f.setPointSize(7);
	p.setFont(f);
	p.setPen(QColor(100, 116, 139, 210));
	p.drawText(QRectF(pad.left() + 3, pad.top() + 2, 76, 12), Qt::AlignLeft | Qt::AlignVCenter, QLatin1String(nw));
	p.drawText(QRectF(pad.right() - 79, pad.top() + 2, 76, 12), Qt::AlignRight | Qt::AlignVCenter, QLatin1String(ne));
	p.drawText(QRectF(pad.left() + 3, pad.bottom() - 14, 76, 12), Qt::AlignLeft | Qt::AlignVCenter, QLatin1String(sw));
	p.drawText(QRectF(pad.right() - 79, pad.bottom() - 14, 76, 12), Qt::AlignRight | Qt::AlignVCenter, QLatin1String(se));

	// Crosshair lines to live puck
	p.setPen(QPen(QColor(56, 189, 248, 85), 1.0));
	p.drawLine(QPointF(livePt.x(), pad.top()), QPointF(livePt.x(), pad.bottom()));
	p.drawLine(QPointF(pad.left(), livePt.y()), QPointF(pad.right(), livePt.y()));

	// If modulated by ModulatorRack, draw tether from base anchor to live puck
	if (std::hypot(livePt.x() - basePt.x(), livePt.y() - basePt.y()) > 1.5)
	{
		p.setPen(QPen(QColor(245, 158, 11, 180), 1.3, Qt::DotLine));
		p.drawLine(basePt, livePt);
		p.setPen(QPen(QColor(245, 158, 11, 220), 1.2));
		p.setBrush(QColor(15, 23, 42, 200));
		p.drawEllipse(basePt, 4.0, 4.0);
	}

	// Main glowing puck
	p.setPen(QPen(QColor(224, 242, 254), 1.8));
	p.setBrush(QColor(14, 165, 233, 210));
	p.drawEllipse(livePt, 6.2, 6.2);
	p.setPen(Qt::NoPen);
	p.setBrush(QColor(255, 255, 255));
	p.drawEllipse(livePt, 2.0, 2.0);
}

// ============================================================================
// WaveForgeWaveSeqWidget (Interactive 8-Step Wave Sequencer Strip)
// ============================================================================

WaveForgeWaveSeqWidget::WaveForgeWaveSeqWidget(WaveForgeInstrument* inst, QWidget* parent)
	: QWidget(parent)
	, m_inst(inst)
{
	setFixedHeight(74);
	setMouseTracking(true);
	setToolTip(tr("Drag bars to paint Step Wave Position · Scroll wheel or Right-click to step Pitch Offset"));
}

int WaveForgeWaveSeqWidget::stepAtX(double x) const
{
	if (!m_inst) { return 0; }
	const int steps = std::clamp(m_inst->wseqStepsModel().value(), 2, WaveForgeInstrument::kSeqSteps);
	const QRectF area = rect().adjusted(6.0, 14.0, -6.0, -14.0);
	const double norm = std::clamp((x - area.left()) / std::max(1.0, area.width()), 0.0, 0.9999);
	return std::clamp(static_cast<int>(norm * steps), 0, steps - 1);
}

void WaveForgeWaveSeqWidget::paintStepAt(const QPointF& pt)
{
	if (!m_inst) { return; }
	const int s = stepAtX(pt.x());
	const QRectF area = rect().adjusted(6.0, 14.0, -6.0, -14.0);
	const float val = std::clamp(static_cast<float>(1.0 - (pt.y() - area.top()) / std::max(1.0, area.height())), 0.0f, 1.0f);
	m_inst->wseqWaveModel(s).setValue(val);
	update();
}

void WaveForgeWaveSeqWidget::mousePressEvent(QMouseEvent* event)
{
	if (!m_inst) { return; }
	if (event->button() == Qt::LeftButton)
	{
		m_dragging = true;
		paintStepAt(event->position());
		event->accept();
		return;
	}
	if (event->button() == Qt::RightButton)
	{
		// Cycle musical pitch intervals: 0 -> +3 -> +5 -> +7 -> +12 -> -12 -> 0
		static constexpr float kCycle[6] = {0.0f, 3.0f, 5.0f, 7.0f, 12.0f, -12.0f};
		const int s = stepAtX(event->position().x());
		const float cur = m_inst->wseqPitchModel(s).value();
		int nextIdx = 0;
		for (int i = 0; i < 6; ++i)
		{
			if (std::abs(cur - kCycle[i]) < 0.5f) { nextIdx = (i + 1) % 6; break; }
		}
		m_inst->wseqPitchModel(s).setValue(kCycle[nextIdx]);
		update();
		event->accept();
		return;
	}
	QWidget::mousePressEvent(event);
}

void WaveForgeWaveSeqWidget::mouseMoveEvent(QMouseEvent* event)
{
	m_hoverStep = stepAtX(event->position().x());
	if (m_dragging)
	{
		paintStepAt(event->position());
		event->accept();
		return;
	}
	update();
}

void WaveForgeWaveSeqWidget::mouseReleaseEvent(QMouseEvent* event)
{
	if (event->button() == Qt::LeftButton) { m_dragging = false; }
	QWidget::mouseReleaseEvent(event);
}

void WaveForgeWaveSeqWidget::wheelEvent(QWheelEvent* event)
{
	if (!m_inst) { return; }
	const int s = stepAtX(event->position().x());
	const float delta = (event->angleDelta().y() > 0) ? 1.0f : -1.0f;
	const float next = std::clamp(m_inst->wseqPitchModel(s).value() + delta, -12.0f, 12.0f);
	m_inst->wseqPitchModel(s).setValue(next);
	update();
	event->accept();
}

void WaveForgeWaveSeqWidget::paintEvent(QPaintEvent*)
{
	QPainter p(this);
	p.setRenderHint(QPainter::Antialiasing, true);

	const QRectF box = rect().adjusted(0.5, 0.5, -0.5, -0.5);
	p.setPen(QPen(QColor(38, 50, 69), 1.0));
	p.setBrush(QColor(11, 15, 22));
	p.drawRoundedRect(box, 5, 5);

	if (!m_inst) { return; }
	const bool on = m_inst->wseqEnabledModel().value();
	const int steps = std::clamp(m_inst->wseqStepsModel().value(), 2, WaveForgeInstrument::kSeqSteps);
	const int activeStep = m_inst->dsp().activeSeqStep() % steps;

	const QRectF area = box.adjusted(6.0, 15.0, -6.0, -14.0);
	const double colW = area.width() / static_cast<double>(steps);
	const double gap = 3.0;
	const double barW = std::max(8.0, colW - gap);

	QFont f = p.font();
	f.setPointSize(7);
	p.setFont(f);

	for (int s = 0; s < steps; ++s)
	{
		const double x0 = area.left() + s * colW + gap * 0.5;
		const float val = std::clamp(m_inst->wseqWaveModel(s).value(), 0.0f, 1.0f);
		const int pitch = static_cast<int>(std::lround(m_inst->wseqPitchModel(s).value()));
		const bool isActive = on && (s == activeStep);

		// Slot track background
		p.setPen(Qt::NoPen);
		p.setBrush(isActive ? QColor(30, 48, 70) : QColor(20, 27, 40));
		p.drawRoundedRect(QRectF(x0, area.top(), barW, area.height()), 3, 3);

		// Value fill bar
		const double h = std::max(3.0, static_cast<double>(val) * area.height());
		QLinearGradient grad(x0, area.bottom() - h, x0, area.bottom());
		if (!on)
		{
			grad.setColorAt(0.0, QColor(100, 116, 139, 130));
			grad.setColorAt(1.0, QColor(51, 65, 85, 110));
		}
		else if (isActive)
		{
			grad.setColorAt(0.0, QColor(125, 211, 252, 245));
			grad.setColorAt(1.0, QColor(14, 165, 233, 180));
		}
		else
		{
			grad.setColorAt(0.0, QColor(245, 158, 11, 210));
			grad.setColorAt(1.0, QColor(217, 119, 6, 125));
		}
		p.setBrush(grad);
		p.drawRoundedRect(QRectF(x0, area.bottom() - h, barW, h), 3, 3);

		// Top pitch semitone label
		p.setPen(pitch != 0 ? QColor(250, 204, 21) : QColor(100, 116, 139));
		const QString pTxt = (pitch > 0) ? QStringLiteral("+%1").arg(pitch)
			: ((pitch < 0) ? QString::number(pitch) : QStringLiteral("0"));
		p.drawText(QRectF(x0, box.top() + 2.0, barW, 12.0), Qt::AlignCenter, pTxt);

		// Bottom step index
		p.setPen(isActive ? QColor(56, 189, 248) : QColor(100, 116, 139));
		p.drawText(QRectF(x0, area.bottom() + 1.0, barW, 12.0), Qt::AlignCenter, QString::number(s + 1));
	}
}

// ============================================================================
// WaveForgeView (Main Instrument Studio View)
// ============================================================================

WaveForgeView::WaveForgeView(WaveForgeInstrument* inst, QWidget* parent)
	: InstrumentView(inst, parent)
	, m_inst(inst)
{
	setObjectName(QStringLiteral("WaveForgeRoot"));
	setAttribute(Qt::WA_StyledBackground, true);
	setFixedSize(kWaveForgeUiWidth, kWaveForgeUiHeight);
	setStyleSheet(QStringLiteral(
		"#WaveForgeRoot { background: #12161f; color: #e2e8f0; }"
		"#WaveForgeRoot QLabel { background: transparent; color: #e2e8f0; border: none; }"
		"#WaveForgeRoot QFrame#WFCard { background: #171e2b; border: 1px solid #263245; border-radius: 6px; }"
		"#WaveForgeRoot QWidget#WFBox { background: transparent; border: none; }"
		"#WaveForgeRoot QComboBox { background: #1e2736; color: #e2e8f0; border: 1px solid #334155; border-radius: 4px; "
		"padding: 1px 5px; font-size: 10px; min-height: 19px; }"
		"#WaveForgeRoot QComboBox::drop-down { border: none; width: 13px; }"
		"#WaveForgeRoot QComboBox QAbstractItemView { background: #1b2230; color: #e2e8f0; selection-background-color: #0284c7; }"
		"#WaveForgeRoot QPushButton { background: #1e2736; color: #cbd5e1; border: 1px solid #334155; border-radius: 4px; "
		"padding: 1px 7px; font-size: 10px; font-weight: bold; }"
		"#WaveForgeRoot QPushButton:hover { background: #293548; color: #f8fafc; border-color: #38bdf8; }"
		"#WaveForgeRoot QPushButton:disabled { background: #151b26; color: #475569; border-color: #1f2937; }"
		"#WaveForgeRoot QPushButton:checked { background: #0c4a6e; color: #e0f2fe; border-color: #38bdf8; }"));

	auto* root = new QVBoxLayout(this);
	root->setContentsMargins(8, 7, 8, 7);
	root->setSpacing(6);

	// =========================================================================
	// 1. Header Strip: Branding, Telemetry, Smart Mutate, Live Mic / WAV Forge
	// =========================================================================
	auto* hdrBox = new QWidget(this);
	hdrBox->setObjectName(QStringLiteral("WFBox"));
	hdrBox->setFixedHeight(26);
	auto* hdrRow = new QHBoxLayout(hdrBox);
	hdrRow->setContentsMargins(0, 0, 0, 0);
	hdrRow->setSpacing(6);

	auto* title = new QLabel(QStringLiteral("WAVEFORGE"), hdrBox);
	title->setStyleSheet(QStringLiteral("font-weight: bold; font-size: 13px; color: #38bdf8; letter-spacing: 0.9px;"));
	hdrRow->addWidget(title);

	m_statusPill = new QLabel(QStringLiteral("VOICES: 0"), hdrBox);
	m_statusPill->setStyleSheet(QStringLiteral(
		"background: #0f172a; color: #94a3b8; border: 1px solid #334155; border-radius: 9px; "
		"padding: 1px 8px; font-size: 10px; font-family: monospace;"));
	hdrRow->addWidget(m_statusPill);

	hdrRow->addStretch(1);

	// Smart Mutate Controls
	auto* mutateBtn = new QPushButton(tr("⚡ Mutate"), hdrBox);
	mutateBtn->setFixedHeight(22);
	mutateBtn->setToolTip(tr("Smart Mutate: generate a musically guardrailed patch variation"));
	mutateBtn->setStyleSheet(QStringLiteral(
		"QPushButton { background: #3b230a; color: #fde68a; border: 1px solid #d97706; border-radius: 4px; padding: 1px 8px; font-weight: bold; }"
		"QPushButton:hover { background: #52300e; color: #fffbeb; border-color: #f59e0b; }"));
	connect(mutateBtn, &QPushButton::clicked, this, [this]() {
		if (!m_inst) { return; }
		static constexpr float kAmts[3] = {0.25f, 0.55f, 0.85f};
		const int idx = m_mutateAmtCombo ? std::clamp(m_mutateAmtCombo->currentIndex(), 0, 2) : 1;
		m_inst->smartMutate(kAmts[idx]);
		syncFromModels();
	});
	hdrRow->addWidget(mutateBtn);

	m_mutateAmtCombo = new QComboBox(hdrBox);
	configureComboNoScroll(m_mutateAmtCombo);
	m_mutateAmtCombo->addItems({tr("Subtle"), tr("Balanced"), tr("Wild")});
	m_mutateAmtCombo->setCurrentIndex(1);
	m_mutateAmtCombo->setFixedWidth(74);
	hdrRow->addWidget(m_mutateAmtCombo);

	m_revertBtn = new QPushButton(tr("↩ Revert"), hdrBox);
	m_revertBtn->setFixedHeight(22);
	m_revertBtn->setEnabled(false);
	m_revertBtn->setToolTip(tr("Revert last Smart Mutate"));
	connect(m_revertBtn, &QPushButton::clicked, this, [this]() {
		if (m_inst && m_inst->revertMutation()) { syncFromModels(); }
	});
	hdrRow->addWidget(m_revertBtn);

	auto* micBtn = new QPushButton(tr("Forge Mic"), hdrBox);
	micBtn->setFixedHeight(22);
	micBtn->setToolTip(tr("Capture live Mixer IN audio into OSC A wavetable"));
	connect(micBtn, &QPushButton::clicked, this, [this]() {
		if (m_inst)
		{
			m_inst->captureFromLiveInput(0);
			syncFromModels();
		}
	});
	hdrRow->addWidget(micBtn);

	auto* shapesBtn = new QPushButton(tr("Shapes ▾"), hdrBox);
	shapesBtn->setFixedHeight(22);
	shapesBtn->setToolTip(tr("Load bundled OpenLoops waveform shapes or custom .wav/.flac into OSC A"));
	connect(shapesBtn, &QPushButton::clicked, this, [this, shapesBtn]() {
		openBundledShapesMenu(0, shapesBtn);
	});
	hdrRow->addWidget(shapesBtn);

	root->addWidget(hdrBox);

	// =========================================================================
	// 2. Upper Deck: OSC A | OSC B | 2D MORPH PAD
	// =========================================================================
	auto* upperRow = new QHBoxLayout();
	upperRow->setSpacing(6);

	auto buildOscCard = [&](int slot, const QString& titleTxt, const QColor& accent,
		QComboBox*& bankCombo, QComboBox*& warpCombo, WaveForgeWaterfallWidget*& waterfall) {
		auto* card = new QFrame(this);
		card->setObjectName(QStringLiteral("WFCard"));
		auto* lay = new QVBoxLayout(card);
		lay->setContentsMargins(7, 5, 7, 5);
		lay->setSpacing(4);

		auto* topRow = new QHBoxLayout();
		topRow->setSpacing(4);
		auto* lbl = new QLabel(titleTxt, card);
		lbl->setStyleSheet(QStringLiteral("color: %1; font-size: 10px; font-weight: bold; letter-spacing: 0.6px;")
			.arg(accent.name()));
		topRow->addWidget(lbl);

		bankCombo = new QComboBox(card);
		configureComboNoScroll(bankCombo);
		bankCombo->addItems(WaveForgeInstrument::factoryBankNames());
		bankCombo->addItem(tr("Custom / Forged"));
		bankCombo->setMinimumWidth(104);
		connect(bankCombo, qOverload<int>(&QComboBox::activated), this, [this, slot](int idx) {
			if (!m_inst) { return; }
			if (idx == WaveForgeInstrument::kFactoryBankCount) { openWavFileDialog(slot); }
			else { m_inst->selectFactoryBank(slot, idx); }
		});
		topRow->addWidget(bankCombo, 1);

		warpCombo = new QComboBox(card);
		configureComboNoScroll(warpCombo);
		if (slot == 0)
		{
			warpCombo->addItems({tr("No Warp"), tr("PWM"), tr("Bend"), tr("Sync"), tr("Fold"), tr("Formant"), tr("FM B→A"), tr("RM B→A")});
		}
		else
		{
			warpCombo->addItems({tr("No Warp"), tr("PWM"), tr("Bend"), tr("Sync"), tr("Fold"), tr("Formant")});
		}
		warpCombo->setFixedWidth(74);
		connect(warpCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this, slot](int idx) {
			if (!m_inst) { return; }
			if (slot == 0) { m_inst->oscAWarpModeModel().setValue(idx); }
			else { m_inst->oscBWarpModeModel().setValue(idx); }
		});
		topRow->addWidget(warpCombo);
		lay->addLayout(topRow);

		waterfall = new WaveForgeWaterfallWidget(inst, slot, accent, card);
		lay->addWidget(waterfall);

		auto* knobRow = new QHBoxLayout();
		knobRow->setSpacing(3);
		if (slot == 0)
		{
			makeKnob(card, knobRow, inst->oscAPosModel(), tr("POS"), QString());
			makeKnob(card, knobRow, inst->oscAWarpAmtModel(), tr("WARP"), QString());
			makeKnob(card, knobRow, inst->oscAUnisonModel(), tr("UNI"), QStringLiteral(" v"));
			makeKnob(card, knobRow, inst->oscADetuneModel(), tr("DETUNE"), QString());
			makeKnob(card, knobRow, inst->oscALevelModel(), tr("LEVEL"), QString());
		}
		else
		{
			makeKnob(card, knobRow, inst->oscBPosModel(), tr("POS"), QString());
			makeKnob(card, knobRow, inst->oscBWarpAmtModel(), tr("WARP"), QString());
			makeKnob(card, knobRow, inst->oscBOctaveModel(), tr("OCT"), QString());
			makeKnob(card, knobRow, inst->oscBDetuneModel(), tr("DETUNE"), QString());
			makeKnob(card, knobRow, inst->oscBLevelModel(), tr("LEVEL"), QString());
		}
		lay->addLayout(knobRow);
		return card;
	};

	upperRow->addWidget(buildOscCard(0, tr("OSC A"), QColor(56, 189, 248), m_bankACombo, m_warpACombo, m_waterfallA), 5);
	upperRow->addWidget(buildOscCard(1, tr("OSC B"), QColor(16, 185, 129), m_bankBCombo, m_warpBCombo, m_waterfallB), 5);

	// 2D Morph Pad Card
	auto* morphCard = new QFrame(this);
	morphCard->setObjectName(QStringLiteral("WFCard"));
	auto* morphLay = new QVBoxLayout(morphCard);
	morphLay->setContentsMargins(7, 5, 7, 5);
	morphLay->setSpacing(4);

	auto* morphHdr = new QHBoxLayout();
	morphHdr->setSpacing(4);
	auto* morphLbl = new QLabel(tr("2D MORPH"), morphCard);
	morphLbl->setStyleSheet(QStringLiteral("color: #f59e0b; font-size: 10px; font-weight: bold; letter-spacing: 0.6px;"));
	morphHdr->addWidget(morphLbl);

	m_morphModeCombo = new QComboBox(morphCard);
	configureComboNoScroll(m_morphModeCombo);
	m_morphModeCombo->addItems({tr("4-Corner"), tr("Wave A×B"), tr("Warp×Flt")});
	connect(m_morphModeCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
		if (m_inst) { m_inst->morphModeModel().setValue(idx); }
		if (m_morphPad) { m_morphPad->update(); }
	});
	morphHdr->addWidget(m_morphModeCombo, 1);
	morphLay->addLayout(morphHdr);

	m_morphPad = new WaveForgeMorphPadWidget(inst, morphCard);
	morphLay->addWidget(m_morphPad);

	auto* morphKnobRow = new QHBoxLayout();
	morphKnobRow->setSpacing(6);
	morphKnobRow->addStretch(1);
	makeKnob(morphCard, morphKnobRow, inst->morphXModel(), tr("MORPH X"), QString());
	makeKnob(morphCard, morphKnobRow, inst->morphYModel(), tr("MORPH Y"), QString());
	morphKnobRow->addStretch(1);
	morphLay->addLayout(morphKnobRow);

	upperRow->addWidget(morphCard, 4);

	root->addLayout(upperRow);

	// =========================================================================
	// 3. Lower Deck: Left (Filter / Env / Sub) | Right (8-Step Wave Sequencer)
	// =========================================================================
	auto* lowerRow = new QHBoxLayout();
	lowerRow->setSpacing(6);

	// Left Card: Tabbed ZDF Filter+Amp / ModEnv+Sub
	auto* filterCard = new QFrame(this);
	filterCard->setObjectName(QStringLiteral("WFCard"));
	auto* filterLay = new QVBoxLayout(filterCard);
	filterLay->setContentsMargins(7, 5, 7, 6);
	filterLay->setSpacing(6);

	auto* fltHdr = new QHBoxLayout();
	fltHdr->setSpacing(5);

	m_tabFilterBtn = new QPushButton(tr("FILTER && AMP"), filterCard);
	m_tabFilterBtn->setCheckable(true);
	m_tabFilterBtn->setChecked(true);
	m_tabFilterBtn->setFixedHeight(20);
	fltHdr->addWidget(m_tabFilterBtn);

	m_tabModBtn = new QPushButton(tr("MOD && SUB"), filterCard);
	m_tabModBtn->setCheckable(true);
	m_tabModBtn->setFixedHeight(20);
	fltHdr->addWidget(m_tabModBtn);

	fltHdr->addStretch(1);

	m_filterModeCombo = new QComboBox(filterCard);
	configureComboNoScroll(m_filterModeCombo);
	m_filterModeCombo->addItems({tr("LP 12"), tr("LP 24"), tr("HP 12"), tr("HP 24"), tr("BP 12"), tr("Notch"), tr("Formant")});
	m_filterModeCombo->setFixedWidth(78);
	connect(m_filterModeCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
		if (m_inst) { m_inst->filterModeModel().setValue(idx); }
	});
	fltHdr->addWidget(m_filterModeCombo);

	m_subOctCombo = new QComboBox(filterCard);
	configureComboNoScroll(m_subOctCombo);
	m_subOctCombo->addItems({tr("Sub -2 Oct"), tr("Sub -1 Oct")});
	m_subOctCombo->setFixedWidth(84);
	m_subOctCombo->setVisible(false);
	connect(m_subOctCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
		if (m_inst) { m_inst->subOctaveModel().setValue(idx == 0 ? -2 : -1); }
	});
	fltHdr->addWidget(m_subOctCombo);
	filterLay->addLayout(fltHdr);

	m_lowerLeftStack = new QStackedWidget(filterCard);
	m_lowerLeftStack->setObjectName(QStringLiteral("WFBox"));

	// Page 0: ZDF Filter + Amp Envelope
	auto* pageFlt = new QWidget(m_lowerLeftStack);
	pageFlt->setObjectName(QStringLiteral("WFBox"));
	auto* fltKnobs = new QHBoxLayout(pageFlt);
	fltKnobs->setContentsMargins(0, 6, 0, 2);
	fltKnobs->setSpacing(4);
	makeKnob(pageFlt, fltKnobs, inst->filterCutoffModel(), tr("CUTOFF"), QStringLiteral(" Hz"));
	makeKnob(pageFlt, fltKnobs, inst->filterResModel(), tr("RES"), QString());
	makeKnob(pageFlt, fltKnobs, inst->filterDriveModel(), tr("DRIVE"), QStringLiteral(" dB"));
	makeKnob(pageFlt, fltKnobs, inst->filterEnvAmtModel(), tr("F-ENV"), QString());
	makeKnob(pageFlt, fltKnobs, inst->ampAttackModel(), tr("ATK"), QStringLiteral(" s"));
	makeKnob(pageFlt, fltKnobs, inst->ampSustainModel(), tr("SUS"), QString());
	makeKnob(pageFlt, fltKnobs, inst->ampReleaseModel(), tr("REL"), QStringLiteral(" s"));
	m_lowerLeftStack->addWidget(pageFlt);

	// Page 1: Sub / Noise / Mod Envelope / Master Output
	auto* pageMod = new QWidget(m_lowerLeftStack);
	pageMod->setObjectName(QStringLiteral("WFBox"));
	auto* modKnobs = new QHBoxLayout(pageMod);
	modKnobs->setContentsMargins(0, 6, 0, 2);
	modKnobs->setSpacing(4);
	makeKnob(pageMod, modKnobs, inst->subLevelModel(), tr("SUB"), QString());
	makeKnob(pageMod, modKnobs, inst->noiseLevelModel(), tr("NOISE"), QString());
	makeKnob(pageMod, modKnobs, inst->modAttackModel(), tr("M-ATK"), QStringLiteral(" s"));
	makeKnob(pageMod, modKnobs, inst->modDecayModel(), tr("M-DEC"), QStringLiteral(" s"));
	makeKnob(pageMod, modKnobs, inst->modSustainModel(), tr("M-SUS"), QString());
	makeKnob(pageMod, modKnobs, inst->modToPosAModel(), tr("M→POS"), QString());
	makeKnob(pageMod, modKnobs, inst->masterGainModel(), tr("OUT"), QStringLiteral(" dB"));
	m_lowerLeftStack->addWidget(pageMod);

	connect(m_tabFilterBtn, &QPushButton::clicked, this, [this]() {
		m_tabFilterBtn->setChecked(true);
		m_tabModBtn->setChecked(false);
		m_lowerLeftStack->setCurrentIndex(0);
		m_filterModeCombo->setVisible(true);
		m_subOctCombo->setVisible(false);
	});
	connect(m_tabModBtn, &QPushButton::clicked, this, [this]() {
		m_tabFilterBtn->setChecked(false);
		m_tabModBtn->setChecked(true);
		m_lowerLeftStack->setCurrentIndex(1);
		m_filterModeCombo->setVisible(false);
		m_subOctCombo->setVisible(true);
	});

	filterLay->addWidget(m_lowerLeftStack);
	lowerRow->addWidget(filterCard, 11);

	// Right Card: 8-Step Tempo-Synced Wave Sequencer
	auto* seqCard = new QFrame(this);
	seqCard->setObjectName(QStringLiteral("WFCard"));
	auto* seqLay = new QVBoxLayout(seqCard);
	seqLay->setContentsMargins(7, 5, 7, 5);
	seqLay->setSpacing(4);

	auto* seqHdr = new QHBoxLayout();
	seqHdr->setSpacing(4);

	auto* seqLbl = new QLabel(tr("WAVE SEQ"), seqCard);
	seqLbl->setStyleSheet(QStringLiteral("color: #38bdf8; font-size: 10px; font-weight: bold; letter-spacing: 0.6px;"));
	seqHdr->addWidget(seqLbl);

	m_seqOnBtn = new QPushButton(tr("ON"), seqCard);
	m_seqOnBtn->setCheckable(true);
	m_seqOnBtn->setFixedSize(36, 20);
	connect(m_seqOnBtn, &QPushButton::toggled, this, [this](bool on) {
		if (m_inst) { m_inst->wseqEnabledModel().setValue(on); }
		if (m_seqWidget) { m_seqWidget->update(); }
	});
	seqHdr->addWidget(m_seqOnBtn);

	m_seqRateCombo = new QComboBox(seqCard);
	configureComboNoScroll(m_seqRateCombo);
	m_seqRateCombo->addItems({"1/1", "1/2", "1/4", "1/8", "1/8T", "1/16", "1/32"});
	m_seqRateCombo->setFixedWidth(54);
	connect(m_seqRateCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
		if (m_inst) { m_inst->wseqRateModel().setValue(idx); }
	});
	seqHdr->addWidget(m_seqRateCombo);

	m_seqStepsCombo = new QComboBox(seqCard);
	configureComboNoScroll(m_seqStepsCombo);
	m_seqStepsCombo->addItems({tr("4 Stp"), tr("6 Stp"), tr("8 Stp")});
	m_seqStepsCombo->setFixedWidth(58);
	connect(m_seqStepsCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
		if (!m_inst) { return; }
		static constexpr int kMap[3] = {4, 6, 8};
		m_inst->wseqStepsModel().setValue(kMap[std::clamp(idx, 0, 2)]);
		if (m_seqWidget) { m_seqWidget->update(); }
	});
	seqHdr->addWidget(m_seqStepsCombo);

	m_seqTargetCombo = new QComboBox(seqCard);
	configureComboNoScroll(m_seqTargetCombo);
	m_seqTargetCombo->addItems({tr("A+B Pos"), tr("A Pos"), tr("Morph X"), tr("Cutoff")});
	connect(m_seqTargetCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
		if (m_inst) { m_inst->wseqTargetModel().setValue(idx); }
	});
	seqHdr->addWidget(m_seqTargetCombo, 1);
	seqLay->addLayout(seqHdr);

	auto* seqBody = new QHBoxLayout();
	seqBody->setSpacing(6);
	m_seqWidget = new WaveForgeWaveSeqWidget(inst, seqCard);
	seqBody->addWidget(m_seqWidget, 1);

	auto* glideCol = new QVBoxLayout();
	glideCol->setContentsMargins(0, 12, 0, 0);
	glideCol->setSpacing(0);
	auto* glideRow = new QHBoxLayout();
	makeKnob(seqCard, glideRow, inst->wseqGlideModel(), tr("GLIDE"), QString());
	glideCol->addLayout(glideRow);
	glideCol->addStretch(1);
	seqBody->addLayout(glideCol);

	seqLay->addLayout(seqBody);
	lowerRow->addWidget(seqCard, 9);

	root->addLayout(lowerRow);

	if (m_inst)
	{
		connect(m_inst, &WaveForgeInstrument::wavetableChanged, this, &WaveForgeView::syncFromModels);
		connect(m_inst, &WaveForgeInstrument::patchMutated, this, &WaveForgeView::syncFromModels);
	}
	syncFromModels();

	m_timer.setInterval(33);
	connect(&m_timer, &QTimer::timeout, this, &WaveForgeView::updateTelemetry);
	m_timer.start();
}

WaveForgeView::~WaveForgeView()
{
	m_timer.stop();
}

void WaveForgeView::modelChanged()
{
	m_inst = castModel<WaveForgeInstrument>();
	syncFromModels();
}

void WaveForgeView::openWavFileDialog(int oscSlot)
{
	if (!m_inst) { return; }
	const QString file = QFileDialog::getOpenFileName(
		this,
		tr("Forge Wavetable from Audio File"),
		QString(),
		tr("Audio Files (*.wav *.flac *.ogg);;All Files (*)"));
	if (!file.isEmpty())
	{
		m_inst->loadWavetableFile(oscSlot, file);
		syncFromModels();
	}
}

void WaveForgeView::openBundledShapesMenu(int oscSlot, QWidget* anchor)
{
	if (!m_inst || !anchor) { return; }
	QMenu menu(this);
	QAction* browseAct = menu.addAction(tr("Import Custom .wav / .flac..."));
	connect(browseAct, &QAction::triggered, this, [this, oscSlot]() { openWavFileDialog(oscSlot); });
	menu.addSeparator();

	const QStringList paths = WaveForgeInstrument::bundledShapePaths();
	if (paths.isEmpty())
	{
		QAction* none = menu.addAction(tr("(No bundled shapes found)"));
		none->setEnabled(false);
	}
	else
	{
		for (int i = 0; i < std::min<int>(24, static_cast<int>(paths.size())); ++i)
		{
			const QString p = paths[i];
			QAction* act = menu.addAction(QFileInfo(p).completeBaseName());
			connect(act, &QAction::triggered, this, [this, oscSlot, p]() {
				if (m_inst)
				{
					m_inst->loadWavetableFile(oscSlot, p);
					syncFromModels();
				}
			});
		}
	}
	menu.exec(anchor->mapToGlobal(QPoint(0, anchor->height())));
}

void WaveForgeView::syncFromModels()
{
	if (!m_inst) { return; }

	auto syncCombo = [](QComboBox* cb, int val) {
		if (!cb) { return; }
		QSignalBlocker b(cb);
		cb->setCurrentIndex(std::clamp(val, 0, std::max(0, cb->count() - 1)));
	};

	syncCombo(m_bankACombo, m_inst->oscABankModel().value());
	syncCombo(m_warpACombo, m_inst->oscAWarpModeModel().value());
	syncCombo(m_bankBCombo, m_inst->oscBBankModel().value());
	syncCombo(m_warpBCombo, m_inst->oscBWarpModeModel().value());
	syncCombo(m_morphModeCombo, m_inst->morphModeModel().value());
	syncCombo(m_filterModeCombo, m_inst->filterModeModel().value());
	syncCombo(m_subOctCombo, m_inst->subOctaveModel().value() <= -2 ? 0 : 1);
	syncCombo(m_seqRateCombo, m_inst->wseqRateModel().value());
	syncCombo(m_seqTargetCombo, m_inst->wseqTargetModel().value());

	if (m_seqStepsCombo)
	{
		const int st = m_inst->wseqStepsModel().value();
		syncCombo(m_seqStepsCombo, (st <= 4) ? 0 : ((st <= 6) ? 1 : 2));
	}
	if (m_seqOnBtn)
	{
		QSignalBlocker b(m_seqOnBtn);
		m_seqOnBtn->setChecked(m_inst->wseqEnabledModel().value());
	}
	if (m_revertBtn)
	{
		m_revertBtn->setEnabled(m_inst->canRevertMutation());
	}
	if (m_waterfallA) { m_waterfallA->update(); }
	if (m_waterfallB) { m_waterfallB->update(); }
	if (m_morphPad) { m_morphPad->update(); }
	if (m_seqWidget) { m_seqWidget->update(); }
}

void WaveForgeView::updateTelemetry()
{
	if (!m_inst) { return; }
	if (m_waterfallA) { m_waterfallA->update(); }
	if (m_waterfallB) { m_waterfallB->update(); }
	if (m_morphPad) { m_morphPad->update(); }
	if (m_seqWidget) { m_seqWidget->update(); }

	const int voices = m_inst->dsp().activeVoices();
	const float peak = m_inst->dsp().outputPeak();
	const int styleId = (voices > 0) ? 1 : 0;

	if (m_statusPill)
	{
		if (styleId != m_lastPillStyle)
		{
			m_lastPillStyle = styleId;
			m_statusPill->setStyleSheet(styleId == 1
				? QStringLiteral(
					"background: #064e3b; color: #a7f3d0; border: 1px solid #10b981; border-radius: 9px; "
					"padding: 1px 8px; font-size: 10px; font-family: monospace;")
				: QStringLiteral(
					"background: #0f172a; color: #94a3b8; border: 1px solid #334155; border-radius: 9px; "
					"padding: 1px 8px; font-size: 10px; font-family: monospace;"));
		}
		const int db = (peak > 1e-4f) ? static_cast<int>(std::lround(20.0f * std::log10(peak))) : -60;
		m_statusPill->setText(voices > 0
			? QStringLiteral("VOICES: %1 · %2 dB").arg(voices).arg(db)
			: QStringLiteral("VOICES: 0"));
	}
}

} // namespace lmms::gui
