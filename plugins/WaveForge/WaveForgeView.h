/*
 * WaveForgeView.h - Modern Dark Qt 6 Studio UI for WaveForge v2 Wavetable Synth
 *                   2.5D Drag-and-Drop Waterfalls, 2D X/Y Vector Morph Pad,
 *                   3 Curved Envelopes, 2 Per-Voice LFOs, 8-Slot Mod Matrix,
 *                   Comb/Formant/ZDF Filter, Wave Sequencer, & 32-Partial Harmonic Editor.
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

#ifndef OPENLOOPS_WAVEFORGE_VIEW_H
#define OPENLOOPS_WAVEFORGE_VIEW_H

#include <array>

#include <QColor>
#include <QPointer>
#include <QTimer>
#include <QWidget>

#include "InstrumentView.h"
#include "WaveForge.h"

class QComboBox;
class QDragEnterEvent;
class QDragLeaveEvent;
class QDropEvent;
class QLabel;
class QPushButton;
class QSlider;
class QStackedWidget;

namespace lmms
{
namespace gui
{

class Knob;

class WaveForgeWaterfallWidget : public QWidget
{
	Q_OBJECT
public:
	WaveForgeWaterfallWidget(WaveForgeInstrument* inst, int oscSlot, const QColor& accent, QWidget* parent = nullptr);

	void setInstrument(WaveForgeInstrument* inst);
	void refreshTooltip();

signals:
	void requestOpenSampleEditor(int oscSlot);
	void fileLoadFailed(const QString& message);

protected:
	void paintEvent(QPaintEvent* event) override;
	void mousePressEvent(QMouseEvent* event) override;
	void mouseDoubleClickEvent(QMouseEvent* event) override;
	void mouseMoveEvent(QMouseEvent* event) override;
	void mouseReleaseEvent(QMouseEvent* event) override;
	void contextMenuEvent(QContextMenuEvent* event) override;
	void dragEnterEvent(QDragEnterEvent* event) override;
	void dragLeaveEvent(QDragLeaveEvent* event) override;
	void dropEvent(QDropEvent* event) override;

private:
	enum class DragKind { None, Pos, TrimStart, TrimEnd };

	WaveForgeOscEngine engineMode() const;
	bool isSampleEngine() const;
	void scrubPosition(const QPointF& pt);

	QPointer<WaveForgeInstrument> m_inst;
	int m_oscSlot = 0;
	QColor m_accent;
	DragKind m_dragKind = DragKind::None;
	bool m_dragHover = false;
};

class WaveForgeMorphPadWidget : public QWidget
{
	Q_OBJECT
public:
	explicit WaveForgeMorphPadWidget(WaveForgeInstrument* inst, QWidget* parent = nullptr);

	void setInstrument(WaveForgeInstrument* inst);

protected:
	void paintEvent(QPaintEvent* event) override;
	void mousePressEvent(QMouseEvent* event) override;
	void mouseMoveEvent(QMouseEvent* event) override;
	void mouseReleaseEvent(QMouseEvent* event) override;

private:
	void setFromPoint(const QPointF& pt);

	QPointer<WaveForgeInstrument> m_inst;
	bool m_dragging = false;
};

class WaveForgeWaveSeqWidget : public QWidget
{
	Q_OBJECT
public:
	explicit WaveForgeWaveSeqWidget(WaveForgeInstrument* inst, QWidget* parent = nullptr);

	void setInstrument(WaveForgeInstrument* inst);
	void refreshTooltip();

protected:
	void paintEvent(QPaintEvent* event) override;
	void mousePressEvent(QMouseEvent* event) override;
	void mouseDoubleClickEvent(QMouseEvent* event) override;
	void mouseMoveEvent(QMouseEvent* event) override;
	void mouseReleaseEvent(QMouseEvent* event) override;
	void leaveEvent(QEvent* event) override;
	void wheelEvent(QWheelEvent* event) override;

private:
	enum class CurveDragMode { None, Node, Tension };

	bool isCurveMode() const;
	QRectF curveCanvasRect() const;
	QPointF normToCanvas(float x, float y) const;
	QPointF canvasToNorm(const QPointF& pt) const;
	int hitTestNode(const QPointF& pt, const WaveForgeSeqCurve& curve) const;
	int hitTestTension(const QPointF& pt, const WaveForgeSeqCurve& curve) const;
	void openCurveContextMenu(const QPoint& globalPos);

	int stepAtX(double x) const;
	void paintStepAt(const QPointF& pt);

	QPointer<WaveForgeInstrument> m_inst;
	bool m_dragging = false;
	int m_hoverStep = -1;

	// Curve (MSEG) editor interaction state
	CurveDragMode m_curveDrag = CurveDragMode::None;
	int m_dragIndex = -1;
	int m_hoverNode = -1;
	int m_hoverTension = -1;
	double m_dragStartY = 0.0;
	float m_dragStartTension = 0.0f;
};

class WaveForgeHarmonicEditorWidget : public QWidget
{
	Q_OBJECT
public:
	explicit WaveForgeHarmonicEditorWidget(WaveForgeInstrument* inst, QWidget* parent = nullptr);

	void setInstrument(WaveForgeInstrument* inst);
	void setTargetOsc(int oscSlot);
	int targetOsc() const { return m_targetOsc; }
	void applyPreset(int presetIdx);
	void syncFromInstrument();

protected:
	void paintEvent(QPaintEvent* event) override;
	void mousePressEvent(QMouseEvent* event) override;
	void mouseMoveEvent(QMouseEvent* event) override;
	void mouseReleaseEvent(QMouseEvent* event) override;

private:
	void paintPartialAt(const QPointF& pt, bool rightClick);
	void flushPendingHarmonics();

	QPointer<WaveForgeInstrument> m_inst;
	int m_targetOsc = 0;
	bool m_dragging = false;
	bool m_erasing = false;
	bool m_dirty = false;
	QTimer m_applyTimer;
	std::array<float, WaveForgeInstrument::kHarmonics> m_bars{};
};

class WaveForgeSampleEditorWidget : public QWidget
{
	Q_OBJECT
public:
	explicit WaveForgeSampleEditorWidget(WaveForgeInstrument* inst, QWidget* parent = nullptr);

	void setInstrument(WaveForgeInstrument* inst);
	void setTargetOsc(int oscSlot);
	int targetOsc() const noexcept { return m_targetOsc; }

	double zoomFactor() const noexcept { return m_zoom; }
	void setZoomFactor(double nextZoom, double anchorNorm = 0.5);
	void zoomBy(double ratio, double anchorNorm = 0.5);
	void zoomToSelection();
	void resetZoom();

signals:
	void zoomChanged(double zoom);
	void requestBrowseSample(int oscSlot);
	void fileLoadFailed(const QString& message);

protected:
	void paintEvent(QPaintEvent* event) override;
	void mousePressEvent(QMouseEvent* event) override;
	void mouseDoubleClickEvent(QMouseEvent* event) override;
	void mouseMoveEvent(QMouseEvent* event) override;
	void mouseReleaseEvent(QMouseEvent* event) override;
	void wheelEvent(QWheelEvent* event) override;
	void contextMenuEvent(QContextMenuEvent* event) override;
	void dragEnterEvent(QDragEnterEvent* event) override;
	void dragLeaveEvent(QDragLeaveEvent* event) override;
	void dropEvent(QDropEvent* event) override;

private:
	enum class DragMode { None, TrimStart, TrimEnd, ScrubPos, PanView, ScrollBar };

	QRectF waveAreaRect() const;
	QRectF scrollTrackRect() const;
	double viewSpan() const noexcept { return 1.0 / std::clamp(m_zoom, 1.0, 64.0); }
	void clampViewStart() noexcept;
	double normToX(double norm01, const QRectF& area) const noexcept;
	double xToNorm(double px, const QRectF& area) const noexcept;

	QPointer<WaveForgeInstrument> m_inst;
	int m_targetOsc = 0;
	double m_zoom = 1.0;       // 1.0x .. 64.0x
	double m_viewStart = 0.0;  // 0.0 .. (1.0 - 1.0/m_zoom)
	DragMode m_dragMode = DragMode::None;
	double m_panAnchorX = 0.0;
	double m_panAnchorViewStart = 0.0;
	bool m_dragHover = false;
	mutable const WaveForgeGranularSample* m_cachedPeakSample = nullptr;
	mutable int m_cachedPeakOsc = -1;
	mutable float m_cachedPeakStart = -1.0f;
	mutable float m_cachedPeakEnd = -1.0f;
	mutable float m_cachedPeakDb = -96.0f;
};

class WaveForgeView : public InstrumentView
{
	Q_OBJECT
public:
	WaveForgeView(WaveForgeInstrument* inst, QWidget* parent);
	~WaveForgeView() override;

	QSize sizeHint() const override { return QSize(840, 478); }
	QSize minimumSizeHint() const override { return QSize(840, 478); }
	void showStatusToast(const QString& message, bool isError = true);

public slots:
	void openSampleEditorTab(int oscSlot);

private slots:
	void syncFromModels();
	void updateTelemetry();
	void openWavFileDialog(int oscSlot);
	void openGranularFileDialog(int oscSlot);
	void openTransientFileDialog();
	void openScalaFileDialog();
	void openBundledShapesMenu(int oscSlot, QWidget* anchor);
	void openGranularSampleMenu(int oscSlot, QWidget* anchor);
	void renameMacro(int idx);

private:
	void modelChanged() override;
	void selectSampleEditorOsc(int oscSlot);

	QPointer<WaveForgeInstrument> m_inst;

	// Header widgets
	QLabel* m_statusPill = nullptr;
	int m_toastHoldTicks = 0;
	int m_lastPillStyle = -1;
	int m_lastVoices = -1;
	int m_lastPeakTenths = -9999;
	float m_lastPosA = -1.0f;
	float m_lastPosB = -1.0f;
	float m_lastSmpPosA = -2.0f;
	float m_lastSmpPosB = -2.0f;
	float m_lastPreviewPos = -2.0f;
	bool m_lastPreviewPlaying = false;
	float m_lastMorphX = -1.0f;
	float m_lastMorphY = -1.0f;
	int m_lastSeqStep = -1;
	float m_lastSeqPhaseNorm = -1.0f;
	QComboBox* m_mutateAmtCombo = nullptr;
	QPushButton* m_revertBtn = nullptr;

	// OSC A & B controls (triple WT / GRN / SMP engines)
	QPushButton* m_engineABtn = nullptr;
	QComboBox* m_bankACombo = nullptr;
	QPushButton* m_granLoadABtn = nullptr;
	QComboBox* m_warpACombo = nullptr;
	QComboBox* m_granModeACombo = nullptr;
	QComboBox* m_smpModeACombo = nullptr;
	QPushButton* m_bypassABtn = nullptr;
	WaveForgeWaterfallWidget* m_waterfallA = nullptr;
	Knob* m_oscAWarpKnob = nullptr;
	Knob* m_oscAUniKnob = nullptr;
	Knob* m_oscADetKnob = nullptr;
	Knob* m_oscAPhaseKnob = nullptr;

	QPushButton* m_engineBBtn = nullptr;
	QComboBox* m_bankBCombo = nullptr;
	QPushButton* m_granLoadBBtn = nullptr;
	QComboBox* m_warpBCombo = nullptr;
	QComboBox* m_granModeBCombo = nullptr;
	QComboBox* m_smpModeBCombo = nullptr;
	QPushButton* m_bypassBBtn = nullptr;
	WaveForgeWaterfallWidget* m_waterfallB = nullptr;
	Knob* m_oscBWarpKnob = nullptr;
	Knob* m_oscBUniKnob = nullptr;
	Knob* m_oscBDetKnob = nullptr;

	// 2D Morph Pad
	QComboBox* m_morphModeCombo = nullptr;
	WaveForgeMorphPadWidget* m_morphPad = nullptr;

	// Lower-Left Deck: Filter | Envs 1-3 | LFOs 1-2 | Sub & Unison
	std::array<QPushButton*, 4> m_leftTabBtns{};
	QStackedWidget* m_lowerLeftStack = nullptr;
	QComboBox* m_filterModeCombo = nullptr;
	QComboBox* m_driveModeCombo = nullptr;
	QPushButton* m_drivePostBtn = nullptr;

	std::array<QPushButton*, 3> m_envSelBtns{};
	QStackedWidget* m_envStack = nullptr;

	std::array<QComboBox*, 2> m_lfoShapeCombos{};
	std::array<QPushButton*, 2> m_lfoSyncBtns{};
	std::array<QPushButton*, 2> m_lfoRetrigBtns{};
	std::array<QComboBox*, 2> m_lfoSyncRateCombos{};
	std::array<Knob*, 2> m_lfoHzKnobs{};

	QComboBox* m_subOctCombo = nullptr;
	QPushButton* m_subDirectBtn = nullptr;
	QComboBox* m_noiseModeCombo = nullptr;
	QPushButton* m_noiseBypBtn = nullptr;
	QPushButton* m_loadTransBtn = nullptr;

	// Lower-Right Deck: Wave Seq | Mod Matrix | Harmonic Editor | Sample Zoom & Slice Editor
	std::array<QPushButton*, 4> m_rightTabBtns{};
	QStackedWidget* m_lowerRightStack = nullptr;

	QPushButton* m_seqOnBtn = nullptr;
	QPushButton* m_seqBarsBtn = nullptr;
	QPushButton* m_seqCurveBtn = nullptr;
	QComboBox* m_seqRateCombo = nullptr;
	QComboBox* m_seqStepsCombo = nullptr;
	QComboBox* m_seqTargetCombo = nullptr;
	WaveForgeWaveSeqWidget* m_seqWidget = nullptr;

	std::array<QComboBox*, WaveForgeInstrument::kModSlots> m_modSrcCombos{};
	std::array<QComboBox*, WaveForgeInstrument::kModSlots> m_modDstCombos{};
	std::array<QSlider*, WaveForgeInstrument::kModSlots> m_modAmtSliders{};
	std::array<QLabel*, WaveForgeInstrument::kModSlots> m_modAmtLabels{};

	QPushButton* m_harmOscABtn = nullptr;
	QPushButton* m_harmOscBBtn = nullptr;
	WaveForgeHarmonicEditorWidget* m_harmonicEditor = nullptr;

	QPushButton* m_smpEdOscABtn = nullptr;
	QPushButton* m_smpEdOscBBtn = nullptr;
	QPushButton* m_smpPreviewBtn = nullptr;
	QPushButton* m_smpLoopBtn = nullptr;
	QLabel* m_smpZoomLbl = nullptr;
	Knob* m_smpGainKnob = nullptr;
	Knob* m_smpPitchKnob = nullptr;
	Knob* m_smpEdgeKnob = nullptr;
	WaveForgeSampleEditorWidget* m_sampleEditor = nullptr;

	// Bottom Performance Bar: 4 Named Macros | Voice/Glide/PB | Microtuning (.scl)
	std::array<Knob*, WaveForgeInstrument::kMacroCount> m_macroKnobs{};
	std::array<QPushButton*, WaveForgeInstrument::kMacroCount> m_macroNameBtns{};
	QComboBox* m_voiceModeCombo = nullptr;
	QPushButton* m_glideAlwaysBtn = nullptr;
	QComboBox* m_pbRangeCombo = nullptr;
	QComboBox* m_tuningCombo = nullptr;
	QComboBox* m_tuningRootCombo = nullptr;
	QPushButton* m_loadSclBtn = nullptr;
};

} // namespace gui
} // namespace lmms

#endif // OPENLOOPS_WAVEFORGE_VIEW_H
