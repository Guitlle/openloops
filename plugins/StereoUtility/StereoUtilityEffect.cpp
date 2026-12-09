/*
 * StereoUtilityEffect.cpp - RT-safe Gain, Pan, Width & Mono-Bass Utility plugin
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

#include "StereoUtilityEffect.h"

#include <algorithm>

#include "AudioEngine.h"
#include "Engine.h"
#include "embed.h"
#include "plugin_export.h"

namespace lmms
{

extern "C"
{

Plugin::Descriptor PLUGIN_EXPORT stereoutility_plugin_descriptor = {
	LMMS_STRINGIFY(PLUGIN_NAME),
	"Stereo & Gain Utility",
	QT_TRANSLATE_NOOP("PluginBrowser",
		"Precision gain, constant-power pan, stereo separation/width, mono-bass crossover, phase invert, L/R swap, and correlation meter."),
	"OpenLoops Studio Contributors",
	0x0100,
	Plugin::Type::Effect,
	new PluginPixmapLoader("logo"),
	nullptr,
	nullptr
};

} // extern "C"

StereoUtilityEffect::StereoUtilityEffect(Model* parent, const Descriptor::SubPluginFeatures::Key* key)
	: Effect(&stereoutility_plugin_descriptor, parent, key)
	, m_controls(this)
{
}

Effect::ProcessStatus StereoUtilityEffect::processImpl(SampleFrame* buf, const f_cnt_t frames)
{
	if (!buf || frames <= 0)
	{
		return ProcessStatus::ContinueIfNotQuiet;
	}

	const double sr = Engine::audioEngine()
		? static_cast<double>(Engine::audioEngine()->outputSampleRate())
		: 44100.0;

	StereoUtilityDsp::Params params;
	params.gainDb = m_controls.gainModel().value();
	params.pan = m_controls.panModel().value() * 0.01f;
	params.widthPercent = m_controls.widthModel().value();
	params.monoBassHz = m_controls.monoBassModel().value();
	params.widenerPercent = m_controls.widenerModel().value();
	params.invertLeft = m_controls.invertLeftModel().value();
	params.invertRight = m_controls.invertRightModel().value();
	params.swapLR = m_controls.swapLRModel().value();
	params.mute = m_controls.muteModel().value();
	params.listenMode = static_cast<StereoListenMode>(std::clamp(m_controls.listenModeModel().value(), 0, 3));

	m_dsp.processBlock(buf, static_cast<int>(frames), sr, params);
	return ProcessStatus::ContinueIfNotQuiet;
}

extern "C"
{

PLUGIN_EXPORT Plugin* lmms_plugin_main(Model* parent, void* data)
{
	return new StereoUtilityEffect(
		parent,
		static_cast<const Plugin::Descriptor::SubPluginFeatures::Key*>(data));
}

} // extern "C"

} // namespace lmms
