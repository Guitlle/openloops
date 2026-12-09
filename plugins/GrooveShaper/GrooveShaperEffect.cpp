/*
 * GrooveShaperEffect.cpp - Tempo-Synced Volume Ducking & Time/Pitch Shaper Effect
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

#include "GrooveShaperEffect.h"

#include <cmath>

#include "AudioBuffer.h"
#include "AudioEngine.h"
#include "Engine.h"
#include "Song.h"
#include "embed.h"
#include "plugin_export.h"

namespace lmms
{

extern "C"
{

Plugin::Descriptor PLUGIN_EXPORT grooveshaper_plugin_descriptor = {
	LMMS_STRINGIFY(PLUGIN_NAME),
	"GrooveShaper (Volume & Time Shaper)",
	QT_TRANSLATE_NOOP("PluginBrowser",
		"Tempo-synced drawable volume ducking/gate curve with Aux 3/4 sidechain trigger plus Half-Time, Tape Stop, Reverse, Stutter, and Scratch time shaper."),
	"OpenLoops Studio Contributors",
	0x0100,
	Plugin::Type::Effect,
	new PluginPixmapLoader("logo"),
	nullptr,
	nullptr
};

} // extern "C"

GrooveShaperEffect::GrooveShaperEffect(Model* parent, const Descriptor::SubPluginFeatures::Key* key)
	: Effect(&grooveshaper_plugin_descriptor, parent, key)
	, m_controls(this)
{
}

float GrooveShaperEffect::computeTransportPhase(const GrooveShaperParams& p) const noexcept
{
	Song* song = Engine::getSong();
	if (!song || !song->isPlaying())
	{
		return -1.0f;
	}
	// 1 beat (quarter note) = 48 ticks (DefaultTicksPerBar = 192 -> 4 beats)
	const float ticks = static_cast<float>(song->getPlayPos().getTicks());
	const float cycleTicks = grooveRateBeats(p.rate) * 48.0f;
	if (cycleTicks <= 0.0f) { return -1.0f; }
	const float phase = std::fmod(ticks / cycleTicks, 1.0f);
	return (phase < 0.0f) ? (phase + 1.0f) : phase;
}

Effect::ProcessStatus GrooveShaperEffect::processImpl(SampleFrame* buf, const f_cnt_t frames)
{
	if (!buf || frames <= 0)
	{
		return ProcessStatus::ContinueIfNotQuiet;
	}

	const float sr = Engine::audioEngine()
		? static_cast<float>(Engine::audioEngine()->outputSampleRate())
		: 44100.0f;
	const float bpm = Engine::getSong()
		? static_cast<float>(Engine::getSong()->getTempo())
		: 120.0f;

	const GrooveShaperParams p = m_controls.currentParams();
	const float songPhase = computeTransportPhase(p);
	m_dsp.processBlock(buf, static_cast<int>(frames), p, sr, bpm, nullptr, nullptr, songPhase);
	return ProcessStatus::ContinueIfNotQuiet;
}

Effect::ProcessStatus GrooveShaperEffect::processAudioBufferImpl(AudioBuffer& inOut)
{
	const f_cnt_t frames = inOut.frames();
	if (frames <= 0)
	{
		return ProcessStatus::ContinueIfNotQuiet;
	}

	const float sr = Engine::audioEngine()
		? static_cast<float>(Engine::audioEngine()->outputSampleRate())
		: 44100.0f;
	const float bpm = Engine::getSong()
		? static_cast<float>(Engine::getSong()->getTempo())
		: 120.0f;

	const float* scL = nullptr;
	const float* scR = nullptr;
	if (inOut.groupCount() > 1)
	{
		const auto scGroup = inOut.groupBuffers(1);
		if (scGroup.channels() >= 2)
		{
			scL = scGroup.buffer(0).data();
			scR = scGroup.buffer(1).data();
		}
	}

	const GrooveShaperParams p = m_controls.currentParams();
	const float songPhase = computeTransportPhase(p);
	m_dsp.processBlock(
		inOut.interleavedBuffer().asSampleFrames().data(),
		static_cast<int>(frames),
		p, sr, bpm, scL, scR, songPhase);

	return ProcessStatus::ContinueIfNotQuiet;
}

extern "C"
{

PLUGIN_EXPORT Plugin* lmms_plugin_main(Model* parent, void* data)
{
	return new GrooveShaperEffect(
		parent,
		static_cast<const Plugin::Descriptor::SubPluginFeatures::Key*>(data));
}

} // extern "C"

} // namespace lmms
