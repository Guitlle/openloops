/*
 * GrooveShaperControls.h - Automatable models for GrooveShaper (Volume & Time Shaper)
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

#ifndef OPENLOOPS_GROOVE_SHAPER_CONTROLS_H
#define OPENLOOPS_GROOVE_SHAPER_CONTROLS_H

#include <array>
#include <memory>

#include "AutomatableModel.h"
#include "EffectControls.h"
#include "GrooveShaperDsp.h"

namespace lmms
{

class GrooveShaperEffect;

class GrooveShaperControls : public EffectControls
{
	Q_OBJECT
public:
	explicit GrooveShaperControls(GrooveShaperEffect* effect);
	~GrooveShaperControls() override = default;

	void saveSettings(QDomDocument& doc, QDomElement& parent) override;
	void loadSettings(const QDomElement& parent) override;

	QString nodeName() const override { return QStringLiteral("grooveshapercontrols"); }
	int controlCount() override
	{
		return 7 + GrooveShaperParams::kNumNodes + GrooveShaperParams::kNumTimeNodes;
	}

	gui::EffectControlDialog* createView() override;

	IntModel& rateModel() { return m_rate; }
	IntModel& timeModeModel() { return m_timeMode; }
	FloatModel& volumeDepthModel() { return m_volumeDepth; }
	FloatModel& timeMixModel() { return m_timeMix; }
	FloatModel& smoothMsModel() { return m_smoothMs; }
	BoolModel& sidechainTriggerModel() { return m_sidechainTrigger; }
	BoolModel& timeStepModeModel() { return m_timeStepMode; }
	FloatModel& nodeModel(int index) { return *m_nodes[static_cast<size_t>(index)]; }
	FloatModel& timeNodeModel(int index) { return *m_timeNodes[static_cast<size_t>(index)]; }

	void applyVolumePreset(VolumePreset preset);
	void copyTimePresetToCustom(TimeShaperMode preset);
	void resetCustomTimeNodes();

	GrooveShaperParams currentParams() const noexcept;
	GrooveShaperEffect* effect() const noexcept { return m_effect; }

signals:
	void parametersChanged();

private:
	GrooveShaperEffect* m_effect = nullptr;
	IntModel m_rate;
	IntModel m_timeMode;
	FloatModel m_volumeDepth;
	FloatModel m_timeMix;
	FloatModel m_smoothMs;
	BoolModel m_sidechainTrigger;
	BoolModel m_timeStepMode;
	std::array<std::unique_ptr<FloatModel>, GrooveShaperParams::kNumNodes> m_nodes;
	std::array<std::unique_ptr<FloatModel>, GrooveShaperParams::kNumTimeNodes> m_timeNodes;
};

} // namespace lmms

#endif // OPENLOOPS_GROOVE_SHAPER_CONTROLS_H
