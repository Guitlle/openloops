/*
 * LoFiColorControls.cpp - Automatable models for LoFiColor Retro Texture FX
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

#include "LoFiColorControls.h"

#include <QDomElement>

#include "LoFiColorEffect.h"
#include "LoFiColorView.h"

namespace lmms
{

LoFiColorControls::LoFiColorControls(LoFiColorEffect* effect)
	: EffectControls(effect)
	, m_effect(effect)
	, m_wobbleAmount(0.25f, 0.0f, 1.0f, 0.01f, this, tr("Wobble"))
	, m_wobbleRate(1.4f, 0.2f, 8.0f, 0.1f, this, tr("Wobble Rate"))
	, m_flutter(0.20f, 0.0f, 1.0f, 0.01f, this, tr("Flutter"))
	, m_noiseAmount(0.18f, 0.0f, 1.0f, 0.01f, this, tr("Vinyl / Tape Noise"))
	, m_noiseFollow(true, this, tr("Noise Follow"))
	, m_bitDepth(16.0f, 2.0f, 16.0f, 0.5f, this, tr("Bit Depth"))
	, m_downsample(1.0f, 1.0f, 32.0f, 0.5f, this, tr("Downsample"))
	, m_drive(0.20f, 0.0f, 1.0f, 0.01f, this, tr("Drive"))
	, m_hpFreq(40.0f, 20.0f, 2000.0f, 5.0f, this, tr("High-Pass"))
	, m_lpFreq(14000.0f, 800.0f, 20000.0f, 50.0f, this, tr("Low-Pass"))
	, m_space(0.15f, 0.0f, 1.0f, 0.01f, this, tr("Space"))
	, m_mix(1.0f, 0.0f, 1.0f, 0.01f, this, tr("Mix"))
	, m_outputGain(0.0f, -18.0f, 12.0f, 0.1f, this, tr("Output Gain"))
{
	auto wire = [this](AutomatableModel& m) {
		connect(&m, &AutomatableModel::dataChanged, this, &LoFiColorControls::parametersChanged);
	};
	wire(m_wobbleAmount); wire(m_wobbleRate); wire(m_flutter);
	wire(m_noiseAmount); wire(m_noiseFollow);
	wire(m_bitDepth); wire(m_downsample);
	wire(m_drive); wire(m_hpFreq); wire(m_lpFreq); wire(m_space);
	wire(m_mix); wire(m_outputGain);
}

void LoFiColorControls::applyPreset(LoFiPreset preset)
{
	const LoFiColorParams p = loFiPresetParams(preset);
	m_wobbleAmount.setValue(p.wobbleAmount);
	m_wobbleRate.setValue(p.wobbleRateHz);
	m_flutter.setValue(p.flutterAmount);
	m_noiseAmount.setValue(p.noiseAmount);
	m_noiseFollow.setValue(p.noiseFollow);
	m_bitDepth.setValue(p.bitDepth);
	m_downsample.setValue(p.downsample);
	m_drive.setValue(p.drive);
	m_hpFreq.setValue(p.hpFreqHz);
	m_lpFreq.setValue(p.lpFreqHz);
	m_space.setValue(p.space);
	emit parametersChanged();
}

LoFiColorParams LoFiColorControls::currentParams() const noexcept
{
	LoFiColorParams p;
	p.wobbleAmount = m_wobbleAmount.value();
	p.wobbleRateHz = m_wobbleRate.value();
	p.flutterAmount = m_flutter.value();
	p.noiseAmount = m_noiseAmount.value();
	p.noiseFollow = m_noiseFollow.value();
	p.bitDepth = m_bitDepth.value();
	p.downsample = m_downsample.value();
	p.drive = m_drive.value();
	p.hpFreqHz = m_hpFreq.value();
	p.lpFreqHz = m_lpFreq.value();
	p.space = m_space.value();
	p.mix = m_mix.value();
	p.outputGainDb = m_outputGain.value();
	return p;
}

void LoFiColorControls::saveSettings(QDomDocument& doc, QDomElement& parent)
{
	m_wobbleAmount.saveSettings(doc, parent, QStringLiteral("wobble"));
	m_wobbleRate.saveSettings(doc, parent, QStringLiteral("wobble_rate"));
	m_flutter.saveSettings(doc, parent, QStringLiteral("flutter"));
	m_noiseAmount.saveSettings(doc, parent, QStringLiteral("noise"));
	m_noiseFollow.saveSettings(doc, parent, QStringLiteral("noise_follow"));
	m_bitDepth.saveSettings(doc, parent, QStringLiteral("bit_depth"));
	m_downsample.saveSettings(doc, parent, QStringLiteral("downsample"));
	m_drive.saveSettings(doc, parent, QStringLiteral("drive"));
	m_hpFreq.saveSettings(doc, parent, QStringLiteral("hp_freq"));
	m_lpFreq.saveSettings(doc, parent, QStringLiteral("lp_freq"));
	m_space.saveSettings(doc, parent, QStringLiteral("space"));
	m_mix.saveSettings(doc, parent, QStringLiteral("mix"));
	m_outputGain.saveSettings(doc, parent, QStringLiteral("out_gain"));
}

void LoFiColorControls::loadSettings(const QDomElement& parent)
{
	m_wobbleAmount.loadSettings(parent, QStringLiteral("wobble"));
	m_wobbleRate.loadSettings(parent, QStringLiteral("wobble_rate"));
	m_flutter.loadSettings(parent, QStringLiteral("flutter"));
	m_noiseAmount.loadSettings(parent, QStringLiteral("noise"));
	m_noiseFollow.loadSettings(parent, QStringLiteral("noise_follow"));
	m_bitDepth.loadSettings(parent, QStringLiteral("bit_depth"));
	m_downsample.loadSettings(parent, QStringLiteral("downsample"));
	m_drive.loadSettings(parent, QStringLiteral("drive"));
	m_hpFreq.loadSettings(parent, QStringLiteral("hp_freq"));
	m_lpFreq.loadSettings(parent, QStringLiteral("lp_freq"));
	m_space.loadSettings(parent, QStringLiteral("space"));
	m_mix.loadSettings(parent, QStringLiteral("mix"));
	m_outputGain.loadSettings(parent, QStringLiteral("out_gain"));
	emit parametersChanged();
}

gui::EffectControlDialog* LoFiColorControls::createView()
{
	return new gui::LoFiColorView(this);
}

} // namespace lmms
