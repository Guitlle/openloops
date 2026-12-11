/*
 * GrooveShaperControls.cpp - Automatable models for GrooveShaper (Volume & Time Shaper)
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

#include "GrooveShaperControls.h"

#include <algorithm>
#include <QDomElement>

#include "GrooveShaperEffect.h"
#include "GrooveShaperView.h"

namespace lmms
{

GrooveShaperControls::GrooveShaperControls(GrooveShaperEffect* effect)
	: EffectControls(effect)
	, m_effect(effect)
	, m_rate(0, 0, 3, this, tr("Rate"))
	, m_timeMode(0, 0, 6, this, tr("Time Mode"))
	, m_volumeDepth(1.0f, 0.0f, 1.0f, 0.01f, this, tr("Volume Depth"))
	, m_timeMix(1.0f, 0.0f, 1.0f, 0.01f, this, tr("Time Mix"))
	, m_smoothMs(4.0f, 0.5f, 30.0f, 0.5f, this, tr("Smooth"))
	, m_sidechainTrigger(false, this, tr("Sidechain Trigger"))
	, m_timeStepMode(false, this, tr("Time Step Mode"))
{
	auto wire = [this](AutomatableModel& m) {
		connect(&m, &AutomatableModel::dataChanged, this, &GrooveShaperControls::parametersChanged);
	};
	wire(m_rate);
	wire(m_timeMode);
	wire(m_volumeDepth);
	wire(m_timeMix);
	wire(m_smoothMs);
	wire(m_sidechainTrigger);
	wire(m_timeStepMode);

	const auto defNodes = volumePresetNodes(VolumePreset::SidechainPump);
	for (int i = 0; i < GrooveShaperParams::kNumNodes; ++i)
	{
		m_nodes[static_cast<size_t>(i)] = std::make_unique<FloatModel>(
			defNodes[static_cast<size_t>(i)], 0.0f, 1.0f, 0.01f, this, tr("Node %1").arg(i + 1));
		wire(*m_nodes[static_cast<size_t>(i)]);
	}

	for (int i = 0; i < GrooveShaperParams::kNumTimeNodes; ++i)
	{
		m_timeNodes[static_cast<size_t>(i)] = std::make_unique<FloatModel>(
			0.0f, 0.0f, GrooveShaperParams::kMaxTimeDelayCycles, 0.01f, this, tr("Time Node %1").arg(i + 1));
		wire(*m_timeNodes[static_cast<size_t>(i)]);
	}
}

void GrooveShaperControls::applyVolumePreset(VolumePreset preset)
{
	const auto vals = volumePresetNodes(preset);
	for (int i = 0; i < GrooveShaperParams::kNumNodes; ++i)
	{
		m_nodes[static_cast<size_t>(i)]->setValue(vals[static_cast<size_t>(i)]);
	}
	emit parametersChanged();
}

void GrooveShaperControls::copyTimePresetToCustom(TimeShaperMode preset)
{
	if (preset != TimeShaperMode::Custom)
	{
		const auto vals = sampleTimePresetNodes(preset);
		for (int i = 0; i < GrooveShaperParams::kNumTimeNodes; ++i)
		{
			m_timeNodes[static_cast<size_t>(i)]->setValue(vals[static_cast<size_t>(i)]);
		}
		m_timeStepMode.setValue(preset == TimeShaperMode::Stutter8);
	}
	m_timeMode.setValue(static_cast<int>(TimeShaperMode::Custom));
	emit parametersChanged();
}

void GrooveShaperControls::resetCustomTimeNodes()
{
	for (int i = 0; i < GrooveShaperParams::kNumTimeNodes; ++i)
	{
		m_timeNodes[static_cast<size_t>(i)]->setValue(0.0f);
	}
	emit parametersChanged();
}

GrooveShaperParams GrooveShaperControls::currentParams() const noexcept
{
	GrooveShaperParams p;
	p.rate = static_cast<GrooveRate>(std::clamp(m_rate.value(), 0, 3));
	p.timeMode = static_cast<TimeShaperMode>(std::clamp(m_timeMode.value(), 0, 6));
	p.volumeDepth = m_volumeDepth.value();
	p.timeMix = m_timeMix.value();
	p.smoothMs = m_smoothMs.value();
	p.sidechainTrigger = m_sidechainTrigger.value();
	p.timeStepMode = m_timeStepMode.value();
	for (int i = 0; i < GrooveShaperParams::kNumNodes; ++i)
	{
		p.nodes[static_cast<size_t>(i)] = m_nodes[static_cast<size_t>(i)]->value();
	}
	for (int i = 0; i < GrooveShaperParams::kNumTimeNodes; ++i)
	{
		p.timeNodes[static_cast<size_t>(i)] = m_timeNodes[static_cast<size_t>(i)]->value();
	}
	return p;
}

void GrooveShaperControls::saveSettings(QDomDocument& doc, QDomElement& parent)
{
	m_rate.saveSettings(doc, parent, QStringLiteral("rate"));
	m_timeMode.saveSettings(doc, parent, QStringLiteral("time_mode"));
	m_volumeDepth.saveSettings(doc, parent, QStringLiteral("volume_depth"));
	m_timeMix.saveSettings(doc, parent, QStringLiteral("time_mix"));
	m_smoothMs.saveSettings(doc, parent, QStringLiteral("smooth_ms"));
	m_sidechainTrigger.saveSettings(doc, parent, QStringLiteral("sidechain_trigger"));
	m_timeStepMode.saveSettings(doc, parent, QStringLiteral("time_step_mode"));
	for (int i = 0; i < GrooveShaperParams::kNumNodes; ++i)
	{
		m_nodes[static_cast<size_t>(i)]->saveSettings(doc, parent, QStringLiteral("node%1").arg(i));
	}
	for (int i = 0; i < GrooveShaperParams::kNumTimeNodes; ++i)
	{
		m_timeNodes[static_cast<size_t>(i)]->saveSettings(doc, parent, QStringLiteral("time_node%1").arg(i));
	}
}

void GrooveShaperControls::loadSettings(const QDomElement& parent)
{
	m_rate.loadSettings(parent, QStringLiteral("rate"));
	m_timeMode.loadSettings(parent, QStringLiteral("time_mode"));
	m_volumeDepth.loadSettings(parent, QStringLiteral("volume_depth"));
	m_timeMix.loadSettings(parent, QStringLiteral("time_mix"));
	m_smoothMs.loadSettings(parent, QStringLiteral("smooth_ms"));
	m_sidechainTrigger.loadSettings(parent, QStringLiteral("sidechain_trigger"));
	if (parent.hasAttribute(QStringLiteral("time_step_mode")))
	{
		m_timeStepMode.loadSettings(parent, QStringLiteral("time_step_mode"));
	}
	else
	{
		m_timeStepMode.setValue(false);
	}
	for (int i = 0; i < GrooveShaperParams::kNumNodes; ++i)
	{
		m_nodes[static_cast<size_t>(i)]->loadSettings(parent, QStringLiteral("node%1").arg(i));
	}
	for (int i = 0; i < GrooveShaperParams::kNumTimeNodes; ++i)
	{
		const QString attr = QStringLiteral("time_node%1").arg(i);
		if (parent.hasAttribute(attr))
		{
			m_timeNodes[static_cast<size_t>(i)]->loadSettings(parent, attr);
		}
		else
		{
			m_timeNodes[static_cast<size_t>(i)]->setValue(0.0f);
		}
	}
	emit parametersChanged();
}

gui::EffectControlDialog* GrooveShaperControls::createView()
{
	return new gui::GrooveShaperView(this);
}

} // namespace lmms
