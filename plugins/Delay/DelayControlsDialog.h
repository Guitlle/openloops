/*
 * DelayControlsDialog.h - Modern Dark Qt 6 Studio UI for OpenLoops Studio Delay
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

#ifndef DELAYCONTROLSDIALOG_H
#define DELAYCONTROLSDIALOG_H

#include <array>

#include <QPointer>
#include <QTimer>
#include <QWidget>

#include "EffectControlDialog.h"

class QComboBox;
class QLabel;
class QPushButton;

namespace lmms
{

class DelayControls;

namespace gui
{

class Knob;

class DelayTapVisualizer : public QWidget
{
	Q_OBJECT
public:
	explicit DelayTapVisualizer(DelayControls* controls, QWidget* parent = nullptr);

protected:
	void paintEvent(QPaintEvent* event) override;
	void mousePressEvent(QMouseEvent* event) override;
	void mouseMoveEvent(QMouseEvent* event) override;
	void mouseReleaseEvent(QMouseEvent* event) override;

private:
	void handleDrag(const QPointF& pt);

	QPointer<DelayControls> m_controls;
	bool m_dragging = false;
};

class DelayControlsDialog : public EffectControlDialog
{
	Q_OBJECT
public:
	explicit DelayControlsDialog(DelayControls* controls);
	~DelayControlsDialog() override;

	QSize sizeHint() const override { return QSize(486, 332); }
	QSize minimumSizeHint() const override { return QSize(486, 332); }

protected:
	void showEvent(QShowEvent* event) override;
	void hideEvent(QHideEvent* event) override;

private slots:
	void syncFromModels();

private:
	QPointer<DelayControls> m_controls;

	QComboBox* m_presetCombo = nullptr;
	QComboBox* m_charCombo = nullptr;
	std::array<QPushButton*, 3> m_routingBtns{};
	QPushButton* m_syncBtn = nullptr;

	QComboBox* m_divLCombo = nullptr;
	QComboBox* m_divRCombo = nullptr;
	Knob* m_timeLKnob = nullptr;
	Knob* m_timeRKnob = nullptr;
	QLabel* m_rightLbl = nullptr;

	DelayTapVisualizer* m_visualizer = nullptr;
	QTimer m_timer;
	float m_lastVizMsL = -1.0f;
	float m_lastVizMsR = -1.0f;
	float m_lastVizDuck = -1.0f;
	float m_lastVizFb = -1.0f;
	float m_lastVizWet = -1.0f;
	int m_lastVizRouting = -1;
};

} // namespace gui
} // namespace lmms

#endif // DELAYCONTROLSDIALOG_H
