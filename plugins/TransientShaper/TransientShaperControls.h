/*
 * TransientShaperControls.h - Automatable controls for OpenLoops Transient Shaper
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

#ifndef OPENLOOPS_TRANSIENT_SHAPER_CONTROLS_H
#define OPENLOOPS_TRANSIENT_SHAPER_CONTROLS_H

#include "AutomatableModel.h"
#include "EffectControls.h"

namespace lmms
{

class TransientShaperEffect;

class TransientShaperControls : public EffectControls
{
	Q_OBJECT
public:
	explicit TransientShaperControls(TransientShaperEffect* effect);
	~TransientShaperControls() override = default;

	void saveSettings(QDomDocument& doc, QDomElement& parent) override;
	void loadSettings(const QDomElement& elem) override;
	QString nodeName() const override { return QStringLiteral("transientshapercontrols"); }
	int controlCount() override { return 6; }

	gui::EffectControlDialog* createView() override;

	FloatModel& attackModel() { return m_attackModel; }
	FloatModel& sustainModel() { return m_sustainModel; }
	FloatModel& speedModel() { return m_speedModel; }
	FloatModel& releaseModel() { return m_releaseModel; }
	FloatModel& outputGainModel() { return m_outputGainModel; }
	BoolModel& softClipModel() { return m_softClipModel; }

	TransientShaperEffect* effect() const { return m_effect; }

private:
	TransientShaperEffect* m_effect;
	FloatModel m_attackModel;
	FloatModel m_sustainModel;
	FloatModel m_speedModel;
	FloatModel m_releaseModel;
	FloatModel m_outputGainModel;
	BoolModel m_softClipModel;
};

} // namespace lmms

#endif // OPENLOOPS_TRANSIENT_SHAPER_CONTROLS_H
