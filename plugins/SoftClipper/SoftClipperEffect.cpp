/*
 * SoftClipperEffect.cpp - Oversampled Soft/Hard Clipper & Saturator Effect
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

#include "SoftClipperEffect.h"

#include "AudioEngine.h"
#include "Engine.h"
#include "embed.h"
#include "plugin_export.h"

namespace lmms
{

extern "C"
{

Plugin::Descriptor PLUGIN_EXPORT softclipper_plugin_descriptor = {
	LMMS_STRINGIFY(PLUGIN_NAME),
	"Soft Clipper",
	QT_TRANSLATE_NOOP("PluginBrowser",
		"Oversampled 8-curve clipper & saturator (including Airwindows PurestDrive, Mackity & ClipOnly2, MIT) with live transfer curve and waveform monitor."),
	"OpenLoops Studio Contributors, Chris Johnson (Airwindows)",
	0x0100,
	Plugin::Type::Effect,
	new PluginPixmapLoader("logo"),
	nullptr,
	nullptr
};

} // extern "C"

SoftClipperEffect::SoftClipperEffect(Model* parent, const Descriptor::SubPluginFeatures::Key* key)
	: Effect(&softclipper_plugin_descriptor, parent, key)
	, m_controls(this)
{
}

Effect::ProcessStatus SoftClipperEffect::processImpl(SampleFrame* buf, const f_cnt_t frames)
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
	return new SoftClipperEffect(
		parent,
		static_cast<const Plugin::Descriptor::SubPluginFeatures::Key*>(data));
}

} // extern "C"

} // namespace lmms
