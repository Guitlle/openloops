/*
 * StereoUtilityControls.cpp - Automatable models for Stereo Utility plugin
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

#include "StereoUtilityControls.h"

#include <QDomElement>

#include "StereoUtilityEffect.h"
#include "StereoUtilityView.h"

namespace lmms
{

StereoUtilityControls::StereoUtilityControls(StereoUtilityEffect* effect)
	: EffectControls(effect)
	, m_effect(effect)
	, m_gain(0.0f, -60.0f, 24.0f, 0.1f, this, tr("Gain"))
	, m_pan(0.0f, -100.0f, 100.0f, 1.0f, this, tr("Pan"))
	, m_width(100.0f, 0.0f, 200.0f, 1.0f, this, tr("Stereo Width"))
	, m_monoBass(0.0f, 0.0f, 500.0f, 1.0f, this, tr("Mono Bass"))
	, m_widener(0.0f, 0.0f, 100.0f, 1.0f, this, tr("Stereo Widener"))
	, m_invertLeft(false, this, tr("Invert L"))
	, m_invertRight(false, this, tr("Invert R"))
	, m_swapLR(false, this, tr("Swap L/R"))
	, m_mute(false, this, tr("Mute"))
	, m_listenMode(0, 0, 3, this, tr("Listen Mode"))
{
	m_pan.setCenterValue(0.0f);
	m_width.setCenterValue(100.0f);
}

void StereoUtilityControls::saveSettings(QDomDocument& doc, QDomElement& parent)
{
	m_gain.saveSettings(doc, parent, "gain");
	m_pan.saveSettings(doc, parent, "pan");
	m_width.saveSettings(doc, parent, "width");
	m_monoBass.saveSettings(doc, parent, "mono_bass");
	m_widener.saveSettings(doc, parent, "widener");
	m_invertLeft.saveSettings(doc, parent, "invert_l");
	m_invertRight.saveSettings(doc, parent, "invert_r");
	m_swapLR.saveSettings(doc, parent, "swap_lr");
	m_mute.saveSettings(doc, parent, "mute");
	m_listenMode.saveSettings(doc, parent, "listen_mode");
}

void StereoUtilityControls::loadSettings(const QDomElement& parent)
{
	m_gain.loadSettings(parent, "gain");
	m_pan.loadSettings(parent, "pan");
	m_width.loadSettings(parent, "width");
	m_monoBass.loadSettings(parent, "mono_bass");
	m_widener.loadSettings(parent, "widener");
	m_invertLeft.loadSettings(parent, "invert_l");
	m_invertRight.loadSettings(parent, "invert_r");
	m_swapLR.loadSettings(parent, "swap_lr");
	m_mute.loadSettings(parent, "mute");
	m_listenMode.loadSettings(parent, "listen_mode");
}

gui::EffectControlDialog* StereoUtilityControls::createView()
{
	return new gui::StereoUtilityView(this);
}

} // namespace lmms
