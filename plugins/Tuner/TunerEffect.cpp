/*
 * TunerEffect.cpp - RT-safe Real-Time Chromatic Pitch Tuner plugin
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

#include "TunerEffect.h"

#include "AudioEngine.h"
#include "Engine.h"
#include "embed.h"
#include "plugin_export.h"

namespace lmms
{

extern "C"
{

Plugin::Descriptor PLUGIN_EXPORT tuner_plugin_descriptor =
{
	LMMS_STRINGIFY(PLUGIN_NAME),
	"Tuner",
	QT_TRANSLATE_NOOP("PluginBrowser", "Zero-latency real-time Chromatic Pitch Tuner (YIN) with A4 calibration and silent tuning mute"),
	"OpenLoops Studio Contributors",
	0x0100,
	Plugin::Type::Effect,
	new PluginPixmapLoader("logo"),
	nullptr,
	nullptr,
};

}

TunerEffect::TunerEffect(Model* parent, const Descriptor::SubPluginFeatures::Key* key)
	: Effect(&tuner_plugin_descriptor, parent, key)
	, m_controls(this)
{
}

Effect::ProcessStatus TunerEffect::processImpl(SampleFrame* buf, const f_cnt_t frames)
{
	StereoTunerDsp::Params p;
	p.referenceA4Hz = m_controls.referenceA4Model().value();
	p.gateDb = m_controls.gateDbModel().value();
	p.muteOutput = m_controls.muteOutputModel().value();

	m_dsp.processBlock(buf, static_cast<int>(frames),
		static_cast<double>(Engine::audioEngine()->outputSampleRate()), p);

	// Always continue running so silent tuning (Mute) does not trigger Effect auto-quit
	return ProcessStatus::Continue;
}

extern "C"
{

PLUGIN_EXPORT Plugin* lmms_plugin_main(Model* parent, void* data)
{
	return new TunerEffect(parent, static_cast<const Plugin::Descriptor::SubPluginFeatures::Key*>(data));
}

}

} // namespace lmms
