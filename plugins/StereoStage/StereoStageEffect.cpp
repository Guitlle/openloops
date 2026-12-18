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
{
}

Effect::ProcessStatus StereoStageEffect::processImpl(SampleFrame* buf, const f_cnt_t frames)
{
	if (!buf || frames <= 0)
	{
		return ProcessStatus::ContinueIfNotQuiet;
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

	m_dsp.processBlock(buf, static_cast<int>(frames), sr, p);
	return ProcessStatus::ContinueIfNotQuiet;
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
