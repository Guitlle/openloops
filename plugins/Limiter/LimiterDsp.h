/*
 * LimiterDsp.h - Unified RT-safe Lookahead True-Peak Brickwall Limiter, Soft Clipper & ITU-R BS.1770 LUFS Meter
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

#ifndef OPENLOOPS_LIMITER_DSP_H
#define OPENLOOPS_LIMITER_DSP_H

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <numbers>

#include "OversamplingHelpers.h"
#include "SampleFrame.h"

namespace lmms
{

enum class LimiterMode : int
{
	Brickwall = 0, // Transparent lookahead brickwall peak / true-peak limiter
	SoftClip = 1,  // Smooth tanh soft clipper (Fruity Soft Clipper style)
	WarmSat = 2    // Asymmetric warm saturator + ceiling guard
};

//! Simple biquad used for ITU-R BS.1770-4 K-weighting (high-shelf pre-filter + RLB high-pass).
struct KWeightBiquad
{
	double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;
	double z1 = 0.0, z2 = 0.0;

	void reset() noexcept { z1 = 0.0; z2 = 0.0; }

	double process(double x) noexcept
	{
		const double y = b0 * x + z1;
		z1 = b1 * x - a1 * y + z2;
		z2 = b2 * x - a2 * y;
		return y;
	}
};

//! RT-safe ITU-R BS.1770-4 K-weighted Loudness Meter (Momentary 400ms, Short-Term 3s, Integrated, Max dBTP).
class LoudnessMeter
{
public:
	static constexpr int kShortTermBlocks = 30; // 30 * 100ms = 3.0s
	static constexpr int kMomentaryBlocks = 4;  // 4 * 100ms = 400ms

	void setup(double sampleRate) noexcept
	{
		m_sr = std::max(8000.0, sampleRate);
		m_samplesPerBlock = std::max(64, static_cast<int>(std::round(m_sr * 0.1)));

		// Stage 1: ITU-R BS.1770-4 high-shelf pre-filter (+4 dB above ~1.68 kHz)
		{
			constexpr double db = 3.999843853973347;
			constexpr double f0 = 1681.974450955533;
			constexpr double Q = 0.7071752369554196;
			const double K = std::tan(std::numbers::pi * f0 / m_sr);
			const double Vh = std::pow(10.0, db / 20.0);
			const double Vb = std::pow(Vh, 0.4996667741545416);
			const double a0 = 1.0 + K / Q + K * K;
			for (int ch = 0; ch < 2; ++ch)
			{
				auto& f = m_shelf[static_cast<size_t>(ch)];
				f.b0 = (Vh + Vb * K / Q + K * K) / a0;
				f.b1 = 2.0 * (K * K - Vh) / a0;
				f.b2 = (Vh - Vb * K / Q + K * K) / a0;
				f.a1 = 2.0 * (K * K - 1.0) / a0;
				f.a2 = (1.0 - K / Q + K * K) / a0;
				f.reset();
			}
		}

		// Stage 2: RLB high-pass filter (~38.135 Hz)
		{
			constexpr double f0 = 38.13547087602444;
			constexpr double Q = 0.5003270373238773;
			const double K = std::tan(std::numbers::pi * f0 / m_sr);
			const double a0 = 1.0 + K / Q + K * K;
			for (int ch = 0; ch < 2; ++ch)
			{
				auto& f = m_rlb[static_cast<size_t>(ch)];
				f.b0 = 1.0 / a0;
				f.b1 = -2.0 / a0;
				f.b2 = 1.0 / a0;
				f.a1 = 2.0 * (K * K - 1.0) / a0;
				f.a2 = (1.0 - K / Q + K * K) / a0;
				f.reset();
			}
		}

		resetMeasurements();
	}

	void resetMeasurements() noexcept
	{
		m_blockRing.fill(0.0);
		m_ringPos = 0;
		m_blockAccum = 0.0;
		m_blockSamples = 0;
		m_intEnergySum = 0.0;
		m_intBlockCount = 0;
		m_momentaryLufs.store(-70.0f, std::memory_order_relaxed);
		m_shortTermLufs.store(-70.0f, std::memory_order_relaxed);
		m_integratedLufs.store(-70.0f, std::memory_order_relaxed);
		m_truePeakDb.store(-70.0f, std::memory_order_relaxed);
	}

	void pushSample(float l, float r, float truePeakLin) noexcept
	{
		const double kl = m_rlb[0].process(m_shelf[0].process(static_cast<double>(l)));
		const double kr = m_rlb[1].process(m_shelf[1].process(static_cast<double>(r)));
		m_blockAccum += kl * kl + kr * kr;

		const float tpDb = (truePeakLin > 1e-6f) ? (20.0f * std::log10(truePeakLin)) : -70.0f;
		const float prevTp = m_truePeakDb.load(std::memory_order_relaxed);
		if (tpDb > prevTp)
		{
			m_truePeakDb.store(tpDb, std::memory_order_relaxed);
		}

		if (++m_blockSamples >= m_samplesPerBlock)
		{
			const double meanSq = m_blockAccum / static_cast<double>(m_blockSamples);
			m_blockRing[static_cast<size_t>(m_ringPos)] = meanSq;
			m_ringPos = (m_ringPos + 1) % kShortTermBlocks;
			m_blockAccum = 0.0;
			m_blockSamples = 0;

			auto avgLast = [&](int n) noexcept {
				double s = 0.0;
				for (int i = 1; i <= n; ++i)
				{
					const int idx = (m_ringPos - i + kShortTermBlocks) % kShortTermBlocks;
					s += m_blockRing[static_cast<size_t>(idx)];
				}
				return s / static_cast<double>(n);
			};

			auto toLufs = [](double energy) noexcept {
				return (energy > 1e-12) ? static_cast<float>(-0.691 + 10.0 * std::log10(energy)) : -70.0f;
			};

			const float mLufs = toLufs(avgLast(kMomentaryBlocks));
			const float sLufs = toLufs(avgLast(kShortTermBlocks));
			m_momentaryLufs.store(mLufs, std::memory_order_relaxed);
			m_shortTermLufs.store(sLufs, std::memory_order_relaxed);

			if (mLufs > -70.0f)
			{
				m_intEnergySum += meanSq;
				++m_intBlockCount;
				m_integratedLufs.store(toLufs(m_intEnergySum / static_cast<double>(m_intBlockCount)),
					std::memory_order_relaxed);
			}
		}
	}

	float momentaryLufs() const noexcept { return m_momentaryLufs.load(std::memory_order_relaxed); }
	float shortTermLufs() const noexcept { return m_shortTermLufs.load(std::memory_order_relaxed); }
	float integratedLufs() const noexcept { return m_integratedLufs.load(std::memory_order_relaxed); }
	float maxTruePeakDb() const noexcept { return m_truePeakDb.load(std::memory_order_relaxed); }

private:
	double m_sr = 44100.0;
	int m_samplesPerBlock = 4410;
	std::array<KWeightBiquad, 2> m_shelf{};
	std::array<KWeightBiquad, 2> m_rlb{};
	std::array<double, kShortTermBlocks> m_blockRing{};
	int m_ringPos = 0;
	double m_blockAccum = 0.0;
	int m_blockSamples = 0;
	double m_intEnergySum = 0.0;
	uint64_t m_intBlockCount = 0;

	std::atomic<float> m_momentaryLufs{-70.0f};
	std::atomic<float> m_shortTermLufs{-70.0f};
	std::atomic<float> m_integratedLufs{-70.0f};
	std::atomic<float> m_truePeakDb{-70.0f};
};

//! Lock-free scrolling history tap for Output Peak + Gain Reduction curve.
class LimiterHistoryTap
{
public:
	static constexpr int kHistorySize = 140;

	struct Bin
	{
		float outPeak = 0.0f;
		float grDb = 0.0f; // >= 0 dB reduction magnitude
	};

	void setSampleRate(double sr) noexcept
	{
		m_samplesPerBin = std::max(64, static_cast<int>(sr * 0.020));
	}

	void pushFrame(float outAbs, float grDbPos) noexcept
	{
		m_accPeak = std::max(m_accPeak, outAbs);
		m_accGr = std::max(m_accGr, grDbPos);
		if (++m_count >= m_samplesPerBin)
		{
			const uint32_t w = m_write.load(std::memory_order_relaxed);
			const size_t idx = w % kHistorySize;
			m_peakRing[idx].store(m_accPeak, std::memory_order_relaxed);
			m_grRing[idx].store(m_accGr, std::memory_order_relaxed);
			m_write.store(w + 1, std::memory_order_release);
			m_accPeak = 0.0f;
			m_accGr = 0.0f;
			m_count = 0;
		}
	}

	void snapshot(std::array<Bin, kHistorySize>& out) const noexcept
	{
		const uint32_t w = m_write.load(std::memory_order_acquire);
		for (int i = 0; i < kHistorySize; ++i)
		{
			const size_t idx = (w + static_cast<uint32_t>(i)) % kHistorySize;
			out[static_cast<size_t>(i)] = Bin{
				m_peakRing[idx].load(std::memory_order_relaxed),
				m_grRing[idx].load(std::memory_order_relaxed)
			};
		}
	}

	void reset() noexcept
	{
		for (auto& v : m_peakRing) { v.store(0.0f, std::memory_order_relaxed); }
		for (auto& v : m_grRing) { v.store(0.0f, std::memory_order_relaxed); }
		m_write.store(0, std::memory_order_release);
		m_accPeak = 0.0f;
		m_accGr = 0.0f;
		m_count = 0;
	}

private:
	std::array<std::atomic<float>, kHistorySize> m_peakRing{};
	std::array<std::atomic<float>, kHistorySize> m_grRing{};
	std::atomic<uint32_t> m_write{0};
	float m_accPeak = 0.0f;
	float m_accGr = 0.0f;
	int m_count = 0;
	int m_samplesPerBin = 882;
};

//! Fixed-capacity O(1) amortized monotonic sliding-window maximum deque (0 heap allocations, RT-safe).
template<int Capacity>
class SlidingMaxDeque
{
public:
	static constexpr int kMask = Capacity - 1;
	static_assert((Capacity & (Capacity - 1)) == 0, "Capacity must be a power of two");

	void reset() noexcept
	{
		m_head = 0;
		m_tail = 0;
		m_sampleCounter = 0;
	}

	float pushAndQuery(float value, int windowSamples) noexcept
	{
		const uint64_t now = ++m_sampleCounter;
		// Pop elements from back that are <= new value (can never be max while `now` is in window)
		while (m_head != m_tail)
		{
			const int back = (m_tail - 1) & kMask;
			if (m_val[static_cast<size_t>(back)] <= value)
			{
				m_tail = back;
			}
			else
			{
				break;
			}
		}

		// Push (now, value) at tail
		m_idx[static_cast<size_t>(m_tail)] = now;
		m_val[static_cast<size_t>(m_tail)] = value;
		m_tail = (m_tail + 1) & kMask;
		if (m_tail == m_head)
		{
			m_head = (m_head + 1) & kMask;
		}

		// Expire elements older than windowSamples from front
		const uint64_t minValid = (now > static_cast<uint64_t>(windowSamples))
			? (now - static_cast<uint64_t>(windowSamples))
			: 0;
		while (m_head != m_tail && m_idx[static_cast<size_t>(m_head)] < minValid)
		{
			m_head = (m_head + 1) & kMask;
		}

		return (m_head != m_tail) ? m_val[static_cast<size_t>(m_head)] : value;
	}

private:
	std::array<uint64_t, Capacity> m_idx{};
	std::array<float, Capacity> m_val{};
	int m_head = 0;
	int m_tail = 0;
	uint64_t m_sampleCounter = 0;
};

class StereoLimiterDsp
{
public:
	static constexpr int kMaxLookaheadSamples = 2048; // > 10 ms even at 192 kHz (power of 2)
	static constexpr int kRingMask = kMaxLookaheadSamples - 1;

	struct Params
	{
		float inputGainDb = 0.0f;   // -12 .. +24 dB
		float ceilingDb = -0.3f;    // -24 .. 0 dB
		float releaseMs = 80.0f;    // 5 .. 1000 ms
		float lookaheadMs = 2.0f;   // 0 .. 10 ms
		bool autoRelease = true;    // Program-dependent dual-stage release
		bool truePeak = true;       // 4x oversampled inter-sample True Peak detector
		LimiterMode mode = LimiterMode::Brickwall;
	};

	StereoLimiterDsp()
	{
		setup(44100.0);
	}

	void setup(double sampleRate) noexcept
	{
		m_sampleRate = sampleRate > 0.0 ? sampleRate : 44100.0;
		const float passband = std::min(HIIR_DEFAULT_PASSBAND, static_cast<float>(m_sampleRate) * 0.44f);
		for (int ch = 0; ch < 2; ++ch)
		{
			m_tpDetUpsampler[static_cast<size_t>(ch)].setup(2, static_cast<float>(m_sampleRate), passband);
		}
		m_meter.setup(m_sampleRate);
		m_history.setSampleRate(m_sampleRate);
		reset();
	}

	void reset() noexcept
	{
		m_delayBuf.fill(SampleFrame{0.0f, 0.0f});
		m_peakDeque.reset();
		m_writePos = 0;
		m_envelope = 1.0f;
		m_fastRelEnv = 1.0f;
		m_slowRelEnv = 1.0f;
		m_currentGainReductionDb.store(0.0f, std::memory_order_relaxed);
		m_outputPeakL.store(0.0f, std::memory_order_relaxed);
		m_outputPeakR.store(0.0f, std::memory_order_relaxed);
		m_history.reset();
		m_meter.resetMeasurements();
	}

	void requestMeterReset() noexcept
	{
		m_resetMetersRequested.store(true, std::memory_order_release);
	}

	static int computeLookaheadSamples(float lookaheadMs, double sampleRate) noexcept
	{
		if (lookaheadMs <= 0.0f || sampleRate <= 0.0) { return 0; }
		const int s = static_cast<int>(std::lround(static_cast<double>(lookaheadMs) * 0.001 * sampleRate));
		return std::clamp(s, 0, kMaxLookaheadSamples - 1);
	}

	void processBlock(SampleFrame* buf, int frames, double sampleRate, const Params& p) noexcept
	{
		if (!buf || frames <= 0) { return; }

		const double sr = sampleRate > 0.0 ? sampleRate : 44100.0;
		if (std::abs(sr - m_sampleRate) > 1.0)
		{
			setup(sr);
		}
		if (m_resetMetersRequested.exchange(false, std::memory_order_acq_rel))
		{
			m_meter.resetMeasurements();
		}

		const float inGain = std::pow(10.0f, std::clamp(p.inputGainDb, -24.0f, 36.0f) / 20.0f);
		const float ceiling = std::pow(10.0f, std::clamp(p.ceilingDb, -36.0f, 0.0f) / 20.0f);
		const float releaseSec = std::clamp(p.releaseMs, 5.0f, 2000.0f) * 0.001f;
		const float slowRelCoeff = std::exp(-1.0f / static_cast<float>(releaseSec * sr));
		const float fastRelCoeff = std::exp(-1.0f / static_cast<float>(std::max(0.005f, releaseSec * 0.35f) * sr));

		const int lookahead = (p.mode == LimiterMode::Brickwall)
			? computeLookaheadSamples(p.lookaheadMs, sr)
			: 0;
		const float attackCoeff = (lookahead > 0)
			? std::exp(-4.0f / static_cast<float>(lookahead))
			: 0.0f;

		float maxGrDb = 0.0f;
		float peakL = 0.0f;
		float peakR = 0.0f;
		alignas(16) std::array<float, 4> osL{};
		alignas(16) std::array<float, 4> osR{};

		for (int i = 0; i < frames; ++i)
		{
			float inL = buf[i][0] * inGain;
			float inR = buf[i][1] * inGain;
			if (!std::isfinite(inL)) { inL = 0.0f; }
			if (!std::isfinite(inR)) { inR = 0.0f; }

			float outL = inL;
			float outR = inR;
			float curGrDb = 0.0f;

			if (p.mode == LimiterMode::SoftClip)
			{
				const float invCeil = 1.0f / std::max(ceiling, 1e-6f);
				outL = std::tanh(inL * invCeil) * ceiling;
				outR = std::tanh(inR * invCeil) * ceiling;
				const float prePeak = std::max(std::abs(inL), std::abs(inR));
				const float postPeak = std::max(std::abs(outL), std::abs(outR));
				if (prePeak > postPeak && prePeak > 1e-6f)
				{
					curGrDb = 20.0f * std::log10(prePeak / std::max(postPeak, 1e-6f));
				}
			}
			else if (p.mode == LimiterMode::WarmSat)
			{
				auto warmShape = [ceiling](float x) noexcept {
					const float u = x / std::max(ceiling, 1e-6f);
					const float shaped = (u >= 0.0f)
						? std::tanh(u * 1.15f)
						: (u / (1.0f + 0.85f * std::abs(u)));
					return std::clamp(shaped, -1.0f, 1.0f) * ceiling;
				};
				outL = warmShape(inL);
				outR = warmShape(inR);
				const float prePeak = std::max(std::abs(inL), std::abs(inR));
				const float postPeak = std::max(std::abs(outL), std::abs(outR));
				if (prePeak > postPeak && prePeak > 1e-6f)
				{
					curGrDb = 20.0f * std::log10(prePeak / std::max(postPeak, 1e-6f));
				}
			}
			else
			{
				// Brickwall lookahead limiter with O(1) sliding-window max deque + optional 4x True Peak
				float samplePeak = std::max(std::abs(inL), std::abs(inR));
				if (p.truePeak)
				{
					m_tpDetUpsampler[0].processSample(osL.data(), inL);
					m_tpDetUpsampler[1].processSample(osR.data(), inR);
					for (int k = 0; k < 4; ++k)
					{
						samplePeak = std::max(samplePeak,
							std::max(std::abs(osL[static_cast<size_t>(k)]), std::abs(osR[static_cast<size_t>(k)])));
					}
				}

				m_delayBuf[static_cast<size_t>(m_writePos)] = SampleFrame{inL, inR};
				const float windowPeak = m_peakDeque.pushAndQuery(samplePeak, lookahead);

				const int readPos = (m_writePos - lookahead) & kRingMask;
				const SampleFrame delayed = m_delayBuf[static_cast<size_t>(readPos)];

				const float targetGain = (windowPeak > ceiling && windowPeak > 1e-6f)
					? (ceiling / windowPeak)
					: 1.0f;

				if (targetGain < m_envelope)
				{
					m_envelope = (lookahead > 0)
						? (attackCoeff * m_envelope + (1.0f - attackCoeff) * targetGain)
						: targetGain;
					const float delayedPeak = std::max(std::abs(delayed[0]), std::abs(delayed[1]));
					if (delayedPeak * m_envelope > ceiling && delayedPeak > 1e-6f)
					{
						m_envelope = ceiling / delayedPeak;
					}
					m_fastRelEnv = std::min(m_fastRelEnv, m_envelope);
					m_slowRelEnv = std::min(m_slowRelEnv, m_envelope);
				}
				else if (p.autoRelease)
				{
					m_fastRelEnv = fastRelCoeff * m_fastRelEnv + (1.0f - fastRelCoeff) * targetGain;
					m_slowRelEnv = slowRelCoeff * m_slowRelEnv + (1.0f - slowRelCoeff) * targetGain;
					m_envelope = std::min(m_fastRelEnv, 0.5f * (m_fastRelEnv + m_slowRelEnv));
				}
				else
				{
					m_envelope = slowRelCoeff * m_envelope + (1.0f - slowRelCoeff) * targetGain;
					m_fastRelEnv = m_envelope;
					m_slowRelEnv = m_envelope;
				}

				outL = std::clamp(delayed[0] * m_envelope, -ceiling, ceiling);
				outR = std::clamp(delayed[1] * m_envelope, -ceiling, ceiling);

				if (m_envelope < 0.9999f)
				{
					curGrDb = -20.0f * std::log10(std::max(m_envelope, 1e-6f));
				}

				m_writePos = (m_writePos + 1) & kRingMask;
			}

			buf[i][0] = outL;
			buf[i][1] = outR;

			const float outAbs = std::max(std::abs(outL), std::abs(outR));
			peakL = std::max(peakL, std::abs(outL));
			peakR = std::max(peakR, std::abs(outR));
			maxGrDb = std::max(maxGrDb, curGrDb);

			m_meter.pushSample(outL, outR, outAbs);
			m_history.pushFrame(outAbs, curGrDb);
		}

		m_currentGainReductionDb.store(maxGrDb, std::memory_order_relaxed);
		m_outputPeakL.store(peakL, std::memory_order_relaxed);
		m_outputPeakR.store(peakR, std::memory_order_relaxed);
	}

	float gainReductionDb() const noexcept { return m_currentGainReductionDb.load(std::memory_order_relaxed); }
	float outputPeakLeft() const noexcept { return m_outputPeakL.load(std::memory_order_relaxed); }
	float outputPeakRight() const noexcept { return m_outputPeakR.load(std::memory_order_relaxed); }
	const LoudnessMeter& loudnessMeter() const noexcept { return m_meter; }
	const LimiterHistoryTap& historyTap() const noexcept { return m_history; }

private:
	double m_sampleRate = 44100.0;
	std::array<SampleFrame, kMaxLookaheadSamples> m_delayBuf{};
	SlidingMaxDeque<kMaxLookaheadSamples> m_peakDeque;
	int m_writePos = 0;
	float m_envelope = 1.0f;
	float m_fastRelEnv = 1.0f;
	float m_slowRelEnv = 1.0f;

	std::array<Upsampler<3>, 2> m_tpDetUpsampler;
	LoudnessMeter m_meter;
	LimiterHistoryTap m_history;

	std::atomic<float> m_currentGainReductionDb{0.0f};
	std::atomic<float> m_outputPeakL{0.0f};
	std::atomic<float> m_outputPeakR{0.0f};
	std::atomic<bool> m_resetMetersRequested{false};
};

} // namespace lmms

#endif // OPENLOOPS_LIMITER_DSP_H
