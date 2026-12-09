/*
 * LimiterEffect.cpp - RT-safe Brickwall Limiter & Soft Clipper effect plugin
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

#include "LimiterEffect.h"

#include <algorithm>

#include "AudioEngine.h"
#include "Engine.h"
#include "embed.h"
#include "plugin_export.h"

namespace lmms
{

extern "C"
{

Plugin::Descriptor PLUGIN_EXPORT limiter_plugin_descriptor = {
	LMMS_STRINGIFY(PLUGIN_NAME),
	"Brickwall Limiter & Soft Clipper",
	QT_TRANSLATE_NOOP("PluginBrowser",
		"Lookahead brickwall peak limiter, smooth soft clipper, and warm saturator with PDC latency reporting."),
	"OpenLoops Studio Contributors",
	0x0100,
	Plugin::Type::Effect,
	new PluginPixmapLoader("logo"),
	nullptr,
	nullptr
};

} // extern "C"

LimiterEffect::LimiterEffect(Model* parent, const Descriptor::SubPluginFeatures::Key* key)
	: Effect(&limiter_plugin_descriptor, parent, key)
	, m_controls(this)
{
}

f_cnt_t LimiterEffect::latencySamples() const
{
	const auto mode = static_cast<LimiterMode>(std::clamp(m_controls.modeModel().value(), 0, 2));
	if (mode != LimiterMode::Brickwall) { return 0; }
	const double sr = Engine::audioEngine()
		? static_cast<double>(Engine::audioEngine()->outputSampleRate())
		: 44100.0;
	return static_cast<f_cnt_t>(StereoLimiterDsp::computeLookaheadSamples(m_controls.lookaheadModel().value(), sr));
}

Effect::ProcessStatus LimiterEffect::processImpl(SampleFrame* buf, const f_cnt_t frames)
{
	if (!buf || frames <= 0)
	{
		return ProcessStatus::ContinueIfNotQuiet;
	}

	const double sr = Engine::audioEngine()
		? static_cast<double>(Engine::audioEngine()->outputSampleRate())
		: 44100.0;

	StereoLimiterDsp::Params params;
	params.inputGainDb = m_controls.inputGainModel().value();
	params.ceilingDb = m_controls.ceilingModel().value();
	params.releaseMs = m_controls.releaseModel().value();
	params.lookaheadMs = m_controls.lookaheadModel().value();
	params.mode = static_cast<LimiterMode>(std::clamp(m_controls.modeModel().value(), 0, 2));

	m_dsp.processBlock(buf, static_cast<int>(frames), sr, params);
	return ProcessStatus::ContinueIfNotQuiet;
}

extern "C"
{

PLUGIN_EXPORT Plugin* lmms_plugin_main(Model* parent, void* data)
{
	return new LimiterEffect(
		parent,
		static_cast<const Plugin::Descriptor::SubPluginFeatures::Key*>(data));
}

} // extern "C"

} // namespace lmms
