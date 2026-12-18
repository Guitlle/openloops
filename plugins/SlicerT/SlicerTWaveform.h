/*
 * SlicerTWaveform.h - declaration of class SlicerTWaveform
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

#ifndef LMMS_GUI_SLICERT_WAVEFORM_H
#define LMMS_GUI_SLICERT_WAVEFORM_H

#include <QElapsedTimer>
#include <QWidget>

namespace lmms {

class SlicerT;

namespace gui {

class SlicerTWaveform : public QWidget
{
	Q_OBJECT

signals:
	void viewportChanged();

public slots:
	void updateUI();
	void isPlaying(float current, float start, float end);
	void zoomIn();
	void zoomOut();
	void resetZoom();

public:
	SlicerTWaveform(int totalWidth, int totalHeight, SlicerT* instrument, QWidget* parent);

	Q_INVOKABLE void zoomBy(double factor, double anchorNorm = 0.5);
	Q_INVOKABLE void panByFraction(double deltaFrac);
	Q_INVOKABLE double viewStart() const { return m_seekerStart; }
	Q_INVOKABLE double viewEnd() const { return m_seekerEnd; }
	Q_INVOKABLE double zoomFactor() const;

	// predefined sizes
	static constexpr int s_seekerHorMargin = 5;
	static constexpr int s_seekerVerMargin = 6;
	static constexpr int s_middleMargin = 6;
	static constexpr int s_arrowHeight = 5;

	// interaction behavior values
	static constexpr int s_sliceHitPx = 8;
	static constexpr int s_seekerHandleHitPx = 5;
	static constexpr double s_minSeekerVisualWidthPx = 8.0;
	static constexpr double s_minSeekerHandleSpanPx = 18.0;
	static constexpr int s_minMilisPassed = 10;

	enum class UIObjects
	{
		Nothing,
		SeekerStart,
		SeekerEnd,
		SeekerMiddle,
		SlicePoint,
		EditorPan,
	};

protected:
	void mousePressEvent(QMouseEvent* me) override;
	void mouseReleaseEvent(QMouseEvent* me) override;
	void mouseMoveEvent(QMouseEvent* me) override;
	void mouseDoubleClickEvent(QMouseEvent* me) override;
	void wheelEvent(QWheelEvent* we) override;
	void keyPressEvent(QKeyEvent* ke) override;

	void paintEvent(QPaintEvent* pe) override;
	void resizeEvent(QResizeEvent* event) override;

private:
	int m_width;
	int m_height;

	int m_seekerHeight; // used to calculate all vertical sizes
	int m_seekerWidth;
	int m_editorHeight;
	int m_editorWidth;

	UIObjects m_closestObject = UIObjects::Nothing;
	int m_closestSlice = -1;

	double m_seekerStart = 0.0;
	double m_seekerEnd = 1.0;

	double m_dragStartNorm = 0.0;
	double m_dragInitialStart = 0.0;
	double m_dragInitialEnd = 1.0;
	QPointF m_pressPos;
	bool m_isDragging = false;
	bool m_middlePanning = false;
	bool m_middleMoved = false;

	float m_noteCurrent = -1.0f;
	float m_noteStart = 0.0f;
	float m_noteEnd = 0.0f;

	float m_zoomLevel = 1.0f;

	QPixmap m_sliceArrow;
	QPixmap m_seeker;
	QPixmap m_seekerWaveform;
	QPixmap m_editorWaveform;
	QPixmap m_sliceEditor;
	QPixmap m_emptySampleIcon;

	SlicerT* m_slicerTParent;

	QElapsedTimer m_updateTimer;

	int seekerBottomY() const { return s_seekerVerMargin + m_seekerHeight; }
	int editorTopY() const { return s_seekerVerMargin + m_seekerHeight + s_middleMargin; }
	double minVisibleSpan() const;
	void seekerVisualRangePx(double& startPx, double& endPx) const;
	void setViewport(double start, double end, bool redrawWaveform = true);
	void onSampleLoaded();

	void drawSeekerWaveform();
	void drawSeeker();
	void drawEditorWaveform();
	void drawEditor();

	void updateClosest(QMouseEvent* me);
	void updateCursor();
};
} // namespace gui
} // namespace lmms
#endif // LMMS_GUI_SLICERT_WAVEFORM_H
