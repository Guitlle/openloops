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

#include <QElapsedTimer>
#include <QHash>
#include <QPointer>
#include <QWidget>
#include <cstdint>
#include <vector>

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

class FlowRibbonWidget;
class InputMonitorPill;
class PhaseRingWidget;
class PolarLayerGridWidget;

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

	bool isStageMode() const { return m_stageMode; }
	void setStageMode(bool on);
	bool isTunerEnabled() const { return m_tunerEnabled; }
	void setTunerEnabled(bool on);
	FlowRibbonWidget* flowRibbon() const { return m_flowRibbon; }
	InputMonitorPill* inputMonitorPill() const { return m_inputPill; }
	QComboBox* flowTargetCombo() const { return m_flowTargetCombo; }
	PolarLayerGridWidget* polarGrid() const { return m_polarGrid; }
	QComboBox* routingComboForLoop(uint32_t loopId) const;

protected:
	void showEvent(QShowEvent* event) override;
	void hideEvent(QHideEvent* event) override;

private slots:
	void rebuildDeck();
	void rebuildStatesStrip();
	void refreshInspector();
	void refreshRoutingCombos();
	void refreshFlowTargets();
	void pollTelemetry();
	void onTapTempoClicked();
	void onFlowFreezeToggled(bool frozen);
	void onFlowPreviewToggled(bool on);
	void onExtractFlow();
	void onInputDeviceChanged(int index);

private:
	QWidget* createLoopCard(uint32_t loopId);
	QWidget* createLayerPill(uint32_t loopId, const AudioLoopLayer& layer);
	QWidget* createMidiLayerPill(uint32_t loopId, const MidiLoopLayer& layer);
	QWidget* createPatternLayerPill(uint32_t loopId, const PatternLoopLayer& layer);
	void populateMoveToLoopMenu(QMenu* parentMenu, uint32_t srcLoopId, uint32_t layerId, LoopKind kind);
	void showCardContextMenu(uint32_t loopId, const QPoint& globalPos);
	void showStateContextMenu(uint32_t stateId, const QPoint& globalPos);
	void updateMidiLearnBanner(bool active, const QString& label);
	void updateMomentaryButtonStyles();
	void updateCaptureModeButtons();
	void updateMetronomeUi();
	void updateFlowButtons();
	void refreshInputDevices();
	QString computeMixerSignature() const;

	QPointer<LoopDeckEngine> m_engine;
	uint32_t m_selectedLoopId = 0;
	bool m_stageMode = false;
	bool m_tunerEnabled = false;
	int m_tunerPollTick = 0;
	QElapsedTimer m_tapTimer;
	std::vector<qint64> m_tapTimestamps;

	// Studio top bar controls
	QFrame* m_topBarFrame = nullptr;
	QPushButton* m_playPauseBtn = nullptr;
	QPushButton* m_playAllBtn = nullptr;
	QPushButton* m_stopAllBtn = nullptr;
	QSpinBox* m_bpmSpin = nullptr;
	QPushButton* m_tapTempoBtn = nullptr;
	QPushButton* m_metronomeBtn = nullptr;
	QLabel* m_beatPulseLabel = nullptr;
	QComboBox* m_clockCombo = nullptr;
	QComboBox* m_quantCombo = nullptr;
	std::array<QPushButton*, 3> m_captureModeBtns{nullptr, nullptr, nullptr};
	QLabel* m_retroBadge = nullptr;
	QPushButton* m_printBtn = nullptr;
	QPushButton* m_midiLearnBtn = nullptr;
	QPushButton* m_stageBtn = nullptr;
	QPushButton* m_addLoopBtn = nullptr;
	QLabel* m_statusLabel = nullptr;

	// Live Flow Ribbon strip (audio + MIDI idea stream with bar/step selection, tags, preview & extraction)
	QFrame* m_flowBarFrame = nullptr;
	QLabel* m_flowStatusBadge = nullptr;
	InputMonitorPill* m_inputPill = nullptr;
	QComboBox* m_inputDeviceCombo = nullptr;
	QComboBox* m_flowSnapCombo = nullptr;
	QComboBox* m_flowKindCombo = nullptr;
	QPushButton* m_flowFreezeBtn = nullptr;
	QPushButton* m_flowPreviewBtn = nullptr;
	QPushButton* m_flowAlignBtn = nullptr;
	QComboBox* m_flowTargetCombo = nullptr;
	QPushButton* m_flowExtractBtn = nullptr;
	QPushButton* m_flowClearSelBtn = nullptr;
	FlowRibbonWidget* m_flowRibbon = nullptr;

	// Stage Mode giant header (visible only in Stage Mode)
	QFrame* m_stageHeader = nullptr;
	QLabel* m_stageBarBeatLbl = nullptr;
	QLabel* m_stageBpmLbl = nullptr;
	QLabel* m_stageStateLbl = nullptr;
	QPushButton* m_stageClickBtn = nullptr;
	QPushButton* m_stageTunerBtn = nullptr;
	QLabel* m_stageTunerLbl = nullptr;
	QPushButton* m_stageExitBtn = nullptr;

	// MIDI Learn active banner
	QFrame* m_midiLearnBanner = nullptr;
	QLabel* m_midiLearnLabel = nullptr;

	// Phase 2: Latched States & Momentary Modifiers strip
	QFrame* m_statesBar = nullptr;
	QHBoxLayout* m_statesRow = nullptr;
	QPushButton* m_fillBtn = nullptr;
	QPushButton* m_washBtn = nullptr;
	QPushButton* m_tapeStopBtn = nullptr;

	// Horizontal card deck
	QScrollArea* m_cardsScroll = nullptr;
	QWidget* m_cardsContainer = nullptr;
	QHBoxLayout* m_cardsLayout = nullptr;
	QHash<uint32_t, QPointer<PhaseRingWidget>> m_ringWidgets;
	QHash<uint32_t, QPointer<QComboBox>> m_routingCombos;
	std::vector<LoopDeckState> m_cachedStates;
	QString m_lastMixerSignature;

	// Collapsible Concentric Polar Layer Grid drawer (interactive per-layer phase sync)
	QFrame* m_polarDrawer = nullptr;
	PolarLayerGridWidget* m_polarGrid = nullptr;
	QComboBox* m_polarGranCombo = nullptr;

	// Selected-loop bottom inspector strip
	QFrame* m_inspectorFrame = nullptr;
	QLabel* m_inspTitle = nullptr;
	QPushButton* m_inspAutoLenBtn = nullptr;
	QSpinBox* m_inspBarsSpin = nullptr;
	QPushButton* m_inspHalfBtn = nullptr;
	QPushButton* m_inspDoubleBtn = nullptr;
	QPushButton* m_inspRevBtn = nullptr;
	QPushButton* m_inspUndoBtn = nullptr;
	QPushButton* m_inspPhaseReadoutBtn = nullptr;
	QPushButton* m_inspPolarBtn = nullptr;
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
