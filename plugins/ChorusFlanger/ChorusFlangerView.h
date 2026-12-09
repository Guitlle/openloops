/*
 * ChorusFlangerView.h - Custom UI for Chorus / Flanger / Phaser plugin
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

#ifndef OPENLOOPS_CHORUS_FLANGER_VIEW_H
#define OPENLOOPS_CHORUS_FLANGER_VIEW_H

#include <QTimer>

#include "EffectControlDialog.h"

class QComboBox;

namespace lmms
{

class ChorusFlangerControls;

namespace gui
{

class ModulationPhaseWidget;

class ChorusFlangerView : public EffectControlDialog
{
	Q_OBJECT
public:
	explicit ChorusFlangerView(ChorusFlangerControls* controls);
	~ChorusFlangerView() override = default;

private slots:
	void updateDisplay();

private:
	ChorusFlangerControls* m_controls = nullptr;
	QComboBox* m_modeCombo = nullptr;
	ModulationPhaseWidget* m_phaseWidget = nullptr;
	QTimer m_timer;
};

} // namespace gui
} // namespace lmms

#endif // OPENLOOPS_CHORUS_FLANGER_VIEW_H
