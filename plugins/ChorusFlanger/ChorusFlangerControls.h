/*
 * ChorusFlangerControls.h - Automatable models for Chorus / Flanger / Phaser plugin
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

#ifndef OPENLOOPS_CHORUS_FLANGER_CONTROLS_H
#define OPENLOOPS_CHORUS_FLANGER_CONTROLS_H

#include "AutomatableModel.h"
#include "EffectControls.h"

namespace lmms
{

class ChorusFlangerEffect;

class ChorusFlangerControls : public EffectControls
{
	Q_OBJECT
public:
	explicit ChorusFlangerControls(ChorusFlangerEffect* effect);
	~ChorusFlangerControls() override = default;

	void saveSettings(QDomDocument& doc, QDomElement& parent) override;
	void loadSettings(const QDomElement& parent) override;

	QString nodeName() const override { return QStringLiteral("chorusflangercontrols"); }
	int controlCount() override { return 7; }

	gui::EffectControlDialog* createView() override;

	IntModel& modeModel() { return m_mode; }
	FloatModel& rateModel() { return m_rate; }
	FloatModel& depthModel() { return m_depth; }
	FloatModel& feedbackModel() { return m_feedback; }
	FloatModel& spreadModel() { return m_spread; }
	FloatModel& toneModel() { return m_tone; }
	FloatModel& mixModel() { return m_mix; }

	ChorusFlangerEffect* effect() const { return m_effect; }

private:
	ChorusFlangerEffect* m_effect = nullptr;
	IntModel m_mode;
	FloatModel m_rate;
	FloatModel m_depth;
	FloatModel m_feedback;
	FloatModel m_spread;
	FloatModel m_tone;
	FloatModel m_mix;
};

} // namespace lmms

#endif // OPENLOOPS_CHORUS_FLANGER_CONTROLS_H
