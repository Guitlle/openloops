/*
 * Ps1SpuControls.cpp - Automatable controls & presets for PS1 SPU FX plugin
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

#include "Ps1SpuControls.h"

#include "Ps1SpuEffect.h"
#include "Ps1SpuView.h"

#include <QDomElement>

namespace lmms
{

Ps1SpuControls::Ps1SpuControls(Ps1SpuEffect* effect)
	: EffectControls(effect)
	, m_effect(effect)
	, m_clockHz(22050.0f, 8000.0f, 44100.0f, 50.0f, this, tr("SPU Clock"))
	, m_adpcmGrit(35.0f, 0.0f, 100.0f, 1.0f, this, tr("ADPCM Grit"))
	, m_spaceMode(2, 0, 5, this, tr("SPU Space Mode"))
	, m_spaceMix(28.0f, 0.0f, 100.0f, 1.0f, this, tr("Space Mix"))
	, m_spaceDecay(48.0f, 0.0f, 100.0f, 1.0f, this, tr("Space Decay"))
	, m_phaseWide(false, this, tr("Phase Wide"))
	, m_outputGain(0.0f, -12.0f, 12.0f, 0.1f, this, tr("Output Gain"))
{
	m_clockHz.setScaleLogarithmic(true);
}

void Ps1SpuControls::saveSettings(QDomDocument& doc, QDomElement& parent)
{
	m_clockHz.saveSettings(doc, parent, "clock_hz");
	m_adpcmGrit.saveSettings(doc, parent, "adpcm_grit");
	m_spaceMode.saveSettings(doc, parent, "space_mode");
	m_spaceMix.saveSettings(doc, parent, "space_mix");
	m_spaceDecay.saveSettings(doc, parent, "space_decay");
	m_phaseWide.saveSettings(doc, parent, "phase_wide");
	m_outputGain.saveSettings(doc, parent, "out_gain");
}

void Ps1SpuControls::loadSettings(const QDomElement& elem)
{
	m_clockHz.loadSettings(elem, "clock_hz");
	m_adpcmGrit.loadSettings(elem, "adpcm_grit");
	m_spaceMode.loadSettings(elem, "space_mode");
	m_spaceMix.loadSettings(elem, "space_mix");
	m_spaceDecay.loadSettings(elem, "space_decay");
	m_phaseWide.loadSettings(elem, "phase_wide");
	m_outputGain.loadSettings(elem, "out_gain");
}

gui::EffectControlDialog* Ps1SpuControls::createView()
{
	return new gui::Ps1SpuView(this);
}

QStringList Ps1SpuControls::presetNames()
{
	return {
		tr("Jungle Break Bus"),
		tr("90s Snare Studio"),
		tr("Wipeout Pad Hall"),
		tr("Silent Hill Fog"),
		tr("11 kHz Dusty Sampler"),
		tr("Dub SPU Delay")
	};
}

QStringList Ps1SpuControls::spaceModeNames()
{
	return {
		tr("Off"),
		tr("Room"),
		tr("Studio"),
		tr("Hall"),
		tr("Space Echo"),
		tr("Delay")
	};
}

void Ps1SpuControls::applyPreset(int presetIndex)
{
	switch (presetIndex)
	{
		case 0: // Jungle Break Bus
			m_clockHz.setValue(22050.0f);
			m_adpcmGrit.setValue(42.0f);
			m_spaceMode.setValue(1); // Room
			m_spaceMix.setValue(22.0f);
			m_spaceDecay.setValue(35.0f);
			m_phaseWide.setValue(false);
			m_outputGain.setValue(0.5f);
			break;
		case 1: // 90s Snare Studio
			m_clockHz.setValue(24000.0f);
			m_adpcmGrit.setValue(30.0f);
			m_spaceMode.setValue(2); // Studio
			m_spaceMix.setValue(36.0f);
			m_spaceDecay.setValue(52.0f);
			m_phaseWide.setValue(false);
			m_outputGain.setValue(0.0f);
			break;
		case 2: // Wipeout Pad Hall
			m_clockHz.setValue(22050.0f);
			m_adpcmGrit.setValue(20.0f);
			m_spaceMode.setValue(3); // Hall
			m_spaceMix.setValue(55.0f);
			m_spaceDecay.setValue(78.0f);
			m_phaseWide.setValue(true);
			m_outputGain.setValue(0.0f);
			break;
		case 3: // Silent Hill Fog
			m_clockHz.setValue(16000.0f);
			m_adpcmGrit.setValue(55.0f);
			m_spaceMode.setValue(4); // Space Echo
			m_spaceMix.setValue(68.0f);
			m_spaceDecay.setValue(88.0f);
			m_phaseWide.setValue(true);
			m_outputGain.setValue(0.0f);
			break;
		case 4: // 11 kHz Dusty Sampler
			m_clockHz.setValue(11025.0f);
			m_adpcmGrit.setValue(75.0f);
			m_spaceMode.setValue(0); // Off
			m_spaceMix.setValue(0.0f);
			m_spaceDecay.setValue(30.0f);
			m_phaseWide.setValue(false);
			m_outputGain.setValue(0.5f);
			break;
		case 5: // Dub SPU Delay
			m_clockHz.setValue(22050.0f);
			m_adpcmGrit.setValue(35.0f);
			m_spaceMode.setValue(5); // Delay
			m_spaceMix.setValue(45.0f);
			m_spaceDecay.setValue(70.0f);
			m_phaseWide.setValue(false);
			m_outputGain.setValue(0.0f);
			break;
		default:
			break;
	}
}

} // namespace lmms
