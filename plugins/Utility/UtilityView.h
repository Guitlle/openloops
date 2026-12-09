/*
 * UtilityView.h - High-DPI interactive UI for Utility (Stereo & Gain Tool)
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

#ifndef OPENLOOPS_UTILITY_VIEW_H
#define OPENLOOPS_UTILITY_VIEW_H

#include <QTimer>
#include <QWidget>

#include "EffectControlDialog.h"

class QCheckBox;
class QDoubleSpinBox;
class QPushButton;

namespace lmms
{
class UtilityControls;
}

namespace lmms::gui
{

class UtilityMeterWidget : public QWidget
{
	Q_OBJECT
public:
	explicit UtilityMeterWidget(UtilityControls* controls, QWidget* parent = nullptr);
	~UtilityMeterWidget() override = default;

protected:
	void paintEvent(QPaintEvent* event) override;

private:
	UtilityControls* m_controls = nullptr;
	QTimer m_timer;
};

class UtilityView : public EffectControlDialog
{
	Q_OBJECT
public:
	explicit UtilityView(UtilityControls* controls);
	~UtilityView() override = default;

private slots:
	void syncFromModels();

private:
	UtilityControls* m_controls = nullptr;
	UtilityMeterWidget* m_meter = nullptr;

	QDoubleSpinBox* m_gainSpin = nullptr;
	QDoubleSpinBox* m_balanceSpin = nullptr;
	QDoubleSpinBox* m_widthSpin = nullptr;
	QCheckBox* m_bassMonoCheck = nullptr;
	QDoubleSpinBox* m_bassFreqSpin = nullptr;
	QDoubleSpinBox* m_widenerSpin = nullptr;

	QPushButton* m_invLBtn = nullptr;
	QPushButton* m_invRBtn = nullptr;
	QPushButton* m_swapBtn = nullptr;
	QPushButton* m_monoBtn = nullptr;
	QPushButton* m_muteBtn = nullptr;

	bool m_syncing = false;
};

} // namespace lmms::gui

#endif // OPENLOOPS_UTILITY_VIEW_H
