/*
 * Ps1SpuEffect.cpp - Native PlayStation 1 SPU character & reverb effect plugin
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

#include "Ps1SpuEffect.h"

#include "AudioEngine.h"
#include "Engine.h"
#include "embed.h"
#include "plugin_export.h"

#include <algorithm>

namespace lmms
{

extern "C"
{

Plugin::Descriptor PLUGIN_EXPORT ps1spu_plugin_descriptor = {
	LMMS_STRINGIFY(PLUGIN_NAME),
	"PS1 SPU",
	QT_TRANSLATE_NOOP("PluginBrowser",
		"PlayStation 1 SPU character processor: Gaussian rate crunch, 4-bit ADPCM velvet grit, and 22.05 kHz hardware Room/Studio/Hall/Space Echo reverb."),
	"OpenLoops Studio Contributors",
	0x0100,
	Plugin::Type::Effect,
	new PluginPixmapLoader("logo"),
	nullptr,
	nullptr
};

} // extern "C"

Ps1SpuEffect::Ps1SpuEffect(Model* parent, const Descriptor::SubPluginFeatures::Key* key)
	: Effect(&ps1spu_plugin_descriptor, parent, key)
	, m_controls(this)
{
}

void Ps1SpuEffect::onEnabledChanged()
{
	m_pendingReset.store(true, std::memory_order_release);
}

Effect::ProcessStatus Ps1SpuEffect::processImpl(SampleFrame* buf, const f_cnt_t frames)
{
	if (!buf || frames <= 0)
	{
		return ProcessStatus::ContinueIfNotQuiet;
	}

	if (m_pendingReset.exchange(false, std::memory_order_acq_rel))
	{
		m_dsp.reset();
		m_tailSamplesRemaining = 0;
	}

	const float sr = Engine::audioEngine()
		? static_cast<float>(Engine::audioEngine()->outputSampleRate())
		: 44100.0f;

	Ps1SpuDsp::Params p;
	p.clockHz = m_controls.clockHzModel().value();
	p.adpcmGrit = m_controls.adpcmGritModel().value() * 0.01f;
	p.spaceMode = static_cast<Ps1SpuSpaceMode>(std::clamp(m_controls.spaceModeModel().value(), 0, 5));
	p.spaceMix = m_controls.spaceMixModel().value() * 0.01f;
	p.spaceDecay = m_controls.spaceDecayModel().value() * 0.01f;
	p.phaseWide = m_controls.phaseWideModel().value();
	p.outputGainDb = m_controls.outputGainModel().value();

	float inPeak = 0.0f;
	for (f_cnt_t i = 0; i < frames; ++i)
	{
		inPeak = std::max(inPeak, std::max(std::abs(buf[i][0]), std::abs(buf[i][1])));
	}

	const float outPeak = m_dsp.processBlock(buf, static_cast<int>(frames), sr, p);

	if (inPeak > 1e-5f)
	{
		m_tailSamplesRemaining = (p.spaceMode != Ps1SpuSpaceMode::Off && p.spaceMix > 0.001f)
			? static_cast<int>(sr * (0.6f + 2.4f * p.spaceDecay))
			: static_cast<int>(sr * 0.05f);
	}
	else if (m_tailSamplesRemaining > 0)
	{
		m_tailSamplesRemaining = std::max(0, m_tailSamplesRemaining - static_cast<int>(frames));
	}

	return (outPeak > 1e-5f || m_tailSamplesRemaining > 0)
		? ProcessStatus::Continue
		: ProcessStatus::ContinueIfNotQuiet;
}

extern "C"
{

PLUGIN_EXPORT Plugin* lmms_plugin_main(Model* parent, void* data)
{
	return new Ps1SpuEffect(parent, static_cast<const Plugin::Descriptor::SubPluginFeatures::Key*>(data));
}

} // extern "C"

} // namespace lmms
