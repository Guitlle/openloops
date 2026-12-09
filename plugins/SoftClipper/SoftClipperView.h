/*
 * SoftClipperView.h - High-DPI interactive UI for Soft Clipper & Saturator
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

#ifndef OPENLOOPS_SOFT_CLIPPER_VIEW_H
#define OPENLOOPS_SOFT_CLIPPER_VIEW_H

#include <array>

#include <QTimer>
#include <QWidget>

#include "EffectControlDialog.h"
#include "SoftClipperDsp.h"

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;

namespace lmms
{
class SoftClipperControls;
}

namespace lmms::gui
{

class SoftClipperCanvas : public QWidget
{
	Q_OBJECT
public:
	explicit SoftClipperCanvas(SoftClipperControls* controls, QWidget* parent = nullptr);
	~SoftClipperCanvas() override = default;

protected:
	void paintEvent(QPaintEvent* event) override;

private:
	SoftClipperControls* m_controls = nullptr;
	QTimer m_timer;
	std::array<ClipWaveformTap::Bin, ClipWaveformTap::kHistorySize> m_history{};
};

class SoftClipperView : public EffectControlDialog
{
	Q_OBJECT
public:
	explicit SoftClipperView(SoftClipperControls* controls);
	~SoftClipperView() override = default;

private slots:
	void syncFromModels();

private:
	SoftClipperControls* m_controls = nullptr;
	SoftClipperCanvas* m_canvas = nullptr;

	QComboBox* m_curveCombo = nullptr;
	QComboBox* m_osCombo = nullptr;
	QDoubleSpinBox* m_driveSpin = nullptr;
	QDoubleSpinBox* m_ceilingSpin = nullptr;
	QDoubleSpinBox* m_kneeSpin = nullptr;
	QDoubleSpinBox* m_outGainSpin = nullptr;
	QDoubleSpinBox* m_mixSpin = nullptr;
	QCheckBox* m_autoGainCheck = nullptr;
	QLabel* m_grLabel = nullptr;

	bool m_syncing = false;
};

} // namespace lmms::gui

#endif // OPENLOOPS_SOFT_CLIPPER_VIEW_H
