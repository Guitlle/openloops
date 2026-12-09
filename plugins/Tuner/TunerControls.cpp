/*
 * TunerControls.cpp - Automatable controls for OpenLoops Chromatic Tuner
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

#include "TunerControls.h"

#include <QDomElement>

#include "TunerEffect.h"
#include "TunerView.h"

namespace lmms
{

TunerControls::TunerControls(TunerEffect* effect)
	: EffectControls(effect)
	, m_effect(effect)
	, m_referenceA4Model(440.0f, 415.0f, 466.0f, 0.5f, this, tr("Reference A4 (Hz)"))
	, m_gateDbModel(-45.0f, -60.0f, -12.0f, 1.0f, this, tr("Input Gate (dB)"))
	, m_muteOutputModel(false, this, tr("Mute While Tuning"))
{
	m_referenceA4Model.setCenterValue(440.0f);
}

void TunerControls::saveSettings(QDomDocument& doc, QDomElement& parent)
{
	m_referenceA4Model.saveSettings(doc, parent, "ref_a4");
	m_gateDbModel.saveSettings(doc, parent, "gate_db");
	m_muteOutputModel.saveSettings(doc, parent, "mute_out");
}

void TunerControls::loadSettings(const QDomElement& elem)
{
	m_referenceA4Model.loadSettings(elem, "ref_a4");
	m_gateDbModel.loadSettings(elem, "gate_db");
	m_muteOutputModel.loadSettings(elem, "mute_out");
}

gui::EffectControlDialog* TunerControls::createView()
{
	return new gui::TunerView(this);
}

} // namespace lmms
