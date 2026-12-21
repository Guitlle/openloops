/*
 * ModulatorRackView.h - Bitwig-style collapsible inline Modulator Rack UI
 *
 * Displays stackable LFO, Macro, Envelope Follower, Step Sequencer, and Random
 * modulator cards with live mini-scopes, glowing "⊕" Mod Mapping buttons, and
 * bipolar per-target depth sliders right inside InstrumentTrackWindow.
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

#ifndef OPENLOOPS_GUI_MODULATOR_RACK_VIEW_H
#define OPENLOOPS_GUI_MODULATOR_RACK_VIEW_H

#include <cstdint>

#include <QPointer>
#include <QWidget>

#include "ModulatorRack.h"
#include "lmms_export.h"

class QFrame;
class QHBoxLayout;
class QLabel;
class QPushButton;
class QScrollArea;
class QShortcut;
class QVBoxLayout;

namespace lmms
{

class InstrumentTrack;

namespace gui
{

class LMMS_EXPORT ModulatorRackView : public QWidget
{
	Q_OBJECT
public:
	explicit ModulatorRackView(InstrumentTrack* track, QWidget* parent = nullptr);
	~ModulatorRackView() override;

	void setTrack(InstrumentTrack* track);
	InstrumentTrack* track() const { return m_track.data(); }

	int modulatorCardCount() const;

public slots:
	void rebuildUi();

private:
	QWidget* createModulatorCard(size_t index, const ModulatorConfig& cfg);
	void rebuildRoutesStrip();
	void updateMappingBanner();

	QPointer<InstrumentTrack> m_track;
	QPointer<ModulatorRack> m_rack;
	uint32_t m_selectedModId = 0;
	bool m_updatingFromUi = false;

	QPushButton* m_addBtn = nullptr;
	QPushButton* m_clearBtn = nullptr;
	QFrame* m_mappingBanner = nullptr;
	QLabel* m_mappingLabel = nullptr;
	QShortcut* m_escShortcut = nullptr;

	QScrollArea* m_cardsScroll = nullptr;
	QWidget* m_cardsContainer = nullptr;
	QHBoxLayout* m_cardsLayout = nullptr;

	QFrame* m_routesFrame = nullptr;
	QVBoxLayout* m_routesLayout = nullptr;
};

} // namespace gui

} // namespace lmms

#endif // OPENLOOPS_GUI_MODULATOR_RACK_VIEW_H
