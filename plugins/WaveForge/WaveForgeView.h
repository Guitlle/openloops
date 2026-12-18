/*
 * WaveForgeView.h - Modern Dark Qt 6 Studio UI for WaveForge Wavetable Synth
 *                   2.5D Wavetable Waterfalls, 2D X/Y Vector Morph Pad,
 *                   Interactive 8-Step Wave Sequencer, Smart Mutate & Live Mic Forge.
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

#include <QColor>
#include <QPointer>
#include <QTimer>
#include <QWidget>

#include "InstrumentView.h"
#include "WaveForge.h"

class QComboBox;
class QLabel;
class QPushButton;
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

protected:
	void paintEvent(QPaintEvent* event) override;
	void mousePressEvent(QMouseEvent* event) override;
	void mouseMoveEvent(QMouseEvent* event) override;
	void mouseReleaseEvent(QMouseEvent* event) override;

private:
	void scrubPosition(double yPos);

	QPointer<WaveForgeInstrument> m_inst;
	int m_oscSlot = 0;
	QColor m_accent;
	bool m_dragging = false;
};

class WaveForgeMorphPadWidget : public QWidget
{
	Q_OBJECT
public:
	explicit WaveForgeMorphPadWidget(WaveForgeInstrument* inst, QWidget* parent = nullptr);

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

protected:
	void paintEvent(QPaintEvent* event) override;
	void mousePressEvent(QMouseEvent* event) override;
	void mouseMoveEvent(QMouseEvent* event) override;
	void mouseReleaseEvent(QMouseEvent* event) override;
	void wheelEvent(QWheelEvent* event) override;

private:
	int stepAtX(double x) const;
	void paintStepAt(const QPointF& pt);

	QPointer<WaveForgeInstrument> m_inst;
	bool m_dragging = false;
	int m_hoverStep = -1;
};

class WaveForgeView : public InstrumentView
{
	Q_OBJECT
public:
	WaveForgeView(WaveForgeInstrument* inst, QWidget* parent);
	~WaveForgeView() override;

	QSize sizeHint() const override { return QSize(780, 352); }
	QSize minimumSizeHint() const override { return QSize(780, 352); }

private slots:
	void syncFromModels();
	void updateTelemetry();
	void openWavFileDialog(int oscSlot);
	void openBundledShapesMenu(int oscSlot, QWidget* anchor);

private:
	void modelChanged() override;

	QPointer<WaveForgeInstrument> m_inst;

	// Header widgets
	QLabel* m_statusPill = nullptr;
	int m_lastPillStyle = -1;
	QComboBox* m_mutateAmtCombo = nullptr;
	QPushButton* m_revertBtn = nullptr;

	// OSC A & B controls
	QComboBox* m_bankACombo = nullptr;
	QComboBox* m_warpACombo = nullptr;
	WaveForgeWaterfallWidget* m_waterfallA = nullptr;

	QComboBox* m_bankBCombo = nullptr;
	QComboBox* m_warpBCombo = nullptr;
	WaveForgeWaterfallWidget* m_waterfallB = nullptr;

	// 2D Morph Pad
	QComboBox* m_morphModeCombo = nullptr;
	WaveForgeMorphPadWidget* m_morphPad = nullptr;

	// Filter/Env deck
	QPushButton* m_tabFilterBtn = nullptr;
	QPushButton* m_tabModBtn = nullptr;
	QStackedWidget* m_lowerLeftStack = nullptr;
	QComboBox* m_filterModeCombo = nullptr;
	QComboBox* m_subOctCombo = nullptr;

	// Wave Sequencer
	QPushButton* m_seqOnBtn = nullptr;
	QComboBox* m_seqRateCombo = nullptr;
	QComboBox* m_seqStepsCombo = nullptr;
	QComboBox* m_seqTargetCombo = nullptr;
	WaveForgeWaveSeqWidget* m_seqWidget = nullptr;

	QTimer m_timer;
};

} // namespace gui
} // namespace lmms

#endif // OPENLOOPS_WAVEFORGE_VIEW_H
