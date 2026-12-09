/*
 * StereoUtilityControls.h - Automatable models for Stereo Utility plugin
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

#ifndef OPENLOOPS_STEREO_UTILITY_CONTROLS_H
#define OPENLOOPS_STEREO_UTILITY_CONTROLS_H

#include "AutomatableModel.h"
#include "EffectControls.h"

namespace lmms
{

class StereoUtilityEffect;

class StereoUtilityControls : public EffectControls
{
	Q_OBJECT
public:
	explicit StereoUtilityControls(StereoUtilityEffect* effect);
	~StereoUtilityControls() override = default;

	void saveSettings(QDomDocument& doc, QDomElement& parent) override;
	void loadSettings(const QDomElement& parent) override;

	QString nodeName() const override { return QStringLiteral("stereoutilitycontrols"); }
	int controlCount() override { return 10; }

	gui::EffectControlDialog* createView() override;

	FloatModel& gainModel() { return m_gain; }
	FloatModel& panModel() { return m_pan; }
	FloatModel& widthModel() { return m_width; }
	FloatModel& monoBassModel() { return m_monoBass; }
	FloatModel& widenerModel() { return m_widener; }
	BoolModel& invertLeftModel() { return m_invertLeft; }
	BoolModel& invertRightModel() { return m_invertRight; }
	BoolModel& swapLRModel() { return m_swapLR; }
	BoolModel& muteModel() { return m_mute; }
	IntModel& listenModeModel() { return m_listenMode; }

	StereoUtilityEffect* effect() const { return m_effect; }

private:
	StereoUtilityEffect* m_effect = nullptr;
	FloatModel m_gain;
	FloatModel m_pan;
	FloatModel m_width;
	FloatModel m_monoBass;
	FloatModel m_widener;
	BoolModel m_invertLeft;
	BoolModel m_invertRight;
	BoolModel m_swapLR;
	BoolModel m_mute;
	IntModel m_listenMode;
};

} // namespace lmms

#endif // OPENLOOPS_STEREO_UTILITY_CONTROLS_H
