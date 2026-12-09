/*
 * ModulationControls.h - Automatable models for 4-in-1 Modulation FX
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

#ifndef OPENLOOPS_MODULATION_CONTROLS_H
#define OPENLOOPS_MODULATION_CONTROLS_H

#include "AutomatableModel.h"
#include "EffectControls.h"
#include "ModulationDsp.h"

namespace lmms
{

class ModulationEffect;

class ModulationControls : public EffectControls
{
	Q_OBJECT
public:
	explicit ModulationControls(ModulationEffect* effect);
	~ModulationControls() override = default;

	void saveSettings(QDomDocument& doc, QDomElement& parent) override;
	void loadSettings(const QDomElement& parent) override;

	QString nodeName() const override { return QStringLiteral("modulationcontrols"); }
	int controlCount() override { return 7; }

	gui::EffectControlDialog* createView() override;

	IntModel& modeModel() { return m_mode; }
	FloatModel& rateModel() { return m_rate; }
	FloatModel& depthModel() { return m_depth; }
	FloatModel& feedbackModel() { return m_feedback; }
	FloatModel& stereoPhaseModel() { return m_stereoPhase; }
	FloatModel& toneModel() { return m_tone; }
	FloatModel& mixModel() { return m_mix; }

	ModulationParams currentParams() const noexcept;
	ModulationEffect* effect() const noexcept { return m_effect; }

signals:
	void parametersChanged();

private:
	ModulationEffect* m_effect = nullptr;
	IntModel m_mode;
	FloatModel m_rate;
	FloatModel m_depth;
	FloatModel m_feedback;
	FloatModel m_stereoPhase;
	FloatModel m_tone;
	FloatModel m_mix;
};

} // namespace lmms

#endif // OPENLOOPS_MODULATION_CONTROLS_H
