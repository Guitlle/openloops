/*
 * StereoUtilityView.h - Custom UI for Stereo Utility plugin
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

#ifndef OPENLOOPS_STEREO_UTILITY_VIEW_H
#define OPENLOOPS_STEREO_UTILITY_VIEW_H

#include <QTimer>

#include "EffectControlDialog.h"

class QCheckBox;
class QComboBox;
class QLabel;

namespace lmms
{

class StereoUtilityControls;

namespace gui
{

class Knob;
class CorrelationMeterWidget;

class StereoUtilityView : public EffectControlDialog
{
	Q_OBJECT
public:
	explicit StereoUtilityView(StereoUtilityControls* controls);
	~StereoUtilityView() override = default;

private slots:
	void updateMeters();

private:
	StereoUtilityControls* m_controls = nullptr;
	Knob* m_gainKnob = nullptr;
	Knob* m_panKnob = nullptr;
	Knob* m_widthKnob = nullptr;
	Knob* m_monoBassKnob = nullptr;
	Knob* m_widenerKnob = nullptr;
	QCheckBox* m_invLCheck = nullptr;
	QCheckBox* m_invRCheck = nullptr;
	QCheckBox* m_swapCheck = nullptr;
	QCheckBox* m_muteCheck = nullptr;
	QComboBox* m_listenCombo = nullptr;
	QLabel* m_corrLabel = nullptr;
	CorrelationMeterWidget* m_corrMeter = nullptr;
	QTimer m_timer;
};

} // namespace gui
} // namespace lmms

#endif // OPENLOOPS_STEREO_UTILITY_VIEW_H
