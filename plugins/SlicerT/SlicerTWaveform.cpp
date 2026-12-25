/*
 * SlicerTWaveform.cpp - slice editor for SlicerT
 *
 * Copyright (c) 2023 Daniel Kauss Serna <daniel.kauss.serna@gmail.com>
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public
 * License along with this program (see COPYING); if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 *
 */

#include "SlicerTWaveform.h"

#include <QBitmap>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QTimer>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>
#include <limits>

#include "DeprecationHelper.h"
#include "SampleThumbnailRenderer.h"
#include "SlicerT.h"
#include "SlicerTView.h"
#include "embed.h"
#include "lmms_math.h"

namespace lmms {

namespace gui {

// waveform colors
static const QColor s_emptyColor = QColor(0, 0, 0, 0);
static const QColor s_waveformColor = QColor(123, 49, 212); // color of outer waveform
static const QColor s_waveformSeekerBgColor = QColor(0, 0, 0, 255);
static const QColor s_waveformEditorBgColor = QColor(15, 15, 15, 255);
static const QColor s_waveformMaskColor = QColor(151, 65, 255);	// update this if s_waveformColor changes
static const QColor s_waveformInnerColor = QColor(183, 124, 255); // color of inner waveform

// now playing colors
static const QColor s_playColor = QColor(255, 255, 255, 200);			// now playing line
static const QColor s_playHighlightColor = QColor(255, 255, 255, 70); // now playing note marker

// slice markers
static const QColor s_sliceColor = QColor(218, 193, 255);			 // color of slice marker
static const QColor s_sliceSeekerColor = QColor(218, 193, 255, 130); // softer slice ticks on minimap
static const QColor s_sliceShadowColor = QColor(136, 120, 158);	 // color of dark side of slice marker
static const QColor s_sliceHighlightColor = QColor(255, 255, 255); // color of highlighted slice marker
static const QColor s_sliceBadgeColor = QColor(218, 193, 255, 185); // slice index badge text

// seeker rect colors
static const QColor s_seekerColor = QColor(178, 115, 255);			   // outline of seeker
static const QColor s_seekerHighlightColor = QColor(178, 115, 255, 100); // inside of seeker
static const QColor s_seekerShadowColor = QColor(0, 0, 0, 105);		   // color used for darkening outside seeker
static const QColor s_seekerGripColor = QColor(230, 200, 255, 210);	   // edge resize grips

// decor colors
static const QColor s_editorBounding = QColor(53, 22, 90); // color of the editor bounding box
static const QColor s_gradientEnd = QColor(29, 16, 47);	 // end color of the seeker gradient

SlicerTWaveform::SlicerTWaveform(int totalWidth, int totalHeight, SlicerT* instrument, QWidget* parent)
	: QWidget(parent)
	, m_width(std::max(1, totalWidth))
	, m_height(std::max(1, totalHeight))
	, m_seekerHeight(40)
	, m_seekerWidth(std::max(1, m_width - s_seekerHorMargin * 2))
	, m_editorHeight(std::max(s_arrowHeight + 1, m_height - m_seekerHeight - s_middleMargin - s_seekerVerMargin))
	, m_editorWidth(m_width)
	, m_sliceArrow(PLUGIN_NAME::getIconPixmap("slice_indicator_arrow"))
	, m_seeker(QPixmap(m_seekerWidth, m_seekerHeight))
	, m_seekerWaveform(QPixmap(m_seekerWidth, m_seekerHeight))
	, m_editorWaveform(QPixmap(m_editorWidth, m_editorHeight - s_arrowHeight))
	, m_sliceEditor(QPixmap(m_width, m_editorHeight))
	, m_emptySampleIcon(embed::getIconPixmap("sample_track"))
	, m_slicerTParent(instrument)
{
	setMouseTracking(true);
	setFocusPolicy(Qt::ClickFocus);
	setToolTip(tr("Scroll: Horizontal zoom | Shift+Scroll or Drag: Pan | Ctrl+Scroll: Vertical zoom | "
				  "Double-Click: Add slice (editor) or Fit (minimap) | Right-Click: Delete slice"));

	m_seekerWaveform.fill(s_waveformSeekerBgColor);
	m_editorWaveform.fill(s_waveformEditorBgColor);

	connect(instrument, &SlicerT::isPlaying, this, &SlicerTWaveform::isPlaying);
	connect(instrument, &SlicerT::sampleLoaded, this, &SlicerTWaveform::onSampleLoaded);
	connect(instrument, &SlicerT::dataChanged, this, &SlicerTWaveform::updateUI);

	auto* playheadTimer = new QTimer(this);
	playheadTimer->setInterval(33);
	connect(playheadTimer, &QTimer::timeout, this, [this]() {
		if (!m_slicerTParent || !isVisible()) { return; }
		float cur = -1.0f;
		float st = 0.0f;
		float en = 0.0f;
		m_slicerTParent->readPlaybackTelemetry(cur, st, en);
		if (std::abs(cur - m_noteCurrent) > 1e-4f
			|| std::abs(st - m_noteStart) > 1e-4f
			|| std::abs(en - m_noteEnd) > 1e-4f)
		{
			m_noteCurrent = cur;
			m_noteStart = st;
			m_noteEnd = en;
			drawSeeker();
			drawEditor();
			update();
		}
	});
	playheadTimer->start();

	m_emptySampleIcon = m_emptySampleIcon.createMaskFromColor(QColor(255, 255, 255), Qt::MaskMode::MaskOutColor);

	m_updateTimer.start();
	updateUI();
}

double SlicerTWaveform::minVisibleSpan() const
{
	const auto sampleSize = static_cast<double>(m_slicerTParent->m_originalSample.sampleSize());
	if (sampleSize <= 1.0) { return 1.0; }
	// Keep at least 1 sample per pixel (min 512 samples) so SampleThumbnailRenderer always fills the full width cleanly
	const double minSamples = std::max(512.0, static_cast<double>(std::max(1, m_editorWidth)));
	if (sampleSize <= minSamples) { return 1.0; }
	return std::clamp(minSamples / sampleSize, 1e-5, 1.0);
}

double SlicerTWaveform::zoomFactor() const
{
	const double span = std::max(1e-6, m_seekerEnd - m_seekerStart);
	return 1.0 / span;
}

void SlicerTWaveform::seekerVisualRangePx(double& startPx, double& endPx) const
{
	const double w = static_cast<double>(std::max(1, m_seekerWidth));
	const double rawStart = m_seekerStart * w;
	const double rawEnd = m_seekerEnd * w;
	const double rawWidth = rawEnd - rawStart;
	if (rawWidth >= s_minSeekerVisualWidthPx)
	{
		startPx = rawStart;
		endPx = rawEnd;
	}
	else
	{
		const double center = 0.5 * (rawStart + rawEnd);
		startPx = std::clamp(center - 0.5 * s_minSeekerVisualWidthPx, 0.0, std::max(0.0, w - s_minSeekerVisualWidthPx));
		endPx = std::min(w, startPx + s_minSeekerVisualWidthPx);
	}
}

void SlicerTWaveform::setViewport(double start, double end, bool redrawWaveform)
{
	const double minSpan = minVisibleSpan();
	const double span = std::clamp(end - start, minSpan, 1.0);
	start = std::clamp(start, 0.0, 1.0 - span);
	end = start + span;

	if (std::abs(start - m_seekerStart) < 1e-9 && std::abs(end - m_seekerEnd) < 1e-9) { return; }

	m_seekerStart = start;
	m_seekerEnd = end;

	if (redrawWaveform) { drawEditorWaveform(); }
	drawSeeker();
	drawEditor();
	update();
	emit viewportChanged();
}

void SlicerTWaveform::onSampleLoaded()
{
	m_seekerStart = 0.0;
	m_seekerEnd = 1.0;
	m_zoomLevel = 1.0f;
	m_noteCurrent = -1.0f;
	m_noteStart = 0.0f;
	m_noteEnd = 0.0f;
	m_closestObject = UIObjects::Nothing;
	m_closestSlice = -1;
	emit viewportChanged();
}

void SlicerTWaveform::zoomBy(double factor, double anchorNorm)
{
	if (m_slicerTParent->m_originalSample.sampleSize() <= 1) { return; }
	anchorNorm = std::clamp(anchorNorm, 0.0, 1.0);
	const double oldSpan = m_seekerEnd - m_seekerStart;
	const double anchorPos = m_seekerStart + anchorNorm * oldSpan;
	const double newSpan = std::clamp(oldSpan * factor, minVisibleSpan(), 1.0);
	const double newStart = std::clamp(anchorPos - anchorNorm * newSpan, 0.0, 1.0 - newSpan);
	setViewport(newStart, newStart + newSpan, true);
}

void SlicerTWaveform::panByFraction(double deltaFrac)
{
	if (m_slicerTParent->m_originalSample.sampleSize() <= 1) { return; }
	const double span = m_seekerEnd - m_seekerStart;
	if (span >= 1.0 - 1e-9) { return; }
	const double newStart = std::clamp(m_seekerStart + deltaFrac * span, 0.0, 1.0 - span);
	setViewport(newStart, newStart + span, true);
}

void SlicerTWaveform::zoomIn()
{
	zoomBy(1.0 / 1.6, 0.5);
}

void SlicerTWaveform::zoomOut()
{
	zoomBy(1.6, 0.5);
}

void SlicerTWaveform::resetZoom()
{
	m_seekerStart = 0.0;
	m_seekerEnd = 1.0;
	m_zoomLevel = 1.0f;
	drawEditorWaveform();
	drawSeeker();
	drawEditor();
	update();
	emit viewportChanged();
}

void SlicerTWaveform::resizeEvent(QResizeEvent* /*event*/)
{
	m_width = std::max(1, width());
	m_height = std::max(1, height());
	m_seekerWidth = std::max(1, m_width - s_seekerHorMargin * 2);
	m_editorWidth = m_width;
	m_editorHeight = std::max(s_arrowHeight + 1, m_height - m_seekerHeight - s_middleMargin - s_seekerVerMargin);

	// Ensure viewport span stays valid if window grew wider while at maximum zoom
	const double minSpan = minVisibleSpan();
	if (m_seekerEnd - m_seekerStart < minSpan)
	{
		const double center = 0.5 * (m_seekerStart + m_seekerEnd);
		m_seekerStart = std::clamp(center - 0.5 * minSpan, 0.0, 1.0 - minSpan);
		m_seekerEnd = m_seekerStart + minSpan;
	}

	m_seeker = QPixmap(m_seekerWidth, m_seekerHeight);
	m_seekerWaveform = QPixmap(m_seekerWidth, m_seekerHeight);
	m_editorWaveform = QPixmap(m_editorWidth, m_editorHeight - s_arrowHeight);
	m_sliceEditor = QPixmap(m_width, m_editorHeight);
	updateUI();
}

void SlicerTWaveform::drawSeekerWaveform()
{
	m_seekerWaveform.fill(s_emptyColor);
	if (m_slicerTParent->m_originalSample.sampleSize() <= 1) { return; }
	QPainter brush(&m_seekerWaveform);
	brush.setPen(s_waveformColor);

	const auto& sample = m_slicerTParent->m_originalSample;
	const auto param = SampleThumbnailRenderer::VisualizationParameters{
		.cache = m_slicerTParent->m_sampleThumbnailCache.get(),
		.rect = QRectF(0, 0, m_seekerWidth, m_seekerHeight),
		.sampleStart = normalizePosition(sample.startFrame(), sample.sampleSize()),
		.sampleEnd = normalizePosition(sample.endFrame(), sample.sampleSize()),
		.amplification = sample.amplification(),
		.reversed = sample.reversed()
	};

	SampleThumbnailRenderer::visualize(brush, param);

	// increase brightness in inner color
	QBitmap innerMask = m_seekerWaveform.createMaskFromColor(s_waveformMaskColor, Qt::MaskMode::MaskOutColor);
	brush.setPen(s_waveformInnerColor);
	brush.drawPixmap(0, 0, innerMask);
}

void SlicerTWaveform::drawSeeker()
{
	m_seeker.fill(s_waveformSeekerBgColor);
	if (m_slicerTParent->m_originalSample.sampleSize() <= 1) { return; }
	QPainter brush(&m_seeker);
	brush.drawPixmap(0, 0, m_seekerWaveform);

	brush.setPen(s_sliceSeekerColor);
	for (float sliceValue : m_slicerTParent->m_slicePoints)
	{
		const int xPos = static_cast<int>(std::round(static_cast<double>(sliceValue) * m_seekerWidth));
		brush.drawLine(xPos, 0, xPos, m_seekerHeight);
	}

	double visStartPx = 0.0;
	double visEndPx = static_cast<double>(m_seekerWidth);
	seekerVisualRangePx(visStartPx, visEndPx);
	const double visWidthPx = std::max(1.0, visEndPx - visStartPx);

	if (m_noteCurrent >= 0.0f)
	{
		const double noteCurrentPosX = static_cast<double>(m_noteCurrent) * m_seekerWidth;
		const double noteStartPosX = static_cast<double>(m_noteStart) * m_seekerWidth;
		const double noteWidthX = std::max(0.0, static_cast<double>(m_noteEnd - m_noteStart) * m_seekerWidth);

		brush.setPen(s_playColor);
		brush.drawLine(QPointF(noteCurrentPosX, 0), QPointF(noteCurrentPosX, m_seekerHeight));
		brush.fillRect(QRectF(noteStartPosX, 0, noteWidthX, m_seekerHeight), s_playHighlightColor);
	}

	// Darken regions outside viewport pill
	if (visStartPx > 0.5)
	{
		brush.fillRect(QRectF(0.0, 0.0, visStartPx, m_seekerHeight), s_seekerShadowColor);
	}
	if (visEndPx < m_seekerWidth - 0.5)
	{
		brush.fillRect(QRectF(visEndPx, 0.0, m_seekerWidth - visEndPx, m_seekerHeight), s_seekerShadowColor);
	}

	// Highlight visible viewport pill
	brush.fillRect(QRectF(visStartPx, 0.0, std::max(1.0, visWidthPx - 1.0), m_seekerHeight), s_seekerHighlightColor);

	brush.setPen(QPen(s_seekerColor, 1));
	brush.drawRoundedRect(QRectF(visStartPx + 0.5, 0.5, std::max(1.0, visWidthPx - 1.0), m_seekerHeight - 1.0), 2, 2);

	// Draw subtle edge grips when handles are wide enough to grab
	if (visWidthPx >= s_minSeekerHandleSpanPx)
	{
		brush.setPen(QPen(s_seekerGripColor, 2));
		const int gripTop = m_seekerHeight / 2 - 6;
		const int gripBot = m_seekerHeight / 2 + 6;
		brush.drawLine(static_cast<int>(std::round(visStartPx)) + 2, gripTop,
			static_cast<int>(std::round(visStartPx)) + 2, gripBot);
		brush.drawLine(static_cast<int>(std::round(visEndPx)) - 2, gripTop,
			static_cast<int>(std::round(visEndPx)) - 2, gripBot);
	}
}

void SlicerTWaveform::drawEditorWaveform()
{
	m_editorWaveform.fill(s_emptyColor);
	if (m_slicerTParent->m_originalSample.sampleSize() <= 1) { return; }

	QPainter brush(&m_editorWaveform);
	const double sampleStart = std::clamp(m_seekerStart, 0.0, 1.0);
	const double sampleEnd = std::clamp(m_seekerEnd, sampleStart, 1.0);

	brush.setPen(s_waveformColor);
	const int waveformHeight = std::max(1, m_editorWaveform.height());
	const int scaledHeight = std::max(1, static_cast<int>(std::round(m_zoomLevel * waveformHeight)));
	const int zoomOffset = (waveformHeight - scaledHeight) / 2;

	const auto& sample = m_slicerTParent->m_originalSample;
	const auto param = SampleThumbnailRenderer::VisualizationParameters{
		.cache = m_slicerTParent->m_sampleThumbnailCache.get(),
		.rect = QRect(0, zoomOffset, m_editorWidth, scaledHeight),
		.sampleStart = sampleStart,
		.sampleEnd = sampleEnd,
		.amplification = sample.amplification(),
		.reversed = sample.reversed(),
	};

	SampleThumbnailRenderer::visualize(brush, param);

	// increase brightness in inner color
	QBitmap innerMask = m_editorWaveform.createMaskFromColor(s_waveformMaskColor, Qt::MaskMode::MaskOutColor);
	brush.setPen(s_waveformInnerColor);
	brush.drawPixmap(0, 0, innerMask);
}

void SlicerTWaveform::drawEditor()
{
	m_sliceEditor.fill(s_waveformEditorBgColor);
	QPainter brush(&m_sliceEditor);

	// No sample loaded
	if (m_slicerTParent->m_originalSample.sampleSize() <= 1)
	{
		brush.setPen(s_playHighlightColor);
		brush.setFont(QFont(brush.font().family(), 9, -1, false));
		brush.drawText(
			m_editorWidth / 2 - 100, m_editorHeight / 2 - 110, 200, 200, Qt::AlignCenter, tr("Click to load sample"));
		const int iconOffsetX = m_emptySampleIcon.width() / 2;
		const int iconOffsetY = m_emptySampleIcon.height() / 2 - 13;
		brush.drawPixmap(m_editorWidth / 2 - iconOffsetX, m_editorHeight / 2 - iconOffsetY, m_emptySampleIcon);
		return;
	}

	const double startNorm = m_seekerStart;
	const double endNorm = m_seekerEnd;
	const double spanNorm = std::max(1e-9, endNorm - startNorm);

	brush.setPen(s_playHighlightColor);
	const int middleY = s_arrowHeight + m_editorWaveform.height() / 2;
	brush.drawLine(0, middleY, m_editorWidth, middleY);

	brush.drawPixmap(0, s_arrowHeight, m_editorWaveform);

	brush.fillRect(0, 0, m_editorWidth, s_arrowHeight, s_waveformSeekerBgColor);

	if (m_noteCurrent >= 0.0f)
	{
		const double noteCurrentPos = (static_cast<double>(m_noteCurrent) - startNorm) / spanNorm * m_editorWidth;
		const double noteStartPos = (static_cast<double>(m_noteStart) - startNorm) / spanNorm * m_editorWidth;
		const double noteLength = static_cast<double>(m_noteEnd - m_noteStart) / spanNorm * m_editorWidth;

		if (noteStartPos + noteLength >= 0.0 && noteStartPos <= m_editorWidth)
		{
			brush.fillRect(QRectF(noteStartPos, s_arrowHeight, noteLength, m_editorHeight - s_arrowHeight),
				s_playHighlightColor);
		}
		if (noteCurrentPos >= 0.0 && noteCurrentPos <= m_editorWidth)
		{
			brush.setPen(s_playColor);
			brush.drawLine(QPointF(noteCurrentPos, s_arrowHeight), QPointF(noteCurrentPos, m_editorHeight));
		}
	}

	QFont badgeFont(brush.font().family(), 7);
	brush.setFont(badgeFont);

	const auto& slices = m_slicerTParent->m_slicePoints;
	for (auto i = std::size_t{0}; i < slices.size(); i++)
	{
		const double xPos = (static_cast<double>(slices[i]) - startNorm) / spanNorm * m_editorWidth;
		if (xPos < -16.0 || xPos > m_editorWidth + 16.0) { continue; }

		const int xInt = static_cast<int>(std::round(xPos));
		if (i == static_cast<std::size_t>(m_closestSlice))
		{
			brush.setPen(QPen(s_sliceHighlightColor, 2));
			brush.drawLine(xInt, 0, xInt, m_editorHeight);
			brush.drawPixmap(xInt - m_sliceArrow.width() / 2, 0, m_sliceArrow);
		}
		else
		{
			brush.setPen(QPen(s_sliceShadowColor, 1));
			brush.drawLine(xInt - 1, 0, xInt - 1, m_editorHeight);
			brush.setPen(QPen(s_sliceColor, 1));
			brush.drawLine(xInt, 0, xInt, m_editorHeight);
			brush.drawPixmap(xInt - m_sliceArrow.width() / 2, 0, m_sliceArrow);
		}

		// Draw crisp slice index number when adjacent slices have enough breathing room
		if (i + 1 < slices.size() && xInt >= -2 && xInt < m_editorWidth - 18)
		{
			const double nextX = (static_cast<double>(slices[i + 1]) - startNorm) / spanNorm * m_editorWidth;
			if (nextX - xPos >= 26.0)
			{
				brush.setPen(s_sliceBadgeColor);
				brush.drawText(xInt + 4, s_arrowHeight + 1, 28, 12, Qt::AlignLeft | Qt::AlignVCenter,
					QString::number(i + 1));
			}
		}
	}

	// decor
	brush.setPen(s_editorBounding);
	brush.drawLine(0, s_arrowHeight, m_editorWidth, s_arrowHeight);
	brush.drawLine(0, m_editorHeight - 1, m_editorWidth, m_editorHeight - 1);
}

void SlicerTWaveform::isPlaying(float current, float start, float end)
{
	if (!m_updateTimer.hasExpired(s_minMilisPassed)) { return; }
	m_noteCurrent = current;
	m_noteStart = start;
	m_noteEnd = end;
	drawSeeker();
	drawEditor();
	update();
	m_updateTimer.restart();
}

// this should only be called if one of the waveforms has to update
void SlicerTWaveform::updateUI()
{
	drawSeekerWaveform();
	drawEditorWaveform();
	drawSeeker();
	drawEditor();
	update();
	emit viewportChanged();
}

// updates the closest object and changes the cursor respectively
void SlicerTWaveform::updateClosest(QMouseEvent* me)
{
	const auto pos = position(me);

	m_closestObject = UIObjects::Nothing;
	m_closestSlice = -1;

	if (m_slicerTParent->m_originalSample.sampleSize() <= 1)
	{
		updateCursor();
		return;
	}

	if (pos.y() <= seekerBottomY() + s_middleMargin / 2)
	{
		const double clickPx = static_cast<double>(pos.x() - s_seekerHorMargin);
		double visStartPx = 0.0;
		double visEndPx = static_cast<double>(m_seekerWidth);
		seekerVisualRangePx(visStartPx, visEndPx);
		const double visWidthPx = visEndPx - visStartPx;

		if (visWidthPx >= s_minSeekerHandleSpanPx && std::abs(clickPx - visStartPx) <= s_seekerHandleHitPx)
		{
			m_closestObject = UIObjects::SeekerStart;
		}
		else if (visWidthPx >= s_minSeekerHandleSpanPx && std::abs(clickPx - visEndPx) <= s_seekerHandleHitPx)
		{
			m_closestObject = UIObjects::SeekerEnd;
		}
		else if (clickPx >= visStartPx - 2.0 && clickPx <= visEndPx + 2.0)
		{
			m_closestObject = UIObjects::SeekerMiddle;
		}
	}
	else
	{
		const double startNorm = m_seekerStart;
		const double spanNorm = std::max(1e-9, m_seekerEnd - m_seekerStart);
		double bestDistPx = static_cast<double>(s_sliceHitPx) + 0.5;

		const auto& slices = m_slicerTParent->m_slicePoints;
		for (auto i = std::size_t{0}; i < slices.size(); i++)
		{
			const double xPos = (static_cast<double>(slices[i]) - startNorm) / spanNorm * m_editorWidth;
			const double distPx = std::abs(xPos - static_cast<double>(pos.x()));
			if (distPx < bestDistPx)
			{
				bestDistPx = distPx;
				m_closestObject = UIObjects::SlicePoint;
				m_closestSlice = static_cast<int>(i);
			}
		}

		if (m_closestObject == UIObjects::Nothing && (m_seekerEnd - m_seekerStart) < 1.0 - 1e-6)
		{
			m_closestObject = UIObjects::EditorPan;
		}
	}

	updateCursor();
	drawSeeker();
	drawEditor();
	update();
}

void SlicerTWaveform::updateCursor()
{
	if (m_closestObject == UIObjects::SlicePoint || m_closestObject == UIObjects::SeekerStart
		|| m_closestObject == UIObjects::SeekerEnd)
	{
		setCursor(Qt::SizeHorCursor);
	}
	else if (m_middlePanning || (m_isDragging && (m_closestObject == UIObjects::SeekerMiddle || m_closestObject == UIObjects::EditorPan)))
	{
		setCursor(Qt::ClosedHandCursor);
	}
	else if ((m_closestObject == UIObjects::SeekerMiddle && (m_seekerEnd - m_seekerStart) < 1.0 - 1e-6)
		|| m_closestObject == UIObjects::EditorPan)
	{
		setCursor(Qt::OpenHandCursor);
	}
	else
	{
		setCursor(Qt::ArrowCursor);
	}
}

void SlicerTWaveform::mousePressEvent(QMouseEvent* me)
{
	const auto pos = position(me);
	m_pressPos = positionF(me);

	switch (me->button())
	{
	case Qt::MouseButton::MiddleButton:
		m_middlePanning = true;
		m_middleMoved = false;
		m_dragInitialStart = m_seekerStart;
		m_dragInitialEnd = m_seekerEnd;
		updateCursor();
		return;

	case Qt::MouseButton::LeftButton:
		if (m_slicerTParent->m_originalSample.sampleSize() <= 1)
		{
			static_cast<SlicerTView*>(parent())->openFiles();
			return;
		}
		updateClosest(me);

		// Clicking outside the minimap viewport pill jumps & centers the viewport there for immediate scrubbing
		if (pos.y() <= seekerBottomY() + s_middleMargin / 2 && m_closestObject == UIObjects::Nothing)
		{
			const double clickNorm = std::clamp(
				static_cast<double>(pos.x() - s_seekerHorMargin) / std::max(1, m_seekerWidth), 0.0, 1.0);
			const double span = m_seekerEnd - m_seekerStart;
			const double newStart = std::clamp(clickNorm - 0.5 * span, 0.0, 1.0 - span);
			setViewport(newStart, newStart + span, true);
			m_closestObject = UIObjects::SeekerMiddle;
		}

		m_dragStartNorm = std::clamp(
			static_cast<double>(pos.x() - s_seekerHorMargin) / std::max(1, m_seekerWidth), 0.0, 1.0);
		m_dragInitialStart = m_seekerStart;
		m_dragInitialEnd = m_seekerEnd;
		m_isDragging = true;
		updateCursor();
		return;

	case Qt::MouseButton::RightButton:
		updateClosest(me);
		{
			bool erased = false;
			{
				std::lock_guard<std::mutex> lock(m_slicerTParent->m_stateMutex);
				if (m_slicerTParent->m_slicePoints.size() > 2 && m_closestObject == UIObjects::SlicePoint
					&& m_closestSlice >= 0 && static_cast<std::size_t>(m_closestSlice) < m_slicerTParent->m_slicePoints.size())
				{
					m_slicerTParent->m_slicePoints.erase(m_slicerTParent->m_slicePoints.begin() + m_closestSlice);
					erased = true;
				}
			}
			if (erased)
			{
				updateClosest(me);
				emit viewportChanged();
			}
		}
		return;

	default:
		break;
	}
	updateClosest(me);
}

// sort slices after moving and remove draggable object
void SlicerTWaveform::mouseReleaseEvent(QMouseEvent* me)
{
	if (me->button() == Qt::MouseButton::MiddleButton && m_middlePanning)
	{
		m_middlePanning = false;
		if (!m_middleMoved) { resetZoom(); }
		updateClosest(me);
		return;
	}

	m_isDragging = false;
	if (m_closestObject == UIObjects::SlicePoint)
	{
		std::lock_guard<std::mutex> lock(m_slicerTParent->m_stateMutex);
		std::sort(m_slicerTParent->m_slicePoints.begin(), m_slicerTParent->m_slicePoints.end());
	}
	updateClosest(me);
}

// this handles dragging and mouse cursor changes
// what is being dragged is determined in mousePressEvent
void SlicerTWaveform::mouseMoveEvent(QMouseEvent* me)
{
	// if no button pressed, update closest and cursor
	if (me->buttons() == Qt::MouseButton::NoButton)
	{
		m_isDragging = false;
		m_middlePanning = false;
		updateClosest(me);
		return;
	}

	const auto posF = positionF(me);

	if (m_middlePanning)
	{
		const double deltaPx = posF.x() - m_pressPos.x();
		if (std::abs(deltaPx) > 3.0) { m_middleMoved = true; }
		const double span = m_dragInitialEnd - m_dragInitialStart;
		if (span < 1.0 - 1e-9)
		{
			const double deltaNorm = -(deltaPx / std::max(1, m_editorWidth)) * span;
			const double newStart = std::clamp(m_dragInitialStart + deltaNorm, 0.0, 1.0 - span);
			setViewport(newStart, newStart + span, true);
		}
		return;
	}

	const double normalizedClickSeeker = std::clamp(
		(posF.x() - s_seekerHorMargin) / std::max(1, m_seekerWidth), 0.0, 1.0);
	const double normalizedClickEditor = posF.x() / std::max(1, m_editorWidth);

	switch (m_closestObject)
	{
	case UIObjects::SeekerStart:
	{
		const double newStart = std::clamp(normalizedClickSeeker, 0.0, m_seekerEnd - minVisibleSpan());
		setViewport(newStart, m_seekerEnd, true);
		return;
	}

	case UIObjects::SeekerEnd:
	{
		const double newEnd = std::clamp(normalizedClickSeeker, m_seekerStart + minVisibleSpan(), 1.0);
		setViewport(m_seekerStart, newEnd, true);
		return;
	}

	case UIObjects::SeekerMiddle:
	{
		const double delta = normalizedClickSeeker - m_dragStartNorm;
		const double span = m_dragInitialEnd - m_dragInitialStart;
		const double newStart = std::clamp(m_dragInitialStart + delta, 0.0, 1.0 - span);
		setViewport(newStart, newStart + span, true);
		return;
	}

	case UIObjects::EditorPan:
	{
		const double deltaPx = posF.x() - m_pressPos.x();
		const double span = m_dragInitialEnd - m_dragInitialStart;
		if (span < 1.0 - 1e-9)
		{
			const double deltaNorm = -(deltaPx / std::max(1, m_editorWidth)) * span;
			const double newStart = std::clamp(m_dragInitialStart + deltaNorm, 0.0, 1.0 - span);
			setViewport(newStart, newStart + span, true);
		}
		return;
	}

	case UIObjects::SlicePoint:
		{
			std::lock_guard<std::mutex> lock(m_slicerTParent->m_stateMutex);
			if (m_closestSlice < 0
				|| static_cast<std::size_t>(m_closestSlice) >= m_slicerTParent->m_slicePoints.size())
			{
				break;
			}
			const double slicePos = m_seekerStart + normalizedClickEditor * (m_seekerEnd - m_seekerStart);
			m_slicerTParent->m_slicePoints[m_closestSlice] = static_cast<float>(std::clamp(slicePos, 0.0, 1.0));
		}
		break;

	case UIObjects::Nothing:
		break;
	}

	// Don't update closest or seeker waveform while dragging a slice marker
	drawSeeker();
	drawEditor();
	update();
}

void SlicerTWaveform::mouseDoubleClickEvent(QMouseEvent* me)
{
	if (me->button() != Qt::MouseButton::LeftButton) { return; }
	if (m_slicerTParent->m_originalSample.sampleSize() <= 1) { return; }

	const auto pos = position(me);

	// Double-click minimap resets zoom to full sample
	if (pos.y() <= seekerBottomY() + s_middleMargin / 2)
	{
		resetZoom();
		return;
	}

	const double normalizedClickEditor = std::clamp(static_cast<double>(pos.x()) / std::max(1, m_editorWidth), 0.0, 1.0);
	const double slicePosition = m_seekerStart + normalizedClickEditor * (m_seekerEnd - m_seekerStart);

	{
		std::lock_guard<std::mutex> lock(m_slicerTParent->m_stateMutex);
		if (m_slicerTParent->m_slicePoints.size() >= 512) { return; }
		m_slicerTParent->m_slicePoints.push_back(static_cast<float>(std::clamp(slicePosition, 0.0, 1.0)));
		std::sort(m_slicerTParent->m_slicePoints.begin(), m_slicerTParent->m_slicePoints.end());
	}

	drawSeeker();
	drawEditor();
	update();
	emit viewportChanged();
}

void SlicerTWaveform::wheelEvent(QWheelEvent* we)
{
	if (m_slicerTParent->m_originalSample.sampleSize() <= 1)
	{
		we->ignore();
		return;
	}

	const QPoint angle = we->angleDelta();
	const auto mods = we->modifiers();

	// Ctrl or Alt + Wheel: vertical waveform amplitude zoom
	if (mods.testFlag(Qt::ControlModifier) || mods.testFlag(Qt::AltModifier))
	{
		const double steps = static_cast<double>(angle.y()) / 120.0;
		if (std::abs(steps) > 1e-6)
		{
			m_zoomLevel = std::clamp(
				static_cast<float>(m_zoomLevel * std::pow(1.18, steps)), 0.25f, 8.0f);
			drawEditorWaveform();
			drawEditor();
			update();
		}
		we->accept();
		return;
	}

	// Shift + Wheel or horizontal touchpad scroll: pan horizontally
	if (mods.testFlag(Qt::ShiftModifier) || (angle.x() != 0 && angle.y() == 0))
	{
		const double rawDelta = (angle.x() != 0) ? -static_cast<double>(angle.x()) : -static_cast<double>(angle.y());
		const double steps = rawDelta / 120.0;
		panByFraction(steps * 0.14);
		we->accept();
		return;
	}

	// Plain Wheel: horizontal zoom centered on mouse cursor
	const double steps = static_cast<double>(angle.y()) / 120.0;
	if (std::abs(steps) > 1e-6)
	{
		const QPointF pos = we->position();
		double anchorNorm = 0.5;
		if (pos.y() <= seekerBottomY() + s_middleMargin / 2)
		{
			const double clickNorm = std::clamp(
				(pos.x() - s_seekerHorMargin) / std::max(1, m_seekerWidth), 0.0, 1.0);
			const double span = m_seekerEnd - m_seekerStart;
			if (clickNorm >= m_seekerStart && clickNorm <= m_seekerEnd && span > 1e-9)
			{
				anchorNorm = (clickNorm - m_seekerStart) / span;
			}
		}
		else
		{
			anchorNorm = std::clamp(pos.x() / std::max(1, m_editorWidth), 0.0, 1.0);
		}

		// Scroll up (positive steps) zooms in (shrinks span), scroll down zooms out
		const double factor = std::pow(1.25, -steps);
		zoomBy(factor, anchorNorm);
	}
	we->accept();
}

void SlicerTWaveform::keyPressEvent(QKeyEvent* ke)
{
	switch (ke->key())
	{
	case Qt::Key_Plus:
	case Qt::Key_Equal:
		zoomIn();
		ke->accept();
		return;
	case Qt::Key_Minus:
	case Qt::Key_Underscore:
		zoomOut();
		ke->accept();
		return;
	case Qt::Key_0:
		resetZoom();
		ke->accept();
		return;
	case Qt::Key_Left:
		panByFraction(-0.15);
		ke->accept();
		return;
	case Qt::Key_Right:
		panByFraction(0.15);
		ke->accept();
		return;
	default:
		QWidget::keyPressEvent(ke);
	}
}

void SlicerTWaveform::paintEvent(QPaintEvent* /*pe*/)
{
	QPainter p(this);

	// top gradient
	QLinearGradient bgGrad(QPointF(0, 0), QPointF(width(), height() - m_editorHeight));
	bgGrad.setColorAt(0, s_waveformEditorBgColor);
	bgGrad.setColorAt(1, s_gradientEnd);

	p.setBrush(bgGrad);
	p.setPen(s_emptyColor);
	p.drawRect(QRect(0, 0, width(), height()));
	p.setBrush(QBrush());

	// seeker
	QPainterPath path;
	path.addRoundedRect(
		QRect(s_seekerHorMargin - 2, s_seekerVerMargin - 2, m_seekerWidth + 4, m_seekerHeight + 4), 4, 4);
	p.fillPath(path, s_seekerShadowColor);
	p.drawPixmap(s_seekerHorMargin, s_seekerVerMargin, m_seeker);

	// editor
	p.setPen(QColor(s_waveformColor));
	p.drawPixmap(0, editorTopY(), m_sliceEditor);
}
} // namespace gui
} // namespace lmms
