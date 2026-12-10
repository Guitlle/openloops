/*
 * ReverbSCControls.cpp - controls for ReverbSC
 *
 * Copyright (c) 2017 Paul Batchelor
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



#include "ReverbSCControls.h"
#include "ReverbSC.h"
#include "Engine.h"

namespace lmms
{


ReverbSCControls::ReverbSCControls( ReverbSCEffect* effect ) :
	EffectControls( effect ),
	m_effect( effect ),
	m_presetModel( this, tr( "Preset" ) ),
	m_modeModel( this, tr( "Reverb mode" ) ),
	m_inputGainModel( 0.0f, -60.0f, 15, 0.1f, this, tr( "Input gain" ) ),
	m_sizeModel( 0.62f, 0.0f, 1.0f, 0.01f, this, tr( "Size" ) ),
	m_colorModel( 6500.0f, 100.0f, 15000.0f, 0.1f, this, tr( "Color" ) ),
	m_outputGainModel( 0.0f, -60.0f, 15, 0.1f, this, tr( "Output gain" ) ),
	m_preDelayModel( 15.0f, 0.0f, 150.0f, 0.5f, this, tr( "Pre-delay" ) ),
	m_lowCutModel( 180.0f, 20.0f, 800.0f, 1.0f, this, tr( "Low cut" ) ),
	m_widthModel( 115.0f, 0.0f, 200.0f, 1.0f, this, tr( "Stereo width" ) ),
	m_duckingModel( 0.0f, 0.0f, 1.0f, 0.01f, this, tr( "Ducking" ) )
{
	m_modeModel.addItem( tr( "Classic FDN (Costello)" ) );
	m_modeModel.addItem( tr( "Galactic (Airwindows)" ) );
	m_modeModel.addItem( tr( "Plate A (Airwindows)" ) );
	m_modeModel.addItem( tr( "ClearCoat (Airwindows)" ) );
	m_modeModel.setInitValue( static_cast<int>( ReverbMode::KPlateA ) );

	m_presetModel.addItem( tr( "Warm Plate (Default)" ) );
	m_presetModel.addItem( tr( "Tight Room" ) );
	m_presetModel.addItem( tr( "Vocal Plate" ) );
	m_presetModel.addItem( tr( "Bright Hall" ) );
	m_presetModel.addItem( tr( "Galactic Wash" ) );
	m_presetModel.addItem( tr( "Ducking Lead Verb" ) );
	m_presetModel.addItem( tr( "Classic Costello" ) );
	m_presetModel.addItem( tr( "Send Bus (100% Wet)" ) );
	m_presetModel.setInitValue( 0 );

	m_lowCutModel.setScaleLogarithmic( true );
	connect( Engine::audioEngine(), SIGNAL( sampleRateChanged() ), this, SLOT( changeSampleRate() ));
	connect( &m_presetModel, SIGNAL( dataChanged() ), this, SLOT( onPresetChanged() ) );
}

void ReverbSCControls::onPresetChanged()
{
	if (m_applyingPreset) { return; }
	applyPreset(m_presetModel.value());
}

void ReverbSCControls::applyPreset(int index)
{
	struct PresetSpec
	{
		ReverbMode mode;
		float size;
		float color;
		float preDelay;
		float lowCut;
		float width;
		float duck;
		float wet;
	};
	static constexpr PresetSpec kPresets[] = {
		{ ReverbMode::KPlateA,    0.62f, 6500.0f, 15.0f, 180.0f, 115.0f, 0.00f, 0.30f }, // Warm Plate
		{ ReverbMode::ClearCoat,  0.35f, 7500.0f,  8.0f, 220.0f, 100.0f, 0.00f, 0.24f }, // Tight Room
		{ ReverbMode::KPlateA,    0.70f, 5500.0f, 30.0f, 240.0f, 125.0f, 0.25f, 0.32f }, // Vocal Plate
		{ ReverbMode::ClearCoat,  0.78f, 9000.0f, 25.0f, 160.0f, 135.0f, 0.10f, 0.35f }, // Bright Hall
		{ ReverbMode::Galactic,   0.88f, 5000.0f, 35.0f, 200.0f, 150.0f, 0.20f, 0.45f }, // Galactic Wash
		{ ReverbMode::KPlateA,    0.75f, 6000.0f, 20.0f, 220.0f, 130.0f, 0.55f, 0.38f }, // Ducking Lead Verb
		{ ReverbMode::ClassicFDN, 0.80f, 5500.0f, 15.0f, 200.0f, 100.0f, 0.00f, 0.30f }, // Classic Costello
		{ ReverbMode::KPlateA,    0.72f, 6000.0f, 20.0f, 220.0f, 130.0f, 0.00f, 1.00f }, // Send Bus (100% Wet)
	};
	constexpr int kCount = static_cast<int>(sizeof(kPresets) / sizeof(kPresets[0]));
	if (index < 0 || index >= kCount) { return; }

	m_applyingPreset = true;
	const auto& p = kPresets[index];
	m_modeModel.setValue(static_cast<int>(p.mode));
	m_inputGainModel.setValue(0.0f);
	m_sizeModel.setValue(p.size);
	m_colorModel.setValue(p.color);
	m_outputGainModel.setValue(0.0f);
	m_preDelayModel.setValue(p.preDelay);
	m_lowCutModel.setValue(p.lowCut);
	m_widthModel.setValue(p.width);
	m_duckingModel.setValue(p.duck);
	if (m_effect)
	{
		m_effect->wetDryModel()->setValue(p.wet);
	}
	m_applyingPreset = false;
}

void ReverbSCControls::changeControl()
{
}

void ReverbSCControls::loadSettings( const QDomElement& _this )
{
	m_modeModel.loadSettings( _this, "mode" );
	m_inputGainModel.loadSettings( _this, "input_gain" );
	m_sizeModel.loadSettings( _this, "size" );
	m_colorModel.loadSettings( _this, "color" );
	m_outputGainModel.loadSettings( _this, "output_gain" );
	m_preDelayModel.loadSettings( _this, "pre_delay" );
	m_lowCutModel.loadSettings( _this, "low_cut" );
	m_widthModel.loadSettings( _this, "width" );
	m_duckingModel.loadSettings( _this, "ducking" );
}

void ReverbSCControls::saveSettings( QDomDocument& doc, QDomElement& _this )
{
	m_modeModel.saveSettings( doc, _this, "mode" );
	m_inputGainModel.saveSettings( doc, _this, "input_gain" ); 
	m_sizeModel.saveSettings( doc, _this, "size" ); 
	m_colorModel.saveSettings( doc, _this, "color" );
	m_outputGainModel.saveSettings( doc, _this, "output_gain" ); 
	m_preDelayModel.saveSettings( doc, _this, "pre_delay" );
	m_lowCutModel.saveSettings( doc, _this, "low_cut" );
	m_widthModel.saveSettings( doc, _this, "width" );
	m_duckingModel.saveSettings( doc, _this, "ducking" );
}

void ReverbSCControls::changeSampleRate()
{
	m_effect->changeSampleRate();
}


} // namespace lmms
