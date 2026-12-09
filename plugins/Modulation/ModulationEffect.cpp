/*
 * ModulationEffect.cpp - 4-in-1 Chorus, Dimension Expander, Flanger & Phaser Effect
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

#include "ModulationEffect.h"

#include "AudioEngine.h"
#include "Engine.h"
#include "embed.h"
#include "plugin_export.h"

namespace lmms
{

extern "C"
{

Plugin::Descriptor PLUGIN_EXPORT modulation_plugin_descriptor = {
	LMMS_STRINGIFY(PLUGIN_NAME),
	"Modulation (Chorus / Dimension / Flanger / Phaser)",
	QT_TRANSLATE_NOOP("PluginBrowser",
		"4-in-1 stereo modulation suite featuring vintage BBD chorus, 4-tap dimension expander, resonant flanger, and 6-stage phaser."),
	"OpenLoops Studio Contributors",
	0x0100,
	Plugin::Type::Effect,
	new PluginPixmapLoader("logo"),
	nullptr,
	nullptr
};

} // extern "C"

ModulationEffect::ModulationEffect(Model* parent, const Descriptor::SubPluginFeatures::Key* key)
	: Effect(&modulation_plugin_descriptor, parent, key)
	, m_controls(this)
{
}

Effect::ProcessStatus ModulationEffect::processImpl(SampleFrame* buf, const f_cnt_t frames)
{
	if (!buf || frames <= 0)
	{
		return ProcessStatus::ContinueIfNotQuiet;
	}

	const float sr = Engine::audioEngine()
		? static_cast<float>(Engine::audioEngine()->outputSampleRate())
		: 44100.0f;

	m_dsp.processBlock(buf, static_cast<int>(frames), m_controls.currentParams(), sr);
	return ProcessStatus::ContinueIfNotQuiet;
}

extern "C"
{

PLUGIN_EXPORT Plugin* lmms_plugin_main(Model* parent, void* data)
{
	return new ModulationEffect(
		parent,
		static_cast<const Plugin::Descriptor::SubPluginFeatures::Key*>(data));
}

} // extern "C"

} // namespace lmms
