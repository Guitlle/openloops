/*
 * DelayEffect.cpp - Modern Studio Delay Effect Plugin (Synced Dotted/Triplet, Dual L/R, Ping-Pong, Tape/BBD)
 *
 * Copyright (c) 2014 David French <dave/dot/french3/at/googlemail/dot/com>
 * Copyright (c) 2026 OpenLoops Studio Contributors
 *
 * This file is part of OpenLoops Studio (forked from LMMS).
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 */

#include "DelayEffect.h"

#include <algorithm>
#include <cmath>
#include <numbers>

#include "AudioEngine.h"
#include "Engine.h"
#include "Song.h"
#include "StereoDelay.h"
#include "embed.h"
#include "lmms_math.h"
#include "plugin_export.h"

namespace lmms
{

extern "C"
{

Plugin::Descriptor PLUGIN_EXPORT delay_plugin_descriptor = {
	LMMS_STRINGIFY(PLUGIN_NAME),
	"Delay",
	QT_TRANSLATE_NOOP("PluginBrowser",
		"Studio Stereo / Dual / Ping-Pong Delay with Dotted & Triplet Sync, Digital/Tape/BBD Character, Tone, Width & Ducking"),
	"Dave French & OpenLoops Studio Contributors",
	0x0200,
	Plugin::Type::Effect,
	new PixmapLoader("lmms-plugin-logo"),
	nullptr,
	nullptr,
};

} // extern "C"

DelayEffect::DelayEffect(Model* parent, const Plugin::Descriptor::SubPluginFeatures::Key* key)
	: Effect(&delay_plugin_descriptor, parent, key)
	, m_delayControls(this)
	, m_delay(std::make_unique<StereoDelay>(6, Engine::audioEngine()->outputSampleRate()))
{
	// Default to a natural 32% wet / 68% dry insert blend so dry audio stays intact
	wetDryModel()->setInitValue(0.32f);
}

DelayEffect::~DelayEffect() = default;

void DelayEffect::resetDelayState()
{
	if (m_delay) { m_delay->reset(); }
	m_duckEnv = 0.0f;
}

Effect::ProcessStatus DelayEffect::processImpl(SampleFrame* buf, const f_cnt_t frames)
{
	const float sr = static_cast<float>(Engine::audioEngine()->outputSampleRate());
	const float d = dryLevel();
	const float w = wetLevel();

	const auto routing = static_cast<DelayRoutingMode>(std::clamp(m_delayControls.m_routingModeModel.value(), 0, 2));
	const auto charMode = static_cast<DelayCharMode>(std::clamp(m_delayControls.m_charModeModel.value(), 0, 2));
	const bool syncOn = m_delayControls.m_syncEnabledModel.value();

	float lenSecL = m_delayControls.m_delayTimeModel.value();
	float lenSecR = m_delayControls.m_delayTimeRModel.value();
	if (syncOn)
	{
		const float bpm = Engine::getSong()
			? std::clamp(static_cast<float>(Engine::getSong()->getTempo()), 20.0f, 400.0f)
			: 120.0f;
		const float secPerBeat = 60.0f / bpm;
		lenSecL = StereoDelay::syncDivisionBeats(m_delayControls.m_syncDivLModel.value()) * secPerBeat;
		lenSecR = StereoDelay::syncDivisionBeats(m_delayControls.m_syncDivRModel.value()) * secPerBeat;
	}
	if (routing != DelayRoutingMode::DualLR)
	{
		lenSecR = lenSecL;
	}

	m_delayControls.m_liveMsL.store(lenSecL * 1000.0f, std::memory_order_relaxed);
	m_delayControls.m_liveMsR.store(lenSecR * 1000.0f, std::memory_order_relaxed);

	ValueBuffer* lengthBuffer = syncOn ? nullptr : m_delayControls.m_delayTimeModel.valueBuffer();
	ValueBuffer* feedbackBuffer = m_delayControls.m_feedbackModel.valueBuffer();
	const int lengthInc = lengthBuffer ? 1 : 0;
	const int feedbackInc = feedbackBuffer ? 1 : 0;
	float* lengthPtr = lengthBuffer ? &(lengthBuffer->values()[0]) : &lenSecL;
	float feedbackVal = m_delayControls.m_feedbackModel.value();
	float* feedbackPtr = feedbackBuffer ? &(feedbackBuffer->values()[0]) : &feedbackVal;

	if (m_delayControls.m_outGainModel.isValueChanged())
	{
		m_outGain = dbfsToAmp(m_delayControls.m_outGainModel.value());
	}

	m_delay->setRoutingMode(routing);
	m_delay->setCharMode(charMode);
	m_delay->setDrive(m_delayControls.m_driveModel.value() * 0.01f);
	m_delay->setWidth(m_delayControls.m_widthModel.value() * 0.01f);
	m_delay->setFilterFrequencies(
		m_delayControls.m_hpFreqModel.value(),
		m_delayControls.m_lpFreqModel.value());

	// Musical quadrature stereo modulation (0..100% -> 0..2.5 ms subtle tape/chorus shimmer)
	const float modDepthSamples = (m_delayControls.m_modDepthModel.value() * 0.01f) * 0.0025f * sr;
	const float modRateHz = std::clamp(m_delayControls.m_modRateModel.value(), 0.10f, 4.0f);
	const float lfoInc = (2.0f * std::numbers::pi_v<float> * modRateHz) / std::max(1.0f, sr);

	const float duckAmount = std::clamp(m_delayControls.m_duckingModel.value(), 0.0f, 1.0f);
	const float duckAttCoeff = std::exp(-1.0f / std::max(1.0f, 0.005f * sr)); // 5 ms attack
	const float duckRelCoeff = std::exp(-1.0f / std::max(1.0f, 0.150f * sr)); // 150 ms release

	SampleFrame peak{0.0f, 0.0f};
	float lastDuckGain = 1.0f;

	for (f_cnt_t f = 0; f < frames; ++f)
	{
		auto& currentFrame = buf[f];
		const auto dryS = currentFrame;

		const float curLenL = (*lengthPtr) * sr;
		const float curLenR = (routing == DelayRoutingMode::DualLR) ? (lenSecR * sr) : curLenL;
		m_delay->setLengths(curLenL, curLenR);
		m_delay->setFeedback(*feedbackPtr);

		if (modDepthSamples > 0.01f)
		{
			m_delay->setModulation(
				std::sin(m_lfoPhase) * modDepthSamples,
				std::cos(m_lfoPhase) * modDepthSamples);
			m_lfoPhase += lfoInc;
			if (m_lfoPhase >= 2.0f * std::numbers::pi_v<float>)
			{
				m_lfoPhase -= 2.0f * std::numbers::pi_v<float>;
			}
		}
		else
		{
			m_delay->setModulation(0.0f, 0.0f);
		}

		// Process the wet signal
		m_delay->tick(currentFrame);
		currentFrame *= m_outGain;

		// Input ducking: smoothly attenuate wet signal while dry input is active
		if (duckAmount > 0.001f)
		{
			const float dryLevelAbs = std::max(std::abs(dryS[0]), std::abs(dryS[1]));
			const float coeff = (dryLevelAbs > m_duckEnv) ? duckAttCoeff : duckRelCoeff;
			m_duckEnv = coeff * m_duckEnv + (1.0f - coeff) * dryLevelAbs;
			lastDuckGain = 1.0f / (1.0f + m_duckEnv * duckAmount * 12.0f);
			currentFrame *= lastDuckGain;
		}
		else
		{
			m_duckEnv = 0.0f;
			lastDuckGain = 1.0f;
		}

		peak = peak.absMax(currentFrame);

		// Dry/wet mix
		currentFrame = dryS * d + currentFrame * w;

		lengthPtr += lengthInc;
		feedbackPtr += feedbackInc;
	}

	m_delayControls.m_liveDuckGain.store(lastDuckGain, std::memory_order_relaxed);
	m_delayControls.m_outPeakL = peak.left();
	m_delayControls.m_outPeakR = peak.right();

	return ProcessStatus::ContinueIfNotQuiet;
}

void DelayEffect::changeSampleRate()
{
	if (m_delay)
	{
		m_delay->setSampleRate(Engine::audioEngine()->outputSampleRate());
	}
}

extern "C"
{

PLUGIN_EXPORT Plugin* lmms_plugin_main(Model* parent, void* data)
{
	return new DelayEffect(parent, static_cast<const Plugin::Descriptor::SubPluginFeatures::Key*>(data));
}

} // extern "C"

} // namespace lmms
