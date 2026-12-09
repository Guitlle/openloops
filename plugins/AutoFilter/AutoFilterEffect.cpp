/*
 * AutoFilterEffect.cpp - RT-safe ZDF SVF Filter + LFO + Envelope Follower plugin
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

#include "AutoFilterEffect.h"

#include <algorithm>

#include "AudioEngine.h"
#include "Engine.h"
#include "embed.h"
#include "plugin_export.h"

namespace lmms
{

extern "C"
{

Plugin::Descriptor PLUGIN_EXPORT autofilter_plugin_descriptor = {
	LMMS_STRINGIFY(PLUGIN_NAME),
	"Auto Filter (ZDF SVF)",
	QT_TRANSLATE_NOOP("PluginBrowser",
		"Zero-delay feedback state-variable filter (LP/HP/BP/Notch 12/24 dB) with input drive, LFO, and envelope follower."),
	"OpenLoops Studio Contributors",
	0x0100,
	Plugin::Type::Effect,
	new PluginPixmapLoader("logo"),
	nullptr,
	nullptr
};

} // extern "C"

AutoFilterEffect::AutoFilterEffect(Model* parent, const Descriptor::SubPluginFeatures::Key* key)
	: Effect(&autofilter_plugin_descriptor, parent, key)
	, m_controls(this)
{
}

Effect::ProcessStatus AutoFilterEffect::processImpl(SampleFrame* buf, const f_cnt_t frames)
{
	if (!buf || frames <= 0)
	{
		return ProcessStatus::ContinueIfNotQuiet;
	}

	const double sr = Engine::audioEngine()
		? static_cast<double>(Engine::audioEngine()->outputSampleRate())
		: 44100.0;

	StereoAutoFilterDsp::Params p;
	p.type = static_cast<AutoFilterType>(std::clamp(m_controls.typeModel().value(), 0, 5));
	p.cutoffHz = m_controls.cutoffModel().value();
	p.resonance = m_controls.resonanceModel().value() * 0.01f;
	p.driveDb = m_controls.driveModel().value();
	p.lfoRateHz = m_controls.lfoRateModel().value();
	p.lfoDepth = m_controls.lfoDepthModel().value() * 0.01f;
	p.lfoShape = static_cast<AutoFilterLfoShape>(std::clamp(m_controls.lfoShapeModel().value(), 0, 3));
	p.envDepth = m_controls.envDepthModel().value() * 0.01f;

	m_dsp.processBlock(buf, static_cast<int>(frames), sr, p);
	return ProcessStatus::ContinueIfNotQuiet;
}

extern "C"
{

PLUGIN_EXPORT Plugin* lmms_plugin_main(Model* parent, void* data)
{
	return new AutoFilterEffect(
		parent,
		static_cast<const Plugin::Descriptor::SubPluginFeatures::Key*>(data));
}

} // extern "C"

} // namespace lmms
