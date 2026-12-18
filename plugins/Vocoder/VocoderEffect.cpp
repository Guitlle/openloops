/*
 * VocoderEffect.cpp - RT-safe 32-Band Channel Vocoder plugin with Live Mic, Aux 3/4 Sidechain & Internal Carrier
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

#include "VocoderEffect.h"

#include <algorithm>

#include "AudioBuffer.h"
#include "AudioEngine.h"
#include "AudioRecorder.h"
#include "Engine.h"
#include "Song.h"
#include "embed.h"
#include "plugin_export.h"

namespace lmms
{

extern "C"
{

Plugin::Descriptor PLUGIN_EXPORT vocoder_plugin_descriptor = {
	LMMS_STRINGIFY(PLUGIN_NAME),
	"Vocoder",
	QT_TRANSLATE_NOOP("PluginBrowser",
		"32-Band Channel Vocoder with Live Mic, Aux 3/4 Sidechain, Spectral Freeze, Formant Shift, Paintable Band EQ, and Pitch-Tracked Carrier"),
	"OpenLoops Studio Contributors",
	0x0100,
	Plugin::Type::Effect,
	new PluginPixmapLoader("logo"),
	nullptr,
	nullptr
};

} // extern "C"

VocoderEffect::VocoderEffect(Model* parent, const Descriptor::SubPluginFeatures::Key* key)
	: Effect(&vocoder_plugin_descriptor, parent, key)
	, m_controls(this)
	, m_auxBuffer(
		std::max<size_t>(
			static_cast<size_t>(MAXIMUM_BUFFER_SIZE),
			Engine::audioEngine() ? static_cast<size_t>(Engine::audioEngine()->framesPerPeriod()) : size_t{256}),
		SampleFrame{0.0f, 0.0f})
{
	// Start awake so Live Mic & Sidechain modes react immediately before main-track audio plays;
	// VocoderDsp has an O(frames) silent fast-path so idle CPU cost is negligible.
	wakeUp();
}

void VocoderEffect::onEnabledChanged()
{
	m_pendingReset.store(true, std::memory_order_release);
}

Effect::ProcessStatus VocoderEffect::processAudioBufferImpl(AudioBuffer& inOut)
{
	const f_cnt_t frames = inOut.frames();
	if (frames <= 0) { return ProcessStatus::ContinueIfNotQuiet; }

	SampleFrame* mainBuf = inOut.interleavedBuffer().asSampleFrames().data();
	const auto mode = static_cast<VocoderRoutingMode>(std::clamp(m_controls.routingModeModel().value(), 0, 3));
	const f_cnt_t count = std::min<f_cnt_t>(frames, static_cast<f_cnt_t>(m_auxBuffer.size()));
	const bool exporting = Engine::getSong() && Engine::getSong()->isExporting();

	const SampleFrame* auxPtr = nullptr;
	if (mode == VocoderRoutingMode::LiveMicToTrack)
	{
		std::fill(m_auxBuffer.begin(), m_auxBuffer.begin() + count, SampleFrame{0.0f, 0.0f});
		if (!exporting && Engine::audioEngine() && Engine::audioEngine()->audioRecorder())
		{
			AudioRecorder* rec = Engine::audioEngine()->audioRecorder();
			const SampleFrame* mon = rec->monitorBuffer();
			const f_cnt_t monFrames = std::min<f_cnt_t>(count, rec->monitorFrames());
			if (mon && monFrames > 0)
			{
				std::copy_n(mon, static_cast<size_t>(monFrames), m_auxBuffer.data());
			}
		}
		auxPtr = m_auxBuffer.data();
	}
	else if (mode == VocoderRoutingMode::SidechainToTrack || mode == VocoderRoutingMode::TrackToSidechain)
	{
		std::fill(m_auxBuffer.begin(), m_auxBuffer.begin() + count, SampleFrame{0.0f, 0.0f});
		if (inOut.groupCount() > 1)
		{
			const auto scGroup = inOut.groupBuffers(1);
			if (scGroup.channels() >= 2)
			{
				const float* scL = scGroup.buffer(0).data();
				const float* scR = scGroup.buffer(1).data();
				for (f_cnt_t f = 0; f < count; ++f)
				{
					m_auxBuffer[static_cast<size_t>(f)][0] = scL[f];
					m_auxBuffer[static_cast<size_t>(f)][1] = scR[f];
				}
			}
		}
		auxPtr = m_auxBuffer.data();
	}

	return processWithAux(mainBuf, auxPtr, count);
}

Effect::ProcessStatus VocoderEffect::processImpl(SampleFrame* buf, const f_cnt_t frames)
{
	return processWithAux(buf, nullptr, frames);
}

Effect::ProcessStatus VocoderEffect::processWithAux(
	SampleFrame* trackBuf, const SampleFrame* auxBuf, const f_cnt_t frames)
{
	if (!trackBuf || frames <= 0) { return ProcessStatus::ContinueIfNotQuiet; }

	if (m_pendingReset.exchange(false, std::memory_order_acq_rel))
	{
		m_dsp.reset();
	}

	const double sr = Engine::audioEngine()
		? static_cast<double>(Engine::audioEngine()->outputSampleRate())
		: 44100.0;

	for (int b = 0; b < VocoderDsp::kMaxBands; ++b)
	{
		m_bandEqScratch[static_cast<size_t>(b)] = m_controls.bandEqDb(b);
	}

	VocoderDsp::Params p;
	p.routingMode = static_cast<VocoderRoutingMode>(std::clamp(m_controls.routingModeModel().value(), 0, 3));
	p.numBands = m_controls.bandCount();
	p.freeze = m_controls.freezeModel().value();
	p.formantShiftSemitones = m_controls.formantModel().value();
	p.bandwidthQ = m_controls.bandwidthModel().value();
	p.attackMs = m_controls.attackModel().value();
	p.releaseMs = m_controls.releaseModel().value();
	p.sibilanceAmount = m_controls.sibilanceModel().value() * 0.01f;
	p.stereoSpread = m_controls.spreadModel().value() * 0.01f;
	p.driveDb = m_controls.driveModel().value();
	p.outputGainDb = m_controls.outputGainModel().value();
	p.mix = wetLevel();

	p.carrierWave = static_cast<VocoderCarrierWave>(std::clamp(m_controls.carrierWaveModel().value(), 0, 3));
	p.pitchMode = static_cast<VocoderPitchMode>(std::clamp(m_controls.pitchModeModel().value(), 0, 1));
	p.rootKey = std::clamp(m_controls.rootKeyModel().value(), 0, 11);
	p.chordType = static_cast<VocoderChordType>(std::clamp(m_controls.chordTypeModel().value(), 0, 8));
	p.scaleType = std::clamp(m_controls.scaleTypeModel().value(), 0, 4);
	p.carrierDetune = m_controls.carrierDetuneModel().value() * 0.01f;
	p.bandEqDb = m_bandEqScratch.data();

	m_dsp.processBlock(trackBuf, auxBuf, static_cast<int>(frames), sr, p);

	const bool keepAlive = p.freeze
		|| p.routingMode == VocoderRoutingMode::LiveMicToTrack
		|| p.routingMode == VocoderRoutingMode::SidechainToTrack
		|| p.routingMode == VocoderRoutingMode::TrackToSidechain;
	return keepAlive ? ProcessStatus::Continue : ProcessStatus::ContinueIfNotQuiet;
}

extern "C"
{

PLUGIN_EXPORT Plugin* lmms_plugin_main(Model* parent, void* data)
{
	return new VocoderEffect(
		parent,
		static_cast<const Plugin::Descriptor::SubPluginFeatures::Key*>(data));
}

} // extern "C"

} // namespace lmms
