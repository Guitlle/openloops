/*
 * DeEsserEffect.cpp - RT-safe Vocal De-Esser plugin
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

#include "DeEsserEffect.h"

#include "AudioEngine.h"
#include "Engine.h"
#include "embed.h"
#include "plugin_export.h"

namespace lmms
{

extern "C"
{

Plugin::Descriptor PLUGIN_EXPORT deesser_plugin_descriptor =
{
	LMMS_STRINGIFY(PLUGIN_NAME),
	"De-Esser",
	QT_TRANSLATE_NOOP("PluginBrowser", "Zero-latency Split-Band & Wide-Band Vocal De-Esser with sibilance audition"),
	"OpenLoops Studio Contributors",
	0x0100,
	Plugin::Type::Effect,
	new PluginPixmapLoader("logo"),
	nullptr,
	nullptr,
};

}

DeEsserEffect::DeEsserEffect(Model* parent, const Descriptor::SubPluginFeatures::Key* key)
	: Effect(&deesser_plugin_descriptor, parent, key)
	, m_controls(this)
{
}

Effect::ProcessStatus DeEsserEffect::processImpl(SampleFrame* buf, const f_cnt_t frames)
{
	StereoDeEsserDsp::Params p;
	p.frequencyHz = m_controls.frequencyModel().value();
	p.bandwidthQ = m_controls.bandwidthModel().value();
	p.thresholdDb = m_controls.thresholdModel().value();
	p.maxRangeDb = m_controls.rangeModel().value();
	p.releaseMs = m_controls.releaseModel().value();
	p.mode = static_cast<DeEsserMode>(m_controls.modeModel().value());
	p.listen = m_controls.listenModel().value();
	p.mix = wetLevel();

	m_dsp.processBlock(buf, static_cast<int>(frames),
		static_cast<double>(Engine::audioEngine()->outputSampleRate()), p);

	return ProcessStatus::ContinueIfNotQuiet;
}

extern "C"
{

PLUGIN_EXPORT Plugin* lmms_plugin_main(Model* parent, void* data)
{
	return new DeEsserEffect(parent, static_cast<const Plugin::Descriptor::SubPluginFeatures::Key*>(data));
}

}

} // namespace lmms
