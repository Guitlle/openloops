/*
 * StereoDelay.h - Studio-grade RT-safe Dual/Stereo/Ping-Pong Digital, Tape & Analog BBD Delay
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

#ifndef STEREODELAY_H
#define STEREODELAY_H

#include <algorithm>
#include <cmath>
#include <vector>

#include "LmmsCommonMacros.h"
#include "SampleFrame.h"

namespace lmms
{

enum class DelayRoutingMode : int
{
	Stereo = 0,
	DualLR = 1,
	PingPong = 2
};

enum class DelayCharMode : int
{
	Digital = 0,
	Tape = 1,
	AnalogBbd = 2
};

class StereoDelay
{
public:
	static constexpr int kSyncDivisionCount = 13;

	static float syncDivisionBeats(int idx) noexcept LMMS_NONBLOCKING
	{
		static constexpr float kBeats[kSyncDivisionCount] = {
			4.0f,         // 0: 1/1
			2.0f,         // 1: 1/2
			3.0f,         // 2: 1/2D
			1.0f,         // 3: 1/4
			1.5f,         // 4: 1/4D
			2.0f / 3.0f,  // 5: 1/4T
			0.5f,         // 6: 1/8
			0.75f,        // 7: 1/8D
			1.0f / 3.0f,  // 8: 1/8T
			0.25f,        // 9: 1/16
			0.375f,       // 10: 1/16D
			1.0f / 6.0f,  // 11: 1/16T
			0.125f        // 12: 1/32
		};
		return kBeats[std::clamp(idx, 0, kSyncDivisionCount - 1)];
	}

	StereoDelay(int maxTimeSec, int sampleRate);
	~StereoDelay() = default;

	void setLength(float lengthSamples) noexcept LMMS_NONBLOCKING
	{
		setLengths(lengthSamples, lengthSamples);
	}

	void setLengths(float lengthL, float lengthR) noexcept LMMS_NONBLOCKING
	{
		const float maxLen = static_cast<float>(std::max(2, m_maxLength - 4));
		m_targetLenL = std::clamp(std::isfinite(lengthL) ? lengthL : 1.0f, 1.0f, maxLen);
		m_targetLenR = std::clamp(std::isfinite(lengthR) ? lengthR : 1.0f, 1.0f, maxLen);
		if (!m_lengthsInitialized)
		{
			m_smoothLenL = m_targetLenL;
			m_smoothLenR = m_targetLenR;
			m_lengthsInitialized = true;
		}
	}

	void setFeedback(float feedback) noexcept LMMS_NONBLOCKING
	{
		m_targetFeedback = std::clamp(std::isfinite(feedback) ? feedback : 0.0f, 0.0f, 0.96f);
		if (!m_paramsInitialized) { m_smoothFeedback = m_targetFeedback; }
	}

	void setRoutingMode(DelayRoutingMode mode) noexcept LMMS_NONBLOCKING
	{
		m_routing = mode;
	}

	void setPingPong(bool enabled) noexcept LMMS_NONBLOCKING
	{
		m_routing = enabled ? DelayRoutingMode::PingPong : DelayRoutingMode::Stereo;
	}

	void setCharMode(DelayCharMode mode) noexcept LMMS_NONBLOCKING
	{
		if (m_charMode != mode)
		{
			m_charMode = mode;
			updateCharCache();
		}
	}

	void setDrive(float drive01) noexcept LMMS_NONBLOCKING
	{
		const float clamped = std::clamp(std::isfinite(drive01) ? drive01 : 0.0f, 0.0f, 1.0f);
		if (std::abs(clamped - m_drive) > 1e-4f)
		{
			m_drive = clamped;
			updateCharCache();
		}
	}

	void setWidth(float width01) noexcept LMMS_NONBLOCKING
	{
		m_targetWidth = std::clamp(std::isfinite(width01) ? width01 : 1.0f, 0.0f, 1.0f);
		if (!m_paramsInitialized) { m_smoothWidth = m_targetWidth; }
	}

	void setModulation(float depthSamplesL, float depthSamplesR) noexcept LMMS_NONBLOCKING
	{
		m_modOffsetL = std::isfinite(depthSamplesL) ? depthSamplesL : 0.0f;
		m_modOffsetR = std::isfinite(depthSamplesR) ? depthSamplesR : 0.0f;
	}

	void setFilterFrequencies(float hpHz, float lpHz) noexcept LMMS_NONBLOCKING;

	void tick(SampleFrame& frame) noexcept LMMS_NONBLOCKING;
	void setSampleRate(int sampleRate);
	void reset() noexcept LMMS_NONBLOCKING;

	float maxTimeSec() const noexcept LMMS_NONBLOCKING { return m_maxTime; }
	float maxDelaySamples() const noexcept LMMS_NONBLOCKING
	{
		return static_cast<float>(std::max(2, m_maxLength - 4));
	}

private:
	static inline float fastTanh(float x) noexcept LMMS_NONBLOCKING
	{
		if (x >= 3.0f) { return 1.0f; }
		if (x <= -3.0f) { return -1.0f; }
		const float x2 = x * x;
		return x * (27.0f + x2) / (27.0f + 9.0f * x2);
	}

	static inline float flushDenormal(float x) noexcept LMMS_NONBLOCKING
	{
		return (std::abs(x) < 1e-18f) ? 0.0f : x;
	}

	void updateCharCache() noexcept LMMS_NONBLOCKING;
	float readInterpolated(int ch, float delaySamples) const noexcept LMMS_NONBLOCKING;
	float applyCharacter(float x) const noexcept LMMS_NONBLOCKING;

	std::vector<SampleFrame> m_buffer;
	int m_maxLength = 0;
	float m_targetLenL = 0.0f;
	float m_targetLenR = 0.0f;
	float m_smoothLenL = 0.0f;
	float m_smoothLenR = 0.0f;
	float m_lenSmoothCoeff = 0.002f;
	float m_paramSmoothCoeff = 0.004f;
	bool m_lengthsInitialized = false;
	bool m_paramsInitialized = false;

	float m_modOffsetL = 0.0f;
	float m_modOffsetR = 0.0f;
	int m_writeIndex = 0;
	float m_targetFeedback = 0.0f;
	float m_smoothFeedback = 0.0f;
	float m_maxTime = 8.0f;
	float m_sampleRate = 44100.0f;
	DelayRoutingMode m_routing = DelayRoutingMode::Stereo;
	DelayCharMode m_charMode = DelayCharMode::Digital;
	float m_drive = 0.0f;
	float m_charGain = 1.0f;
	float m_invCharNorm = 1.0f;
	float m_targetWidth = 1.0f;
	float m_smoothWidth = 1.0f;

	// 1-pole feedback HP/LP damping + Tape DC blocker + BBD warmth filters (stereo)
	float m_hpHz = 20.0f;
	float m_lpHz = 20000.0f;
	float m_hpAlpha = 0.0f;
	float m_lpAlpha = 1.0f;
	float m_tapeLpAlpha = 0.5f;
	float m_bbdLpAlpha = 0.3f;
	float m_dcAlpha = 0.998f;
	float m_hpState[2]{0.0f, 0.0f};
	float m_hpPrevIn[2]{0.0f, 0.0f};
	float m_lpState[2]{0.0f, 0.0f};
	float m_charLpState[2]{0.0f, 0.0f};
	float m_dcState[2]{0.0f, 0.0f};
	float m_dcPrevIn[2]{0.0f, 0.0f};
};

} // namespace lmms

#endif // STEREODELAY_H
