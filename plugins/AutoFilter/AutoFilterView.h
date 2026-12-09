/*
 * AutoFilterView.h - Custom UI for AutoFilter plugin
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

#ifndef OPENLOOPS_AUTO_FILTER_VIEW_H
#define OPENLOOPS_AUTO_FILTER_VIEW_H

#include <QTimer>

#include "EffectControlDialog.h"

class QComboBox;
class QLabel;

namespace lmms
{

class AutoFilterControls;

namespace gui
{

class Knob;
class FilterResponseDisplay;

class AutoFilterView : public EffectControlDialog
{
	Q_OBJECT
public:
	explicit AutoFilterView(AutoFilterControls* controls);
	~AutoFilterView() override = default;

private slots:
	void updateDisplay();

private:
	AutoFilterControls* m_controls = nullptr;
	QComboBox* m_typeCombo = nullptr;
	QComboBox* m_shapeCombo = nullptr;
	QLabel* m_cutoffLabel = nullptr;
	FilterResponseDisplay* m_display = nullptr;
	QTimer m_timer;
};

} // namespace gui
} // namespace lmms

#endif // OPENLOOPS_AUTO_FILTER_VIEW_H
