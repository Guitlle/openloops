/*
 * Ps1SpuControls.h - Automatable controls & presets for PS1 SPU FX plugin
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

#ifndef LMMS_PS1_SPU_CONTROLS_H
#define LMMS_PS1_SPU_CONTROLS_H

#include "AutomatableModel.h"
#include "EffectControls.h"

#include <QStringList>

namespace lmms
{

class Ps1SpuEffect;

namespace gui
{
class Ps1SpuView;
}

class Ps1SpuControls : public EffectControls
{
	Q_OBJECT
public:
	explicit Ps1SpuControls(Ps1SpuEffect* effect);
	~Ps1SpuControls() override = default;

	void saveSettings(QDomDocument& doc, QDomElement& parent) override;
	void loadSettings(const QDomElement& elem) override;
	inline QString nodeName() const override { return QStringLiteral("ps1spucontrols"); }
	int controlCount() override { return 7; }
	gui::EffectControlDialog* createView() override;

	FloatModel& clockHzModel() { return m_clockHz; }
	FloatModel& adpcmGritModel() { return m_adpcmGrit; }
	IntModel& spaceModeModel() { return m_spaceMode; }
	FloatModel& spaceMixModel() { return m_spaceMix; }
	FloatModel& spaceDecayModel() { return m_spaceDecay; }
	BoolModel& phaseWideModel() { return m_phaseWide; }
	FloatModel& outputGainModel() { return m_outputGain; }

	Q_INVOKABLE void applyPreset(int presetIndex);
	static QStringList presetNames();
	static QStringList spaceModeNames();

private:
	Ps1SpuEffect* m_effect = nullptr;
	FloatModel m_clockHz;
	FloatModel m_adpcmGrit;
	IntModel m_spaceMode;
	FloatModel m_spaceMix;
	FloatModel m_spaceDecay;
	BoolModel m_phaseWide;
	FloatModel m_outputGain;

	friend class Ps1SpuEffect;
	friend class gui::Ps1SpuView;
};

} // namespace lmms

#endif // LMMS_PS1_SPU_CONTROLS_H
