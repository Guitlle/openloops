/*
 * PhaseRingWidget.h - Circular phase-ring centerpiece widget for Loop Deck cards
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

#ifndef OPENLOOPS_GUI_PHASE_RING_WIDGET_H
#define OPENLOOPS_GUI_PHASE_RING_WIDGET_H

#include <QWidget>
#include <array>

#include "LoopDeck.h"
#include "lmms_export.h"

namespace lmms::gui
{

class LMMS_EXPORT PhaseRingWidget : public QWidget
{
	Q_OBJECT
public:
	explicit PhaseRingWidget(QWidget* parent = nullptr);
	~PhaseRingWidget() override = default;

	void setLoopKind(LoopKind kind);
	void setStepsPerCycle(int steps);
	void setAudioOverview(const std::array<float, 64>& overview);
	void updateTelemetry(const LoopSlotTelemetry& tel);
	void setRingDiameter(int px);

	QSize sizeHint() const override { return {m_diameter, m_diameter}; }
	QSize minimumSizeHint() const override { return {108, 108}; }

signals:
	void primaryClicked();
	void contextMenuRequested(const QPoint& globalPos);
	void phaseOffsetDragged(double frac);

protected:
	void paintEvent(QPaintEvent* event) override;
	void mousePressEvent(QMouseEvent* event) override;
	void mouseMoveEvent(QMouseEvent* event) override;
	void mouseReleaseEvent(QMouseEvent* event) override;
	void enterEvent(QEnterEvent* event) override;
	void leaveEvent(QEvent* event) override;

private:
	double angleToPhaseFrac(const QPointF& pos) const noexcept;

	LoopKind m_kind = LoopKind::Audio;
	int m_steps = 16;
	std::array<float, 64> m_overview{};
	LoopSlotTelemetry m_tel{};
	bool m_hovered = false;
	bool m_draggingPhase = false;
	double m_dragStartAngleFrac = 0.0;
	double m_dragStartOffsetFrac = 0.0;
	float m_pulsePhase = 0.0f;
	int m_diameter = 126;
};

} // namespace lmms::gui

#endif // OPENLOOPS_GUI_PHASE_RING_WIDGET_H
