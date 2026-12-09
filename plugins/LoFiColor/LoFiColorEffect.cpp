/*
 * LoFiColorEffect.cpp - Retro Texture / Lo-Fi Multi-FX Effect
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

#include "LoFiColorEffect.h"

#include "AudioEngine.h"
#include "Engine.h"
#include "embed.h"
#include "plugin_export.h"

namespace lmms
{

extern "C"
{

Plugin::Descriptor PLUGIN_EXPORT loficolor_plugin_descriptor = {
	LMMS_STRINGIFY(PLUGIN_NAME),
	"Lo-Fi Color (Tape / Vinyl / Crush)",
	QT_TRANSLATE_NOOP("PluginBrowser",
		"5-module retro colorizer combining tape wow/flutter wobble, signal-following vinyl/tape noise, bit & sample-rate crusher, analog drive, and vintage tone/space."),
	"OpenLoops Studio Contributors",
	0x0100,
	Plugin::Type::Effect,
	new PluginPixmapLoader("logo"),
	nullptr,
	nullptr
};

} // extern "C"

LoFiColorEffect::LoFiColorEffect(Model* parent, const Descriptor::SubPluginFeatures::Key* key)
	: Effect(&loficolor_plugin_descriptor, parent, key)
	, m_controls(this)
{
}

Effect::ProcessStatus LoFiColorEffect::processImpl(SampleFrame* buf, const f_cnt_t frames)
{
	if (!buf || frames <= 0)
	{
		return ProcessStatus::ContinueIfNotQuiet;
	}

	const float sr = Engine::audioEngine()
		? static_cast<float>(Engine::audioEngine()->outputSampleRate())
		: 44100.0f;

	m_dsp.processBlock(buf, static_cast<int>(frames), sr, m_controls.currentParams());
	return ProcessStatus::ContinueIfNotQuiet;
}

extern "C"
{

PLUGIN_EXPORT Plugin* lmms_plugin_main(Model* parent, void* data)
{
	return new LoFiColorEffect(
		parent,
		static_cast<const Plugin::Descriptor::SubPluginFeatures::Key*>(data));
}

} // extern "C"

} // namespace lmms
