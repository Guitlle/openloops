/*
 * DeEsserControls.h - Automatable controls for OpenLoops De-Esser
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

#ifndef OPENLOOPS_DEESSER_CONTROLS_H
#define OPENLOOPS_DEESSER_CONTROLS_H

#include "ComboBoxModel.h"
#include "EffectControls.h"

namespace lmms
{

class DeEsserEffect;

class DeEsserControls : public EffectControls
{
	Q_OBJECT
public:
	explicit DeEsserControls(DeEsserEffect* effect);
	~DeEsserControls() override = default;

	void saveSettings(QDomDocument& doc, QDomElement& parent) override;
	void loadSettings(const QDomElement& elem) override;
	QString nodeName() const override { return QStringLiteral("deessercontrols"); }

	int controlCount() override { return 7; }
	gui::EffectControlDialog* createView() override;

	FloatModel& frequencyModel() { return m_frequencyModel; }
	FloatModel& bandwidthModel() { return m_bandwidthModel; }
	FloatModel& thresholdModel() { return m_thresholdModel; }
	FloatModel& rangeModel() { return m_rangeModel; }
	FloatModel& releaseModel() { return m_releaseModel; }
	ComboBoxModel& modeModel() { return m_modeModel; }
	BoolModel& listenModel() { return m_listenModel; }

	DeEsserEffect* effect() const noexcept { return m_effect; }

private:
	DeEsserEffect* m_effect = nullptr;
	FloatModel m_frequencyModel;
	FloatModel m_bandwidthModel;
	FloatModel m_thresholdModel;
	FloatModel m_rangeModel;
	FloatModel m_releaseModel;
	ComboBoxModel m_modeModel;
	BoolModel m_listenModel;
};

} // namespace lmms

#endif // OPENLOOPS_DEESSER_CONTROLS_H
