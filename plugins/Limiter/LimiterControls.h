/*
 * LimiterControls.h - Automatable models for True-Peak Limiter & LUFS Meter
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

#ifndef OPENLOOPS_LIMITER_CONTROLS_H
#define OPENLOOPS_LIMITER_CONTROLS_H

#include "AutomatableModel.h"
#include "EffectControls.h"
#include "LimiterDsp.h"

namespace lmms
{

class LimiterEffect;

class LimiterControls : public EffectControls
{
	Q_OBJECT
public:
	explicit LimiterControls(LimiterEffect* effect);
	~LimiterControls() override = default;

	void saveSettings(QDomDocument& doc, QDomElement& parent) override;
	void loadSettings(const QDomElement& parent) override;

	QString nodeName() const override { return QStringLiteral("limitercontrols"); }
	int controlCount() override { return 6; }

	gui::EffectControlDialog* createView() override;

	FloatModel& gainModel() { return m_gain; }
	FloatModel& ceilingModel() { return m_ceiling; }
	FloatModel& releaseModel() { return m_release; }
	BoolModel& autoReleaseModel() { return m_autoRelease; }
	BoolModel& truePeakModel() { return m_truePeak; }
	FloatModel& softClipModel() { return m_softClip; }

	LimiterParams currentParams() const noexcept;
	LimiterEffect* effect() const noexcept { return m_effect; }

signals:
	void parametersChanged();

private:
	LimiterEffect* m_effect = nullptr;
	FloatModel m_gain;
	FloatModel m_ceiling;
	FloatModel m_release;
	BoolModel m_autoRelease;
	BoolModel m_truePeak;
	FloatModel m_softClip;
};

} // namespace lmms

#endif // OPENLOOPS_LIMITER_CONTROLS_H
