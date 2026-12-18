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
	, m_delay(std::make_unique<StereoDelay>(8, Engine::audioEngine()->outputSampleRate()))
{
	// Default to a natural 32% wet / 68% dry insert blend so dry audio stays intact
	wetDryModel()->setInitValue(0.32f);
}

DelayEffect::~DelayEffect() = default;

void DelayEffect::resetDelayState()
{
	m_pendingReset.store(true, std::memory_order_release);
}

void DelayEffect::onEnabledChanged()
{
	resetDelayState();
}

Effect::ProcessStatus DelayEffect::processImpl(SampleFrame* buf, const f_cnt_t frames)
{
	if (!buf || frames <= 0 || !m_delay) { return ProcessStatus::ContinueIfNotQuiet; }

	const bool didReset = m_pendingReset.exchange(false, std::memory_order_acq_rel);
	if (didReset)
	{
		m_delay->reset();
		m_duckEnv = 0.0f;
		m_smoothInit = false;
		m_lfoCos = 1.0f;
		m_lfoSin = 0.0f;
		m_tailSamplesRemaining = 0;
	}

	const float sr = std::max(8000.0f, static_cast<float>(Engine::audioEngine()->outputSampleRate()));
	if (std::abs(sr - m_cachedSr) > 0.5f)
	{
		m_cachedSr = sr;
		m_duckAttCoeff = std::exp(-1.0f / std::max(1.0f, 0.005f * sr)); // 5 ms attack
		m_duckRelCoeff = std::exp(-1.0f / std::max(1.0f, 0.150f * sr)); // 150 ms release
		m_paramSmoothCoeff = 1.0f - std::exp(-1.0f / std::max(1.0f, 0.005f * sr)); // 5 ms smooth
	}

	const float d = dryLevel();
	const float w = wetLevel();

	const auto routing = static_cast<DelayRoutingMode>(std::clamp(m_delayControls.m_routingModeModel.value(), 0, 2));
	const auto charMode = static_cast<DelayCharMode>(std::clamp(m_delayControls.m_charModeModel.value(), 0, 2));
	const bool syncOn = m_delayControls.m_syncEnabledModel.value();
	const float maxSec = m_delay->maxTimeSec();

	float lenSecL = m_delayControls.m_delayTimeModel.value();
	float lenSecR = m_delayControls.m_delayTimeRModel.value();

	// Support automation/controllers on BOTH the UI MS L/R knobs AND legacy seconds models
	ValueBuffer* msBufL = syncOn ? nullptr : m_delayControls.m_delayTimeMsLModel.valueBuffer();
	ValueBuffer* msBufR = (syncOn || routing != DelayRoutingMode::DualLR) ? nullptr : m_delayControls.m_delayTimeMsRModel.valueBuffer();
	ValueBuffer* secBufL = syncOn ? nullptr : m_delayControls.m_delayTimeModel.valueBuffer();
	ValueBuffer* secBufR = (syncOn || routing != DelayRoutingMode::DualLR) ? nullptr : m_delayControls.m_delayTimeRModel.valueBuffer();
	ValueBuffer* feedbackBuffer = m_delayControls.m_feedbackModel.valueBuffer();

	if (didReset)
	{
		// On a settings-load reset block, snap immediately to loaded target values
		msBufL = nullptr;
		msBufR = nullptr;
		secBufL = nullptr;
		secBufR = nullptr;
		feedbackBuffer = nullptr;
	}

	const bool useMsBufL = (msBufL != nullptr);
	const bool useMsBufR = (msBufR != nullptr);
	if (!syncOn)
	{
		const float msLVal = m_delayControls.m_delayTimeMsLModel.value();
		const float msRVal = m_delayControls.m_delayTimeMsRModel.value();
		if (m_delayControls.m_delayTimeMsLModel.controllerConnection() || useMsBufL
			|| std::abs(msLVal - lenSecL * 1000.0f) > 0.05f)
		{
			lenSecL = msLVal * 0.001f;
		}
		if (m_delayControls.m_delayTimeMsRModel.controllerConnection() || useMsBufR
			|| std::abs(msRVal - lenSecR * 1000.0f) > 0.05f)
		{
			lenSecR = msRVal * 0.001f;
		}
	}
	else
	{
		const float bpm = Engine::getSong()
			? std::clamp(static_cast<float>(Engine::getSong()->getTempo()), 20.0f, 400.0f)
			: 120.0f;
		const float secPerBeat = 60.0f / bpm;
		lenSecL = StereoDelay::syncDivisionBeats(m_delayControls.m_syncDivLModel.value()) * secPerBeat;
		lenSecR = StereoDelay::syncDivisionBeats(m_delayControls.m_syncDivRModel.value()) * secPerBeat;
	}
	lenSecL = std::clamp(lenSecL, 0.001f, maxSec);
	lenSecR = std::clamp(lenSecR, 0.001f, maxSec);
	if (routing != DelayRoutingMode::DualLR)
	{
		lenSecR = lenSecL;
	}

	m_delayControls.m_liveMsL.store(lenSecL * 1000.0f, std::memory_order_relaxed);
	m_delayControls.m_liveMsR.store(lenSecR * 1000.0f, std::memory_order_relaxed);

	ValueBuffer* lengthBufferL = useMsBufL ? msBufL : secBufL;
	ValueBuffer* lengthBufferR = useMsBufR ? msBufR : secBufR;

	const float lengthScaleL = useMsBufL ? 0.001f : 1.0f;
	const float lengthScaleR = useMsBufR ? 0.001f : 1.0f;
	const int lengthIncL = lengthBufferL ? 1 : 0;
	const int lengthIncR = lengthBufferR ? 1 : 0;
	const int feedbackInc = feedbackBuffer ? 1 : 0;
	float* lengthPtrL = lengthBufferL ? &(lengthBufferL->values()[0]) : &lenSecL;
	float* lengthPtrR = lengthBufferR ? &(lengthBufferR->values()[0]) : &lenSecR;
	float feedbackVal = m_delayControls.m_feedbackModel.value();
	float* feedbackPtr = feedbackBuffer ? &(feedbackBuffer->values()[0]) : &feedbackVal;

	const float targetOutGain = dbfsToAmp(m_delayControls.m_outGainModel.value());
	const float targetModDepth = (m_delayControls.m_modDepthModel.value() * 0.01f) * 0.0025f * sr;
	if (!m_smoothInit)
	{
		m_smoothInit = true;
		m_smoothOutGain = targetOutGain;
		m_smoothModDepth = targetModDepth;
	}

	m_delay->setRoutingMode(routing);
	m_delay->setCharMode(charMode);
	m_delay->setDrive(m_delayControls.m_driveModel.value() * 0.01f);
	m_delay->setWidth(m_delayControls.m_widthModel.value() * 0.01f);
	m_delay->setFilterFrequencies(
		m_delayControls.m_hpFreqModel.value(),
		m_delayControls.m_lpFreqModel.value());

	// Quadrature phasor stereo modulation (zero sin/cos per sample)
	const float modRateHz = std::clamp(m_delayControls.m_modRateModel.value(), 0.10f, 4.0f);
	const float lfoInc = (2.0f * std::numbers::pi_v<float> * modRateHz) / sr;
	const float rotCos = std::cos(lfoInc);
	const float rotSin = std::sin(lfoInc);

	const float duckAmount = std::clamp(m_delayControls.m_duckingModel.value(), 0.0f, 1.0f);
	const float duckAttCoeff = m_duckAttCoeff;
	const float duckRelCoeff = m_duckRelCoeff;
	const float paramSmooth = m_paramSmoothCoeff;

	SampleFrame peak{0.0f, 0.0f};
	float inputPeak = 0.0f;
	float maxDelaySeen = 1.0f;
	float lastDuckGain = 1.0f;

	for (f_cnt_t f = 0; f < frames; ++f)
	{
		auto& currentFrame = buf[f];
		const float dryL = std::isfinite(currentFrame[0]) ? currentFrame[0] : 0.0f;
		const float dryR = std::isfinite(currentFrame[1]) ? currentFrame[1] : 0.0f;
		const SampleFrame dryS{dryL, dryR};
		inputPeak = std::max(inputPeak, std::max(std::abs(dryL), std::abs(dryR)));

		m_smoothOutGain += paramSmooth * (targetOutGain - m_smoothOutGain);
		m_smoothModDepth += paramSmooth * (targetModDepth - m_smoothModDepth);

		const float curLenL = std::clamp((*lengthPtrL) * lengthScaleL, 0.001f, maxSec) * sr;
		const float curLenR = (routing == DelayRoutingMode::DualLR)
			? (std::clamp((*lengthPtrR) * lengthScaleR, 0.001f, maxSec) * sr)
			: curLenL;
		maxDelaySeen = std::max(maxDelaySeen, std::max(curLenL, curLenR));
		m_delay->setLengths(curLenL, curLenR);
		m_delay->setFeedback(*feedbackPtr);

		if (m_smoothModDepth > 0.005f)
		{
			m_delay->setModulation(m_lfoSin * m_smoothModDepth, m_lfoCos * m_smoothModDepth);
			const float nextCos = m_lfoCos * rotCos - m_lfoSin * rotSin;
			const float nextSin = m_lfoSin * rotCos + m_lfoCos * rotSin;
			m_lfoCos = nextCos;
			m_lfoSin = nextSin;
		}
		else
		{
			m_delay->setModulation(0.0f, 0.0f);
		}

		// Process the wet signal
		SampleFrame wetFrame = dryS;
		m_delay->tick(wetFrame);
		wetFrame *= m_smoothOutGain;

		// Input ducking: smoothly attenuate wet signal while dry input is active
		if (duckAmount > 0.001f)
		{
			const float dryLevelAbs = std::max(std::abs(dryL), std::abs(dryR));
			const float coeff = (dryLevelAbs > m_duckEnv) ? duckAttCoeff : duckRelCoeff;
			m_duckEnv = coeff * m_duckEnv + (1.0f - coeff) * dryLevelAbs;
			if (!std::isfinite(m_duckEnv) || m_duckEnv < 1e-18f) { m_duckEnv = 0.0f; }
			lastDuckGain = 1.0f / (1.0f + m_duckEnv * duckAmount * 12.0f);
			wetFrame *= lastDuckGain;
		}
		else
		{
			m_duckEnv = 0.0f;
			lastDuckGain = 1.0f;
		}

		peak = peak.absMax(wetFrame);

		// Dry/wet mix
		currentFrame = dryS * d + wetFrame * w;

		lengthPtrL += lengthIncL;
		lengthPtrR += lengthIncR;
		feedbackPtr += feedbackInc;
	}

	// Renormalize quadrature phasor once per block to prevent float drift
	const float normSq = m_lfoCos * m_lfoCos + m_lfoSin * m_lfoSin;
	if (normSq > 1e-6f && std::abs(normSq - 1.0f) > 1e-4f)
	{
		const float invNorm = 1.0f / std::sqrt(normSq);
		m_lfoCos *= invNorm;
		m_lfoSin *= invNorm;
	}
	else if (!std::isfinite(normSq) || normSq <= 1e-6f)
	{
		m_lfoCos = 1.0f;
		m_lfoSin = 0.0f;
	}

	m_delayControls.m_liveDuckGain.store(lastDuckGain, std::memory_order_relaxed);
	m_delayControls.m_outPeakL.store(peak.left(), std::memory_order_relaxed);
	m_delayControls.m_outPeakR.store(peak.right(), std::memory_order_relaxed);

	// Lossless tail tracking: stay awake across quiet gaps between repeats, sleep cleanly once silent
	const float wetPeak = std::max(peak.left(), peak.right());
	const int horizonSamples = static_cast<int>(std::ceil(maxDelaySeen)) + 256;
	if (inputPeak > 1e-6f || wetPeak > 1e-5f)
	{
		m_tailSamplesRemaining = std::max(m_tailSamplesRemaining, horizonSamples);
		return ProcessStatus::Continue;
	}
	m_tailSamplesRemaining -= static_cast<int>(frames);
	if (m_tailSamplesRemaining > 0)
	{
		return ProcessStatus::Continue;
	}

	m_tailSamplesRemaining = 0;
	m_delay->reset();
	m_duckEnv = 0.0f;
	m_delayControls.m_liveDuckGain.store(1.0f, std::memory_order_relaxed);
	m_delayControls.m_outPeakL.store(0.0f, std::memory_order_relaxed);
	m_delayControls.m_outPeakR.store(0.0f, std::memory_order_relaxed);
	return ProcessStatus::Sleep;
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
