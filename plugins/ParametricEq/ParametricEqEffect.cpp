/*
 * ParametricEqEffect.cpp - RT-safe 8-band Dynamic Visual Parametric EQ audio effect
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
		"8-band dynamic & Mid/Side visual parametric equalizer with band solo audition, auto-gain, musical ruler, and real-time pre/post FFT analyzer."),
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

	// Resonance-hunter Solo Audition mode: isolate only the auditioned band's frequency slice
	const int soloIdx = m_soloBand.load(std::memory_order_acquire);
	if (soloIdx >= 0 && soloIdx < ParametricEqControls::kNumBands)
	{
		const auto& bm = m_controls.band(soloIdx);
		const double freq = static_cast<double>(bm.freq->value());
		const double q = std::clamp(static_cast<double>(bm.q->value()) * 1.4, 1.2, 12.0);
		const auto stereoMode = static_cast<EqStereoMode>(std::clamp(bm.stereoMode->value(), 0, kEqStereoModeCount - 1));

		if (m_prevSoloBand != soloIdx)
		{
			m_soloFilter.reset();
			m_prevSoloBand = soloIdx;
		}
		// Audition using a clean 2-stage BandPass centered on the band frequency; isolate M/S/L/R cleanly
		if (stereoMode == EqStereoMode::Mid)
		{
			for (f_cnt_t f = 0; f < frames; ++f)
			{
				const float m = 0.5f * (buf[f][0] + buf[f][1]);
				buf[f][0] = m;
				buf[f][1] = m;
			}
		}
		else if (stereoMode == EqStereoMode::Side)
		{
			for (f_cnt_t f = 0; f < frames; ++f)
			{
				const float s = 0.5f * (buf[f][0] - buf[f][1]);
				buf[f][0] = s;
				buf[f][1] = -s;
			}
		}
		else if (stereoMode == EqStereoMode::Left)
		{
			for (f_cnt_t f = 0; f < frames; ++f) { buf[f][1] = buf[f][0]; }
		}
		else if (stereoMode == EqStereoMode::Right)
		{
			for (f_cnt_t f = 0; f < frames; ++f) { buf[f][0] = buf[f][1]; }
		}

		m_soloFilter.configure(true, EqBandType::BandPass, sr, freq, 0.0, q, 2, EqStereoMode::Stereo);
		m_soloFilter.processBlock(buf, static_cast<int>(frames));

		if (m_controls.showPostSpectrumModel().value())
		{
			m_postTap.pushStereo(buf, static_cast<int>(frames));
		}
		return ProcessStatus::ContinueIfNotQuiet;
	}
	m_prevSoloBand = -1;

	// Normal 8-band processing (static + Dynamic EQ + Mid/Side/L-R + TiltShelf + 12..48 dB/oct)
	const double scaleFactor = static_cast<double>(m_controls.globalScaleModel().value()) * 0.01;
	for (int i = 0; i < ParametricEqControls::kNumBands; ++i)
	{
		const auto& bm = m_controls.band(i);
		const bool enabled = bm.enabled->value();
		const auto type = static_cast<EqBandType>(std::clamp(bm.type->value(), 0, kEqBandTypeCount - 1));
		const double scaledGain = eqBandUsesGain(type)
			? std::clamp(static_cast<double>(bm.gain->value()) * scaleFactor, -24.0, 24.0)
			: 0.0;
		const double scaledDynRange = eqBandUsesGain(type)
			? std::clamp(static_cast<double>(bm.dynRange->value()) * scaleFactor, -18.0, 18.0)
			: 0.0;
		const bool effectivelyActive = enabled
			&& (!eqBandUsesGain(type) || std::abs(scaledGain) > 1e-4 || std::abs(scaledDynRange) > 1e-3);

		auto& dsp = m_bands[static_cast<size_t>(i)];
		const double freq = static_cast<double>(bm.freq->value());
		const double q = static_cast<double>(bm.q->value());
		const int stages = slopeIndexToStages(bm.slope->value());
		const auto stereoMode = static_cast<EqStereoMode>(std::clamp(bm.stereoMode->value(), 0, kEqStereoModeCount - 1));
		const double dynThresh = static_cast<double>(bm.dynThreshold->value());
		const auto dynSpeed = static_cast<EqDynamicSpeed>(std::clamp(bm.dynSpeed->value(), 0, 2));

		if (!effectivelyActive)
		{
			if (dsp.isEnabled()) { dsp.reset(); }
			dsp.configure(false, type, sr, freq, scaledGain, q, stages, stereoMode, 0.0, dynThresh, dynSpeed);
			continue;
		}

		dsp.configure(true, type, sr, freq, scaledGain, q, stages, stereoMode, scaledDynRange, dynThresh, dynSpeed);
		dsp.processBlock(buf, static_cast<int>(frames));
	}

	// Apply master output gain + optional Auto-Gain compensation with click-free ramp
	const double totalOutDb = static_cast<double>(m_controls.outputGainModel().value())
		+ m_controls.autoGainCompensationDb(sr);
	const float targetLinear = (std::abs(totalOutDb) > 1e-4)
		? static_cast<float>(std::pow(10.0, totalOutDb / 20.0))
		: 1.0f;

	if (std::abs(targetLinear - 1.0f) > 1e-5f || std::abs(m_smoothedOutLinear - 1.0f) > 1e-5f)
	{
		const float step = (targetLinear - m_smoothedOutLinear) / static_cast<float>(frames);
		float g = m_smoothedOutLinear;
		for (f_cnt_t f = 0; f < frames; ++f)
		{
			g += step;
			buf[f][0] *= g;
			buf[f][1] *= g;
		}
		m_smoothedOutLinear = targetLinear;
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
