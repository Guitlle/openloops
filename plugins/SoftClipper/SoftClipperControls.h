/*
 * SoftClipperControls.h - Automatable models for Soft Clipper & Saturator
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

#ifndef OPENLOOPS_SOFT_CLIPPER_CONTROLS_H
#define OPENLOOPS_SOFT_CLIPPER_CONTROLS_H

#include "AutomatableModel.h"
#include "EffectControls.h"
#include "SoftClipperDsp.h"

namespace lmms
{

class SoftClipperEffect;

class SoftClipperControls : public EffectControls
{
	Q_OBJECT
public:
	explicit SoftClipperControls(SoftClipperEffect* effect);
	~SoftClipperControls() override = default;

	void saveSettings(QDomDocument& doc, QDomElement& parent) override;
	void loadSettings(const QDomElement& parent) override;

	QString nodeName() const override { return QStringLiteral("softclippercontrols"); }
	int controlCount() override { return 8; }

	gui::EffectControlDialog* createView() override;

	FloatModel& driveModel() { return m_drive; }
	FloatModel& ceilingModel() { return m_ceiling; }
	IntModel& curveModel() { return m_curve; }
	FloatModel& kneeModel() { return m_knee; }
	IntModel& oversampleModel() { return m_oversample; }
	FloatModel& outputGainModel() { return m_outputGain; }
	BoolModel& autoGainModel() { return m_autoGain; }
	FloatModel& mixModel() { return m_mix; }

	SoftClipperParams currentParams() const noexcept;
	SoftClipperEffect* effect() const noexcept { return m_effect; }

signals:
	void parametersChanged();

private:
	SoftClipperEffect* m_effect = nullptr;
	FloatModel m_drive;
	FloatModel m_ceiling;
	IntModel m_curve;
	FloatModel m_knee;
	IntModel m_oversample;
	FloatModel m_outputGain;
	BoolModel m_autoGain;
	FloatModel m_mix;
};

} // namespace lmms

#endif // OPENLOOPS_SOFT_CLIPPER_CONTROLS_H
