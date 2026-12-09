/*
 * SoftClipperDsp.h - RT-safe oversampled soft/hard clipper & tape/tube saturator DSP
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

#ifndef OPENLOOPS_SOFT_CLIPPER_DSP_H
#define OPENLOOPS_SOFT_CLIPPER_DSP_H

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>

#include "AirwindowsClippers.h"
#include "OversamplingHelpers.h"
#include "SampleFrame.h"

namespace lmms
{

enum class ClipCurve : int
{
	SoftTanh = 0,
	Hard = 1,
	Cubic = 2,
	TubeAsym = 3,
	Tape = 4,
	PurestDrive = 5,
	Mackity = 6,
	ClipOnly2 = 7
};

constexpr int kClipCurveMaxIndex = static_cast<int>(ClipCurve::ClipOnly2);

inline constexpr bool isAirwindowsCurve(ClipCurve curve) noexcept
{
	return curve == ClipCurve::PurestDrive
		|| curve == ClipCurve::Mackity
		|| curve == ClipCurve::ClipOnly2;
}

struct SoftClipperParams
{
	float driveDb = 0.0f;       // -12 .. +24 dB
	float ceilingDb = -0.1f;    // -24 .. 0 dB
	ClipCurve curve = ClipCurve::SoftTanh;
	float knee = 0.5f;          // 0.0 (harder) .. 1.0 (softer)
	int oversampleStages = 1;   // 0=1x, 1=2x, 2=4x, 3=8x
	float outputGainDb = 0.0f;  // -24 .. +12 dB
	bool autoGain = false;
	float mix = 1.0f;           // 0.0 .. 1.0
};

//! Pure scalar waveshaper evaluated at normalized ceiling c > 0 (also used for GUI transfer curve plot).
inline float shapeClipSample(float x, float ceiling, ClipCurve curve, float knee) noexcept
{
	const float c = std::max(ceiling, 1e-5f);
	const float u = x / c;
	const float k = std::clamp(knee, 0.0f, 1.0f);

	float y = 0.0f;
	switch (curve)
	{
	case ClipCurve::Hard:
	{
		// Blend hard brickwall with subtle knee rounding when k > 0
		if (k <= 1e-4f)
		{
			y = std::clamp(u, -1.0f, 1.0f);
		}
		else
		{
			const float linearThresh = 1.0f - 0.35f * k;
			const float au = std::abs(u);
			if (au <= linearThresh)
			{
				y = u;
			}
			else
			{
				const float excess = (au - linearThresh) / std::max(1e-4f, 1.0f - linearThresh);
				const float shaped = linearThresh + (1.0f - linearThresh) * std::tanh(excess);
				y = std::copysign(std::min(1.0f, shaped), u);
			}
		}
		break;
	}
	case ClipCurve::SoftTanh:
	{
		// Knee controls how early saturation begins (lower knee = cleaner until near ceiling)
		const float softness = 0.65f + 1.35f * k;
		const float linearThresh = std::max(0.0f, 1.0f - 0.85f * k);
		const float au = std::abs(u);
		if (au <= linearThresh)
		{
			y = u;
		}
		else
		{
			const float span = std::max(1e-4f, 1.0f - linearThresh);
			const float excess = (au - linearThresh) / (span * softness);
			const float shaped = linearThresh + span * std::tanh(excess * softness);
			y = std::copysign(shaped, u);
		}
		break;
	}
	case ClipCurve::Cubic:
	{
		// Classic soft cubic polynomial: f(v) = v - (4/27)*v^3 on [-1.5, 1.5], clamped to +-1
		const float scale = 0.85f + 0.35f * k;
		const float v = std::clamp(u * scale, -1.5f, 1.5f);
		const float poly = v - (4.0f / 27.0f) * v * v * v;
		y = std::clamp(poly, -1.0f, 1.0f);
		break;
	}
	case ClipCurve::TubeAsym:
	{
		// Asymmetric valve-style saturation: warmer positive half, slightly tighter negative half
		const float bias = 0.14f * (0.4f + 0.6f * k);
		const float shifted = u + bias;
		const float posDrive = 1.0f + 0.55f * k;
		const float negDrive = 1.0f + 0.25f * k;
		const float sat = (shifted >= 0.0f)
			? std::tanh(shifted * posDrive)
			: std::tanh(shifted * negDrive);
		const float zeroOut = std::tanh(bias * posDrive);
		// Normalize so peak approaches +-1.0 and 0 maps to 0
		const float norm = std::max(0.25f, 1.0f - zeroOut);
		y = std::clamp((sat - zeroOut) / norm, -1.0f, 1.0f);
		break;
	}
	case ClipCurve::Tape:
	{
		// Smooth algebraic tape saturation u / (1 + |u|^p)^(1/p), bounded strictly in (-1, 1)
		const float p = 3.2f - 1.7f * k; // k=0 -> p=3.2 (tighter), k=1 -> p=1.5 (lusher)
		const float au = std::abs(u);
		const float denom = std::pow(1.0f + std::pow(au, p), 1.0f / p);
		y = u / std::max(denom, 1.0f);
		break;
	}
	case ClipCurve::PurestDrive:
	{
		// Steady-state Airwindows PurestDrive transfer curve preview
		constexpr float kHalfPi = 1.57079632679f;
		const float dry = std::clamp(u, -kHalfPi, kHalfPi);
		const float intensity = 0.25f + 0.75f * k;
		const float shaped = std::sin(dry);
		const float apply = std::abs(shaped) * intensity;
		y = std::clamp(dry * (1.0f - apply) + shaped * apply, -1.0f, 1.0f);
		break;
	}
	case ClipCurve::Mackity:
	{
		// Airwindows Mackity quintic transfer curve preview
		const float trim = 0.85f + 1.15f * k;
		const float s = std::clamp(u * trim, -1.0f, 1.0f);
		const float s2 = s * s;
		y = std::clamp((s - (s2 * s2 * s) * 0.1768f) * 1.18f, -1.0f, 1.0f);
		break;
	}
	case ClipCurve::ClipOnly2:
	{
		// Airwindows ClipOnly2 mastering ceiling (-0.2 dB refclip)
		constexpr float kRefClip = 0.9549925859f;
		y = std::clamp(u, -kRefClip, kRefClip);
		break;
	}
	}

	return y * c;
}

//! Lock-free scrolling peak envelope tap for GUI waveform visualization.
class ClipWaveformTap
{
public:
	static constexpr int kHistorySize = 128;

	struct Bin
	{
		float prePeak = 0.0f;
		float postPeak = 0.0f;
	};

	void pushFrame(float preAbs, float postAbs) noexcept
	{
		m_accPre = std::max(m_accPre, preAbs);
		m_accPost = std::max(m_accPost, postAbs);
		if (++m_accCount >= m_samplesPerBin)
		{
			const uint32_t w = m_writeIndex.load(std::memory_order_relaxed);
			const size_t idx = w % kHistorySize;
			m_preRing[idx].store(m_accPre, std::memory_order_relaxed);
			m_postRing[idx].store(m_accPost, std::memory_order_relaxed);
			m_writeIndex.store(w + 1, std::memory_order_release);
			m_accPre = 0.0f;
			m_accPost = 0.0f;
			m_accCount = 0;
		}
	}

	void setSampleRate(float sr) noexcept
	{
		// ~16 ms per waveform column (~2 seconds visible across 128 columns)
		m_samplesPerBin = std::max(64, static_cast<int>(sr * 0.016f));
	}

	void snapshot(std::array<Bin, kHistorySize>& out) const noexcept
	{
		const uint32_t w = m_writeIndex.load(std::memory_order_acquire);
		for (int i = 0; i < kHistorySize; ++i)
		{
			const size_t idx = (w + static_cast<uint32_t>(i)) % kHistorySize;
			out[static_cast<size_t>(i)] = Bin{
				m_preRing[idx].load(std::memory_order_relaxed),
				m_postRing[idx].load(std::memory_order_relaxed)
			};
		}
	}

	void reset() noexcept
	{
		for (auto& v : m_preRing) { v.store(0.0f, std::memory_order_relaxed); }
		for (auto& v : m_postRing) { v.store(0.0f, std::memory_order_relaxed); }
		m_writeIndex.store(0, std::memory_order_release);
		m_accPre = 0.0f;
		m_accPost = 0.0f;
		m_accCount = 0;
	}

private:
	std::array<std::atomic<float>, kHistorySize> m_preRing{};
	std::array<std::atomic<float>, kHistorySize> m_postRing{};
	std::atomic<uint32_t> m_writeIndex{0};
	float m_accPre = 0.0f;
	float m_accPost = 0.0f;
	int m_accCount = 0;
	int m_samplesPerBin = 705;
};

class SoftClipperDsp
{
public:
	static constexpr int kMaxOsStages = 3; // up to 8x (2^3)
	static constexpr int kMaxOsFactor = 1 << kMaxOsStages;

	SoftClipperDsp()
	{
		setup(44100.0f, 1);
	}

	void setup(float sampleRate, int oversampleStages)
	{
		m_sampleRate = std::max(8000.0f, sampleRate);
		m_osStages = std::clamp(oversampleStages, 0, kMaxOsStages);
		const float passband = std::min(HIIR_DEFAULT_PASSBAND, m_sampleRate * 0.44f);
		for (int ch = 0; ch < 2; ++ch)
		{
			m_upsampler[static_cast<size_t>(ch)].setup(m_osStages, m_sampleRate, passband);
			m_downsampler[static_cast<size_t>(ch)].setup(m_osStages, m_sampleRate, passband);
			m_dcX[static_cast<size_t>(ch)] = 0.0f;
			m_dcY[static_cast<size_t>(ch)] = 0.0f;
			m_awState[static_cast<size_t>(ch)].reset();
		}
		// 1-pole DC blocker at ~10 Hz (removes any residual DC from asymmetric tube clipping)
		m_dcR = std::exp(-2.0f * 3.14159265358979323846f * 10.0f / m_sampleRate);
		m_waveformTap.setSampleRate(m_sampleRate);
	}

	void reset() noexcept
	{
		for (int ch = 0; ch < 2; ++ch)
		{
			m_upsampler[static_cast<size_t>(ch)].reset();
			m_downsampler[static_cast<size_t>(ch)].reset();
			m_dcX[static_cast<size_t>(ch)] = 0.0f;
			m_dcY[static_cast<size_t>(ch)] = 0.0f;
			m_awState[static_cast<size_t>(ch)].reset();
		}
		m_inPeak.store(0.0f, std::memory_order_relaxed);
		m_outPeak.store(0.0f, std::memory_order_relaxed);
		m_grDb.store(0.0f, std::memory_order_relaxed);
		m_waveformTap.reset();
	}

	void processBlock(SampleFrame* buf, int frames, const SoftClipperParams& p, float sampleRate) noexcept
	{
		if (!buf || frames <= 0) { return; }

		const int targetStages = std::clamp(p.oversampleStages, 0, kMaxOsStages);
		if (std::abs(sampleRate - m_sampleRate) > 1.0f || targetStages != m_osStages)
		{
			setup(sampleRate, targetStages);
		}
		if (p.curve != m_lastCurve)
		{
			m_awState[0].reset();
			m_awState[1].reset();
			m_lastCurve = p.curve;
		}

		const float driveLin = std::pow(10.0f, p.driveDb / 20.0f);
		const float ceilingLin = std::pow(10.0f, std::clamp(p.ceilingDb, -24.0f, 0.0f) / 20.0f);
		const float autoCompLin = p.autoGain ? (1.0f / std::max(0.25f, driveLin)) : 1.0f;
		const float outGainLin = std::pow(10.0f, p.outputGainDb / 20.0f) * autoCompLin;
		const float wet = std::clamp(p.mix, 0.0f, 1.0f);
		const float dry = 1.0f - wet;
		const int osFactor = 1 << m_osStages;
		const double effectiveSr = static_cast<double>(m_sampleRate) * static_cast<double>(osFactor);
		const bool useDcBlock = (p.curve == ClipCurve::TubeAsym);
		const float invCeil = 1.0f / std::max(ceilingLin, 1e-5f);

		auto processSample = [&](float sample, size_t ch) noexcept -> float
		{
			switch (p.curve)
			{
			case ClipCurve::PurestDrive:
				return m_awState[ch].processPurestDrive(sample * invCeil, p.knee) * ceilingLin;
			case ClipCurve::Mackity:
				return m_awState[ch].processMackity(sample * invCeil, p.knee, effectiveSr) * ceilingLin;
			case ClipCurve::ClipOnly2:
				return m_awState[ch].processClipOnly2(sample * invCeil, effectiveSr) * ceilingLin;
			default:
				return shapeClipSample(sample, ceilingLin, p.curve, p.knee);
			}
		};

		float blockInPeak = 0.0f;
		float blockOutPeak = 0.0f;
		float blockDrivenPeak = 0.0f;
		float blockClippedPeak = 0.0f;

		alignas(16) std::array<float, kMaxOsFactor> osBuf{};

		for (int f = 0; f < frames; ++f)
		{
			const float dryL = buf[f][0];
			const float dryR = buf[f][1];
			float drivenStereo[2] = {dryL * driveLin, dryR * driveLin};
			float clippedStereo[2] = {0.0f, 0.0f};

			for (int ch = 0; ch < 2; ++ch)
			{
				const size_t chIdx = static_cast<size_t>(ch);
				const float inS = drivenStereo[ch];
				float outS = 0.0f;

				if (m_osStages == 0)
				{
					outS = processSample(inS, chIdx);
				}
				else
				{
					m_upsampler[chIdx].processSample(osBuf.data(), inS);
					for (int k = 0; k < osFactor; ++k)
					{
						osBuf[static_cast<size_t>(k)] = processSample(osBuf[static_cast<size_t>(k)], chIdx);
					}
					outS = m_downsampler[chIdx].processSample(osBuf.data());
				}

				if (useDcBlock)
				{
					const float dcOut = outS - m_dcX[chIdx] + m_dcR * m_dcY[chIdx];
					m_dcX[chIdx] = outS;
					m_dcY[chIdx] = dcOut;
					outS = dcOut;
				}

				clippedStereo[ch] = outS;
			}

			// Enforce ceiling on wet clipped signal after oversampling filter ripple / DC-shift
			clippedStereo[0] = std::clamp(clippedStereo[0], -ceilingLin, ceilingLin);
			clippedStereo[1] = std::clamp(clippedStereo[1], -ceilingLin, ceilingLin);

			const float outL = dry * dryL + wet * (clippedStereo[0] * outGainLin);
			const float outR = dry * dryR + wet * (clippedStereo[1] * outGainLin);
			buf[f][0] = outL;
			buf[f][1] = outR;

			const float preAbs = std::max(std::abs(drivenStereo[0]), std::abs(drivenStereo[1]));
			const float postAbs = std::max(std::abs(clippedStereo[0]), std::abs(clippedStereo[1]));
			blockInPeak = std::max(blockInPeak, std::max(std::abs(dryL), std::abs(dryR)));
			blockOutPeak = std::max(blockOutPeak, std::max(std::abs(outL), std::abs(outR)));
			blockDrivenPeak = std::max(blockDrivenPeak, preAbs);
			blockClippedPeak = std::max(blockClippedPeak, postAbs);
			m_waveformTap.pushFrame(preAbs, postAbs);
		}

		// Smooth atomic telemetry decay
		auto decayPeak = [](std::atomic<float>& atom, float current) noexcept {
			const float prev = atom.load(std::memory_order_relaxed);
			const float next = (current > prev) ? current : (prev * 0.85f + current * 0.15f);
			atom.store(next, std::memory_order_relaxed);
		};
		decayPeak(m_inPeak, blockInPeak);
		decayPeak(m_outPeak, blockOutPeak);

		float grDb = 0.0f;
		if (blockDrivenPeak > 1e-5f && blockClippedPeak < blockDrivenPeak)
		{
			grDb = 20.0f * std::log10(std::max(blockClippedPeak, 1e-6f) / blockDrivenPeak);
		}
		const float prevGr = m_grDb.load(std::memory_order_relaxed);
		const float nextGr = (grDb < prevGr) ? grDb : (prevGr * 0.82f + grDb * 0.18f);
		m_grDb.store(nextGr, std::memory_order_relaxed);
	}

	float inputPeak() const noexcept { return m_inPeak.load(std::memory_order_relaxed); }
	float outputPeak() const noexcept { return m_outPeak.load(std::memory_order_relaxed); }
	float gainReductionDb() const noexcept { return m_grDb.load(std::memory_order_relaxed); }
	const ClipWaveformTap& waveformTap() const noexcept { return m_waveformTap; }

private:
	float m_sampleRate = 44100.0f;
	int m_osStages = 1;
	float m_dcR = 0.9985f;
	ClipCurve m_lastCurve = ClipCurve::SoftTanh;
	std::array<float, 2> m_dcX = {0.0f, 0.0f};
	std::array<float, 2> m_dcY = {0.0f, 0.0f};
	std::array<airwindows::ClipperChannelState, 2> m_awState{};
	std::array<Upsampler<kMaxOsStages>, 2> m_upsampler;
	std::array<Downsampler<kMaxOsStages>, 2> m_downsampler;

	std::atomic<float> m_inPeak{0.0f};
	std::atomic<float> m_outPeak{0.0f};
	std::atomic<float> m_grDb{0.0f};
	ClipWaveformTap m_waveformTap;
};

} // namespace lmms

#endif // OPENLOOPS_SOFT_CLIPPER_DSP_H
