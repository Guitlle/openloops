/*
 * GrooveShaperView.h - Interactive drawable curve UI for GrooveShaper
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

#ifndef OPENLOOPS_GROOVE_SHAPER_VIEW_H
#define OPENLOOPS_GROOVE_SHAPER_VIEW_H

#include <QTimer>
#include <QWidget>

#include "EffectControlDialog.h"

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QPushButton;

namespace lmms
{
class GrooveShaperControls;
}

namespace lmms::gui
{

class GrooveShaperCanvas : public QWidget
{
	Q_OBJECT
public:
	enum class EditLane
	{
		Volume = 0,
		Time = 1
	};

	explicit GrooveShaperCanvas(GrooveShaperControls* controls, QWidget* parent = nullptr);
	~GrooveShaperCanvas() override = default;

	void setEditLane(EditLane lane);
	EditLane editLane() const noexcept { return m_editLane; }

protected:
	void paintEvent(QPaintEvent* event) override;
	void mousePressEvent(QMouseEvent* event) override;
	void mouseMoveEvent(QMouseEvent* event) override;
	void mouseReleaseEvent(QMouseEvent* event) override;

private:
	void editNodeAt(const QPointF& pos, bool resetToDefault = false);

	GrooveShaperControls* m_controls = nullptr;
	QTimer m_timer;
	EditLane m_editLane = EditLane::Volume;
	bool m_dragging = false;
	bool m_rightDragging = false;
	int m_lastEditIdx = -1;
	float m_lastEditVal = 0.0f;
};

class GrooveShaperView : public EffectControlDialog
{
	Q_OBJECT
public:
	explicit GrooveShaperView(GrooveShaperControls* controls);
	~GrooveShaperView() override = default;

private slots:
	void syncFromModels();

private:
	void setEditLane(GrooveShaperCanvas::EditLane lane);

	GrooveShaperControls* m_controls = nullptr;
	GrooveShaperCanvas* m_canvas = nullptr;

	QComboBox* m_rateCombo = nullptr;
	QComboBox* m_timeCombo = nullptr;
	QComboBox* m_volPresetCombo = nullptr;
	QPushButton* m_volLaneBtn = nullptr;
	QPushButton* m_timeLaneBtn = nullptr;
	QCheckBox* m_timeStepCheck = nullptr;
	QPushButton* m_timeResetBtn = nullptr;
	QDoubleSpinBox* m_depthSpin = nullptr;
	QDoubleSpinBox* m_timeMixSpin = nullptr;
	QDoubleSpinBox* m_smoothSpin = nullptr;
	QCheckBox* m_scTrigCheck = nullptr;

	bool m_syncing = false;
};

} // namespace lmms::gui

#endif // OPENLOOPS_GROOVE_SHAPER_VIEW_H
