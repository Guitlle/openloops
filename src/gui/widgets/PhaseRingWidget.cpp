/*
 * PhaseRingWidget.cpp - Circular phase-ring centerpiece widget for Loop Deck cards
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

#include "PhaseRingWidget.h"

#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace lmms::gui
{

namespace
{

QColor colorForState(LoopTransportState st)
{
	switch (st)
	{
		case LoopTransportState::Playing: return QColor(QStringLiteral("#10B981"));      // Emerald
		case LoopTransportState::Recording:
		case LoopTransportState::ArmedRecord: return QColor(QStringLiteral("#EF4444"));  // Crimson
		case LoopTransportState::Overdubbing: return QColor(QStringLiteral("#F59E0B"));  // Amber
		case LoopTransportState::Muted: return QColor(QStringLiteral("#64748B"));        // Slate (phase still spinning)
		case LoopTransportState::Stopped: return QColor(QStringLiteral("#475569"));      // Dim steel
		case LoopTransportState::Empty:
		default: return QColor(QStringLiteral("#334155"));
	}
}

QString labelForState(const LoopSlotTelemetry& tel)
{
	switch (tel.state)
	{
		case LoopTransportState::Empty: return QStringLiteral("● REC");
		case LoopTransportState::ArmedRecord: return QStringLiteral("ARMED");
		case LoopTransportState::Recording: return QStringLiteral("● REC");
		case LoopTransportState::Playing: return QStringLiteral("▶ PLAY");
		case LoopTransportState::Overdubbing:
			return QStringLiteral("● OVD L%1").arg(tel.layerCount);
		case LoopTransportState::Muted: return QStringLiteral("MUTE");
		case LoopTransportState::Stopped: return QStringLiteral("■ STOP");
	}
	return QString();
}

QString shortPendingText(LoopPendingAction act, float beatsUntil)
{
	const QString bStr = (beatsUntil >= 0.05f)
		? QStringLiteral(" >%1b").arg(beatsUntil, 0, 'f', beatsUntil < 1.0f ? 1 : 0)
		: QString();
	switch (act)
	{
		case LoopPendingAction::Record: return QStringLiteral("REC") + bStr;
		case LoopPendingAction::FinishRecord: return QStringLiteral("PLAY") + bStr;
		case LoopPendingAction::Overdub: return QStringLiteral("OVD") + bStr;
		case LoopPendingAction::FinishOverdub: return QStringLiteral("DONE") + bStr;
		case LoopPendingAction::Mute: return QStringLiteral("MUTE") + bStr;
		case LoopPendingAction::Unmute:
		case LoopPendingAction::Play: return QStringLiteral("PLAY") + bStr;
		case LoopPendingAction::Stop: return QStringLiteral("STOP") + bStr;
		case LoopPendingAction::CommitRetroCycle: return QStringLiteral("RETRO T") + bStr;
		case LoopPendingAction::None:
		default: return QString();
	}
}

} // namespace

PhaseRingWidget::PhaseRingWidget(QWidget* parent)
	: QWidget(parent)
{
	setCursor(Qt::PointingHandCursor);
	setToolTip(tr("Click to Record / Play / Overdub · Shift+Drag to rotate phase · Right-click for quick actions"));
	setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
	setFixedSize(126, 126);
}

void PhaseRingWidget::setLoopKind(LoopKind kind)
{
	if (m_kind != kind)
	{
		m_kind = kind;
		update();
	}
}

void PhaseRingWidget::setStepsPerCycle(int steps)
{
	const int clamped = std::clamp(steps, 2, 64);
	if (m_steps != clamped)
	{
		m_steps = clamped;
		update();
	}
}

void PhaseRingWidget::setAudioOverview(const std::array<float, 64>& overview)
{
	m_overview = overview;
	update();
}

void PhaseRingWidget::updateTelemetry(const LoopSlotTelemetry& tel)
{
	m_tel = tel;
	m_pulsePhase = std::fmod(m_pulsePhase + 0.14f, 6.2831853f);
	update();
}

void PhaseRingWidget::setRingDiameter(int px)
{
	const int clamped = std::clamp(px, 108, 260);
	if (m_diameter != clamped)
	{
		m_diameter = clamped;
		setFixedSize(m_diameter, m_diameter);
		updateGeometry();
		update();
	}
}

void PhaseRingWidget::paintEvent(QPaintEvent*)
{
	QPainter p(this);
	p.setRenderHint(QPainter::Antialiasing, true);

	const qreal side = std::min(width(), height());
	const QPointF center(width() * 0.5, height() * 0.5);
	const qreal outerR = side * 0.44;
	const qreal ringStroke = std::max<qreal>(5.5, side * 0.055);
	const QColor accent = colorForState(m_tel.state);

	// 1. Subtle pending quantized outer halo
	if (m_tel.pending != LoopPendingAction::None)
	{
		const float pulse = 0.5f + 0.5f * std::sin(m_pulsePhase);
		QColor haloColor = (m_tel.pending == LoopPendingAction::CommitRetroCycle)
			? QColor(168, 85, 247, static_cast<int>(100 + 140 * pulse))
			: ((m_tel.pending == LoopPendingAction::Record || m_tel.pending == LoopPendingAction::Overdub)
				? QColor(245, 158, 11, static_cast<int>(90 + 130 * pulse))
				: QColor(56, 189, 248, static_cast<int>(90 + 130 * pulse)));
		QPen haloPen(haloColor, 2.2, Qt::DashLine, Qt::RoundCap);
		p.setPen(haloPen);
		p.setBrush(Qt::NoBrush);
		const qreal hr = outerR + 4.5;
		p.drawEllipse(center, hr, hr);
	}

	// 2. Center dial background
	QRadialGradient bgGrad(center, outerR);
	QColor innerTint = accent;
	innerTint.setAlpha(m_hovered ? 42 : 24);
	bgGrad.setColorAt(0.0, m_tel.state == LoopTransportState::Empty ? QColor(24, 30, 40) : innerTint.darker(220));
	bgGrad.setColorAt(1.0, QColor(15, 20, 28));
	p.setPen(QPen(m_hovered ? accent.lighter(120) : QColor(36, 48, 66), 1.2));
	p.setBrush(bgGrad);
	p.drawEllipse(center, outerR - ringStroke * 0.5, outerR - ringStroke * 0.5);

	// 3. Base circular ring groove
	const QRectF arcRect(center.x() - outerR, center.y() - outerR, outerR * 2.0, outerR * 2.0);
	p.setPen(QPen(QColor(34, 44, 60), ringStroke, Qt::SolidLine, Qt::RoundCap));
	p.setBrush(Qt::NoBrush);
	p.drawEllipse(arcRect);

	// 4. Inner visual: radial audio waveform OR polymetric MIDI step wheel (rotated by phaseOffsetFrac)
	const double offFrac = std::clamp<double>(m_tel.phaseOffsetFrac, 0.0, 1.0);
	if (m_kind == LoopKind::Audio && m_tel.layerCount > 0)
	{
		const qreal waveBaseR = outerR - ringStroke - 7.5;
		QColor waveCol = accent;
		waveCol.setAlpha(m_tel.state == LoopTransportState::Muted ? 70 : 145);
		p.setPen(QPen(waveCol, 1.4, Qt::SolidLine, Qt::RoundCap));
		const int binShift = static_cast<int>(std::lround(offFrac * 64.0)) % 64;
		for (int i = 0; i < 64; ++i)
		{
			const int srcBin = (i + binShift) % 64;
			const double angle = (static_cast<double>(i) / 64.0) * 2.0 * std::numbers::pi - std::numbers::pi * 0.5;
			const qreal amp = std::clamp<qreal>(m_overview[static_cast<size_t>(srcBin)], 0.05, 1.0) * 8.5;
			const QPointF p0(center.x() + std::cos(angle) * (waveBaseR - amp * 0.45),
				center.y() + std::sin(angle) * (waveBaseR - amp * 0.45));
			const QPointF p1(center.x() + std::cos(angle) * (waveBaseR + amp * 0.55),
				center.y() + std::sin(angle) * (waveBaseR + amp * 0.55));
			p.drawLine(p0, p1);
		}
	}
	else if (m_kind == LoopKind::Midi)
	{
		const int spokes = std::clamp(m_steps, 2, 32);
		const int activeSpoke = static_cast<int>(std::floor(m_tel.phase * static_cast<float>(spokes))) % spokes;
		const qreal rIn = outerR - ringStroke - 9.0;
		const qreal rOut = outerR - ringStroke - 3.0;
		for (int i = 0; i < spokes; ++i)
		{
			const double angle = (static_cast<double>(i) / static_cast<double>(spokes)) * 2.0 * std::numbers::pi - std::numbers::pi * 0.5;
			const bool isDownbeat = (i == 0);
			const bool isCurrent = (i == activeSpoke) && (m_tel.state == LoopTransportState::Playing || m_tel.state == LoopTransportState::Overdubbing);
			QColor tickCol = isCurrent ? QColor(248, 250, 252)
				: (isDownbeat ? accent.lighter(130) : QColor(71, 85, 105));
			p.setPen(QPen(tickCol, isCurrent ? 2.2 : (isDownbeat ? 1.8 : 1.1), Qt::SolidLine, Qt::RoundCap));
			p.drawLine(
				QPointF(center.x() + std::cos(angle) * rIn, center.y() + std::sin(angle) * rIn),
				QPointF(center.x() + std::cos(angle) * rOut, center.y() + std::sin(angle) * rOut));
		}
	}

	// Visual original-start indicator tick when phase has been slipped/rotated
	if (offFrac > 0.002 && offFrac < 0.998 && m_tel.layerCount > 0)
	{
		const double slipAngle = ((1.0 - offFrac) * 2.0 * std::numbers::pi) - std::numbers::pi * 0.5;
		const qreal rIn = outerR - ringStroke - 11.0;
		const qreal rOut = outerR - ringStroke - 1.5;
		p.setPen(QPen(QColor(56, 189, 248), 2.0, Qt::SolidLine, Qt::RoundCap));
		p.drawLine(
			QPointF(center.x() + std::cos(slipAngle) * rIn, center.y() + std::sin(slipAngle) * rIn),
			QPointF(center.x() + std::cos(slipAngle) * rOut, center.y() + std::sin(slipAngle) * rOut));
	}

	// 5. Swept Phase Progress Arc (0.0 -> 1.0 clockwise from 12 o'clock)
	const bool showArc = (m_tel.state != LoopTransportState::Empty && m_tel.state != LoopTransportState::Stopped);
	if (showArc)
	{
		const float clampedPhase = std::clamp(m_tel.phase, 0.0f, 1.0f);
		const int startAngle16 = 90 * 16;
		const int spanAngle16 = -static_cast<int>(std::lround(clampedPhase * 360.0f * 16.0f));
		QPen arcPen(accent, ringStroke, Qt::SolidLine, Qt::RoundCap);
		p.setPen(arcPen);
		p.drawArc(arcRect, startAngle16, spanAngle16);

		// Playhead dot on the ring tip
		const double headRad = (static_cast<double>(clampedPhase) * 2.0 * std::numbers::pi) - std::numbers::pi * 0.5;
		const QPointF headPt(center.x() + std::cos(headRad) * outerR, center.y() + std::sin(headRad) * outerR);
		p.setPen(Qt::NoPen);
		p.setBrush(QColor(248, 250, 252));
		p.drawEllipse(headPt, 2.8, 2.8);
	}

	// 6. Subtle peak meter glow ring in center
	if (m_tel.peakLevel > 0.02f && m_tel.state != LoopTransportState::Muted)
	{
		const qreal peakR = outerR * 0.42 + std::clamp<qreal>(m_tel.peakLevel, 0.0, 1.0) * 6.0;
		QColor glow = accent;
		glow.setAlpha(static_cast<int>(35 + 75 * std::clamp(m_tel.peakLevel, 0.0f, 1.0f)));
		p.setPen(QPen(glow, 1.5));
		p.setBrush(Qt::NoBrush);
		p.drawEllipse(center, peakR, peakR);
	}

	// 7. Center state text & pending quantized countdown
	const int mainPx = std::clamp(static_cast<int>(std::lround(side * 0.09)), 11, 18);
	const int subPx = std::clamp(static_cast<int>(std::lround(side * 0.072)), 9, 14);
	QFont mainFont = font();
	mainFont.setPixelSize(mainPx);
	mainFont.setBold(true);
	p.setFont(mainFont);
	p.setPen(m_tel.state == LoopTransportState::Empty ? QColor(148, 163, 184) : QColor(241, 245, 249));
	const QString primaryTxt = labelForState(m_tel);
	const QRectF textBox(center.x() - outerR * 0.78, center.y() - mainPx * 1.15, outerR * 1.56, mainPx * 1.45);
	p.drawText(textBox, Qt::AlignCenter, primaryTxt);

	QFont subFont = font();
	subFont.setPixelSize(subPx);
	subFont.setBold(m_tel.pending != LoopPendingAction::None);
	p.setFont(subFont);
	if (m_tel.pending != LoopPendingAction::None)
	{
		p.setPen(QColor(125, 211, 252));
		const QRectF subBox(center.x() - outerR * 0.78, center.y() + 4.0, outerR * 1.56, subPx * 1.5);
		p.drawText(subBox, Qt::AlignCenter, shortPendingText(m_tel.pending, m_tel.beatsUntilPending));
	}
	else if (m_tel.layerCount > 0)
	{
		p.setPen(QColor(148, 163, 184));
		const QRectF subBox(center.x() - outerR * 0.78, center.y() + 4.0, outerR * 1.56, subPx * 1.5);
		const int totalBars = std::max(1, static_cast<int>(std::lround(m_tel.lengthBeats / 4.0)));
		if (showArc && totalBars > 1)
		{
			const float audibleFrac = std::fmod(m_tel.phase + m_tel.phaseOffsetFrac, 1.0f);
			const int curBar = std::clamp(
				static_cast<int>(std::floor((audibleFrac < 0.0f ? audibleFrac + 1.0f : audibleFrac) * totalBars)) + 1,
				1,
				totalBars);
			p.drawText(subBox, Qt::AlignCenter,
				tr("B%1/%2 · %3L").arg(curBar).arg(totalBars).arg(m_tel.layerCount));
		}
		else
		{
			p.drawText(subBox, Qt::AlignCenter,
				tr("%1L").arg(m_tel.layerCount));
		}
	}
}

double PhaseRingWidget::angleToPhaseFrac(const QPointF& pos) const noexcept
{
	const double dx = pos.x() - width() * 0.5;
	const double dy = pos.y() - height() * 0.5;
	double rad = std::atan2(dy, dx) + std::numbers::pi * 0.5;
	if (rad < 0.0) { rad += 2.0 * std::numbers::pi; }
	return std::clamp(rad / (2.0 * std::numbers::pi), 0.0, 1.0);
}

void PhaseRingWidget::mousePressEvent(QMouseEvent* event)
{
	if (event->button() == Qt::LeftButton)
	{
		if ((event->modifiers() & Qt::ShiftModifier) && m_tel.layerCount > 0)
		{
			m_draggingPhase = true;
			m_dragStartAngleFrac = angleToPhaseFrac(event->position());
			m_dragStartOffsetFrac = static_cast<double>(m_tel.phaseOffsetFrac);
			setCursor(Qt::ClosedHandCursor);
			event->accept();
			return;
		}
		emit primaryClicked();
		event->accept();
		return;
	}
	if (event->button() == Qt::RightButton)
	{
		emit contextMenuRequested(event->globalPosition().toPoint());
		event->accept();
		return;
	}
	QWidget::mousePressEvent(event);
}

void PhaseRingWidget::mouseMoveEvent(QMouseEvent* event)
{
	if (m_draggingPhase)
	{
		const double curFrac = angleToPhaseFrac(event->position());
		double delta = m_dragStartAngleFrac - curFrac;
		double nextOff = std::fmod(m_dragStartOffsetFrac + delta, 1.0);
		if (nextOff < 0.0) { nextOff += 1.0; }
		emit phaseOffsetDragged(nextOff);
		event->accept();
		return;
	}
	QWidget::mouseMoveEvent(event);
}

void PhaseRingWidget::mouseReleaseEvent(QMouseEvent* event)
{
	if (m_draggingPhase && event->button() == Qt::LeftButton)
	{
		m_draggingPhase = false;
		setCursor(Qt::PointingHandCursor);
		event->accept();
		return;
	}
	QWidget::mouseReleaseEvent(event);
}

void PhaseRingWidget::enterEvent(QEnterEvent* event)
{
	m_hovered = true;
	update();
	QWidget::enterEvent(event);
}

void PhaseRingWidget::leaveEvent(QEvent* event)
{
	m_hovered = false;
	update();
	QWidget::leaveEvent(event);
}

} // namespace lmms::gui
