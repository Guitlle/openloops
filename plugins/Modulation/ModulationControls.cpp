/*
 * ModulationControls.cpp - Automatable models for 4-in-1 Modulation FX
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

#include "ModulationControls.h"

#include <algorithm>
#include <QDomElement>

#include "ModulationEffect.h"
#include "ModulationView.h"

namespace lmms
{

ModulationControls::ModulationControls(ModulationEffect* effect)
	: EffectControls(effect)
	, m_effect(effect)
	, m_mode(0, 0, 3, this, tr("Mode"))
	, m_rate(0.8f, 0.05f, 10.0f, 0.05f, this, tr("Rate"))
	, m_depth(0.55f, 0.0f, 1.0f, 0.01f, this, tr("Depth"))
	, m_feedback(0.25f, -0.90f, 0.90f, 0.01f, this, tr("Feedback / Size"))
	, m_stereoPhase(0.5f, 0.0f, 1.0f, 0.01f, this, tr("Stereo Spread"))
	, m_tone(12000.0f, 800.0f, 20000.0f, 10.0f, this, tr("Tone"))
	, m_mix(0.5f, 0.0f, 1.0f, 0.01f, this, tr("Mix"))
{
	auto wire = [this](AutomatableModel& m) {
		connect(&m, &AutomatableModel::dataChanged, this, &ModulationControls::parametersChanged);
	};
	wire(m_mode);
	wire(m_rate);
	wire(m_depth);
	wire(m_feedback);
	wire(m_stereoPhase);
	wire(m_tone);
	wire(m_mix);
}

ModulationParams ModulationControls::currentParams() const noexcept
{
	ModulationParams p;
	p.mode = static_cast<ModulationMode>(std::clamp(m_mode.value(), 0, 3));
	p.rateHz = m_rate.value();
	p.depth = m_depth.value();
	p.feedback = m_feedback.value();
	p.stereoPhase = m_stereoPhase.value();
	p.toneHz = m_tone.value();
	p.mix = m_mix.value();
	return p;
}

void ModulationControls::saveSettings(QDomDocument& doc, QDomElement& parent)
{
	m_mode.saveSettings(doc, parent, QStringLiteral("mode"));
	m_rate.saveSettings(doc, parent, QStringLiteral("rate"));
	m_depth.saveSettings(doc, parent, QStringLiteral("depth"));
	m_feedback.saveSettings(doc, parent, QStringLiteral("feedback"));
	m_stereoPhase.saveSettings(doc, parent, QStringLiteral("stereo_phase"));
	m_tone.saveSettings(doc, parent, QStringLiteral("tone"));
	m_mix.saveSettings(doc, parent, QStringLiteral("mix"));
}

void ModulationControls::loadSettings(const QDomElement& parent)
{
	m_mode.loadSettings(parent, QStringLiteral("mode"));
	m_rate.loadSettings(parent, QStringLiteral("rate"));
	m_depth.loadSettings(parent, QStringLiteral("depth"));
	m_feedback.loadSettings(parent, QStringLiteral("feedback"));
	m_stereoPhase.loadSettings(parent, QStringLiteral("stereo_phase"));
	m_tone.loadSettings(parent, QStringLiteral("tone"));
	m_mix.loadSettings(parent, QStringLiteral("mix"));
	emit parametersChanged();
}

gui::EffectControlDialog* ModulationControls::createView()
{
	return new gui::ModulationView(this);
}

} // namespace lmms
