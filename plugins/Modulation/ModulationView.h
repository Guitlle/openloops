/*
 * ModulationView.h - High-DPI UI for 4-in-1 Modulation FX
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

#ifndef OPENLOOPS_MODULATION_VIEW_H
#define OPENLOOPS_MODULATION_VIEW_H

#include <array>

#include <QTimer>
#include <QWidget>

#include "EffectControlDialog.h"

class QDoubleSpinBox;
class QLabel;
class QPushButton;

namespace lmms
{
class ModulationControls;
}

namespace lmms::gui
{

class ModulationVisualizer : public QWidget
{
	Q_OBJECT
public:
	explicit ModulationVisualizer(ModulationControls* controls, QWidget* parent = nullptr);
	~ModulationVisualizer() override = default;

protected:
	void paintEvent(QPaintEvent* event) override;

private:
	ModulationControls* m_controls = nullptr;
	QTimer m_timer;
	float m_animPhase = 0.0f;
};

class ModulationView : public EffectControlDialog
{
	Q_OBJECT
public:
	explicit ModulationView(ModulationControls* controls);
	~ModulationView() override = default;

private slots:
	void syncFromModels();

private:
	ModulationControls* m_controls = nullptr;
	ModulationVisualizer* m_vis = nullptr;
	std::array<QPushButton*, 4> m_modeButtons{};
	QLabel* m_fbLabel = nullptr;

	QDoubleSpinBox* m_rateSpin = nullptr;
	QDoubleSpinBox* m_depthSpin = nullptr;
	QDoubleSpinBox* m_fbSpin = nullptr;
	QDoubleSpinBox* m_spreadSpin = nullptr;
	QDoubleSpinBox* m_toneSpin = nullptr;
	QDoubleSpinBox* m_mixSpin = nullptr;

	bool m_syncing = false;
};

} // namespace lmms::gui

#endif // OPENLOOPS_MODULATION_VIEW_H
