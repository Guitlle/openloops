/*
 * LimiterDsp.h - RT-safe Lookahead True-Peak Brickwall Limiter + ITU-R BS.1770 LUFS Meter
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

struct LimiterParams
{
	float gainDb = 0.0f;       // 0 .. +24 dB input drive into limiter
	float ceilingDb = -0.3f;   // -12 .. 0 dB brickwall ceiling
	float releaseMs = 120.0f;  // 10 .. 1000 ms
	bool autoRelease = true;
	bool truePeak = true;      // 4x oversampled inter-sample true peak detector
	float softClip = 0.0f;     // 0 .. 1.0 subtle transient soft-clipping before limiting
};

//! Simple biquad used for ITU-R BS.1770-4 K-weighting (pre-filter shelf + RLB high-pass).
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
		m_samplesPerBlock = std::max(64, static_cast<int>(std::round(m_sr * 0.1))); // 100 ms blocks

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

			const double mEnergy = avgLast(kMomentaryBlocks);
			const double sEnergy = avgLast(kShortTermBlocks);
			const float mLufs = toLufs(mEnergy);
			const float sLufs = toLufs(sEnergy);

			m_momentaryLufs.store(mLufs, std::memory_order_relaxed);
			m_shortTermLufs.store(sLufs, std::memory_order_relaxed);

			// Absolute gate at -70 LUFS for integrated loudness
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
		float grDb = 0.0f; // <= 0 dB
	};

	void setSampleRate(float sr) noexcept
	{
		m_samplesPerBin = std::max(64, static_cast<int>(sr * 0.020f)); // 20 ms per bin
	}

	void pushFrame(float outAbs, float grDb) noexcept
	{
		m_accPeak = std::max(m_accPeak, outAbs);
		m_accGr = std::min(m_accGr, grDb);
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

class LimiterDsp
{
public:
	static constexpr int kMaxLookahead = 512; // > 5 ms @ 96 kHz
	static constexpr int kRingSize = 1024;    // power of 2
	static constexpr int kRingMask = kRingSize - 1;
	static constexpr float kLookaheadMs = 3.0f;

	LimiterDsp()
	{
		setup(44100.0f);
	}

	void setup(float sampleRate) noexcept
	{
		m_sampleRate = std::max(8000.0f, sampleRate);
		m_lookahead = std::clamp(static_cast<int>(std::round(m_sampleRate * (kLookaheadMs * 0.001f))), 16, kMaxLookahead);
		const float passband = std::min(HIIR_DEFAULT_PASSBAND, m_sampleRate * 0.44f);
		for (int ch = 0; ch < 2; ++ch)
		{
			m_tpUpsampler[static_cast<size_t>(ch)].setup(2, m_sampleRate, passband); // 4x true-peak detector
		}
		m_meter.setup(m_sampleRate);
		m_history.setSampleRate(m_sampleRate);
		reset();
	}

	void reset() noexcept
	{
		m_delayBuf.fill(SampleFrame{0.0f, 0.0f});
		m_peakBuf.fill(0.0f);
		m_writePos = 0;
		m_gainEnv = 1.0f;
		m_fastRelEnv = 1.0f;
		m_slowRelEnv = 1.0f;
		m_grDb.store(0.0f, std::memory_order_relaxed);
		m_history.reset();
		m_meter.resetMeasurements();
	}

	int lookaheadSamples() const noexcept { return m_lookahead; }

	void requestMeterReset() noexcept
	{
		m_resetMetersRequested.store(true, std::memory_order_release);
	}

	void processBlock(SampleFrame* buf, int frames, const LimiterParams& p, float sampleRate) noexcept
	{
		if (!buf || frames <= 0) { return; }

		if (std::abs(sampleRate - m_sampleRate) > 1.0f)
		{
			setup(sampleRate);
		}
		if (m_resetMetersRequested.exchange(false, std::memory_order_acq_rel))
		{
			m_meter.resetMeasurements();
		}

		const float driveLin = std::pow(10.0f, std::clamp(p.gainDb, 0.0f, 24.0f) / 20.0f);
		const float ceilLin = std::pow(10.0f, std::clamp(p.ceilingDb, -12.0f, 0.0f) / 20.0f);
		const float softClipAmt = std::clamp(p.softClip, 0.0f, 1.0f);

		// Attack smoothly ramps down over the lookahead window
		const float attackCoeff = std::exp(-4.0f / static_cast<float>(std::max(1, m_lookahead)));
		const float relSec = std::clamp(p.releaseMs, 10.0f, 1000.0f) * 0.001f;
		const float fastRelCoeff = std::exp(-1.0f / (std::max(0.01f, relSec * 0.35f) * m_sampleRate));
		const float slowRelCoeff = std::exp(-1.0f / (std::max(0.02f, relSec) * m_sampleRate));

		float blockMinGrDb = 0.0f;
		alignas(16) std::array<float, 4> osL{};
		alignas(16) std::array<float, 4> osR{};

		for (int f = 0; f < frames; ++f)
		{
			float inL = buf[f][0] * driveLin;
			float inR = buf[f][1] * driveLin;

			// Optional subtle soft-clipping before limiting to tame needle transients
			if (softClipAmt > 1e-4f)
			{
				const float clipThresh = ceilLin * (1.8f - 0.8f * softClipAmt);
				auto soft = [clipThresh](float x) noexcept {
					return clipThresh * std::tanh(x / std::max(clipThresh, 1e-5f));
				};
				inL = inL * (1.0f - softClipAmt) + soft(inL) * softClipAmt;
				inR = inR * (1.0f - softClipAmt) + soft(inR) * softClipAmt;
			}

			// Detect sample peak or 4x True Peak
			float detPeak = std::max(std::abs(inL), std::abs(inR));
			if (p.truePeak)
			{
				m_tpUpsampler[0].processSample(osL.data(), inL);
				m_tpUpsampler[1].processSample(osR.data(), inR);
				for (int k = 0; k < 4; ++k)
				{
					detPeak = std::max(detPeak, std::max(std::abs(osL[static_cast<size_t>(k)]), std::abs(osR[static_cast<size_t>(k)])));
				}
			}

			// Push into lookahead delay ring
			m_delayBuf[static_cast<size_t>(m_writePos)] = SampleFrame{inL, inR};
			m_peakBuf[static_cast<size_t>(m_writePos)] = detPeak;

			// Find maximum detected peak over the lookahead window [writePos - lookahead + 1 .. writePos]
			float windowPeak = 0.0f;
			for (int k = 0; k < m_lookahead; ++k)
			{
				const int idx = (m_writePos - k) & kRingMask;
				windowPeak = std::max(windowPeak, m_peakBuf[static_cast<size_t>(idx)]);
			}

			const float targetGain = (windowPeak > ceilLin) ? (ceilLin / windowPeak) : 1.0f;

			if (targetGain < m_gainEnv)
			{
				// Fast lookahead attack
				m_gainEnv = targetGain + attackCoeff * (m_gainEnv - targetGain);
				m_fastRelEnv = std::min(m_fastRelEnv, m_gainEnv);
				m_slowRelEnv = std::min(m_slowRelEnv, m_gainEnv);
			}
			else
			{
				if (p.autoRelease)
				{
					// Program-dependent dual-stage release: fast on transients, smooth on sustained limiting
					m_fastRelEnv = targetGain + fastRelCoeff * (m_fastRelEnv - targetGain);
					m_slowRelEnv = targetGain + slowRelCoeff * (m_slowRelEnv - targetGain);
					m_gainEnv = std::min(m_fastRelEnv, 0.5f * (m_fastRelEnv + m_slowRelEnv));
				}
				else
				{
					m_gainEnv = targetGain + slowRelCoeff * (m_gainEnv - targetGain);
					m_fastRelEnv = m_gainEnv;
					m_slowRelEnv = m_gainEnv;
				}
			}

			// Read delayed sample from lookahead ring
			const int readPos = (m_writePos - m_lookahead) & kRingMask;
			const SampleFrame delayed = m_delayBuf[static_cast<size_t>(readPos)];
			m_writePos = (m_writePos + 1) & kRingMask;

			// Guarantee strict brickwall ceiling even on instantaneous step impulses
			const float outL = std::clamp(delayed[0] * m_gainEnv, -ceilLin, ceilLin);
			const float outR = std::clamp(delayed[1] * m_gainEnv, -ceilLin, ceilLin);
			buf[f][0] = outL;
			buf[f][1] = outR;

			const float outAbs = std::max(std::abs(outL), std::abs(outR));
			const float grDb = (m_gainEnv < 0.9999f) ? (20.0f * std::log10(std::max(m_gainEnv, 1e-5f))) : 0.0f;
			blockMinGrDb = std::min(blockMinGrDb, grDb);

			m_meter.pushSample(outL, outR, outAbs);
			m_history.pushFrame(outAbs, grDb);
		}

		const float prevGr = m_grDb.load(std::memory_order_relaxed);
		const float nextGr = (blockMinGrDb < prevGr) ? blockMinGrDb : (prevGr * 0.85f + blockMinGrDb * 0.15f);
		m_grDb.store(nextGr, std::memory_order_relaxed);
	}

	float gainReductionDb() const noexcept { return m_grDb.load(std::memory_order_relaxed); }
	const LoudnessMeter& loudnessMeter() const noexcept { return m_meter; }
	const LimiterHistoryTap& historyTap() const noexcept { return m_history; }

private:
	float m_sampleRate = 44100.0f;
	int m_lookahead = 132;
	std::array<SampleFrame, kRingSize> m_delayBuf{};
	std::array<float, kRingSize> m_peakBuf{};
	int m_writePos = 0;

	float m_gainEnv = 1.0f;
	float m_fastRelEnv = 1.0f;
	float m_slowRelEnv = 1.0f;

	std::array<Upsampler<3>, 2> m_tpUpsampler; // 2 stages = 4x oversampling
	LoudnessMeter m_meter;
	LimiterHistoryTap m_history;
	std::atomic<float> m_grDb{0.0f};
	std::atomic<bool> m_resetMetersRequested{false};
};

} // namespace lmms

#endif // OPENLOOPS_LIMITER_DSP_H
