/*
 * ChorusFlangerEffect.cpp - RT-safe 3-in-1 Chorus, Flanger, and Phaser plugin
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

#include "ChorusFlangerEffect.h"

#include <algorithm>

#include "AudioEngine.h"
#include "Engine.h"
#include "embed.h"
#include "plugin_export.h"

namespace lmms
{

extern "C"
{

Plugin::Descriptor PLUGIN_EXPORT chorusflanger_plugin_descriptor = {
	LMMS_STRINGIFY(PLUGIN_NAME),
	"Chorus / Flanger / Phaser / Dimension",
	QT_TRANSLATE_NOOP("PluginBrowser",
		"4-in-1 stereo modulation suite: 3-voice ensemble chorus, resonant comb flanger, 6-stage allpass phaser, and 4-tap dimension expander."),
	"OpenLoops Studio Contributors",
	0x0100,
	Plugin::Type::Effect,
	new PluginPixmapLoader("logo"),
	nullptr,
	nullptr
};

} // extern "C"

ChorusFlangerEffect::ChorusFlangerEffect(Model* parent, const Descriptor::SubPluginFeatures::Key* key)
	: Effect(&chorusflanger_plugin_descriptor, parent, key)
	, m_controls(this)
{
}

Effect::ProcessStatus ChorusFlangerEffect::processImpl(SampleFrame* buf, const f_cnt_t frames)
{
	if (!buf || frames <= 0)
	{
		return ProcessStatus::ContinueIfNotQuiet;
	}

	const double sr = Engine::audioEngine()
		? static_cast<double>(Engine::audioEngine()->outputSampleRate())
		: 44100.0;

	StereoChorusFlangerDsp::Params p;
	p.mode = static_cast<ModulationMode>(std::clamp(m_controls.modeModel().value(), 0, 3));
	p.rateHz = m_controls.rateModel().value();
	p.depth = m_controls.depthModel().value() * 0.01f;
	p.feedback = m_controls.feedbackModel().value() * 0.01f;
	p.stereoSpreadDeg = m_controls.spreadModel().value();
	p.toneHz = m_controls.toneModel().value();
	p.mix = m_controls.mixModel().value() * 0.01f;

	m_dsp.processBlock(buf, static_cast<int>(frames), sr, p);
	return ProcessStatus::ContinueIfNotQuiet;
}

extern "C"
{

PLUGIN_EXPORT Plugin* lmms_plugin_main(Model* parent, void* data)
{
	return new ChorusFlangerEffect(
		parent,
		static_cast<const Plugin::Descriptor::SubPluginFeatures::Key*>(data));
}

} // extern "C"

} // namespace lmms
