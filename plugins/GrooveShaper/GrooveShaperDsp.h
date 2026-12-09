/*
 * GrooveShaperDsp.h - RT-safe Tempo-Synced Volume Shaper & Time/Pitch Shaper (Gross Beat / Kickstart / HalfTime)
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

#ifndef OPENLOOPS_GROOVE_SHAPER_DSP_H
#define OPENLOOPS_GROOVE_SHAPER_DSP_H

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <numbers>
#include <vector>

#include "SampleFrame.h"

namespace lmms
{

enum class GrooveRate : int
{
	QuarterBeat = 0, // 1/4 bar = 1 beat (4-on-the-floor Kickstart default)
	HalfBar = 1,     // 2 beats
	OneBar = 2,      // 4 beats (classic HalfTime / Gross Beat 1-bar loop)
	TwoBars = 3      // 8 beats
};

enum class TimeShaperMode : int
{
	Off = 0,       // Normal 1x playback (volume shaper only)
	HalfTime = 1,  // 0.5x speed (1 octave down, Gross Beat / HalfTime)
	TapeStop = 2,  // Decelerate smoothly 1.0x -> 0.0x across cycle
	Reverse = 3,   // Play buffered cycle backwards
	Stutter8 = 4,  // Repeat first 1/8 of cycle 8 times
	Scratch = 5    // Turntable forward/back/forward vinyl scratch
};

enum class VolumePreset : int
{
	Flat = 0,
	SidechainPump = 1,
	TightDuck = 2,
	TranceGate8 = 3,
	StutterGate16 = 4,
	OffbeatSwell = 5
};

inline float grooveRateBeats(GrooveRate r) noexcept
{
	switch (r)
	{
	case GrooveRate::QuarterBeat: return 1.0f;
	case GrooveRate::HalfBar:     return 2.0f;
	case GrooveRate::OneBar:      return 4.0f;
	case GrooveRate::TwoBars:     return 8.0f;
	}
	return 1.0f;
}

inline std::array<float, 16> volumePresetNodes(VolumePreset preset) noexcept
{
	switch (preset)
	{
	case VolumePreset::Flat:
		return {1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f,
		        1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f};
	case VolumePreset::SidechainPump:
		return {0.0f, 0.04f, 0.14f, 0.28f, 0.45f, 0.62f, 0.76f, 0.87f,
		        0.94f, 0.98f, 1.0f, 1.0f, 1.0f, 1.0f, 0.96f, 0.65f};
	case VolumePreset::TightDuck:
		return {0.0f, 0.02f, 0.22f, 0.58f, 0.85f, 0.97f, 1.0f, 1.0f,
		        1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 0.85f};
	case VolumePreset::TranceGate8:
		return {1.0f, 0.95f, 0.05f, 0.0f, 1.0f, 0.95f, 0.05f, 0.0f,
		        1.0f, 0.95f, 0.05f, 0.0f, 1.0f, 0.95f, 0.05f, 0.0f};
	case VolumePreset::StutterGate16:
		return {1.0f, 0.0f, 1.0f, 0.0f, 1.0f, 0.0f, 1.0f, 0.0f,
		        1.0f, 0.0f, 1.0f, 0.0f, 1.0f, 0.0f, 1.0f, 0.0f};
	case VolumePreset::OffbeatSwell:
		return {0.05f, 0.10f, 0.18f, 0.30f, 0.48f, 0.70f, 0.90f, 1.0f,
		        1.0f, 0.92f, 0.76f, 0.55f, 0.35f, 0.20f, 0.10f, 0.05f};
	}
	return {1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f,
	        1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f};
}

struct GrooveShaperParams
{
	static constexpr int kNumNodes = 16;

	GrooveRate rate = GrooveRate::QuarterBeat;
	TimeShaperMode timeMode = TimeShaperMode::Off;
	float volumeDepth = 1.0f;   // 0..1 depth of volume curve
	float timeMix = 1.0f;       // 0..1 dry/wet mix of time shaper (HalfTime parallel blend!)
	float smoothMs = 4.0f;      // 0.5..30 ms de-click smoothing
	bool sidechainTrigger = false;
	std::array<float, kNumNodes> nodes = volumePresetNodes(VolumePreset::SidechainPump);
};

//! Evaluate interpolated volume multiplier [0..1] at normalized cycle phase u in [0, 1).
inline float evalVolumeCurve(const std::array<float, GrooveShaperParams::kNumNodes>& nodes, float u) noexcept
{
	const float wrapped = u - std::floor(u);
	const float scaled = wrapped * static_cast<float>(GrooveShaperParams::kNumNodes);
	const int i0 = static_cast<int>(scaled) % GrooveShaperParams::kNumNodes;
	const int i1 = (i0 + 1) % GrooveShaperParams::kNumNodes;
	const float frac = scaled - std::floor(scaled);
	return nodes[static_cast<size_t>(i0)] * (1.0f - frac) + nodes[static_cast<size_t>(i1)] * frac;
}

//! Evaluate delay offset in normalized cycles [0..1] for Time Shaper mode at cycle phase u in [0, 1).
//! delayCycles = 0 means live input; delayCycles = 0.5 means reading half a cycle behind write head.
inline float evalTimeDelayCycles(TimeShaperMode mode, float u) noexcept
{
	const float phase = u - std::floor(u);
	switch (mode)
	{
	case TimeShaperMode::Off:
		return 0.0f;
	case TimeShaperMode::HalfTime:
		// Read head advances at 0.5x write speed -> delay grows linearly from 0 to 0.5 cycles
		return 0.5f * phase;
	case TimeShaperMode::TapeStop:
		// Quadratic deceleration: speed(u) = 1 - u => readPos = u - 0.5*u^2 => delay = 0.5*u^2
		return 0.5f * phase * phase;
	case TimeShaperMode::Reverse:
		// Read backwards across the previous cycle: delay sweeps from 0 -> 1 -> wraps smoothly
		// Specifically: if readPos = (1 - u) of previous cycle, delay behind write head = 2*u (capped <= 1.0)
		// Using delay = 0.0 -> 1.0 over first half and mirrored or continuous 1-cycle reverse:
		// delay(u) = 2*u requires 2 cycles buffer; here we use 0.5 + 0.5*2*u -> delay = std::min(1.99f, 2.0f * phase)
		return 2.0f * phase;
	case TimeShaperMode::Stutter8:
	{
		// Repeat the first 1/8 slice across all 8 subdivisions:
		// read position inside cycle = fmod(phase, 0.125), so delay = phase - fmod(phase, 0.125)
		const float slice = std::floor(phase * 8.0f) * 0.125f;
		return slice;
	}
	case TimeShaperMode::Scratch:
	{
		// Classic rhythmic forward/rewind/forward turntable scratch gesture
		if (phase < 0.25f)
		{
			return 0.0f;
		}
		if (phase < 0.50f)
		{
			// Pull back rapidly (speed = -1x => delay increases at 2x)
			return 2.0f * (phase - 0.25f);
		}
		if (phase < 0.75f)
		{
			// Push forward rapidly (speed = +2x => delay decreases back to 0)
			return std::max(0.0f, 0.5f - 2.0f * (phase - 0.50f));
		}
		// Final quarter half-speed slowdown
		return 0.5f * (phase - 0.75f);
	}
	}
	return 0.0f;
}

class GrooveShaperDsp
{
public:
	// 262144 frames = ~5.46 seconds @ 48 kHz (fits up to 2-bar reverse buffers comfortably)
	static constexpr int kRingSize = 262144;
	static constexpr int kRingMask = kRingSize - 1;

	GrooveShaperDsp()
		: m_ring(static_cast<size_t>(kRingSize), SampleFrame{0.0f, 0.0f})
	{
	}

	void reset() noexcept
	{
		std::fill(m_ring.begin(), m_ring.end(), SampleFrame{0.0f, 0.0f});
		m_writePos = 0;
		m_phase = 0.0f;
		m_wasTransportPlaying = false;
		m_smoothVol = 1.0f;
		m_prevDelaySamples = 0.0f;
		m_xfadeSamplesLeft = 0;
		m_xfadeFromDelay = 0.0f;
		m_scEnv = 0.0f;
		m_scArmed = true;
		m_visPhase.store(0.0f, std::memory_order_relaxed);
		m_visGain.store(1.0f, std::memory_order_relaxed);
	}

	//! Process stereo buffer; optional sidechainL/R pointers provide Aux 3/4 trigger signal.
	//! songPhaseOpt >= 0 passes transport phase in [0, 1) when Song is playing; resyncs only on
	//! transport start/seek or drift > 2 ticks so sub-tick sample progression never stutters.
	void processBlock(
		SampleFrame* buf,
		int frames,
		const GrooveShaperParams& p,
		float sampleRate,
		float bpm,
		const float* sidechainL = nullptr,
		const float* sidechainR = nullptr,
		float songPhaseOpt = -1.0f) noexcept
	{
		if (!buf || frames <= 0) { return; }

		const float sr = std::max(8000.0f, sampleRate);
		const float safeBpm = std::clamp(bpm, 20.0f, 300.0f);
		const float beats = grooveRateBeats(p.rate);
		const float cycleSeconds = (60.0f / safeBpm) * beats;
		const float cycleSamples = std::clamp(cycleSeconds * sr, 64.0f, static_cast<float>(kRingSize / 2 - 16));
		const float phaseInc = 1.0f / cycleSamples;

		// Drift-tolerant transport sync: snap on transport start or seek/jump (> 2 ticks drift),
		// letting sample-accurate phaseInc advance smoothly across sub-tick audio buffers.
		if (!p.sidechainTrigger && songPhaseOpt >= 0.0f)
		{
			const float target = songPhaseOpt - std::floor(songPhaseOpt);
			const float maxTickDrift = 2.0f / std::max(1.0f, beats * 48.0f);
			float diff = std::abs(target - m_phase);
			diff = std::min(diff, 1.0f - diff);
			if (!m_wasTransportPlaying || diff > maxTickDrift)
			{
				m_phase = target;
			}
			m_wasTransportPlaying = true;
		}
		else
		{
			m_wasTransportPlaying = false;
		}

		const float volDepth = std::clamp(p.volumeDepth, 0.0f, 1.0f);
		const float timeMix = std::clamp(p.timeMix, 0.0f, 1.0f);
		const float smoothSec = std::clamp(p.smoothMs, 0.5f, 30.0f) * 0.001f;
		const float smoothAlpha = 1.0f - std::exp(-1.0f / (smoothSec * sr));
		const int xfadeLen = std::clamp(static_cast<int>(sr * 0.004f), 32, 256); // 4 ms de-click crossfade

		// Sidechain envelope decay (~50 ms re-arm hysteresis)
		const float scDecay = std::exp(-1.0f / (0.050f * sr));
		constexpr float kScTrigThresh = 0.08f;
		constexpr float kScRearmThresh = 0.03f;

		for (int f = 0; f < frames; ++f)
		{
			const float inL = buf[f][0];
			const float inR = buf[f][1];

			// Optional Aux 3/4 sidechain transient trigger resets shaper phase to 0
			if (p.sidechainTrigger && sidechainL && sidechainR)
			{
				const float scAbs = std::max(std::abs(sidechainL[f]), std::abs(sidechainR[f]));
				m_scEnv = (scAbs > m_scEnv) ? scAbs : (m_scEnv * scDecay);
				if (m_scArmed && m_scEnv >= kScTrigThresh)
				{
					m_phase = 0.0f;
					m_scArmed = false;
				}
				else if (!m_scArmed && m_scEnv <= kScRearmThresh)
				{
					m_scArmed = true;
				}
			}

			// Always feed stereo ring buffer so switching Time Mode is instant and populated
			m_ring[static_cast<size_t>(m_writePos)] = SampleFrame{inL, inR};

			float outL = inL;
			float outR = inR;

			// 1. Time / Pitch Shaper
			if (p.timeMode != TimeShaperMode::Off && timeMix > 1e-4f)
			{
				const float delayCycles = evalTimeDelayCycles(p.timeMode, m_phase);
				const float maxDelay = static_cast<float>(kRingSize - 8);
				const float delaySamples = std::clamp(delayCycles * cycleSamples, 0.0f, maxDelay);

				// Detect discontinuous jump (cycle wrap, stutter reset) and crossfade smoothly over 4 ms
				if (std::abs(delaySamples - m_prevDelaySamples) > 16.0f && m_xfadeSamplesLeft == 0)
				{
					m_xfadeFromDelay = m_prevDelaySamples;
					m_xfadeSamplesLeft = xfadeLen;
				}

				SampleFrame wetFrame = readCubic(delaySamples);
				if (m_xfadeSamplesLeft > 0)
				{
					const float t = static_cast<float>(m_xfadeSamplesLeft) / static_cast<float>(xfadeLen);
					const SampleFrame oldFrame = readCubic(m_xfadeFromDelay);
					wetFrame[0] = wetFrame[0] * (1.0f - t) + oldFrame[0] * t;
					wetFrame[1] = wetFrame[1] * (1.0f - t) + oldFrame[1] * t;
					--m_xfadeSamplesLeft;
				}
				m_prevDelaySamples = delaySamples;

				outL = inL * (1.0f - timeMix) + wetFrame[0] * timeMix;
				outR = inR * (1.0f - timeMix) + wetFrame[1] * timeMix;
			}
			else
			{
				m_prevDelaySamples = 0.0f;
				m_xfadeSamplesLeft = 0;
			}

			// 2. Volume Shaper (de-clicked smooth gain envelope)
			const float curveVal = evalVolumeCurve(p.nodes, m_phase);
			const float targetVol = 1.0f - volDepth * (1.0f - std::clamp(curveVal, 0.0f, 1.0f));
			m_smoothVol += (targetVol - m_smoothVol) * smoothAlpha;

			buf[f][0] = outL * m_smoothVol;
			buf[f][1] = outR * m_smoothVol;

			m_writePos = (m_writePos + 1) & kRingMask;
			m_phase += phaseInc;
			if (m_phase >= 1.0f) { m_phase -= 1.0f; }
		}

		m_visPhase.store(m_phase, std::memory_order_relaxed);
		m_visGain.store(m_smoothVol, std::memory_order_relaxed);
	}

	float visualPhase() const noexcept { return m_visPhase.load(std::memory_order_relaxed); }
	float visualGain() const noexcept { return m_visGain.load(std::memory_order_relaxed); }

private:
	SampleFrame readCubic(float delaySamples) const noexcept
	{
		if (delaySamples <= 0.001f)
		{
			return m_ring[static_cast<size_t>(m_writePos)];
		}
		const int idxInt = static_cast<int>(delaySamples);
		const float frac = delaySamples - static_cast<float>(idxInt);

		const int base = (m_writePos - idxInt) & kRingMask;
		const SampleFrame xm1 = m_ring[static_cast<size_t>((base + 1) & kRingMask)];
		const SampleFrame x0  = m_ring[static_cast<size_t>(base)];
		const SampleFrame x1  = m_ring[static_cast<size_t>((base - 1) & kRingMask)];
		const SampleFrame x2  = m_ring[static_cast<size_t>((base - 2) & kRingMask)];

		auto interp = [frac](float a, float b, float c, float d) noexcept {
			const float c0 = b;
			const float c1 = 0.5f * (c - a);
			const float c2 = a - 2.5f * b + 2.0f * c - 0.5f * d;
			const float c3 = 0.5f * (d - a) + 1.5f * (b - c);
			return ((c3 * frac + c2) * frac + c1) * frac + c0;
		};
		return SampleFrame{
			interp(xm1[0], x0[0], x1[0], x2[0]),
			interp(xm1[1], x0[1], x1[1], x2[1])
		};
	}

	std::vector<SampleFrame> m_ring;
	int m_writePos = 0;
	float m_phase = 0.0f;
	bool m_wasTransportPlaying = false;
	float m_smoothVol = 1.0f;
	float m_prevDelaySamples = 0.0f;
	int m_xfadeSamplesLeft = 0;
	float m_xfadeFromDelay = 0.0f;
	float m_scEnv = 0.0f;
	bool m_scArmed = true;

	std::atomic<float> m_visPhase{0.0f};
	std::atomic<float> m_visGain{1.0f};
};

} // namespace lmms

#endif // OPENLOOPS_GROOVE_SHAPER_DSP_H
