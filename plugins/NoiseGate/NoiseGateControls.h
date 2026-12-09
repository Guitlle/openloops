/*
 * NoiseGateControls.h - Automatable controls for OpenLoops Noise Gate & Expander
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

#ifndef OPENLOOPS_NOISE_GATE_CONTROLS_H
#define OPENLOOPS_NOISE_GATE_CONTROLS_H

#include "AutomatableModel.h"
#include "EffectControls.h"

namespace lmms
{

class NoiseGateEffect;

class NoiseGateControls : public EffectControls
{
	Q_OBJECT
public:
	explicit NoiseGateControls(NoiseGateEffect* effect);
	~NoiseGateControls() override = default;

	void saveSettings(QDomDocument& doc, QDomElement& parent) override;
	void loadSettings(const QDomElement& elem) override;
	QString nodeName() const override { return QStringLiteral("noisegatecontrols"); }
	int controlCount() override { return 9; }

	gui::EffectControlDialog* createView() override;

	FloatModel& thresholdModel() { return m_thresholdModel; }
	FloatModel& hysteresisModel() { return m_hysteresisModel; }
	FloatModel& floorModel() { return m_floorModel; }
	FloatModel& ratioModel() { return m_ratioModel; }
	FloatModel& attackModel() { return m_attackModel; }
	FloatModel& holdModel() { return m_holdModel; }
	FloatModel& releaseModel() { return m_releaseModel; }
	FloatModel& scHpfModel() { return m_scHpfModel; }
	BoolModel& extSidechainModel() { return m_extSidechainModel; }

	NoiseGateEffect* effect() const { return m_effect; }

private:
	NoiseGateEffect* m_effect;
	FloatModel m_thresholdModel;
	FloatModel m_hysteresisModel;
	FloatModel m_floorModel;
	FloatModel m_ratioModel;
	FloatModel m_attackModel;
	FloatModel m_holdModel;
	FloatModel m_releaseModel;
	FloatModel m_scHpfModel;
	BoolModel m_extSidechainModel;
};

} // namespace lmms

#endif // OPENLOOPS_NOISE_GATE_CONTROLS_H
