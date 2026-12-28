/*
 * FlowRibbonPanel.h - Global collapsible bottom Audio + MIDI Flow Ribbon pane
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

#ifndef OPENLOOPS_GUI_FLOW_RIBBON_PANEL_H
#define OPENLOOPS_GUI_FLOW_RIBBON_PANEL_H

#include <QFrame>

#include "lmms_export.h"

class QComboBox;
class QLabel;
class QPushButton;
class QTimer;

namespace lmms
{
class LoopDeckEngine;
}

namespace lmms::gui
{

class FlowRibbonWidget;

/**
 * Global collapsible bottom pane hosting the 20+ minute Audio + MIDI Flow Ribbon.
 *
 * - Expanding enables lock-free Audio (23.3 min @ 48 kHz) and MIDI (65k events)
 *   retrospective capture and starts a lightweight 20 Hz UI refresh timer.
 * - Collapsing immediately stops retrospective capture (unless Pin Listen is
 *   enabled) and stops the UI timer (0% idle CPU), while preserving already
 *   captured data until cleared or project close.
 * - Provides 1-click extraction to Song Editor, Pattern Editor, or Loop Deck,
 *   plus zoom, pan, activity-jump, and Activity Minimap scrubbing.
 */
class LMMS_EXPORT FlowRibbonPanel : public QFrame
{
	Q_OBJECT
public:
	explicit FlowRibbonPanel(QWidget* parent = nullptr);
	~FlowRibbonPanel() override;

	bool isExpanded() const noexcept { return m_expanded; }
	void setExpanded(bool expanded);
	void toggleExpanded();

	bool isPinnedListening() const noexcept { return m_pinListen; }
	void setPinnedListening(bool pinned);

	FlowRibbonWidget* ribbon() const noexcept { return m_ribbon; }

signals:
	void expandedChanged(bool expanded);
	void pinnedListeningChanged(bool pinned);

private slots:
	void refreshLiveRibbon();
	void onFreezeToggled(bool frozen);
	void onPreviewToggled(bool on);
	void onExtractToSong();
	void onExtractToPattern();
	void onExtractToLoop();

private:
	void syncCaptureState();
	void updateActionButtons();
	double maxRetrospectiveBars(LoopDeckEngine* engine) const;

	bool m_expanded = false;
	bool m_pinListen = false;

	QLabel* m_statusLabel = nullptr;
	QPushButton* m_prevIdeaBtn = nullptr;
	QPushButton* m_panLeftBtn = nullptr;
	QPushButton* m_panRightBtn = nullptr;
	QPushButton* m_nextIdeaBtn = nullptr;
	QPushButton* m_zoomOutBtn = nullptr;
	QPushButton* m_zoomInBtn = nullptr;
	QPushButton* m_fitBtn = nullptr;
	QPushButton* m_freezeBtn = nullptr;
	QComboBox* m_snapCombo = nullptr;
	QPushButton* m_previewBtn = nullptr;
	QComboBox* m_sourceCombo = nullptr;
	QPushButton* m_toSongBtn = nullptr;
	QPushButton* m_toPatternBtn = nullptr;
	QPushButton* m_toLoopBtn = nullptr;
	QPushButton* m_pinBtn = nullptr;
	QPushButton* m_closeBtn = nullptr;

	FlowRibbonWidget* m_ribbon = nullptr;
	QTimer* m_refreshTimer = nullptr;
};

} // namespace lmms::gui

#endif // OPENLOOPS_GUI_FLOW_RIBBON_PANEL_H
