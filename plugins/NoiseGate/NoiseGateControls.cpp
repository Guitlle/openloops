/*
 * NoiseGateControls.cpp - Automatable controls for OpenLoops Noise Gate & Expander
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

#include "NoiseGateControls.h"

#include <QDomElement>

#include "NoiseGateEffect.h"
#include "NoiseGateView.h"

namespace lmms
{

NoiseGateControls::NoiseGateControls(NoiseGateEffect* effect)
	: EffectControls(effect)
	, m_effect(effect)
	, m_thresholdModel(-36.0f, -80.0f, 0.0f, 0.5f, this, tr("Threshold"))
	, m_hysteresisModel(4.0f, 0.0f, 12.0f, 0.2f, this, tr("Hysteresis"))
	, m_floorModel(-60.0f, -80.0f, 0.0f, 0.5f, this, tr("Floor"))
	, m_ratioModel(20.0f, 1.0f, 20.0f, 0.5f, this, tr("Ratio"))
	, m_attackModel(1.0f, 0.1f, 50.0f, 0.1f, this, tr("Attack"))
	, m_holdModel(40.0f, 0.0f, 500.0f, 1.0f, this, tr("Hold"))
	, m_releaseModel(120.0f, 10.0f, 1000.0f, 1.0f, this, tr("Release"))
	, m_scHpfModel(80.0f, 20.0f, 500.0f, 1.0f, this, tr("SC HPF"))
	, m_extSidechainModel(false, this, tr("External Sidechain (Aux 3/4)"))
{
	m_scHpfModel.setScaleLogarithmic(true);
	m_releaseModel.setScaleLogarithmic(true);
}

void NoiseGateControls::saveSettings(QDomDocument& doc, QDomElement& parent)
{
	m_thresholdModel.saveSettings(doc, parent, "threshold");
	m_hysteresisModel.saveSettings(doc, parent, "hysteresis");
	m_floorModel.saveSettings(doc, parent, "floor");
	m_ratioModel.saveSettings(doc, parent, "ratio");
	m_attackModel.saveSettings(doc, parent, "attack");
	m_holdModel.saveSettings(doc, parent, "hold");
	m_releaseModel.saveSettings(doc, parent, "release");
	m_scHpfModel.saveSettings(doc, parent, "sc_hpf");
	m_extSidechainModel.saveSettings(doc, parent, "ext_sidechain");
}

void NoiseGateControls::loadSettings(const QDomElement& elem)
{
	m_thresholdModel.loadSettings(elem, "threshold");
	m_hysteresisModel.loadSettings(elem, "hysteresis");
	m_floorModel.loadSettings(elem, "floor");
	m_ratioModel.loadSettings(elem, "ratio");
	m_attackModel.loadSettings(elem, "attack");
	m_holdModel.loadSettings(elem, "hold");
	m_releaseModel.loadSettings(elem, "release");
	m_scHpfModel.loadSettings(elem, "sc_hpf");
	m_extSidechainModel.loadSettings(elem, "ext_sidechain");
}

gui::EffectControlDialog* NoiseGateControls::createView()
{
	return new gui::NoiseGateView(this);
}

} // namespace lmms
