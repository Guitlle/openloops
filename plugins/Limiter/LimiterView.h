/*
 * LimiterView.h - High-DPI UI for Unified True-Peak Limiter & LUFS Loudness Meter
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

#ifndef OPENLOOPS_LIMITER_VIEW_H
#define OPENLOOPS_LIMITER_VIEW_H

#include <array>

#include <QTimer>
#include <QWidget>

#include "EffectControlDialog.h"
#include "LimiterDsp.h"

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;

namespace lmms
{
class LimiterControls;
}

namespace lmms::gui
{

class LimiterCanvas : public QWidget
{
	Q_OBJECT
public:
	explicit LimiterCanvas(LimiterControls* controls, QWidget* parent = nullptr);
	~LimiterCanvas() override = default;

protected:
	void paintEvent(QPaintEvent* event) override;

private:
	LimiterControls* m_controls = nullptr;
	QTimer m_timer;
	std::array<LimiterHistoryTap::Bin, LimiterHistoryTap::kHistorySize> m_history{};
};

class LimiterView : public EffectControlDialog
{
	Q_OBJECT
public:
	explicit LimiterView(LimiterControls* controls);
	~LimiterView() override = default;

private slots:
	void syncFromModels();

private:
	LimiterControls* m_controls = nullptr;
	LimiterCanvas* m_canvas = nullptr;

	QComboBox* m_modeCombo = nullptr;
	QDoubleSpinBox* m_gainSpin = nullptr;
	QDoubleSpinBox* m_ceilingSpin = nullptr;
	QDoubleSpinBox* m_releaseSpin = nullptr;
	QDoubleSpinBox* m_lookaheadSpin = nullptr;
	QCheckBox* m_autoRelCheck = nullptr;
	QCheckBox* m_truePeakCheck = nullptr;

	bool m_syncing = false;
};

} // namespace lmms::gui

#endif // OPENLOOPS_LIMITER_VIEW_H
