/*
 * DelayControls.h - Modern Studio Delay Controls (Synced Dotted/Triplet, Dual L/R, Ping-Pong, Tape/BBD, 12 Presets)
 *
 * Copyright (c) 2014 David French <dave/dot/french3/at/googlemail/dot/com>
 * Copyright (c) 2026 OpenLoops Studio Contributors
 *
 * This file is part of OpenLoops Studio (forked from LMMS).
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 */

#ifndef DELAYCONTROLS_H
#define DELAYCONTROLS_H

#include <QStringList>
#include <atomic>

#include "AutomatableModel.h"
#include "ComboBoxModel.h"
#include "DelayControlsDialog.h"
#include "EffectControls.h"
#include "TempoSyncKnobModel.h"

namespace lmms
{

class DelayEffect;

class DelayControls : public EffectControls
{
	Q_OBJECT
public:
	explicit DelayControls(DelayEffect* effect);
	~DelayControls() override = default;

	void saveSettings(QDomDocument& doc, QDomElement& parent) override;
	void loadSettings(const QDomElement& _this) override;

	QString nodeName() const override { return QStringLiteral("Delay"); }
	int controlCount() override { return 18; }

	void applyPreset(int index);
	static QStringList syncDivisionNames();
	static QStringList routingModeNames();
	static QStringList charModeNames();

	gui::EffectControlDialog* createView() override
	{
		return new gui::DelayControlsDialog(this);
	}

	DelayEffect* delayEffect() const noexcept { return m_effect; }

	// Lock-free telemetry for live tap visualizer
	std::atomic<float> m_liveMsL{250.0f};
	std::atomic<float> m_liveMsR{250.0f};
	std::atomic<float> m_liveDuckGain{1.0f};
	std::atomic<float> m_outPeakL{0.0f};
	std::atomic<float> m_outPeakR{0.0f};

signals:
	void controlsReloaded();

private slots:
	void changeSampleRate();
	void onPresetChanged();
	void onTimeSecLChanged();
	void onTimeMsLChanged();
	void onTimeSecRChanged();
	void onTimeMsRChanged();
	void onRoutingChanged();
	void onPingPongChanged();

private:
	DelayEffect* m_effect = nullptr;
	ComboBoxModel m_presetModel;

	// Legacy models (preserved for 100% .olp/.xpf/.mmp backwards compatibility)
	TempoSyncKnobModel m_delayTimeModel;
	FloatModel m_feedbackModel;
	TempoSyncKnobModel m_lfoTimeModel;
	TempoSyncKnobModel m_lfoAmountModel;
	FloatModel m_outGainModel;
	BoolModel m_pingPongModel;
	FloatModel m_hpFreqModel;
	FloatModel m_lpFreqModel;
	FloatModel m_duckingModel;

	// Modern studio delay controls
	IntModel m_routingModeModel;     // 0=Stereo, 1=Dual L/R, 2=Ping-Pong
	IntModel m_charModeModel;        // 0=Digital, 1=Tape, 2=Analog BBD
	BoolModel m_syncEnabledModel;    // true=BPM sync division, false=Free ms
	IntModel m_syncDivLModel;        // 0..12 (1/1 .. 1/32 incl. Dotted & Triplets)
	IntModel m_syncDivRModel;        // 0..12
	FloatModel m_delayTimeMsLModel;  // 1..5000 ms (synced with m_delayTimeModel)
	FloatModel m_delayTimeRModel;    // 0.001..5.0 s
	FloatModel m_delayTimeMsRModel;  // 1..5000 ms (synced with m_delayTimeRModel)
	FloatModel m_modDepthModel;      // 0..100% (0..2.5 ms musical stereo modulation)
	FloatModel m_modRateModel;       // 0.1..4.0 Hz
	FloatModel m_driveModel;         // 0..100%
	FloatModel m_widthModel;         // 0..100%

	bool m_applyingPreset = false;
	bool m_syncingModels = false;

	friend class gui::DelayControlsDialog;
	friend class gui::DelayTapVisualizer;
	friend class DelayEffect;
};

} // namespace lmms

#endif // DELAYCONTROLS_H
