/*
 * LimiterControls.h - Automatable parameters for Limiter / Soft Clipper plugin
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
	int controlCount() override { return 5; }

	gui::EffectControlDialog* createView() override;

	FloatModel& inputGainModel() { return m_inputGain; }
	FloatModel& ceilingModel() { return m_ceiling; }
	FloatModel& releaseModel() { return m_release; }
	FloatModel& lookaheadModel() { return m_lookahead; }
	const FloatModel& lookaheadModel() const { return m_lookahead; }
	IntModel& modeModel() { return m_mode; }
	const IntModel& modeModel() const { return m_mode; }

	LimiterEffect* effect() const { return m_effect; }

private:
	LimiterEffect* m_effect = nullptr;
	FloatModel m_inputGain;
	FloatModel m_ceiling;
	FloatModel m_release;
	FloatModel m_lookahead;
	IntModel m_mode;
};

} // namespace lmms

#endif // OPENLOOPS_LIMITER_CONTROLS_H
