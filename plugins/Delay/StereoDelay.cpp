/*
 * StereoDelay.cpp - Studio-grade RT-safe Dual/Stereo/Ping-Pong Digital, Tape & Analog BBD Delay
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

#include "StereoDelay.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace lmms
{

StereoDelay::StereoDelay(int maxTimeSec, int sampleRate)
	: m_maxTime(static_cast<float>(std::max(2, maxTimeSec)))
	, m_sampleRate(static_cast<float>(std::max(8000, sampleRate)))
{
	setSampleRate(sampleRate);
}

void StereoDelay::reset() noexcept
{
	for (auto& s : m_buffer)
	{
		s = SampleFrame{0.0f, 0.0f};
	}
	m_writeIndex = 0;
	m_lengthsInitialized = false;
	m_paramsInitialized = false;
	m_modOffsetL = 0.0f;
	m_modOffsetR = 0.0f;
	m_hpState[0] = m_hpState[1] = 0.0f;
	m_hpPrevIn[0] = m_hpPrevIn[1] = 0.0f;
	m_lpState[0] = m_lpState[1] = 0.0f;
	m_charLpState[0] = m_charLpState[1] = 0.0f;
	m_dcState[0] = m_dcState[1] = 0.0f;
	m_dcPrevIn[0] = m_dcPrevIn[1] = 0.0f;
	updateCharCache();
}

void StereoDelay::updateCharCache() noexcept
{
	if (m_charMode == DelayCharMode::Digital)
	{
		m_charGain = 1.0f + m_drive * 2.5f;
	}
	else if (m_charMode == DelayCharMode::Tape)
	{
		m_charGain = 1.15f + m_drive * 3.2f;
	}
	else
	{
		m_charGain = 1.35f + m_drive * 3.8f;
	}
	const float denom = fastTanh(m_charGain);
	m_invCharNorm = (denom > 1e-4f) ? (1.0f / denom) : 1.0f;
}

void StereoDelay::setFilterFrequencies(float hpHz, float lpHz) noexcept
{
	const float clampedHp = std::clamp(std::isfinite(hpHz) ? hpHz : 20.0f, 20.0f, 2000.0f);
	const float clampedLp = std::clamp(std::isfinite(lpHz) ? lpHz : 20000.0f, 500.0f, 20000.0f);

	if (std::abs(clampedHp - m_hpHz) > 0.1f)
	{
		m_hpHz = clampedHp;
		if (m_hpHz <= 20.5f)
		{
			m_hpAlpha = 0.0f;
		}
		else
		{
			const float rc = 1.0f / (2.0f * std::numbers::pi_v<float> * m_hpHz);
			const float dt = 1.0f / m_sampleRate;
			m_hpAlpha = rc / (rc + dt);
		}
	}

	if (std::abs(clampedLp - m_lpHz) > 0.1f)
	{
		m_lpHz = clampedLp;
		if (m_lpHz >= 19950.0f)
		{
			m_lpAlpha = 1.0f;
		}
		else
		{
			const float omega = 2.0f * std::numbers::pi_v<float> * m_lpHz / m_sampleRate;
			m_lpAlpha = std::clamp(1.0f - std::exp(-omega), 0.001f, 1.0f);
		}
	}
}

float StereoDelay::readInterpolated(int ch, float delaySamples) const noexcept
{
	const float clampedLen = std::clamp(delaySamples, 1.0f, static_cast<float>(m_maxLength - 4));
	const int lenInt = static_cast<int>(clampedLen);
	const float t = clampedLen - static_cast<float>(lenInt);

	// 4-point Catmull-Rom / Hermite cubic interpolation (preserves HF sparkle under LFO modulation)
	int idx0 = m_writeIndex - lenInt;
	if (idx0 < 0) { idx0 += m_maxLength; }
	int idxM1 = idx0 + 1;
	if (idxM1 >= m_maxLength) { idxM1 -= m_maxLength; }
	int idx1 = idx0 - 1;
	if (idx1 < 0) { idx1 += m_maxLength; }
	int idx2 = idx1 - 1;
	if (idx2 < 0) { idx2 += m_maxLength; }

	const float xm1 = m_buffer[static_cast<size_t>(idxM1)][ch];
	const float x0 = m_buffer[static_cast<size_t>(idx0)][ch];
	const float x1 = m_buffer[static_cast<size_t>(idx1)][ch];
	const float x2 = m_buffer[static_cast<size_t>(idx2)][ch];

	const float c1 = 0.5f * (x1 - xm1);
	const float c2 = xm1 - 2.5f * x0 + 2.0f * x1 - 0.5f * x2;
	const float c3 = 0.5f * (x2 - xm1) + 1.5f * (x0 - x1);
	return ((c3 * t + c2) * t + c1) * t + x0;
}

float StereoDelay::applyCharacter(float x) const noexcept
{
	if (m_charMode == DelayCharMode::Digital)
	{
		if (m_drive > 0.01f)
		{
			return fastTanh(x * m_charGain) * m_invCharNorm;
		}
		// Transparent digital safety limiter only above 0.98
		return (std::abs(x) > 0.98f) ? (0.98f * fastTanh(x * (1.0f / 0.98f))) : x;
	}
	if (m_charMode == DelayCharMode::Tape)
	{
		// Warm asymmetric tape head saturation (precomputed invCharNorm, zero std::tanh/div)
		const float d = x * m_charGain;
		const float sat = (d >= 0.0f) ? fastTanh(d * 1.08f) : fastTanh(d * 0.92f);
		return sat * m_invCharNorm;
	}
	// Analog BBD: soft companded bucket-brigade warmth
	return fastTanh(x * m_charGain) * m_invCharNorm * 0.96f;
}

void StereoDelay::tick(SampleFrame& frame) noexcept
{
	if (m_maxLength < 6) { return; }

	// Sanitize inputs before touching ring buffer so NaN/Inf can never poison feedback loop
	const float inL = std::isfinite(frame[0]) ? std::clamp(frame[0], -16.0f, 16.0f) : 0.0f;
	const float inR = std::isfinite(frame[1]) ? std::clamp(frame[1], -16.0f, 16.0f) : 0.0f;

	if (++m_writeIndex >= m_maxLength) { m_writeIndex = 0; }

	if (!m_paramsInitialized)
	{
		m_smoothFeedback = m_targetFeedback;
		m_smoothWidth = m_targetWidth;
		m_paramsInitialized = true;
	}

	// Smooth delay-time, feedback, and stereo width changes (click-free glides)
	m_smoothLenL += (m_targetLenL - m_smoothLenL) * m_lenSmoothCoeff;
	m_smoothLenR += (m_targetLenR - m_smoothLenR) * m_lenSmoothCoeff;
	m_smoothFeedback += (m_targetFeedback - m_smoothFeedback) * m_paramSmoothCoeff;
	m_smoothWidth += (m_targetWidth - m_smoothWidth) * m_paramSmoothCoeff;

	// Always read R from m_smoothLenR (which smoothly tracks m_targetLenL when not DualLR)
	const float effLenL = m_smoothLenL + m_modOffsetL;
	const float effLenR = m_smoothLenR + m_modOffsetR;

	const float rawL = readInterpolated(0, effLenL);
	const float rawR = readInterpolated(1, effLenR);

	// Feedback tone damping (HP + LP)
	float fbL = rawL;
	float fbR = rawR;
	if (m_hpAlpha > 0.0f)
	{
		const float yL = m_hpAlpha * (m_hpState[0] + fbL - m_hpPrevIn[0]);
		const float yR = m_hpAlpha * (m_hpState[1] + fbR - m_hpPrevIn[1]);
		m_hpPrevIn[0] = fbL;
		m_hpPrevIn[1] = fbR;
		m_hpState[0] = flushDenormal(yL);
		m_hpState[1] = flushDenormal(yR);
		fbL = m_hpState[0];
		fbR = m_hpState[1];
	}
	if (m_lpAlpha < 1.0f)
	{
		m_lpState[0] = flushDenormal(m_lpState[0] + m_lpAlpha * (fbL - m_lpState[0]));
		m_lpState[1] = flushDenormal(m_lpState[1] + m_lpAlpha * (fbR - m_lpState[1]));
		fbL = m_lpState[0];
		fbR = m_lpState[1];
	}

	// Subtle per-character HF head roll-off inside feedback loop (Tape / BBD)
	if (m_charMode != DelayCharMode::Digital)
	{
		const float charAlpha = (m_charMode == DelayCharMode::Tape) ? m_tapeLpAlpha : m_bbdLpAlpha;
		m_charLpState[0] = flushDenormal(m_charLpState[0] + charAlpha * (fbL - m_charLpState[0]));
		m_charLpState[1] = flushDenormal(m_charLpState[1] + charAlpha * (fbR - m_charLpState[1]));
		fbL = m_charLpState[0];
		fbR = m_charLpState[1];
	}

	fbL = applyCharacter(fbL);
	fbR = applyCharacter(fbR);

	// Gentle 12 Hz DC blocker in Tape mode prevents asymmetric saturation DC buildup
	if (m_charMode == DelayCharMode::Tape)
	{
		const float dcL = m_dcAlpha * (m_dcState[0] + fbL - m_dcPrevIn[0]);
		const float dcR = m_dcAlpha * (m_dcState[1] + fbR - m_dcPrevIn[1]);
		m_dcPrevIn[0] = fbL;
		m_dcPrevIn[1] = fbR;
		m_dcState[0] = flushDenormal(dcL);
		m_dcState[1] = flushDenormal(dcR);
		fbL = m_dcState[0];
		fbR = m_dcState[1];
	}

	float writeL = 0.0f;
	float writeR = 0.0f;
	if (m_routing == DelayRoutingMode::PingPong)
	{
		// Classic mono-fed Ping-Pong: Tap 1 -> L, Tap 2 -> R, Tap 3 -> L
		const float monoIn = 0.5f * (inL + inR);
		writeL = monoIn + (fbR * m_smoothFeedback);
		writeR = fbL * m_smoothFeedback;
	}
	else
	{
		writeL = inL + (fbL * m_smoothFeedback);
		writeR = inR + (fbR * m_smoothFeedback);
	}
	m_buffer[static_cast<size_t>(m_writeIndex)][0] = std::isfinite(writeL) ? flushDenormal(writeL) : 0.0f;
	m_buffer[static_cast<size_t>(m_writeIndex)][1] = std::isfinite(writeR) ? flushDenormal(writeR) : 0.0f;

	// Apply stereo width on wet repeats (Mid/Side blend)
	float outL = rawL;
	float outR = rawR;
	if (m_smoothWidth < 0.999f)
	{
		const float mid = 0.5f * (rawL + rawR);
		const float side = 0.5f * (rawL - rawR) * m_smoothWidth;
		outL = mid + side;
		outR = mid - side;
	}

	frame[0] = std::isfinite(outL) ? outL : 0.0f;
	frame[1] = std::isfinite(outR) ? outR : 0.0f;
}

void StereoDelay::setSampleRate(int sampleRate)
{
	m_sampleRate = static_cast<float>(std::max(8000, sampleRate));
	const int bufferSize = std::max(64, static_cast<int>(m_sampleRate * m_maxTime) + 8);
	m_maxLength = bufferSize;
	m_buffer.assign(static_cast<size_t>(bufferSize), SampleFrame{0.0f, 0.0f});
	m_lenSmoothCoeff = 1.0f - std::exp(-1.0f / std::max(1.0f, 0.025f * m_sampleRate)); // 25 ms smooth glide
	m_paramSmoothCoeff = 1.0f - std::exp(-1.0f / std::max(1.0f, 0.005f * m_sampleRate)); // 5 ms param smooth
	m_tapeLpAlpha = std::clamp(1.0f - std::exp(-2.0f * std::numbers::pi_v<float> * 6800.0f / m_sampleRate), 0.01f, 1.0f);
	m_bbdLpAlpha = std::clamp(1.0f - std::exp(-2.0f * std::numbers::pi_v<float> * 3800.0f / m_sampleRate), 0.01f, 1.0f);
	m_dcAlpha = std::exp(-2.0f * std::numbers::pi_v<float> * 12.0f / m_sampleRate);
	reset();

	// Recompute filter coefficients for the new sample rate
	const float hp = m_hpHz;
	const float lp = m_lpHz;
	m_hpHz = -1.0f;
	m_lpHz = -1.0f;
	setFilterFrequencies(hp, lp);
}

} // namespace lmms
