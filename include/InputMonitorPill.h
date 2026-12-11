/*
 * InputMonitorPill.h - Compact live Audio Input meter & monitor shortcut pill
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

#ifndef OPENLOOPS_INPUT_MONITOR_PILL_H
#define OPENLOOPS_INPUT_MONITOR_PILL_H

#include <QFrame>

#include "lmms_export.h"

class QPushButton;
class QTimer;

namespace lmms::gui
{

/*! Compact live Audio Input status + monitor shortcut pill for Song Editor
 *  and Loop Deck toolbars. Shows real-time stereo input activity, toggles
 *  direct monitoring with one click, and jumps straight to the Mixer IN strip.
 */
class LMMS_EXPORT InputMonitorPill : public QFrame
{
	Q_OBJECT
public:
	explicit InputMonitorPill(QWidget* parent = nullptr);
	~InputMonitorPill() override = default;

public slots:
	void syncState();
	void openInputStripInMixer();

private:
	class MiniMeterWidget;

	MiniMeterWidget* m_meter = nullptr;
	QPushButton* m_openBtn = nullptr;
	QPushButton* m_monBtn = nullptr;
	QTimer* m_pollTimer = nullptr;
	bool m_syncing = false;
};

} // namespace lmms::gui

#endif // OPENLOOPS_INPUT_MONITOR_PILL_H
