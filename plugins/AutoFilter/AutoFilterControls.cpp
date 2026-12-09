/*
 * AutoFilterControls.cpp - Automatable models for AutoFilter plugin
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

#include "AutoFilterControls.h"

#include <QDomElement>

#include "AutoFilterEffect.h"
#include "AutoFilterView.h"

namespace lmms
{

AutoFilterControls::AutoFilterControls(AutoFilterEffect* effect)
	: EffectControls(effect)
	, m_effect(effect)
	, m_type(0, 0, 5, this, tr("Filter Type"))
	, m_cutoff(2000.0f, 20.0f, 20000.0f, 1.0f, this, tr("Cutoff"))
	, m_resonance(25.0f, 0.0f, 98.0f, 0.5f, this, tr("Resonance"))
	, m_drive(0.0f, 0.0f, 24.0f, 0.1f, this, tr("Drive"))
	, m_lfoRate(1.0f, 0.05f, 20.0f, 0.05f, this, tr("LFO Rate"))
	, m_lfoDepth(0.0f, -100.0f, 100.0f, 1.0f, this, tr("LFO Depth"))
	, m_lfoShape(0, 0, 3, this, tr("LFO Shape"))
	, m_envDepth(0.0f, -100.0f, 100.0f, 1.0f, this, tr("Env Depth"))
{
	m_cutoff.setScaleLogarithmic(true);
	m_lfoRate.setScaleLogarithmic(true);
	m_lfoDepth.setCenterValue(0.0f);
	m_envDepth.setCenterValue(0.0f);
}

void AutoFilterControls::saveSettings(QDomDocument& doc, QDomElement& parent)
{
	m_type.saveSettings(doc, parent, "type");
	m_cutoff.saveSettings(doc, parent, "cutoff");
	m_resonance.saveSettings(doc, parent, "resonance");
	m_drive.saveSettings(doc, parent, "drive");
	m_lfoRate.saveSettings(doc, parent, "lfo_rate");
	m_lfoDepth.saveSettings(doc, parent, "lfo_depth");
	m_lfoShape.saveSettings(doc, parent, "lfo_shape");
	m_envDepth.saveSettings(doc, parent, "env_depth");
}

void AutoFilterControls::loadSettings(const QDomElement& parent)
{
	m_type.loadSettings(parent, "type");
	m_cutoff.loadSettings(parent, "cutoff");
	m_resonance.loadSettings(parent, "resonance");
	m_drive.loadSettings(parent, "drive");
	m_lfoRate.loadSettings(parent, "lfo_rate");
	m_lfoDepth.loadSettings(parent, "lfo_depth");
	m_lfoShape.loadSettings(parent, "lfo_shape");
	m_envDepth.loadSettings(parent, "env_depth");
}

gui::EffectControlDialog* AutoFilterControls::createView()
{
	return new gui::AutoFilterView(this);
}

} // namespace lmms
