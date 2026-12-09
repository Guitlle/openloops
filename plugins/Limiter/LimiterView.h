/*
 * LimiterView.h - Custom UI for Limiter / Soft Clipper effect plugin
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

#ifndef OPENLOOPS_LIMITER_VIEW_H
#define OPENLOOPS_LIMITER_VIEW_H

#include <QTimer>

#include "EffectControlDialog.h"

class QComboBox;
class QLabel;

namespace lmms
{

class LimiterControls;

namespace gui
{

class Knob;
class LimiterMeterWidget;

class LimiterView : public EffectControlDialog
{
	Q_OBJECT
public:
	explicit LimiterView(LimiterControls* controls);
	~LimiterView() override = default;

private slots:
	void updateMeters();

private:
	LimiterControls* m_controls = nullptr;
	Knob* m_gainKnob = nullptr;
	Knob* m_ceilingKnob = nullptr;
	Knob* m_releaseKnob = nullptr;
	Knob* m_lookaheadKnob = nullptr;
	QComboBox* m_modeCombo = nullptr;
	QLabel* m_grLabel = nullptr;
	LimiterMeterWidget* m_meter = nullptr;
	QTimer m_timer;
};

} // namespace gui
} // namespace lmms

#endif // OPENLOOPS_LIMITER_VIEW_H
