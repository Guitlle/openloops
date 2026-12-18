/*
 * MultiSamplerView.h - Modern Dark Qt 6 UI for MultiSampler (E-Drum Kit & 2D SFZ Zone Map)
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

#ifndef OPENLOOPS_MULTISAMPLER_VIEW_H
#define OPENLOOPS_MULTISAMPLER_VIEW_H

#include <array>

#include <QPointer>
#include <QTimer>
#include <QWidget>

#include "InstrumentView.h"
#include "MultiSampler.h"

class QComboBox;
class QDragEnterEvent;
class QDropEvent;
class QLabel;
class QPushButton;
class QSpinBox;
class QStackedWidget;

namespace lmms::gui
{

class Knob;
class LedCheckBox;

class DrumKitStageWidget : public QWidget
{
	Q_OBJECT
public:
	explicit DrumKitStageWidget(MultiSamplerInstrument* inst, QWidget* parent = nullptr);

protected:
	void paintEvent(QPaintEvent* event) override;
	void mousePressEvent(QMouseEvent* event) override;
	void mouseMoveEvent(QMouseEvent* event) override;
	void dragEnterEvent(QDragEnterEvent* event) override;
	void dragLeaveEvent(QDragLeaveEvent* event) override;
	void dropEvent(QDropEvent* event) override;

private:
	int hitTestPiece(const QPointF& pos) const;

	QPointer<MultiSamplerInstrument> m_inst;
	int m_hoverPiece = -1;
	bool m_dragHover = false;
};

class ZoneMapWidget : public QWidget
{
	Q_OBJECT
public:
	explicit ZoneMapWidget(MultiSamplerInstrument* inst, QWidget* parent = nullptr);

	int selectedRegionIndex() const { return m_selectedRegion; }
	void setSelectedRegionIndex(int idx);

signals:
	void selectedRegionChanged(int regionIndex);

protected:
	void paintEvent(QPaintEvent* event) override;
	void mousePressEvent(QMouseEvent* event) override;
	void dragEnterEvent(QDragEnterEvent* event) override;
	void dragLeaveEvent(QDragLeaveEvent* event) override;
	void dropEvent(QDropEvent* event) override;

private:
	QRectF gridRect() const;
	QRectF regionRect(const MultiSamplerRegion& r, const QRectF& grid) const;

	QPointer<MultiSamplerInstrument> m_inst;
	int m_selectedRegion = 0;
	bool m_dragHover = false;
};

class ZoneWaveformWidget : public QWidget
{
	Q_OBJECT
public:
	explicit ZoneWaveformWidget(MultiSamplerInstrument* inst, QWidget* parent = nullptr);

	void setRegionIndex(int regionIndex);

protected:
	void paintEvent(QPaintEvent* event) override;

private:
	QPointer<MultiSamplerInstrument> m_inst;
	int m_regionIndex = 0;
};

class MultiSamplerView : public InstrumentView
{
	Q_OBJECT
public:
	MultiSamplerView(MultiSamplerInstrument* inst, QWidget* parent);
	~MultiSamplerView() override = default;

	QSize sizeHint() const override { return QSize(780, 472); }
	QSize minimumSizeHint() const override { return sizeHint(); }

	void setActiveTab(int tabIndex);
	int activeTab() const;

protected:
	void modelChanged() override;

private slots:
	void rebuildLibraryCombo();
	void onPatchChanged();
	void syncPieceInspector();
	void syncFromModels();
	void updateTelemetry();

private:
	QPointer<MultiSamplerInstrument> m_inst;

	// Header controls
	QComboBox* m_libraryCombo = nullptr;
	QComboBox* m_midiMapCombo = nullptr;
	QPushButton* m_drumTabBtn = nullptr;
	QPushButton* m_zoneTabBtn = nullptr;
	QLabel* m_statusBadge = nullptr;

	QStackedWidget* m_pages = nullptr;

	// Drum Kit Page
	DrumKitStageWidget* m_drumStage = nullptr;
	QLabel* m_pieceNameLabel = nullptr;
	QLabel* m_pieceMapLabel = nullptr;
	QPushButton* m_midiLearnBtn = nullptr;
	QPushButton* m_auditionPieceBtn = nullptr;
	QPushButton* m_pieceMuteBtn = nullptr;
	Knob* m_pieceLevelKnob = nullptr;
	Knob* m_piecePanKnob = nullptr;
	Knob* m_pieceTuneKnob = nullptr;
	std::array<QPushButton*, 4> m_velCurveBtns{};
	Knob* m_humanizeKnob = nullptr;
	Knob* m_punchKnob = nullptr;
	Knob* m_roomKnob = nullptr;
	Knob* m_outputGainKnob = nullptr;
	QLabel* m_cc4Readout = nullptr;
	QLabel* m_chokeLed = nullptr;

	// Zone Map Page
	ZoneMapWidget* m_zoneMap = nullptr;
	ZoneWaveformWidget* m_waveform = nullptr;
	QLabel* m_zoneMetaLabel = nullptr;
	Knob* m_attackKnob = nullptr;
	Knob* m_releaseKnob = nullptr;
	Knob* m_cutoffKnob = nullptr;
	Knob* m_resoKnob = nullptr;
	Knob* m_widthKnob = nullptr;
	QSpinBox* m_bendSpin = nullptr;
	QLabel* m_sustainLed = nullptr;

	QTimer m_timer;
	bool m_updatingUi = false;
	int m_chokeLedHoldTicks = 0;
	int m_lastZones = -1;
	int m_lastVoices = -1;
	int m_lastCc4 = -1;
	bool m_lastChokeLit = false;
	bool m_lastSustainLit = false;
	bool m_lastHadActivity = false;
};

} // namespace lmms::gui

#endif // OPENLOOPS_MULTISAMPLER_VIEW_H
