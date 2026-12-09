/*
 * TransientShaperEffect.cpp - RT-safe Dual-Envelope Transient Processor plugin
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

#include "TransientShaperEffect.h"

#include "AudioEngine.h"
#include "Engine.h"
#include "embed.h"
#include "plugin_export.h"

namespace lmms
{

extern "C"
{

Plugin::Descriptor PLUGIN_EXPORT transientshaper_plugin_descriptor =
{
	LMMS_STRINGIFY(PLUGIN_NAME),
	"Transient Shaper",
	QT_TRANSLATE_NOOP("PluginBrowser", "Dual-envelope Attack & Sustain Transient Processor with soft-clip safety"),
	"OpenLoops Studio Contributors",
	0x0100,
	Plugin::Type::Effect,
	new PluginPixmapLoader("logo"),
	nullptr,
	nullptr,
};

}

TransientShaperEffect::TransientShaperEffect(Model* parent, const Descriptor::SubPluginFeatures::Key* key)
	: Effect(&transientshaper_plugin_descriptor, parent, key)
	, m_controls(this)
{
}

Effect::ProcessStatus TransientShaperEffect::processImpl(SampleFrame* buf, const f_cnt_t frames)
{
	StereoTransientShaperDsp::Params p;
	p.attackPct = m_controls.attackModel().value();
	p.sustainPct = m_controls.sustainModel().value();
	p.speedMs = m_controls.speedModel().value();
	p.releaseMs = m_controls.releaseModel().value();
	p.outputGainDb = m_controls.outputGainModel().value();
	p.softClip = m_controls.softClipModel().value();
	p.mix = wetLevel();

	m_dsp.processBlock(buf, static_cast<int>(frames),
		static_cast<double>(Engine::audioEngine()->outputSampleRate()), p);

	return ProcessStatus::ContinueIfNotQuiet;
}

extern "C"
{

PLUGIN_EXPORT Plugin* lmms_plugin_main(Model* parent, void* data)
{
	return new TransientShaperEffect(parent, static_cast<const Plugin::Descriptor::SubPluginFeatures::Key*>(data));
}

}

} // namespace lmms
