/*
 * FlowRibbonWidget.cpp - Live scrolling Audio + MIDI idea stream with bar/step selection,
 *                        frozen zoom/pan (up to 64 bars), and live looping preview playhead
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

#include <QKeyEvent>
#include <QMouseEvent>
#include <QNativeGestureEvent>
#include <QPainter>
#include <QPainterPath>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>

#include "AudioEngine.h"
#include "AudioRecorder.h"
#include "Engine.h"

namespace lmms::gui
{

FlowRibbonWidget::FlowRibbonWidget(QWidget* parent)
	: QWidget(parent)
{
	setMinimumHeight(76);
	setMaximumHeight(104);
	setMouseTracking(true);
	setFocusPolicy(Qt::ClickFocus);
	setCursor(Qt::IBeamCursor);
	setToolTip(tr("Live Audio + MIDI Flow — drag to select, Space to preview, wheel/pinch to zoom, Shift+wheel or minimap to scrub"));
}

void FlowRibbonWidget::setWindowBars(double bars)
{
	m_windowBars = std::clamp(bars, 2.0, 800.0);
	if (m_frozen && m_frozenSnapshot.valid())
	{
		const double bpb = static_cast<double>(std::max(1, m_beatsPerBar));
		const double fullStart = m_frozenSnapshot.windowStartBeat;
		const double fullEnd = m_frozenSnapshot.windowEndBeat;
		const double targetSpan = std::min(fullEnd - fullStart, m_windowBars * bpb);
		const double center = 0.5 * (m_viewStartBeat + m_viewEndBeat);
		double s0 = std::clamp(center - targetSpan * 0.5, fullStart, std::max(fullStart, fullEnd - targetSpan));
		m_viewStartBeat = s0;
		m_viewEndBeat = std::min(fullEnd, s0 + targetSpan);
		recomputeFrozenViewPeaks();
	}
	update();
}

void FlowRibbonWidget::setSnapMode(FlowSnapMode mode)
{
	m_snapMode = mode;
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
	rebuildPackedTags();
	update();
}

void FlowRibbonWidget::setTagSpans(std::vector<FlowTagSpan> spans, int64_t windowStartFrame, int64_t windowEndFrame)
{
	if (m_frozen) { return; }
	m_tagSpans = std::move(spans);
	m_tagWinStartFrame = windowStartFrame;
	m_tagWinEndFrame = windowEndFrame;
	rebuildPackedTags();
	update();
}

void FlowRibbonWidget::rebuildPackedTags()
{
	m_packedTags.clear();
	m_packedTagRows = 0;

	const auto& spans = m_frozen ? m_frozenSnapshot.tagSpans : m_tagSpans;
	const int64_t fStart = m_frozen ? m_frozenSnapshot.retroStartWritePos : m_tagWinStartFrame;
	const int64_t fEnd = m_frozen ? m_frozenSnapshot.retroEndWritePos : m_tagWinEndFrame;
	if (!spans.empty() && fEnd > fStart)
	{
		const double fullStart = fullStartBeat();
		const double fullSpan = std::max(1.0, fullEndBeat() - fullStart);
		const double frameSpan = static_cast<double>(fEnd - fStart);

		std::vector<FlowTagSpan> sortedSpans = spans;
		std::sort(sortedSpans.begin(), sortedSpans.end(), [](const FlowTagSpan& a, const FlowTagSpan& b) {
			if (a.startRetroFrame != b.startRetroFrame) { return a.startRetroFrame < b.startRetroFrame; }
			return a.endRetroFrame > b.endRetroFrame;
		});

		constexpr int kMaxTagRows = 3;
		std::array<double, kMaxTagRows> rowEndBeat{};
		rowEndBeat.fill(-1e12);

		for (const auto& sp : sortedSpans)
		{
			const int64_t spStart = static_cast<int64_t>(sp.startRetroFrame);
			const int64_t spEnd = static_cast<int64_t>(sp.endRetroFrame);
			if (spEnd <= fStart || spStart >= fEnd) { continue; }
			const double n0 = std::clamp(static_cast<double>(spStart - fStart) / frameSpan, 0.0, 1.0);
			const double n1 = std::clamp(static_cast<double>(spEnd - fStart) / frameSpan, 0.0, 1.0);
			if (n1 <= n0 + 1e-4) { continue; }

			PackedTag pt;
			pt.span = sp;
			pt.startBeat = fullStart + n0 * fullSpan;
			pt.endBeat = fullStart + n1 * fullSpan;

			int assignedRow = -1;
			for (int r = 0; r < kMaxTagRows; ++r)
			{
				if (pt.startBeat >= rowEndBeat[static_cast<size_t>(r)] - 0.02)
				{
					assignedRow = r;
					break;
				}
			}
			if (assignedRow < 0) { assignedRow = kMaxTagRows - 1; }
			pt.row = assignedRow;
			rowEndBeat[static_cast<size_t>(assignedRow)] = std::max(rowEndBeat[static_cast<size_t>(assignedRow)], pt.endBeat);
			m_packedTagRows = std::max(m_packedTagRows, assignedRow + 1);
			m_packedTags.push_back(std::move(pt));
		}
	}

	const int desiredMinH = 76 + m_packedTagRows * 14;
	const int desiredMaxH = 92 + m_packedTagRows * 14;
	if (minimumHeight() != desiredMinH || maximumHeight() != desiredMaxH)
	{
		setMinimumHeight(desiredMinH);
		setMaximumHeight(desiredMaxH);
		updateGeometry();
	}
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

void FlowRibbonWidget::recomputeFrozenViewPeaks()
{
	if (!m_frozen || !m_frozenSnapshot.valid())
	{
		m_audioPeaks.clear();
		return;
	}
	const double fullSpan = m_frozenSnapshot.windowBeats();
	if (fullSpan <= 1e-6)
	{
		m_audioPeaks.clear();
		return;
	}
	const double n0 = std::clamp((m_viewStartBeat - m_frozenSnapshot.windowStartBeat) / fullSpan, 0.0, 1.0);
	const double n1 = std::clamp((m_viewEndBeat - m_frozenSnapshot.windowStartBeat) / fullSpan, 0.0, 1.0);

	constexpr size_t kBins = 320;
	if (!m_frozenSnapshot.audioFrames.empty())
	{
		const size_t total = m_frozenSnapshot.audioFrames.size();
		const size_t f0 = std::min(total, static_cast<size_t>(std::llround(n0 * static_cast<double>(total))));
		const size_t f1 = std::min(total, static_cast<size_t>(std::llround(n1 * static_cast<double>(total))));
		m_audioPeaks.assign(kBins, 0.0f);
		if (f1 <= f0) { return; }

		const size_t sliceLen = f1 - f0;
		const double perBin = static_cast<double>(sliceLen) / static_cast<double>(kBins);
		const size_t stride = std::max<size_t>(1, static_cast<size_t>(perBin / 64.0));
		const auto& frames = m_frozenSnapshot.audioFrames;
		for (size_t b = 0; b < kBins; ++b)
		{
			const size_t s0 = f0 + static_cast<size_t>(static_cast<double>(b) * perBin);
			const size_t s1 = std::min(f1, f0 + static_cast<size_t>(static_cast<double>(b + 1) * perBin));
			float pk = 0.0f;
			for (size_t i = s0; i < s1; i += stride)
			{
				pk = std::max(pk, std::max(std::abs(frames[i][0]), std::abs(frames[i][1])));
			}
			m_audioPeaks[b] = std::min(1.0f, pk);
		}
		return;
	}

	// Lightweight snapshot path: lock-free O(kBins) peak lookup straight from AudioRecorder's peak cache
	if (m_frozenSnapshot.retroEndWritePos > m_frozenSnapshot.retroStartWritePos)
	{
		if (AudioRecorder* rec = Engine::audioEngine() ? Engine::audioEngine()->audioRecorder() : nullptr)
		{
			const double winFrames = static_cast<double>(
				m_frozenSnapshot.retroEndWritePos - m_frozenSnapshot.retroStartWritePos);
			const int64_t f0 = m_frozenSnapshot.retroStartWritePos
				+ static_cast<int64_t>(std::llround(n0 * winFrames));
			const int64_t f1 = m_frozenSnapshot.retroStartWritePos
				+ static_cast<int64_t>(std::llround(n1 * winFrames));
			if (rec->computeRetrospectivePeaksRange(m_audioPeaks, kBins, f0, f1))
			{
				return;
			}
		}
	}

	// Fallback: slice cached overviewPeaks
	if (!m_frozenSnapshot.overviewPeaks.empty())
	{
		const auto& ov = m_frozenSnapshot.overviewPeaks;
		const size_t total = ov.size();
		const size_t b0 = std::min(total, static_cast<size_t>(std::llround(n0 * static_cast<double>(total))));
		const size_t b1 = std::min(total, static_cast<size_t>(std::llround(n1 * static_cast<double>(total))));
		m_audioPeaks.assign(kBins, 0.0f);
		if (b1 > b0)
		{
			const double step = static_cast<double>(b1 - b0) / static_cast<double>(kBins);
			for (size_t i = 0; i < kBins; ++i)
			{
				const size_t idx = std::min(total - 1, b0 + static_cast<size_t>(static_cast<double>(i) * step));
				m_audioPeaks[i] = ov[idx];
			}
		}
		return;
	}

	m_audioPeaks.clear();
}

void FlowRibbonWidget::setFrozenSnapshot(const FlowSnapshot& snap)
{
	const double prevLiveBars = std::clamp(m_windowBars, 4.0, 64.0);
	m_frozen = true;
	m_frozenSnapshot = snap;
	m_beatsPerBar = std::max(1, snap.beatsPerBar);
	m_windowEndBeat = snap.windowEndBeat;
	if (snap.valid())
	{
		const double snapBars = snap.windowBeats() / static_cast<double>(m_beatsPerBar);
		m_windowBars = std::clamp(snapBars, 1.0, 800.0);
		// Start zoomed comfortably to the recent live window (e.g. 16-32 bars) while minimap spans full 20+ min
		const double initViewBeats = std::min(snap.windowBeats(), prevLiveBars * static_cast<double>(m_beatsPerBar));
		m_viewEndBeat = snap.windowEndBeat;
		m_viewStartBeat = std::max(snap.windowStartBeat, snap.windowEndBeat - initViewBeats);
	}
	else
	{
		m_viewStartBeat = m_windowEndBeat - m_windowBars * static_cast<double>(m_beatsPerBar);
		m_viewEndBeat = m_windowEndBeat;
	}
	m_midiNotes = snap.midiNotes;
	recomputeFrozenViewPeaks();
	rebuildPackedTags();
	update();
}

void FlowRibbonWidget::unfreeze()
{
	m_frozen = false;
	m_frozenSnapshot = FlowSnapshot{};
	m_previewActive = false;
	m_previewPhase = 0.0f;
	m_selectedTagStateId = 0;
	clearSelection();
	rebuildPackedTags();
	update();
}

void FlowRibbonWidget::setPreviewPlayhead(bool active, float phase)
{
	const bool changed = (m_previewActive != active) || (active && std::abs(m_previewPhase - phase) > 0.002f);
	m_previewActive = active;
	m_previewPhase = std::clamp(phase, 0.0f, 1.0f);
	if (changed) { update(); }
}

void FlowRibbonWidget::setSelectionBeats(double startBeat, double endBeat)
{
	const double w0 = fullStartBeat();
	const double w1 = fullEndBeat();
	double a = std::clamp(std::min(startBeat, endBeat), w0, w1);
	double b = std::clamp(std::max(startBeat, endBeat), w0, w1);
	if (b - a < 0.24)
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
	m_selectedTagStateId = 0;
	if (had)
	{
		emit selectionChanged(false, 0.0, 0.0);
	}
	update();
}

double FlowRibbonWidget::fullStartBeat() const noexcept
{
	if (m_frozen && m_frozenSnapshot.valid()) { return m_frozenSnapshot.windowStartBeat; }
	return m_windowEndBeat - std::max(1.0, m_windowBars * static_cast<double>(std::max(1, m_beatsPerBar)));
}

double FlowRibbonWidget::fullEndBeat() const noexcept
{
	if (m_frozen && m_frozenSnapshot.valid()) { return m_frozenSnapshot.windowEndBeat; }
	return m_windowEndBeat;
}

double FlowRibbonWidget::viewStartBeat() const noexcept
{
	if (m_frozen && m_frozenSnapshot.valid()) { return m_viewStartBeat; }
	return fullStartBeat();
}

double FlowRibbonWidget::viewEndBeat() const noexcept
{
	if (m_frozen && m_frozenSnapshot.valid()) { return m_viewEndBeat; }
	return fullEndBeat();
}

double FlowRibbonWidget::viewBeats() const noexcept
{
	return std::max(1.0, viewEndBeat() - viewStartBeat());
}

double FlowRibbonWidget::xToBeat(double x) const noexcept
{
	const double w = std::max(1.0, static_cast<double>(width() - 2));
	const double norm = std::clamp((x - 1.0) / w, 0.0, 1.0);
	return viewStartBeat() + norm * viewBeats();
}

double FlowRibbonWidget::beatToX(double beat) const noexcept
{
	const double w = std::max(1.0, static_cast<double>(width() - 2));
	const double norm = (beat - viewStartBeat()) / viewBeats();
	return 1.0 + norm * w;
}

double FlowRibbonWidget::snapStepBeats(bool shiftMod) const noexcept
{
	const double bpb = static_cast<double>(std::max(1, m_beatsPerBar));
	if (shiftMod)
	{
		// Shift gives one level finer (Bar->Beat, Beat->1/16, fine->Free)
		switch (m_snapMode)
		{
			case FlowSnapMode::Bar: return 1.0;
			case FlowSnapMode::Beat: return 0.25;
			default: return 0.0;
		}
	}
	switch (m_snapMode)
	{
		case FlowSnapMode::Bar: return bpb;
		case FlowSnapMode::Beat: return 1.0;
		case FlowSnapMode::Eighth: return 0.5;
		case FlowSnapMode::Sixteenth: return 0.25;
		case FlowSnapMode::Free:
		default: return 0.0;
	}
}

double FlowRibbonWidget::snapBeat(double beat, bool shiftMod) const noexcept
{
	const double step = snapStepBeats(shiftMod);
	const double snapped = (step > 1e-6) ? (std::round(beat / step) * step) : beat;
	return std::clamp(snapped, fullStartBeat(), fullEndBeat());
}

void FlowRibbonWidget::paintEvent(QPaintEvent*)
{
	QPainter p(this);
	p.setRenderHint(QPainter::Antialiasing, true);

	const QRectF r = rect().adjusted(0.5, 0.5, -0.5, -0.5);
	const double headerH = 16.0;
	constexpr double kTagRowH = 14.0;
	const double tagBandH = static_cast<double>(m_packedTagRows) * kTagRowH;
	const QRectF waveRect(
		r.left() + 1.0,
		r.top() + headerH + tagBandH,
		r.width() - 2.0,
		std::max(28.0, r.height() - headerH - tagBandH - kMinimapHeight - 3.0));
	const double midY = waveRect.center().y();

	// 1. Dark studio lane container
	QPainterPath bgPath;
	bgPath.addRoundedRect(r, 5.0, 5.0);
	p.fillPath(bgPath, m_frozen ? QColor(14, 22, 34) : QColor(11, 15, 23));
	p.setPen(QPen(m_frozen ? QColor(56, 189, 248, 170) : QColor(36, 48, 68), 1.0));
	p.drawPath(bgPath);

	// Header strip subtle tint
	p.fillRect(QRectF(r.left() + 1.0, r.top() + 1.0, r.width() - 2.0, headerH - 1.0), QColor(18, 24, 36, 190));

	// Optional intact Song/State tag micro-rows band (0 rows when none, auto-packed up to 3 rows)
	if (m_packedTagRows > 0)
	{
		p.fillRect(QRectF(r.left() + 1.0, r.top() + headerH, r.width() - 2.0, tagBandH), QColor(13, 19, 30, 225));
		p.setPen(QPen(QColor(30, 41, 59, 180), 1.0));
		p.drawLine(QPointF(r.left() + 1.0, r.top() + headerH + tagBandH), QPointF(r.right() - 1.0, r.top() + headerH + tagBandH));
	}

	// Centerline
	p.setPen(QPen(QColor(30, 41, 59), 1.0));
	p.drawLine(QPointF(waveRect.left(), midY), QPointF(waveRect.right(), midY));

	// 2. Bar & beat gridlines aligned to masterBeat
	const double wStart = viewStartBeat();
	const double wEnd = viewEndBeat();
	const int bpb = std::max(1, m_beatsPerBar);
	const double visBars = (wEnd - wStart) / static_cast<double>(bpb);
	const int labelEveryBars = (visBars > 36.0) ? 4 : ((visBars > 18.0) ? 2 : 1);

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
			const int64_t barNum = static_cast<int64_t>(std::floor(bd / static_cast<double>(bpb))) + 1;
			const bool majorBar = (barNum >= 1 && ((barNum - 1) % labelEveryBars) == 0);
			p.setPen(QPen(majorBar ? QColor(50, 68, 96) : QColor(28, 39, 58), 1.0));
			p.drawLine(QPointF(x, r.top() + 1.0), QPointF(x, r.bottom() - 1.0));
			if (majorBar && x < r.right() - 48.0)
			{
				p.setPen(QColor(115, 138, 168));
				p.drawText(QRectF(x + 3.0, r.top() + 1.0, 44.0, headerH - 1.0),
					Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("B%1").arg(barNum));
			}
		}
		else if (visBars <= 10.0)
		{
			p.setPen(QPen(QColor(24, 33, 49), 1.0, Qt::DotLine));
			p.drawLine(QPointF(x, waveRect.top()), QPointF(x, waveRect.bottom()));
		}
	}

	// 2b. Intact Song / LoopState section tag spans (auto-packed micro-rows)
	if (!m_packedTags.empty())
	{
		QFont spanFont = font();
		spanFont.setPixelSize(9);
		spanFont.setBold(true);
		p.setFont(spanFont);
		const QFontMetrics fm(spanFont);

		for (const auto& pt : m_packedTags)
		{
			if (pt.endBeat <= wStart || pt.startBeat >= wEnd) { continue; }
			const double tx0 = std::clamp(beatToX(pt.startBeat), r.left() + 2.0, r.right() - 2.0);
			const double tx1 = std::clamp(beatToX(pt.endBeat), r.left() + 2.0, r.right() - 2.0);
			if (tx1 - tx0 < 4.0) { continue; }

			const double ty = r.top() + headerH + static_cast<double>(pt.row) * kTagRowH + 1.0;
			const QRectF tagRect(tx0 + 0.5, ty, std::max(4.0, tx1 - tx0 - 1.0), kTagRowH - 2.0);
			const bool isSelectedTag = hasSelection()
				&& m_selectedTagStateId != 0
				&& m_selectedTagStateId == pt.span.stateId
				&& std::abs(m_selStartBeat - pt.startBeat) < 0.05
				&& std::abs(m_selEndBeat - pt.endBeat) < 0.05;

			QColor baseCol = pt.span.color.isValid() ? pt.span.color : QColor(56, 189, 248);
			QColor fillCol = baseCol;
			fillCol.setAlpha(isSelectedTag ? 105 : 58);
			QColor borderCol = baseCol;
			borderCol.setAlpha(isSelectedTag ? 245 : 175);

			p.setBrush(fillCol);
			p.setPen(QPen(borderCol, isSelectedTag ? 1.2 : 0.8));
			p.drawRoundedRect(tagRect, 2.5, 2.5);

			// Crisp left accent bar
			p.setPen(Qt::NoPen);
			p.setBrush(baseCol);
			p.drawRoundedRect(QRectF(tagRect.left(), tagRect.top(), 2.5, tagRect.height()), 1.0, 1.0);

			if (tagRect.width() > 20.0)
			{
				const QString label = pt.span.stateName.isEmpty() ? tr("State") : pt.span.stateName;
				const QString elided = fm.elidedText(label, Qt::ElideRight, static_cast<int>(tagRect.width() - 8.0));
				p.setPen(isSelectedTag ? QColor(248, 250, 252) : QColor(226, 232, 240));
				p.drawText(tagRect.adjusted(5.0, 0.0, -3.0, 0.0), Qt::AlignLeft | Qt::AlignVCenter, elided);
			}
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
			tr("Play audio or MIDI — drag across bars to select, Space to preview, then extract"));
	}

	// 6. Active selection overlay with trim handles, bar-length pill & live preview playhead
	if (hasSelection() && m_selEndBeat > wStart && m_selStartBeat < wEnd)
	{
		const double sx0 = std::clamp(beatToX(m_selStartBeat), waveRect.left(), waveRect.right());
		const double sx1 = std::clamp(beatToX(m_selEndBeat), waveRect.left(), waveRect.right());
		const QRectF selRect(sx0, r.top() + 1.0, std::max(4.0, sx1 - sx0), r.height() - 2.0);

		p.fillRect(selRect, QColor(56, 189, 248, 46));
		p.setBrush(Qt::NoBrush);
		p.setPen(QPen(QColor(56, 189, 248), 1.6));
		p.drawRect(selRect.adjusted(0.5, 0.5, -0.5, -0.5));

		// Left & right trim grips (only if visible inside zoomed viewport)
		if (m_selStartBeat >= wStart)
		{
			p.fillRect(QRectF(sx0, waveRect.top() + 8.0, 4.0, waveRect.height() - 16.0), QColor(125, 211, 252));
		}
		if (m_selEndBeat <= wEnd)
		{
			p.fillRect(QRectF(std::max(sx0, sx1 - 4.0), waveRect.top() + 8.0, 4.0, waveRect.height() - 16.0), QColor(125, 211, 252));
		}

		// Live looping preview playhead sweep inside selection
		if (m_previewActive)
		{
			const double playBeat = m_selStartBeat + static_cast<double>(m_previewPhase) * (m_selEndBeat - m_selStartBeat);
			if (playBeat >= wStart && playBeat <= wEnd)
			{
				const double px = beatToX(playBeat);
				p.setPen(QPen(QColor(248, 250, 252), 2.0));
				p.drawLine(QPointF(px, r.top() + 2.0), QPointF(px, r.bottom() - 2.0));
			}
		}

		const double selBeats = m_selEndBeat - m_selStartBeat;
		const double selBars = selBeats / static_cast<double>(bpb);
		const QString selText = (std::abs(selBars - std::round(selBars)) < 0.04 && selBars >= 1.0)
			? (static_cast<int>(std::lround(selBars)) == 1
				? tr("1 Bar")
				: tr("%1 Bars").arg(static_cast<int>(std::lround(selBars))))
			: tr("%1 Beats").arg(selBeats, 0, 'f', 2);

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

	// 7. Interactive 14px Activity Minimap / Scrubber bar along bottom edge
	{
		const QRectF mmRect(r.left() + 2.0, r.bottom() - kMinimapHeight - 1.0, r.width() - 4.0, kMinimapHeight);
		p.setPen(Qt::NoPen);
		p.setBrush(QColor(8, 12, 20, 215));
		p.drawRoundedRect(mmRect, 3.0, 3.0);
		p.setPen(QPen(QColor(51, 65, 85, 130), 1.0));
		p.drawLine(QPointF(mmRect.left(), mmRect.top()), QPointF(mmRect.right(), mmRect.top()));

		const auto& ovPeaks = (m_frozen && !m_frozenSnapshot.overviewPeaks.empty())
			? m_frozenSnapshot.overviewPeaks
			: m_audioPeaks;
		if (!ovPeaks.empty() && mmRect.width() > 8.0)
		{
			const int cols = std::min<int>(static_cast<int>(mmRect.width()), 320);
			const double colW = mmRect.width() / static_cast<double>(std::max(1, cols));
			p.setPen(Qt::NoPen);
			p.setBrush(QColor(52, 211, 153, 120));
			for (int c = 0; c < cols; ++c)
			{
				const size_t idx = std::min(ovPeaks.size() - 1,
					static_cast<size_t>((static_cast<double>(c) / static_cast<double>(cols)) * static_cast<double>(ovPeaks.size())));
				const float pk = ovPeaks[idx];
				if (pk > 0.015f)
				{
					const double h = std::max(1.5, static_cast<double>(pk) * (mmRect.height() - 3.0));
					p.drawRect(QRectF(mmRect.left() + c * colW, mmRect.bottom() - 1.5 - h, std::max(1.0, colW), h));
				}
			}
		}

		// MIDI activity ticks on minimap
		const double fStart = fullStartBeat();
		const double fEnd = fullEndBeat();
		const double fullSpan = std::max(1e-6, fEnd - fStart);
		const auto& notes = m_frozen ? m_frozenSnapshot.midiNotes : m_midiNotes;
		if (!notes.empty())
		{
			p.setPen(Qt::NoPen);
			p.setBrush(QColor(167, 139, 250, 175));
			for (const auto& n : notes)
			{
				const double u = std::clamp((n.startBeat - fStart) / fullSpan, 0.0, 1.0);
				p.drawRect(QRectF(mmRect.left() + u * mmRect.width(), mmRect.top() + 2.0, 1.8, 4.0));
			}
		}

		// Selection indicator on minimap
		if (hasSelection())
		{
			const double s0 = std::clamp((m_selStartBeat - fStart) / fullSpan, 0.0, 1.0);
			const double s1 = std::clamp((m_selEndBeat - fStart) / fullSpan, 0.0, 1.0);
			p.setBrush(QColor(251, 191, 36, 175));
			p.drawRect(QRectF(mmRect.left() + s0 * mmRect.width(), mmRect.top() + 1.0,
				std::max(3.0, (s1 - s0) * mmRect.width()), mmRect.height() - 2.0));
		}

		// Viewport thumb on minimap
		const double v0 = std::clamp((viewStartBeat() - fStart) / fullSpan, 0.0, 1.0);
		const double v1 = std::clamp((viewEndBeat() - fStart) / fullSpan, 0.0, 1.0);
		const double thumbW = std::max(14.0, (v1 - v0) * mmRect.width());
		const double thumbX = std::clamp(mmRect.left() + v0 * mmRect.width(),
			mmRect.left(), std::max(mmRect.left(), mmRect.right() - thumbW));
		const QRectF thumbRect(thumbX, mmRect.top() + 1.0, thumbW, mmRect.height() - 2.0);
		p.setBrush(m_frozen ? QColor(56, 189, 248, 70) : QColor(52, 211, 153, 55));
		p.setPen(QPen(m_frozen ? QColor(56, 189, 248, 210) : QColor(52, 211, 153, 180), 1.2));
		p.drawRoundedRect(thumbRect, 2.5, 2.5);
	}

	// 8. Right-edge NOW / FROZEN indicator
	const QColor nowCol = m_frozen ? QColor(56, 189, 248) : QColor(52, 211, 153);
	p.setPen(QPen(nowCol, 2.0));
	p.drawLine(QPointF(r.right() - 1.5, r.top() + 1.0), QPointF(r.right() - 1.5, r.bottom() - 1.0));

	QFont tagFont = font();
	tagFont.setPixelSize(9);
	tagFont.setBold(true);
	p.setFont(tagFont);
	p.setPen(nowCol);
	const QString tag = m_frozen
		? (m_previewActive ? tr("▶ PREVIEW") : tr("FROZEN"))
		: tr("NOW ▸");
	p.drawText(QRectF(r.right() - 68.0, r.top() + 1.0, 64.0, headerH - 1.0),
		Qt::AlignRight | Qt::AlignVCenter, tag);
}

void FlowRibbonWidget::mousePressEvent(QMouseEvent* event)
{
	setFocus(Qt::MouseFocusReason);

	// Middle-button or Alt+Left-button pans when frozen & zoomed
	if (m_frozen && (event->button() == Qt::MiddleButton
		|| (event->button() == Qt::LeftButton && (event->modifiers() & Qt::AltModifier))))
	{
		m_dragMode = DragMode::PanView;
		m_panStartX = event->position().x();
		m_panOrigViewStart = m_viewStartBeat;
		m_panOrigViewEnd = m_viewEndBeat;
		setCursor(Qt::ClosedHandCursor);
		event->accept();
		return;
	}

	if (event->button() != Qt::LeftButton)
	{
		QWidget::mousePressEvent(event);
		return;
	}

	const bool shiftMod = (event->modifiers() & Qt::ShiftModifier) != 0;
	const double mx = event->position().x();
	const double my = event->position().y();

	// Single-click / touch drag inside the bottom Activity Minimap scrubs across the full 20+ min buffer
	if (my >= static_cast<double>(height()) - kMinimapHeight - 3.0)
	{
		if (!m_frozen)
		{
			emit freezeRequested();
		}
		if (m_frozen && m_frozenSnapshot.valid())
		{
			const double fullS = m_frozenSnapshot.windowStartBeat;
			const double fullE = m_frozenSnapshot.windowEndBeat;
			const double fullSpan = std::max(1e-6, fullE - fullS);
			const double curSpan = std::max(1.0, m_viewEndBeat - m_viewStartBeat);
			const double u = std::clamp((mx - 3.0) / std::max(1.0, static_cast<double>(width() - 6)), 0.0, 1.0);
			const double centerBeat = fullS + u * fullSpan;
			const double s0 = std::clamp(centerBeat - curSpan * 0.5, fullS, std::max(fullS, fullE - curSpan));
			m_viewStartBeat = s0;
			m_viewEndBeat = std::min(fullE, s0 + curSpan);
			m_dragMode = DragMode::ScrubMinimap;
			setCursor(Qt::ClosedHandCursor);
			recomputeFrozenViewPeaks();
			update();
			event->accept();
			return;
		}
	}

	// 1-click intact section tag selection (checked before freeze & waveform drag)
	constexpr double kHeaderH = 16.0;
	constexpr double kTagRowH = 14.0;
	if (m_packedTagRows > 0 && my >= kHeaderH && my < kHeaderH + static_cast<double>(m_packedTagRows) * kTagRowH)
	{
		const int clickedRow = static_cast<int>((my - kHeaderH) / kTagRowH);
		if (!m_frozen)
		{
			emit freezeRequested();
		}
		const double clickBeat = xToBeat(mx);
		for (const auto& pt : m_packedTags)
		{
			if (pt.row == clickedRow && clickBeat >= pt.startBeat && clickBeat <= pt.endBeat)
			{
				m_selectedTagStateId = pt.span.stateId;
				setSelectionBeats(pt.startBeat, pt.endBeat);
				emit tagSpanSelected(pt.span.stateId, pt.span.stateName);
				event->accept();
				return;
			}
		}
	}

	if (!m_frozen)
	{
		emit freezeRequested();
	}

	const double hitBeat = xToBeat(mx);

	if (hasSelection())
	{
		const double sx0 = beatToX(m_selStartBeat);
		const double sx1 = beatToX(m_selEndBeat);
		constexpr double kHandlePx = 9.0;
		if (std::abs(mx - sx0) <= kHandlePx)
		{
			m_selectedTagStateId = 0;
			m_dragMode = DragMode::ResizeLeft;
			m_dragOrigStart = m_selStartBeat;
			m_dragOrigEnd = m_selEndBeat;
			return;
		}
		if (std::abs(mx - sx1) <= kHandlePx)
		{
			m_selectedTagStateId = 0;
			m_dragMode = DragMode::ResizeRight;
			m_dragOrigStart = m_selStartBeat;
			m_dragOrigEnd = m_selEndBeat;
			return;
		}
		if (mx > sx0 + kHandlePx && mx < sx1 - kHandlePx)
		{
			m_selectedTagStateId = 0;
			m_dragMode = DragMode::MoveSelection;
			m_dragAnchorBeat = hitBeat;
			m_dragOrigStart = m_selStartBeat;
			m_dragOrigEnd = m_selEndBeat;
			return;
		}
	}

	m_selectedTagStateId = 0;
	m_dragMode = DragMode::NewSelection;
	m_dragAnchorBeat = snapBeat(hitBeat, shiftMod);
	m_hasSelection = false;
	update();
}

void FlowRibbonWidget::mouseMoveEvent(QMouseEvent* event)
{
	const double mx = event->position().x();
	const double my = event->position().y();
	if (m_dragMode == DragMode::PanView)
	{
		if (m_frozen && m_frozenSnapshot.valid())
		{
			const double w = std::max(1.0, static_cast<double>(width() - 2));
			const double visSpan = m_panOrigViewEnd - m_panOrigViewStart;
			const double deltaBeats = -((mx - m_panStartX) / w) * visSpan;
			const double fullS = m_frozenSnapshot.windowStartBeat;
			const double fullE = m_frozenSnapshot.windowEndBeat;
			const double s0 = std::clamp(m_panOrigViewStart + deltaBeats, fullS, std::max(fullS, fullE - visSpan));
			m_viewStartBeat = s0;
			m_viewEndBeat = std::min(fullE, s0 + visSpan);
			recomputeFrozenViewPeaks();
			update();
		}
		return;
	}
	if (m_dragMode == DragMode::ScrubMinimap)
	{
		if (m_frozen && m_frozenSnapshot.valid())
		{
			const double fullS = m_frozenSnapshot.windowStartBeat;
			const double fullE = m_frozenSnapshot.windowEndBeat;
			const double fullSpan = std::max(1e-6, fullE - fullS);
			const double curSpan = std::max(1.0, m_viewEndBeat - m_viewStartBeat);
			const double u = std::clamp((mx - 3.0) / std::max(1.0, static_cast<double>(width() - 6)), 0.0, 1.0);
			const double centerBeat = fullS + u * fullSpan;
			const double s0 = std::clamp(centerBeat - curSpan * 0.5, fullS, std::max(fullS, fullE - curSpan));
			m_viewStartBeat = s0;
			m_viewEndBeat = std::min(fullE, s0 + curSpan);
			recomputeFrozenViewPeaks();
			update();
		}
		return;
	}

	if (m_dragMode == DragMode::None)
	{
		constexpr double kHeaderH = 16.0;
		constexpr double kTagRowH = 14.0;
		if (m_packedTagRows > 0 && my >= kHeaderH && my < kHeaderH + static_cast<double>(m_packedTagRows) * kTagRowH)
		{
			const int hoverRow = static_cast<int>((my - kHeaderH) / kTagRowH);
			const double hoverBeat = xToBeat(mx);
			for (const auto& pt : m_packedTags)
			{
				if (pt.row == hoverRow && hoverBeat >= pt.startBeat && hoverBeat <= pt.endBeat)
				{
					setCursor(Qt::PointingHandCursor);
					return;
				}
			}
		}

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

	const bool shiftMod = (event->modifiers() & Qt::ShiftModifier) != 0;
	const double step = snapStepBeats(shiftMod);
	const double minLen = (step > 0.24) ? step : 0.25;
	const double curBeat = xToBeat(mx);

	if (m_dragMode == DragMode::NewSelection)
	{
		const double snapped = snapBeat(curBeat, shiftMod);
		double a = std::min(m_dragAnchorBeat, snapped);
		double b = std::max(m_dragAnchorBeat, snapped);
		if (b - a < minLen * 0.5)
		{
			b = std::min(fullEndBeat(), a + minLen);
			if (b - a < minLen * 0.5) { a = std::max(fullStartBeat(), b - minLen); }
		}
		setSelectionBeats(a, b);
	}
	else if (m_dragMode == DragMode::ResizeLeft)
	{
		const double snapped = snapBeat(curBeat, shiftMod);
		const double a = std::min(snapped, m_dragOrigEnd - minLen);
		setSelectionBeats(std::max(fullStartBeat(), a), m_dragOrigEnd);
	}
	else if (m_dragMode == DragMode::ResizeRight)
	{
		const double snapped = snapBeat(curBeat, shiftMod);
		const double b = std::max(snapped, m_dragOrigStart + minLen);
		setSelectionBeats(m_dragOrigStart, std::min(fullEndBeat(), b));
	}
	else if (m_dragMode == DragMode::MoveSelection)
	{
		const double len = m_dragOrigEnd - m_dragOrigStart;
		const double rawDelta = curBeat - m_dragAnchorBeat;
		const double snappedDelta = (step > 1e-6) ? (std::round(rawDelta / step) * step) : rawDelta;
		double a = std::clamp(m_dragOrigStart + snappedDelta, fullStartBeat(), fullEndBeat() - len);
		setSelectionBeats(a, a + len);
	}
}

void FlowRibbonWidget::mouseReleaseEvent(QMouseEvent* event)
{
	if ((event->button() == Qt::LeftButton || event->button() == Qt::MiddleButton) && m_dragMode != DragMode::None)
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
	const double endBarBeat = std::clamp(std::ceil(clickBeat / bpb) * bpb, fullStartBeat() + bpb, fullEndBeat());
	const double desiredBeats = std::min(4.0 * bpb, fullEndBeat() - fullStartBeat());
	const double startBeat = std::max(fullStartBeat(), endBarBeat - desiredBeats);
	setSelectionBeats(startBeat, endBarBeat);
}

void FlowRibbonWidget::zoomBy(double factor, double anchorNorm)
{
	if (!m_frozen)
	{
		// Live mode: zoom the rolling live window width smoothly without freezing capture
		const double nextBars = std::clamp(m_windowBars * factor, 2.0, 128.0);
		if (std::abs(nextBars - m_windowBars) > 1e-4)
		{
			m_windowBars = nextBars;
			update();
		}
		return;
	}
	if (!m_frozenSnapshot.valid()) { return; }

	const double fullS = m_frozenSnapshot.windowStartBeat;
	const double fullE = m_frozenSnapshot.windowEndBeat;
	const double fullSpan = std::max(1e-6, fullE - fullS);
	const double curSpan = std::max(1e-6, m_viewEndBeat - m_viewStartBeat);
	const double bpb = static_cast<double>(std::max(1, m_beatsPerBar));
	const double anchorFrac = std::clamp(anchorNorm, 0.0, 1.0);
	const double anchorBeat = m_viewStartBeat + anchorFrac * curSpan;
	const double minSpan = std::min(fullSpan, 2.0 * bpb);
	const double nextSpan = std::clamp(curSpan * factor, minSpan, fullSpan);
	const double s0 = std::clamp(anchorBeat - anchorFrac * nextSpan, fullS, std::max(fullS, fullE - nextSpan));
	m_viewStartBeat = s0;
	m_viewEndBeat = std::min(fullE, s0 + nextSpan);
	recomputeFrozenViewPeaks();
	update();
}

void FlowRibbonWidget::zoomFitAll()
{
	if (!m_frozen)
	{
		emit freezeRequested();
	}
	if (!m_frozen || !m_frozenSnapshot.valid()) { return; }
	m_viewStartBeat = m_frozenSnapshot.windowStartBeat;
	m_viewEndBeat = m_frozenSnapshot.windowEndBeat;
	recomputeFrozenViewPeaks();
	update();
}

void FlowRibbonWidget::panByFraction(double fraction)
{
	if (!m_frozen)
	{
		emit freezeRequested();
	}
	if (!m_frozen || !m_frozenSnapshot.valid()) { return; }
	const double fullS = m_frozenSnapshot.windowStartBeat;
	const double fullE = m_frozenSnapshot.windowEndBeat;
	const double curSpan = std::max(1e-6, m_viewEndBeat - m_viewStartBeat);
	const double s0 = std::clamp(m_viewStartBeat + fraction * curSpan, fullS, std::max(fullS, fullE - curSpan));
	m_viewStartBeat = s0;
	m_viewEndBeat = std::min(fullE, s0 + curSpan);
	recomputeFrozenViewPeaks();
	update();
}

bool FlowRibbonWidget::jumpToActivity(int direction)
{
	if (!m_frozen)
	{
		emit freezeRequested();
	}
	if (!m_frozen || !m_frozenSnapshot.valid()) { return false; }

	const double fullS = m_frozenSnapshot.windowStartBeat;
	const double fullE = m_frozenSnapshot.windowEndBeat;
	const double fullSpan = std::max(1e-6, fullE - fullS);
	const double curSpan = std::max(1e-6, m_viewEndBeat - m_viewStartBeat);
	const double curCenter = 0.5 * (m_viewStartBeat + m_viewEndBeat);
	const double minGap = std::max(2.0, curSpan * 0.25);

	// Collect candidate activity centers from audio overview peaks and MIDI notes
	std::vector<double> candidates;
	const auto& ov = m_frozenSnapshot.overviewPeaks;
	if (!ov.empty())
	{
		bool inBurst = false;
		size_t burstStart = 0;
		for (size_t i = 0; i < ov.size(); ++i)
		{
			const bool active = ov[i] > 0.03f;
			if (active && !inBurst)
			{
				inBurst = true;
				burstStart = i;
			}
			else if (!active && inBurst)
			{
				inBurst = false;
				const double mid = (static_cast<double>(burstStart + i) * 0.5) / static_cast<double>(ov.size());
				candidates.push_back(fullS + mid * fullSpan);
			}
		}
		if (inBurst)
		{
			const double mid = (static_cast<double>(burstStart + ov.size()) * 0.5) / static_cast<double>(ov.size());
			candidates.push_back(fullS + mid * fullSpan);
		}
	}
	for (const auto& n : m_frozenSnapshot.midiNotes)
	{
		candidates.push_back(n.startBeat);
	}
	if (candidates.empty()) { return false; }
	std::sort(candidates.begin(), candidates.end());

	double best = -1e18;
	bool found = false;
	if (direction < 0)
	{
		for (auto it = candidates.rbegin(); it != candidates.rend(); ++it)
		{
			if (*it < curCenter - minGap)
			{
				best = *it;
				found = true;
				break;
			}
		}
	}
	else
	{
		for (double c : candidates)
		{
			if (c > curCenter + minGap)
			{
				best = c;
				found = true;
				break;
			}
		}
	}
	if (!found) { return false; }

	const double s0 = std::clamp(best - curSpan * 0.5, fullS, std::max(fullS, fullE - curSpan));
	m_viewStartBeat = s0;
	m_viewEndBeat = std::min(fullE, s0 + curSpan);
	recomputeFrozenViewPeaks();
	update();
	return true;
}

bool FlowRibbonWidget::event(QEvent* ev)
{
	if (ev->type() == QEvent::NativeGesture)
	{
		auto* nge = static_cast<QNativeGestureEvent*>(ev);
		if (nge->gestureType() == Qt::ZoomNativeGesture)
		{
			const double anchorNorm = std::clamp(
				nge->position().x() / std::max(1.0, static_cast<double>(width())), 0.0, 1.0);
			const double factor = std::clamp(1.0 - nge->value(), 0.5, 2.0);
			zoomBy(factor, anchorNorm);
			ev->accept();
			return true;
		}
	}
	return QWidget::event(ev);
}

void FlowRibbonWidget::wheelEvent(QWheelEvent* event)
{
	const int dy = event->angleDelta().y();
	const int dx = event->angleDelta().x();
	const bool isPan = (event->modifiers() & Qt::ShiftModifier) || (dx != 0 && dy == 0);
	if (isPan)
	{
		if (!m_frozen)
		{
			emit freezeRequested();
		}
		if (!m_frozen || !m_frozenSnapshot.valid())
		{
			QWidget::wheelEvent(event);
			return;
		}
		const double deltaSign = (dx != 0) ? -static_cast<double>(dx) : -static_cast<double>(dy);
		panByFraction((deltaSign / 120.0) * 0.22);
		event->accept();
		return;
	}

	if (dy != 0)
	{
		const double anchorNorm = std::clamp(
			event->position().x() / std::max(1.0, static_cast<double>(width())), 0.0, 1.0);
		zoomBy((dy > 0) ? 0.72 : 1.38, anchorNorm);
		event->accept();
		return;
	}
	QWidget::wheelEvent(event);
}

void FlowRibbonWidget::keyPressEvent(QKeyEvent* event)
{
	if (event->key() == Qt::Key_Space && hasSelection())
	{
		emit previewToggleRequested();
		event->accept();
		return;
	}
	QWidget::keyPressEvent(event);
}

} // namespace lmms::gui
