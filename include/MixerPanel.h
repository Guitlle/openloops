/*
 * MixerPanel.h - Collapsible bottom Mixer drawer with live Mini Meter & Mute Strip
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

#ifndef OPENLOOPS_GUI_MIXER_PANEL_H
#define OPENLOOPS_GUI_MIXER_PANEL_H

#include <QFrame>
#include <QPointer>

#include "lmms_export.h"

class QLabel;
class QPushButton;
class QTimer;
class QVBoxLayout;

namespace lmms::gui
{

class MixerView;
class MixerMiniStripWidget;
class MixerResizeHandle;

/**
 * Global collapsible bottom Mixer pane docked at the bottom of MainWindow.
 *
 * - Collapsed (~32 px): always-visible Mini Meter & Mute Strip showing pinned
 *   IN (Live Audio Input) and Master, followed by a scrollable strip of all
 *   mixer channels with live color-coded stereo L/R peak meters, 1-click Mute,
 *   Shift+Click / Right-click Solo, double-click to expand & focus channel,
 *   plus '+' (add channel), 'I/O' (Routing Matrix), and 'Mixer' (F9) expand.
 * - Expanded: reveals a 4 px top resize grip and the full MixerView drawer,
 *   with an optional Undock button for dual-monitor floating windows.
 */
class LMMS_EXPORT MixerPanel : public QFrame
{
	Q_OBJECT
public:
	explicit MixerPanel(QWidget* parent = nullptr);
	~MixerPanel() override;

	void attachMixerView(MixerView* mixerView);
	MixerView* mixerView() const noexcept;

	bool isExpanded() const noexcept { return m_expanded; }
	void setExpanded(bool expanded);
	void toggleExpanded();

	bool isUndocked() const noexcept { return m_undocked; }
	void setUndocked(bool undocked);

	int expandedHeight() const noexcept { return m_expandedHeight; }
	void setExpandedHeight(int px);

	QWidget* miniStrip() const noexcept;

	void setFlowRibbonState(bool expanded, bool pinned);
	void setMidiHudState(bool expanded);

signals:
	void expandedChanged(bool expanded);
	void flowToggleRequested();
	void midiHudToggleRequested();

private slots:
	void onAddChannelClicked();
	void onRoutingClicked();
	void onChannelDoubleClicked(int channelIndex); // -1 = IN, 0..N-1 = mixer channel

private:
	void syncHeaderUi();

	bool m_expanded = false;
	bool m_undocked = false;
	bool m_flowExpanded = false;
	bool m_flowPinned = false;
	bool m_midiHudExpanded = false;
	int m_expandedHeight = 272;

	QPointer<MixerView> m_mixerView;
	QPointer<QWidget> m_floatingHost;

	MixerResizeHandle* m_resizeHandle = nullptr;
	QWidget* m_barWrap = nullptr;
	QLabel* m_expandedTitle = nullptr;
	MixerMiniStripWidget* m_miniStrip = nullptr;
	QPushButton* m_addChannelBtn = nullptr;
	QPushButton* m_routingBtn = nullptr;
	QPushButton* m_undockBtn = nullptr;
	QPushButton* m_midiHudBtn = nullptr;
	QPushButton* m_flowBtn = nullptr;
	QPushButton* m_toggleBtn = nullptr;

	QWidget* m_bodyContainer = nullptr;
	QVBoxLayout* m_bodyLayout = nullptr;
};

} // namespace lmms::gui

#endif // OPENLOOPS_GUI_MIXER_PANEL_H
