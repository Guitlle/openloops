/*
 * MixerInputStrip.h - Dedicated pre-capture Audio Input channel strip in the Mixer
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

#ifndef OPENLOOPS_MIXER_INPUT_STRIP_H
#define OPENLOOPS_MIXER_INPUT_STRIP_H

#include <QFrame>

#include "lmms_export.h"

class QComboBox;
class QDoubleSpinBox;
class QPushButton;
class QWidget;

namespace lmms::gui
{

class EffectRackView;
class MixerView;

/*! Pinned pre-capture Audio Input channel strip ("IN") in the Mixer.
 *  Prepares incoming hardware audio before Song recording, Flow Ribbon, and
 *  Loop Deck capture: Stereo/Mono routing, Input Volume Fader + Mute, DC Offset
 *  removal, Rumble HPF, Phase Invert, Latency Compensation offset, Direct Monitor,
 *  and a full Input FX Chain (shown in the Mixer's EffectRackView when selected).
 */
class LMMS_EXPORT MixerInputStrip : public QFrame
{
	Q_OBJECT
public:
	explicit MixerInputStrip(QWidget* parent, MixerView* mixerView);
	~MixerInputStrip() override = default;

	void setSelected(bool selected);
	bool isSelected() const noexcept { return m_selected; }

	void updateMeter();
	void syncFromRecorder();

	EffectRackView* effectRackView() const noexcept { return m_effectRackView; }
	QWidget* volumeFaderWidget() const noexcept;

signals:
	void stripSelected();

protected:
	void mousePressEvent(QMouseEvent* event) override;

private:
	class StereoMeterFaderWidget;

	MixerView* m_mixerView = nullptr;
	EffectRackView* m_effectRackView = nullptr;
	StereoMeterFaderWidget* m_meterFader = nullptr;
	QPushButton* m_headerBtn = nullptr;
	QComboBox* m_modeCombo = nullptr;
	QPushButton* m_muteBtn = nullptr;
	QDoubleSpinBox* m_gainSpin = nullptr;
	QPushButton* m_dcBtn = nullptr;
	QPushButton* m_hpfBtn = nullptr;
	QPushButton* m_phaseBtn = nullptr;
	QPushButton* m_monitorBtn = nullptr;
	QPushButton* m_latCompBtn = nullptr;
	QDoubleSpinBox* m_latMsSpin = nullptr;
	bool m_selected = false;
	bool m_syncing = false;

	void applyStripStyle();
};

} // namespace lmms::gui

#endif // OPENLOOPS_MIXER_INPUT_STRIP_H
