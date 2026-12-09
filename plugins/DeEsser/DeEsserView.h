/*
 * DeEsserView.h - Custom Qt UI for OpenLoops Vocal De-Esser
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

#ifndef OPENLOOPS_DEESSER_VIEW_H
#define OPENLOOPS_DEESSER_VIEW_H

#include <QTimer>

#include "EffectControlDialog.h"

class QLabel;

namespace lmms
{

class DeEsserControls;

namespace gui
{

class DeEsserTraceWidget;

class DeEsserView : public EffectControlDialog
{
	Q_OBJECT
public:
	explicit DeEsserView(DeEsserControls* controls);
	~DeEsserView() override = default;

private slots:
	void updateMeters();

private:
	DeEsserControls* m_controls = nullptr;
	DeEsserTraceWidget* m_trace = nullptr;
	QLabel* m_grLabel = nullptr;
	QTimer m_timer;
};

} // namespace gui
} // namespace lmms

#endif // OPENLOOPS_DEESSER_VIEW_H
