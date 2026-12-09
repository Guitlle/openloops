/*
 * NoiseGateEffect.cpp - RT-safe Noise Gate & Expander plugin with Aux 3/4 Sidechain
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

#include "NoiseGateEffect.h"

#include "AudioBuffer.h"
#include "AudioEngine.h"
#include "Engine.h"
#include "embed.h"
#include "plugin_export.h"

namespace lmms
{

extern "C"
{

Plugin::Descriptor PLUGIN_EXPORT noisegate_plugin_descriptor =
{
	LMMS_STRINGIFY(PLUGIN_NAME),
	"Noise Gate",
	QT_TRANSLATE_NOOP("PluginBrowser", "Noise Gate & Downward Expander with hysteresis, SC HPF, and Aux 3/4 external sidechain"),
	"OpenLoops Studio Contributors",
	0x0100,
	Plugin::Type::Effect,
	new PluginPixmapLoader("logo"),
	nullptr,
	nullptr,
};

}

NoiseGateEffect::NoiseGateEffect(Model* parent, const Descriptor::SubPluginFeatures::Key* key)
	: Effect(&noisegate_plugin_descriptor, parent, key)
	, m_controls(this)
	, m_sidechainInput(
		std::max<size_t>(static_cast<size_t>(MAXIMUM_BUFFER_SIZE), static_cast<size_t>(Engine::audioEngine()->framesPerPeriod())),
		SampleFrame{0.0f, 0.0f})
{
}

Effect::ProcessStatus NoiseGateEffect::processAudioBufferImpl(AudioBuffer& inOut)
{
	const f_cnt_t frames = inOut.frames();
	SampleFrame* mainBuf = inOut.interleavedBuffer().asSampleFrames().data();
	const bool extSc = m_controls.extSidechainModel().value();
	const bool hasAnyInput = inOut.hasSignal(0b1111);

	if (extSc && inOut.groupCount() > 1)
	{
		const auto scGroup = inOut.groupBuffers(1);
		if (scGroup.channels() >= 2)
		{
			const f_cnt_t count = std::min<f_cnt_t>(frames, static_cast<f_cnt_t>(m_sidechainInput.size()));
			const float* scL = scGroup.buffer(0).data();
			const float* scR = scGroup.buffer(1).data();
			for (f_cnt_t f = 0; f < count; ++f)
			{
				m_sidechainInput[static_cast<size_t>(f)][0] = scL[f];
				m_sidechainInput[static_cast<size_t>(f)][1] = scR[f];
			}
			processWithSidechain(mainBuf, m_sidechainInput.data(), count);
			return ProcessStatus::Continue;
		}
	}

	processWithSidechain(mainBuf, nullptr, frames);
	return (hasAnyInput || extSc) ? ProcessStatus::Continue : ProcessStatus::ContinueIfNotQuiet;
}

Effect::ProcessStatus NoiseGateEffect::processImpl(SampleFrame* buf, const f_cnt_t frames)
{
	return processWithSidechain(buf, nullptr, frames);
}

Effect::ProcessStatus NoiseGateEffect::processWithSidechain(
	SampleFrame* buf, const SampleFrame* sidechain, const f_cnt_t frames)
{
	StereoNoiseGateDsp::Params p;
	p.thresholdDb = m_controls.thresholdModel().value();
	p.hysteresisDb = m_controls.hysteresisModel().value();
	p.floorDb = m_controls.floorModel().value();
	p.ratio = m_controls.ratioModel().value();
	p.attackMs = m_controls.attackModel().value();
	p.holdMs = m_controls.holdModel().value();
	p.releaseMs = m_controls.releaseModel().value();
	p.scHpfHz = m_controls.scHpfModel().value();
	p.mix = wetLevel();

	m_dsp.processBlock(buf, sidechain, static_cast<int>(frames),
		static_cast<double>(Engine::audioEngine()->outputSampleRate()), p);

	return m_controls.extSidechainModel().value() ? ProcessStatus::Continue : ProcessStatus::ContinueIfNotQuiet;
}

extern "C"
{

PLUGIN_EXPORT Plugin* lmms_plugin_main(Model* parent, void* data)
{
	return new NoiseGateEffect(parent, static_cast<const Plugin::Descriptor::SubPluginFeatures::Key*>(data));
}

}

} // namespace lmms
