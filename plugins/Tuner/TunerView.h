/*
 * TunerView.h - Custom Qt UI for OpenLoops Real-Time Chromatic Tuner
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

#ifndef OPENLOOPS_TUNER_VIEW_H
#define OPENLOOPS_TUNER_VIEW_H

#include <QTimer>

#include "EffectControlDialog.h"

namespace lmms
{
class TunerControls;

namespace gui
{

class TunerDialWidget;

class TunerView : public EffectControlDialog
{
	Q_OBJECT
public:
	explicit TunerView(TunerControls* controls);
	~TunerView() override = default;

private slots:
	void onMeterTick();

private:
	TunerControls* m_controls;
	TunerDialWidget* m_dialWidget = nullptr;
	QTimer m_meterTimer;
};

} // namespace gui
} // namespace lmms

#endif // OPENLOOPS_TUNER_VIEW_H
