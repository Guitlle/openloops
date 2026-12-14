/*
 * AudioToolsDialog.cpp - Live Audio Recorder & Waveform Clip Editor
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

#include "AudioToolsDialog.h"

#include <algorithm>
#include <cmath>

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QShortcut>
#include <QToolButton>
#include <QVBoxLayout>

#include "AudioDevice.h"
#include "AudioEngine.h"
#include "AudioRecorder.h"
#include "Engine.h"
#include "FileDialog.h"
#include "LoopDeck.h"
#include "ProjectJournal.h"
#include "Sample.h"
#include "SampleBuffer.h"
#include "SampleClip.h"
#include "SamplePlayHandle.h"
#include "SampleTrack.h"
#include "Song.h"

namespace lmms::gui
{

namespace
{

bool buffersNearlyEqual(
	const std::shared_ptr<const SampleBuffer>& a,
	const std::shared_ptr<const SampleBuffer>& b)
{
	if (a == b) { return true; }
	if (!a || !b) { return false; }
	if (a->size() != b->size() || a->sampleRate() != b->sampleRate()) { return false; }
	const SampleFrame* da = a->data();
	const SampleFrame* db = b->data();
	const size_t n = a->size();
	for (size_t i = 0; i < n; ++i)
	{
		if (std::abs(da[i][0] - db[i][0]) > 1e-6f || std::abs(da[i][1] - db[i][1]) > 1e-6f)
		{
			return false;
		}
	}
	return true;
}

} // namespace

// ============================================================================
// StereoInputMeterWidget - Real-time stereo peak dBFS meter
// ============================================================================
class StereoInputMeterWidget : public QWidget
{
public:
	explicit StereoInputMeterWidget(QWidget* parent = nullptr)
		: QWidget(parent)
	{
		setMinimumSize(180, 26);
		setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
	}

	void pushPeaks(float left, float right)
	{
		m_peakL = std::max(left, m_peakL * 0.85f);
		m_peakR = std::max(right, m_peakR * 0.85f);
		if (left >= 0.99f) { m_clipHoldL = 24; }
		else if (m_clipHoldL > 0) { --m_clipHoldL; }
		if (right >= 0.99f) { m_clipHoldR = 24; }
		else if (m_clipHoldR > 0) { --m_clipHoldR; }
		update();
	}

protected:
	void paintEvent(QPaintEvent*) override
	{
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing, false);
		p.fillRect(rect(), QColor(20, 23, 28));

		auto drawBar = [&](int y, int h, float amp, bool clip, const QString& ch) {
			const int labelW = 16;
			const int barX = labelW + 2;
			const int barW = std::max(1, width() - barX - 4);

			p.setPen(QColor(150, 160, 175));
			p.drawText(QRect(2, y, labelW, h), Qt::AlignVCenter | Qt::AlignLeft, ch);

			p.fillRect(barX, y, barW, h, QColor(32, 36, 44));

			const float db = AudioTools::linearToDb(amp);
			const float norm = std::clamp((db + 60.0f) / 60.0f, 0.0f, 1.0f);
			const int fillW = static_cast<int>(std::lround(norm * static_cast<float>(barW)));

			if (fillW > 0)
			{
				QLinearGradient grad(barX, 0, barX + barW, 0);
				grad.setColorAt(0.0, QColor(46, 204, 113));
				grad.setColorAt(0.75, QColor(241, 196, 15));
				grad.setColorAt(1.0, QColor(231, 76, 60));
				p.fillRect(barX, y, fillW, h, grad);
			}

			if (clip)
			{
				p.fillRect(barX + barW - 5, y, 5, h, QColor(255, 59, 48));
			}
		};

		const int barH = std::max(6, (height() - 8) / 2);
		drawBar(3, barH, m_peakL, m_clipHoldL > 0, QStringLiteral("L"));
		drawBar(5 + barH, barH, m_peakR, m_clipHoldR > 0, QStringLiteral("R"));
	}

private:
	float m_peakL = 0.0f;
	float m_peakR = 0.0f;
	int m_clipHoldL = 0;
	int m_clipHoldR = 0;
};

// ============================================================================
// AudioWaveformEditorWidget - Interactive stereo waveform & region selector
// ============================================================================
class AudioWaveformEditorWidget : public QWidget
{
public:
	explicit AudioWaveformEditorWidget(QWidget* parent = nullptr)
		: QWidget(parent)
	{
		setMinimumHeight(180);
		setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
		setCursor(Qt::IBeamCursor);
	}

	void setBuffer(std::shared_ptr<const SampleBuffer> buf)
	{
		m_buffer = std::move(buf);
		m_transientMarkers.clear();
		m_playheadActive = false;
		m_playheadFrame = 0;
		clearSelection();
		update();
	}

	void setTransientMarkers(std::vector<f_cnt_t> markers)
	{
		m_transientMarkers = std::move(markers);
		update();
	}

	void setVisualOverlay(float gainLinear, float fadeInMs, float fadeOutMs, FadeCurve curve, bool reversed)
	{
		m_gainLinear = gainLinear;
		m_fadeInMs = fadeInMs;
		m_fadeOutMs = fadeOutMs;
		m_fadeCurve = curve;
		m_reversed = reversed;
		update();
	}

	void setLiveRecordingPeaks(std::vector<float> peaks, bool active)
	{
		m_livePeaks = std::move(peaks);
		m_liveRecording = active;
		update();
	}

	void setPlayheadFrame(f_cnt_t frame, bool active)
	{
		if (m_playheadActive == active && (!active || m_playheadFrame == frame))
		{
			return;
		}
		m_playheadFrame = frame;
		m_playheadActive = active;
		update();
	}

	void setZeroCrossingSnap(bool snap) { m_snapZeroCross = snap; }

	bool hasSelection() const noexcept { return m_selEnd > m_selStart; }
	f_cnt_t selectionStart() const noexcept { return m_selStart; }
	f_cnt_t selectionEnd() const noexcept { return m_selEnd; }

	void clearSelection()
	{
		m_selStart = 0;
		m_selEnd = 0;
		if (m_onSelectionChanged) { m_onSelectionChanged(); }
		update();
	}

	void setOnSelectionChanged(std::function<void()> cb) { m_onSelectionChanged = std::move(cb); }

	void setWarpOverlay(bool enabled, float sourceBpm, std::vector<WarpMarker> markers)
	{
		m_warpEnabled = enabled;
		m_warpSourceBpm = std::clamp(sourceBpm, 20.0f, 300.0f);
		m_warpMarkers = std::move(markers);
		if (m_dragWarpMarkerIdx >= static_cast<int>(m_warpMarkers.size()))
		{
			m_dragWarpMarkerIdx = -1;
		}
		update();
	}

	void setOnWarpMarkersChanged(std::function<void(const std::vector<WarpMarker>&)> cb)
	{
		m_onWarpMarkersChanged = std::move(cb);
	}

protected:
	static constexpr int kWarpRulerHeight = 18;

	int frameToX(f_cnt_t frame) const
	{
		if (!m_buffer || m_buffer->empty() || width() <= 1) { return 0; }
		return static_cast<int>(std::llround(
			(static_cast<double>(frame) / static_cast<double>(m_buffer->size())) * static_cast<double>(width())));
	}

	int hitTestWarpMarker(int x, int y) const
	{
		if ((!m_warpEnabled && m_warpMarkers.empty()) || y > kWarpRulerHeight + 6) { return -1; }
		int bestIdx = -1;
		int bestDist = 9;
		for (size_t i = 0; i < m_warpMarkers.size(); ++i)
		{
			const int mx = frameToX(m_warpMarkers[i].sourceFrame);
			const int dist = std::abs(x - mx);
			if (dist <= bestDist)
			{
				bestDist = dist;
				bestIdx = static_cast<int>(i);
			}
		}
		return bestIdx;
	}

	f_cnt_t xToFrame(int x, bool snapZero = true) const
	{
		if (!m_buffer || m_buffer->empty() || width() <= 1) { return 0; }
		const double frac = std::clamp(static_cast<double>(x) / static_cast<double>(width()), 0.0, 1.0);
		f_cnt_t f = static_cast<f_cnt_t>(std::llround(frac * static_cast<double>(m_buffer->size())));
		if (snapZero && m_snapZeroCross && f > 0 && f < static_cast<f_cnt_t>(m_buffer->size()))
		{
			f = AudioTools::findZeroCrossing(*m_buffer, f, 256);
		}
		return f;
	}

	void addWarpMarkerAtX(int x)
	{
		if (!m_buffer || m_buffer->empty() || !m_onWarpMarkersChanged) { return; }
		const f_cnt_t frame = xToFrame(x, false);
		const sample_rate_t sr = m_buffer->sampleRate() > 0 ? m_buffer->sampleRate() : 44100;
		const double beat = RealtimeStretcher::mapSourceFrameToBeat(
			static_cast<double>(frame), m_warpMarkers.data(), m_warpMarkers.size(),
			static_cast<double>(m_warpSourceBpm), sr);
		std::vector<WarpMarker> next = m_warpMarkers;
		next.push_back(WarpMarker{frame, std::max(0.0, beat)});
		std::sort(next.begin(), next.end(), [](const WarpMarker& a, const WarpMarker& b) {
			return a.sourceFrame < b.sourceFrame;
		});
		m_warpMarkers = next;
		m_onWarpMarkersChanged(m_warpMarkers);
		update();
	}

	void mouseDoubleClickEvent(QMouseEvent* ev) override
	{
		if (ev->button() == Qt::LeftButton && m_buffer && !m_buffer->empty()
			&& (m_warpEnabled || !m_warpMarkers.empty())
			&& static_cast<int>(ev->position().y()) <= kWarpRulerHeight + 6)
		{
			addWarpMarkerAtX(static_cast<int>(ev->position().x()));
			return;
		}
		QWidget::mouseDoubleClickEvent(ev);
	}

	void mousePressEvent(QMouseEvent* ev) override
	{
		const int mx = static_cast<int>(ev->position().x());
		const int my = static_cast<int>(ev->position().y());

		if (ev->button() == Qt::LeftButton && m_buffer && !m_buffer->empty())
		{
			// Ctrl+click adds a new Warp Marker at the clicked waveform position
			if ((ev->modifiers() & Qt::ControlModifier) && (m_warpEnabled || !m_warpMarkers.empty()))
			{
				addWarpMarkerAtX(mx);
				return;
			}
			// Dragging an existing Warp Marker flag adjusts its musical beat anchor
			const int hit = hitTestWarpMarker(mx, my);
			if (hit >= 0)
			{
				m_dragWarpMarkerIdx = hit;
				m_dragWarpStartX = mx;
				m_dragWarpOrigBeat = m_warpMarkers[static_cast<size_t>(hit)].beatPos;
				setCursor(Qt::SizeHorCursor);
				update();
				return;
			}

			m_dragging = true;
			m_dragAnchor = xToFrame(mx);
			m_selStart = m_dragAnchor;
			m_selEnd = m_dragAnchor;
			if (m_onSelectionChanged) { m_onSelectionChanged(); }
			update();
		}
		else if (ev->button() == Qt::RightButton)
		{
			const int hit = hitTestWarpMarker(mx, my);
			if (hit >= 0 && m_onWarpMarkersChanged)
			{
				m_warpMarkers.erase(m_warpMarkers.begin() + hit);
				m_onWarpMarkersChanged(m_warpMarkers);
				update();
				return;
			}
			clearSelection();
		}
	}

	void mouseMoveEvent(QMouseEvent* ev) override
	{
		const int mx = static_cast<int>(ev->position().x());
		if (m_dragWarpMarkerIdx >= 0 && m_dragWarpMarkerIdx < static_cast<int>(m_warpMarkers.size())
			&& m_buffer && !m_buffer->empty() && width() > 1)
		{
			const sample_rate_t sr = m_buffer->sampleRate() > 0 ? m_buffer->sampleRate() : 44100;
			const double totalSec = static_cast<double>(m_buffer->size()) / static_cast<double>(sr);
			const double totalBeats = std::max(0.25, totalSec * (static_cast<double>(m_warpSourceBpm) / 60.0));
			const double deltaBeats = (static_cast<double>(mx - m_dragWarpStartX) / static_cast<double>(width())) * totalBeats;
			double newBeat = std::max(0.0, m_dragWarpOrigBeat + deltaBeats);
			// Snap to 1/4 beat unless Shift is held for fine adjustment
			if (!(ev->modifiers() & Qt::ShiftModifier))
			{
				newBeat = std::round(newBeat * 4.0) * 0.25;
			}
			const size_t idx = static_cast<size_t>(m_dragWarpMarkerIdx);
			if (idx > 0)
			{
				newBeat = std::max(newBeat, m_warpMarkers[idx - 1].beatPos + 0.125);
			}
			if (idx + 1 < m_warpMarkers.size())
			{
				newBeat = std::min(newBeat, m_warpMarkers[idx + 1].beatPos - 0.125);
			}
			m_warpMarkers[idx].beatPos = newBeat;
			update();
			return;
		}
		if (m_dragging && m_buffer && !m_buffer->empty())
		{
			const f_cnt_t cur = xToFrame(mx);
			m_selStart = std::min(m_dragAnchor, cur);
			m_selEnd = std::max(m_dragAnchor, cur);
			if (m_onSelectionChanged) { m_onSelectionChanged(); }
			update();
		}
	}

	void mouseReleaseEvent(QMouseEvent* ev) override
	{
		if (ev->button() == Qt::LeftButton)
		{
			if (m_dragWarpMarkerIdx >= 0)
			{
				m_dragWarpMarkerIdx = -1;
				unsetCursor();
				if (m_onWarpMarkersChanged)
				{
					m_onWarpMarkersChanged(m_warpMarkers);
				}
				update();
				return;
			}
			m_dragging = false;
		}
	}

	void paintEvent(QPaintEvent*) override
	{
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing, true);
		p.fillRect(rect(), QColor(18, 21, 27));

		const int w = width();
		const int h = height();

		// Subtle grid lines
		p.setPen(QColor(36, 42, 52));
		p.drawLine(0, h / 2, w, h / 2);
		p.drawLine(0, h / 4, w, h / 4);
		p.drawLine(0, 3 * h / 4, w, 3 * h / 4);
		for (int i = 1; i < 8; ++i)
		{
			const int gx = (w * i) / 8;
			p.drawLine(gx, 0, gx, h);
		}

		// Live recording scrolling overview
		if (m_liveRecording)
		{
			p.setPen(QColor(255, 82, 82, 220));
			const size_t n = m_livePeaks.size();
			if (n > 0)
			{
				const float dx = static_cast<float>(w) / static_cast<float>(AudioRecorder::kLiveOverviewBuckets);
				for (size_t i = 0; i < n; ++i)
				{
					const float amp = std::clamp(m_livePeaks[i], 0.0f, 1.0f);
					const int x = static_cast<int>(static_cast<float>(i) * dx);
					const int halfH = static_cast<int>(amp * static_cast<float>(h) * 0.45f);
					p.fillRect(x, h / 2 - halfH, std::max(2, static_cast<int>(dx)), std::max(2, halfH * 2),
						QColor(231, 76, 60, 190));
				}
			}
			p.setPen(QColor(255, 110, 110));
			p.drawText(rect().adjusted(10, 8, -10, -8), Qt::AlignTop | Qt::AlignLeft,
				QObject::tr("RECORDING LIVE AUDIO..."));
			return;
		}

		if (!m_buffer || m_buffer->empty())
		{
			p.setPen(QColor(125, 136, 154));
			p.drawText(rect(), Qt::AlignCenter,
				QObject::tr("No audio loaded — press Record above, Load Audio, or double-click any Sample Clip"));
			return;
		}

		const size_t total = m_buffer->size();
		const SampleFrame* data = m_buffer->data();
		const double framesPerPx = static_cast<double>(total) / static_cast<double>(std::max(1, w));

		const int midL = h / 4;
		const int midR = (3 * h) / 4;
		const float chScale = static_cast<float>(h) * 0.22f * m_gainLinear;

		p.setPen(QColor(72, 219, 251));
		for (int x = 0; x < w; ++x)
		{
			const size_t f0 = static_cast<size_t>(std::floor(x * framesPerPx));
			const size_t f1 = std::min(total, std::max(f0 + 1, static_cast<size_t>(std::ceil((x + 1) * framesPerPx))));
			float minL = 0.0f, maxL = 0.0f;
			float minR = 0.0f, maxR = 0.0f;
			const size_t stride = std::max<size_t>(1, (f1 - f0) / 64);
			for (size_t f = f0; f < f1; f += stride)
			{
				const size_t idx = m_reversed ? (total - 1 - f) : f;
				const float l = data[idx][0];
				const float r = data[idx][1];
				minL = std::min(minL, l);
				maxL = std::max(maxL, l);
				minR = std::min(minR, r);
				maxR = std::max(maxR, r);
			}
			const int yL1 = std::clamp(midL - static_cast<int>(maxL * chScale), 2, h / 2 - 2);
			const int yL2 = std::clamp(midL - static_cast<int>(minL * chScale), 2, h / 2 - 2);
			const int yR1 = std::clamp(midR - static_cast<int>(maxR * chScale), h / 2 + 2, h - 2);
			const int yR2 = std::clamp(midR - static_cast<int>(minR * chScale), h / 2 + 2, h - 2);

			p.drawLine(x, yL1, x, yL2);
			p.drawLine(x, yR1, x, yR2);
		}

		// Non-destructive fade-in / fade-out shaded overlays
		const double sr = m_buffer->sampleRate() > 0 ? static_cast<double>(m_buffer->sampleRate()) : 44100.0;
		const double totalMs = (static_cast<double>(total) / sr) * 1000.0;
		if (totalMs > 0.0)
		{
			if (m_fadeInMs > 0.0f)
			{
				const int fw = std::min(w, static_cast<int>(std::lround((m_fadeInMs / totalMs) * w)));
				if (fw > 1)
				{
					QPainterPath shade;
					shade.moveTo(0, 0);
					for (int x = 0; x <= fw; ++x)
					{
						const float t = static_cast<float>(x) / static_cast<float>(fw);
						const float g = evaluateFadeCurve(t, m_fadeCurve);
						shade.lineTo(x, static_cast<double>(h) * (1.0 - g));
					}
					shade.lineTo(0, h);
					shade.closeSubpath();
					p.fillPath(shade, QColor(0, 0, 0, 110));
					p.setPen(QPen(QColor(255, 206, 84), 1.5));
					for (int x = 1; x <= fw; ++x)
					{
						const float t0 = static_cast<float>(x - 1) / static_cast<float>(fw);
						const float t1 = static_cast<float>(x) / static_cast<float>(fw);
						p.drawLine(
							QPointF(x - 1, h * (1.0 - evaluateFadeCurve(t0, m_fadeCurve))),
							QPointF(x, h * (1.0 - evaluateFadeCurve(t1, m_fadeCurve))));
					}
				}
			}

			if (m_fadeOutMs > 0.0f)
			{
				const int fw = std::min(w, static_cast<int>(std::lround((m_fadeOutMs / totalMs) * w)));
				if (fw > 1)
				{
					const int startX = w - fw;
					QPainterPath shade;
					shade.moveTo(w, 0);
					for (int i = 0; i <= fw; ++i)
					{
						const float t = 1.0f - (static_cast<float>(i) / static_cast<float>(fw));
						const float g = evaluateFadeCurve(t, m_fadeCurve);
						shade.lineTo(startX + i, static_cast<double>(h) * (1.0 - g));
					}
					shade.lineTo(w, h);
					shade.closeSubpath();
					p.fillPath(shade, QColor(0, 0, 0, 110));
					p.setPen(QPen(QColor(255, 206, 84), 1.5));
					for (int i = 1; i <= fw; ++i)
					{
						const float t0 = 1.0f - (static_cast<float>(i - 1) / static_cast<float>(fw));
						const float t1 = 1.0f - (static_cast<float>(i) / static_cast<float>(fw));
						p.drawLine(
							QPointF(startX + i - 1, h * (1.0 - evaluateFadeCurve(t0, m_fadeCurve))),
							QPointF(startX + i, h * (1.0 - evaluateFadeCurve(t1, m_fadeCurve))));
					}
				}
			}
		}

		// Draw detected transient markers (orange slice lines)
		if (!m_transientMarkers.empty() && total > 0)
		{
			p.setPen(QPen(QColor(251, 146, 60, 210), 1.0, Qt::DashLine));
			for (f_cnt_t mf : m_transientMarkers)
			{
				const int mx = static_cast<int>((static_cast<double>(mf) / static_cast<double>(total)) * w);
				p.drawLine(mx, 0, mx, h);
				p.fillRect(mx - 2, 0, 5, 7, QColor(251, 146, 60));
			}
		}

		// Draw Warp Beat Ruler & Interactive Golden-Amber Warp Markers
		if ((m_warpEnabled || !m_warpMarkers.empty()) && total > 0)
		{
			p.fillRect(0, 0, w, kWarpRulerHeight, QColor(15, 23, 42, 205));
			p.setPen(QColor(51, 65, 85));
			p.drawLine(0, kWarpRulerHeight, w, kWarpRulerHeight);

			const sample_rate_t sr = m_buffer->sampleRate() > 0 ? m_buffer->sampleRate() : 44100;
			const double totalBeats = RealtimeStretcher::mapSourceFrameToBeat(
				static_cast<double>(total), m_warpMarkers.data(), m_warpMarkers.size(),
				static_cast<double>(m_warpSourceBpm), sr);
			QFont rf = p.font();
			rf.setPixelSize(9);
			p.setFont(rf);

			const int maxBeat = std::min(256, static_cast<int>(std::ceil(totalBeats)));
			for (int b = 0; b <= maxBeat; ++b)
			{
				const double sf = RealtimeStretcher::mapBeatToSourceFrame(
					static_cast<double>(b), m_warpMarkers.data(), m_warpMarkers.size(),
					static_cast<double>(m_warpSourceBpm), sr);
				if (sf < 0.0 || sf > static_cast<double>(total)) { continue; }
				const int bx = static_cast<int>(std::llround((sf / static_cast<double>(total)) * w));
				const bool isBar = (b % 4 == 0);
				p.setPen(isBar ? QColor(56, 189, 248, 85) : QColor(71, 85, 105, 55));
				p.drawLine(bx, kWarpRulerHeight, bx, h);
				if (isBar || maxBeat <= 16)
				{
					p.setPen(isBar ? QColor(125, 211, 252) : QColor(148, 163, 184));
					const QString bLbl = QStringLiteral("%1.%2").arg(b / 4 + 1).arg(b % 4 + 1);
					p.drawText(bx + 2, 12, bLbl);
				}
			}

			for (size_t i = 0; i < m_warpMarkers.size(); ++i)
			{
				const auto& wm = m_warpMarkers[i];
				const int mx = frameToX(wm.sourceFrame);
				const bool isDragged = (static_cast<int>(i) == m_dragWarpMarkerIdx);
				const QColor col = isDragged ? QColor(253, 224, 71) : QColor(245, 158, 11);

				p.setPen(QPen(col, isDragged ? 2.0 : 1.3));
				p.drawLine(mx, kWarpRulerHeight, mx, h);

				// Diamond/flag handle on the ruler
				QPolygonF flag;
				flag << QPointF(mx, 2.0) << QPointF(mx + 6.0, 9.0) << QPointF(mx, 17.0) << QPointF(mx - 6.0, 9.0);
				p.setPen(QPen(QColor(15, 23, 42), 1.0));
				p.setBrush(col);
				p.drawPolygon(flag);

				if (isDragged)
				{
					const int barNum = static_cast<int>(std::floor(wm.beatPos / 4.0)) + 1;
					const double beatInBar = std::fmod(wm.beatPos, 4.0) + 1.0;
					const QString pill = QStringLiteral(" %1.%2 ")
						.arg(barNum).arg(beatInBar, 0, 'f', 2);
					const int pw = QFontMetrics(rf).horizontalAdvance(pill) + 6;
					const int px = std::clamp(mx - pw / 2, 2, std::max(2, w - pw - 2));
					p.fillRect(px, kWarpRulerHeight + 3, pw, 14, QColor(15, 23, 42, 230));
					p.setPen(col);
					p.drawText(QRect(px, kWarpRulerHeight + 3, pw, 14), Qt::AlignCenter, pill);
				}
			}
		}

		// Draw selected region highlight
		if (m_selEnd > m_selStart)
		{
			const int sx = static_cast<int>((static_cast<double>(m_selStart) / static_cast<double>(total)) * w);
			const int ex = static_cast<int>((static_cast<double>(m_selEnd) / static_cast<double>(total)) * w);
			p.fillRect(sx, 0, std::max(2, ex - sx), h, QColor(255, 165, 2, 65));
			p.setPen(QColor(255, 165, 2, 220));
			p.drawLine(sx, 0, sx, h);
			p.drawLine(ex, 0, ex, h);
		}

		// Draw animated emerald audition playhead with glowing trail & top cap
		if (m_playheadActive && total > 0)
		{
			const double frac = std::clamp(static_cast<double>(m_playheadFrame) / static_cast<double>(total), 0.0, 1.0);
			const double px = frac * static_cast<double>(w);
			const int trailW = 16;
			const int trailLeft = std::max(0, static_cast<int>(std::floor(px)) - trailW);
			const int trailRight = std::min(w, static_cast<int>(std::ceil(px)));
			if (trailRight > trailLeft)
			{
				QLinearGradient trailGrad(trailLeft, 0, trailRight, 0);
				trailGrad.setColorAt(0.0, QColor(16, 185, 129, 0));
				trailGrad.setColorAt(1.0, QColor(16, 185, 129, 85));
				p.fillRect(QRect(trailLeft, 0, trailRight - trailLeft, h), trailGrad);
			}

			// Crisp emerald vertical line + luminous core
			p.setPen(QPen(QColor(16, 185, 129, 235), 2.0));
			p.drawLine(QPointF(px, 0.0), QPointF(px, static_cast<double>(h)));
			p.setPen(QPen(QColor(110, 231, 183, 210), 1.0));
			p.drawLine(QPointF(px, 0.0), QPointF(px, static_cast<double>(h)));

			// Top triangular playhead cap
			QPolygonF cap;
			cap << QPointF(px - 5.5, 0.0) << QPointF(px + 5.5, 0.0) << QPointF(px, 8.0);
			p.setPen(Qt::NoPen);
			p.setBrush(QColor(52, 211, 153));
			p.drawPolygon(cap);
		}
	}

private:
	std::shared_ptr<const SampleBuffer> m_buffer;
	std::vector<f_cnt_t> m_transientMarkers;
	std::vector<float> m_livePeaks;
	bool m_liveRecording = false;
	bool m_playheadActive = false;
	f_cnt_t m_playheadFrame = 0;
	float m_gainLinear = 1.0f;
	float m_fadeInMs = 0.0f;
	float m_fadeOutMs = 0.0f;
	FadeCurve m_fadeCurve = FadeCurve::Smooth;
	bool m_reversed = false;

	bool m_warpEnabled = false;
	float m_warpSourceBpm = 120.0f;
	std::vector<WarpMarker> m_warpMarkers;
	int m_dragWarpMarkerIdx = -1;
	int m_dragWarpStartX = 0;
	double m_dragWarpOrigBeat = 0.0;
	std::function<void(const std::vector<WarpMarker>&)> m_onWarpMarkersChanged;

	bool m_snapZeroCross = true;
	bool m_dragging = false;
	f_cnt_t m_dragAnchor = 0;
	f_cnt_t m_selStart = 0;
	f_cnt_t m_selEnd = 0;
	std::function<void()> m_onSelectionChanged;
};

// ============================================================================
// AudioToolsDialog
// ============================================================================
AudioToolsDialog::AudioToolsDialog(QWidget* parent)
	: QDialog(parent)
{
	setWindowTitle(tr("Audio Recorder & Clip Editor — OpenLoops Studio"));
	resize(900, 635);
	setStyleSheet(QStringLiteral(
		"QDialog { background: #191c22; color: #e2e8f0; }"
		"QGroupBox { border: 1px solid #2e3440; border-radius: 6px; margin-top: 10px; padding: 10px 8px 8px 8px; font-weight: bold; color: #a0aec0; }"
		"QGroupBox::title { subcontrol-origin: margin; left: 10px; padding: 0 4px; }"
		"QPushButton, QToolButton { background: #262b34; color: #e2e8f0; border: 1px solid #3b4252; border-radius: 4px; padding: 5px 10px; }"
		"QToolButton { padding: 4px 8px; }"
		"QToolButton::menu-button { border-left: 1px solid #3b4252; width: 14px; }"
		"QPushButton:hover, QToolButton:hover { background: #323946; border-color: #4c566a; }"
		"QPushButton:pressed, QToolButton:pressed { background: #1f242d; }"
		"QPushButton:disabled, QToolButton:disabled { color: #64748b; background: #1d2129; border-color: #2a303c; }"
		"QComboBox, QDoubleSpinBox { background: #232730; color: #e2e8f0; border: 1px solid #3b4252; border-radius: 4px; padding: 3px 6px; }"
		"QCheckBox { color: #cbd5e1; spacing: 6px; }"
		"QLabel { color: #cbd5e1; }"));

	buildUi();

	// Scoped keyboard shortcuts for 100-step waveform Undo / Redo
	auto* undoSc = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_Z), this);
	undoSc->setContext(Qt::WidgetWithChildrenShortcut);
	connect(undoSc, &QShortcut::activated, this, &AudioToolsDialog::onUndoClicked);

	auto* redoSc1 = new QShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Z), this);
	redoSc1->setContext(Qt::WidgetWithChildrenShortcut);
	connect(redoSc1, &QShortcut::activated, this, &AudioToolsDialog::onRedoClicked);

	auto* redoSc2 = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_Y), this);
	redoSc2->setContext(Qt::WidgetWithChildrenShortcut);
	connect(redoSc2, &QShortcut::activated, this, &AudioToolsDialog::onRedoClicked);

	m_meterTimer.setInterval(33); // ~30 fps metering, live recording overview & audition playhead
	connect(&m_meterTimer, &QTimer::timeout, this, &AudioToolsDialog::onMeterTimer);

	m_journal = Engine::projectJournal();
	if (m_journal)
	{
		connect(m_journal, &ProjectJournal::historyChanged, this, &AudioToolsDialog::updateUndoRedoUi);
		connect(m_journal, &QObject::destroyed, this, &AudioToolsDialog::updateUndoRedoUi);
	}
	updateUndoRedoUi();

	if (auto* ae = Engine::audioEngine(); ae && ae->audioRecorder())
	{
		connect(ae->audioRecorder(), &AudioRecorder::recordingStopped, this,
			[this](const QString& wavPath, int framesRecorded) {
				m_recordTimeLabel->setText(QStringLiteral("00:00.0"));
				refreshTrackList();
				if (framesRecorded > 0 && !wavPath.isEmpty())
				{
					// Select the newly recorded clip if present on the target track
					if (auto* rec = Engine::audioEngine()->audioRecorder(); rec && rec->targetTrack())
					{
						SampleTrack* track = rec->targetTrack();
						for (int i = track->numOfClips() - 1; i >= 0; --i)
						{
							if (auto* sc = dynamic_cast<SampleClip*>(track->getClip(i)); sc && sc->sampleFile() == wavPath)
							{
								setTargetClip(sc);
								return;
							}
						}
					}
					m_standaloneBuffer = SampleBuffer::fromFile(wavPath);
					m_waveformWidget->setBuffer(m_standaloneBuffer);
					updateAnalysisLabel();
				}
			});
	}
}

AudioToolsDialog::~AudioToolsDialog()
{
	m_meterTimer.stop();
	onStopAuditionClicked();
	if (m_journal)
	{
		disconnect(m_journal, nullptr, this, nullptr);
	}
	if (m_targetClip)
	{
		disconnect(m_targetClip, nullptr, this, nullptr);
		m_targetClip = nullptr;
	}
	m_standaloneBuffer.reset();
}

void AudioToolsDialog::buildUi()
{
	auto* root = new QVBoxLayout(this);
	root->setSpacing(10);
	root->setContentsMargins(12, 12, 12, 12);

	// ------------------------------------------------------------------
	// 1. Live Audio Recorder Group
	// ------------------------------------------------------------------
	auto* recGroup = new QGroupBox(tr("Live Audio Recorder"), this);
	auto* recVBox = new QVBoxLayout(recGroup);
	recVBox->setSpacing(8);

	auto* recTopRow = new QHBoxLayout();
	recTopRow->addWidget(new QLabel(tr("Target Track:"), recGroup));
	m_trackCombo = new QComboBox(recGroup);
	m_trackCombo->setMinimumWidth(160);
	m_trackCombo->setToolTip(tr("Audio track in the Song Editor where new recordings, retrospective dumps, and inserted clips are placed"));
	recTopRow->addWidget(m_trackCombo);

	m_newTrackBtn = new QPushButton(tr("+ New Audio Track"), recGroup);
	m_newTrackBtn->setToolTip(tr("Create a new armed Sample Track in the Song Editor and select it for recording"));
	recTopRow->addWidget(m_newTrackBtn);

	recTopRow->addSpacing(8);
	recTopRow->addWidget(new QLabel(tr("Input:"), recGroup));
	m_inputModeCombo = new QComboBox(recGroup);
	m_inputModeCombo->addItem(tr("Stereo (L+R)"), static_cast<int>(InputChannelMode::Stereo));
	m_inputModeCombo->addItem(tr("Mono Left"), static_cast<int>(InputChannelMode::MonoLeft));
	m_inputModeCombo->addItem(tr("Mono Right"), static_cast<int>(InputChannelMode::MonoRight));
	m_inputModeCombo->addItem(tr("Mono Sum"), static_cast<int>(InputChannelMode::MonoSum));
	m_inputModeCombo->setToolTip(tr("Choose which hardware input channels to capture (use Mono Left/Right for single-mic or guitar interfaces)"));
	recTopRow->addWidget(m_inputModeCombo);

	recTopRow->addWidget(new QLabel(tr("In Gain:"), recGroup));
	m_inputGainSpin = new QDoubleSpinBox(recGroup);
	m_inputGainSpin->setRange(-24.0, 24.0);
	m_inputGainSpin->setSingleStep(0.5);
	m_inputGainSpin->setSuffix(QStringLiteral(" dB"));
	m_inputGainSpin->setToolTip(tr("Digital pre-recording input trim (-24 dB to +24 dB) applied before writing to disk"));
	recTopRow->addWidget(m_inputGainSpin);

	m_monitorCheck = new QCheckBox(tr("Monitor"), recGroup);
	m_monitorCheck->setToolTip(tr("Live Input Monitoring: hear your live microphone/instrument through the target track and its mixer FX chain"));
	recTopRow->addWidget(m_monitorCheck);
	recTopRow->addStretch(1);
	recVBox->addLayout(recTopRow);

	auto* recDevRow = new QHBoxLayout();
	recDevRow->addWidget(new QLabel(tr("Input Device:"), recGroup));
	m_inputDeviceCombo = new QComboBox(recGroup);
	m_inputDeviceCombo->setMinimumWidth(260);
	m_inputDeviceCombo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
	m_inputDeviceCombo->setToolTip(tr("Select live audio input device/port (switches immediately without restarting)"));
	recDevRow->addWidget(m_inputDeviceCombo, 1);

	m_refreshDevicesBtn = new QPushButton(tr("↻ Rescan"), recGroup);
	m_refreshDevicesBtn->setToolTip(tr("Rescan connected microphones and audio interfaces"));
	recDevRow->addWidget(m_refreshDevicesBtn);
	recVBox->addLayout(recDevRow);

	auto* recOptsRow = new QHBoxLayout();
	recOptsRow->addWidget(new QLabel(tr("Count-In:"), recGroup));
	m_countInCombo = new QComboBox(recGroup);
	m_countInCombo->addItem(tr("Off"), 0);
	m_countInCombo->addItem(tr("1 Bar"), 1);
	m_countInCombo->addItem(tr("2 Bars"), 2);
	m_countInCombo->setToolTip(tr("Audible metronome count-in bars before recording starts (works cleanly even at Bar 1)"));
	connect(m_countInCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
		if (auto* ae = Engine::audioEngine(); ae && ae->audioRecorder())
		{
			ae->audioRecorder()->setCountInBars(m_countInCombo->itemData(idx).toInt());
		}
	});
	recOptsRow->addWidget(m_countInCombo);

	recOptsRow->addSpacing(8);
	m_autoThreshCheck = new QCheckBox(tr("On Input"), recGroup);
	m_autoThreshCheck->setToolTip(tr("Threshold auto-start: stay armed and begin capturing the instant input level crosses the dB threshold"));
	recOptsRow->addWidget(m_autoThreshCheck);

	m_autoThreshSpin = new QDoubleSpinBox(recGroup);
	m_autoThreshSpin->setRange(-60.0, -3.0);
	m_autoThreshSpin->setSingleStep(1.0);
	m_autoThreshSpin->setValue(-36.0);
	m_autoThreshSpin->setSuffix(QStringLiteral(" dB"));
	m_autoThreshSpin->setEnabled(false);
	m_autoThreshSpin->setToolTip(tr("Input level threshold (dBFS) that triggers automatic recording when On Input is enabled"));
	recOptsRow->addWidget(m_autoThreshSpin);

	connect(m_autoThreshCheck, &QCheckBox::toggled, this, [this](bool en) {
		m_autoThreshSpin->setEnabled(en);
		if (auto* ae = Engine::audioEngine(); ae && ae->audioRecorder())
		{
			ae->audioRecorder()->setAutoThresholdEnabled(en);
		}
	});
	connect(m_autoThreshSpin, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [](double db) {
		if (auto* ae = Engine::audioEngine(); ae && ae->audioRecorder())
		{
			ae->audioRecorder()->setAutoThresholdDb(static_cast<float>(db));
		}
	});

	recOptsRow->addSpacing(8);
	m_latencyCompCheck = new QCheckBox(tr("Latency Comp"), recGroup);
	m_latencyCompCheck->setChecked(true);
	m_latencyCompCheck->setToolTip(tr("Automatically compensate round-trip audio buffer latency so recorded takes align to the grid"));
	recOptsRow->addWidget(m_latencyCompCheck);

	m_latencyOffsetSpin = new QDoubleSpinBox(recGroup);
	m_latencyOffsetSpin->setRange(-200.0, 200.0);
	m_latencyOffsetSpin->setSingleStep(1.0);
	m_latencyOffsetSpin->setValue(0.0);
	m_latencyOffsetSpin->setSuffix(QStringLiteral(" ms"));
	m_latencyOffsetSpin->setToolTip(tr("Manual round-trip latency calibration fine-tune (ms)"));
	recOptsRow->addWidget(m_latencyOffsetSpin);

	connect(m_latencyCompCheck, &QCheckBox::toggled, this, [this](bool en) {
		m_latencyOffsetSpin->setEnabled(en);
		if (auto* ae = Engine::audioEngine(); ae && ae->audioRecorder())
		{
			ae->audioRecorder()->setLatencyCompEnabled(en);
		}
	});
	connect(m_latencyOffsetSpin, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [](double ms) {
		if (auto* ae = Engine::audioEngine(); ae && ae->audioRecorder())
		{
			ae->audioRecorder()->setLatencyOffsetMs(static_cast<float>(ms));
		}
	});

	recOptsRow->addSpacing(8);
	m_loopAutoTakesCheck = new QCheckBox(tr("Loop Takes"), recGroup);
	m_loopAutoTakesCheck->setChecked(true);
	m_loopAutoTakesCheck->setToolTip(tr("Automatically split each Song loop cycle into sequential Take Lanes (1..N) for swipe comping"));
	connect(m_loopAutoTakesCheck, &QCheckBox::toggled, this, [](bool en) {
		if (auto* ae = Engine::audioEngine(); ae && ae->audioRecorder())
		{
			ae->audioRecorder()->setLoopAutoTakeLanes(en);
		}
	});
	recOptsRow->addWidget(m_loopAutoTakesCheck);

	m_punchInOutCheck = new QCheckBox(tr("Auto Punch"), recGroup);
	m_punchInOutCheck->setChecked(false);
	m_punchInOutCheck->setToolTip(tr("Auto Punch-In / Punch-Out between Song Loop markers with audible pre-roll clicks and clean post-roll"));
	connect(m_punchInOutCheck, &QCheckBox::toggled, this, [](bool en) {
		if (auto* ae = Engine::audioEngine(); ae && ae->audioRecorder())
		{
			ae->audioRecorder()->setPunchInOutEnabled(en);
		}
	});
	recOptsRow->addWidget(m_punchInOutCheck);

	recOptsRow->addStretch(1);

	m_dumpRetroBtn = new QPushButton(tr("⏪ Dump Last 20s"), recGroup);
	m_dumpRetroBtn->setToolTip(tr("Retrospective Capture: rescue the last 20 seconds of unrecorded audio input onto the selected track"));
	m_dumpRetroBtn->setStyleSheet(QStringLiteral(
		"QPushButton { background: #1e3a5f; color: #e0f2fe; border: 1px solid #38bdf8; }"
		"QPushButton:hover { background: #264c7d; }"));
	connect(m_dumpRetroBtn, &QPushButton::clicked, this, [this]() {
		if (auto* ae = Engine::audioEngine(); ae && ae->audioRecorder())
		{
			Song* song = Engine::getSong();
			const TimePos pos = song ? song->getPlayPos(Song::PlayMode::Song) : TimePos(0);
			RecordingResult rr = ae->audioRecorder()->dumpRetrospectiveCapture(selectedAudioTrack(), 20.0, pos);
			if (rr.ok && rr.createdClip)
			{
				refreshTrackList();
				setTargetClip(rr.createdClip);
			}
		}
	});
	recOptsRow->addWidget(m_dumpRetroBtn);
	recVBox->addLayout(recOptsRow);

	auto* recBotRow = new QHBoxLayout();
	m_recordBtn = new QPushButton(tr("● Record"), recGroup);
	m_recordBtn->setMinimumWidth(115);
	m_recordBtn->setToolTip(tr("Start or stop live audio recording onto the selected Target Track (Ctrl+R in Song Editor)"));
	m_recordBtn->setStyleSheet(QStringLiteral(
		"QPushButton { background: #c0392b; color: #ffffff; border: 1px solid #e74c3c; font-weight: bold; padding: 6px 14px; }"
		"QPushButton:hover { background: #e74c3c; }"));
	recBotRow->addWidget(m_recordBtn);

	m_splitTakeBtn = new QPushButton(tr("Split Take"), recGroup);
	m_splitTakeBtn->setEnabled(false);
	m_splitTakeBtn->setToolTip(tr("Finalize current take into a Take Lane for swipe comping and immediately start the next take"));
	connect(m_splitTakeBtn, &QPushButton::clicked, this, [this]() {
		if (auto* ae = Engine::audioEngine(); ae && ae->audioRecorder() && ae->audioRecorder()->isRecording())
		{
			Song* song = Engine::getSong();
			const TimePos nextPos = song ? song->getPlayPos(Song::PlayMode::Song) : TimePos(0);
			RecordingResult prev = ae->audioRecorder()->splitTake(nextPos, false, true);
			if (prev.createdClip)
			{
				setTargetClip(prev.createdClip);
			}
		}
	});
	recBotRow->addWidget(m_splitTakeBtn);

	m_recordTimeLabel = new QLabel(QStringLiteral("00:00.0"), recGroup);
	m_recordTimeLabel->setMinimumWidth(88);
	m_recordTimeLabel->setToolTip(tr("Elapsed recording time or live Count-In / Punch-In status"));
	m_recordTimeLabel->setStyleSheet(QStringLiteral("font-family: monospace; font-size: 13px; font-weight: bold; color: #f8fafc;"));
	recBotRow->addWidget(m_recordTimeLabel);

	m_inputMeter = new StereoInputMeterWidget(recGroup);
	m_inputMeter->setToolTip(tr("Real-time stereo input peak meter (dBFS) with red clip-hold indicator"));
	recBotRow->addWidget(m_inputMeter, 1);

	m_captureStatusLabel = new QLabel(recGroup);
	m_captureStatusLabel->setStyleSheet(QStringLiteral("color: #94a3b8; font-size: 11px;"));
	recBotRow->addWidget(m_captureStatusLabel);
	recVBox->addLayout(recBotRow);

	root->addWidget(recGroup);

	// ------------------------------------------------------------------
	// 2. Waveform & Audio Clip Editor
	// ------------------------------------------------------------------
	auto* waveGroup = new QGroupBox(tr("Waveform && Audio Clip Editor"), this);
	auto* waveVBox = new QVBoxLayout(waveGroup);
	waveVBox->setSpacing(6);

	auto* waveBar = new QHBoxLayout();
	m_auditionBtn = new QPushButton(tr("▶ Audition"), waveGroup);
	m_auditionBtn->setToolTip(tr("Preview the selected waveform region (or entire clip) with real-time clip properties applied"));

	m_stopAudBtn = new QPushButton(tr("■ Stop"), waveGroup);
	m_stopAudBtn->setEnabled(false);
	m_stopAudBtn->setToolTip(tr("Stop clip audition playback"));

	m_undoBtn = new QToolButton(waveGroup);
	m_undoBtn->setText(tr("↩"));
	m_undoBtn->setPopupMode(QToolButton::MenuButtonPopup);
	m_undoBtn->setEnabled(false);
	m_undoBtn->setToolTip(tr("Undo last waveform edit (Ctrl+Z) — click arrow to jump back multiple steps"));
	m_undoMenu = new QMenu(m_undoBtn);
	m_undoBtn->setMenu(m_undoMenu);

	m_redoBtn = new QToolButton(waveGroup);
	m_redoBtn->setText(tr("↪"));
	m_redoBtn->setPopupMode(QToolButton::MenuButtonPopup);
	m_redoBtn->setEnabled(false);
	m_redoBtn->setToolTip(tr("Redo waveform edit (Ctrl+Shift+Z / Ctrl+Y) — click arrow to jump forward multiple steps"));
	m_redoMenu = new QMenu(m_redoBtn);
	m_redoBtn->setMenu(m_redoMenu);

	auto* loadBtn = new QPushButton(tr("Load Audio..."), waveGroup);
	loadBtn->setToolTip(tr("Load an audio file (WAV, FLAC, OGG, Opus, MP3, AIFF, AU, CAF, VOX, DS) into the clip editor"));

	auto* saveBtn = new QPushButton(tr("Save WAV As..."), waveGroup);
	saveBtn->setToolTip(tr("Export the current edited waveform buffer to a new 32-bit float WAV file"));

	auto* insertBtn = new QPushButton(tr("Insert to Song"), waveGroup);
	insertBtn->setToolTip(tr("Place the current waveform buffer as a new Sample Clip at the Song Editor playhead on Target Track"));

	auto* detectTransBtn = new QPushButton(tr("Detect Transients"), waveGroup);
	detectTransBtn->setToolTip(tr("Analyze the waveform and mark percussive hit / onset positions as orange vertical slice guides"));
	connect(detectTransBtn, &QPushButton::clicked, this, [this]() {
		auto buf = activeBuffer();
		if (!buf || buf->empty()) { return; }
		auto markers = AudioTools::detectTransients(*buf, 0.5f, 60.0f);
		const int count = static_cast<int>(markers.size());
		m_waveformWidget->setTransientMarkers(std::move(markers));
		m_analysisLabel->setText(tr("Detected %1 transient%2").arg(count).arg(count == 1 ? QString() : QStringLiteral("s")));
	});

	m_zeroCrossCheck = new QCheckBox(tr("Snap Zero-Crossing"), waveGroup);
	m_zeroCrossCheck->setChecked(true);
	m_zeroCrossCheck->setToolTip(tr("Snap waveform selection edges to the nearest zero-crossing to avoid clicks when cropping or silencing"));

	waveBar->addWidget(m_auditionBtn);
	waveBar->addWidget(m_stopAudBtn);
	waveBar->addWidget(m_undoBtn);
	waveBar->addWidget(m_redoBtn);
	waveBar->addWidget(loadBtn);
	waveBar->addWidget(saveBtn);
	waveBar->addWidget(insertBtn);
	waveBar->addWidget(detectTransBtn);
	waveBar->addStretch(1);
	waveBar->addWidget(m_zeroCrossCheck);
	waveVBox->addLayout(waveBar);

	m_waveformWidget = new AudioWaveformEditorWidget(waveGroup);
	m_waveformWidget->setOnSelectionChanged([this]() { updateAnalysisLabel(); });
	waveVBox->addWidget(m_waveformWidget, 1);

	auto* infoRow = new QHBoxLayout();
	m_selectionLabel = new QLabel(tr("Selection: Entire Clip (drag waveform to select, right-click to clear)"), waveGroup);
	m_selectionLabel->setStyleSheet(QStringLiteral("color: #94a3b8; font-size: 11px;"));
	m_analysisLabel = new QLabel(waveGroup);
	m_analysisLabel->setStyleSheet(QStringLiteral("color: #38bdf8; font-family: monospace; font-size: 11px;"));
	infoRow->addWidget(m_selectionLabel);
	infoRow->addStretch(1);
	infoRow->addWidget(m_analysisLabel);
	waveVBox->addLayout(infoRow);

	// Destructive Waveform Tools row
	auto* toolsRow1 = new QHBoxLayout();
	auto* normBtn = new QPushButton(tr("Normalize"), waveGroup);
	normBtn->setToolTip(tr("Scale the selected region (or entire clip) so its loudest peak reaches -0.1 dBFS"));

	auto* dcBtn = new QPushButton(tr("Remove DC"), waveGroup);
	dcBtn->setToolTip(tr("Remove constant DC offset so the waveform is centered cleanly around zero"));

	auto* cropBtn = new QPushButton(tr("Crop Sel"), waveGroup);
	cropBtn->setToolTip(tr("Discard audio outside the dragged selection, keeping only the highlighted region"));

	auto* trimSilBtn = new QPushButton(tr("Trim Silence"), waveGroup);
	trimSilBtn->setToolTip(tr("Automatically trim leading and trailing silence below -60 dBFS"));

	auto* silenceBtn = new QPushButton(tr("Silence Sel"), waveGroup);
	silenceBtn->setToolTip(tr("Zero out (mute) the highlighted selection without changing clip length"));

	auto* fadeInBtn = new QPushButton(tr("Fade In Sel"), waveGroup);
	fadeInBtn->setToolTip(tr("Permanently bake a fade-in ramp across the selected region using the chosen Fade Curve"));

	auto* fadeOutBtn = new QPushButton(tr("Fade Out Sel"), waveGroup);
	fadeOutBtn->setToolTip(tr("Permanently bake a fade-out ramp across the selected region using the chosen Fade Curve"));

	auto* revSelBtn = new QPushButton(tr("Reverse Sel"), waveGroup);
	revSelBtn->setToolTip(tr("Permanently reverse audio playback within the selected region (or entire clip)"));

	auto* analyzeBtn = new QPushButton(tr("Detect Pitch && BPM"), waveGroup);
	analyzeBtn->setToolTip(tr("Measure Peak/RMS level, estimate fundamental musical pitch (note + cents), and detect loop tempo (BPM)"));
	analyzeBtn->setStyleSheet(QStringLiteral("QPushButton { background: #1e3a5f; border-color: #38bdf8; color: #e0f2fe; }"));

	toolsRow1->addWidget(normBtn);
	toolsRow1->addWidget(dcBtn);
	toolsRow1->addWidget(cropBtn);
	toolsRow1->addWidget(trimSilBtn);
	toolsRow1->addWidget(silenceBtn);
	toolsRow1->addWidget(fadeInBtn);
	toolsRow1->addWidget(fadeOutBtn);
	toolsRow1->addWidget(revSelBtn);
	toolsRow1->addWidget(analyzeBtn);
	waveVBox->addLayout(toolsRow1);

	// Time-Stretching & Pitch-Shifting (WSOLA, pitch-independent)
	auto* toolsRow2 = new QHBoxLayout();
	toolsRow2->addWidget(new QLabel(tr("Time & Pitch (WSOLA):"), waveGroup));

	auto* fitBarsCombo = new QComboBox(waveGroup);
	fitBarsCombo->addItem(tr("1/2 Bar"), 0.5);
	fitBarsCombo->addItem(tr("1 Bar"), 1.0);
	fitBarsCombo->addItem(tr("2 Bars"), 2.0);
	fitBarsCombo->addItem(tr("4 Bars"), 4.0);
	fitBarsCombo->addItem(tr("8 Bars"), 8.0);
	fitBarsCombo->setCurrentIndex(1);
	fitBarsCombo->setToolTip(tr("Target musical length in bars for WSOLA time-stretching"));

	auto* fitBarsBtn = new QPushButton(tr("Fit to Bars"), waveGroup);
	fitBarsBtn->setToolTip(tr("Time-stretch the clip to exactly match the chosen bar length at the current project tempo without changing pitch"));
	connect(fitBarsBtn, &QPushButton::clicked, this, [this, fitBarsCombo]() {
		auto buf = activeBuffer();
		if (!buf || buf->empty()) { return; }
		Song* song = Engine::getSong();
		const double bpm = song ? static_cast<double>(song->getTempo()) : 120.0;
		const int num = song ? song->getTimeSigModel().getNumerator() : 4;
		const int den = song ? song->getTimeSigModel().getDenominator() : 4;
		const double bars = fitBarsCombo->currentData().toDouble();
		applyBufferEdit(AudioTools::fitToBars(*buf, bars, bpm, num, den),
			tr("Fit to %1").arg(fitBarsCombo->currentText()));
	});

	auto* matchBpmBtn = new QPushButton(tr("Match Project BPM"), waveGroup);
	matchBpmBtn->setToolTip(tr("Auto-detect the clip's original BPM and time-stretch it to lock onto the project tempo without changing pitch"));
	connect(matchBpmBtn, &QPushButton::clicked, this, [this]() {
		auto buf = activeBuffer();
		if (!buf || buf->empty()) { return; }
		const float detected = AudioTools::estimateBpm(*buf);
		if (detected > 20.0f)
		{
			const double targetBpm = Engine::getSong() ? static_cast<double>(Engine::getSong()->getTempo()) : 120.0;
			applyBufferEdit(AudioTools::fitToTempo(*buf, detected, targetBpm),
				tr("Match BPM (%1 → %2)").arg(detected, 0, 'f', 1).arg(targetBpm, 0, 'f', 1));
		}
	});

	auto* stretchSpin = new QDoubleSpinBox(waveGroup);
	stretchSpin->setRange(0.25, 4.0);
	stretchSpin->setSingleStep(0.05);
	stretchSpin->setValue(1.0);
	stretchSpin->setSuffix(QStringLiteral("x"));
	stretchSpin->setToolTip(tr("WSOLA time-stretch factor: <1.0x makes audio faster/shorter, >1.0x makes audio slower/longer while keeping pitch"));

	auto* stretchBtn = new QPushButton(tr("Stretch"), waveGroup);
	stretchBtn->setToolTip(tr("Apply WSOLA time-stretching by the chosen speed factor while preserving musical pitch"));
	connect(stretchBtn, &QPushButton::clicked, this, [this, stretchSpin]() {
		auto buf = activeBuffer();
		if (!buf || buf->empty()) { return; }
		applyBufferEdit(AudioTools::timeStretch(*buf, stretchSpin->value()),
			tr("Time Stretch (%1x)").arg(stretchSpin->value(), 0, 'f', 2));
	});

	auto* shiftPitchSpin = new QDoubleSpinBox(waveGroup);
	shiftPitchSpin->setRange(-24.0, 24.0);
	shiftPitchSpin->setSingleStep(1.0);
	shiftPitchSpin->setValue(0.0);
	shiftPitchSpin->setSuffix(QStringLiteral(" st"));
	shiftPitchSpin->setToolTip(tr("Semitone pitch shift (-24 to +24 st) applied while keeping the clip's exact duration"));

	auto* shiftPitchBtn = new QPushButton(tr("Pitch Shift (Keep Len)"), waveGroup);
	shiftPitchBtn->setToolTip(tr("Shift clip pitch by the chosen semitones using WSOLA while preserving its original length"));
	connect(shiftPitchBtn, &QPushButton::clicked, this, [this, shiftPitchSpin]() {
		auto buf = activeBuffer();
		if (!buf || buf->empty()) { return; }
		const double st = shiftPitchSpin->value();
		applyBufferEdit(AudioTools::pitchShiftPreserveDuration(*buf, static_cast<float>(st)),
			tr("Pitch Shift (%1%2 st)").arg(st >= 0.0 ? QStringLiteral("+") : QString()).arg(st, 0, 'f', 1));
	});

	toolsRow2->addWidget(fitBarsCombo);
	toolsRow2->addWidget(fitBarsBtn);
	toolsRow2->addWidget(matchBpmBtn);
	toolsRow2->addSpacing(6);
	toolsRow2->addWidget(stretchSpin);
	toolsRow2->addWidget(stretchBtn);
	toolsRow2->addSpacing(6);
	toolsRow2->addWidget(shiftPitchSpin);
	toolsRow2->addWidget(shiftPitchBtn);
	toolsRow2->addStretch(1);
	waveVBox->addLayout(toolsRow2);

	root->addWidget(waveGroup, 1);

	// ------------------------------------------------------------------
	// 3. Non-Destructive Audio Clip Properties (Real-Time)
	// ------------------------------------------------------------------
	auto* propsGroup = new QGroupBox(tr("Non-Destructive Clip Properties (Real-Time)"), this);
	auto* propsVBox = new QVBoxLayout(propsGroup);
	propsVBox->setSpacing(6);

	auto* pRow1 = new QHBoxLayout();
	pRow1->addWidget(new QLabel(tr("Clip Gain:"), propsGroup));
	m_clipGainSpin = new QDoubleSpinBox(propsGroup);
	m_clipGainSpin->setRange(-36.0, 24.0);
	m_clipGainSpin->setSingleStep(0.5);
	m_clipGainSpin->setSuffix(QStringLiteral(" dB"));
	m_clipGainSpin->setToolTip(tr("Real-time clip volume trim (-36 dB to +24 dB) — adjusts playback without modifying the source audio"));
	pRow1->addWidget(m_clipGainSpin);

	pRow1->addWidget(new QLabel(tr("Pitch:"), propsGroup));
	m_clipPitchSpin = new QDoubleSpinBox(propsGroup);
	m_clipPitchSpin->setRange(-24.0, 24.0);
	m_clipPitchSpin->setSingleStep(1.0);
	m_clipPitchSpin->setSuffix(QStringLiteral(" st"));
	m_clipPitchSpin->setToolTip(tr("Real-time resample pitch shift in semitones (-24 to +24 st; also scales playback speed like tape/varispeed)"));
	pRow1->addWidget(m_clipPitchSpin);

	pRow1->addWidget(new QLabel(tr("Fade In:"), propsGroup));
	m_fadeInSpin = new QDoubleSpinBox(propsGroup);
	m_fadeInSpin->setRange(0.0, 10000.0);
	m_fadeInSpin->setSingleStep(10.0);
	m_fadeInSpin->setSuffix(QStringLiteral(" ms"));
	m_fadeInSpin->setToolTip(tr("Non-destructive fade-in duration (ms) applied smoothly at the start of the clip during playback"));
	pRow1->addWidget(m_fadeInSpin);

	pRow1->addWidget(new QLabel(tr("Fade Out:"), propsGroup));
	m_fadeOutSpin = new QDoubleSpinBox(propsGroup);
	m_fadeOutSpin->setRange(0.0, 10000.0);
	m_fadeOutSpin->setSingleStep(10.0);
	m_fadeOutSpin->setSuffix(QStringLiteral(" ms"));
	m_fadeOutSpin->setToolTip(tr("Non-destructive fade-out duration (ms) applied smoothly at the end of the clip during playback"));
	pRow1->addWidget(m_fadeOutSpin);

	pRow1->addWidget(new QLabel(tr("Curve:"), propsGroup));
	m_fadeCurveCombo = new QComboBox(propsGroup);
	m_fadeCurveCombo->addItem(tr("Linear"), static_cast<int>(FadeCurve::Linear));
	m_fadeCurveCombo->addItem(tr("Smooth"), static_cast<int>(FadeCurve::Smooth));
	m_fadeCurveCombo->addItem(tr("Exponential"), static_cast<int>(FadeCurve::Exponential));
	m_fadeCurveCombo->setCurrentIndex(1);
	m_fadeCurveCombo->setToolTip(tr("Fade curve shape (Linear, S-curve Smooth, or Exponential) for clip fades and fade tools"));
	pRow1->addWidget(m_fadeCurveCombo);

	pRow1->addWidget(new QLabel(tr("Declick:"), propsGroup));
	m_declickCombo = new QComboBox(propsGroup);
	m_declickCombo->addItem(tr("None"), static_cast<int>(DeclickMode::None));
	m_declickCombo->addItem(tr("Transient (2 ms)"), static_cast<int>(DeclickMode::Transient));
	m_declickCombo->addItem(tr("Generic (5 ms)"), static_cast<int>(DeclickMode::Generic));
	m_declickCombo->addItem(tr("Smooth (15 ms)"), static_cast<int>(DeclickMode::Smooth));
	m_declickCombo->setToolTip(tr("Automatic micro-fade ramp at clip start/end to eliminate pops and clicks at slice or splice edges"));
	pRow1->addWidget(m_declickCombo);
	propsVBox->addLayout(pRow1);

	auto* pRow2 = new QHBoxLayout();
	m_reverseCheck = new QCheckBox(tr("Reverse"), propsGroup);
	m_reverseCheck->setToolTip(tr("Play the clip backwards in real time without altering the original audio buffer"));

	m_phaseCheck = new QCheckBox(tr("Invert Polarity (Ø)"), propsGroup);
	m_phaseCheck->setToolTip(tr("Flip audio waveform polarity (180° phase invert) to fix phase cancellation with layered microphones or drums"));

	m_swapCheck = new QCheckBox(tr("Swap L↔R"), propsGroup);
	m_swapCheck->setToolTip(tr("Swap Left and Right stereo channels during playback"));

	m_monoCheck = new QCheckBox(tr("Mono Sum"), propsGroup);
	m_monoCheck->setToolTip(tr("Sum Left and Right channels to centered mono ((L+R)/2) during playback"));

	auto* resetBtn = new QPushButton(tr("Reset Clip Props"), propsGroup);
	resetBtn->setToolTip(tr("Reset all non-destructive clip properties (Gain, Pitch, Fades, Declick, Reverse, Polarity, Swap, Mono) back to defaults"));

	pRow2->addWidget(m_reverseCheck);
	pRow2->addWidget(m_phaseCheck);
	pRow2->addWidget(m_swapCheck);
	pRow2->addWidget(m_monoCheck);
	pRow2->addStretch(1);
	pRow2->addWidget(resetBtn);
	propsVBox->addLayout(pRow2);

	// Row 3: Real-Time Elastic / Warp (Non-Destructive BPM Lock & Independent Pitch)
	auto* pRowWarp = new QHBoxLayout();
	m_warpToggleBtn = new QPushButton(tr("⚡ Warp"), propsGroup);
	m_warpToggleBtn->setCheckable(true);
	m_warpToggleBtn->setToolTip(tr("Lock clip tempo to project BPM in real time without modifying the source audio. "
		"In Tonal/Beats modes, Pitch shifts key independently of speed!"));
	m_warpToggleBtn->setStyleSheet(QStringLiteral(
		"QPushButton { padding: 3px 10px; font-weight: bold; }"
		"QPushButton:checked { background: #0284c7; color: #f0f9ff; border: 1px solid #38bdf8; }"));
	pRowWarp->addWidget(m_warpToggleBtn);

	pRowWarp->addWidget(new QLabel(tr("Mode:"), propsGroup));
	m_warpModeCombo = new QComboBox(propsGroup);
	m_warpModeCombo->addItem(tr("Tonal (Backing/Vocals)"), static_cast<int>(WarpMode::Tonal));
	m_warpModeCombo->addItem(tr("Beats (Drums)"), static_cast<int>(WarpMode::Beats));
	m_warpModeCombo->addItem(tr("Re-Pitch (Tape)"), static_cast<int>(WarpMode::RePitch));
	m_warpModeCombo->setToolTip(tr("Elastic stretching algorithm: Tonal (48 ms WSOLA for backing tracks/vocals), "
		"Beats (24 ms WSOLA for percussion), or Re-Pitch (classic speed+pitch resampling)"));
	pRowWarp->addWidget(m_warpModeCombo);

	pRowWarp->addWidget(new QLabel(tr("Source BPM:"), propsGroup));
	m_sourceBpmSpin = new QDoubleSpinBox(propsGroup);
	m_sourceBpmSpin->setRange(20.0, 300.0);
	m_sourceBpmSpin->setDecimals(2);
	m_sourceBpmSpin->setSingleStep(1.0);
	m_sourceBpmSpin->setValue(120.0);
	m_sourceBpmSpin->setSuffix(QStringLiteral(" BPM"));
	m_sourceBpmSpin->setToolTip(tr("Original tempo of this audio clip; OpenLoops stretches it live to match your project BPM"));
	pRowWarp->addWidget(m_sourceBpmSpin);

	m_detectBpmBtn = new QPushButton(tr("Detect"), propsGroup);
	m_detectBpmBtn->setToolTip(tr("Auto-estimate original BPM of this clip"));
	pRowWarp->addWidget(m_detectBpmBtn);

	m_halfBpmBtn = new QPushButton(tr("÷2"), propsGroup);
	m_halfBpmBtn->setFixedWidth(40);
	m_halfBpmBtn->setToolTip(tr("Halve Source BPM (plays twice as fast)"));
	pRowWarp->addWidget(m_halfBpmBtn);

	m_doubleBpmBtn = new QPushButton(tr("×2"), propsGroup);
	m_doubleBpmBtn->setFixedWidth(40);
	m_doubleBpmBtn->setToolTip(tr("Double Source BPM (plays half as fast)"));
	pRowWarp->addWidget(m_doubleBpmBtn);

	m_autoWarpMarkersBtn = new QPushButton(tr("+ Markers"), propsGroup);
	m_autoWarpMarkersBtn->setToolTip(tr("Auto-detect transients and place quantized Warp Markers on the beat grid "
		"(double-click top ruler or Ctrl+click waveform to add, drag flags to adjust, right-click to delete)"));
	pRowWarp->addWidget(m_autoWarpMarkersBtn);

	m_clearWarpMarkersBtn = new QPushButton(tr("Clear"), propsGroup);
	m_clearWarpMarkersBtn->setToolTip(tr("Remove all Warp Markers from this clip"));
	pRowWarp->addWidget(m_clearWarpMarkersBtn);

	m_warpInfoLabel = new QLabel(propsGroup);
	m_warpInfoLabel->setStyleSheet(QStringLiteral("color: #38bdf8; font-size: 11px;"));
	pRowWarp->addWidget(m_warpInfoLabel);
	pRowWarp->addStretch(1);
	propsVBox->addLayout(pRowWarp);

	root->addWidget(propsGroup);

	// ------------------------------------------------------------------
	// Connections
	// ------------------------------------------------------------------
	connect(m_newTrackBtn, &QPushButton::clicked, this, &AudioToolsDialog::onNewAudioTrackClicked);
	connect(m_trackCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, &AudioToolsDialog::onTrackComboChanged);
	connect(m_inputDeviceCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, &AudioToolsDialog::onInputDeviceChanged);
	connect(m_refreshDevicesBtn, &QPushButton::clicked, this, &AudioToolsDialog::refreshInputDevices);
	connect(m_inputModeCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, &AudioToolsDialog::onInputModeChanged);
	connect(m_inputGainSpin, qOverload<double>(&QDoubleSpinBox::valueChanged), this, &AudioToolsDialog::onInputGainChanged);
	connect(m_monitorCheck, &QCheckBox::toggled, this, &AudioToolsDialog::onMonitorToggled);
	connect(m_recordBtn, &QPushButton::clicked, this, &AudioToolsDialog::onRecordToggleClicked);

	connect(m_auditionBtn, &QPushButton::clicked, this, &AudioToolsDialog::onAuditionClicked);
	connect(m_stopAudBtn, &QPushButton::clicked, this, &AudioToolsDialog::onStopAuditionClicked);
	connect(m_undoBtn, &QToolButton::clicked, this, &AudioToolsDialog::onUndoClicked);
	connect(m_redoBtn, &QToolButton::clicked, this, &AudioToolsDialog::onRedoClicked);
	connect(loadBtn, &QPushButton::clicked, this, &AudioToolsDialog::onLoadFileClicked);
	connect(saveBtn, &QPushButton::clicked, this, &AudioToolsDialog::onSaveWavClicked);
	connect(insertBtn, &QPushButton::clicked, this, &AudioToolsDialog::onInsertToSongClicked);
	connect(m_zeroCrossCheck, &QCheckBox::toggled, this, [this](bool c) {
		m_waveformWidget->setZeroCrossingSnap(c);
	});

	connect(normBtn, &QPushButton::clicked, this, &AudioToolsDialog::onToolNormalize);
	connect(dcBtn, &QPushButton::clicked, this, &AudioToolsDialog::onToolRemoveDc);
	connect(cropBtn, &QPushButton::clicked, this, &AudioToolsDialog::onToolCropSelection);
	connect(trimSilBtn, &QPushButton::clicked, this, &AudioToolsDialog::onToolTrimSilence);
	connect(silenceBtn, &QPushButton::clicked, this, &AudioToolsDialog::onToolSilenceSelection);
	connect(fadeInBtn, &QPushButton::clicked, this, &AudioToolsDialog::onToolFadeInSelection);
	connect(fadeOutBtn, &QPushButton::clicked, this, &AudioToolsDialog::onToolFadeOutSelection);
	connect(revSelBtn, &QPushButton::clicked, this, &AudioToolsDialog::onToolReverseSelection);
	connect(analyzeBtn, &QPushButton::clicked, this, &AudioToolsDialog::onToolAnalyze);

	connect(m_clipGainSpin, qOverload<double>(&QDoubleSpinBox::valueChanged), this, &AudioToolsDialog::onClipPropertyChanged);
	connect(m_clipPitchSpin, qOverload<double>(&QDoubleSpinBox::valueChanged), this, &AudioToolsDialog::onClipPropertyChanged);
	connect(m_fadeInSpin, qOverload<double>(&QDoubleSpinBox::valueChanged), this, &AudioToolsDialog::onClipPropertyChanged);
	connect(m_fadeOutSpin, qOverload<double>(&QDoubleSpinBox::valueChanged), this, &AudioToolsDialog::onClipPropertyChanged);
	connect(m_fadeCurveCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, &AudioToolsDialog::onClipPropertyChanged);
	connect(m_declickCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, &AudioToolsDialog::onClipPropertyChanged);
	connect(m_reverseCheck, &QCheckBox::toggled, this, &AudioToolsDialog::onClipPropertyChanged);
	connect(m_phaseCheck, &QCheckBox::toggled, this, &AudioToolsDialog::onClipPropertyChanged);
	connect(m_swapCheck, &QCheckBox::toggled, this, &AudioToolsDialog::onClipPropertyChanged);
	connect(m_monoCheck, &QCheckBox::toggled, this, &AudioToolsDialog::onClipPropertyChanged);
	connect(m_warpToggleBtn, &QPushButton::toggled, this, &AudioToolsDialog::onClipPropertyChanged);
	connect(m_warpModeCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, &AudioToolsDialog::onClipPropertyChanged);
	connect(m_sourceBpmSpin, qOverload<double>(&QDoubleSpinBox::valueChanged), this, &AudioToolsDialog::onClipPropertyChanged);
	connect(m_detectBpmBtn, &QPushButton::clicked, this, [this]() {
		if (!m_targetClip) { return; }
		auto buf = activeBuffer();
		if (!buf || buf->empty()) { return; }
		const float detected = AudioTools::estimateBpm(*buf);
		if (detected >= 20.0f && detected <= 300.0f)
		{
			m_sourceBpmSpin->setValue(static_cast<double>(detected));
			if (m_analysisLabel)
			{
				m_analysisLabel->setText(tr("Detected Source BPM: %1 BPM").arg(detected, 0, 'f', 1));
			}
		}
		else if (m_analysisLabel)
		{
			m_analysisLabel->setText(tr("Could not detect clear tempo — enter Source BPM manually"));
		}
	});
	connect(m_halfBpmBtn, &QPushButton::clicked, this, [this]() {
		if (!m_sourceBpmSpin) { return; }
		m_sourceBpmSpin->setValue(std::clamp(m_sourceBpmSpin->value() * 0.5, 20.0, 300.0));
	});
	connect(m_doubleBpmBtn, &QPushButton::clicked, this, [this]() {
		if (!m_sourceBpmSpin) { return; }
		m_sourceBpmSpin->setValue(std::clamp(m_sourceBpmSpin->value() * 2.0, 20.0, 300.0));
	});
	auto pushWarpUndo = [this](const QString& label, const ClipPropsSnapshot& before) {
		if (!m_targetClip) { return; }
		const ClipPropsSnapshot after = captureClipProps(m_targetClip);
		m_lastClipProps = after;
		syncControlsFromClip();
		if (before == after) { return; }
		if (auto* journal = Engine::projectJournal();
			journal && journal->isJournalling() && !journal->isApplyingHistory())
		{
			QPointer<AudioToolsDialog> safeDlg(this);
			QPointer<SampleClip> safeClip(m_targetClip);
			auto applyPropsState = [safeDlg, safeClip](const ClipPropsSnapshot& snap) {
				if (!safeClip) { return; }
				if (safeDlg) { safeDlg->m_applyingInternalEdit = true; }
				applyClipProps(safeClip, snap);
				if (safeDlg)
				{
					safeDlg->m_applyingInternalEdit = false;
					safeDlg->syncControlsFromClip();
				}
			};
			journal->pushCommand(
				label,
				[applyPropsState, before]() { applyPropsState(before); },
				[applyPropsState, after]() { applyPropsState(after); },
				QStringLiteral("Audio"));
		}
	};

	connect(m_autoWarpMarkersBtn, &QPushButton::clicked, this, [this, pushWarpUndo]() {
		if (!m_targetClip) { return; }
		const ClipPropsSnapshot before = m_lastClipProps;
		m_applyingInternalEdit = true;
		m_targetClip->autoDetectWarpMarkers(0.45f);
		m_applyingInternalEdit = false;
		pushWarpUndo(tr("Auto-Detect Warp Markers"), before);
	});
	connect(m_clearWarpMarkersBtn, &QPushButton::clicked, this, [this, pushWarpUndo]() {
		if (!m_targetClip) { return; }
		const ClipPropsSnapshot before = m_lastClipProps;
		m_applyingInternalEdit = true;
		m_targetClip->clearWarpMarkers();
		m_applyingInternalEdit = false;
		pushWarpUndo(tr("Clear Warp Markers"), before);
	});
	m_waveformWidget->setOnWarpMarkersChanged([this, pushWarpUndo](const std::vector<WarpMarker>& markers) {
		if (!m_targetClip) { return; }
		const ClipPropsSnapshot before = m_lastClipProps;
		m_applyingInternalEdit = true;
		m_targetClip->setWarpMarkers(markers);
		m_applyingInternalEdit = false;
		pushWarpUndo(tr("Edit Warp Markers"), before);
	});
	connect(resetBtn, &QPushButton::clicked, this, &AudioToolsDialog::onResetPropertiesClicked);
}

void AudioToolsDialog::setTargetClip(SampleClip* clip)
{
	const bool clipChanged = (m_targetClip != clip);
	onStopAuditionClicked();

	if (m_targetClip && clipChanged)
	{
		disconnect(m_targetClip, nullptr, this, nullptr);
	}

	m_loopDeckEngine.clear();
	m_loopDeckLoopId = 0;
	m_loopDeckLayerId = 0;
	m_loopLayerLabel.clear();

	m_targetClip = clip;
	if (clip)
	{
		if (auto* parentTrack = dynamic_cast<SampleTrack*>(clip->getTrack()))
		{
			m_preferredTrack = parentTrack;
		}
		if (clipChanged)
		{
			connect(clip, &SampleClip::sampleChanged, this, &AudioToolsDialog::onExternalClipSampleChanged);
			connect(clip, &QObject::destroyed, this, &AudioToolsDialog::onTargetClipDestroyed);
		}
		m_standaloneBuffer = clip->sample().shareBuffer();
	}

	setWindowTitle(tr("Audio Recorder & Clip Editor"));
	refreshTrackList();
	syncControlsFromClip();
	updateAnalysisLabel();
	updateUndoRedoUi();
}

void AudioToolsDialog::setTargetLoopLayer(LoopDeckEngine* engine, uint32_t loopId, uint32_t layerId)
{
	onStopAuditionClicked();
	if (m_targetClip)
	{
		disconnect(m_targetClip, nullptr, this, nullptr);
		m_targetClip.clear();
	}

	m_loopDeckEngine = engine;
	m_loopDeckLoopId = loopId;
	m_loopDeckLayerId = layerId;
	m_loopLayerLabel.clear();

	if (engine && loopId != 0 && layerId != 0)
	{
		LoopSlotConfig cfg;
		engine->getLoopConfig(loopId, cfg);
		std::vector<AudioLoopLayer> layers;
		if (engine->getAudioLayers(loopId, layers))
		{
			for (const auto& layer : layers)
			{
				if (layer.id == layerId && layer.samples && !layer.samples->empty())
				{
					m_standaloneBuffer = std::make_shared<SampleBuffer>(
						*layer.samples,
						static_cast<int>(layer.sampleRate > 0 ? layer.sampleRate : 48000),
						layer.wavPath);
					m_loopLayerLabel = QStringLiteral("%1 · %2").arg(cfg.name, layer.name);
					setWindowTitle(tr("Audio Editor — Loop Layer: %1").arg(m_loopLayerLabel));
					break;
				}
			}
		}
	}

	refreshTrackList();
	syncControlsFromClip();
	updateAnalysisLabel();
	updateUndoRedoUi();
}

SampleClip* AudioToolsDialog::targetClip() const
{
	return m_targetClip.data();
}

void AudioToolsDialog::selectAudioTrack(SampleTrack* track)
{
	m_preferredTrack = track;
	refreshTrackList();
}

void AudioToolsDialog::refreshState()
{
	refreshTrackList();
	refreshInputDevices();
	syncControlsFromClip();
	updateAnalysisLabel();
	updateUndoRedoUi();

	if (AudioEngine* ae = Engine::audioEngine())
	{
		if (AudioRecorder* rec = ae->audioRecorder())
		{
			if (!rec->isRetroCaptureEnabled()) { rec->setRetroCaptureEnabled(true); }
			QSignalBlocker b1(m_inputModeCombo);
			QSignalBlocker b2(m_inputGainSpin);
			QSignalBlocker b3(m_countInCombo);
			QSignalBlocker b4(m_autoThreshCheck);
			QSignalBlocker b5(m_autoThreshSpin);
			QSignalBlocker b6(m_latencyCompCheck);
			QSignalBlocker b7(m_latencyOffsetSpin);
			QSignalBlocker b8(m_loopAutoTakesCheck);
			QSignalBlocker b9(m_punchInOutCheck);
			m_inputModeCombo->setCurrentIndex(static_cast<int>(rec->inputChannelMode()));
			m_inputGainSpin->setValue(rec->inputGainDb());
			const int ciIdx = m_countInCombo->findData(rec->countInBars());
			if (ciIdx >= 0) { m_countInCombo->setCurrentIndex(ciIdx); }
			m_autoThreshCheck->setChecked(rec->isAutoThresholdEnabled());
			m_autoThreshSpin->setEnabled(rec->isAutoThresholdEnabled());
			m_autoThreshSpin->setValue(rec->autoThresholdDb());
			m_latencyCompCheck->setChecked(rec->isLatencyCompEnabled());
			m_latencyOffsetSpin->setEnabled(rec->isLatencyCompEnabled());
			m_latencyOffsetSpin->setValue(rec->latencyOffsetMs());
			m_loopAutoTakesCheck->setChecked(rec->isLoopAutoTakeLanes());
			m_punchInOutCheck->setChecked(rec->isPunchInOutEnabled());
		}
	}
}

void AudioToolsDialog::showEvent(QShowEvent* event)
{
	QDialog::showEvent(event);
	refreshState();
	m_meterTimer.start();
}

void AudioToolsDialog::hideEvent(QHideEvent* event)
{
	m_meterTimer.stop();
	onStopAuditionClicked();
	QDialog::hideEvent(event);
}

void AudioToolsDialog::refreshTrackList()
{
	QSignalBlocker blocker(m_trackCombo);
	SampleTrack* prev = m_preferredTrack ? m_preferredTrack.data() : selectedAudioTrack();
	m_trackCombo->clear();

	Song* song = Engine::getSong();
	if (!song) { return; }

	int selectIdx = -1;
	int armedIdx = -1;
	for (Track* t : song->tracks())
	{
		if (auto* st = dynamic_cast<SampleTrack*>(t))
		{
			const int idx = m_trackCombo->count();
			m_trackCombo->addItem(st->name(), QVariant::fromValue<quintptr>(reinterpret_cast<quintptr>(st)));
			if (st == prev) { selectIdx = idx; }
			if (armedIdx < 0 && st->isRecordArmed()) { armedIdx = idx; }
		}
	}

	if (selectIdx >= 0) { m_trackCombo->setCurrentIndex(selectIdx); }
	else if (armedIdx >= 0) { m_trackCombo->setCurrentIndex(armedIdx); }

	if (SampleTrack* cur = selectedAudioTrack())
	{
		QSignalBlocker bm(m_monitorCheck);
		m_monitorCheck->setChecked(cur->isMonitorInput());
	}
}

void AudioToolsDialog::refreshInputDevices()
{
	if (!m_inputDeviceCombo) { return; }
	QSignalBlocker b(m_inputDeviceCombo);
	m_inputDeviceCombo->clear();

	AudioEngine* ae = Engine::audioEngine();
	AudioDevice* dev = ae ? ae->audioDev() : nullptr;
	if (!ae || !dev)
	{
		m_inputDeviceCombo->addItem(tr("No audio backend active"));
		m_inputDeviceCombo->setEnabled(false);
		m_captureStatusLabel->setStyleSheet(QStringLiteral("color: #f87171; font-size: 11px;"));
		m_captureStatusLabel->setText(tr("No Audio Backend"));
		return;
	}

	if (!dev->supportsCapture())
	{
		dev->ensureCaptureReady();
	}

	const QStringList devices = dev->availableCaptureDevices();
	const bool capReady = dev->supportsCapture();
	const bool canSwitch = capReady || !devices.isEmpty();

	if (!canSwitch)
	{
		m_inputDeviceCombo->addItem(tr("No capture on %1 — switch to ALSA / SDL / JACK / PortAudio in Settings").arg(ae->audioDevName()));
		m_inputDeviceCombo->setEnabled(false);
		m_captureStatusLabel->setStyleSheet(QStringLiteral("color: #fbbf24; font-size: 11px;"));
		m_captureStatusLabel->setText(tr("No Capture Backend (%1 — switch to ALSA / SDL / JACK / PortAudio)").arg(ae->audioDevName()));
		return;
	}

	m_inputDeviceCombo->setEnabled(true);
	m_inputDeviceCombo->addItem(tr("[System Default]"), QString());
	for (const QString& d : devices)
	{
		m_inputDeviceCombo->addItem(d, d);
	}

	const QString activeDev = dev->currentCaptureDevice();
	int matchIdx = m_inputDeviceCombo->findData(activeDev);
	if (matchIdx < 0 && !activeDev.isEmpty())
	{
		m_inputDeviceCombo->addItem(activeDev, activeDev);
		matchIdx = m_inputDeviceCombo->count() - 1;
	}
	m_inputDeviceCombo->setCurrentIndex(matchIdx >= 0 ? matchIdx : 0);

	if (capReady)
	{
		m_captureStatusLabel->setStyleSheet(QStringLiteral("color: #4ade80; font-size: 11px;"));
		m_captureStatusLabel->setText(tr("Input Ready (%1)").arg(ae->audioDevName()));
	}
	else
	{
		m_captureStatusLabel->setStyleSheet(QStringLiteral("color: #fbbf24; font-size: 11px;"));
		m_captureStatusLabel->setText(tr("Select an input device (%1)").arg(ae->audioDevName()));
	}
}

SampleTrack* AudioToolsDialog::selectedAudioTrack() const
{
	if (!m_trackCombo || m_trackCombo->currentIndex() < 0) { return nullptr; }
	const quintptr ptr = m_trackCombo->currentData().value<quintptr>();
	auto* candidate = reinterpret_cast<SampleTrack*>(ptr);
	if (!candidate || !Engine::getSong()) { return nullptr; }
	// Verify track still exists in Song
	for (Track* t : Engine::getSong()->tracks())
	{
		if (t == candidate) { return candidate; }
	}
	return nullptr;
}

AudioToolsDialog::ClipPropsSnapshot AudioToolsDialog::captureClipProps(SampleClip* clip)
{
	ClipPropsSnapshot snap;
	if (!clip) { return snap; }
	snap.gainDb = clip->gainDb();
	snap.pitchSemitones = clip->pitchSemitones();
	snap.fadeInMs = clip->fadeInMs();
	snap.fadeOutMs = clip->fadeOutMs();
	snap.fadeCurve = clip->fadeCurve();
	snap.declickMode = clip->declickMode();
	snap.reversed = clip->sample().reversed();
	snap.invertPhase = clip->invertPhase();
	snap.swapStereo = clip->swapStereo();
	snap.monoSum = clip->monoSum();
	snap.warpMode = clip->warpMode();
	snap.sourceBpm = clip->sourceBpm();
	snap.warpMarkers = clip->warpMarkers();
	return snap;
}

void AudioToolsDialog::applyClipProps(SampleClip* clip, const ClipPropsSnapshot& props)
{
	if (!clip) { return; }
	clip->setGainDb(props.gainDb);
	clip->setPitchSemitones(props.pitchSemitones);
	clip->setFadeInMs(props.fadeInMs);
	clip->setFadeOutMs(props.fadeOutMs);
	clip->setFadeCurve(props.fadeCurve);
	clip->setDeclickMode(props.declickMode);
	if (clip->sample().reversed() != props.reversed)
	{
		clip->sample().setReversed(props.reversed);
		emit clip->sampleChanged();
	}
	clip->setInvertPhase(props.invertPhase);
	clip->setSwapStereo(props.swapStereo);
	clip->setMonoSum(props.monoSum);
	clip->setSourceBpm(props.sourceBpm);
	clip->setWarpMarkers(props.warpMarkers);
	clip->setWarpMode(props.warpMode);
}

void AudioToolsDialog::syncControlsFromClip()
{
	m_updatingControls = true;
	const bool hasClip = !m_targetClip.isNull();
	m_clipGainSpin->setEnabled(hasClip);
	m_clipPitchSpin->setEnabled(hasClip);
	m_fadeInSpin->setEnabled(hasClip);
	m_fadeOutSpin->setEnabled(hasClip);
	m_fadeCurveCombo->setEnabled(hasClip);
	m_declickCombo->setEnabled(hasClip);
	m_reverseCheck->setEnabled(hasClip);
	m_phaseCheck->setEnabled(hasClip);
	m_swapCheck->setEnabled(hasClip);
	m_monoCheck->setEnabled(hasClip);
	if (m_warpToggleBtn) { m_warpToggleBtn->setEnabled(hasClip); }
	if (m_warpModeCombo) { m_warpModeCombo->setEnabled(hasClip); }
	if (m_sourceBpmSpin) { m_sourceBpmSpin->setEnabled(hasClip); }
	if (m_detectBpmBtn) { m_detectBpmBtn->setEnabled(hasClip); }
	if (m_halfBpmBtn) { m_halfBpmBtn->setEnabled(hasClip); }
	if (m_doubleBpmBtn) { m_doubleBpmBtn->setEnabled(hasClip); }
	if (m_autoWarpMarkersBtn) { m_autoWarpMarkersBtn->setEnabled(hasClip); }
	if (m_clearWarpMarkersBtn) { m_clearWarpMarkersBtn->setEnabled(hasClip && !m_targetClip->warpMarkers().empty()); }

	if (hasClip)
	{
		m_lastClipProps = captureClipProps(m_targetClip);
		m_clipGainSpin->setValue(m_lastClipProps.gainDb);
		m_clipPitchSpin->setValue(m_lastClipProps.pitchSemitones);
		m_fadeInSpin->setValue(m_lastClipProps.fadeInMs);
		m_fadeOutSpin->setValue(m_lastClipProps.fadeOutMs);
		m_fadeCurveCombo->setCurrentIndex(static_cast<int>(m_lastClipProps.fadeCurve));
		m_declickCombo->setCurrentIndex(static_cast<int>(m_lastClipProps.declickMode));
		m_reverseCheck->setChecked(m_lastClipProps.reversed);
		m_phaseCheck->setChecked(m_lastClipProps.invertPhase);
		m_swapCheck->setChecked(m_lastClipProps.swapStereo);
		m_monoCheck->setChecked(m_lastClipProps.monoSum);

		const bool warped = (m_lastClipProps.warpMode != WarpMode::Off);
		if (m_warpToggleBtn) { m_warpToggleBtn->setChecked(warped); }
		if (m_warpModeCombo)
		{
			const WarpMode displayMode = warped ? m_lastClipProps.warpMode : m_targetClip->lastActiveWarpMode();
			const int idx = m_warpModeCombo->findData(static_cast<int>(displayMode));
			if (idx >= 0) { m_warpModeCombo->setCurrentIndex(idx); }
		}
		if (m_sourceBpmSpin) { m_sourceBpmSpin->setValue(static_cast<double>(m_lastClipProps.sourceBpm)); }
		if (m_warpInfoLabel)
		{
			if (warped && m_lastClipProps.sourceBpm > 1.0f)
			{
				const double projBpm = Engine::getSong() ? static_cast<double>(Engine::getSong()->getTempo()) : 120.0;
				const double ratio = projBpm / static_cast<double>(m_lastClipProps.sourceBpm);
				const size_t nM = m_lastClipProps.warpMarkers.size();
				QString info = tr("→ %1 BPM (%2×)").arg(projBpm, 0, 'f', 1).arg(ratio, 0, 'f', 2);
				if (nM > 0) { info += tr(" · %1M").arg(nM); }
				m_warpInfoLabel->setText(info);
			}
			else
			{
				m_warpInfoLabel->clear();
			}
		}

		m_waveformWidget->setBuffer(m_targetClip->sample().shareBuffer());
		m_waveformWidget->setVisualOverlay(
			AudioTools::dbToLinear(m_lastClipProps.gainDb),
			m_lastClipProps.fadeInMs,
			m_lastClipProps.fadeOutMs,
			m_lastClipProps.fadeCurve,
			m_lastClipProps.reversed);
		m_waveformWidget->setWarpOverlay(warped, m_lastClipProps.sourceBpm, m_lastClipProps.warpMarkers);
	}
	else
	{
		m_lastClipProps = ClipPropsSnapshot{};
		if (m_warpToggleBtn) { m_warpToggleBtn->setChecked(false); }
		if (m_warpInfoLabel) { m_warpInfoLabel->clear(); }
		m_waveformWidget->setBuffer(m_standaloneBuffer);
		m_waveformWidget->setVisualOverlay(1.0f, 0.0f, 0.0f, FadeCurve::Smooth, false);
		m_waveformWidget->setWarpOverlay(false, 120.0f, {});
	}
	m_updatingControls = false;
}

std::shared_ptr<const SampleBuffer> AudioToolsDialog::activeBuffer() const
{
	if (m_targetClip) { return m_targetClip->sample().shareBuffer(); }
	return m_standaloneBuffer;
}

std::pair<f_cnt_t, f_cnt_t> AudioToolsDialog::effectiveSelectionFrames() const
{
	auto buf = activeBuffer();
	if (!buf || buf->empty()) { return {0, 0}; }
	if (m_waveformWidget->hasSelection())
	{
		return {m_waveformWidget->selectionStart(), m_waveformWidget->selectionEnd()};
	}
	return {0, static_cast<f_cnt_t>(buf->size())};
}

void AudioToolsDialog::updateUndoRedoUi()
{
	auto* journal = m_journal.data();
	const bool undoAvail = journal && journal->canUndo();
	const bool redoAvail = journal && journal->canRedo();
	const int cur = journal ? journal->currentIndex() : 0;
	const int total = journal ? journal->count() : 0;

	if (m_undoBtn)
	{
		m_undoBtn->setEnabled(undoAvail);
		if (undoAvail)
		{
			m_undoBtn->setToolTip(tr("Undo \"%1\" (Ctrl+Z) — %2 step(s) available; click arrow for history")
				.arg(journal->undoText()).arg(cur));
		}
		else
		{
			m_undoBtn->setToolTip(tr("Undo last action (Ctrl+Z)"));
		}
	}

	if (m_redoBtn)
	{
		m_redoBtn->setEnabled(redoAvail);
		if (redoAvail)
		{
			m_redoBtn->setToolTip(tr("Redo \"%1\" (Ctrl+Shift+Z / Ctrl+Y) — %2 step(s) available; click arrow for history")
				.arg(journal->redoText()).arg(total - cur));
		}
		else
		{
			m_redoBtn->setToolTip(tr("Redo action (Ctrl+Shift+Z / Ctrl+Y)"));
		}
	}

	if (m_undoMenu)
	{
		m_undoMenu->clear();
		if (journal && cur > 0)
		{
			const int minTarget = std::max(0, cur - 20);
			for (int target = cur - 1; target >= minTarget; --target)
			{
				const int stepsBack = cur - target;
				const UndoHistoryEntryInfo undoneInfo = journal->entryInfo(target);
				const QString cat = undoneInfo.category.isEmpty() ? QString() : QStringLiteral("[%1] ").arg(undoneInfo.category);
				m_undoMenu->addAction(
					tr("-%1: Undo %2%3").arg(stepsBack).arg(cat, undoneInfo.label),
					this, [target]() {
						if (auto* j = Engine::projectJournal()) { j->jumpTo(target); }
					});
			}
		}
	}

	if (m_redoMenu)
	{
		m_redoMenu->clear();
		if (journal && cur < total)
		{
			const int maxTarget = std::min(total, cur + 20);
			for (int target = cur + 1; target <= maxTarget; ++target)
			{
				const int stepsFwd = target - cur;
				const UndoHistoryEntryInfo redoInfo = journal->entryInfo(target - 1);
				const QString cat = redoInfo.category.isEmpty() ? QString() : QStringLiteral("[%1] ").arg(redoInfo.category);
				m_redoMenu->addAction(
					tr("+%1: Redo %2%3").arg(stepsFwd).arg(cat, redoInfo.label),
					this, [target]() {
						if (auto* j = Engine::projectJournal()) { j->jumpTo(target); }
					});
			}
		}
	}
}

bool AudioToolsDialog::canUndo() const
{
	return m_journal && m_journal->canUndo();
}

bool AudioToolsDialog::canRedo() const
{
	return m_journal && m_journal->canRedo();
}

int AudioToolsDialog::undoStepCount() const
{
	return m_journal ? m_journal->currentIndex() : 0;
}

int AudioToolsDialog::redoStepCount() const
{
	return m_journal ? (m_journal->count() - m_journal->currentIndex()) : 0;
}

void AudioToolsDialog::undoEdit()
{
	if (m_journal && m_journal->canUndo())
	{
		m_journal->undo();
	}
}

void AudioToolsDialog::redoEdit()
{
	if (m_journal && m_journal->canRedo())
	{
		m_journal->redo();
	}
}

void AudioToolsDialog::onUndoClicked()
{
	undoEdit();
}

void AudioToolsDialog::onRedoClicked()
{
	redoEdit();
}

void AudioToolsDialog::onExternalClipSampleChanged()
{
	if (m_applyingInternalEdit || !m_targetClip)
	{
		return;
	}
	onStopAuditionClicked();
	m_standaloneBuffer = m_targetClip->sample().shareBuffer();
	syncControlsFromClip();
	updateAnalysisLabel();
}

void AudioToolsDialog::onTargetClipDestroyed()
{
	onStopAuditionClicked();
	m_targetClip = nullptr;
	m_standaloneBuffer.reset();
	syncControlsFromClip();
	updateAnalysisLabel();
	refreshTrackList();
}

void AudioToolsDialog::applyBufferEdit(std::shared_ptr<const SampleBuffer> newBuf, const QString& actionLabel)
{
	if (!newBuf || newBuf->empty()) { return; }
	onStopAuditionClicked();

	auto prevBuf = activeBuffer();
	const QString label = actionLabel.isEmpty() ? tr("Waveform Edit") : actionLabel;
	if (buffersNearlyEqual(prevBuf, newBuf))
	{
		if (m_analysisLabel)
		{
			m_analysisLabel->setText(tr("No audio change (%1)").arg(label));
		}
		return;
	}

	auto pushToLoopLayer = [](LoopDeckEngine* eng, uint32_t lid, uint32_t layId, const std::shared_ptr<const SampleBuffer>& buf) -> bool {
		if (!eng || lid == 0 || layId == 0 || !buf || buf->empty()) { return false; }
		const SampleFrame* data = buf->data();
		std::vector<SampleFrame> copy(data, data + buf->size());
		return eng->replaceAudioLayerSamples(lid, layId, std::move(copy),
			static_cast<sample_rate_t>(buf->sampleRate() > 0 ? buf->sampleRate() : 48000), true);
	};

	m_applyingInternalEdit = true;
	m_standaloneBuffer = newBuf;
	bool detachedDeletedLayer = false;
	if (m_targetClip)
	{
		m_targetClip->setSampleBuffer(newBuf);
	}
	else if (m_loopDeckEngine && m_loopDeckLoopId != 0 && m_loopDeckLayerId != 0)
	{
		if (!pushToLoopLayer(m_loopDeckEngine.data(), m_loopDeckLoopId, m_loopDeckLayerId, newBuf))
		{
			m_loopDeckLoopId = 0;
			m_loopDeckLayerId = 0;
			m_loopLayerLabel.clear();
			setWindowTitle(tr("Audio Recorder & Clip Editor"));
			detachedDeletedLayer = true;
		}
	}
	m_waveformWidget->setBuffer(newBuf);
	m_applyingInternalEdit = false;

	updateAnalysisLabel();
	if (detachedDeletedLayer && m_analysisLabel)
	{
		m_analysisLabel->setText(tr("Loop layer was removed — detached as standalone buffer"));
	}

	if (auto* journal = Engine::projectJournal();
		journal && journal->isJournalling() && !journal->isApplyingHistory())
	{
		QPointer<AudioToolsDialog> safeDlg(this);
		QPointer<SampleClip> safeClip(m_targetClip);
		QPointer<LoopDeckEngine> safeDeck(m_loopDeckEngine);
		const uint32_t safeLoopId = m_loopDeckLoopId;
		const uint32_t safeLayerId = m_loopDeckLayerId;
		auto applyState = [safeDlg, safeClip, safeDeck, safeLoopId, safeLayerId, pushToLoopLayer](const std::shared_ptr<const SampleBuffer>& buf) {
			if (safeDlg) { safeDlg->onStopAuditionClicked(); }
			if (safeClip && buf)
			{
				if (safeDlg) { safeDlg->m_applyingInternalEdit = true; }
				safeClip->setSampleBuffer(buf);
				if (safeDlg) { safeDlg->m_applyingInternalEdit = false; }
			}
			else if (safeDeck && safeLoopId != 0 && safeLayerId != 0 && buf)
			{
				pushToLoopLayer(safeDeck.data(), safeLoopId, safeLayerId, buf);
			}
			if (safeDlg)
			{
				const bool matchesTarget = safeClip
					? (safeDlg->m_targetClip == safeClip)
					: (safeLoopId != 0 && safeLayerId != 0
						? (!safeDlg->m_targetClip
							&& safeDlg->m_loopDeckEngine == safeDeck
							&& safeDlg->m_loopDeckLoopId == safeLoopId
							&& safeDlg->m_loopDeckLayerId == safeLayerId)
						: (!safeDlg->m_targetClip && safeDlg->m_loopDeckLoopId == 0));
				if (matchesTarget)
				{
					safeDlg->m_standaloneBuffer = buf;
					safeDlg->syncControlsFromClip();
					safeDlg->updateAnalysisLabel();
				}
			}
		};

		const QString clipTag = (m_targetClip && !m_targetClip->getName().isEmpty())
			? QStringLiteral("%1 — %2").arg(label, m_targetClip->getName())
			: (!m_loopLayerLabel.isEmpty()
				? QStringLiteral("%1 — %2").arg(label, m_loopLayerLabel)
				: label);
		journal->pushCommand(
			clipTag,
			[applyState, prevBuf]() { applyState(prevBuf); },
			[applyState, newBuf]() { applyState(newBuf); },
			QStringLiteral("Audio"));
	}
}

void AudioToolsDialog::updateAnalysisLabel()
{
	auto buf = activeBuffer();
	if (!buf || buf->empty())
	{
		m_selectionLabel->setText(tr("Selection: None"));
		m_analysisLabel->setText(QStringLiteral("--"));
		return;
	}

	const auto [s, e] = effectiveSelectionFrames();
	const double sr = buf->sampleRate() > 0 ? static_cast<double>(buf->sampleRate()) : 44100.0;
	if (m_waveformWidget->hasSelection())
	{
		m_selectionLabel->setText(tr("Selection: %1s – %2s (%3 ms)")
			.arg(s / sr, 0, 'f', 3)
			.arg(e / sr, 0, 'f', 3)
			.arg((e - s) * 1000.0 / sr, 0, 'f', 1));
	}
	else
	{
		m_selectionLabel->setText(tr("Entire Clip: %1s @ %2 Hz")
			.arg(buf->size() / sr, 0, 'f', 2)
			.arg(buf->sampleRate()));
	}

	const AudioStats stats = AudioTools::analyze(*buf, s, e);
	m_analysisLabel->setText(tr("Peak: %1 dB | RMS: %2 dB | DC: %3")
		.arg(stats.peakDb, 0, 'f', 1)
		.arg(stats.rmsDb, 0, 'f', 1)
		.arg(std::max(std::abs(stats.dcOffsetLeft), std::abs(stats.dcOffsetRight)), 0, 'f', 4));
}

void AudioToolsDialog::resetAuditionUi()
{
	m_auditionActive = false;
	if (m_waveformWidget)
	{
		m_waveformWidget->setPlayheadFrame(0, false);
	}
	if (m_auditionBtn)
	{
		m_auditionBtn->setText(tr("▶ Audition"));
		m_auditionBtn->setStyleSheet(QString());
	}
	if (m_stopAudBtn)
	{
		m_stopAudBtn->setEnabled(false);
	}
}

void AudioToolsDialog::onMeterTimer()
{
	// 1. Update animated emerald audition playhead (~30 FPS)
	if (m_auditionActive)
	{
		const bool handleAlive = m_previewAlive && m_previewAlive->load(std::memory_order_acquire);
		if (!handleAlive)
		{
			m_previewHandle = nullptr;
			m_previewAlive.reset();
			resetAuditionUi();
		}
		else
		{
			const double elapsedSec = static_cast<double>(m_auditionClock.elapsed()) / 1000.0;
			const double advancedFrames = elapsedSec * m_auditionSampleRate * m_auditionSpeedRatio;
			const f_cnt_t curFrame = m_auditionStartFrame + static_cast<f_cnt_t>(std::llround(advancedFrames));
			if (curFrame >= m_auditionEndFrame)
			{
				resetAuditionUi();
			}
			else
			{
				m_waveformWidget->setPlayheadFrame(curFrame, true);
			}
		}
	}

	// 2. Live input metering & recording status
	AudioEngine* ae = Engine::audioEngine();
	AudioRecorder* rec = ae ? ae->audioRecorder() : nullptr;
	if (!rec) { return; }

	float peakL = 0.0f;
	float peakR = 0.0f;
	rec->consumeInputPeaks(peakL, peakR);
	m_inputMeter->pushPeaks(peakL, peakR);

	const bool recording = rec->isRecording();
	m_recordBtn->setText(recording ? tr("■ Stop Rec") : tr("● Record"));
	if (m_splitTakeBtn) { m_splitTakeBtn->setEnabled(recording); }
	if (m_dumpRetroBtn)
	{
		const double retroSec = rec->retroAvailableSeconds();
		m_dumpRetroBtn->setEnabled(retroSec >= 0.1);
		m_dumpRetroBtn->setText(retroSec >= 0.1
			? tr("⏪ Dump %1s").arg(std::min(20.0, retroSec), 0, 'f', 1)
			: tr("⏪ Dump Last 20s"));
	}

	if (recording)
	{
		if (rec->isInCountIn())
		{
			m_recordTimeLabel->setText(tr("IN: %1").arg(rec->countInBeatsRemaining()));
		}
		else if (rec->isWaitingForPunchIn())
		{
			m_recordTimeLabel->setText(tr("PUNCH WAIT"));
		}
		else if (rec->isWaitingForInput())
		{
			m_recordTimeLabel->setText(tr("WAIT IN"));
		}
		else
		{
			const double sec = rec->recordedSeconds();
			const int mins = static_cast<int>(sec) / 60;
			const double remSec = sec - mins * 60;
			m_recordTimeLabel->setText(QStringLiteral("%1:%2")
				.arg(mins, 2, 10, QLatin1Char('0'))
				.arg(remSec, 4, 'f', 1, QLatin1Char('0')));
		}
		m_waveformWidget->setLiveRecordingPeaks(rec->liveOverviewSnapshot(), true);
	}
	else
	{
		m_waveformWidget->setLiveRecordingPeaks({}, false);
	}
}

void AudioToolsDialog::onNewAudioTrackClicked()
{
	Song* song = Engine::getSong();
	if (!song) { return; }

	int count = 0;
	for (Track* t : song->tracks())
	{
		if (t && t->type() == Track::Type::Sample) { ++count; }
	}
	auto* st = dynamic_cast<SampleTrack*>(Track::create(Track::Type::Sample, song));
	if (!st) { return; }
	st->setName(tr("Audio Rec %1").arg(count + 1));
	st->setRecordArmed(true);
	m_preferredTrack = st;
	refreshTrackList();
}

void AudioToolsDialog::onTrackComboChanged(int)
{
	if (SampleTrack* st = selectedAudioTrack())
	{
		m_preferredTrack = st;
		st->setRecordArmed(true);
		QSignalBlocker b(m_monitorCheck);
		m_monitorCheck->setChecked(st->isMonitorInput());
	}
}

void AudioToolsDialog::onInputDeviceChanged(int index)
{
	if (!m_inputDeviceCombo || index < 0) { return; }
	AudioEngine* ae = Engine::audioEngine();
	AudioDevice* dev = ae ? ae->audioDev() : nullptr;
	if (!ae || !dev) { return; }

	const QString devName = m_inputDeviceCombo->itemData(index).toString();
	QString err;
	if (dev->setCaptureDevice(devName, &err))
	{
		m_captureStatusLabel->setStyleSheet(QStringLiteral("color: #4ade80; font-size: 11px;"));
		m_captureStatusLabel->setText(tr("Input Ready (%1)").arg(ae->audioDevName()));
	}
	else
	{
		m_captureStatusLabel->setStyleSheet(QStringLiteral("color: #f87171; font-size: 11px;"));
		m_captureStatusLabel->setText(err.isEmpty()
			? tr("Failed to open input device (%1)").arg(ae->audioDevName())
			: tr("Input Error: %1").arg(err));
	}
}

void AudioToolsDialog::onInputModeChanged(int index)
{
	if (AudioRecorder* rec = Engine::audioEngine()->audioRecorder())
	{
		rec->setInputChannelMode(static_cast<InputChannelMode>(m_inputModeCombo->itemData(index).toInt()));
	}
}

void AudioToolsDialog::onInputGainChanged(double db)
{
	if (AudioRecorder* rec = Engine::audioEngine()->audioRecorder())
	{
		rec->setInputGainDb(static_cast<float>(db));
	}
}

void AudioToolsDialog::onMonitorToggled(bool checked)
{
	if (SampleTrack* st = selectedAudioTrack())
	{
		st->setRecordArmed(true);
		st->setMonitorInput(checked);
	}
}

void AudioToolsDialog::onRecordToggleClicked()
{
	AudioRecorder* rec = Engine::audioEngine()->audioRecorder();
	Song* song = Engine::getSong();
	if (!rec || !song) { return; }

	if (rec->isRecording())
	{
		// Song::stop() finalizes AudioRecorder and emits recordingStopped -> updates UI & target clip
		song->stop();
		return;
	}

	SampleTrack* target = selectedAudioTrack();
	if (!target)
	{
		onNewAudioTrackClicked();
		target = selectedAudioTrack();
	}
	if (target)
	{
		// Disarm other tracks so Song::playAndRecord() records onto the selected track
		for (Track* t : song->tracks())
		{
			if (auto* st = dynamic_cast<SampleTrack*>(t); st && st != target && st->isRecordArmed())
			{
				st->setRecordArmed(false);
			}
		}
		target->setRecordArmed(true);
		target->setMonitorInput(m_monitorCheck->isChecked());
	}

	song->playAndRecord();
}

void AudioToolsDialog::onLoadFileClicked()
{
	const QString path = FileDialog::openAudioFile();
	if (path.isEmpty()) { return; }
	auto buf = SampleBuffer::fromFile(path);
	if (!buf || buf->empty()) { return; }

	onStopAuditionClicked();
	auto prevBuf = activeBuffer();
	const QString label = tr("Load Audio: %1").arg(QFileInfo(path).fileName());

	m_applyingInternalEdit = true;
	m_standaloneBuffer = buf;
	if (m_targetClip)
	{
		m_targetClip->setSampleFile(path);
		syncControlsFromClip();
	}
	else
	{
		m_waveformWidget->setBuffer(buf);
	}
	m_applyingInternalEdit = false;
	updateAnalysisLabel();

	if (auto* journal = Engine::projectJournal();
		journal && journal->isJournalling() && !journal->isApplyingHistory())
	{
		QPointer<AudioToolsDialog> safeDlg(this);
		QPointer<SampleClip> safeClip(m_targetClip);
		auto applyLoad = [safeDlg, safeClip](const std::shared_ptr<const SampleBuffer>& targetBuf) {
			if (safeDlg) { safeDlg->onStopAuditionClicked(); }
			if (safeClip && targetBuf)
			{
				if (safeDlg) { safeDlg->m_applyingInternalEdit = true; }
				safeClip->setSampleBuffer(targetBuf);
				if (safeDlg) { safeDlg->m_applyingInternalEdit = false; }
			}
			if (safeDlg && (!safeClip || safeDlg->m_targetClip == safeClip))
			{
				safeDlg->m_standaloneBuffer = targetBuf;
				safeDlg->syncControlsFromClip();
				safeDlg->updateAnalysisLabel();
			}
		};
		journal->pushCommand(
			label,
			[applyLoad, prevBuf]() { applyLoad(prevBuf); },
			[applyLoad, buf]() { applyLoad(buf); },
			QStringLiteral("Audio"));
	}
}

void AudioToolsDialog::onSaveWavClicked()
{
	auto buf = activeBuffer();
	if (!buf || buf->empty()) { return; }

	const QString path = QFileDialog::getSaveFileName(
		this, tr("Export Audio Clip as WAV"), QString(), tr("WAV Audio (*.wav)"));
	if (path.isEmpty()) { return; }

	QString err;
	if (!AudioTools::writeWavFile(*buf, path.endsWith(QStringLiteral(".wav"), Qt::CaseInsensitive) ? path : path + QStringLiteral(".wav"), &err))
	{
		QMessageBox::warning(this, tr("WAV Export Failed"), err);
	}
}

void AudioToolsDialog::onAuditionClicked()
{
	onStopAuditionClicked();
	auto buf = activeBuffer();
	if (!buf || buf->empty()) { return; }

	const auto [s, e] = effectiveSelectionFrames();
	if (e <= s) { return; }

	auto* sample = new Sample(buf);
	sample->setStartFrame(s);
	sample->setEndFrame(e);
	double pitchSemitones = 0.0;
	if (m_targetClip)
	{
		pitchSemitones = static_cast<double>(m_targetClip->pitchSemitones());
		sample->setAmplification(m_targetClip->sample().amplification());
		sample->setFrequency(m_targetClip->sample().frequency());
		sample->setReversed(m_targetClip->sample().reversed());
		sample->setInvertPhase(m_targetClip->invertPhase());
		sample->setSwapStereo(m_targetClip->swapStereo());
		sample->setMonoSum(m_targetClip->monoSum());
		sample->setFadeInFrames(m_targetClip->sample().fadeInFrames());
		sample->setFadeOutFrames(m_targetClip->sample().fadeOutFrames());
		sample->setFadeCurve(m_targetClip->fadeCurve());
		sample->setDeclickMode(m_targetClip->declickMode());
	}

	auto alive = std::make_shared<std::atomic<bool>>(true);
	auto* handle = new SamplePlayHandle(sample, true);
	if (m_targetClip)
	{
		const auto& wm = m_targetClip->warpMarkers();
		handle->setWarpParameters(m_targetClip->warpMode(), m_targetClip->sourceBpm(),
			m_targetClip->pitchSemitones(), wm.data(), wm.size());
	}
	handle->setAliveToken(alive);
	m_previewHandle = handle;
	m_previewAlive = std::move(alive);
	Engine::audioEngine()->addPlayHandle(handle);

	// Start animated emerald playhead & active button feedback
	m_auditionStartFrame = s;
	m_auditionEndFrame = e;
	m_auditionSampleRate = buf->sampleRate() > 0 ? static_cast<double>(buf->sampleRate()) : 44100.0;
	if (m_targetClip && m_targetClip->isWarped() && m_targetClip->sourceBpm() > 1.0f)
	{
		const double projBpm = Engine::getSong() ? static_cast<double>(Engine::getSong()->getTempo()) : 120.0;
		const double tempoRatio = projBpm / static_cast<double>(m_targetClip->sourceBpm());
		m_auditionSpeedRatio = (m_targetClip->warpMode() == WarpMode::RePitch)
			? (tempoRatio * std::pow(2.0, pitchSemitones / 12.0))
			: tempoRatio;
	}
	else
	{
		m_auditionSpeedRatio = std::pow(2.0, pitchSemitones / 12.0);
	}
	m_auditionClock.restart();
	m_auditionActive = true;

	if (m_waveformWidget)
	{
		m_waveformWidget->setPlayheadFrame(s, true);
	}
	if (m_auditionBtn)
	{
		m_auditionBtn->setText(tr("▶ Playing..."));
		m_auditionBtn->setStyleSheet(QStringLiteral(
			"QPushButton { background: #047857; color: #ecfdf5; border: 1px solid #10b981; font-weight: bold; }"
			"QPushButton:hover { background: #059669; }"));
	}
	if (m_stopAudBtn)
	{
		m_stopAudBtn->setEnabled(true);
	}
}

void AudioToolsDialog::onStopAuditionClicked()
{
	if (m_previewHandle && m_previewAlive && m_previewAlive->load(std::memory_order_acquire))
	{
		if (auto* ae = Engine::audioEngine())
		{
			ae->removePlayHandle(m_previewHandle);
		}
	}
	m_previewHandle = nullptr;
	m_previewAlive.reset();
	resetAuditionUi();
}

void AudioToolsDialog::onInsertToSongClicked()
{
	auto buf = activeBuffer();
	if (!buf || buf->empty() || !Engine::getSong()) { return; }

	SampleTrack* target = selectedAudioTrack();
	if (!target)
	{
		onNewAudioTrackClicked();
		target = selectedAudioTrack();
	}
	if (!target) { return; }

	const TimePos pos = Engine::getSong()->getPlayPos(Song::PlayMode::Song);
	auto* clip = dynamic_cast<SampleClip*>(target->createClip(pos));
	if (clip)
	{
		clip->setSampleBuffer(buf);
		clip->setDeclickMode(DeclickMode::Transient);
		setTargetClip(clip);

		if (auto* journal = Engine::projectJournal();
			journal && journal->isJournalling() && !journal->isApplyingHistory())
		{
			QPointer<SampleTrack> safeTrack(target);
			QPointer<AudioToolsDialog> safeDlg(this);
			auto clipPtr = std::make_shared<QPointer<SampleClip>>(clip);
			const QString label = target->name().isEmpty()
				? tr("Insert Audio Clip")
				: tr("Insert Audio Clip — %1").arg(target->name());
			journal->pushCommand(
				label,
				[clipPtr]() {
					if (!(*clipPtr)) { return; }
					SampleClip* c = clipPtr->data();
					*clipPtr = nullptr;
					if (auto* ae = Engine::audioEngine()) { ae->requestChangeInModel(); }
					delete c;
					if (auto* ae = Engine::audioEngine()) { ae->doneChangeInModel(); }
				},
				[safeTrack, safeDlg, clipPtr, pos, buf]() {
					if (!safeTrack) { return; }
					auto* recreated = dynamic_cast<SampleClip*>(safeTrack->createClip(pos));
					if (!recreated) { return; }
					recreated->setSampleBuffer(buf);
					recreated->setDeclickMode(DeclickMode::Transient);
					*clipPtr = recreated;
					if (safeDlg)
					{
						safeDlg->setTargetClip(recreated);
					}
				},
				QStringLiteral("Clip"));
		}
	}
}

void AudioToolsDialog::onClipPropertyChanged()
{
	if (m_updatingControls || !m_targetClip) { return; }

	const ClipPropsSnapshot before = m_lastClipProps;
	ClipPropsSnapshot after;
	after.gainDb = static_cast<float>(m_clipGainSpin->value());
	after.pitchSemitones = static_cast<float>(m_clipPitchSpin->value());
	after.fadeInMs = static_cast<float>(m_fadeInSpin->value());
	after.fadeOutMs = static_cast<float>(m_fadeOutSpin->value());
	after.fadeCurve = static_cast<FadeCurve>(m_fadeCurveCombo->currentData().toInt());
	after.declickMode = static_cast<DeclickMode>(m_declickCombo->currentData().toInt());
	after.reversed = m_reverseCheck->isChecked();
	after.invertPhase = m_phaseCheck->isChecked();
	after.swapStereo = m_swapCheck->isChecked();
	after.monoSum = m_monoCheck->isChecked();
	after.sourceBpm = m_sourceBpmSpin ? static_cast<float>(m_sourceBpmSpin->value()) : 120.0f;
	after.warpMode = (m_warpToggleBtn && m_warpToggleBtn->isChecked() && m_warpModeCombo)
		? static_cast<WarpMode>(m_warpModeCombo->currentData().toInt())
		: WarpMode::Off;
	after.warpMarkers = m_targetClip->warpMarkers();

	if (before == after) { return; }

	m_applyingInternalEdit = true;
	applyClipProps(m_targetClip, after);
	m_applyingInternalEdit = false;
	m_lastClipProps = after;

	if (m_warpInfoLabel)
	{
		if (after.warpMode != WarpMode::Off && after.sourceBpm > 1.0f)
		{
			const double projBpm = Engine::getSong() ? static_cast<double>(Engine::getSong()->getTempo()) : 120.0;
			const double ratio = projBpm / static_cast<double>(after.sourceBpm);
			QString info = tr("→ %1 BPM (%2×)").arg(projBpm, 0, 'f', 1).arg(ratio, 0, 'f', 2);
			if (!after.warpMarkers.empty()) { info += tr(" · %1M").arg(after.warpMarkers.size()); }
			m_warpInfoLabel->setText(info);
		}
		else
		{
			m_warpInfoLabel->clear();
		}
	}
	if (m_clearWarpMarkersBtn) { m_clearWarpMarkersBtn->setEnabled(!after.warpMarkers.empty()); }
	m_waveformWidget->setWarpOverlay(after.warpMode != WarpMode::Off, after.sourceBpm, after.warpMarkers);

	m_waveformWidget->setVisualOverlay(
		AudioTools::dbToLinear(after.gainDb),
		after.fadeInMs,
		after.fadeOutMs,
		after.fadeCurve,
		after.reversed);

	if (auto* journal = Engine::projectJournal();
		journal && journal->isJournalling() && !journal->isApplyingHistory())
	{
		QPointer<AudioToolsDialog> safeDlg(this);
		QPointer<SampleClip> safeClip(m_targetClip);
		auto applyPropsState = [safeDlg, safeClip](const ClipPropsSnapshot& snap) {
			if (!safeClip) { return; }
			if (safeDlg) { safeDlg->m_applyingInternalEdit = true; }
			applyClipProps(safeClip, snap);
			if (safeDlg)
			{
				safeDlg->m_applyingInternalEdit = false;
				if (safeDlg->m_targetClip == safeClip)
				{
					safeDlg->syncControlsFromClip();
					safeDlg->updateAnalysisLabel();
				}
			}
		};

		const QString label = !m_targetClip->getName().isEmpty()
			? tr("Clip Properties — %1").arg(m_targetClip->getName())
			: tr("Clip Properties");
		journal->pushCommand(
			label,
			[applyPropsState, before]() { applyPropsState(before); },
			[applyPropsState, after]() { applyPropsState(after); },
			QStringLiteral("Audio"));
	}
}

void AudioToolsDialog::onResetPropertiesClicked()
{
	if (!m_targetClip) { return; }
	const ClipPropsSnapshot before = captureClipProps(m_targetClip);

	m_applyingInternalEdit = true;
	m_targetClip->resetAudioProperties();
	m_applyingInternalEdit = false;

	const ClipPropsSnapshot after = captureClipProps(m_targetClip);
	syncControlsFromClip();

	if (before == after) { return; }

	if (auto* journal = Engine::projectJournal();
		journal && journal->isJournalling() && !journal->isApplyingHistory())
	{
		QPointer<AudioToolsDialog> safeDlg(this);
		QPointer<SampleClip> safeClip(m_targetClip);
		auto applyPropsState = [safeDlg, safeClip](const ClipPropsSnapshot& snap) {
			if (!safeClip) { return; }
			if (safeDlg) { safeDlg->m_applyingInternalEdit = true; }
			applyClipProps(safeClip, snap);
			if (safeDlg)
			{
				safeDlg->m_applyingInternalEdit = false;
				if (safeDlg->m_targetClip == safeClip)
				{
					safeDlg->syncControlsFromClip();
					safeDlg->updateAnalysisLabel();
				}
			}
		};

		const QString label = !m_targetClip->getName().isEmpty()
			? tr("Reset Clip Properties — %1").arg(m_targetClip->getName())
			: tr("Reset Clip Properties");
		journal->pushCommand(
			label,
			[applyPropsState, before]() { applyPropsState(before); },
			[applyPropsState, after]() { applyPropsState(after); },
			QStringLiteral("Audio"));
	}
}

void AudioToolsDialog::onToolNormalize()
{
	auto buf = activeBuffer();
	if (!buf || buf->empty()) { return; }
	const auto [s, e] = effectiveSelectionFrames();
	applyBufferEdit(AudioTools::normalize(*buf, -0.1f, s, e), tr("Normalize (-0.1 dB)"));
}

void AudioToolsDialog::onToolRemoveDc()
{
	auto buf = activeBuffer();
	if (!buf || buf->empty()) { return; }
	const auto [s, e] = effectiveSelectionFrames();
	applyBufferEdit(AudioTools::removeDcOffset(*buf, s, e), tr("Remove DC Offset"));
}

void AudioToolsDialog::onToolCropSelection()
{
	auto buf = activeBuffer();
	if (!buf || buf->empty() || !m_waveformWidget->hasSelection()) { return; }
	const auto [s, e] = effectiveSelectionFrames();
	applyBufferEdit(AudioTools::crop(*buf, s, e), tr("Crop Selection"));
}

void AudioToolsDialog::onToolTrimSilence()
{
	auto buf = activeBuffer();
	if (!buf || buf->empty()) { return; }
	applyBufferEdit(AudioTools::trimSilence(*buf, -60.0f, 64), tr("Trim Silence"));
}

void AudioToolsDialog::onToolSilenceSelection()
{
	auto buf = activeBuffer();
	if (!buf || buf->empty()) { return; }
	const auto [s, e] = effectiveSelectionFrames();
	applyBufferEdit(AudioTools::silenceRegion(*buf, s, e), tr("Silence Selection"));
}

void AudioToolsDialog::onToolFadeInSelection()
{
	auto buf = activeBuffer();
	if (!buf || buf->empty()) { return; }
	const auto [s, e] = effectiveSelectionFrames();
	const auto curve = static_cast<FadeCurve>(m_fadeCurveCombo->currentData().toInt());
	applyBufferEdit(AudioTools::applyFade(*buf, s, e, false, curve), tr("Fade In Selection"));
}

void AudioToolsDialog::onToolFadeOutSelection()
{
	auto buf = activeBuffer();
	if (!buf || buf->empty()) { return; }
	const auto [s, e] = effectiveSelectionFrames();
	const auto curve = static_cast<FadeCurve>(m_fadeCurveCombo->currentData().toInt());
	applyBufferEdit(AudioTools::applyFade(*buf, s, e, true, curve), tr("Fade Out Selection"));
}

void AudioToolsDialog::onToolReverseSelection()
{
	auto buf = activeBuffer();
	if (!buf || buf->empty()) { return; }
	const auto [s, e] = effectiveSelectionFrames();
	applyBufferEdit(AudioTools::reverse(*buf, s, e), tr("Reverse Selection"));
}

void AudioToolsDialog::onToolInvertPhase()
{
	auto buf = activeBuffer();
	if (!buf || buf->empty()) { return; }
	const auto [s, e] = effectiveSelectionFrames();
	applyBufferEdit(AudioTools::invertPolarity(*buf, s, e), tr("Invert Polarity"));
}

void AudioToolsDialog::onToolSwapStereo()
{
	auto buf = activeBuffer();
	if (!buf || buf->empty()) { return; }
	const auto [s, e] = effectiveSelectionFrames();
	applyBufferEdit(AudioTools::swapStereo(*buf, s, e), tr("Swap Stereo L↔R"));
}

void AudioToolsDialog::onToolMonoSum()
{
	auto buf = activeBuffer();
	if (!buf || buf->empty()) { return; }
	const auto [s, e] = effectiveSelectionFrames();
	applyBufferEdit(AudioTools::monoSum(*buf, s, e), tr("Mono Sum"));
}

void AudioToolsDialog::onToolAnalyze()
{
	auto buf = activeBuffer();
	if (!buf || buf->empty()) { return; }
	const auto [s, e] = effectiveSelectionFrames();
	const AudioStats stats = AudioTools::analyze(*buf, s, e);
	const PitchEstimate pitch = AudioTools::estimatePitch(*buf, s, e);
	const float bpm = AudioTools::estimateBpm(*buf);

	QString pitchStr = pitch.valid
		? tr("%1 (%2 Hz, %3%4¢)")
			.arg(pitch.noteName)
			.arg(pitch.frequencyHz, 0, 'f', 1)
			.arg(pitch.centsOffset >= 0.0f ? QStringLiteral("+") : QStringLiteral(""))
			.arg(pitch.centsOffset, 0, 'f', 0)
		: tr("N/A");

	QString bpmStr = bpm > 0.0f ? tr("%1 BPM").arg(bpm, 0, 'f', 1) : tr("N/A");

	m_analysisLabel->setText(tr("Peak: %1 dB | RMS: %2 dB | Pitch: %3 | Tempo: %4")
		.arg(stats.peakDb, 0, 'f', 1)
		.arg(stats.rmsDb, 0, 'f', 1)
		.arg(pitchStr)
		.arg(bpmStr));
}

} // namespace lmms::gui
