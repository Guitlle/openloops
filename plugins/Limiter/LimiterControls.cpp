/*
 * LimiterControls.cpp - Automatable models for True-Peak Limiter & LUFS Meter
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
	, m_gain(0.0f, 0.0f, 24.0f, 0.1f, this, tr("Gain"))
	, m_ceiling(-0.3f, -12.0f, 0.0f, 0.1f, this, tr("Ceiling"))
	, m_release(120.0f, 10.0f, 1000.0f, 5.0f, this, tr("Release"))
	, m_autoRelease(true, this, tr("Auto Release"))
	, m_truePeak(true, this, tr("True Peak (4x)"))
	, m_softClip(0.0f, 0.0f, 1.0f, 0.01f, this, tr("Soft Clip"))
{
	auto wire = [this](AutomatableModel& m) {
		connect(&m, &AutomatableModel::dataChanged, this, &LimiterControls::parametersChanged);
	};
	wire(m_gain);
	wire(m_ceiling);
	wire(m_release);
	wire(m_autoRelease);
	wire(m_truePeak);
	wire(m_softClip);
}

LimiterParams LimiterControls::currentParams() const noexcept
{
	LimiterParams p;
	p.gainDb = m_gain.value();
	p.ceilingDb = m_ceiling.value();
	p.releaseMs = m_release.value();
	p.autoRelease = m_autoRelease.value();
	p.truePeak = m_truePeak.value();
	p.softClip = m_softClip.value();
	return p;
}

void LimiterControls::saveSettings(QDomDocument& doc, QDomElement& parent)
{
	m_gain.saveSettings(doc, parent, QStringLiteral("gain"));
	m_ceiling.saveSettings(doc, parent, QStringLiteral("ceiling"));
	m_release.saveSettings(doc, parent, QStringLiteral("release"));
	m_autoRelease.saveSettings(doc, parent, QStringLiteral("auto_release"));
	m_truePeak.saveSettings(doc, parent, QStringLiteral("true_peak"));
	m_softClip.saveSettings(doc, parent, QStringLiteral("soft_clip"));
}

void LimiterControls::loadSettings(const QDomElement& parent)
{
	m_gain.loadSettings(parent, QStringLiteral("gain"));
	m_ceiling.loadSettings(parent, QStringLiteral("ceiling"));
	m_release.loadSettings(parent, QStringLiteral("release"));
	m_autoRelease.loadSettings(parent, QStringLiteral("auto_release"));
	m_truePeak.loadSettings(parent, QStringLiteral("true_peak"));
	m_softClip.loadSettings(parent, QStringLiteral("soft_clip"));
	emit parametersChanged();
}

gui::EffectControlDialog* LimiterControls::createView()
{
	return new gui::LimiterView(this);
}

} // namespace lmms
