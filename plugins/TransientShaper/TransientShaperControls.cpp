/*
 * TransientShaperControls.cpp - Automatable controls for OpenLoops Transient Shaper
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

#include "TransientShaperControls.h"

#include <QDomElement>

#include "TransientShaperEffect.h"
#include "TransientShaperView.h"

namespace lmms
{

TransientShaperControls::TransientShaperControls(TransientShaperEffect* effect)
	: EffectControls(effect)
	, m_effect(effect)
	, m_attackModel(0.0f, -100.0f, 100.0f, 1.0f, this, tr("Attack"))
	, m_sustainModel(0.0f, -100.0f, 100.0f, 1.0f, this, tr("Sustain"))
	, m_speedModel(12.0f, 2.0f, 40.0f, 0.5f, this, tr("Attack Speed"))
	, m_releaseModel(160.0f, 30.0f, 500.0f, 1.0f, this, tr("Release"))
	, m_outputGainModel(0.0f, -12.0f, 12.0f, 0.1f, this, tr("Output Gain"))
	, m_softClipModel(true, this, tr("Soft Clip"))
{
	m_attackModel.setCenterValue(0.0f);
	m_sustainModel.setCenterValue(0.0f);
	m_outputGainModel.setCenterValue(0.0f);
}

void TransientShaperControls::saveSettings(QDomDocument& doc, QDomElement& parent)
{
	m_attackModel.saveSettings(doc, parent, "attack");
	m_sustainModel.saveSettings(doc, parent, "sustain");
	m_speedModel.saveSettings(doc, parent, "speed");
	m_releaseModel.saveSettings(doc, parent, "release");
	m_outputGainModel.saveSettings(doc, parent, "output_gain");
	m_softClipModel.saveSettings(doc, parent, "soft_clip");
}

void TransientShaperControls::loadSettings(const QDomElement& elem)
{
	m_attackModel.loadSettings(elem, "attack");
	m_sustainModel.loadSettings(elem, "sustain");
	m_speedModel.loadSettings(elem, "speed");
	m_releaseModel.loadSettings(elem, "release");
	m_outputGainModel.loadSettings(elem, "output_gain");
	m_softClipModel.loadSettings(elem, "soft_clip");
}

gui::EffectControlDialog* TransientShaperControls::createView()
{
	return new gui::TransientShaperView(this);
}

} // namespace lmms
