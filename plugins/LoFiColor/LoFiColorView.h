/*
 * LoFiColorView.h - High-DPI 5-module UI for Lo-Fi Color (Tape / Vinyl / Crush)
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

#ifndef OPENLOOPS_LOFI_COLOR_VIEW_H
#define OPENLOOPS_LOFI_COLOR_VIEW_H

#include <QTimer>
#include <QWidget>

#include "EffectControlDialog.h"

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;

namespace lmms
{
class LoFiColorControls;
}

namespace lmms::gui
{

class LoFiVisualizer : public QWidget
{
	Q_OBJECT
public:
	explicit LoFiVisualizer(LoFiColorControls* controls, QWidget* parent = nullptr);
	~LoFiVisualizer() override = default;

protected:
	void paintEvent(QPaintEvent* event) override;

private:
	LoFiColorControls* m_controls = nullptr;
	QTimer m_timer;
	float m_spinAngle = 0.0f;
};

class LoFiColorView : public EffectControlDialog
{
	Q_OBJECT
public:
	explicit LoFiColorView(LoFiColorControls* controls);
	~LoFiColorView() override = default;

private slots:
	void syncFromModels();

private:
	LoFiColorControls* m_controls = nullptr;
	LoFiVisualizer* m_vis = nullptr;
	QComboBox* m_presetCombo = nullptr;

	QDoubleSpinBox* m_wobbleSpin = nullptr;
	QDoubleSpinBox* m_wobbleRateSpin = nullptr;
	QDoubleSpinBox* m_flutterSpin = nullptr;
	QDoubleSpinBox* m_noiseSpin = nullptr;
	QCheckBox* m_noiseFollowCheck = nullptr;
	QDoubleSpinBox* m_bitsSpin = nullptr;
	QDoubleSpinBox* m_dsSpin = nullptr;
	QDoubleSpinBox* m_driveSpin = nullptr;
	QDoubleSpinBox* m_hpSpin = nullptr;
	QDoubleSpinBox* m_lpSpin = nullptr;
	QDoubleSpinBox* m_spaceSpin = nullptr;
	QDoubleSpinBox* m_mixSpin = nullptr;
	QDoubleSpinBox* m_outGainSpin = nullptr;

	bool m_syncing = false;
};

} // namespace lmms::gui

#endif // OPENLOOPS_LOFI_COLOR_VIEW_H
