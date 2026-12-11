/*
 * FlowRibbonWidget.cpp - Live scrolling Audio + MIDI idea stream with bar selection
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

#include "FlowRibbonWidget.h"

#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>

#include <algorithm>
#include <cmath>

namespace lmms::gui
{

FlowRibbonWidget::FlowRibbonWidget(QWidget* parent)
	: QWidget(parent)
{
	setMinimumHeight(74);
	setMaximumHeight(88);
	setMouseTracking(true);
	setCursor(Qt::IBeamCursor);
	setToolTip(tr("Live Audio + MIDI Flow — click-drag across bars to select an idea and extract it as a loop (Shift = beat snap, double-click = select 4 bars)"));
}

void FlowRibbonWidget::setWindowBars(double bars)
{
	m_windowBars = std::clamp(bars, 2.0, 16.0);
	update();
}

void FlowRibbonWidget::updateLiveData(
	std::vector<float> audioPeaks,
	std::vector<FlowMidiNote> midiNotes,
	double windowEndBeat,
	int beatsPerBar)
{
	if (m_frozen) { return; }
	m_audioPeaks = std::move(audioPeaks);
	m_midiNotes = std::move(midiNotes);
	m_windowEndBeat = windowEndBeat;
	m_beatsPerBar = std::max(1, beatsPerBar);
	update();
}

std::vector<float> FlowRibbonWidget::computePeaksFromFrames(const std::vector<SampleFrame>& frames, size_t numBins)
{
	std::vector<float> peaks(numBins, 0.0f);
	if (frames.empty() || numBins == 0) { return peaks; }

	const size_t total = frames.size();
	const double perBin = static_cast<double>(total) / static_cast<double>(numBins);
	const size_t stride = std::max<size_t>(1, static_cast<size_t>(perBin / 64.0));

	for (size_t b = 0; b < numBins; ++b)
	{
		const size_t s0 = static_cast<size_t>(static_cast<double>(b) * perBin);
		const size_t s1 = std::min(total, static_cast<size_t>(static_cast<double>(b + 1) * perBin));
		float pk = 0.0f;
		for (size_t i = s0; i < s1; i += stride)
		{
			pk = std::max(pk, std::max(std::abs(frames[i][0]), std::abs(frames[i][1])));
		}
		peaks[b] = std::min(1.0f, pk);
	}
	return peaks;
}

void FlowRibbonWidget::setFrozenSnapshot(const FlowSnapshot& snap)
{
	m_frozen = true;
	m_frozenSnapshot = snap;
	m_beatsPerBar = std::max(1, snap.beatsPerBar);
	m_windowEndBeat = snap.windowEndBeat;
	if (snap.valid())
	{
		m_windowBars = std::clamp(snap.windowBeats() / static_cast<double>(m_beatsPerBar), 1.0, 16.0);
	}
	m_audioPeaks = computePeaksFromFrames(snap.audioFrames, 256);
	m_midiNotes = snap.midiNotes;
	update();
}

void FlowRibbonWidget::unfreeze()
{
	m_frozen = false;
	m_frozenSnapshot = FlowSnapshot{};
	clearSelection();
	update();
}

void FlowRibbonWidget::setSelectionBeats(double startBeat, double endBeat)
{
	const double w0 = windowStartBeat();
	const double w1 = m_windowEndBeat;
	double a = std::clamp(std::min(startBeat, endBeat), w0, w1);
	double b = std::clamp(std::max(startBeat, endBeat), w0, w1);
	if (b - a < 0.25)
	{
		clearSelection();
		return;
	}
	m_hasSelection = true;
	m_selStartBeat = a;
	m_selEndBeat = b;
	emit selectionChanged(true, m_selStartBeat, m_selEndBeat);
	update();
}

void FlowRibbonWidget::clearSelection()
{
	const bool had = m_hasSelection;
	m_hasSelection = false;
	m_selStartBeat = 0.0;
	m_selEndBeat = 0.0;
	if (had)
	{
		emit selectionChanged(false, 0.0, 0.0);
	}
	update();
}

double FlowRibbonWidget::windowBeats() const noexcept
{
	return std::max(1.0, m_windowBars * static_cast<double>(std::max(1, m_beatsPerBar)));
}

double FlowRibbonWidget::windowStartBeat() const noexcept
{
	return m_windowEndBeat - windowBeats();
}

double FlowRibbonWidget::xToBeat(double x) const noexcept
{
	const double w = std::max(1.0, static_cast<double>(width() - 2));
	const double norm = std::clamp((x - 1.0) / w, 0.0, 1.0);
	return windowStartBeat() + norm * windowBeats();
}

double FlowRibbonWidget::beatToX(double beat) const noexcept
{
	const double w = std::max(1.0, static_cast<double>(width() - 2));
	const double norm = (beat - windowStartBeat()) / windowBeats();
	return 1.0 + norm * w;
}

double FlowRibbonWidget::snapBeat(double beat, bool fineBeatSnap) const noexcept
{
	const double step = fineBeatSnap ? 1.0 : static_cast<double>(std::max(1, m_beatsPerBar));
	const double snapped = std::round(beat / step) * step;
	return std::clamp(snapped, windowStartBeat(), m_windowEndBeat);
}

void FlowRibbonWidget::paintEvent(QPaintEvent*)
{
	QPainter p(this);
	p.setRenderHint(QPainter::Antialiasing, true);

	const QRectF r = rect().adjusted(0.5, 0.5, -0.5, -0.5);
	const double headerH = 16.0;
	const QRectF waveRect(r.left() + 1.0, r.top() + headerH, r.width() - 2.0, r.height() - headerH - 1.0);
	const double midY = waveRect.center().y();

	// 1. Dark studio lane container
	QPainterPath bgPath;
	bgPath.addRoundedRect(r, 5.0, 5.0);
	p.fillPath(bgPath, m_frozen ? QColor(14, 22, 34) : QColor(11, 15, 23));
	p.setPen(QPen(m_frozen ? QColor(56, 189, 248, 170) : QColor(36, 48, 68), 1.0));
	p.drawPath(bgPath);

	// Header strip subtle tint
	p.fillRect(QRectF(r.left() + 1.0, r.top() + 1.0, r.width() - 2.0, headerH - 1.0), QColor(18, 24, 36, 190));

	// Centerline
	p.setPen(QPen(QColor(30, 41, 59), 1.0));
	p.drawLine(QPointF(waveRect.left(), midY), QPointF(waveRect.right(), midY));

	// 2. Bar & beat gridlines aligned to masterBeat
	const double wStart = windowStartBeat();
	const double wEnd = m_windowEndBeat;
	const int bpb = std::max(1, m_beatsPerBar);

	QFont gridFont = font();
	gridFont.setPixelSize(9);
	gridFont.setBold(true);
	p.setFont(gridFont);

	const int64_t firstBeat = static_cast<int64_t>(std::floor(wStart));
	const int64_t lastBeat = static_cast<int64_t>(std::ceil(wEnd));
	for (int64_t b = firstBeat; b <= lastBeat; ++b)
	{
		const double bd = static_cast<double>(b);
		if (bd < wStart || bd > wEnd) { continue; }
		const double x = beatToX(bd);
		const bool isBar = (((b % bpb) + bpb) % bpb) == 0;
		if (isBar)
		{
			p.setPen(QPen(QColor(46, 62, 88), 1.0));
			p.drawLine(QPointF(x, r.top() + 1.0), QPointF(x, r.bottom() - 1.0));
			const int64_t barNum = static_cast<int64_t>(std::floor(bd / static_cast<double>(bpb))) + 1;
			if (barNum >= 1 && x < r.right() - 28.0)
			{
				p.setPen(QColor(115, 138, 168));
				p.drawText(QRectF(x + 3.0, r.top() + 1.0, 44.0, headerH - 1.0),
					Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("B%1").arg(barNum));
			}
		}
		else if (m_windowBars <= 8.0)
		{
			p.setPen(QPen(QColor(24, 33, 49), 1.0, Qt::DotLine));
			p.drawLine(QPointF(x, waveRect.top()), QPointF(x, waveRect.bottom()));
		}
	}

	// 3. Mirrored live audio waveform bars
	bool anySignal = false;
	if (!m_audioPeaks.empty())
	{
		const size_t n = m_audioPeaks.size();
		const double binW = waveRect.width() / static_cast<double>(n);
		const double maxHalfH = (waveRect.height() * 0.45);
		const QColor waveCol = m_frozen ? QColor(56, 189, 248, 200) : QColor(16, 185, 129, 210);
		p.setPen(Qt::NoPen);
		p.setBrush(waveCol);
		for (size_t i = 0; i < n; ++i)
		{
			const float pk = std::clamp(m_audioPeaks[i], 0.0f, 1.0f);
			if (pk < 0.004f) { continue; }
			anySignal = true;
			const double hh = std::max(1.5, std::pow(static_cast<double>(pk), 0.72) * maxHalfH);
			const double bx = waveRect.left() + static_cast<double>(i) * binW;
			p.drawRect(QRectF(bx, midY - hh, std::max(1.2, binW - 0.4), hh * 2.0));
		}
	}

	// 4. MIDI note flow overlay (pitch-mapped amber capsules)
	if (!m_midiNotes.empty())
	{
		const double noteH = 4.0;
		for (const auto& fn : m_midiNotes)
		{
			if (fn.endBeat <= wStart || fn.startBeat >= wEnd) { continue; }
			anySignal = true;
			const double x0 = beatToX(std::max(wStart, fn.startBeat));
			const double x1 = beatToX(std::min(wEnd, fn.endBeat));
			const double pitchNorm = std::clamp((static_cast<double>(fn.key) - 36.0) / 60.0, 0.0, 1.0);
			const double ny = waveRect.bottom() - 4.0 - pitchNorm * (waveRect.height() - 8.0 - noteH);
			const QRectF nr(x0, ny, std::max(3.0, x1 - x0), noteH);
			p.setBrush(QColor(245, 158, 11, 225));
			p.setPen(QPen(QColor(253, 230, 138, 190), 0.8));
			p.drawRoundedRect(nr, 1.5, 1.5);
		}
	}

	// 5. Empty hint text when nothing has flowed in yet
	if (!anySignal && !m_hasSelection)
	{
		QFont hintFont = font();
		hintFont.setPixelSize(10);
		p.setFont(hintFont);
		p.setPen(QColor(100, 116, 139, 190));
		p.drawText(waveRect, Qt::AlignCenter,
			tr("Play audio or MIDI — drag across any bars to extract a loop"));
	}

	// 6. Active selection overlay with trim handles & bar-length pill
	if (hasSelection())
	{
		const double sx0 = std::clamp(beatToX(m_selStartBeat), waveRect.left(), waveRect.right());
		const double sx1 = std::clamp(beatToX(m_selEndBeat), waveRect.left(), waveRect.right());
		const QRectF selRect(sx0, r.top() + 1.0, std::max(4.0, sx1 - sx0), r.height() - 2.0);

		p.fillRect(selRect, QColor(56, 189, 248, 46));
		p.setBrush(Qt::NoBrush);
		p.setPen(QPen(QColor(56, 189, 248), 1.6));
		p.drawRect(selRect.adjusted(0.5, 0.5, -0.5, -0.5));

		// Left & right trim grips
		p.fillRect(QRectF(sx0, waveRect.top() + 8.0, 4.0, waveRect.height() - 16.0), QColor(125, 211, 252));
		p.fillRect(QRectF(std::max(sx0, sx1 - 4.0), waveRect.top() + 8.0, 4.0, waveRect.height() - 16.0), QColor(125, 211, 252));

		const double selBeats = m_selEndBeat - m_selStartBeat;
		const double selBars = selBeats / static_cast<double>(bpb);
		const QString selText = (std::abs(selBars - std::round(selBars)) < 0.05 && selBars >= 1.0)
			? (static_cast<int>(std::lround(selBars)) == 1
				? tr("1 Bar")
				: tr("%1 Bars").arg(static_cast<int>(std::lround(selBars))))
			: tr("%1 Beats").arg(selBeats, 0, 'f', 1);

		QFont pillFont = font();
		pillFont.setPixelSize(10);
		pillFont.setBold(true);
		p.setFont(pillFont);
		const QFontMetrics fm(pillFont);
		const double pw = fm.horizontalAdvance(selText) + 14.0;
		const double ph = 18.0;
		const QRectF pillRect(
			std::clamp(selRect.center().x() - pw * 0.5, r.left() + 4.0, r.right() - pw - 4.0),
			waveRect.top() + 4.0,
			pw, ph);
		p.setBrush(QColor(12, 74, 110, 230));
		p.setPen(QPen(QColor(56, 189, 248), 1.0));
		p.drawRoundedRect(pillRect, 4.0, 4.0);
		p.setPen(QColor(224, 242, 254));
		p.drawText(pillRect, Qt::AlignCenter, selText);
	}

	// 7. Right-edge NOW playhead indicator
	const QColor nowCol = m_frozen ? QColor(56, 189, 248) : QColor(52, 211, 153);
	p.setPen(QPen(nowCol, 2.0));
	p.drawLine(QPointF(r.right() - 1.5, r.top() + 1.0), QPointF(r.right() - 1.5, r.bottom() - 1.0));

	QFont tagFont = font();
	tagFont.setPixelSize(9);
	tagFont.setBold(true);
	p.setFont(tagFont);
	p.setPen(nowCol);
	p.drawText(QRectF(r.right() - 56.0, r.top() + 1.0, 52.0, headerH - 1.0),
		Qt::AlignRight | Qt::AlignVCenter, m_frozen ? tr("FROZEN") : tr("NOW ▸"));
}

void FlowRibbonWidget::mousePressEvent(QMouseEvent* event)
{
	if (event->button() != Qt::LeftButton)
	{
		QWidget::mousePressEvent(event);
		return;
	}

	if (!m_frozen)
	{
		emit freezeRequested();
	}

	const bool fine = (event->modifiers() & Qt::ShiftModifier) != 0;
	const double mx = event->position().x();
	const double hitBeat = xToBeat(mx);

	if (hasSelection())
	{
		const double sx0 = beatToX(m_selStartBeat);
		const double sx1 = beatToX(m_selEndBeat);
		constexpr double kHandlePx = 9.0;
		if (std::abs(mx - sx0) <= kHandlePx)
		{
			m_dragMode = DragMode::ResizeLeft;
			m_dragOrigStart = m_selStartBeat;
			m_dragOrigEnd = m_selEndBeat;
			return;
		}
		if (std::abs(mx - sx1) <= kHandlePx)
		{
			m_dragMode = DragMode::ResizeRight;
			m_dragOrigStart = m_selStartBeat;
			m_dragOrigEnd = m_selEndBeat;
			return;
		}
		if (mx > sx0 + kHandlePx && mx < sx1 - kHandlePx)
		{
			m_dragMode = DragMode::MoveSelection;
			m_dragAnchorBeat = hitBeat;
			m_dragOrigStart = m_selStartBeat;
			m_dragOrigEnd = m_selEndBeat;
			return;
		}
	}

	m_dragMode = DragMode::NewSelection;
	m_dragAnchorBeat = snapBeat(hitBeat, fine);
	m_hasSelection = false;
	update();
}

void FlowRibbonWidget::mouseMoveEvent(QMouseEvent* event)
{
	const double mx = event->position().x();
	if (m_dragMode == DragMode::None)
	{
		if (hasSelection())
		{
			const double sx0 = beatToX(m_selStartBeat);
			const double sx1 = beatToX(m_selEndBeat);
			if (std::abs(mx - sx0) <= 9.0 || std::abs(mx - sx1) <= 9.0)
			{
				setCursor(Qt::SizeHorCursor);
			}
			else if (mx > sx0 && mx < sx1)
			{
				setCursor(Qt::OpenHandCursor);
			}
			else
			{
				setCursor(Qt::IBeamCursor);
			}
		}
		else
		{
			setCursor(Qt::IBeamCursor);
		}
		return;
	}

	const bool fine = (event->modifiers() & Qt::ShiftModifier) != 0;
	const double step = fine ? 1.0 : static_cast<double>(std::max(1, m_beatsPerBar));
	const double curBeat = xToBeat(mx);

	if (m_dragMode == DragMode::NewSelection)
	{
		const double snapped = snapBeat(curBeat, fine);
		double a = std::min(m_dragAnchorBeat, snapped);
		double b = std::max(m_dragAnchorBeat, snapped);
		if (b - a < step * 0.5)
		{
			b = std::min(m_windowEndBeat, a + step);
			if (b - a < step * 0.5) { a = std::max(windowStartBeat(), b - step); }
		}
		setSelectionBeats(a, b);
	}
	else if (m_dragMode == DragMode::ResizeLeft)
	{
		const double snapped = snapBeat(curBeat, fine);
		const double a = std::min(snapped, m_dragOrigEnd - step);
		setSelectionBeats(std::max(windowStartBeat(), a), m_dragOrigEnd);
	}
	else if (m_dragMode == DragMode::ResizeRight)
	{
		const double snapped = snapBeat(curBeat, fine);
		const double b = std::max(snapped, m_dragOrigStart + step);
		setSelectionBeats(m_dragOrigStart, std::min(m_windowEndBeat, b));
	}
	else if (m_dragMode == DragMode::MoveSelection)
	{
		const double len = m_dragOrigEnd - m_dragOrigStart;
		const double rawDelta = curBeat - m_dragAnchorBeat;
		const double snappedDelta = std::round(rawDelta / step) * step;
		double a = std::clamp(m_dragOrigStart + snappedDelta, windowStartBeat(), m_windowEndBeat - len);
		setSelectionBeats(a, a + len);
	}
}

void FlowRibbonWidget::mouseReleaseEvent(QMouseEvent* event)
{
	if (event->button() == Qt::LeftButton && m_dragMode != DragMode::None)
	{
		m_dragMode = DragMode::None;
		setCursor(Qt::IBeamCursor);
	}
	QWidget::mouseReleaseEvent(event);
}

void FlowRibbonWidget::mouseDoubleClickEvent(QMouseEvent* event)
{
	if (event->button() != Qt::LeftButton)
	{
		QWidget::mouseDoubleClickEvent(event);
		return;
	}
	if (!m_frozen)
	{
		emit freezeRequested();
	}
	const double bpb = static_cast<double>(std::max(1, m_beatsPerBar));
	const double clickBeat = xToBeat(event->position().x());
	const double endBarBeat = std::clamp(std::ceil(clickBeat / bpb) * bpb, windowStartBeat() + bpb, m_windowEndBeat);
	const double desiredBeats = std::min(4.0 * bpb, windowBeats());
	const double startBeat = std::max(windowStartBeat(), endBarBeat - desiredBeats);
	setSelectionBeats(startBeat, endBarBeat);
}

} // namespace lmms::gui
