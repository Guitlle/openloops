/*
 * LimiterControls.cpp - Automatable parameters for Limiter / Soft Clipper plugin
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

#include "LimiterControls.h"

#include <QDomElement>

#include "LimiterEffect.h"
#include "LimiterView.h"

namespace lmms
{

LimiterControls::LimiterControls(LimiterEffect* effect)
	: EffectControls(effect)
	, m_effect(effect)
	, m_inputGain(0.0f, -12.0f, 24.0f, 0.1f, this, tr("Input Gain"))
	, m_ceiling(-0.3f, -24.0f, 0.0f, 0.1f, this, tr("Ceiling"))
	, m_release(80.0f, 5.0f, 1000.0f, 1.0f, this, tr("Release"))
	, m_lookahead(2.0f, 0.0f, 10.0f, 0.1f, this, tr("Lookahead"))
	, m_mode(0, 0, 2, this, tr("Mode"))
{
}

void LimiterControls::saveSettings(QDomDocument& doc, QDomElement& parent)
{
	m_inputGain.saveSettings(doc, parent, "input_gain");
	m_ceiling.saveSettings(doc, parent, "ceiling");
	m_release.saveSettings(doc, parent, "release");
	m_lookahead.saveSettings(doc, parent, "lookahead");
	m_mode.saveSettings(doc, parent, "mode");
}

void LimiterControls::loadSettings(const QDomElement& parent)
{
	m_inputGain.loadSettings(parent, "input_gain");
	m_ceiling.loadSettings(parent, "ceiling");
	m_release.loadSettings(parent, "release");
	m_lookahead.loadSettings(parent, "lookahead");
	m_mode.loadSettings(parent, "mode");
}

gui::EffectControlDialog* LimiterControls::createView()
{
	return new gui::LimiterView(this);
}

} // namespace lmms
