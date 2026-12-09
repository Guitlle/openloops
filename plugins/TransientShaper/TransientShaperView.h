/*
 * TransientShaperView.h - Custom Qt UI for OpenLoops Transient Shaper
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

#ifndef OPENLOOPS_TRANSIENT_SHAPER_VIEW_H
#define OPENLOOPS_TRANSIENT_SHAPER_VIEW_H

#include <QTimer>

#include "EffectControlDialog.h"

namespace lmms
{
class TransientShaperControls;

namespace gui
{

class TransientTraceWidget;

class TransientShaperView : public EffectControlDialog
{
	Q_OBJECT
public:
	explicit TransientShaperView(TransientShaperControls* controls);
	~TransientShaperView() override = default;

private slots:
	void onMeterTick();

private:
	TransientShaperControls* m_controls;
	TransientTraceWidget* m_traceWidget = nullptr;
	QTimer m_meterTimer;
};

} // namespace gui
} // namespace lmms

#endif // OPENLOOPS_TRANSIENT_SHAPER_VIEW_H
