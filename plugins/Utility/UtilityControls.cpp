/*
 * UtilityControls.cpp - Automatable models for Utility (Stereo & Gain Tool)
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

#include "UtilityControls.h"

#include <QDomElement>

#include "UtilityEffect.h"
#include "UtilityView.h"

namespace lmms
{

UtilityControls::UtilityControls(UtilityEffect* effect)
	: EffectControls(effect)
	, m_effect(effect)
	, m_gain(0.0f, -60.0f, 24.0f, 0.1f, this, tr("Gain"))
	, m_balance(0.0f, -1.0f, 1.0f, 0.01f, this, tr("Balance"))
	, m_width(1.0f, 0.0f, 2.0f, 0.01f, this, tr("Stereo Width"))
	, m_bassMono(false, this, tr("Bass Mono"))
	, m_bassMonoFreq(120.0f, 20.0f, 300.0f, 1.0f, this, tr("Bass Mono Frequency"))
	, m_widener(0.0f, 0.0f, 1.0f, 0.01f, this, tr("Stereo Widener"))
	, m_invertL(false, this, tr("Invert Left"))
	, m_invertR(false, this, tr("Invert Right"))
	, m_swapLR(false, this, tr("Swap L/R"))
	, m_monoSum(false, this, tr("Mono"))
	, m_mute(false, this, tr("Mute"))
{
	auto wire = [this](AutomatableModel& m) {
		connect(&m, &AutomatableModel::dataChanged, this, &UtilityControls::parametersChanged);
	};
	wire(m_gain);
	wire(m_balance);
	wire(m_width);
	wire(m_bassMono);
	wire(m_bassMonoFreq);
	wire(m_widener);
	wire(m_invertL);
	wire(m_invertR);
	wire(m_swapLR);
	wire(m_monoSum);
	wire(m_mute);
}

UtilityParams UtilityControls::currentParams() const noexcept
{
	UtilityParams p;
	p.gainDb = m_gain.value();
	p.balance = m_balance.value();
	p.width = m_width.value();
	p.bassMono = m_bassMono.value();
	p.bassMonoFreqHz = m_bassMonoFreq.value();
	p.haasWidener = m_widener.value();
	p.invertL = m_invertL.value();
	p.invertR = m_invertR.value();
	p.swapLR = m_swapLR.value();
	p.monoSum = m_monoSum.value();
	p.mute = m_mute.value();
	return p;
}

void UtilityControls::saveSettings(QDomDocument& doc, QDomElement& parent)
{
	m_gain.saveSettings(doc, parent, QStringLiteral("gain"));
	m_balance.saveSettings(doc, parent, QStringLiteral("balance"));
	m_width.saveSettings(doc, parent, QStringLiteral("width"));
	m_bassMono.saveSettings(doc, parent, QStringLiteral("bass_mono"));
	m_bassMonoFreq.saveSettings(doc, parent, QStringLiteral("bass_mono_freq"));
	m_widener.saveSettings(doc, parent, QStringLiteral("widener"));
	m_invertL.saveSettings(doc, parent, QStringLiteral("invert_l"));
	m_invertR.saveSettings(doc, parent, QStringLiteral("invert_r"));
	m_swapLR.saveSettings(doc, parent, QStringLiteral("swap_lr"));
	m_monoSum.saveSettings(doc, parent, QStringLiteral("mono_sum"));
	m_mute.saveSettings(doc, parent, QStringLiteral("mute"));
}

void UtilityControls::loadSettings(const QDomElement& parent)
{
	m_gain.loadSettings(parent, QStringLiteral("gain"));
	m_balance.loadSettings(parent, QStringLiteral("balance"));
	m_width.loadSettings(parent, QStringLiteral("width"));
	m_bassMono.loadSettings(parent, QStringLiteral("bass_mono"));
	m_bassMonoFreq.loadSettings(parent, QStringLiteral("bass_mono_freq"));
	m_widener.loadSettings(parent, QStringLiteral("widener"));
	m_invertL.loadSettings(parent, QStringLiteral("invert_l"));
	m_invertR.loadSettings(parent, QStringLiteral("invert_r"));
	m_swapLR.loadSettings(parent, QStringLiteral("swap_lr"));
	m_monoSum.loadSettings(parent, QStringLiteral("mono_sum"));
	m_mute.loadSettings(parent, QStringLiteral("mute"));
	emit parametersChanged();
}

gui::EffectControlDialog* UtilityControls::createView()
{
	return new gui::UtilityView(this);
}

} // namespace lmms
