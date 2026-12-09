/*
 * TunerControls.h - Automatable controls for OpenLoops Chromatic Tuner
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

#ifndef OPENLOOPS_TUNER_CONTROLS_H
#define OPENLOOPS_TUNER_CONTROLS_H

#include "AutomatableModel.h"
#include "EffectControls.h"

namespace lmms
{

class TunerEffect;

class TunerControls : public EffectControls
{
	Q_OBJECT
public:
	explicit TunerControls(TunerEffect* effect);
	~TunerControls() override = default;

	void saveSettings(QDomDocument& doc, QDomElement& parent) override;
	void loadSettings(const QDomElement& elem) override;
	QString nodeName() const override { return QStringLiteral("tunercontrols"); }
	int controlCount() override { return 3; }

	gui::EffectControlDialog* createView() override;

	FloatModel& referenceA4Model() { return m_referenceA4Model; }
	FloatModel& gateDbModel() { return m_gateDbModel; }
	BoolModel& muteOutputModel() { return m_muteOutputModel; }

	TunerEffect* effect() const { return m_effect; }

private:
	TunerEffect* m_effect;
	FloatModel m_referenceA4Model;
	FloatModel m_gateDbModel;
	BoolModel m_muteOutputModel;
};

} // namespace lmms

#endif // OPENLOOPS_TUNER_CONTROLS_H
