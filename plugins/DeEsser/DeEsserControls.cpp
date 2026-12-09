/*
 * DeEsserControls.cpp - Automatable controls for OpenLoops De-Esser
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

#include "DeEsserControls.h"

#include <QDomElement>

#include "DeEsserEffect.h"
#include "DeEsserView.h"

namespace lmms
{

DeEsserControls::DeEsserControls(DeEsserEffect* effect)
	: EffectControls(effect)
	, m_effect(effect)
	, m_frequencyModel(6500.0f, 2000.0f, 12000.0f, 10.0f, this, tr("Frequency"))
	, m_bandwidthModel(2.0f, 0.7f, 6.0f, 0.05f, this, tr("Q / Width"))
	, m_thresholdModel(-24.0f, -60.0f, 0.0f, 0.5f, this, tr("Threshold"))
	, m_rangeModel(12.0f, 0.0f, 24.0f, 0.5f, this, tr("Max Range"))
	, m_releaseModel(45.0f, 10.0f, 250.0f, 1.0f, this, tr("Release"))
	, m_modeModel(this, tr("Mode"))
	, m_listenModel(false, this, tr("Listen Sibilance"))
{
	m_frequencyModel.setScaleLogarithmic(true);
	m_releaseModel.setScaleLogarithmic(true);

	m_modeModel.addItem(tr("Split Band (BP)"));
	m_modeModel.addItem(tr("Split High (HP)"));
	m_modeModel.addItem(tr("Wide Band"));
	m_modeModel.setValue(0);
}

void DeEsserControls::saveSettings(QDomDocument& doc, QDomElement& parent)
{
	m_frequencyModel.saveSettings(doc, parent, "frequency");
	m_bandwidthModel.saveSettings(doc, parent, "bandwidth");
	m_thresholdModel.saveSettings(doc, parent, "threshold");
	m_rangeModel.saveSettings(doc, parent, "range");
	m_releaseModel.saveSettings(doc, parent, "release");
	m_modeModel.saveSettings(doc, parent, "mode");
	m_listenModel.saveSettings(doc, parent, "listen");
}

void DeEsserControls::loadSettings(const QDomElement& elem)
{
	m_frequencyModel.loadSettings(elem, "frequency");
	m_bandwidthModel.loadSettings(elem, "bandwidth");
	m_thresholdModel.loadSettings(elem, "threshold");
	m_rangeModel.loadSettings(elem, "range");
	m_releaseModel.loadSettings(elem, "release");
	m_modeModel.loadSettings(elem, "mode");
	m_listenModel.loadSettings(elem, "listen");
}

gui::EffectControlDialog* DeEsserControls::createView()
{
	return new gui::DeEsserView(this);
}

} // namespace lmms
