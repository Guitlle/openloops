/*
 * MultiSamplerView.h - Modern Dark Qt 6 UI for MultiSampler (E-Drum Kit & Interactive 2D SFZ Zone Editor)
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
#include <cstdint>

#include <QPointer>
#include <QSpinBox>
#include <QTimer>
#include <QWidget>

#include "InstrumentView.h"
#include "MultiSampler.h"

class QComboBox;
class QContextMenuEvent;
class QDoubleSpinBox;
class QDragEnterEvent;
class QDropEvent;
class QKeyEvent;
class QLabel;
class QPushButton;
class QStackedWidget;

namespace lmms::gui
{

class Knob;
class LedCheckBox;

class NoteSpinBox : public QSpinBox
{
	Q_OBJECT
public:
	explicit NoteSpinBox(QWidget* parent = nullptr);

protected:
	QString textFromValue(int value) const override;
	int valueFromText(const QString& text) const override;
	QValidator::State validate(QString& text, int& pos) const override;
};

class DrumKitStageWidget : public QWidget
{
	Q_OBJECT
public:
	explicit DrumKitStageWidget(MultiSamplerInstrument* inst, QWidget* parent = nullptr);

	void setInstrument(MultiSamplerInstrument* inst);

signals:
	void fileLoadFailed(const QString& message);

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
	~ZoneMapWidget() override;

	void setInstrument(MultiSamplerInstrument* inst);
	int selectedRegionIndex() const { return m_selectedRegion; }
	void setSelectedRegionIndex(int idx);

signals:
	void selectedRegionChanged(int regionIndex);
	void addSamplesRequested(int dropKey, int dropVel);
	void replaceSampleRequested(int regionIndex);
	void duplicateRegionRequested(int regionIndex);
	void deleteRegionRequested(int regionIndex);
	void autoSpreadRequested();
	void fileLoadFailed(const QString& message);

protected:
	void paintEvent(QPaintEvent* event) override;
	void mousePressEvent(QMouseEvent* event) override;
	void mouseMoveEvent(QMouseEvent* event) override;
	void mouseReleaseEvent(QMouseEvent* event) override;
	void contextMenuEvent(QContextMenuEvent* event) override;
	void keyPressEvent(QKeyEvent* event) override;
	void dragEnterEvent(QDragEnterEvent* event) override;
	void dragLeaveEvent(QDragLeaveEvent* event) override;
	void dropEvent(QDropEvent* event) override;

private:
	enum class DragMode
	{
		None,
		PendingBody,
		MoveBody,
		ResizeLeft,
		ResizeRight,
		ResizeTop,
		ResizeBottom,
	};

	QRectF gridRect() const;
	QRectF regionRect(const MultiSamplerRegion& r, const QRectF& grid) const;
	int keyAtX(double x, const QRectF& grid) const;
	int velAtY(double y, const QRectF& grid) const;
	DragMode hitTestRegionHandle(const MultiSamplerRegion& r, const QPointF& pt, const QRectF& grid) const;
	void releaseActiveAudition();

	QPointer<MultiSamplerInstrument> m_inst;
	int m_selectedRegion = 0;
	bool m_dragHover = false;

	DragMode m_dragMode = DragMode::None;
	QPointF m_dragStartPos;
	int m_dragStartKey = 60;
	int m_dragStartVel = 100;
	MultiSamplerRegion m_dragOrigRegion{};

	uint32_t m_auditionTag = 0;
	int m_auditionKey = 60;
};

class ZoneWaveformWidget : public QWidget
{
	Q_OBJECT
public:
	explicit ZoneWaveformWidget(MultiSamplerInstrument* inst, QWidget* parent = nullptr);

	void setInstrument(MultiSamplerInstrument* inst);
	void setRegionIndex(int regionIndex);

protected:
	void paintEvent(QPaintEvent* event) override;
	void mousePressEvent(QMouseEvent* event) override;
	void mouseMoveEvent(QMouseEvent* event) override;
	void mouseReleaseEvent(QMouseEvent* event) override;

private:
	enum class LoopHandle
	{
		None,
		Start,
		End,
	};

	LoopHandle hitTestLoopHandle(const QPointF& pos) const;

	QPointer<MultiSamplerInstrument> m_inst;
	int m_regionIndex = 0;
	LoopHandle m_dragHandle = LoopHandle::None;
	LoopHandle m_hoverHandle = LoopHandle::None;
};

class MultiSamplerView : public InstrumentView
{
	Q_OBJECT
public:
	MultiSamplerView(MultiSamplerInstrument* inst, QWidget* parent);
	~MultiSamplerView() override = default;

	QSize sizeHint() const override { return QSize(800, 540); }
	QSize minimumSizeHint() const override { return sizeHint(); }

	void setActiveTab(int tabIndex);
	int activeTab() const;
	void showStatusToast(const QString& msg, bool isError = false);

protected:
	void modelChanged() override;

private slots:
	void rebuildLibraryCombo();
	void onPatchChanged();
	void onPatchEdited();
	void syncPieceInspector();
	void syncZoneInspector();
	void syncFromModels();
	void updateTelemetry();

private:
	void promptAddSamples(int dropKey = -1, int dropVel = -1);
	void promptReplaceSample(int regionIdx);
	void applyZoneInspectorEdits();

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
	QLabel* m_loopInfoLabel = nullptr;
	QPushButton* m_autoLoopBtn = nullptr;
	QPushButton* m_swapSampleBtn = nullptr;
	QPushButton* m_dupZoneBtn = nullptr;
	QPushButton* m_delZoneBtn = nullptr;
	QPushButton* m_spreadBtn = nullptr;
	QPushButton* m_exportBtn = nullptr;

	// Per-Zone Inspector Controls
	NoteSpinBox* m_zoneLoKeySpin = nullptr;
	NoteSpinBox* m_zoneHiKeySpin = nullptr;
	NoteSpinBox* m_zoneRootSpin = nullptr;
	QSpinBox* m_zoneLoVelSpin = nullptr;
	QSpinBox* m_zoneHiVelSpin = nullptr;
	QComboBox* m_zoneLoopCombo = nullptr;
	QDoubleSpinBox* m_zoneVolSpin = nullptr;
	QSpinBox* m_zonePanSpin = nullptr;
	QSpinBox* m_zoneTuneSpin = nullptr;

	// Global Synth Shaper
	Knob* m_attackKnob = nullptr;
	Knob* m_releaseKnob = nullptr;
	Knob* m_cutoffKnob = nullptr;
	Knob* m_resoKnob = nullptr;
	Knob* m_widthKnob = nullptr;
	QSpinBox* m_bendSpin = nullptr;
	QLabel* m_sustainLed = nullptr;

	bool m_updatingUi = false;
	int m_chokeLedHoldTicks = 0;
	int m_toastHoldTicks = 0;
	bool m_toastIsError = false;
	int m_lastZones = -1;
	int m_lastVoices = -1;
	int m_lastCc4 = -1;
	bool m_lastChokeLit = false;
	bool m_lastSustainLit = false;
	bool m_lastHadActivity = false;
};

} // namespace lmms::gui

#endif // OPENLOOPS_MULTISAMPLER_VIEW_H
