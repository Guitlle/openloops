/*
 * StereoStageEffect.cpp - Flagship Multiband Imager, Modern Stereoizer & 2D Psychoacoustic Stage plugin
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

#include "StereoStageEffect.h"

#include <algorithm>

#include "AudioEngine.h"
#include "Engine.h"
#include "embed.h"
#include "plugin_export.h"

namespace lmms
{

extern "C"
{

Plugin::Descriptor PLUGIN_EXPORT stereostage_plugin_descriptor = {
	LMMS_STRINGIFY(PLUGIN_NAME),
	"Stereo Stage",
	QT_TRANSLATE_NOOP("PluginBrowser",
		"Flagship 4-band phase-coherent multiband stereo imager, mono-safe spectral/micro-pitch/sustain stereoizer, 2D psychoacoustic stage panner, and polar vectorscope."),
	"OpenLoops Studio Contributors",
	0x0100,
	Plugin::Type::Effect,
	new PluginPixmapLoader("logo"),
	nullptr,
	nullptr
};

} // extern "C"

StereoStageEffect::StereoStageEffect(Model* parent, const Descriptor::SubPluginFeatures::Key* key)
	: Effect(&stereostage_plugin_descriptor, parent, key)
	, m_controls(this)
	, m_dryScratch(
		std::max<size_t>(
			static_cast<size_t>(MAXIMUM_BUFFER_SIZE),
			Engine::audioEngine() ? static_cast<size_t>(Engine::audioEngine()->framesPerPeriod()) : size_t{256}),
		SampleFrame{0.0f, 0.0f})
{
}

void StereoStageEffect::onEnabledChanged()
{
	m_pendingReset.store(true, std::memory_order_release);
}

Effect::ProcessStatus StereoStageEffect::processImpl(SampleFrame* buf, const f_cnt_t frames)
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

	const double sr = Engine::audioEngine()
		? static_cast<double>(Engine::audioEngine()->outputSampleRate())
		: 44100.0;

	StereoStageDsp::Params p;
	p.stereoizerMode = static_cast<StereoizerMode>(std::clamp(m_controls.stereoizerModeModel().value(), 0, 3));
	p.stereoizerAmount = m_controls.stereoizerAmountModel().value();
	p.stereoizerTone = m_controls.stereoizerToneModel().value();

	p.xover1Hz = m_controls.xover1Model().value();
	p.xover2Hz = m_controls.xover2Model().value();
	p.xover3Hz = m_controls.xover3Model().value();

	for (int b = 0; b < StereoStageDsp::kNumBands; ++b)
	{
		p.bandWidth[b] = m_controls.bandWidthModel(b).value();
		p.bandPan[b] = m_controls.bandPanModel(b).value();
		p.bandSolo[b] = m_controls.bandSoloModel(b).value();
	}

	p.stageX = m_controls.stageXModel().value();
	p.stageDepth = m_controls.stageDepthModel().value();

	p.outputGainDb = m_controls.outputGainModel().value();
	p.listenMode = static_cast<StereoStageListenMode>(std::clamp(m_controls.listenModeModel().value(), 0, 3));

	float inPeak = 0.0f;
	for (f_cnt_t i = 0; i < frames; ++i)
	{
		const float l = buf[i][0];
		const float r = buf[i][1];
		if (std::isfinite(l)) { inPeak = std::max(inPeak, std::abs(l)); }
		if (std::isfinite(r)) { inPeak = std::max(inPeak, std::abs(r)); }
	}

	const float w = wetLevel();
	const float d = dryLevel();
	const bool blendDry = (w < 0.999f) && (static_cast<size_t>(frames) <= m_dryScratch.size());
	if (blendDry)
	{
		std::copy_n(buf, static_cast<size_t>(frames), m_dryScratch.data());
	}

	m_dsp.processBlock(buf, static_cast<int>(frames), sr, p);

	if (blendDry)
	{
		for (f_cnt_t i = 0; i < frames; ++i)
		{
			buf[i][0] = m_dryScratch[static_cast<size_t>(i)][0] * d + buf[i][0] * w;
			buf[i][1] = m_dryScratch[static_cast<size_t>(i)][1] * d + buf[i][1] * w;
		}
	}

	const float outPeak = std::max(m_dsp.peakLeft(), m_dsp.peakRight());
	const bool hasDelayTail = (p.stereoizerMode == StereoizerMode::MicroPitch && p.stereoizerAmount > 0.1f)
		|| p.stageDepth > 0.1f || std::abs(p.stageX) > 0.1f;
	const int tailHorizon = static_cast<int>(std::ceil((hasDelayTail ? 0.050 : 0.015) * sr));
	if (inPeak > 1e-6f || outPeak > 1e-5f)
	{
		m_tailSamplesRemaining = std::max(m_tailSamplesRemaining, tailHorizon);
		return ProcessStatus::Continue;
	}

	m_tailSamplesRemaining -= static_cast<int>(frames);
	if (m_tailSamplesRemaining > 0)
	{
		return ProcessStatus::Continue;
	}

	m_tailSamplesRemaining = 0;
	m_dsp.reset();
	return ProcessStatus::Sleep;
}

extern "C"
{

PLUGIN_EXPORT Plugin* lmms_plugin_main(Model* parent, void* data)
{
	return new StereoStageEffect(
		parent,
		static_cast<const Plugin::Descriptor::SubPluginFeatures::Key*>(data));
}

} // extern "C"

} // namespace lmms
