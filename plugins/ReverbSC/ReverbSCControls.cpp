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
	m_modeModel( this, tr( "Reverb mode" ) ),
	m_inputGainModel( 0.0f, -60.0f, 15, 0.1f, this, tr( "Input gain" ) ),
	m_sizeModel( 0.89f, 0.0f, 1.0f, 0.01f, this, tr( "Size" ) ),
	m_colorModel( 10000.0f, 100.0f, 15000.0f, 0.1f, this, tr( "Color" ) ),
	m_outputGainModel( 0.0f, -60.0f, 15, 0.1f, this, tr( "Output gain" ) ),
	m_preDelayModel( 0.0f, 0.0f, 150.0f, 0.5f, this, tr( "Pre-delay" ) ),
	m_lowCutModel( 20.0f, 20.0f, 800.0f, 1.0f, this, tr( "Low cut" ) ),
	m_widthModel( 100.0f, 0.0f, 200.0f, 1.0f, this, tr( "Stereo width" ) ),
	m_duckingModel( 0.0f, 0.0f, 1.0f, 0.01f, this, tr( "Ducking" ) )
{
	m_modeModel.addItem( tr( "Classic FDN (Costello)" ) );
	m_modeModel.addItem( tr( "Galactic (Airwindows)" ) );
	m_modeModel.addItem( tr( "Plate A (Airwindows)" ) );
	m_modeModel.addItem( tr( "ClearCoat (Airwindows)" ) );
	m_modeModel.setValue( 0 );

	m_lowCutModel.setScaleLogarithmic( true );
	connect( Engine::audioEngine(), SIGNAL( sampleRateChanged() ), this, SLOT( changeSampleRate() ));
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
