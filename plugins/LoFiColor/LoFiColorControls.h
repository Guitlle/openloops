/*
 * LoFiColorControls.h - Automatable models for LoFiColor Retro Texture FX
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

#ifndef OPENLOOPS_LOFI_COLOR_CONTROLS_H
#define OPENLOOPS_LOFI_COLOR_CONTROLS_H

#include "AutomatableModel.h"
#include "EffectControls.h"
#include "LoFiColorDsp.h"

namespace lmms
{

class LoFiColorEffect;

class LoFiColorControls : public EffectControls
{
	Q_OBJECT
public:
	explicit LoFiColorControls(LoFiColorEffect* effect);
	~LoFiColorControls() override = default;

	void saveSettings(QDomDocument& doc, QDomElement& parent) override;
	void loadSettings(const QDomElement& parent) override;

	QString nodeName() const override { return QStringLiteral("loficolorcontrols"); }
	int controlCount() override { return 13; }

	gui::EffectControlDialog* createView() override;

	FloatModel& wobbleAmountModel() { return m_wobbleAmount; }
	FloatModel& wobbleRateModel() { return m_wobbleRate; }
	FloatModel& flutterModel() { return m_flutter; }
	FloatModel& noiseAmountModel() { return m_noiseAmount; }
	BoolModel& noiseFollowModel() { return m_noiseFollow; }
	FloatModel& bitDepthModel() { return m_bitDepth; }
	FloatModel& downsampleModel() { return m_downsample; }
	FloatModel& driveModel() { return m_drive; }
	FloatModel& hpFreqModel() { return m_hpFreq; }
	FloatModel& lpFreqModel() { return m_lpFreq; }
	FloatModel& spaceModel() { return m_space; }
	FloatModel& mixModel() { return m_mix; }
	FloatModel& outputGainModel() { return m_outputGain; }

	void applyPreset(LoFiPreset preset);
	LoFiColorParams currentParams() const noexcept;
	LoFiColorEffect* effect() const noexcept { return m_effect; }

signals:
	void parametersChanged();

private:
	LoFiColorEffect* m_effect = nullptr;
	FloatModel m_wobbleAmount;
	FloatModel m_wobbleRate;
	FloatModel m_flutter;
	FloatModel m_noiseAmount;
	BoolModel m_noiseFollow;
	FloatModel m_bitDepth;
	FloatModel m_downsample;
	FloatModel m_drive;
	FloatModel m_hpFreq;
	FloatModel m_lpFreq;
	FloatModel m_space;
	FloatModel m_mix;
	FloatModel m_outputGain;
};

} // namespace lmms

#endif // OPENLOOPS_LOFI_COLOR_CONTROLS_H
