/*
 * ParametricEqView.h - High-DPI vector interactive UI for OpenLoops Dynamic Visual Parametric EQ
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

#ifndef OPENLOOPS_PARAMETRIC_EQ_VIEW_H
#define OPENLOOPS_PARAMETRIC_EQ_VIEW_H

#include <array>

#include <QColor>
#include <QPointF>
#include <QTimer>
#include <QWidget>

#include "EffectControlDialog.h"
#include "ParametricEqBiquad.h"
#include "ParametricEqControls.h"

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QPushButton;

namespace lmms::gui
{

class DynamicGainMeter : public QWidget
{
	Q_OBJECT
public:
	explicit DynamicGainMeter(QWidget* parent = nullptr);

	void setDynamicGainDb(float db);

protected:
	void paintEvent(QPaintEvent* event) override;

private:
	float m_dynDb = 0.0f;
};

class ParametricEqCanvas : public QWidget
{
	Q_OBJECT
public:
	explicit ParametricEqCanvas(ParametricEqControls* controls, QWidget* parent = nullptr);

	int selectedBand() const { return m_selectedBand; }
	void setSelectedBand(int idx);

	void setShowPeakHold(bool on);
	bool showPeakHold() const noexcept { return m_showPeakHold; }
	void resetPeakHold();

	void setSpectrumFrozen(bool frozen);
	bool isSpectrumFrozen() const noexcept { return m_spectrumFrozen; }

	static QColor bandColor(int idx);
	static QString formatMusicalNote(double freqHz);

signals:
	void bandSelected(int idx);
	void liveDynamicUpdated(float selectedBandDynDb);
	void soloStateChanged();

protected:
	void paintEvent(QPaintEvent* event) override;
	void mousePressEvent(QMouseEvent* event) override;
	void mouseMoveEvent(QMouseEvent* event) override;
	void mouseReleaseEvent(QMouseEvent* event) override;
	void mouseDoubleClickEvent(QMouseEvent* event) override;
	void wheelEvent(QWheelEvent* event) override;
	void contextMenuEvent(QContextMenuEvent* event) override;
	void leaveEvent(QEvent* event) override;

private slots:
	void refreshSpectrum();

private:
	double freqToX(double freqHz) const;
	double xToFreq(double x) const;
	double gainToY(double gainDb) const;
	double yToGain(double y) const;
	QPointF bandNodePos(int idx) const;
	int hitTestNode(const QPointF& pos, double radius = 14.0) const;

	ParametricEqControls* m_controls = nullptr;
	int m_selectedBand = 2;
	int m_hoveredBand = -1;
	int m_draggingBand = -1;
	bool m_altSoloDrag = false;
	bool m_showPeakHold = true;
	bool m_spectrumFrozen = false;
	QTimer m_timer;

	std::array<float, LockFreeSpectrumTap::kNumBins> m_preSmoothed{};
	std::array<float, LockFreeSpectrumTap::kNumBins> m_postSmoothed{};
	std::array<float, LockFreeSpectrumTap::kNumBins> m_peakHold{};
};

class ParametricEqView : public EffectControlDialog
{
	Q_OBJECT
public:
	explicit ParametricEqView(ParametricEqControls* controls);
	~ParametricEqView() override;

private slots:
	void selectBand(int idx);
	void syncInspectorFromModels();

private:
	ParametricEqControls* m_controls = nullptr;
	ParametricEqCanvas* m_canvas = nullptr;

	std::array<QPushButton*, ParametricEqControls::kNumBands> m_bandButtons{};
	QCheckBox* m_enableCheck = nullptr;
	QPushButton* m_soloBtn = nullptr;
	QComboBox* m_typeCombo = nullptr;
	QComboBox* m_slopeCombo = nullptr;
	QComboBox* m_stereoCombo = nullptr;
	QDoubleSpinBox* m_freqSpin = nullptr;
	QLabel* m_noteLabel = nullptr;
	QPushButton* m_noteSnapBtn = nullptr;
	QDoubleSpinBox* m_gainSpin = nullptr;
	QDoubleSpinBox* m_qSpin = nullptr;

	// Dynamic EQ inspector row
	QDoubleSpinBox* m_dynRangeSpin = nullptr;
	QDoubleSpinBox* m_dynThreshSpin = nullptr;
	QComboBox* m_dynSpeedCombo = nullptr;
	DynamicGainMeter* m_dynMeter = nullptr;
	QLabel* m_autoGainReadout = nullptr;

	// Top bar controls
	QCheckBox* m_preSpecCheck = nullptr;
	QCheckBox* m_postSpecCheck = nullptr;
	QPushButton* m_tiltBtn = nullptr;
	QPushButton* m_peakBtn = nullptr;
	QPushButton* m_freezeBtn = nullptr;
	QDoubleSpinBox* m_scaleSpin = nullptr;
	QPushButton* m_autoGainBtn = nullptr;
	QDoubleSpinBox* m_outGainSpin = nullptr;

	int m_selectedBand = 2;
	bool m_syncing = false;
};

} // namespace lmms::gui

#endif // OPENLOOPS_PARAMETRIC_EQ_VIEW_H
