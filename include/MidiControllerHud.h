/*
 * MidiControllerHud.h - Collapsible right-side Tabbed MIDI Controller HUD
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

#ifndef LMMS_GUI_MIDI_CONTROLLER_HUD_H
#define LMMS_GUI_MIDI_CONTROLLER_HUD_H

#include "lmms_export.h"

#include <QFrame>
#include <QPointer>
#include <QStringList>

class QComboBox;
class QLabel;
class QPushButton;
class QTabBar;
class QTimer;
class QWidget;

namespace lmms
{
class InstrumentTrack;
}

namespace lmms::gui
{

class MidiControlGridWidget;
class MidiPadActivityWidget;

/**
 * Collapsible right-side docked MIDI Controller HUD (~276 px wide when expanded,
 * 0 px / hidden when collapsed).
 *
 * - Tabbed per connected external MIDI device (e.g. Oxygen 49, MPD218 Pads),
 *   falling back to a single "Focused Track" tab when no hardware controller
 *   is attached.
 * - Shows live incoming MIDI activity, per-device Routing Mode (Auto/Focus/Drums),
 *   per-track explicit MIDI Channel Pin (Ch: All / Ch 1..16), unified Song ->
 *   Pattern Track </> stepper, universal .xpf Preset switcher (auto-hidden when
 *   an instrument has no .xpf presets), touch/mouse-draggable 2x4 Live Controls
 *   grid with amber Pickup Mode catch markers, contextual Pickup/Pad readout,
 *   and quick MIDI Panic / MIDI Settings footer.
 * - Visibility-aware 15 Hz refresh timer (0% idle CPU when collapsed).
 */
class LMMS_EXPORT MidiControllerHud : public QFrame
{
	Q_OBJECT
public:
	explicit MidiControllerHud(QWidget* parent = nullptr);
	~MidiControllerHud() override = default;

	bool isExpanded() const noexcept { return m_expanded; }
	void setExpanded(bool expanded);
	void toggleExpanded();

	int deviceTabCount() const;
	void selectDeviceTab(int index);
	QString selectedDeviceKey() const;

public slots:
	void refreshNow();

signals:
	void expandedChanged(bool expanded);
	void midiSettingsRequested();

protected:
	void showEvent(QShowEvent* event) override;
	void hideEvent(QHideEvent* event) override;

private:
	struct DeviceTabEntry
	{
		QString key;
		QString label;
		bool isHardware = false;
		bool isLikelyPad = false;
	};

	void rebuildDeviceTabs();
	void rebuildPresetCombo(InstrumentTrack* track);
	bool isCurrentTabPinnedToDrumRack() const;
	InstrumentTrack* resolveDisplayTrack() const;
	void syncControlsForCurrentTab();

	bool m_expanded = false;
	QTimer* m_refreshTimer = nullptr;

	// Header
	QPushButton* m_pickupBtn = nullptr;
	QPushButton* m_clockOutBtn = nullptr;
	QPushButton* m_collapseBtn = nullptr;

	// Device tabs
	QTabBar* m_deviceTabs = nullptr;
	QVector<DeviceTabEntry> m_tabEntries;

	// Telemetry + Routing + Channel Pin row
	QLabel* m_activityBadge = nullptr;
	QComboBox* m_routingCombo = nullptr;
	QComboBox* m_channelPinCombo = nullptr;

	// Track card
	QFrame* m_trackCard = nullptr;
	QWidget* m_focusStripe = nullptr;
	QPushButton* m_trackPrevBtn = nullptr;
	QLabel* m_containerBadge = nullptr;
	QLabel* m_trackLabel = nullptr;
	QPushButton* m_trackNextBtn = nullptr;

	// Preset section (auto-hidden when empty)
	QWidget* m_presetSection = nullptr;
	QLabel* m_presetHeaderLabel = nullptr;
	QPushButton* m_presetPrevBtn = nullptr;
	QComboBox* m_presetCombo = nullptr;
	QPushButton* m_presetNextBtn = nullptr;

	// 2x4 touch-draggable control grid
	MidiControlGridWidget* m_controlGrid = nullptr;

	// Contextual bottom readout (Pickup hint OR compact DrumRack pad activity)
	QFrame* m_pickupHintBox = nullptr;
	QLabel* m_pickupHintTitle = nullptr;
	MidiPadActivityWidget* m_padActivity = nullptr;

	// Footer
	QPushButton* m_panicBtn = nullptr;
	QPushButton* m_settingsBtn = nullptr;

	QPointer<InstrumentTrack> m_lastTrack;
	QString m_lastPluginId;
	uint64_t m_lastActivitySeq = 0;
};

} // namespace lmms::gui

#endif // LMMS_GUI_MIDI_CONTROLLER_HUD_H
