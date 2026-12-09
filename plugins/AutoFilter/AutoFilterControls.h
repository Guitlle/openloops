/*
 * AutoFilterControls.h - Automatable models for AutoFilter plugin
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

#ifndef OPENLOOPS_AUTO_FILTER_CONTROLS_H
#define OPENLOOPS_AUTO_FILTER_CONTROLS_H

#include "AutomatableModel.h"
#include "EffectControls.h"

namespace lmms
{

class AutoFilterEffect;

class AutoFilterControls : public EffectControls
{
	Q_OBJECT
public:
	explicit AutoFilterControls(AutoFilterEffect* effect);
	~AutoFilterControls() override = default;

	void saveSettings(QDomDocument& doc, QDomElement& parent) override;
	void loadSettings(const QDomElement& parent) override;

	QString nodeName() const override { return QStringLiteral("autofiltercontrols"); }
	int controlCount() override { return 8; }

	gui::EffectControlDialog* createView() override;

	IntModel& typeModel() { return m_type; }
	FloatModel& cutoffModel() { return m_cutoff; }
	FloatModel& resonanceModel() { return m_resonance; }
	FloatModel& driveModel() { return m_drive; }
	FloatModel& lfoRateModel() { return m_lfoRate; }
	FloatModel& lfoDepthModel() { return m_lfoDepth; }
	IntModel& lfoShapeModel() { return m_lfoShape; }
	FloatModel& envDepthModel() { return m_envDepth; }

	AutoFilterEffect* effect() const { return m_effect; }

private:
	AutoFilterEffect* m_effect = nullptr;
	IntModel m_type;
	FloatModel m_cutoff;
	FloatModel m_resonance;
	FloatModel m_drive;
	FloatModel m_lfoRate;
	FloatModel m_lfoDepth;
	IntModel m_lfoShape;
	FloatModel m_envDepth;
};

} // namespace lmms

#endif // OPENLOOPS_AUTO_FILTER_CONTROLS_H
