/*
 * ParametricEqEffect.cpp - RT-safe 8-band Visual Parametric EQ audio effect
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

#include "ParametricEqEffect.h"

#include <algorithm>
#include <cmath>

#include "AudioEngine.h"
#include "Engine.h"
#include "embed.h"
#include "plugin_export.h"

namespace lmms
{

extern "C"
{

Plugin::Descriptor PLUGIN_EXPORT parametriceq_plugin_descriptor = {
	LMMS_STRINGIFY(PLUGIN_NAME),
	"Visual Parametric EQ",
	QT_TRANSLATE_NOOP("PluginBrowser",
		"8-band interactive visual parametric equalizer with real-time pre/post FFT spectrum analyzer."),
	"OpenLoops Studio Contributors",
	0x0100,
	Plugin::Type::Effect,
	new PluginPixmapLoader("logo"),
	nullptr,
	nullptr
};

} // extern "C"

ParametricEqEffect::ParametricEqEffect(Model* parent, const Descriptor::SubPluginFeatures::Key* key)
	: Effect(&parametriceq_plugin_descriptor, parent, key)
	, m_controls(this)
{
}

Effect::ProcessStatus ParametricEqEffect::processImpl(SampleFrame* buf, const f_cnt_t frames)
{
	if (!buf || frames <= 0)
	{
		return ProcessStatus::ContinueIfNotQuiet;
	}

	const double sr = Engine::audioEngine()
		? static_cast<double>(Engine::audioEngine()->outputSampleRate())
		: 44100.0;

	// Wait-free pre-EQ spectrum tap (0 locks, 0 allocations)
	if (m_controls.showPreSpectrumModel().value())
	{
		m_preTap.pushStereo(buf, static_cast<int>(frames));
	}

	// Update and apply all 8 stereo biquad bands (skip disabled or flat 0 dB gain-based bands)
	for (int i = 0; i < ParametricEqControls::kNumBands; ++i)
	{
		const auto& bm = m_controls.band(i);
		const bool enabled = bm.enabled->value();
		const auto type = static_cast<EqBandType>(std::clamp(bm.type->value(), 0, 6));
		const double gain = static_cast<double>(bm.gain->value());
		const bool effectivelyActive = enabled && (!eqBandUsesGain(type) || std::abs(gain) > 1e-4);

		auto& dsp = m_bands[static_cast<size_t>(i)];
		if (!effectivelyActive)
		{
			if (dsp.isEnabled()) { dsp.reset(); }
			dsp.configure(false, type, sr, static_cast<double>(bm.freq->value()), gain, static_cast<double>(bm.q->value()), 1);
			continue;
		}

		const double freq = static_cast<double>(bm.freq->value());
		const double q = static_cast<double>(bm.q->value());
		const int stages = (bm.slope->value() > 0) ? 2 : 1;

		dsp.configure(true, type, sr, freq, gain, q, stages);
		dsp.processBlock(buf, static_cast<int>(frames));
	}

	// Apply master output gain
	const float outGainDb = m_controls.outputGainModel().value();
	if (std::abs(outGainDb) > 1e-4f)
	{
		const float linearGain = std::pow(10.0f, outGainDb / 20.0f);
		for (f_cnt_t f = 0; f < frames; ++f)
		{
			buf[f][0] *= linearGain;
			buf[f][1] *= linearGain;
		}
	}

	// Wait-free post-EQ spectrum tap
	if (m_controls.showPostSpectrumModel().value())
	{
		m_postTap.pushStereo(buf, static_cast<int>(frames));
	}

	return ProcessStatus::ContinueIfNotQuiet;
}

extern "C"
{

PLUGIN_EXPORT Plugin* lmms_plugin_main(Model* parent, void* data)
{
	return new ParametricEqEffect(
		parent,
		static_cast<const Plugin::Descriptor::SubPluginFeatures::Key*>(data));
}

} // extern "C"

} // namespace lmms
