/*
 * SoftClipperControls.cpp - Automatable models for Soft Clipper & Saturator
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

#include "SoftClipperControls.h"

#include <algorithm>
#include <QDomElement>

#include "SoftClipperEffect.h"
#include "SoftClipperView.h"

namespace lmms
{

SoftClipperControls::SoftClipperControls(SoftClipperEffect* effect)
	: EffectControls(effect)
	, m_effect(effect)
	, m_drive(0.0f, -12.0f, 24.0f, 0.1f, this, tr("Drive"))
	, m_ceiling(-0.1f, -24.0f, 0.0f, 0.1f, this, tr("Ceiling"))
	, m_curve(0, 0, kClipCurveMaxIndex, this, tr("Curve"))
	, m_knee(0.5f, 0.0f, 1.0f, 0.01f, this, tr("Knee"))
	, m_oversample(1, 0, 3, this, tr("Oversampling"))
	, m_outputGain(0.0f, -24.0f, 12.0f, 0.1f, this, tr("Output Gain"))
	, m_autoGain(false, this, tr("Auto Gain"))
	, m_mix(1.0f, 0.0f, 1.0f, 0.01f, this, tr("Mix"))
{
	auto wire = [this](AutomatableModel& m) {
		connect(&m, &AutomatableModel::dataChanged, this, &SoftClipperControls::parametersChanged);
	};
	wire(m_drive);
	wire(m_ceiling);
	wire(m_curve);
	wire(m_knee);
	wire(m_oversample);
	wire(m_outputGain);
	wire(m_autoGain);
	wire(m_mix);
}

SoftClipperParams SoftClipperControls::currentParams() const noexcept
{
	SoftClipperParams p;
	p.driveDb = m_drive.value();
	p.ceilingDb = m_ceiling.value();
	p.curve = static_cast<ClipCurve>(std::clamp(m_curve.value(), 0, kClipCurveMaxIndex));
	p.knee = m_knee.value();
	p.oversampleStages = std::clamp(m_oversample.value(), 0, SoftClipperDsp::kMaxOsStages);
	p.outputGainDb = m_outputGain.value();
	p.autoGain = m_autoGain.value();
	p.mix = m_mix.value();
	return p;
}

void SoftClipperControls::saveSettings(QDomDocument& doc, QDomElement& parent)
{
	m_drive.saveSettings(doc, parent, QStringLiteral("drive"));
	m_ceiling.saveSettings(doc, parent, QStringLiteral("ceiling"));
	m_curve.saveSettings(doc, parent, QStringLiteral("curve"));
	m_knee.saveSettings(doc, parent, QStringLiteral("knee"));
	m_oversample.saveSettings(doc, parent, QStringLiteral("oversample"));
	m_outputGain.saveSettings(doc, parent, QStringLiteral("output_gain"));
	m_autoGain.saveSettings(doc, parent, QStringLiteral("auto_gain"));
	m_mix.saveSettings(doc, parent, QStringLiteral("mix"));
}

void SoftClipperControls::loadSettings(const QDomElement& parent)
{
	m_drive.loadSettings(parent, QStringLiteral("drive"));
	m_ceiling.loadSettings(parent, QStringLiteral("ceiling"));
	m_curve.loadSettings(parent, QStringLiteral("curve"));
	m_knee.loadSettings(parent, QStringLiteral("knee"));
	m_oversample.loadSettings(parent, QStringLiteral("oversample"));
	m_outputGain.loadSettings(parent, QStringLiteral("output_gain"));
	m_autoGain.loadSettings(parent, QStringLiteral("auto_gain"));
	m_mix.loadSettings(parent, QStringLiteral("mix"));
	emit parametersChanged();
}

gui::EffectControlDialog* SoftClipperControls::createView()
{
	return new gui::SoftClipperView(this);
}

} // namespace lmms
