/*
 * delaycontrols.cpp - definition of DelayControls class.
 *
 * Copyright (c) 2014 David French <dave/dot/french3/at/googlemail/dot/com>
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public
 * License along with this program (see COPYING); if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 *
 */


#include "DelayControls.h"
#include "DelayEffect.h"
#include "Engine.h"

namespace lmms
{

DelayControls::DelayControls( DelayEffect* effect ):
	EffectControls( effect ),
	m_effect ( effect ),
	m_presetModel( this, tr("Preset") ),
	m_delayTimeModel(0.25f, 0.01f, 5.f, 0.0001f, 5000.f, this, tr("Delay samples")) ,
	m_feedbackModel(0.42f, 0.0f, 1.0f, 0.01f, this, tr("Feedback")),
	m_lfoTimeModel(2.f, 0.01f, 5.f, 0.0001f, 20000.f, this, tr("LFO frequency")),
	m_lfoAmountModel(0.f, 0.f, 0.5f, 0.0001f, 2000.f, this, tr("LFO amount")),
	m_outGainModel(0.f, -60.f, 20.f, 0.01f, this, tr("Output gain")),
	m_pingPongModel(true, this, tr("Ping-Pong")),
	m_hpFreqModel(220.f, 20.f, 2000.f, 1.f, this, tr("Feedback HP")),
	m_lpFreqModel(4800.f, 500.f, 20000.f, 1.f, this, tr("Feedback LP")),
	m_duckingModel(0.20f, 0.f, 1.f, 0.01f, this, tr("Ducking"))
{
	m_delayTimeModel.setSyncMode(TempoSyncKnobModel::SyncMode::EighthNote);

	m_presetModel.addItem(tr("Ping-Pong 1/8 (Default)"));
	m_presetModel.addItem(tr("Dotted 1/8 Lead"));
	m_presetModel.addItem(tr("Slapback (Vocal/Rock)"));
	m_presetModel.addItem(tr("Dub Tape Echo"));
	m_presetModel.addItem(tr("Psy 1/16 Stereo"));
	m_presetModel.addItem(tr("Send Bus (100% Wet)"));
	m_presetModel.setInitValue(0);

	m_hpFreqModel.setScaleLogarithmic(true);
	m_lpFreqModel.setScaleLogarithmic(true);
	connect( Engine::audioEngine(), SIGNAL( sampleRateChanged() ), this, SLOT( changeSampleRate() ) );
	connect( &m_presetModel, SIGNAL( dataChanged() ), this, SLOT( onPresetChanged() ) );
	m_outPeakL = 0.0;
	m_outPeakR = 0.0;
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
		TempoSyncKnobModel::SyncMode syncMode;
		float delaySec;
		float feedback;
		float lfoAmt;
		bool pingPong;
		float hpHz;
		float lpHz;
		float duck;
		float wet;
	};
	static constexpr PresetSpec kPresets[] = {
		{ TempoSyncKnobModel::SyncMode::EighthNote,    0.250f, 0.42f, 0.000f, true,  220.0f, 4800.0f, 0.20f, 0.32f }, // Ping-Pong 1/8
		{ TempoSyncKnobModel::SyncMode::None,          0.375f, 0.46f, 0.000f, true,  260.0f, 4200.0f, 0.35f, 0.34f }, // Dotted 1/8 Lead
		{ TempoSyncKnobModel::SyncMode::None,          0.095f, 0.12f, 0.000f, false, 200.0f, 5500.0f, 0.00f, 0.28f }, // Slapback
		{ TempoSyncKnobModel::SyncMode::QuarterNote,   0.500f, 0.62f, 0.002f, true,  300.0f, 2600.0f, 0.30f, 0.38f }, // Dub Tape Echo
		{ TempoSyncKnobModel::SyncMode::SixteenthNote, 0.125f, 0.48f, 0.000f, true,  320.0f, 6500.0f, 0.40f, 0.30f }, // Psy 1/16 Stereo
		{ TempoSyncKnobModel::SyncMode::EighthNote,    0.250f, 0.45f, 0.000f, true,  260.0f, 4500.0f, 0.00f, 1.00f }, // Send Bus (100% Wet)
	};
	constexpr int kCount = static_cast<int>(sizeof(kPresets) / sizeof(kPresets[0]));
	if (index < 0 || index >= kCount) { return; }

	m_applyingPreset = true;
	const auto& p = kPresets[index];
	m_delayTimeModel.setSyncMode(p.syncMode);
	if (p.syncMode == TempoSyncKnobModel::SyncMode::None)
	{
		m_delayTimeModel.setValue(p.delaySec);
	}
	m_feedbackModel.setValue(p.feedback);
	m_lfoTimeModel.setSyncMode(TempoSyncKnobModel::SyncMode::None);
	m_lfoTimeModel.setValue(2.8f); // ~0.36 Hz gentle tape wow period
	m_lfoAmountModel.setValue(p.lfoAmt);
	m_outGainModel.setValue(0.0f);
	m_pingPongModel.setValue(p.pingPong);
	m_hpFreqModel.setValue(p.hpHz);
	m_lpFreqModel.setValue(p.lpHz);
	m_duckingModel.setValue(p.duck);
	if (m_effect)
	{
		m_effect->wetDryModel()->setValue(p.wet);
	}
	m_applyingPreset = false;
}




void DelayControls::loadSettings( const QDomElement &_this )
{
	m_delayTimeModel.loadSettings(_this, "DelayTimeSamples" );
	m_feedbackModel.loadSettings( _this, "FeebackAmount" );
	m_lfoTimeModel.loadSettings( _this , "LfoFrequency");
	m_lfoAmountModel.loadSettings( _this, "LfoAmount");
	m_outGainModel.loadSettings( _this, "OutGain" );
	m_pingPongModel.loadSettings( _this, "PingPong" );
	m_hpFreqModel.loadSettings( _this, "HpFreq" );
	m_lpFreqModel.loadSettings( _this, "LpFreq" );
	m_duckingModel.loadSettings( _this, "Ducking" );
}




void DelayControls::saveSettings( QDomDocument& doc, QDomElement& _this )
{
	m_delayTimeModel.saveSettings( doc, _this, "DelayTimeSamples" );
	m_feedbackModel.saveSettings( doc, _this ,"FeebackAmount" );
	m_lfoTimeModel.saveSettings( doc, _this, "LfoFrequency" );
	m_lfoAmountModel.saveSettings( doc, _this ,"LfoAmount" );
	m_outGainModel.saveSettings( doc, _this, "OutGain" );
	m_pingPongModel.saveSettings( doc, _this, "PingPong" );
	m_hpFreqModel.saveSettings( doc, _this, "HpFreq" );
	m_lpFreqModel.saveSettings( doc, _this, "LpFreq" );
	m_duckingModel.saveSettings( doc, _this, "Ducking" );
}



void DelayControls::changeSampleRate()
{
	m_effect->changeSampleRate();
}


} // namespace lmms
