/*
 * WaveForgeDsp.h - RT-safe Dual-Oscillator Wavetable Synthesizer Engine
 *                  Band-limited mipmapped wavetables, 8 Phase/Spectral Warp modes,
 *                  Stereo Unison, 2D Morph Pad, 8-Step Tempo-Synced Wave Sequencer,
 *                  ZDF Multi-Mode/Formant Filter, and Audio-to-Wavetable Forge.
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

#ifndef OPENLOOPS_WAVEFORGE_DSP_H
#define OPENLOOPS_WAVEFORGE_DSP_H

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <numbers>

#include "LmmsCommonMacros.h"
#include "SampleFrame.h"

namespace lmms
{

enum class WaveForgeWarpMode : int
{
	Off = 0,
	Pwm = 1,
	Bend = 2,
	Sync = 3,
	Fold = 4,
	Formant = 5,
	FmBtoA = 6,
	RmBtoA = 7
};

enum class WaveForgeFilterMode : int
{
	Lp12 = 0,
	Lp24 = 1,
	Hp12 = 2,
	Hp24 = 3,
	Bp12 = 4,
	Notch = 5,
	Formant = 6
};

enum class WaveForgeMorphMode : int
{
	Vector4Corner = 0,
	WaveAxWaveB = 1,
	WarpXFilter = 2
};

enum class WaveForgeSeqTarget : int
{
	OscABPos = 0,
	OscAPos = 1,
	MorphX = 2,
	FilterCutoff = 3
};

struct WaveForgeWavetableBank
{
	static constexpr int kNumFrames = 16;
	static constexpr int kTableSize = 512;
	static constexpr int kTableMask = kTableSize - 1;
	static constexpr int kNumMips = 8;

	// Guard sample [kTableSize] == [0] enables branchless linear interpolation
	std::array<std::array<std::array<float, kTableSize + 1>, kNumMips>, kNumFrames> mips{};
	std::array<std::array<float, kTableSize>, kNumFrames> rawFrames{};
};

// Off-RT utility: Radix-2 FFT + Band-Limited Mipmap & Procedural/Audio Wavetable Builder
class WaveForgeTableBuilder
{
public:
	static constexpr int kFactoryBankCount = 6;

	static void buildMipmaps(WaveForgeWavetableBank& bank) noexcept
	{
		constexpr int N = WaveForgeWavetableBank::kTableSize;
		std::array<float, N> re{};
		std::array<float, N> im{};
		std::array<float, N> fRe{};
		std::array<float, N> fIm{};

		// Harmonic limits per mip octave (mip 0 = full 255 harmonics, mip 7 = 1 fundamental)
		static constexpr int kMaxHarmonic[WaveForgeWavetableBank::kNumMips] = {
			255, 127, 63, 31, 15, 7, 3, 1
		};

		for (int frame = 0; frame < WaveForgeWavetableBank::kNumFrames; ++frame)
		{
			auto& raw = bank.rawFrames[static_cast<size_t>(frame)];
			// Remove DC offset and normalize raw frame to [-1, 1]
			double mean = 0.0;
			for (int i = 0; i < N; ++i) { mean += static_cast<double>(raw[static_cast<size_t>(i)]); }
			mean /= static_cast<double>(N);

			float peak = 0.0f;
			for (int i = 0; i < N; ++i)
			{
				const float v = std::isfinite(raw[static_cast<size_t>(i)])
					? static_cast<float>(static_cast<double>(raw[static_cast<size_t>(i)]) - mean)
					: 0.0f;
				raw[static_cast<size_t>(i)] = v;
				peak = std::max(peak, std::abs(v));
			}
			const float invPeak = (peak > 1e-5f) ? (1.0f / peak) : 1.0f;
			for (int i = 0; i < N; ++i)
			{
				raw[static_cast<size_t>(i)] *= invPeak;
				re[static_cast<size_t>(i)] = raw[static_cast<size_t>(i)];
				im[static_cast<size_t>(i)] = 0.0f;
			}

			fft(re.data(), im.data(), N, false);

			// Zero DC bin and Nyquist bin
			re[0] = 0.0f;
			im[0] = 0.0f;
			re[N / 2] = 0.0f;
			im[N / 2] = 0.0f;

			for (int mip = 0; mip < WaveForgeWavetableBank::kNumMips; ++mip)
			{
				const int maxH = kMaxHarmonic[mip];
				fRe.fill(0.0f);
				fIm.fill(0.0f);

				for (int h = 1; h <= maxH && h < N / 2; ++h)
				{
					// Gentle rolloff on top 2 harmonics of each mip to prevent Gibbs ringing
					float win = 1.0f;
					if (maxH >= 7 && h > maxH - 2)
					{
						const float t = static_cast<float>(maxH - h + 1) / 3.0f;
						win = 0.5f - 0.5f * std::cos(t * std::numbers::pi_v<float>);
					}
					fRe[static_cast<size_t>(h)] = re[static_cast<size_t>(h)] * win;
					fIm[static_cast<size_t>(h)] = im[static_cast<size_t>(h)] * win;
					fRe[static_cast<size_t>(N - h)] = re[static_cast<size_t>(N - h)] * win;
					fIm[static_cast<size_t>(N - h)] = im[static_cast<size_t>(N - h)] * win;
				}

				fft(fRe.data(), fIm.data(), N, true);

				auto& dst = bank.mips[static_cast<size_t>(frame)][static_cast<size_t>(mip)];
				float mipPeak = 0.0f;
				for (int i = 0; i < N; ++i)
				{
					mipPeak = std::max(mipPeak, std::abs(fRe[static_cast<size_t>(i)]));
				}
				const float norm = (mipPeak > 1.05f) ? (1.0f / mipPeak) : 1.0f;
				for (int i = 0; i < N; ++i)
				{
					dst[static_cast<size_t>(i)] = fRe[static_cast<size_t>(i)] * norm;
				}
				dst[static_cast<size_t>(N)] = dst[0];
			}
		}
	}

	static void buildFactoryBank(int bankIndex, WaveForgeWavetableBank& out) noexcept
	{
		constexpr int F = WaveForgeWavetableBank::kNumFrames;
		constexpr int N = WaveForgeWavetableBank::kTableSize;
		constexpr float kTwoPi = 2.0f * std::numbers::pi_v<float>;
		const int idx = std::clamp(bankIndex, 0, kFactoryBankCount - 1);

		for (int f = 0; f < F; ++f)
		{
			const float u = static_cast<float>(f) / static_cast<float>(F - 1);
			auto& dst = out.rawFrames[static_cast<size_t>(f)];

			for (int i = 0; i < N; ++i)
			{
				const float p = static_cast<float>(i) / static_cast<float>(N);
				const float ph = p * kTwoPi;
				float s = 0.0f;

				switch (idx)
				{
					case 0: // Basic Morph: Sine -> Triangle -> Saw -> Square -> Narrow Pulse
					{
						const float sine = std::sin(ph);
						const float tri = 1.0f - 4.0f * std::abs(p - 0.5f);
						const float saw = 1.0f - 2.0f * p;
						const float sqr = (p < 0.5f) ? 1.0f : -1.0f;
						const float pulse = (p < 0.18f) ? 1.0f : -1.0f;
						const float seg = u * 4.0f;
						if (seg < 1.0f) { s = sine + (tri - sine) * seg; }
						else if (seg < 2.0f) { s = tri + (saw - tri) * (seg - 1.0f); }
						else if (seg < 3.0f) { s = saw + (sqr - saw) * (seg - 2.0f); }
						else { s = sqr + (pulse - sqr) * (seg - 3.0f); }
						break;
					}
					case 1: // Analog Warm: Saturated Moog/Juno brass & sub-weighted saw
					{
						const float saw = 1.0f - 2.0f * p;
						const float sub = std::sin(ph);
						const float fifth = std::sin(ph * 3.0f) * 0.45f;
						const float warm = std::tanh((saw * (0.7f + 2.4f * u) + sub * (0.8f - 0.5f * u) + fifth * u));
						const float asym = std::sin(ph + u * 1.4f * std::sin(ph * 2.0f));
						s = warm * 0.72f + asym * 0.28f;
						break;
					}
					case 2: // Vocal Formants: Spectral vowel morph Oo -> Oh -> Ah -> Eh -> Ee
					{
						// Gaussian formant harmonic envelopes over 1..32 harmonics
						const float f1 = 2.2f + u * 5.5f;   // 1st formant harmonic center
						const float f2 = 6.0f + std::sin(u * std::numbers::pi_v<float>) * 12.0f + u * 6.0f;
						const float f3 = 18.0f + u * 8.0f;
						float acc = 0.55f * std::sin(ph);
						for (int h = 2; h <= 28; ++h)
						{
							const float hf = static_cast<float>(h);
							const float g1 = std::exp(-0.5f * std::pow((hf - f1) / 1.4f, 2.0f));
							const float g2 = 0.75f * std::exp(-0.5f * std::pow((hf - f2) / 2.2f, 2.0f));
							const float g3 = 0.45f * std::exp(-0.5f * std::pow((hf - f3) / 3.0f, 2.0f));
							acc += (g1 + g2 + g3) * std::sin(ph * hf) / std::sqrt(hf);
						}
						s = acc;
						break;
					}
					case 3: // FM Glass: DX crystalline bell & electric piano ratios
					{
						const float modRatio = (u < 0.33f) ? 2.0f : ((u < 0.66f) ? 3.0f : 5.0f);
						const float localU = std::fmod(u * 3.0f, 1.0f);
						const float idx1 = 0.4f + 4.2f * localU;
						const float idx2 = 0.2f + 2.5f * u;
						const float m2 = std::sin(ph * (modRatio + 2.0f)) * idx2;
						s = std::sin(ph + std::sin(ph * modRatio + m2) * idx1)
							+ 0.35f * u * std::sin(ph * 4.0f + std::sin(ph * 7.0f) * 1.6f);
						break;
					}
					case 4: // Acid Growl: Resonant wavefolded bass & dubstep growl
					{
						const float carrier = std::sin(ph) * (1.2f + 3.8f * u);
						const float folded = std::sin(carrier * std::numbers::pi_v<float> * 0.85f);
						const float resFreq = 3.0f + 13.0f * u;
						const float res = std::sin(ph * resFreq) * (0.5f - 0.5f * std::cos(ph));
						s = std::tanh(folded * 0.75f + res * (0.35f + 0.65f * u) * 1.4f);
						break;
					}
					case 5: // Chiptune Retro: Stepped 4-bit waveforms, pulse duties & metallic NES/SID
					default:
					{
						const float duty = 0.5f - 0.38f * u;
						float rawChip = (p < duty) ? 0.85f : -0.85f;
						if (u > 0.35f && u < 0.7f)
						{
							const float tri = 1.0f - 4.0f * std::abs(p - 0.5f);
							const float qTri = std::round(tri * 7.0f) / 7.0f;
							const float blend = (u - 0.35f) / 0.35f;
							rawChip = rawChip * (1.0f - blend) + qTri * blend;
						}
						else if (u >= 0.7f)
						{
							const float blend = (u - 0.7f) / 0.3f;
							const float ring = ((p < 0.25f) ? 1.0f : -1.0f) * std::sin(ph * (5.0f + 7.0f * blend));
							const float qRing = std::round(ring * 6.0f) / 6.0f;
							rawChip = rawChip * (1.0f - blend) + qRing * blend;
						}
						s = rawChip;
						break;
					}
				}
				dst[static_cast<size_t>(i)] = s;
			}
		}
		buildMipmaps(out);
	}

	// Build a 16-frame wavetable from ANY single-cycle shape or full audio/mic capture
	static bool buildBankFromAudio(
		const float* monoSamples, size_t numSamples, double sampleRate, WaveForgeWavetableBank& out) noexcept
	{
		if (!monoSamples || numSamples < 16) { return false; }
		constexpr int F = WaveForgeWavetableBank::kNumFrames;
		constexpr int N = WaveForgeWavetableBank::kTableSize;

		// Case 1: Single-cycle or short waveform file (e.g., data/samples/shapes/*.wav)
		if (numSamples <= 4096)
		{
			std::array<float, N> baseCycle{};
			for (int i = 0; i < N; ++i)
			{
				const double pos = (static_cast<double>(i) / static_cast<double>(N)) * static_cast<double>(numSamples);
				const size_t i0 = static_cast<size_t>(pos) % numSamples;
				const size_t i1 = (i0 + 1) % numSamples;
				const float frac = static_cast<float>(pos - std::floor(pos));
				const float a = std::isfinite(monoSamples[i0]) ? monoSamples[i0] : 0.0f;
				const float b = std::isfinite(monoSamples[i1]) ? monoSamples[i1] : 0.0f;
				baseCycle[static_cast<size_t>(i)] = a + (b - a) * frac;
			}

			// Create a smooth 16-frame morph: pure fundamental -> original shape -> wavefolded bright
			for (int f = 0; f < F; ++f)
			{
				const float u = static_cast<float>(f) / static_cast<float>(F - 1);
				auto& dst = out.rawFrames[static_cast<size_t>(f)];
				for (int i = 0; i < N; ++i)
				{
					const float ph = (static_cast<float>(i) / static_cast<float>(N)) * 2.0f * std::numbers::pi_v<float>;
					const float orig = baseCycle[static_cast<size_t>(i)];
					if (u < 0.5f)
					{
						const float t = u * 2.0f;
						dst[static_cast<size_t>(i)] = std::sin(ph) * (1.0f - t) + orig * t;
					}
					else
					{
						const float t = (u - 0.5f) * 2.0f;
						const float drive = 1.0f + 2.8f * t;
						const float folded = std::sin(orig * drive * 1.45f);
						dst[static_cast<size_t>(i)] = orig * (1.0f - t * 0.7f) + folded * (t * 0.7f);
					}
				}
			}
			buildMipmaps(out);
			return true;
		}

		// Case 2: Multi-cycle audio file or live Mic capture -> pitch-synchronous slice extraction
		// Find active signal span (skip leading/trailing silence)
		float globalPeak = 0.0f;
		for (size_t i = 0; i < numSamples; ++i)
		{
			if (std::isfinite(monoSamples[i]))
			{
				globalPeak = std::max(globalPeak, std::abs(monoSamples[i]));
			}
		}
		if (globalPeak < 1e-5f) { return false; }

		const float thresh = globalPeak * 0.06f;
		size_t activeStart = 0;
		size_t activeEnd = numSamples - 1;
		while (activeStart < numSamples - 1 && std::abs(monoSamples[activeStart]) < thresh) { ++activeStart; }
		while (activeEnd > activeStart + 512 && std::abs(monoSamples[activeEnd]) < thresh) { --activeEnd; }
		const size_t activeLen = activeEnd - activeStart;

		// Estimate fundamental period using normalized autocorrelation near the center of the active region
		const size_t estCenter = activeStart + activeLen / 2;
		const size_t winLen = std::min<size_t>(1024, activeLen / 2);
		const size_t minLag = std::max<size_t>(32, static_cast<size_t>(sampleRate / 1200.0));
		const size_t maxLag = std::min<size_t>(std::max<size_t>(minLag + 1, static_cast<size_t>(sampleRate / 55.0)), winLen);
		size_t bestLag = std::clamp<size_t>(static_cast<size_t>(sampleRate / 220.0), minLag, maxLag);
		double bestCorr = -1e18;
		if (estCenter + maxLag + 256 < numSamples)
		{
			const size_t cmpLen = std::min<size_t>(512, numSamples - estCenter - maxLag);
			for (size_t lag = minLag; lag <= maxLag; ++lag)
			{
				double dot = 0.0;
				double diffSq = 0.0;
				for (size_t k = 0; k < cmpLen; ++k)
				{
					const double a = monoSamples[estCenter + k];
					const double b = monoSamples[estCenter + k + lag];
					dot += a * b;
					const double d = a - b;
					diffSq += d * d;
				}
				const double score = dot - 0.5 * diffSq;
				if (score > bestCorr)
				{
					bestCorr = score;
					bestLag = lag;
				}
			}
		}

		// Extract 16 evenly spaced cycles across active span, snapping each to an upward zero-crossing
		const size_t usableSpan = (activeLen > bestLag + 16) ? (activeLen - bestLag - 1) : 1;
		for (int f = 0; f < F; ++f)
		{
			size_t start = activeStart + (usableSpan * static_cast<size_t>(f)) / static_cast<size_t>(F);
			// Search up to one period ahead for a clean upward zero crossing
			const size_t searchEnd = std::min(start + bestLag, numSamples - bestLag - 2);
			for (size_t s = start; s < searchEnd; ++s)
			{
				if (monoSamples[s] <= 0.0f && monoSamples[s + 1] > 0.0f)
				{
					start = s;
					break;
				}
			}

			auto& dst = out.rawFrames[static_cast<size_t>(f)];
			for (int i = 0; i < N; ++i)
			{
				const double fracPos = static_cast<double>(start) + (static_cast<double>(i) / static_cast<double>(N)) * static_cast<double>(bestLag);
				const size_t i0 = std::min(static_cast<size_t>(fracPos), numSamples - 2);
				const float frac = static_cast<float>(fracPos - std::floor(fracPos));
				const float v = monoSamples[i0] + (monoSamples[i0 + 1] - monoSamples[i0]) * frac;
				// Gentle edge taper at first/last 8 samples so cycles loop cleanly without buzz
				float taper = 1.0f;
				if (i < 8) { taper = static_cast<float>(i) / 8.0f; }
				else if (i >= N - 8) { taper = static_cast<float>(N - 1 - i) / 8.0f; }
				dst[static_cast<size_t>(i)] = std::isfinite(v) ? (v * taper) : 0.0f;
			}
		}
		buildMipmaps(out);
		return true;
	}

private:
	static void fft(float* re, float* im, int n, bool inverse) noexcept
	{
		// Bit-reversal permutation
		int j = 0;
		for (int i = 0; i < n; ++i)
		{
			if (i < j)
			{
				std::swap(re[i], re[j]);
				std::swap(im[i], im[j]);
			}
			int bit = n >> 1;
			while (bit > 0 && (j & bit))
			{
				j ^= bit;
				bit >>= 1;
			}
			j |= bit;
		}

		// Cooley-Tukey iterative radix-2 butterflies
		for (int len = 2; len <= n; len <<= 1)
		{
			const float ang = (inverse ? 2.0f : -2.0f) * std::numbers::pi_v<float> / static_cast<float>(len);
			const float wlenRe = std::cos(ang);
			const float wlenIm = std::sin(ang);
			for (int i = 0; i < n; i += len)
			{
				float wRe = 1.0f;
				float wIm = 0.0f;
				const int half = len >> 1;
				for (int k = 0; k < half; ++k)
				{
					const int uIdx = i + k;
					const int vIdx = uIdx + half;
					const float uRe = re[uIdx];
					const float uIm = im[uIdx];
					const float vRe = re[vIdx] * wRe - im[vIdx] * wIm;
					const float vIm = re[vIdx] * wIm + im[vIdx] * wRe;
					re[uIdx] = uRe + vRe;
					im[uIdx] = uIm + vIm;
					re[vIdx] = uRe - vRe;
					im[vIdx] = uIm - vIm;
					const float nextWRe = wRe * wlenRe - wIm * wlenIm;
					wIm = wRe * wlenIm + wIm * wlenRe;
					wRe = nextWRe;
				}
			}
		}

		if (inverse)
		{
			const float invN = 1.0f / static_cast<float>(n);
			for (int i = 0; i < n; ++i)
			{
				re[i] *= invN;
				im[i] *= invN;
			}
		}
	}
};

// ============================================================================
// Pure RT-safe Polyphonic Wavetable Synth DSP Engine
// ============================================================================
class WaveForgeDsp
{
public:
	static constexpr int kMaxVoices = 16;
	static constexpr int kMaxUnison = 7;
	static constexpr int kSeqMaxSteps = 8;
	static constexpr int kScopeSize = 64;

	struct Params
	{
		// Oscillator A
		const WaveForgeWavetableBank* bankA = nullptr;
		float oscAPos = 0.2f;       // 0..1
		WaveForgeWarpMode oscAWarpMode = WaveForgeWarpMode::Off;
		float oscAWarpAmt = 0.0f;   // 0..1
		int oscAOctave = 0;         // -2..+2
		int oscASemi = 0;           // -12..+12
		int oscAUnison = 1;         // 1..7
		float oscADetune = 0.25f;   // 0..1
		float oscASpread = 0.65f;   // 0..1
		float oscALevel = 0.85f;    // 0..1

		// Oscillator B
		const WaveForgeWavetableBank* bankB = nullptr;
		float oscBPos = 0.5f;       // 0..1
		WaveForgeWarpMode oscBWarpMode = WaveForgeWarpMode::Off;
		float oscBWarpAmt = 0.0f;   // 0..1
		int oscBOctave = 0;         // -2..+2
		int oscBSemi = 0;           // -12..+12
		int oscBUnison = 1;         // 1..7
		float oscBDetune = 0.25f;   // 0..1
		float oscBSpread = 0.65f;   // 0..1
		float oscBLevel = 0.45f;    // 0..1

		// Sub & Noise
		float subLevel = 0.2f;      // 0..1
		int subOctave = -1;         // -2..-1
		float noiseLevel = 0.0f;    // 0..1

		// 2D Morph Pad (automatable & ModulatorRack-targetable)
		float morphX = 0.5f;        // 0..1
		float morphY = 0.5f;        // 0..1
		WaveForgeMorphMode morphMode = WaveForgeMorphMode::Vector4Corner;

		// Tempo-Synced 8-Step Wave Sequencer
		bool wseqEnabled = false;
		int wseqSteps = 8;          // 2..8
		int wseqRateIdx = 3;        // 0=1/1, 1=1/2, 2=1/4, 3=1/8, 4=1/8T, 5=1/16, 6=1/32
		float wseqGlide = 0.25f;    // 0..1
		WaveForgeSeqTarget wseqTarget = WaveForgeSeqTarget::OscABPos;
		std::array<float, kSeqMaxSteps> wseqWave = {0.1f, 0.35f, 0.7f, 0.45f, 0.9f, 0.6f, 0.25f, 0.8f};
		std::array<float, kSeqMaxSteps> wseqPitch = {0.0f, 0.0f, 7.0f, 0.0f, 12.0f, 7.0f, 0.0f, 5.0f};

		// ZDF Multi-Mode / Formant Filter
		WaveForgeFilterMode filterMode = WaveForgeFilterMode::Lp24;
		float filterCutoffHz = 6500.0f; // 20..20000
		float filterRes = 0.2f;         // 0..1
		float filterDriveDb = 0.0f;     // 0..18
		float filterKeytrack = 0.35f;   // 0..1
		float filterEnvAmt = 0.35f;     // -1..+1

		// Amp Envelope (ENV 1)
		float ampAttackSec = 0.008f;
		float ampDecaySec = 0.35f;
		float ampSustain = 0.78f;
		float ampReleaseSec = 0.25f;

		// Mod/Filter Envelope (ENV 2)
		float modAttackSec = 0.005f;
		float modDecaySec = 0.45f;
		float modSustain = 0.25f;
		float modReleaseSec = 0.30f;
		float modToPosA = 0.0f;     // -1..+1

		// Master
		float masterGainDb = 0.0f;  // -24..+12
		float pitchBendSemis = 0.0f;
	};

	WaveForgeDsp() noexcept { reset(); }

	void reset() noexcept LMMS_NONBLOCKING
	{
		for (auto& v : m_voices) { v = Voice{}; }
		m_seqPhase = 0.0;
		m_voiceAgeCounter = 0;
		m_rng = 0x7A41C39Du;
		m_scopeWrite = 0;
		m_activeVoices.store(0, std::memory_order_relaxed);
		m_activeSeqStep.store(0, std::memory_order_relaxed);
		m_livePosA.store(0.2f, std::memory_order_relaxed);
		m_livePosB.store(0.5f, std::memory_order_relaxed);
		m_outputPeak.store(0.0f, std::memory_order_relaxed);
		for (auto& s : m_scope) { s.store(0.0f, std::memory_order_relaxed); }
	}

	void noteOn(uint32_t tag, float freqHz, float velocity, float pan) noexcept LMMS_NONBLOCKING
	{
		if (freqHz <= 1.0f || !std::isfinite(freqHz)) { return; }

		// Find free slot, matching tag, or quietest/oldest voice to steal
		int slot = -1;
		for (int i = 0; i < kMaxVoices; ++i)
		{
			if (!m_voices[static_cast<size_t>(i)].active)
			{
				slot = i;
				break;
			}
		}
		if (slot < 0)
		{
			// Prefer stealing a releasing voice with lowest amp; else oldest voice
			float bestScore = 1e9f;
			for (int i = 0; i < kMaxVoices; ++i)
			{
				const auto& v = m_voices[static_cast<size_t>(i)];
				const float score = (v.ampStage == EnvStage::Release ? 0.0f : 10.0f) + v.ampLevel;
				if (score < bestScore)
				{
					bestScore = score;
					slot = i;
				}
			}
		}
		if (slot < 0) { slot = 0; }

		Voice& v = m_voices[static_cast<size_t>(slot)];
		v = Voice{};
		v.active = true;
		v.tag = tag;
		v.age = ++m_voiceAgeCounter;
		v.baseFreqHz = std::clamp(freqHz, 12.0f, 18000.0f);
		v.velocity = std::clamp(std::isfinite(velocity) ? velocity : 0.8f, 0.01f, 1.0f);
		v.pan = std::clamp(std::isfinite(pan) ? pan : 0.0f, -1.0f, 1.0f);
		v.ampStage = EnvStage::Attack;
		v.modStage = EnvStage::Attack;
		v.ampLevel = 0.0f;
		v.modLevel = 0.0f;

		// Spread unison phases deterministically so chords don't phase-cancel
		for (int u = 0; u < kMaxUnison; ++u)
		{
			v.phaseA[static_cast<size_t>(u)] = (u == 0) ? 0.0f : (nextRand01() * 0.85f);
			v.phaseB[static_cast<size_t>(u)] = (u == 0) ? 0.0f : (nextRand01() * 0.85f);
		}
		v.subPhase = 0.0f;
	}

	void noteOff(uint32_t tag) noexcept LMMS_NONBLOCKING
	{
		for (auto& v : m_voices)
		{
			if (v.active && v.tag == tag && v.ampStage != EnvStage::Release)
			{
				v.ampStage = EnvStage::Release;
				v.modStage = EnvStage::Release;
			}
		}
	}

	void setVoiceFrequency(uint32_t tag, float freqHz) noexcept LMMS_NONBLOCKING
	{
		if (freqHz <= 1.0f || !std::isfinite(freqHz)) { return; }
		for (auto& v : m_voices)
		{
			if (v.active && v.tag == tag)
			{
				v.baseFreqHz = std::clamp(freqHz, 12.0f, 18000.0f);
			}
		}
	}

	void allNotesOff() noexcept LMMS_NONBLOCKING
	{
		for (auto& v : m_voices)
		{
			if (v.active)
			{
				v.ampStage = EnvStage::Release;
				v.modStage = EnvStage::Release;
			}
		}
	}

	void render(
		SampleFrame* outBuf,
		int frames,
		double sampleRate,
		double bpm,
		const Params& p) noexcept LMMS_NONBLOCKING
	{
		if (!outBuf || frames <= 0) { return; }

		const double sr = (sampleRate >= 8000.0 && std::isfinite(sampleRate)) ? sampleRate : 44100.0;
		const float srF = static_cast<float>(sr);
		const float invSr = 1.0f / srF;
		const double safeBpm = (bpm >= 20.0 && bpm <= 400.0 && std::isfinite(bpm)) ? bpm : 120.0;

		for (int i = 0; i < frames; ++i)
		{
			outBuf[i] = SampleFrame{0.0f, 0.0f};
		}

		// Compute Wave Sequencer step rate
		static constexpr double kRateStepsPerBeat[7] = {
			0.25, 0.5, 1.0, 2.0, 3.0, 4.0, 8.0
		};
		const int seqLen = std::clamp(p.wseqSteps, 2, kSeqMaxSteps);
		const int rateIdx = std::clamp(p.wseqRateIdx, 0, 6);
		const double seqIncPerSample = (safeBpm / 60.0) * kRateStepsPerBeat[rateIdx] / sr;
		const float seqGlide = std::clamp(std::isfinite(p.wseqGlide) ? p.wseqGlide : 0.25f, 0.0f, 1.0f);

		// Compute 2D Morph Pad modifiers
		const float mx = std::clamp(std::isfinite(p.morphX) ? p.morphX : 0.5f, 0.0f, 1.0f);
		const float my = std::clamp(std::isfinite(p.morphY) ? p.morphY : 0.5f, 0.0f, 1.0f);

		float morphPosAOff = 0.0f;
		float morphPosBOff = 0.0f;
		float morphGainA = 1.0f;
		float morphGainB = 1.0f;
		float morphSubScale = 1.0f;
		float morphWarpOff = 0.0f;
		float morphCutOct = 0.0f;

		switch (p.morphMode)
		{
			case WaveForgeMorphMode::Vector4Corner:
			{
				// Centered (0.5, 0.5) is neutral; corners sculpt 4 contrasting timbral worlds
				const float dx = (mx - 0.5f) * 2.0f; // -1..+1 (Left = Osc A focus, Right = Osc B focus)
				const float dy = (my - 0.5f) * 2.0f; // -1..+1 (Top/0 = Bright/Open, Bottom/1 = Warm/Sub)
				morphPosAOff = dx * 0.35f - dy * 0.30f;
				morphPosBOff = -dx * 0.25f - dy * 0.35f;
				morphGainA = std::clamp(1.0f - std::max(0.0f, dx) * 0.65f, 0.25f, 1.25f);
				morphGainB = std::clamp(1.0f + std::min(0.0f, dx) * 0.65f + std::max(0.0f, dx) * 0.35f, 0.25f, 1.35f);
				morphSubScale = std::clamp(1.0f + dy * 0.65f, 0.3f, 1.65f);
				morphWarpOff = std::max(0.0f, dx * 0.3f - dy * 0.25f);
				morphCutOct = -dy * 1.8f;
				break;
			}
			case WaveForgeMorphMode::WaveAxWaveB:
			{
				morphPosAOff = (mx - 0.5f);
				morphPosBOff = (0.5f - my);
				break;
			}
			case WaveForgeMorphMode::WarpXFilter:
			{
				morphWarpOff = (mx - 0.5f) * 0.9f;
				morphCutOct = (0.5f - my) * 5.0f;
				break;
			}
		}

		// Precompute unison voice detune ratios and stereo pan weights
		const int uniA = std::clamp(p.oscAUnison, 1, kMaxUnison);
		const int uniB = std::clamp(p.oscBUnison, 1, kMaxUnison);
		std::array<float, kMaxUnison> detRatioA{};
		std::array<float, kMaxUnison> uniPanLA{};
		std::array<float, kMaxUnison> uniPanRA{};
		std::array<float, kMaxUnison> detRatioB{};
		std::array<float, kMaxUnison> uniPanLB{};
		std::array<float, kMaxUnison> uniPanRB{};
		buildUnisonTable(uniA, p.oscADetune, p.oscASpread, detRatioA, uniPanLA, uniPanRA);
		buildUnisonTable(uniB, p.oscBDetune, p.oscBSpread, detRatioB, uniPanLB, uniPanRB);

		const float octSemiA = static_cast<float>(std::clamp(p.oscAOctave, -2, 2) * 12 + std::clamp(p.oscASemi, -12, 12));
		const float octSemiB = static_cast<float>(std::clamp(p.oscBOctave, -2, 2) * 12 + std::clamp(p.oscBSemi, -12, 12));
		const float pitchMulA = std::pow(2.0f, (octSemiA + p.pitchBendSemis) / 12.0f);
		const float pitchMulB = std::pow(2.0f, (octSemiB + p.pitchBendSemis) / 12.0f);
		const float subMul = (p.subOctave <= -2) ? 0.25f : 0.5f;

		const float baseCutHz = std::clamp(std::isfinite(p.filterCutoffHz) ? p.filterCutoffHz : 6500.0f, 20.0f, 20000.0f);
		const float filterRes = std::clamp(std::isfinite(p.filterRes) ? p.filterRes : 0.2f, 0.0f, 0.97f);
		const float filterDrive = std::pow(10.0f, std::clamp(p.filterDriveDb, 0.0f, 18.0f) / 20.0f);
		const float masterLin = std::pow(10.0f, std::clamp(p.masterGainDb, -24.0f, 12.0f) / 20.0f) * 0.42f;

		// ADSR step increments (per sample)
		const float ampAtkInc = 1.0f / std::max(1.0f, srF * std::clamp(p.ampAttackSec, 0.001f, 5.0f));
		const float ampDecCoeff = 1.0f - std::exp(-4.5f / std::max(1.0f, srF * std::clamp(p.ampDecaySec, 0.005f, 8.0f)));
		const float ampSus = std::clamp(p.ampSustain, 0.0f, 1.0f);
		const float ampRelCoeff = 1.0f - std::exp(-5.0f / std::max(1.0f, srF * std::clamp(p.ampReleaseSec, 0.005f, 10.0f)));

		const float modAtkInc = 1.0f / std::max(1.0f, srF * std::clamp(p.modAttackSec, 0.001f, 5.0f));
		const float modDecCoeff = 1.0f - std::exp(-4.5f / std::max(1.0f, srF * std::clamp(p.modDecaySec, 0.005f, 8.0f)));
		const float modSus = std::clamp(p.modSustain, 0.0f, 1.0f);
		const float modRelCoeff = 1.0f - std::exp(-5.0f / std::max(1.0f, srF * std::clamp(p.modReleaseSec, 0.005f, 10.0f)));

		// Count active voices
		int activeCount = 0;
		for (const auto& v : m_voices)
		{
			if (v.active) { ++activeCount; }
		}
		m_activeVoices.store(activeCount, std::memory_order_relaxed);

		// Advance Wave Sequencer even when idle so step indicator stays synced
		if (activeCount == 0)
		{
			if (p.wseqEnabled)
			{
				m_seqPhase = std::fmod(m_seqPhase + seqIncPerSample * static_cast<double>(frames), static_cast<double>(seqLen));
				m_activeSeqStep.store(static_cast<int>(m_seqPhase) % seqLen, std::memory_order_relaxed);
			}
			m_livePosA.store(std::clamp(p.oscAPos + morphPosAOff, 0.0f, 1.0f), std::memory_order_relaxed);
			m_livePosB.store(std::clamp(p.oscBPos + morphPosBOff, 0.0f, 1.0f), std::memory_order_relaxed);
			m_outputPeak.store(m_outputPeak.load(std::memory_order_relaxed) * 0.85f, std::memory_order_relaxed);
			return;
		}

		float blockPeak = 0.0f;
		float lastLivePosA = p.oscAPos;
		float lastLivePosB = p.oscBPos;
		int lastStep = 0;

		for (int i = 0; i < frames; ++i)
		{
			// Evaluate Wave Sequencer at sample i
			float seqWaveVal = 0.0f;
			float seqPitchMul = 1.0f;
			if (p.wseqEnabled)
			{
				const int s0 = static_cast<int>(m_seqPhase) % seqLen;
				const int s1 = (s0 + 1) % seqLen;
				const float frac = static_cast<float>(m_seqPhase - std::floor(m_seqPhase));
				lastStep = s0;

				float xfade = 0.0f;
				if (seqGlide > 0.005f)
				{
					const float startX = 1.0f - seqGlide;
					if (frac > startX)
					{
						xfade = (frac - startX) / std::max(0.001f, seqGlide);
					}
				}
				const float w0 = std::clamp(p.wseqWave[static_cast<size_t>(s0)], 0.0f, 1.0f);
				const float w1 = std::clamp(p.wseqWave[static_cast<size_t>(s1)], 0.0f, 1.0f);
				seqWaveVal = w0 + (w1 - w0) * xfade;

				const float p0 = std::clamp(p.wseqPitch[static_cast<size_t>(s0)], -12.0f, 12.0f);
				const float p1 = std::clamp(p.wseqPitch[static_cast<size_t>(s1)], -12.0f, 12.0f);
				const float semi = p0 + (p1 - p0) * (seqGlide > 0.5f ? xfade : 0.0f);
				if (std::abs(semi) > 0.01f)
				{
					seqPitchMul = std::pow(2.0f, semi / 12.0f);
				}

				m_seqPhase += seqIncPerSample;
				if (m_seqPhase >= static_cast<double>(seqLen))
				{
					m_seqPhase -= static_cast<double>(seqLen);
				}
			}

			float mixL = 0.0f;
			float mixR = 0.0f;

			for (auto& v : m_voices)
			{
				if (!v.active) { continue; }

				// Step Amp ADSR
				switch (v.ampStage)
				{
					case EnvStage::Attack:
						v.ampLevel += ampAtkInc;
						if (v.ampLevel >= 1.0f) { v.ampLevel = 1.0f; v.ampStage = EnvStage::Decay; }
						break;
					case EnvStage::Decay:
						v.ampLevel += (ampSus - v.ampLevel) * ampDecCoeff;
						break;
					case EnvStage::Release:
						v.ampLevel += (0.0f - v.ampLevel) * ampRelCoeff;
						if (v.ampLevel < 1e-4f)
						{
							v.ampLevel = 0.0f;
							v.active = false;
							continue;
						}
						break;
				}

				// Step Mod/Filter ADSR
				switch (v.modStage)
				{
					case EnvStage::Attack:
						v.modLevel += modAtkInc;
						if (v.modLevel >= 1.0f) { v.modLevel = 1.0f; v.modStage = EnvStage::Decay; }
						break;
					case EnvStage::Decay:
						v.modLevel += (modSus - v.modLevel) * modDecCoeff;
						break;
					case EnvStage::Release:
						v.modLevel += (0.0f - v.modLevel) * modRelCoeff;
						break;
				}

				// Resolve effective wavetable positions + warp + filter offset
				float posA = p.oscAPos + morphPosAOff + v.modLevel * p.modToPosA * 0.7f;
				float posB = p.oscBPos + morphPosBOff;
				float seqCutOct = 0.0f;
				if (p.wseqEnabled)
				{
					switch (p.wseqTarget)
					{
						case WaveForgeSeqTarget::OscABPos:
							posA = seqWaveVal;
							posB = seqWaveVal;
							break;
						case WaveForgeSeqTarget::OscAPos:
							posA = seqWaveVal;
							break;
						case WaveForgeSeqTarget::MorphX:
							posA = p.oscAPos + (seqWaveVal - 0.5f) * 0.8f;
							posB = p.oscBPos - (seqWaveVal - 0.5f) * 0.5f;
							break;
						case WaveForgeSeqTarget::FilterCutoff:
							seqCutOct = (seqWaveVal - 0.5f) * 5.0f;
							break;
					}
				}
				posA = std::clamp(posA, 0.0f, 1.0f);
				posB = std::clamp(posB, 0.0f, 1.0f);
				lastLivePosA = posA;
				lastLivePosB = posB;

				const float warpA = std::clamp(p.oscAWarpAmt + morphWarpOff, 0.0f, 1.0f);
				const float warpB = std::clamp(p.oscBWarpAmt + morphWarpOff * 0.6f, 0.0f, 1.0f);

				// Render OSC B first (needed if OSC A uses FM B->A or RM B->A)
				float bL = 0.0f;
				float bR = 0.0f;
				float bMono = 0.0f;
				const bool needB = p.bankB && (p.oscBLevel > 0.001f
					|| p.oscAWarpMode == WaveForgeWarpMode::FmBtoA
					|| p.oscAWarpMode == WaveForgeWarpMode::RmBtoA);
				if (needB)
				{
					const float freqB = v.baseFreqHz * pitchMulB * seqPitchMul;
					const float invUniB = 1.0f / std::sqrt(static_cast<float>(uniB));
					for (int u = 0; u < uniB; ++u)
					{
						const float uf = freqB * detRatioB[static_cast<size_t>(u)];
						const float inc = uf * invSr;
						float ph = v.phaseB[static_cast<size_t>(u)];
						const float s = evalOscSample(*p.bankB, ph, inc, posB, p.oscBWarpMode, warpB, 0.0f);
						ph += inc;
						if (ph >= 1.0f) { ph -= std::floor(ph); }
						v.phaseB[static_cast<size_t>(u)] = ph;

						bL += s * uniPanLB[static_cast<size_t>(u)];
						bR += s * uniPanRB[static_cast<size_t>(u)];
						bMono += s;
					}
					bL *= invUniB;
					bR *= invUniB;
					bMono *= invUniB;
				}

				// Render OSC A
				float aL = 0.0f;
				float aR = 0.0f;
				if (p.bankA && p.oscALevel > 0.001f)
				{
					const float freqA = v.baseFreqHz * pitchMulA * seqPitchMul;
					const float invUniA = 1.0f / std::sqrt(static_cast<float>(uniA));
					for (int u = 0; u < uniA; ++u)
					{
						const float uf = freqA * detRatioA[static_cast<size_t>(u)];
						const float inc = uf * invSr;
						float ph = v.phaseA[static_cast<size_t>(u)];
						const float s = evalOscSample(*p.bankA, ph, inc, posA, p.oscAWarpMode, warpA, bMono);
						ph += inc;
						if (ph >= 1.0f) { ph -= std::floor(ph); }
						v.phaseA[static_cast<size_t>(u)] = ph;

						aL += s * uniPanLA[static_cast<size_t>(u)];
						aR += s * uniPanRA[static_cast<size_t>(u)];
					}
					aL *= invUniA;
					aR *= invUniA;
				}

				// Sub + Colored Noise
				float subSample = 0.0f;
				if (p.subLevel > 0.001f)
				{
					const float subInc = v.baseFreqHz * subMul * seqPitchMul * invSr;
					subSample = std::sin(v.subPhase * 2.0f * std::numbers::pi_v<float>) * p.subLevel * morphSubScale;
					v.subPhase += subInc;
					if (v.subPhase >= 1.0f) { v.subPhase -= std::floor(v.subPhase); }
				}
				float noiseSample = 0.0f;
				if (p.noiseLevel > 0.001f)
				{
					const float white = nextRand01() * 2.0f - 1.0f;
					v.noiseLp += 0.25f * (white - v.noiseLp);
					noiseSample = v.noiseLp * p.noiseLevel * 0.45f;
				}

				float sigL = aL * p.oscALevel * morphGainA + bL * p.oscBLevel * morphGainB + subSample + noiseSample;
				float sigR = aR * p.oscALevel * morphGainA + bR * p.oscBLevel * morphGainB + subSample + noiseSample;

				// ZDF Filter (cutoff modulated by Keytrack + Mod Env + 2D Morph + Wave Seq)
				const float keyOct = std::log2(std::max(20.0f, v.baseFreqHz) / 261.63f) * p.filterKeytrack;
				const float envOct = v.modLevel * p.filterEnvAmt * 5.5f;
				const float effCutHz = std::clamp(
					baseCutHz * std::pow(2.0f, keyOct + envOct + morphCutOct + seqCutOct),
					24.0f,
					srF * 0.44f);

				if (filterDrive > 1.01f)
				{
					sigL = std::tanh(sigL * filterDrive) / std::sqrt(filterDrive);
					sigR = std::tanh(sigR * filterDrive) / std::sqrt(filterDrive);
				}

				processVoiceFilter(v, sigL, sigR, effCutHz, filterRes, srF, p.filterMode);

				const float gain = v.ampLevel * v.velocity;
				const float pL = (v.pan > 0.0f) ? (1.0f - v.pan * 0.5f) : 1.0f;
				const float pR = (v.pan < 0.0f) ? (1.0f + v.pan * 0.5f) : 1.0f;
				mixL += sigL * gain * pL;
				mixR += sigR * gain * pR;
			}

			// Master gain & gentle safety saturation
			float outL = mixL * masterLin;
			float outR = mixR * masterLin;
			if (std::abs(outL) > 0.92f) { outL = 0.92f * std::tanh(outL / 0.92f); }
			if (std::abs(outR) > 0.92f) { outR = 0.92f * std::tanh(outR / 0.92f); }
			if (!std::isfinite(outL)) { outL = 0.0f; }
			if (!std::isfinite(outR)) { outR = 0.0f; }

			outBuf[i][0] = outL;
			outBuf[i][1] = outR;

			blockPeak = std::max(blockPeak, std::max(std::abs(outL), std::abs(outR)));

			// Decimated oscilloscope trace for UI
			if ((i & 3) == 0)
			{
				m_scope[static_cast<size_t>(m_scopeWrite)].store(0.5f * (outL + outR), std::memory_order_relaxed);
				m_scopeWrite = (m_scopeWrite + 1) & (kScopeSize - 1);
			}
		}

		// Recount active voices after release tails finish
		int remaining = 0;
		for (const auto& v : m_voices) { if (v.active) { ++remaining; } }
		m_activeVoices.store(remaining, std::memory_order_relaxed);
		if (p.wseqEnabled) { m_activeSeqStep.store(lastStep, std::memory_order_relaxed); }
		m_livePosA.store(lastLivePosA, std::memory_order_relaxed);
		m_livePosB.store(lastLivePosB, std::memory_order_relaxed);
		const float prevPeak = m_outputPeak.load(std::memory_order_relaxed);
		m_outputPeak.store(std::max(blockPeak, prevPeak * 0.88f), std::memory_order_relaxed);
	}

	// Lock-free UI telemetry accessors
	int activeVoices() const noexcept { return m_activeVoices.load(std::memory_order_relaxed); }
	int activeSeqStep() const noexcept { return m_activeSeqStep.load(std::memory_order_relaxed); }
	float livePosA() const noexcept { return m_livePosA.load(std::memory_order_relaxed); }
	float livePosB() const noexcept { return m_livePosB.load(std::memory_order_relaxed); }
	float outputPeak() const noexcept { return m_outputPeak.load(std::memory_order_relaxed); }
	float scopeSample(int idx) const noexcept
	{
		return m_scope[static_cast<size_t>(idx & (kScopeSize - 1))].load(std::memory_order_relaxed);
	}

private:
	enum class EnvStage : int { Attack = 0, Decay = 1, Release = 2 };

	struct Svf2
	{
		float ic1 = 0.0f;
		float ic2 = 0.0f;

		void step(float x, float g, float k, float& lp, float& bp, float& hp) noexcept LMMS_NONBLOCKING
		{
			const float a1 = 1.0f / (1.0f + g * (g + k));
			const float a2 = g * a1;
			const float a3 = g * a2;
			const float v3 = x - ic2;
			const float v1 = a1 * ic1 + a2 * v3;
			const float v2 = ic2 + a2 * ic1 + a3 * v3;
			ic1 = 2.0f * v1 - ic1;
			ic2 = 2.0f * v2 - ic2;
			if (!std::isfinite(ic1) || std::abs(ic1) > 1e4f) { ic1 = 0.0f; }
			if (!std::isfinite(ic2) || std::abs(ic2) > 1e4f) { ic2 = 0.0f; }
			lp = v2;
			bp = v1;
			hp = x - k * v1 - v2;
		}
	};

	struct Voice
	{
		bool active = false;
		uint32_t tag = 0;
		uint64_t age = 0;
		float baseFreqHz = 220.0f;
		float velocity = 0.8f;
		float pan = 0.0f;

		std::array<float, kMaxUnison> phaseA{};
		std::array<float, kMaxUnison> phaseB{};
		float subPhase = 0.0f;
		float noiseLp = 0.0f;

		EnvStage ampStage = EnvStage::Release;
		EnvStage modStage = EnvStage::Release;
		float ampLevel = 0.0f;
		float modLevel = 0.0f;

		Svf2 svfL1{}, svfL2{};
		Svf2 svfR1{}, svfR2{};
	};

	static void buildUnisonTable(
		int count, float detune, float spread,
		std::array<float, kMaxUnison>& detRatio,
		std::array<float, kMaxUnison>& panL,
		std::array<float, kMaxUnison>& panR) noexcept LMMS_NONBLOCKING
	{
		const float detSemi = std::clamp(detune, 0.0f, 1.0f) * 0.55f; // up to +-55 cents
		const float sp = std::clamp(spread, 0.0f, 1.0f);
		if (count <= 1)
		{
			detRatio[0] = 1.0f;
			panL[0] = 1.0f;
			panR[0] = 1.0f;
			return;
		}
		for (int u = 0; u < count; ++u)
		{
			const float norm = (2.0f * static_cast<float>(u) / static_cast<float>(count - 1)) - 1.0f; // -1..+1
			detRatio[static_cast<size_t>(u)] = std::pow(2.0f, (norm * detSemi) / 12.0f);
			const float p = norm * sp;
			panL[static_cast<size_t>(u)] = std::cos((p + 1.0f) * 0.25f * std::numbers::pi_v<float>) * 1.41421356f;
			panR[static_cast<size_t>(u)] = std::sin((p + 1.0f) * 0.25f * std::numbers::pi_v<float>) * 1.41421356f;
		}
	}

	static float sampleBankMip(
		const WaveForgeWavetableBank& bank, float phase01, float phaseInc, float framePos01) noexcept LMMS_NONBLOCKING
	{
		// Choose mipmap octave so highest harmonic stays below Nyquist (0.45 * sr)
		const float maxHarmonics = 0.45f / std::max(1e-6f, phaseInc);
		int mip = 0;
		if (maxHarmonics < 255.0f)
		{
			// Mip thresholds: 255, 127, 63, 31, 15, 7, 3, 1
			const float ratio = 256.0f / std::max(1.0f, maxHarmonics);
			mip = std::clamp(static_cast<int>(std::ceil(std::log2(ratio))), 0, WaveForgeWavetableBank::kNumMips - 1);
		}

		const float fScaled = std::clamp(framePos01, 0.0f, 1.0f) * static_cast<float>(WaveForgeWavetableBank::kNumFrames - 1);
		const int f0 = std::clamp(static_cast<int>(fScaled), 0, WaveForgeWavetableBank::kNumFrames - 1);
		const int f1 = std::min(f0 + 1, WaveForgeWavetableBank::kNumFrames - 1);
		const float fFrac = fScaled - static_cast<float>(f0);

		const float pWrap = phase01 - std::floor(phase01);
		const float idxF = pWrap * static_cast<float>(WaveForgeWavetableBank::kTableSize);
		const int i0 = static_cast<int>(idxF) & WaveForgeWavetableBank::kTableMask;
		const float sFrac = idxF - std::floor(idxF);

		const auto& tbl0 = bank.mips[static_cast<size_t>(f0)][static_cast<size_t>(mip)];
		const float v0 = tbl0[static_cast<size_t>(i0)] + (tbl0[static_cast<size_t>(i0 + 1)] - tbl0[static_cast<size_t>(i0)]) * sFrac;

		if (f1 == f0 || fFrac < 1e-4f) { return v0; }
		const auto& tbl1 = bank.mips[static_cast<size_t>(f1)][static_cast<size_t>(mip)];
		const float v1 = tbl1[static_cast<size_t>(i0)] + (tbl1[static_cast<size_t>(i0 + 1)] - tbl1[static_cast<size_t>(i0)]) * sFrac;
		return v0 + (v1 - v0) * fFrac;
	}

	static float evalOscSample(
		const WaveForgeWavetableBank& bank,
		float phase,
		float phaseInc,
		float pos01,
		WaveForgeWarpMode mode,
		float warpAmt,
		float oscBMod) noexcept LMMS_NONBLOCKING
	{
		const float amt = std::clamp(warpAmt, 0.0f, 1.0f);
		float wp = phase;
		float effInc = phaseInc;
		float envWindow = 1.0f;

		switch (mode)
		{
			case WaveForgeWarpMode::Off:
				break;
			case WaveForgeWarpMode::Pwm:
			{
				const float split = 0.5f - amt * 0.42f; // 0.5 -> 0.08
				wp = (phase < split)
					? (0.5f * phase / std::max(0.02f, split))
					: (0.5f + 0.5f * (phase - split) / std::max(0.02f, 1.0f - split));
				effInc *= (1.0f + amt * 2.5f);
				break;
			}
			case WaveForgeWarpMode::Bend:
			{
				const float k = 1.0f + amt * 3.0f;
				wp = std::pow(std::clamp(phase, 0.0f, 1.0f), k);
				effInc *= k;
				break;
			}
			case WaveForgeWarpMode::Sync:
			{
				const float ratio = 1.0f + amt * 4.5f;
				wp = std::fmod(phase * ratio, 1.0f);
				effInc *= ratio;
				// Smooth window to prevent hard-sync jump click
				envWindow = std::min(1.0f, std::min(phase * 16.0f, (1.0f - phase) * 16.0f));
				break;
			}
			case WaveForgeWarpMode::Formant:
			{
				const float ratio = 1.0f + amt * 5.0f;
				wp = std::fmod(phase * ratio, 1.0f);
				effInc *= ratio;
				envWindow = 0.5f - 0.5f * std::cos(phase * 2.0f * std::numbers::pi_v<float>);
				break;
			}
			case WaveForgeWarpMode::FmBtoA:
			{
				wp = phase + oscBMod * amt * 0.45f;
				effInc *= (1.0f + amt * 2.0f);
				break;
			}
			case WaveForgeWarpMode::Fold:
			case WaveForgeWarpMode::RmBtoA:
				break;
		}

		float s = sampleBankMip(bank, wp, effInc, pos01) * envWindow;
		if (mode == WaveForgeWarpMode::Fold && amt > 0.001f)
		{
			const float gain = 1.0f + amt * 4.2f;
			s = std::sin(s * gain);
		}
		else if (mode == WaveForgeWarpMode::RmBtoA && amt > 0.001f)
		{
			const float ring = s * oscBMod;
			s = s * (1.0f - amt) + ring * amt * 1.35f;
		}
		return s;
	}

	static void processVoiceFilter(
		Voice& v, float& l, float& r, float cutHz, float res01, float srF, WaveForgeFilterMode mode) noexcept LMMS_NONBLOCKING
	{
		const float g = std::tan(std::numbers::pi_v<float> * std::clamp(cutHz, 24.0f, srF * 0.44f) / srF);
		const float k = 2.0f - 1.92f * res01;

		if (mode == WaveForgeFilterMode::Formant)
		{
			// Dual-peak vocal formant bandpass (F1 ~ cutHz * 0.55, F2 ~ cutHz * 1.65)
			const float g1 = std::tan(std::numbers::pi_v<float> * std::clamp(cutHz * 0.55f, 120.0f, srF * 0.42f) / srF);
			const float g2 = std::tan(std::numbers::pi_v<float> * std::clamp(cutHz * 1.65f, 300.0f, srF * 0.44f) / srF);
			const float kf = 0.55f - 0.35f * res01;
			float lp1 = 0.0f, bp1 = 0.0f, hp1 = 0.0f;
			float lp2 = 0.0f, bp2 = 0.0f, hp2 = 0.0f;
			v.svfL1.step(l, g1, kf, lp1, bp1, hp1);
			v.svfL2.step(l, g2, kf, lp2, bp2, hp2);
			l = (bp1 * 0.85f + bp2 * 0.65f) * 1.35f;

			v.svfR1.step(r, g1, kf, lp1, bp1, hp1);
			v.svfR2.step(r, g2, kf, lp2, bp2, hp2);
			r = (bp1 * 0.85f + bp2 * 0.65f) * 1.35f;
			return;
		}

		float lpL = 0.0f, bpL = 0.0f, hpL = 0.0f;
		float lpR = 0.0f, bpR = 0.0f, hpR = 0.0f;
		v.svfL1.step(l, g, k, lpL, bpL, hpL);
		v.svfR1.step(r, g, k, lpR, bpR, hpR);

		switch (mode)
		{
			case WaveForgeFilterMode::Lp12:
				l = lpL; r = lpR;
				break;
			case WaveForgeFilterMode::Lp24:
			{
				const float k2 = 2.0f - 1.55f * res01;
				v.svfL2.step(lpL, g, k2, lpL, bpL, hpL);
				v.svfR2.step(lpR, g, k2, lpR, bpR, hpR);
				l = lpL; r = lpR;
				break;
			}
			case WaveForgeFilterMode::Hp12:
				l = hpL; r = hpR;
				break;
			case WaveForgeFilterMode::Hp24:
			{
				const float k2 = 2.0f - 1.55f * res01;
				v.svfL2.step(hpL, g, k2, lpL, bpL, hpL);
				v.svfR2.step(hpR, g, k2, lpR, bpR, hpR);
				l = hpL; r = hpR;
				break;
			}
			case WaveForgeFilterMode::Bp12:
				l = bpL; r = bpR;
				break;
			case WaveForgeFilterMode::Notch:
				l = lpL + hpL; r = lpR + hpR;
				break;
			case WaveForgeFilterMode::Formant:
				break;
		}
	}

	float nextRand01() noexcept LMMS_NONBLOCKING
	{
		uint32_t x = m_rng ? m_rng : 0x7A41C39Du;
		x ^= x << 13;
		x ^= x >> 17;
		x ^= x << 5;
		m_rng = x;
		return static_cast<float>(x & 0x00FFFFFFu) / static_cast<float>(0x01000000u);
	}

	std::array<Voice, kMaxVoices> m_voices{};
	double m_seqPhase = 0.0;
	uint64_t m_voiceAgeCounter = 0;
	uint32_t m_rng = 0x7A41C39Du;
	int m_scopeWrite = 0;

	std::atomic<int> m_activeVoices{0};
	std::atomic<int> m_activeSeqStep{0};
	std::atomic<float> m_livePosA{0.2f};
	std::atomic<float> m_livePosB{0.5f};
	std::atomic<float> m_outputPeak{0.0f};
	std::array<std::atomic<float>, kScopeSize> m_scope{};
};

} // namespace lmms

#endif // OPENLOOPS_WAVEFORGE_DSP_H
