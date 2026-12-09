/*
 * LimiterControls.cpp - Automatable models for Unified True-Peak Limiter & LUFS Meter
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

#include <algorithm>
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
	, m_autoRelease(true, this, tr("Auto Release"))
	, m_truePeak(true, this, tr("True Peak (4x)"))
{
	auto wire = [this](AutomatableModel& m) {
		connect(&m, &AutomatableModel::dataChanged, this, &LimiterControls::parametersChanged);
	};
	wire(m_inputGain);
	wire(m_ceiling);
	wire(m_release);
	wire(m_lookahead);
	wire(m_mode);
	wire(m_autoRelease);
	wire(m_truePeak);
}

StereoLimiterDsp::Params LimiterControls::currentParams() const noexcept
{
	StereoLimiterDsp::Params p;
	p.inputGainDb = m_inputGain.value();
	p.ceilingDb = m_ceiling.value();
	p.releaseMs = m_release.value();
	p.lookaheadMs = m_lookahead.value();
	p.mode = static_cast<LimiterMode>(std::clamp(m_mode.value(), 0, 2));
	p.autoRelease = m_autoRelease.value();
	p.truePeak = m_truePeak.value();
	return p;
}

void LimiterControls::saveSettings(QDomDocument& doc, QDomElement& parent)
{
	m_inputGain.saveSettings(doc, parent, QStringLiteral("input_gain"));
	m_ceiling.saveSettings(doc, parent, QStringLiteral("ceiling"));
	m_release.saveSettings(doc, parent, QStringLiteral("release"));
	m_lookahead.saveSettings(doc, parent, QStringLiteral("lookahead"));
	m_mode.saveSettings(doc, parent, QStringLiteral("mode"));
	m_autoRelease.saveSettings(doc, parent, QStringLiteral("auto_release"));
	m_truePeak.saveSettings(doc, parent, QStringLiteral("true_peak"));
}

void LimiterControls::loadSettings(const QDomElement& parent)
{
	m_inputGain.loadSettings(parent, QStringLiteral("input_gain"));
	m_ceiling.loadSettings(parent, QStringLiteral("ceiling"));
	m_release.loadSettings(parent, QStringLiteral("release"));
	m_lookahead.loadSettings(parent, QStringLiteral("lookahead"));
	m_mode.loadSettings(parent, QStringLiteral("mode"));
	m_autoRelease.loadSettings(parent, QStringLiteral("auto_release"));
	m_truePeak.loadSettings(parent, QStringLiteral("true_peak"));
	emit parametersChanged();
}

gui::EffectControlDialog* LimiterControls::createView()
{
	return new gui::LimiterView(this);
}

} // namespace lmms
