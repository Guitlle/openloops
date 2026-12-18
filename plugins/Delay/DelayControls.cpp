/*
 * DelayControls.cpp - Modern Studio Delay Controls & 12 Traditional Presets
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

#include "DelayControls.h"

#include <algorithm>
#include <cmath>

#include <QDomElement>

#include "DelayEffect.h"
#include "Engine.h"
#include "StereoDelay.h"

namespace lmms
{

namespace
{

int legacySyncToDivIndex(TempoSyncKnobModel::SyncMode mode)
{
	switch (mode)
	{
		case TempoSyncKnobModel::SyncMode::WholeNote:     return 0;  // 1/1
		case TempoSyncKnobModel::SyncMode::HalfNote:      return 1;  // 1/2
		case TempoSyncKnobModel::SyncMode::QuarterNote:   return 3;  // 1/4
		case TempoSyncKnobModel::SyncMode::EighthNote:    return 6;  // 1/8
		case TempoSyncKnobModel::SyncMode::SixteenthNote: return 9;  // 1/16
		default:                                          return 6;  // 1/8
	}
}

} // namespace

QStringList DelayControls::syncDivisionNames()
{
	return {
		QStringLiteral("1/1"),
		QStringLiteral("1/2"),
		QStringLiteral("1/2D"),
		QStringLiteral("1/4"),
		QStringLiteral("1/4D"),
		QStringLiteral("1/4T"),
		QStringLiteral("1/8"),
		QStringLiteral("1/8D"),
		QStringLiteral("1/8T"),
		QStringLiteral("1/16"),
		QStringLiteral("1/16D"),
		QStringLiteral("1/16T"),
		QStringLiteral("1/32")
	};
}

QStringList DelayControls::routingModeNames()
{
	return {
		tr("Stereo"),
		tr("Dual L/R"),
		tr("Ping-Pong")
	};
}

QStringList DelayControls::charModeNames()
{
	return {
		tr("Clean Digital"),
		tr("Warm Tape"),
		tr("Analog BBD")
	};
}

DelayControls::DelayControls(DelayEffect* effect)
	: EffectControls(effect)
	, m_effect(effect)
	, m_presetModel(this, tr("Preset"))
	, m_delayTimeModel(0.25f, 0.001f, 5.0f, 0.0001f, 5000.0f, this, tr("Delay Time L (s)"))
	, m_feedbackModel(0.38f, 0.0f, 0.96f, 0.01f, this, tr("Feedback"))
	, m_lfoTimeModel(2.5f, 0.01f, 5.0f, 0.0001f, 20000.0f, this, tr("Legacy LFO Period"))
	, m_lfoAmountModel(0.0f, 0.0f, 0.5f, 0.0001f, 2000.0f, this, tr("Legacy LFO Amount"))
	, m_outGainModel(0.0f, -24.0f, 12.0f, 0.1f, this, tr("Output Gain"))
	, m_pingPongModel(true, this, tr("Ping-Pong"))
	, m_hpFreqModel(220.0f, 20.0f, 2000.0f, 1.0f, this, tr("Feedback HP"))
	, m_lpFreqModel(6500.0f, 500.0f, 20000.0f, 1.0f, this, tr("Feedback LP"))
	, m_duckingModel(0.18f, 0.0f, 1.0f, 0.01f, this, tr("Ducking"))
	, m_routingModeModel(2, 0, 2, this, tr("Routing Mode"))
	, m_charModeModel(0, 0, 2, this, tr("Character Mode"))
	, m_syncEnabledModel(true, this, tr("Tempo Sync"))
	, m_syncDivLModel(6, 0, StereoDelay::kSyncDivisionCount - 1, this, tr("Sync Div L"))
	, m_syncDivRModel(7, 0, StereoDelay::kSyncDivisionCount - 1, this, tr("Sync Div R"))
	, m_delayTimeMsLModel(250.0f, 1.0f, 5000.0f, 1.0f, this, tr("Delay Time L"))
	, m_delayTimeRModel(0.375f, 0.001f, 5.0f, 0.001f, this, tr("Delay Time R (s)"))
	, m_delayTimeMsRModel(375.0f, 1.0f, 5000.0f, 1.0f, this, tr("Delay Time R"))
	, m_modDepthModel(0.0f, 0.0f, 100.0f, 1.0f, this, tr("Modulation Depth"))
	, m_modRateModel(0.45f, 0.10f, 4.0f, 0.05f, this, tr("Modulation Rate"))
	, m_driveModel(0.0f, 0.0f, 100.0f, 1.0f, this, tr("Drive"))
	, m_widthModel(100.0f, 0.0f, 100.0f, 1.0f, this, tr("Stereo Width"))
{
	m_delayTimeModel.setSyncMode(TempoSyncKnobModel::SyncMode::None);

	m_presetModel.addItem(tr("Clean 1/8 Ping-Pong"));
	m_presetModel.addItem(tr("Dotted 1/8 Lead / Guitar"));
	m_presetModel.addItem(tr("Quarter Note Vocal Echo"));
	m_presetModel.addItem(tr("Dual Stereo (1/8 + 1/8D)"));
	m_presetModel.addItem(tr("Slapback (Vocal / Guitar 85 ms)"));
	m_presetModel.addItem(tr("Warm Tape Echo (1/4)"));
	m_presetModel.addItem(tr("Dub Reggae Tape (1/8D)"));
	m_presetModel.addItem(tr("Analog BBD Bucket-Brigade (1/8)"));
	m_presetModel.addItem(tr("Haas Stereo Doubler (14/22 ms)"));
	m_presetModel.addItem(tr("Triplet Groove Echo (1/8T)"));
	m_presetModel.addItem(tr("Psy 1/16 Stereo Bounce"));
	m_presetModel.addItem(tr("Send Bus 1/4 (100% Wet)"));
	m_presetModel.setInitValue(0);

	m_hpFreqModel.setScaleLogarithmic(true);
	m_lpFreqModel.setScaleLogarithmic(true);
	m_delayTimeMsLModel.setScaleLogarithmic(true);
	m_delayTimeMsRModel.setScaleLogarithmic(true);
	m_modRateModel.setScaleLogarithmic(true);

	connect(Engine::audioEngine(), SIGNAL(sampleRateChanged()), this, SLOT(changeSampleRate()));
	connect(&m_presetModel, SIGNAL(dataChanged()), this, SLOT(onPresetChanged()));
	connect(&m_delayTimeModel, SIGNAL(dataChanged()), this, SLOT(onTimeSecLChanged()));
	connect(&m_delayTimeMsLModel, SIGNAL(dataChanged()), this, SLOT(onTimeMsLChanged()));
	connect(&m_delayTimeRModel, SIGNAL(dataChanged()), this, SLOT(onTimeSecRChanged()));
	connect(&m_delayTimeMsRModel, SIGNAL(dataChanged()), this, SLOT(onTimeMsRChanged()));
	connect(&m_routingModeModel, SIGNAL(dataChanged()), this, SLOT(onRoutingChanged()));
	connect(&m_pingPongModel, SIGNAL(dataChanged()), this, SLOT(onPingPongChanged()));
}

void DelayControls::onTimeSecLChanged()
{
	if (m_syncingModels) { return; }
	m_syncingModels = true;
	m_delayTimeMsLModel.setValue(std::clamp(m_delayTimeModel.value() * 1000.0f, 1.0f, 5000.0f));
	m_syncingModels = false;
}

void DelayControls::onTimeMsLChanged()
{
	if (m_syncingModels) { return; }
	m_syncingModels = true;
	m_delayTimeModel.setSyncMode(TempoSyncKnobModel::SyncMode::None);
	m_delayTimeModel.setValue(std::clamp(m_delayTimeMsLModel.value() * 0.001f, 0.001f, 5.0f));
	m_syncingModels = false;
}

void DelayControls::onTimeSecRChanged()
{
	if (m_syncingModels) { return; }
	m_syncingModels = true;
	m_delayTimeMsRModel.setValue(std::clamp(m_delayTimeRModel.value() * 1000.0f, 1.0f, 5000.0f));
	m_syncingModels = false;
}

void DelayControls::onTimeMsRChanged()
{
	if (m_syncingModels) { return; }
	m_syncingModels = true;
	m_delayTimeRModel.setValue(std::clamp(m_delayTimeMsRModel.value() * 0.001f, 0.001f, 5.0f));
	m_syncingModels = false;
}

void DelayControls::onRoutingChanged()
{
	if (m_syncingModels) { return; }
	m_syncingModels = true;
	m_pingPongModel.setValue(m_routingModeModel.value() == static_cast<int>(DelayRoutingMode::PingPong));
	m_syncingModels = false;
}

void DelayControls::onPingPongChanged()
{
	if (m_syncingModels) { return; }
	m_syncingModels = true;
	if (m_pingPongModel.value())
	{
		m_routingModeModel.setValue(static_cast<int>(DelayRoutingMode::PingPong));
	}
	else if (m_routingModeModel.value() == static_cast<int>(DelayRoutingMode::PingPong))
	{
		m_routingModeModel.setValue(static_cast<int>(DelayRoutingMode::Stereo));
	}
	m_syncingModels = false;
}

void DelayControls::onPresetChanged()
{
	if (m_applyingPreset) { return; }
	applyPreset(m_presetModel.value());
}

void DelayControls::applyPreset(int index)
{
	struct PresetSpec
	{
		int routing;     // 0=Stereo, 1=Dual L/R, 2=Ping-Pong
		int charMode;    // 0=Digital, 1=Tape, 2=Analog BBD
		bool sync;
		int divL;        // 0..12
		int divR;        // 0..12
		float msL;
		float msR;
		float feedback;
		float hpHz;
		float lpHz;
		float modDepth;  // 0..100%
		float modRateHz; // 0.1..4.0 Hz
		float drive;     // 0..100%
		float width;     // 0..100%
		float duck;      // 0..1
		float wet;       // 0..1
	};

	static constexpr PresetSpec kPresets[] = {
		// 0: Clean 1/8 Ping-Pong
		{ 2, 0, true,  6, 6, 250.f, 250.f, 0.38f, 220.f,  6500.f,  0.f, 0.45f,  0.f,  90.f, 0.18f, 0.28f },
		// 1: Dotted 1/8 Lead / Guitar (true BPM-synced 1/8D!)
		{ 2, 1, true,  7, 7, 375.f, 375.f, 0.44f, 260.f,  4800.f, 15.f, 0.40f, 18.f,  90.f, 0.30f, 0.32f },
		// 2: Quarter Note Vocal Echo
		{ 0, 1, true,  3, 3, 500.f, 500.f, 0.34f, 320.f,  4200.f, 10.f, 0.35f, 12.f,  75.f, 0.45f, 0.26f },
		// 3: Dual Stereo (1/8 L + 1/8D R)
		{ 1, 0, true,  6, 7, 250.f, 375.f, 0.40f, 240.f,  6800.f,  8.f, 0.40f,  0.f, 100.f, 0.22f, 0.30f },
		// 4: Slapback (Vocal / Guitar 85 ms)
		{ 0, 1, false, 9, 9,  85.f,  85.f, 0.10f, 200.f,  5200.f,  8.f, 0.50f, 22.f,  65.f, 0.00f, 0.28f },
		// 5: Warm Tape Echo (1/4)
		{ 0, 1, true,  3, 3, 500.f, 500.f, 0.48f, 250.f,  3400.f, 28.f, 0.38f, 35.f,  85.f, 0.25f, 0.34f },
		// 6: Dub Reggae Tape (1/8D)
		{ 2, 1, true,  7, 7, 375.f, 375.f, 0.68f, 340.f,  2400.f, 32.f, 0.35f, 48.f,  95.f, 0.28f, 0.38f },
		// 7: Analog BBD Bucket-Brigade (1/8)
		{ 0, 2, true,  6, 6, 250.f, 250.f, 0.46f, 280.f,  2800.f, 38.f, 0.55f, 30.f,  85.f, 0.20f, 0.32f },
		// 8: Haas Stereo Doubler (14 / 22 ms)
		{ 1, 0, false, 9, 9,  14.f,  22.f, 0.00f, 180.f, 12000.f, 12.f, 0.45f,  0.f, 100.f, 0.00f, 0.35f },
		// 9: Triplet Groove Echo (1/8T)
		{ 2, 0, true,  8, 8, 167.f, 167.f, 0.42f, 280.f,  5800.f,  0.f, 0.45f,  0.f,  90.f, 0.25f, 0.30f },
		// 10: Psy 1/16 Stereo Bounce
		{ 2, 0, true,  9, 9, 125.f, 125.f, 0.52f, 360.f,  7500.f,  6.f, 0.60f, 10.f, 100.f, 0.35f, 0.30f },
		// 11: Send Bus 1/4 (100% Wet)
		{ 2, 1, true,  3, 3, 500.f, 500.f, 0.45f, 260.f,  4600.f, 12.f, 0.38f, 15.f,  95.f, 0.00f, 1.00f },
	};

	constexpr int kCount = static_cast<int>(sizeof(kPresets) / sizeof(kPresets[0]));
	if (index < 0 || index >= kCount) { return; }

	m_applyingPreset = true;
	const auto& p = kPresets[index];
	m_routingModeModel.setValue(p.routing);
	m_charModeModel.setValue(p.charMode);
	m_syncEnabledModel.setValue(p.sync);
	m_syncDivLModel.setValue(p.divL);
	m_syncDivRModel.setValue(p.divR);
	m_delayTimeMsLModel.setValue(p.msL);
	m_delayTimeMsRModel.setValue(p.msR);
	m_feedbackModel.setValue(p.feedback);
	m_hpFreqModel.setValue(p.hpHz);
	m_lpFreqModel.setValue(p.lpHz);
	m_modDepthModel.setValue(p.modDepth);
	m_modRateModel.setValue(p.modRateHz);
	m_lfoTimeModel.setSyncMode(TempoSyncKnobModel::SyncMode::None);
	m_lfoTimeModel.setValue(1.0f / std::max(0.2f, p.modRateHz));
	m_lfoAmountModel.setValue((p.modDepth * 0.01f) * 0.0025f);
	m_driveModel.setValue(p.drive);
	m_widthModel.setValue(p.width);
	m_duckingModel.setValue(p.duck);
	m_outGainModel.setValue(0.0f);
	if (m_effect)
	{
		m_effect->wetDryModel()->setValue(p.wet);
	}
	m_applyingPreset = false;
	emit controlsReloaded();
}

void DelayControls::loadSettings(const QDomElement& _this)
{
	auto hasAttr = [&_this](const QString& name) {
		return _this.hasAttribute(name) || !_this.firstChildElement(name).isNull();
	};

	m_delayTimeModel.loadSettings(_this, "DelayTimeSamples");
	m_feedbackModel.loadSettings(_this, "FeebackAmount");
	m_lfoTimeModel.loadSettings(_this, "LfoFrequency");
	m_lfoAmountModel.loadSettings(_this, "LfoAmount");
	m_outGainModel.loadSettings(_this, "OutGain");
	m_pingPongModel.loadSettings(_this, "PingPong");
	m_hpFreqModel.loadSettings(_this, "HpFreq");
	m_lpFreqModel.loadSettings(_this, "LpFreq");
	m_duckingModel.loadSettings(_this, "Ducking");

	if (hasAttr(QStringLiteral("RoutingMode")))
	{
		m_routingModeModel.loadSettings(_this, "RoutingMode");
		// Respect legacy PingPong overrides (e.g. scripts/tests toggling PingPong=0 on a saved PingPong state)
		if (hasAttr(QStringLiteral("PingPong")))
		{
			if (!m_pingPongModel.value() && m_routingModeModel.value() == static_cast<int>(DelayRoutingMode::PingPong))
			{
				m_routingModeModel.setValue(static_cast<int>(DelayRoutingMode::Stereo));
			}
			else if (m_pingPongModel.value() && m_routingModeModel.value() == static_cast<int>(DelayRoutingMode::Stereo))
			{
				m_routingModeModel.setValue(static_cast<int>(DelayRoutingMode::PingPong));
			}
		}
	}
	else
	{
		m_routingModeModel.setValue(m_pingPongModel.value()
			? static_cast<int>(DelayRoutingMode::PingPong)
			: static_cast<int>(DelayRoutingMode::Stereo));
	}

	if (hasAttr(QStringLiteral("CharMode"))) { m_charModeModel.loadSettings(_this, "CharMode"); }
	else { m_charModeModel.setValue(0); }

	if (hasAttr(QStringLiteral("SyncEnabled")))
	{
		m_syncEnabledModel.loadSettings(_this, "SyncEnabled");
	}
	else
	{
		m_syncEnabledModel.setValue(m_delayTimeModel.syncMode() != TempoSyncKnobModel::SyncMode::None);
	}

	if (hasAttr(QStringLiteral("SyncDivL")))
	{
		m_syncDivLModel.loadSettings(_this, "SyncDivL");
	}
	else
	{
		m_syncDivLModel.setValue(legacySyncToDivIndex(m_delayTimeModel.syncMode()));
	}
	// Keep underlying manual seconds model unsynced so TempoSyncKnobModel never overwrites DelayTimeSamples
	m_delayTimeModel.setSyncMode(TempoSyncKnobModel::SyncMode::None);

	if (hasAttr(QStringLiteral("SyncDivR"))) { m_syncDivRModel.loadSettings(_this, "SyncDivR"); }
	else { m_syncDivRModel.setValue(m_syncDivLModel.value()); }

	if (hasAttr(QStringLiteral("DelayTimeMsL"))) { m_delayTimeMsLModel.loadSettings(_this, "DelayTimeMsL"); }
	if (hasAttr(QStringLiteral("DelayTimeMsR"))) { m_delayTimeMsRModel.loadSettings(_this, "DelayTimeMsR"); }

	if (hasAttr(QStringLiteral("DelayTimeSamples")))
	{
		m_delayTimeModel.loadSettings(_this, "DelayTimeSamples");
	}
	if (hasAttr(QStringLiteral("DelayTimeR"))) { m_delayTimeRModel.loadSettings(_this, "DelayTimeR"); }
	else { m_delayTimeRModel.setValue(m_delayTimeModel.value()); }

	m_syncingModels = true;
	m_delayTimeMsLModel.setInitValue(std::clamp(m_delayTimeModel.value() * 1000.0f, 1.0f, 5000.0f));
	m_delayTimeMsRModel.setInitValue(std::clamp(m_delayTimeRModel.value() * 1000.0f, 1.0f, 5000.0f));
	m_syncingModels = false;

	if (hasAttr(QStringLiteral("ModDepth")))
	{
		m_modDepthModel.loadSettings(_this, "ModDepth");
	}
	else
	{
		// Convert legacy LfoAmount (seconds) cleanly into musical 0..100% range (2.5 ms = 100%)
		const float legAmt = m_lfoAmountModel.value();
		m_modDepthModel.setValue(legAmt > 1e-5f ? std::clamp((legAmt / 0.0025f) * 100.0f, 0.0f, 100.0f) : 0.0f);
	}

	if (hasAttr(QStringLiteral("ModRateHz")))
	{
		m_modRateModel.loadSettings(_this, "ModRateHz");
	}
	else
	{
		const float legPeriod = m_lfoTimeModel.value();
		const float hz = (legPeriod > 0.25f) ? (1.0f / legPeriod) : 0.45f;
		m_modRateModel.setValue(std::clamp(hz, 0.10f, 4.0f));
	}

	if (hasAttr(QStringLiteral("Drive"))) { m_driveModel.loadSettings(_this, "Drive"); }
	else { m_driveModel.setValue(0.0f); }

	if (hasAttr(QStringLiteral("Width"))) { m_widthModel.loadSettings(_this, "Width"); }
	else { m_widthModel.setValue(100.0f); }

	// Snap delay lengths cleanly after loading settings (thread-safe atomic flag consumed on RT thread)
	if (m_effect) { m_effect->resetDelayState(); }
	emit controlsReloaded();
}

void DelayControls::saveSettings(QDomDocument& doc, QDomElement& _this)
{
	m_delayTimeModel.saveSettings(doc, _this, "DelayTimeSamples");
	m_feedbackModel.saveSettings(doc, _this, "FeebackAmount");
	m_lfoTimeModel.saveSettings(doc, _this, "LfoFrequency");
	m_lfoAmountModel.saveSettings(doc, _this, "LfoAmount");
	m_outGainModel.saveSettings(doc, _this, "OutGain");
	m_pingPongModel.saveSettings(doc, _this, "PingPong");
	m_hpFreqModel.saveSettings(doc, _this, "HpFreq");
	m_lpFreqModel.saveSettings(doc, _this, "LpFreq");
	m_duckingModel.saveSettings(doc, _this, "Ducking");

	m_routingModeModel.saveSettings(doc, _this, "RoutingMode");
	m_charModeModel.saveSettings(doc, _this, "CharMode");
	m_syncEnabledModel.saveSettings(doc, _this, "SyncEnabled");
	m_syncDivLModel.saveSettings(doc, _this, "SyncDivL");
	m_syncDivRModel.saveSettings(doc, _this, "SyncDivR");
	m_delayTimeRModel.saveSettings(doc, _this, "DelayTimeR");
	m_delayTimeMsLModel.saveSettings(doc, _this, "DelayTimeMsL");
	m_delayTimeMsRModel.saveSettings(doc, _this, "DelayTimeMsR");
	m_modDepthModel.saveSettings(doc, _this, "ModDepth");
	m_modRateModel.saveSettings(doc, _this, "ModRateHz");
	m_driveModel.saveSettings(doc, _this, "Drive");
	m_widthModel.saveSettings(doc, _this, "Width");
}

void DelayControls::changeSampleRate()
{
	if (m_effect) { m_effect->changeSampleRate(); }
}

} // namespace lmms
