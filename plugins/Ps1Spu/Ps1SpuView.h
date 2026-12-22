/*
 * Ps1SpuView.h - Compact retro-modern UI for PS1 SPU FX plugin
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

#ifndef LMMS_GUI_PS1_SPU_VIEW_H
#define LMMS_GUI_PS1_SPU_VIEW_H

#include "EffectControlDialog.h"

class QComboBox;

namespace lmms
{

class Ps1SpuControls;

namespace gui
{

class Knob;
class LedCheckBox;

class Ps1SpuView : public EffectControlDialog
{
	Q_OBJECT
public:
	explicit Ps1SpuView(Ps1SpuControls* controls);
	~Ps1SpuView() override = default;

private:
	Ps1SpuControls* m_controls = nullptr;
	QComboBox* m_presetCombo = nullptr;
	QComboBox* m_spaceModeCombo = nullptr;
	Knob* m_clockKnob = nullptr;
	Knob* m_gritKnob = nullptr;
	Knob* m_mixKnob = nullptr;
	Knob* m_decayKnob = nullptr;
	Knob* m_outKnob = nullptr;
	LedCheckBox* m_wideCheck = nullptr;
	bool m_updatingUi = false;
};

} // namespace gui
} // namespace lmms

#endif // LMMS_GUI_PS1_SPU_VIEW_H
