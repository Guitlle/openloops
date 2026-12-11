/*
 * LoopDeckView.h - Opt-in live looper workspace panel with Phase Rings,
 *                  peelable overdub layers, retrospective commit, and Song bridge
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

#ifndef OPENLOOPS_GUI_LOOP_DECK_VIEW_H
#define OPENLOOPS_GUI_LOOP_DECK_VIEW_H

#include <QHash>
#include <QPointer>
#include <QWidget>
#include <cstdint>

#include "LoopDeck.h"
#include "lmms_export.h"

class QCheckBox;
class QComboBox;
class QFrame;
class QHBoxLayout;
class QLabel;
class QPushButton;
class QScrollArea;
class QSpinBox;

namespace lmms::gui
{

class PhaseRingWidget;

class LMMS_EXPORT LoopDeckView : public QWidget
{
	Q_OBJECT
public:
	explicit LoopDeckView(LoopDeckEngine* engine = nullptr, QWidget* parent = nullptr);
	~LoopDeckView() override = default;

	void setEngine(LoopDeckEngine* engine);
	LoopDeckEngine* engine() const { return m_engine.data(); }

	int loopCardCount() const;
	uint32_t selectedLoopId() const { return m_selectedLoopId; }
	void selectLoop(uint32_t loopId);

protected:
	void showEvent(QShowEvent* event) override;
	void hideEvent(QHideEvent* event) override;

private slots:
	void rebuildDeck();
	void refreshInspector();
	void pollTelemetry();

private:
	QWidget* createLoopCard(uint32_t loopId);
	QWidget* createLayerPill(uint32_t loopId, const AudioLoopLayer& layer);
	QWidget* createMidiLayerPill(uint32_t loopId, const MidiLoopLayer& layer);
	void showCardContextMenu(uint32_t loopId, const QPoint& globalPos);

	QPointer<LoopDeckEngine> m_engine;
	uint32_t m_selectedLoopId = 0;

	// Top bar controls
	QLabel* m_bpmBadge = nullptr;
	QComboBox* m_clockCombo = nullptr;
	QComboBox* m_quantCombo = nullptr;
	QLabel* m_retroBadge = nullptr;
	QPushButton* m_printBtn = nullptr;
	QPushButton* m_addLoopBtn = nullptr;
	QLabel* m_statusLabel = nullptr;

	// Horizontal card deck
	QScrollArea* m_cardsScroll = nullptr;
	QWidget* m_cardsContainer = nullptr;
	QHBoxLayout* m_cardsLayout = nullptr;
	QHash<uint32_t, QPointer<PhaseRingWidget>> m_ringWidgets;

	// Selected-loop bottom inspector strip
	QFrame* m_inspectorFrame = nullptr;
	QLabel* m_inspTitle = nullptr;
	QPushButton* m_inspHalfBtn = nullptr;
	QPushButton* m_inspDoubleBtn = nullptr;
	QPushButton* m_inspRevBtn = nullptr;
	QPushButton* m_inspUndoBtn = nullptr;
	QCheckBox* m_inspGateCheck = nullptr;
	QSpinBox* m_inspGateSteps = nullptr;
	QSpinBox* m_inspGatePulses = nullptr;
	QPushButton* m_inspExportBtn = nullptr;
	QPushButton* m_inspExportLanesBtn = nullptr;

	QTimer* m_pollTimer = nullptr;
	bool m_updatingUi = false;
};

} // namespace lmms::gui

#endif // OPENLOOPS_GUI_LOOP_DECK_VIEW_H
