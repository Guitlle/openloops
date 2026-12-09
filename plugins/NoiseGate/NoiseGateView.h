/*
 * NoiseGateView.h - Custom Qt UI for OpenLoops Noise Gate & Expander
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

#ifndef OPENLOOPS_NOISE_GATE_VIEW_H
#define OPENLOOPS_NOISE_GATE_VIEW_H

#include <QTimer>

#include "EffectControlDialog.h"

namespace lmms
{
class NoiseGateControls;

namespace gui
{

class NoiseGateCurveWidget;

class NoiseGateView : public EffectControlDialog
{
	Q_OBJECT
public:
	explicit NoiseGateView(NoiseGateControls* controls);
	~NoiseGateView() override = default;

private slots:
	void onMeterTick();

private:
	NoiseGateControls* m_controls;
	NoiseGateCurveWidget* m_curveWidget = nullptr;
	QTimer m_meterTimer;
};

} // namespace gui
} // namespace lmms

#endif // OPENLOOPS_NOISE_GATE_VIEW_H
