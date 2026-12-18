/*
 * StereoStageView.h - Modern Dark Qt 6 UI for Stereo Stage plugin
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

#ifndef OPENLOOPS_STEREO_STAGE_VIEW_H
#define OPENLOOPS_STEREO_STAGE_VIEW_H

#include <array>
#include <QPointer>
#include <QTimer>

#include "EffectControlDialog.h"
#include "StereoStageDsp.h"

class QComboBox;
class QLabel;
class QPushButton;

namespace lmms
{

class StereoStageControls;

namespace gui
{

class Knob;
class PolarVectorscopeWidget;
class StereoCorrBarWidget;
class MultibandImagerWidget;
class StagePadWidget;

class StereoStageView : public EffectControlDialog
{
	Q_OBJECT
public:
	explicit StereoStageView(StereoStageControls* controls);
	~StereoStageView() override;

protected:
	void showEvent(QShowEvent* event) override;
	void hideEvent(QHideEvent* event) override;

private slots:
	void syncControlsToUi();
	void updateTelemetry();

private:
	QPointer<StereoStageControls> m_controls;

	QComboBox* m_presetCombo = nullptr;
	std::array<QPushButton*, 4> m_listenBtns{};

	PolarVectorscopeWidget* m_vectorscope = nullptr;
	StereoCorrBarWidget* m_corrBar = nullptr;
	MultibandImagerWidget* m_imager = nullptr;
	StagePadWidget* m_stagePad = nullptr;

	std::array<QPushButton*, 4> m_stereoModeBtns{};
	QLabel* m_modeBadge = nullptr;
	QLabel* m_toneSubLabel = nullptr;

	Knob* m_amountKnob = nullptr;
	Knob* m_toneKnob = nullptr;
	Knob* m_outGainKnob = nullptr;

	Knob* m_x1Knob = nullptr;
	Knob* m_x2Knob = nullptr;
	Knob* m_x3Knob = nullptr;
	std::array<Knob*, StereoStageDsp::kNumBands> m_bandPanKnobs{};

	QTimer m_timer;
	int m_lastModeIdx = -1;
	bool m_telemetryIdle = false;
};

} // namespace gui
} // namespace lmms

#endif // OPENLOOPS_STEREO_STAGE_VIEW_H
