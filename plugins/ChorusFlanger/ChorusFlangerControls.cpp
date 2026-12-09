/*
 * ChorusFlangerControls.cpp - Automatable models for Chorus / Flanger / Phaser plugin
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

#include "ChorusFlangerControls.h"

#include <QDomElement>

#include "ChorusFlangerEffect.h"
#include "ChorusFlangerView.h"

namespace lmms
{

ChorusFlangerControls::ChorusFlangerControls(ChorusFlangerEffect* effect)
	: EffectControls(effect)
	, m_effect(effect)
	, m_mode(0, 0, 3, this, tr("Mode"))
	, m_rate(0.6f, 0.05f, 10.0f, 0.05f, this, tr("Rate"))
	, m_depth(55.0f, 0.0f, 100.0f, 1.0f, this, tr("Depth"))
	, m_feedback(25.0f, -95.0f, 95.0f, 1.0f, this, tr("Feedback / Size"))
	, m_spread(90.0f, 0.0f, 180.0f, 1.0f, this, tr("Stereo Spread"))
	, m_tone(16000.0f, 800.0f, 20000.0f, 10.0f, this, tr("Tone"))
	, m_mix(50.0f, 0.0f, 100.0f, 1.0f, this, tr("Mix"))
{
	m_rate.setScaleLogarithmic(true);
	m_tone.setScaleLogarithmic(true);
	m_feedback.setCenterValue(0.0f);
}

void ChorusFlangerControls::saveSettings(QDomDocument& doc, QDomElement& parent)
{
	m_mode.saveSettings(doc, parent, "mode");
	m_rate.saveSettings(doc, parent, "rate");
	m_depth.saveSettings(doc, parent, "depth");
	m_feedback.saveSettings(doc, parent, "feedback");
	m_spread.saveSettings(doc, parent, "spread");
	m_tone.saveSettings(doc, parent, "tone");
	m_mix.saveSettings(doc, parent, "mix");
}

void ChorusFlangerControls::loadSettings(const QDomElement& parent)
{
	m_mode.loadSettings(parent, "mode");
	m_rate.loadSettings(parent, "rate");
	m_depth.loadSettings(parent, "depth");
	m_feedback.loadSettings(parent, "feedback");
	m_spread.loadSettings(parent, "spread");
	m_tone.loadSettings(parent, "tone");
	m_mix.loadSettings(parent, "mix");
}

gui::EffectControlDialog* ChorusFlangerControls::createView()
{
	return new gui::ChorusFlangerView(this);
}

} // namespace lmms
