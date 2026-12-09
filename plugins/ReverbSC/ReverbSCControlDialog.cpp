/*
 * ReverbSCControlDialog.cpp - control dialog for ReverbSC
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


#include "ReverbSCControlDialog.h"

#include "embed.h"
#include "Knob.h"
#include "ReverbSCControls.h"

#include <QGridLayout>

namespace lmms::gui
{


ReverbSCControlDialog::ReverbSCControlDialog( ReverbSCControls* controls ) :
	EffectControlDialog( controls )
{
	setAutoFillBackground( true );
	QPalette pal;
	pal.setBrush( backgroundRole(), PLUGIN_NAME::getIconPixmap( "artwork" ) );
	setPalette( pal );

	auto knobLayout = new QGridLayout(this);
	knobLayout->setContentsMargins(12, 10, 12, 10);
	knobLayout->setHorizontalSpacing(14);
	knobLayout->setVerticalSpacing(10);
	setFixedSize(224, 126);

	auto inputGainKnob = new Knob(KnobType::Bright26, tr("Input"), this);
	inputGainKnob->setModel( &controls->m_inputGainModel );
	inputGainKnob->setHintText( tr( "Input gain:" ) , "dB" );

	auto sizeKnob = new Knob(KnobType::Bright26, tr("Size"), this);
	sizeKnob->setModel( &controls->m_sizeModel );
	sizeKnob->setHintText( tr( "Size:" ) , "" );

	auto colorKnob = new Knob(KnobType::Bright26, tr("Color"), this);
	colorKnob->setModel( &controls->m_colorModel );
	colorKnob->setHintText( tr( "Color:" ) , "" );

	auto outputGainKnob = new Knob(KnobType::Bright26, tr("Output"), this);
	outputGainKnob->setModel( &controls->m_outputGainModel );
	outputGainKnob->setHintText( tr( "Output gain:" ) , "dB" );

	auto preDelayKnob = new Knob(KnobType::Bright26, tr("Pre-Dly"), this);
	preDelayKnob->setModel( &controls->m_preDelayModel );
	preDelayKnob->setHintText( tr( "Pre-delay:" ) , " ms" );

	auto lowCutKnob = new Knob(KnobType::Bright26, tr("LowCut"), this);
	lowCutKnob->setModel( &controls->m_lowCutModel );
	lowCutKnob->setHintText( tr( "Low cut:" ) , " Hz" );

	auto widthKnob = new Knob(KnobType::Bright26, tr("Width"), this);
	widthKnob->setModel( &controls->m_widthModel );
	widthKnob->setHintText( tr( "Stereo width:" ) , "%" );

	auto duckKnob = new Knob(KnobType::Bright26, tr("Duck"), this);
	duckKnob->setModel( &controls->m_duckingModel );
	duckKnob->setHintText( tr( "Input ducking:" ) , "" );

	knobLayout->addWidget(inputGainKnob, 0, 0, Qt::AlignCenter);
	knobLayout->addWidget(sizeKnob, 0, 1, Qt::AlignCenter);
	knobLayout->addWidget(colorKnob, 0, 2, Qt::AlignCenter);
	knobLayout->addWidget(outputGainKnob, 0, 3, Qt::AlignCenter);

	knobLayout->addWidget(preDelayKnob, 1, 0, Qt::AlignCenter);
	knobLayout->addWidget(lowCutKnob, 1, 1, Qt::AlignCenter);
	knobLayout->addWidget(widthKnob, 1, 2, Qt::AlignCenter);
	knobLayout->addWidget(duckKnob, 1, 3, Qt::AlignCenter);
}


} // namespace lmms::gui
