/*
 * ParametricEqView.h - High-DPI vector interactive UI for Visual Parametric EQ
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
class QPushButton;

namespace lmms::gui
{

class ParametricEqCanvas : public QWidget
{
	Q_OBJECT
public:
	explicit ParametricEqCanvas(ParametricEqControls* controls, QWidget* parent = nullptr);

	int selectedBand() const { return m_selectedBand; }
	void setSelectedBand(int idx);

	static QColor bandColor(int idx);

signals:
	void bandSelected(int idx);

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
	QTimer m_timer;

	std::array<float, LockFreeSpectrumTap::kNumBins> m_preSmoothed{};
	std::array<float, LockFreeSpectrumTap::kNumBins> m_postSmoothed{};
};

class ParametricEqView : public EffectControlDialog
{
	Q_OBJECT
public:
	explicit ParametricEqView(ParametricEqControls* controls);

private slots:
	void selectBand(int idx);
	void syncInspectorFromModels();

private:
	ParametricEqControls* m_controls = nullptr;
	ParametricEqCanvas* m_canvas = nullptr;

	std::array<QPushButton*, ParametricEqControls::kNumBands> m_bandButtons{};
	QCheckBox* m_enableCheck = nullptr;
	QComboBox* m_typeCombo = nullptr;
	QComboBox* m_slopeCombo = nullptr;
	QDoubleSpinBox* m_freqSpin = nullptr;
	QDoubleSpinBox* m_gainSpin = nullptr;
	QDoubleSpinBox* m_qSpin = nullptr;
	QDoubleSpinBox* m_outGainSpin = nullptr;
	QCheckBox* m_preSpecCheck = nullptr;
	QCheckBox* m_postSpecCheck = nullptr;

	int m_selectedBand = 2;
	bool m_syncing = false;
};

} // namespace lmms::gui

#endif // OPENLOOPS_PARAMETRIC_EQ_VIEW_H
