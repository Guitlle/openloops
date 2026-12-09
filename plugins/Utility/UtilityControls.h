/*
 * UtilityControls.h - Automatable models for Utility (Stereo & Gain Tool)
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

#ifndef OPENLOOPS_UTILITY_CONTROLS_H
#define OPENLOOPS_UTILITY_CONTROLS_H

#include "AutomatableModel.h"
#include "EffectControls.h"
#include "UtilityDsp.h"

namespace lmms
{

class UtilityEffect;

class UtilityControls : public EffectControls
{
	Q_OBJECT
public:
	explicit UtilityControls(UtilityEffect* effect);
	~UtilityControls() override = default;

	void saveSettings(QDomDocument& doc, QDomElement& parent) override;
	void loadSettings(const QDomElement& parent) override;

	QString nodeName() const override { return QStringLiteral("utilitycontrols"); }
	int controlCount() override { return 11; }

	gui::EffectControlDialog* createView() override;

	FloatModel& gainModel() { return m_gain; }
	FloatModel& balanceModel() { return m_balance; }
	FloatModel& widthModel() { return m_width; }
	BoolModel& bassMonoModel() { return m_bassMono; }
	FloatModel& bassMonoFreqModel() { return m_bassMonoFreq; }
	FloatModel& widenerModel() { return m_widener; }
	BoolModel& invertLModel() { return m_invertL; }
	BoolModel& invertRModel() { return m_invertR; }
	BoolModel& swapLRModel() { return m_swapLR; }
	BoolModel& monoSumModel() { return m_monoSum; }
	BoolModel& muteModel() { return m_mute; }

	UtilityParams currentParams() const noexcept;
	UtilityEffect* effect() const noexcept { return m_effect; }

signals:
	void parametersChanged();

private:
	UtilityEffect* m_effect = nullptr;
	FloatModel m_gain;
	FloatModel m_balance;
	FloatModel m_width;
	BoolModel m_bassMono;
	FloatModel m_bassMonoFreq;
	FloatModel m_widener;
	BoolModel m_invertL;
	BoolModel m_invertR;
	BoolModel m_swapLR;
	BoolModel m_monoSum;
	BoolModel m_mute;
};

} // namespace lmms

#endif // OPENLOOPS_UTILITY_CONTROLS_H
