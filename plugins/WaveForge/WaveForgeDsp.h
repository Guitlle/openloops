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
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <numbers>
#include <string>
#include <string_view>
#include <vector>

#include "LmmsCommonMacros.h"
#include "SampleFrame.h"

namespace lmms
{

enum class WaveForgeVoiceMode : int
{
	Poly = 0,
	Mono = 1,
	Legato = 2
};

enum class WaveForgeOscEngine : int
{
	Wavetable = 0,
	Granular = 1,
	Sampler = 2
};

enum class WaveForgeGranularMode : int
{
	Smooth = 0,
	Shimmer = 1,
	SubCloud = 2,
	Reverse = 3,
	Chaos = 4,
	Freeze = 5,
	SpecCloud = 6,
	SpecHarm = 7,
	SpecBlur = 8
};

constexpr bool isSpectralGranularMode(WaveForgeGranularMode m) noexcept
{
	return m == WaveForgeGranularMode::SpecCloud
		|| m == WaveForgeGranularMode::SpecHarm
		|| m == WaveForgeGranularMode::SpecBlur;
}

struct WaveForgeSpectralParams
{
	float snap = -1.0f;       // -1 = mode default, else 0..1 harmonic lock to played note
	float formant = 0.0f;     // -24..+24 semitones spectral formant shift
	float inharm = 0.0f;      // -1..+1 partial stretch/compression (bell/glass)
	float tilt = 0.0f;        // -1..+1 spectral tilt (-1 warm/dark, +1 glassy/bright)
	float dropout = -1.0f;    // -1 = mode default, else 0..1 crystalline partial sparsity
	int partials = 0;         // 0 = auto from density, else 4..32 active partials
	int phaseMode = -1;       // -1 = mode default, 0=Coherent, 1=Random, 2=Wander
	int stereoMode = -1;      // -1 = mode default, 0=Mono, 1=Alt, 2=Scatter, 3=HighsWide
};

enum class WaveForgeSamplerMode : int
{
	OneShot = 0,
	Loop = 1,
	PingPong = 2,
	Reverse = 3,
	Scrub = 4
};

enum class WaveForgeWarpMode : int
{
	Off = 0,
	Pwm = 1,
	Bend = 2,
	Sync = 3,
	Fold = 4,
	Formant = 5,
	FmBtoA = 6,
	RmBtoA = 7,
	Asym = 8,
	Quantize = 9
};

enum class WaveForgeFilterMode : int
{
	Lp12 = 0,
	Lp24 = 1,
	Hp12 = 2,
	Hp24 = 3,
	Bp12 = 4,
	Notch = 5,
	Formant = 6,
	CombPos = 7,
	CombNeg = 8
};

enum class WaveForgeDriveMode : int
{
	Soft = 0,
	Tube = 1,
	Fold = 2
};

enum class WaveForgeNoiseMode : int
{
	Colored = 0,
	White = 1,
	Pink = 2,
	Transient = 3
};

enum class WaveForgeLfoShape : int
{
	Sine = 0,
	Triangle = 1,
	SawUp = 2,
	SawDown = 3,
	Square = 4,
	SampleHold = 5
};

enum class WaveForgeModSource : int
{
	None = 0,
	Env1 = 1,
	Env2 = 2,
	Env3 = 3,
	Lfo1 = 4,
	Lfo2 = 5,
	Velocity = 6,
	Keytrack = 7,
	ModWheel = 8,
	Aftertouch = 9,
	Macro1 = 10,
	Macro2 = 11,
	Macro3 = 12,
	Macro4 = 13,
	ModWheelLfo1 = 14,
	AftertouchLfo1 = 15
};

enum class WaveForgeModDest : int
{
	None = 0,
	OscAPos = 1,
	OscBPos = 2,
	OscAWarp = 3,
	OscBWarp = 4,
	PitchAll = 5,
	OscAPitch = 6,
	OscBPitch = 7,
	FilterCutoff = 8,
	FilterRes = 9,
	FilterDrive = 10,
	UnisonDetune = 11,
	MorphX = 12,
	MorphY = 13,
	VoicePan = 14,
	VoiceLevel = 15,
	NoiseLevel = 16,
	SubLevel = 17,
	Lfo1Rate = 18,
	Lfo2Rate = 19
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

struct WaveForgeTransientSample
{
	static constexpr int kMaxSamples = 16384;
	std::array<float, kMaxSamples> data{};
	int length = 0;
	double sampleRate = 44100.0;
};

struct WaveForgeGranularSample
{
	static constexpr int kMaxFrames = 48000 * 60; // 60 s cap @ 48 kHz
	static constexpr int kOverviewBins = 128;
	static constexpr int kMaxSpecFrames = 128;
	static constexpr int kSpecPartials = 32;

	struct SpectralPartial
	{
		float freqRatio = 1.0f; // partialHz / rootFreqHz
		float amp = 0.0f;       // normalized magnitude 0..1
	};

	struct SpectralFrame
	{
		std::array<SpectralPartial, kSpecPartials> partials{};
		int count = 0;
	};

	std::vector<SampleFrame> frames;
	std::array<float, kOverviewBins> peakOverview{};
	std::vector<SpectralFrame> spectralFrames;
	double sampleRate = 44100.0;
	float rootFreqHz = 261.6256f; // C4 reference
	float samplerGain = 1.0f;     // Clean boost for quiet recordings in Linear Sampler (SMP) mode

	void rebuildOverview() noexcept
	{
		peakOverview.fill(0.0f);
		if (frames.empty()) { return; }
		const size_t n = frames.size();
		float globalPeak = 0.0f;
		for (int b = 0; b < kOverviewBins; ++b)
		{
			const size_t i0 = (static_cast<size_t>(b) * n) / static_cast<size_t>(kOverviewBins);
			const size_t i1 = std::min(n, std::max(i0 + 1, (static_cast<size_t>(b + 1) * n) / static_cast<size_t>(kOverviewBins)));
			float binMax = 0.0f;
			const size_t step = std::max<size_t>(1, (i1 - i0) / 128);
			for (size_t i = i0; i < i1; i += step)
			{
				const float l = std::isfinite(frames[i][0]) ? std::abs(frames[i][0]) : 0.0f;
				const float r = std::isfinite(frames[i][1]) ? std::abs(frames[i][1]) : 0.0f;
				binMax = std::max(binMax, std::max(l, r));
			}
			peakOverview[static_cast<size_t>(b)] = binMax;
			globalPeak = std::max(globalPeak, binMax);
		}
		if (globalPeak > 1e-5f)
		{
			const float inv = 1.0f / globalPeak;
			for (float& p : peakOverview) { p *= inv; }
		}
	}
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
		const size_t desiredMaxLag = std::max<size_t>(minLag + 1, static_cast<size_t>(sampleRate / 55.0));
		const size_t maxLag = std::max<size_t>(minLag, std::min<size_t>(desiredMaxLag, winLen));
		size_t bestLag = std::clamp<size_t>(static_cast<size_t>(sampleRate / 220.0), minLag, maxLag);
		if (bestLag + 2 >= numSamples)
		{
			bestLag = (numSamples > 3) ? (numSamples - 3) : 1;
		}
		double bestCorr = -1e18;
		if (winLen >= minLag && estCenter + maxLag + 256 < numSamples)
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
		const size_t maxSearchBound = (numSamples > bestLag + 2) ? (numSamples - bestLag - 2) : 0;
		for (int f = 0; f < F; ++f)
		{
			size_t start = std::min(activeStart + (usableSpan * static_cast<size_t>(f)) / static_cast<size_t>(F),
				maxSearchBound);
			// Search up to one period ahead for a clean upward zero crossing
			const size_t searchEnd = std::min(start + bestLag, maxSearchBound);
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

	// Build a morphing 16-frame wavetable bank from 1..32 additive harmonic partial amplitudes
	static bool buildBankFromHarmonics(
		const float* partials, int count, WaveForgeWavetableBank& out) noexcept
	{
		if (!partials || count <= 0) { return false; }
		constexpr int F = WaveForgeWavetableBank::kNumFrames;
		constexpr int N = WaveForgeWavetableBank::kTableSize;
		constexpr float kTwoPi = 2.0f * std::numbers::pi_v<float>;
		const int nPartials = std::min(count, 32);

		float energy = 0.0f;
		for (int h = 0; h < nPartials; ++h)
		{
			if (std::isfinite(partials[h])) { energy += std::abs(partials[h]); }
		}
		if (energy < 1e-5f) { return false; }

		for (int f = 0; f < F; ++f)
		{
			// Frame 0: warm low-pass rolloff of partials; Frame 8: exact sculpted spectrum;
			// Frame 15: bright upper-harmonic presence lift & subtle phase spread
			const float u = static_cast<float>(f) / static_cast<float>(F - 1);
			const float tilt = (u - 0.5f) * 2.0f; // -1..+1
			auto& dst = out.rawFrames[static_cast<size_t>(f)];
			for (int i = 0; i < N; ++i)
			{
				const float ph = (static_cast<float>(i) / static_cast<float>(N)) * kTwoPi;
				float s = 0.0f;
				for (int h = 0; h < nPartials; ++h)
				{
					const float amp = std::isfinite(partials[h]) ? std::clamp(partials[h], 0.0f, 1.0f) : 0.0f;
					if (amp < 1e-4f) { continue; }
					const float hf = static_cast<float>(h + 1);
					const float spectralScale = (tilt < 0.0f)
						? std::exp(tilt * 0.22f * static_cast<float>(h))
						: (1.0f + tilt * 0.06f * static_cast<float>(h));
					s += amp * spectralScale * std::sin(ph * hf);
				}
				dst[static_cast<size_t>(i)] = s;
			}
		}
		buildMipmaps(out);
		return true;
	}

	// Build a crisp built-in percussive attack transient (used when NoiseMode::Transient has no custom WAV)
	static void buildDefaultTransient(WaveForgeTransientSample& out, double sampleRate = 44100.0) noexcept
	{
		const double sr = (sampleRate >= 8000.0 && std::isfinite(sampleRate)) ? sampleRate : 44100.0;
		const int len = std::min<int>(WaveForgeTransientSample::kMaxSamples, static_cast<int>(sr * 0.055)); // 55 ms
		out.length = len;
		out.sampleRate = sr;
		uint32_t rng = 0x31415927u;
		float lp = 0.0f;
		for (int i = 0; i < len; ++i)
		{
			const float t = static_cast<float>(i) / static_cast<float>(sr);
			rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
			const float white = (static_cast<float>(rng & 0x00FFFFFFu) / static_cast<float>(0x00800000u)) - 1.0f;
			lp += 0.35f * (white - lp);
			const float env = std::exp(-t * 95.0f);
			const float click = std::sin(2.0f * std::numbers::pi_v<float> * (2400.0f * t - 18000.0f * t * t)) * std::exp(-t * 220.0f);
			out.data[static_cast<size_t>(i)] = std::clamp((white * 0.45f + (white - lp) * 0.55f) * env + click * 0.65f, -1.0f, 1.0f);
		}
	}

	// Build a lush 2.0-second evolving stereo ambient pad/chime sample centered on C4
	// so switching OSC A or B to Granular sounds rich immediately before loading audio.
	static void buildDefaultGranularSample(WaveForgeGranularSample& out, double sampleRate = 44100.0)
	{
		const double sr = (sampleRate >= 8000.0 && std::isfinite(sampleRate)) ? sampleRate : 44100.0;
		const int len = std::min<int>(WaveForgeGranularSample::kMaxFrames, static_cast<int>(sr * 2.0));
		out.sampleRate = sr;
		out.rootFreqHz = 261.6256f; // C4
		out.frames.resize(static_cast<size_t>(len));

		constexpr float kTwoPi = 2.0f * std::numbers::pi_v<float>;
		const float base = out.rootFreqHz;
		float peak = 0.0f;
		for (int i = 0; i < len; ++i)
		{
			const float u = static_cast<float>(i) / static_cast<float>(std::max(1, len - 1));
			const float t = static_cast<float>(i) / static_cast<float>(sr);

			// Morph from warm fundamental + fifth (u=0) -> lush detuned chord + airy chime harmonics (u=1)
			const float warmEnv = std::sin(std::clamp(u * 1.15f, 0.0f, 1.0f) * std::numbers::pi_v<float> * 0.85f);
			const float chimeEnv = u * u * (0.65f + 0.35f * std::sin(t * 7.5f));

			const float lfoL = 0.0025f * std::sin(kTwoPi * 0.7f * t);
			const float lfoR = 0.0025f * std::cos(kTwoPi * 0.85f * t);

			const float fundL = std::sin(kTwoPi * base * (1.0f + lfoL) * t);
			const float fundR = std::sin(kTwoPi * base * (1.0f + lfoR) * t);
			const float fifthL = std::sin(kTwoPi * base * 1.4983f * t + 0.4f) * (0.40f + 0.25f * u);
			const float fifthR = std::sin(kTwoPi * base * 1.5015f * t + 1.1f) * (0.40f + 0.25f * u);
			const float octL = std::sin(kTwoPi * base * 2.004f * t + 0.8f) * (0.20f + 0.35f * u);
			const float octR = std::sin(kTwoPi * base * 1.996f * t + 2.0f) * (0.20f + 0.35f * u);
			const float bellL = (std::sin(kTwoPi * base * 3.005f * t) * 0.45f
				+ std::sin(kTwoPi * base * 4.011f * t + 0.6f) * 0.28f
				+ std::sin(kTwoPi * base * 5.99f * t + 1.3f) * 0.16f) * chimeEnv;
			const float bellR = (std::sin(kTwoPi * base * 2.995f * t + 0.7f) * 0.45f
				+ std::sin(kTwoPi * base * 3.989f * t + 1.9f) * 0.28f
				+ std::sin(kTwoPi * base * 6.01f * t + 2.5f) * 0.16f) * chimeEnv;

			const float sL = (fundL * 0.52f + fifthL * 0.48f + octL * 0.42f) * (0.55f + 0.45f * warmEnv) + bellL * 0.55f;
			const float sR = (fundR * 0.52f + fifthR * 0.48f + octR * 0.42f) * (0.55f + 0.45f * warmEnv) + bellR * 0.55f;

			out.frames[static_cast<size_t>(i)] = SampleFrame(sL, sR);
			peak = std::max(peak, std::max(std::abs(sL), std::abs(sR)));
		}
		if (peak > 1e-5f)
		{
			const float gain = 0.88f / peak;
			for (auto& f : out.frames)
			{
				f[0] *= gain;
				f[1] *= gain;
			}
		}
		out.rebuildOverview();
		buildSpectralFrames(out);
	}

	// Offline (non-RT) STFT spectral partial bank analyzer for Spectral Grains modes.
	// Extracts up to kMaxSpecFrames time slices x top kSpecPartials frequency peaks per frame.
	static void buildSpectralFrames(WaveForgeGranularSample& sample)
	{
		sample.spectralFrames.clear();
		const size_t nFrames = sample.frames.size();
		if (nFrames < 64) { return; }

		constexpr int kFftSize = 1024;
		constexpr int kHalf = kFftSize / 2;
		const double sr = (sample.sampleRate >= 8000.0 && std::isfinite(sample.sampleRate))
			? sample.sampleRate : 44100.0;
		const float rootHz = (sample.rootFreqHz > 15.0f && std::isfinite(sample.rootFreqHz))
			? sample.rootFreqHz : 261.6256f;
		const float binHz = static_cast<float>(sr / static_cast<double>(kFftSize));

		const int numSlices = std::clamp(
			static_cast<int>(nFrames / 512) + 1,
			1, WaveForgeGranularSample::kMaxSpecFrames);
		sample.spectralFrames.resize(static_cast<size_t>(numSlices));

		std::array<float, kFftSize> hann{};
		constexpr float kTwoPi = 2.0f * std::numbers::pi_v<float>;
		for (int i = 0; i < kFftSize; ++i)
		{
			hann[static_cast<size_t>(i)] = 0.5f * (1.0f - std::cos(kTwoPi * static_cast<float>(i) / static_cast<float>(kFftSize - 1)));
		}

		std::array<float, kFftSize> re{};
		std::array<float, kFftSize> im{};
		std::array<float, kHalf> mag{};
		struct PeakCand { float freqRatio; float amp; int bin; };
		std::vector<PeakCand> peaks;
		peaks.reserve(128);

		for (int s = 0; s < numSlices; ++s)
		{
			const double frac = (numSlices > 1)
				? (static_cast<double>(s) / static_cast<double>(numSlices - 1)) : 0.5;
			const int minCenter = (nFrames > static_cast<size_t>(kFftSize)) ? (kFftSize / 2) : 0;
			const int maxCenter = (nFrames > static_cast<size_t>(kFftSize))
				? static_cast<int>(nFrames) - (kFftSize / 2) : static_cast<int>(nFrames - 1);
			const int centerIdx = minCenter + static_cast<int>(frac * static_cast<double>(std::max(0, maxCenter - minCenter)));
			const int startIdx = centerIdx - (kFftSize / 2);

			for (int i = 0; i < kFftSize; ++i)
			{
				const int idx = std::clamp(startIdx + i, 0, static_cast<int>(nFrames - 1));
				const auto& fr = sample.frames[static_cast<size_t>(idx)];
				const float mono = 0.5f * ((std::isfinite(fr[0]) ? fr[0] : 0.0f) + (std::isfinite(fr[1]) ? fr[1] : 0.0f));
				re[static_cast<size_t>(i)] = mono * hann[static_cast<size_t>(i)];
				im[static_cast<size_t>(i)] = 0.0f;
			}

			fft(re.data(), im.data(), kFftSize, false);

			float maxMag = 0.0f;
			for (int b = 0; b < kHalf; ++b)
			{
				const float m = std::sqrt(re[static_cast<size_t>(b)] * re[static_cast<size_t>(b)]
					+ im[static_cast<size_t>(b)] * im[static_cast<size_t>(b)]);
				mag[static_cast<size_t>(b)] = m;
				if (b >= 1) { maxMag = std::max(maxMag, m); }
			}

			auto& dst = sample.spectralFrames[static_cast<size_t>(s)];
			dst.count = 0;
			if (maxMag < 1e-5f) { continue; }

			peaks.clear();
			for (int b = 1; b < kHalf - 1; ++b)
			{
				const float m0 = mag[static_cast<size_t>(b - 1)];
				const float m1 = mag[static_cast<size_t>(b)];
				const float m2 = mag[static_cast<size_t>(b + 1)];
				if (m1 >= m0 && m1 >= m2 && m1 > maxMag * 0.015f)
				{
					// Parabolic bin interpolation for accurate partial frequency
					const float denom = m0 - 2.0f * m1 + m2;
					const float delta = (std::abs(denom) > 1e-8f)
						? std::clamp(0.5f * (m0 - m2) / denom, -0.5f, 0.5f) : 0.0f;
					const float freqHz = (static_cast<float>(b) + delta) * binHz;
					if (freqHz >= 25.0f && freqHz < static_cast<float>(sr) * 0.44f)
					{
						peaks.push_back(PeakCand{ freqHz / rootHz, m1, b });
					}
				}
			}

			std::sort(peaks.begin(), peaks.end(), [](const PeakCand& a, const PeakCand& b) {
				return a.amp > b.amp;
			});

			// Pick top kSpecPartials peaks with >= 2-bin separation, then sort ascending by frequency
			std::vector<WaveForgeGranularSample::SpectralPartial> chosen;
			chosen.reserve(WaveForgeGranularSample::kSpecPartials);
			std::vector<int> usedBins;
			usedBins.reserve(WaveForgeGranularSample::kSpecPartials);
			float sumSq = 0.0f;
			for (const auto& pk : peaks)
			{
				if (static_cast<int>(chosen.size()) >= WaveForgeGranularSample::kSpecPartials) { break; }
				bool tooClose = false;
				for (int ub : usedBins)
				{
					if (std::abs(ub - pk.bin) < 2) { tooClose = true; break; }
				}
				if (tooClose) { continue; }
				usedBins.push_back(pk.bin);
				chosen.push_back(WaveForgeGranularSample::SpectralPartial{ pk.freqRatio, pk.amp });
				sumSq += pk.amp * pk.amp;
			}

			const float rmsNorm = (sumSq > 1e-10f) ? (1.0f / std::sqrt(sumSq)) : 0.0f;
			std::sort(chosen.begin(), chosen.end(), [](const auto& a, const auto& b) {
				return a.freqRatio < b.freqRatio;
			});

			dst.count = static_cast<int>(chosen.size());
			for (int k = 0; k < dst.count; ++k)
			{
				dst.partials[static_cast<size_t>(k)].freqRatio = chosen[static_cast<size_t>(k)].freqRatio;
				dst.partials[static_cast<size_t>(k)].amp = chosen[static_cast<size_t>(k)].amp * rmsNorm;
			}
		}
	}

	// Offline (non-RT) YIN fundamental pitch estimator for loaded granular samples.
	// Falls back to C4 (261.6256 Hz) for unpitched FX, noise, breath, chimes, or percussion loops.
	static float estimateGranularRootFreq(const std::vector<SampleFrame>& frames, double sampleRate)
	{
		constexpr float kFallbackHz = 261.6256f; // C4
		if (frames.size() < 1024 || !std::isfinite(sampleRate) || sampleRate < 8000.0)
		{
			return kFallbackHz;
		}

		// Locate the loudest 1024-frame segment within the first 1.5 s
		const size_t searchLimit = std::min<size_t>(frames.size(), static_cast<size_t>(sampleRate * 1.5));
		constexpr size_t kBlockLen = 1024;
		constexpr size_t kHop = 512;
		size_t bestStart = 0;
		double bestRmsSq = -1.0;
		for (size_t s = 0; s + kBlockLen <= searchLimit; s += kHop)
		{
			double sumSq = 0.0;
			for (size_t i = 0; i < kBlockLen; ++i)
			{
				const float m = 0.5f * (frames[s + i][0] + frames[s + i][1]);
				sumSq += static_cast<double>(m) * m;
			}
			if (sumSq > bestRmsSq)
			{
				bestRmsSq = sumSq;
				bestStart = s;
			}
		}

		const size_t winLen = std::min<size_t>(4096, frames.size() - bestStart);
		if (winLen < 512) { return kFallbackHz; }

		std::vector<float> win(winLen);
		float peak = 0.0f;
		double mean = 0.0;
		for (size_t i = 0; i < winLen; ++i)
		{
			const float m = 0.5f * (frames[bestStart + i][0] + frames[bestStart + i][1]);
			const float clean = std::isfinite(m) ? m : 0.0f;
			win[i] = clean;
			mean += static_cast<double>(clean);
			peak = std::max(peak, std::abs(clean));
		}
		if (peak < 0.01f) { return kFallbackHz; }

		const float meanF = static_cast<float>(mean / static_cast<double>(winLen));
		for (float& s : win) { s -= meanF; }

		const int tauMin = std::max(16, static_cast<int>(sampleRate / 1100.0));
		const int tauMax = std::min(static_cast<int>(winLen / 2), static_cast<int>(sampleRate / 65.0));
		if (tauMax <= tauMin + 2) { return kFallbackHz; }

		const size_t W = std::min<size_t>(2048, winLen - static_cast<size_t>(tauMax));
		if (W < 64) { return kFallbackHz; }

		std::vector<float> cmndf(static_cast<size_t>(tauMax + 1), 1.0f);
		double runningSum = 0.0;
		for (int tau = 1; tau <= tauMax; ++tau)
		{
			double diffSum = 0.0;
			const size_t tIdx = static_cast<size_t>(tau);
			for (size_t i = 0; i < W; ++i)
			{
				const float d = win[i] - win[i + tIdx];
				diffSum += static_cast<double>(d) * d;
			}
			runningSum += diffSum;
			cmndf[tIdx] = (runningSum > 1e-12)
				? static_cast<float>((diffSum * static_cast<double>(tau)) / runningSum)
				: 1.0f;
		}

		// Find first dip below YIN threshold (0.15) and descend to its local minimum
		int bestTau = -1;
		for (int tau = tauMin; tau < tauMax; ++tau)
		{
			if (cmndf[static_cast<size_t>(tau)] < 0.15f)
			{
				while (tau + 1 < tauMax && cmndf[static_cast<size_t>(tau + 1)] < cmndf[static_cast<size_t>(tau)])
				{
					++tau;
				}
				bestTau = tau;
				break;
			}
		}
		if (bestTau < tauMin || bestTau >= tauMax) { return kFallbackHz; }

		// Parabolic interpolation around bestTau
		double refinedTau = static_cast<double>(bestTau);
		if (bestTau > 1 && bestTau < tauMax)
		{
			const double s0 = cmndf[static_cast<size_t>(bestTau - 1)];
			const double s1 = cmndf[static_cast<size_t>(bestTau)];
			const double s2 = cmndf[static_cast<size_t>(bestTau + 1)];
			const double denom = 2.0 * (2.0 * s1 - s2 - s0);
			if (std::abs(denom) > 1e-9)
			{
				const double delta = std::clamp((s2 - s0) / denom, -0.5, 0.5);
				refinedTau += delta;
			}
		}
		if (refinedTau <= 0.0 || !std::isfinite(refinedTau)) { return kFallbackHz; }

		const float hz = static_cast<float>(sampleRate / refinedTau);
		if (!std::isfinite(hz) || hz < 65.0f || hz > 1100.0f) { return kFallbackHz; }
		return hz;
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
// Off-RT Microtuning & Scala (.scl) Scale Table Builder (zero RT allocations)
// ============================================================================
struct WaveForgeTuningTable
{
	bool enabled = false;
	std::array<float, 128> keyFreqHz{};
};

class WaveForgeTuningBuilder
{
public:
	static constexpr int kBuiltinCount = 8; // 0=12-TET, 1=Just, 2=Pythag, 3=Meantone, 4=19-EDO, 5=24-EDO, 6=31-EDO, 7=Bohlen-Pierce

	static void fillEqualTemperament(WaveForgeTuningTable& out) noexcept
	{
		out.enabled = false;
		for (int k = 0; k < 128; ++k)
		{
			out.keyFreqHz[static_cast<size_t>(k)] = 440.0f * std::exp2(static_cast<float>(k - 69) / 12.0f);
		}
	}

	static void buildFromCents(
		const double* stepCents,
		int stepCount,
		int rootKey,
		WaveForgeTuningTable& out) noexcept
	{
		if (!stepCents || stepCount <= 0 || stepCount > 128)
		{
			fillEqualTemperament(out);
			return;
		}
		const double periodCents = stepCents[stepCount - 1];
		if (!std::isfinite(periodCents) || periodCents <= 1.0)
		{
			fillEqualTemperament(out);
			return;
		}
		const int root = std::clamp(rootKey, 0, 11);
		const int rootMidi = 60 + root; // C4..B4 anchored to A4 = 440 Hz in 12-TET
		const double rootFreq = 440.0 * std::exp2(static_cast<double>(rootMidi - 69) / 12.0);

		out.enabled = true;
		for (int k = 0; k < 128; ++k)
		{
			const int rel = k - rootMidi;
			int oct = rel / stepCount;
			int deg = rel % stepCount;
			if (deg < 0)
			{
				deg += stepCount;
				--oct;
			}
			const double degCents = (deg == 0) ? 0.0 : stepCents[deg - 1];
			const double totalCents = static_cast<double>(oct) * periodCents + degCents;
			const double f = rootFreq * std::exp2(totalCents / 1200.0);
			out.keyFreqHz[static_cast<size_t>(k)] = static_cast<float>(std::clamp(f, 8.0, 22000.0));
		}
	}

	static void buildBuiltin(int presetIdx, int rootKey, WaveForgeTuningTable& out) noexcept
	{
		auto buildEdo = [&](int edo) {
			std::array<double, 128> c{};
			for (int i = 0; i < edo; ++i)
			{
				c[static_cast<size_t>(i)] = 1200.0 * static_cast<double>(i + 1) / static_cast<double>(edo);
			}
			buildFromCents(c.data(), edo, rootKey, out);
		};
		auto ratioCents = [](double num, double den) -> double {
			return 1200.0 * std::log2(num / den);
		};

		switch (presetIdx)
		{
			case 0: // 12-TET (standard equal temperament)
				fillEqualTemperament(out);
				break;
			case 1: // 5-Limit Just Intonation (pure beatless chords)
			{
				const double c[12] = {
					ratioCents(16, 15), ratioCents(9, 8), ratioCents(6, 5), ratioCents(5, 4),
					ratioCents(4, 3), ratioCents(45, 32), ratioCents(3, 2), ratioCents(8, 5),
					ratioCents(5, 3), ratioCents(9, 5), ratioCents(15, 8), 1200.0
				};
				buildFromCents(c, 12, rootKey, out);
				break;
			}
			case 2: // Pythagorean (pure 3:2 fifths)
			{
				const double c[12] = {
					ratioCents(256, 243), ratioCents(9, 8), ratioCents(32, 27), ratioCents(81, 64),
					ratioCents(4, 3), ratioCents(729, 512), ratioCents(3, 2), ratioCents(128, 81),
					ratioCents(27, 16), ratioCents(16, 9), ratioCents(243, 128), 1200.0
				};
				buildFromCents(c, 12, rootKey, out);
				break;
			}
			case 3: // Quarter-Comma Meantone (pure 5:4 major thirds)
			{
				const double c[12] = {
					76.049, 193.157, 310.265, 386.314, 503.422, 579.471,
					696.578, 772.627, 889.735, 1006.843, 1082.892, 1200.0
				};
				buildFromCents(c, 12, rootKey, out);
				break;
			}
			case 4: // 19-EDO
				buildEdo(19);
				break;
			case 5: // 24-EDO (Quarter-Tone)
				buildEdo(24);
				break;
			case 6: // 31-EDO (near-exact 5- and 7-limit harmonies)
				buildEdo(31);
				break;
			case 7: // Bohlen-Pierce (13 equal steps per 3/1 tritave)
			{
				const double tritave = ratioCents(3.0, 1.0);
				double c[13]{};
				for (int i = 0; i < 13; ++i)
				{
					c[i] = tritave * static_cast<double>(i + 1) / 13.0;
				}
				buildFromCents(c, 13, rootKey, out);
				break;
			}
			default:
				fillEqualTemperament(out);
				break;
		}
	}

	static bool parseScl(
		const std::string& sclText,
		int rootKey,
		WaveForgeTuningTable& out,
		std::string* outDesc = nullptr)
	{
		auto trim = [](std::string_view sv) -> std::string_view {
			while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t' || sv.front() == '\r')) { sv.remove_prefix(1); }
			while (!sv.empty() && (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r')) { sv.remove_suffix(1); }
			return sv;
		};

		bool gotDesc = false;
		bool gotCount = false;
		int expectedCount = 0;
		std::array<double, 128> cents{};
		int parsedCount = 0;

		size_t pos = 0;
		while (pos <= sclText.size())
		{
			size_t nl = sclText.find('\n', pos);
			if (nl == std::string::npos) { nl = sclText.size(); }
			std::string_view line = trim(std::string_view(sclText).substr(pos, nl - pos));
			pos = nl + 1;

			if (!line.empty() && line.front() == '!') { continue; }
			if (!gotDesc)
			{
				gotDesc = true;
				if (outDesc) { *outDesc = std::string(line); }
				continue;
			}
			if (line.empty()) { continue; }
			if (!gotCount)
			{
				char* endPtr = nullptr;
				std::string tok(line);
				long n = std::strtol(tok.c_str(), &endPtr, 10);
				if (endPtr == tok.c_str() || n < 1 || n > 128) { return false; }
				expectedCount = static_cast<int>(n);
				gotCount = true;
				continue;
			}
			if (parsedCount >= expectedCount) { break; }

			// Extract first whitespace-delimited pitch token
			size_t sp = line.find_first_of(" \t");
			std::string tok(sp == std::string_view::npos ? line : line.substr(0, sp));
			double cVal = 0.0;
			if (tok.find('.') != std::string::npos)
			{
				char* endPtr = nullptr;
				cVal = std::strtod(tok.c_str(), &endPtr);
				if (endPtr == tok.c_str() || !std::isfinite(cVal)) { return false; }
			}
			else if (const size_t slash = tok.find('/'); slash != std::string::npos)
			{
				char* e1 = nullptr;
				char* e2 = nullptr;
				const double num = std::strtod(tok.substr(0, slash).c_str(), &e1);
				const double den = std::strtod(tok.substr(slash + 1).c_str(), &e2);
				if (e1 == tok.c_str() || num <= 0.0 || den <= 0.0 || !std::isfinite(num) || !std::isfinite(den))
				{
					return false;
				}
				cVal = 1200.0 * std::log2(num / den);
			}
			else
			{
				char* endPtr = nullptr;
				const double ratio = std::strtod(tok.c_str(), &endPtr);
				if (endPtr == tok.c_str() || ratio <= 0.0 || !std::isfinite(ratio)) { return false; }
				cVal = 1200.0 * std::log2(ratio);
			}
			cents[static_cast<size_t>(parsedCount++)] = cVal;
		}

		if (!gotCount || parsedCount != expectedCount || expectedCount <= 0) { return false; }
		buildFromCents(cents.data(), parsedCount, rootKey, out);
		return true;
	}
};

// ============================================================================
// Breakpoint Spline Curve (MSEG) for Wave Sequencer Curve Mode
// ============================================================================
struct WaveForgeCurvePoint
{
	float x = 0.0f;       // Normalized cycle position in [0, 1] (sorted ascending; first=0, last=1)
	float y = 0.5f;       // Normalized modulation value in [0, 1]
	float tension = 0.0f; // Curve bend in [-0.98, +0.98] for segment [i -> i+1]
};

struct WaveForgeSeqCurve
{
	static constexpr int kMaxPoints = 16;
	static constexpr int kPresetCount = 6;

	int count = 4;
	std::array<WaveForgeCurvePoint, kMaxPoints> points{};

	// Fast rational curve shaping (zero pow/exp, 100% RTSan-safe, exact DSP/UI parity)
	static inline float shapeUnit(float t, float tension) noexcept LMMS_NONBLOCKING
	{
		const float u = std::clamp(t, 0.0f, 1.0f);
		const float tn = std::clamp(std::isfinite(tension) ? tension : 0.0f, -0.98f, 0.98f);
		if (std::abs(tn) < 1e-4f) { return u; }
		const float k = std::abs(tn) * 6.0f;
		if (tn > 0.0f)
		{
			return (u * (1.0f + k)) / (1.0f + k * u);
		}
		const float inv = 1.0f - u;
		return 1.0f - (inv * (1.0f + k)) / (1.0f + k * inv);
	}

	void sanitize() noexcept LMMS_NONBLOCKING
	{
		count = std::clamp(count, 2, kMaxPoints);
		for (int i = 0; i < count; ++i)
		{
			auto& pt = points[static_cast<size_t>(i)];
			pt.x = std::clamp(std::isfinite(pt.x) ? pt.x : 0.0f, 0.0f, 1.0f);
			pt.y = std::clamp(std::isfinite(pt.y) ? pt.y : 0.5f, 0.0f, 1.0f);
			pt.tension = std::clamp(std::isfinite(pt.tension) ? pt.tension : 0.0f, -0.98f, 0.98f);
		}
		// Stable insertion sort by x ascending (zero allocation)
		for (int i = 1; i < count; ++i)
		{
			const WaveForgeCurvePoint key = points[static_cast<size_t>(i)];
			int j = i;
			while (j > 0 && points[static_cast<size_t>(j - 1)].x > key.x)
			{
				points[static_cast<size_t>(j)] = points[static_cast<size_t>(j - 1)];
				--j;
			}
			points[static_cast<size_t>(j)] = key;
		}
		points[0].x = 0.0f;
		points[static_cast<size_t>(count - 1)].x = 1.0f;
		points[static_cast<size_t>(count - 1)].tension = 0.0f;
	}

	float evaluate(float phase01) const noexcept LMMS_NONBLOCKING
	{
		const int n = std::clamp(count, 2, kMaxPoints);
		const float x = std::clamp(std::isfinite(phase01) ? phase01 : 0.0f, 0.0f, 1.0f);
		if (x <= points[0].x) { return std::clamp(points[0].y, 0.0f, 1.0f); }
		if (x >= points[static_cast<size_t>(n - 1)].x)
		{
			return std::clamp(points[static_cast<size_t>(n - 1)].y, 0.0f, 1.0f);
		}

		int seg = 0;
		for (int i = 0; i < n - 1; ++i)
		{
			if (x <= points[static_cast<size_t>(i + 1)].x)
			{
				seg = i;
				break;
			}
		}
		const auto& p0 = points[static_cast<size_t>(seg)];
		const auto& p1 = points[static_cast<size_t>(seg + 1)];
		const float dx = p1.x - p0.x;
		if (dx < 1e-5f)
		{
			return std::clamp(p1.y, 0.0f, 1.0f);
		}
		const float u = std::clamp((x - p0.x) / dx, 0.0f, 1.0f);
		const float s = shapeUnit(u, p0.tension);
		return std::clamp(p0.y + (p1.y - p0.y) * s, 0.0f, 1.0f);
	}

	static WaveForgeSeqCurve makePreset(int presetIdx) noexcept
	{
		WaveForgeSeqCurve c;
		switch (presetIdx)
		{
			case 1: // Ramp Up
				c.count = 3;
				c.points[0] = {0.0f, 0.02f, -0.35f};
				c.points[1] = {0.98f, 0.98f, 0.0f};
				c.points[2] = {1.0f, 0.02f, 0.0f};
				break;
			case 2: // Pluck / Decay
				c.count = 3;
				c.points[0] = {0.0f, 1.0f, 0.55f};
				c.points[1] = {0.55f, 0.16f, 0.35f};
				c.points[2] = {1.0f, 0.02f, 0.0f};
				break;
			case 3: // Wobble / Dub
				c.count = 5;
				c.points[0] = {0.0f, 0.06f, 0.45f};
				c.points[1] = {0.25f, 0.94f, -0.45f};
				c.points[2] = {0.50f, 0.10f, 0.45f};
				c.points[3] = {0.75f, 0.94f, -0.45f};
				c.points[4] = {1.0f, 0.06f, 0.0f};
				break;
			case 4: // Bounce / Rhythm
				c.count = 6;
				c.points[0] = {0.0f, 1.0f, 0.60f};
				c.points[1] = {0.34f, 0.08f, 0.0f};
				c.points[2] = {0.36f, 0.78f, 0.55f};
				c.points[3] = {0.67f, 0.08f, 0.0f};
				c.points[4] = {0.69f, 0.55f, 0.50f};
				c.points[5] = {1.0f, 0.06f, 0.0f};
				break;
			case 5: // Triangle
				c.count = 3;
				c.points[0] = {0.0f, 0.0f, 0.0f};
				c.points[1] = {0.5f, 1.0f, 0.0f};
				c.points[2] = {1.0f, 0.0f, 0.0f};
				break;
			case 0: // Swell / Arch (default)
			default:
				c.count = 4;
				c.points[0] = {0.0f, 0.12f, 0.35f};
				c.points[1] = {0.28f, 0.92f, -0.30f};
				c.points[2] = {0.68f, 0.24f, 0.35f};
				c.points[3] = {1.0f, 0.12f, 0.0f};
				break;
		}
		c.sanitize();
		return c;
	}

	static WaveForgeSeqCurve defaultCurve() noexcept { return makePreset(0); }

	static WaveForgeSeqCurve fromBars(const float* barVals, int steps) noexcept
	{
		WaveForgeSeqCurve c;
		if (!barVals || steps < 2)
		{
			return defaultCurve();
		}
		const int st = std::clamp(steps, 2, 8);
		c.count = st + 1;
		for (int i = 0; i < st; ++i)
		{
			const float x = static_cast<float>(i) / static_cast<float>(st);
			const float y = std::clamp(std::isfinite(barVals[i]) ? barVals[i] : 0.5f, 0.0f, 1.0f);
			c.points[static_cast<size_t>(i)] = {x, y, 0.0f};
		}
		c.points[static_cast<size_t>(st)] = {
			1.0f,
			std::clamp(std::isfinite(barVals[0]) ? barVals[0] : 0.5f, 0.0f, 1.0f),
			0.0f
		};
		c.sanitize();
		return c;
	}
};

// ============================================================================
// Pure RT-safe Polyphonic / Mono / Legato Wavetable Synth DSP Engine
// ============================================================================
class WaveForgeDsp
{
public:
	static constexpr int kMaxVoices = 16;
	static constexpr int kMaxUnison = 8;
	static constexpr int kSeqMaxSteps = 8;
	static constexpr int kScopeSize = 64;
	static constexpr int kModMatrixSlots = 8;
	static constexpr int kHarmonicCount = 32;
	static constexpr int kCombMaxDelay = 8192;
	static constexpr int kMacroCount = 4;
	static constexpr int kMaxGrainsPerOsc = 12;
	static constexpr int kHannTableSize = 256;
	static constexpr int kVisGrains = 8;

	struct LfoParams
	{
		WaveForgeLfoShape shape = WaveForgeLfoShape::Sine;
		bool sync = true;
		float rateHz = 2.0f;       // 0.05..30 Hz
		int rateSyncIdx = 3;       // 0=1/1, 1=1/2, 2=1/4, 3=1/4T, 4=1/8, 5=1/8T, 6=1/16, 7=1/16T, 8=1/32
		bool retrigger = true;
	};

	struct ModSlot
	{
		WaveForgeModSource source = WaveForgeModSource::None;
		WaveForgeModDest dest = WaveForgeModDest::None;
		float amount = 0.0f;       // -1..+1
	};

	struct Params
	{
		// Oscillator A
		WaveForgeOscEngine oscAEngine = WaveForgeOscEngine::Wavetable;
		WaveForgeGranularMode oscAGranMode = WaveForgeGranularMode::Smooth;
		WaveForgeSamplerMode oscASamplerMode = WaveForgeSamplerMode::OneShot;
		const WaveForgeWavetableBank* bankA = nullptr;
		const WaveForgeGranularSample* granularA = nullptr;
		float oscAPos = 0.2f;       // 0..1 (WT frame, Granular center, or Sampler start/scrub pos)
		WaveForgeWarpMode oscAWarpMode = WaveForgeWarpMode::Off;
		float oscAWarpAmt = 0.0f;   // 0..1 (WT warp, Granular grain size, or Sampler window length)
		int oscAOctave = 0;         // -2..+2
		int oscASemi = 0;           // -12..+12
		int oscAUnison = 1;         // 1..8 (WT/Sampler unison or Granular density)
		float oscADetune = 0.25f;   // 0..1 (WT detune, Granular spray, or Sampler loop xfade)
		float oscASpread = 0.65f;   // 0..1
		float oscABlend = 0.75f;    // 0..1 (center vs side voices)
		float oscAPhaseRand = 0.85f;// 0..1 (WT phase rand, Granular jitter, or Sampler tape inertia)
		bool oscABypassFilter = false;
		float oscALevel = 0.85f;    // 0..2
		float oscASampleStart = 0.0f;  // 0..1 (GRN & SMP slice start)
		float oscASampleEnd = 1.0f;    // 0..1 (GRN & SMP slice end)
		float oscASampleGainDb = 0.0f; // -18..+24 dB (GRN & SMP slice gain trim)
		float oscASamplePitch = 0.0f;  // -24..+24 st (GRN & SMP pitch & fine tune)
		float oscAGrainEdge = 0.0f;    // 0..1 (GRN Tukey grain window hardness: 0=Hann, 1=Flat-Top)
		WaveForgeSpectralParams oscASpec{};

		// Oscillator B
		WaveForgeOscEngine oscBEngine = WaveForgeOscEngine::Wavetable;
		WaveForgeGranularMode oscBGranMode = WaveForgeGranularMode::Smooth;
		WaveForgeSamplerMode oscBSamplerMode = WaveForgeSamplerMode::OneShot;
		const WaveForgeWavetableBank* bankB = nullptr;
		const WaveForgeGranularSample* granularB = nullptr;
		float oscBPos = 0.5f;       // 0..1 (WT frame, Granular center, or Sampler start/scrub pos)
		WaveForgeWarpMode oscBWarpMode = WaveForgeWarpMode::Off;
		float oscBWarpAmt = 0.0f;   // 0..1 (WT warp, Granular grain size, or Sampler window length)
		int oscBOctave = 0;         // -2..+2
		int oscBSemi = 0;           // -12..+12
		int oscBUnison = 1;         // 1..8 (WT/Sampler unison or Granular density)
		float oscBDetune = 0.25f;   // 0..1 (WT detune, Granular spray, or Sampler loop xfade)
		float oscBSpread = 0.65f;   // 0..1
		float oscBBlend = 0.75f;    // 0..1
		float oscBPhaseRand = 0.85f;// 0..1 (WT phase rand, Granular jitter, or Sampler tape inertia)
		bool oscBBypassFilter = false;
		float oscBLevel = 0.45f;    // 0..2
		float oscBSampleStart = 0.0f;  // 0..1 (GRN & SMP slice start)
		float oscBSampleEnd = 1.0f;    // 0..1 (GRN & SMP slice end)
		float oscBSampleGainDb = 0.0f; // -18..+24 dB (GRN & SMP slice gain trim)
		float oscBSamplePitch = 0.0f;  // -24..+24 st (GRN & SMP pitch & fine tune)
		float oscBGrainEdge = 0.0f;    // 0..1 (GRN Tukey grain window hardness: 0=Hann, 1=Flat-Top)
		WaveForgeSpectralParams oscBSpec{};

		// Sub & Noise / Attack Transient
		float subLevel = 0.2f;      // 0..1
		int subOctave = -1;         // -2..-1
		bool subBypassFilter = false;
		float noiseLevel = 0.0f;    // 0..1
		WaveForgeNoiseMode noiseMode = WaveForgeNoiseMode::Colored;
		bool noiseBypassFilter = false;
		const WaveForgeTransientSample* transientSample = nullptr;

		// 2D Morph Pad (automatable & ModulatorRack-targetable)
		float morphX = 0.5f;        // 0..1
		float morphY = 0.5f;        // 0..1
		WaveForgeMorphMode morphMode = WaveForgeMorphMode::Vector4Corner;

		// Tempo-Synced 8-Step Wave Sequencer (Bars or Breakpoint Curve MSEG mode)
		bool wseqEnabled = false;
		bool wseqCurveMode = false;
		int wseqSteps = 8;          // 2..8
		int wseqRateIdx = 3;        // 0=1/1, 1=1/2, 2=1/4, 3=1/8, 4=1/8T, 5=1/16, 6=1/32
		float wseqGlide = 0.25f;    // 0..1
		WaveForgeSeqTarget wseqTarget = WaveForgeSeqTarget::OscABPos;
		std::array<float, kSeqMaxSteps> wseqWave = {0.1f, 0.35f, 0.7f, 0.45f, 0.9f, 0.6f, 0.25f, 0.8f};
		std::array<float, kSeqMaxSteps> wseqPitch = {0.0f, 0.0f, 7.0f, 0.0f, 12.0f, 7.0f, 0.0f, 5.0f};
		const WaveForgeSeqCurve* wseqCurve = nullptr;

		// ZDF Multi-Mode / Formant / Comb Filter & Drive
		WaveForgeFilterMode filterMode = WaveForgeFilterMode::Lp24;
		float filterCutoffHz = 6500.0f; // 20..20000
		float filterRes = 0.2f;         // 0..1
		float filterDriveDb = 0.0f;     // 0..18
		WaveForgeDriveMode filterDriveMode = WaveForgeDriveMode::Soft;
		bool filterDrivePost = false;
		float filterKeytrack = 0.35f;   // 0..1
		float filterEnvAmt = 0.35f;     // -1..+1

		// Amp Envelope (ENV 1)
		float ampAttackSec = 0.008f;
		float ampDecaySec = 0.35f;
		float ampSustain = 0.78f;
		float ampReleaseSec = 0.25f;
		float ampCurve = 0.0f;      // -1..+1

		// Mod/Filter Envelope (ENV 2)
		float modAttackSec = 0.005f;
		float modDecaySec = 0.45f;
		float modSustain = 0.25f;
		float modReleaseSec = 0.30f;
		float modCurve = 0.0f;      // -1..+1
		float modToPosA = 0.0f;     // -1..+1

		// Aux Per-Voice Envelope (ENV 3)
		float env3AttackSec = 0.002f;
		float env3DecaySec = 0.18f;
		float env3Sustain = 0.0f;
		float env3ReleaseSec = 0.15f;
		float env3Curve = 0.35f;    // -1..+1

		// 2 Per-Voice LFOs
		std::array<LfoParams, 2> lfo{};

		// 8-Slot Per-Voice Modulation Matrix
		std::array<ModSlot, kModMatrixSlots> modMatrix{};

		// 4 Named Performance Macros (0..1)
		std::array<float, kMacroCount> macros{0.0f, 0.0f, 0.0f, 0.0f};

		// Voice Mode & Portamento Glide
		WaveForgeVoiceMode voiceMode = WaveForgeVoiceMode::Poly;
		float glideMs = 0.0f;       // 0..1000 ms
		bool glideAlways = false;   // false = legato-only glide, true = always glide

		// Expressive MIDI performance state
		float modWheel = 0.0f;      // 0..1
		float aftertouch = 0.0f;    // 0..1

		// Master
		float masterGainDb = 0.0f;  // -24..+12
		float pitchBendSemis = 0.0f;
	};

	WaveForgeDsp() noexcept
	{
		for (int i = 0; i < kHannTableSize; ++i)
		{
			const float ph = (static_cast<float>(i) / static_cast<float>(kHannTableSize)) * 2.0f * std::numbers::pi_v<float>;
			m_hannTable[static_cast<size_t>(i)] = 0.5f * (1.0f - std::cos(ph));
		}
		m_hannTable[static_cast<size_t>(kHannTableSize)] = 0.0f;
		WaveForgeTableBuilder::buildDefaultTransient(m_defaultTransient, 44100.0);
		WaveForgeTableBuilder::buildDefaultGranularSample(m_defaultGranular, 44100.0);
		reset();
	}

	void reset() noexcept LMMS_NONBLOCKING
	{
		for (auto& v : m_voices) { v = Voice{}; }
		for (auto& h : m_heldStack) { h = HeldNote{}; }
		m_heldCount = 0;
		m_lastPlayedFreqHz = 0.0f;
		m_voiceMode = WaveForgeVoiceMode::Poly;
		m_glideMs = 0.0f;
		m_glideAlways = false;
		m_smoothMacros = {0.0f, 0.0f, 0.0f, 0.0f};
		m_smoothPitchBend = 0.0f;
		m_smoothModWheel = 0.0f;
		m_smoothAftertouch = 0.0f;
		m_smoothMasterLin = 0.42f;
		m_smoothCutLog = 12.666f;
		m_smoothRes = 0.2f;
		m_smoothInit = false;
		m_lastFilterMode = WaveForgeFilterMode::Lp24;
		m_seqPhase = 0.0;
		m_seqCurveSmooth = 0.5f;
		m_seqCurveSmoothInit = false;
		m_freeLfoPhase = {0.0f, 0.25f};
		m_phaseRandA = 0.85f;
		m_phaseRandB = 0.85f;
		m_voiceAgeCounter = 0;
		m_rng = 0x7A41C39Du;
		m_scopeWrite = 0;
		m_rtPreviewActive = false;
		m_rtPreviewSlot = 0;
		m_rtPreviewFramePos = 0.0;
		m_rtPreviewAge = 0;
		m_rtPreviewAckSeq.store(m_previewReqSeq.load(std::memory_order_relaxed), std::memory_order_relaxed);
		m_previewPlaying.store(false, std::memory_order_relaxed);
		m_previewPlayingSlot.store(-1, std::memory_order_relaxed);
		m_visPreviewPos.store(-1.0f, std::memory_order_relaxed);
		m_activeVoices.store(0, std::memory_order_relaxed);
		m_activeSeqStep.store(0, std::memory_order_relaxed);
		m_activeSeqPhaseNorm.store(0.0f, std::memory_order_relaxed);
		m_livePosA.store(0.2f, std::memory_order_relaxed);
		m_livePosB.store(0.5f, std::memory_order_relaxed);
		m_outputPeak.store(0.0f, std::memory_order_relaxed);
		for (auto& s : m_scope) { s.store(0.0f, std::memory_order_relaxed); }
		for (int g = 0; g < kVisGrains; ++g)
		{
			m_visGrainPosA[static_cast<size_t>(g)].store(0.0f, std::memory_order_relaxed);
			m_visGrainEnvA[static_cast<size_t>(g)].store(0.0f, std::memory_order_relaxed);
			m_visGrainPosB[static_cast<size_t>(g)].store(0.0f, std::memory_order_relaxed);
			m_visGrainEnvB[static_cast<size_t>(g)].store(0.0f, std::memory_order_relaxed);
		}
		m_visSamplerPosA.store(-1.0f, std::memory_order_relaxed);
		m_visSamplerPosB.store(-1.0f, std::memory_order_relaxed);
	}

	void setUnisonPhaseRandom(float phaseRandA, float phaseRandB) noexcept LMMS_NONBLOCKING
	{
		m_phaseRandA = std::clamp(std::isfinite(phaseRandA) ? phaseRandA : 0.85f, 0.0f, 1.0f);
		m_phaseRandB = std::clamp(std::isfinite(phaseRandB) ? phaseRandB : 0.85f, 0.0f, 1.0f);
	}

	void setVoiceConfig(WaveForgeVoiceMode mode, float glideMs, bool glideAlways) noexcept LMMS_NONBLOCKING
	{
		m_voiceMode = mode;
		m_glideMs = std::clamp(std::isfinite(glideMs) ? glideMs : 0.0f, 0.0f, 1000.0f);
		m_glideAlways = glideAlways;
	}

	void noteOn(uint32_t tag, float freqHz, float velocity, float pan) noexcept LMMS_NONBLOCKING
	{
		if (freqHz <= 1.0f || !std::isfinite(freqHz)) { return; }

		const float targetHz = std::clamp(freqHz, 12.0f, 18000.0f);
		const float vel = std::clamp(std::isfinite(velocity) ? velocity : 0.8f, 0.01f, 1.0f);
		const float pn = std::clamp(std::isfinite(pan) ? pan : 0.0f, -1.0f, 1.0f);
		const bool hadHeldNotes = (m_heldCount > 0);
		const float prevFreqHz = m_lastPlayedFreqHz;

		// Push onto fixed-capacity last-note-priority stack
		pushHeldNote(tag, targetHz, vel, pn);
		m_lastPlayedFreqHz = targetHz;

		if (m_voiceMode == WaveForgeVoiceMode::Mono || m_voiceMode == WaveForgeVoiceMode::Legato)
		{
			// Smoothly fade out any stray poly voices (slots 1..kMaxVoices-1) without clicking
			for (int i = 1; i < kMaxVoices; ++i)
			{
				if (m_voices[static_cast<size_t>(i)].active)
				{
					m_voices[static_cast<size_t>(i)].fastKill = true;
				}
			}

			Voice& v = m_voices[0];
			const bool voiceCurrentlyHeld = v.active && !v.fastKill && v.ampEnv.stage != EnvStage::Release && hadHeldNotes;
			const bool shouldGlide = (m_glideMs > 0.5f)
				&& (prevFreqHz > 1.0f)
				&& (m_glideAlways || voiceCurrentlyHeld);

			if (m_voiceMode == WaveForgeVoiceMode::Legato && voiceCurrentlyHeld)
			{
				// True Legato: keep oscillator phases & envelopes running; smoothly glide pitch
				v.tag = tag;
				v.velocity = vel;
				v.pan = pn;
				v.targetFreqHz = targetHz;
				v.targetLog2Freq = std::log2(targetHz);
				if (!shouldGlide)
				{
					v.baseFreqHz = targetHz;
					v.currentLog2Freq = v.targetLog2Freq;
				}
				return;
			}

			// Fresh attack or Mono retrigger (preserve current ampEnv level if already active to prevent zero-step click!)
			const float startHz = shouldGlide
				? (v.active ? v.baseFreqHz : prevFreqHz)
				: targetHz;
			initFreshVoice(v, 0, tag, startHz, targetHz, vel, pn, v.active);
			return;
		}

		// Polyphonic voice allocation: find free slot or steal quietest/releasing voice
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
			float bestScore = 1e9f;
			for (int i = 0; i < kMaxVoices; ++i)
			{
				const auto& v = m_voices[static_cast<size_t>(i)];
				const float score = (v.ampEnv.stage == EnvStage::Release || v.fastKill ? 0.0f : 10.0f) + v.ampEnv.level;
				if (score < bestScore)
				{
					bestScore = score;
					slot = i;
				}
			}
		}
		if (slot < 0) { slot = 0; }

		const bool polyGlide = (m_glideMs > 0.5f) && (prevFreqHz > 1.0f) && (m_glideAlways || hadHeldNotes);
		const float startHz = polyGlide ? prevFreqHz : targetHz;
		initFreshVoice(m_voices[static_cast<size_t>(slot)], slot, tag, startHz, targetHz, vel, pn, false);
	}

	void noteOff(uint32_t tag) noexcept LMMS_NONBLOCKING
	{
		removeHeldNote(tag);

		if (m_voiceMode == WaveForgeVoiceMode::Mono || m_voiceMode == WaveForgeVoiceMode::Legato)
		{
			Voice& v = m_voices[0];
			if (!v.active) { return; }

			// Releasing a non-top background held key must NOT disturb or retrigger the currently sounding note!
			if (v.tag != tag && m_heldCount > 0)
			{
				return;
			}

			if (m_heldCount > 0)
			{
				// Last-note priority: glide back to the most recent still-held key!
				const HeldNote& top = m_heldStack[static_cast<size_t>(m_heldCount - 1)];
				const bool shouldGlide = (m_glideMs > 0.5f);
				v.tag = top.tag;
				v.velocity = top.velocity;
				v.pan = top.pan;
				v.targetFreqHz = top.freqHz;
				v.targetLog2Freq = std::log2(top.freqHz);
				m_lastPlayedFreqHz = top.freqHz;
				if (!shouldGlide)
				{
					v.baseFreqHz = top.freqHz;
					v.currentLog2Freq = v.targetLog2Freq;
				}
				if (m_voiceMode == WaveForgeVoiceMode::Mono)
				{
					v.ampEnv.trigger();
					v.modEnv.trigger();
					v.env3.trigger();
				}
			}
			else if (v.ampEnv.stage != EnvStage::Release)
			{
				v.ampEnv.release();
				v.modEnv.release();
				v.env3.release();
			}
			return;
		}

		for (auto& v : m_voices)
		{
			if (v.active && v.tag == tag && v.ampEnv.stage != EnvStage::Release)
			{
				v.ampEnv.release();
				v.modEnv.release();
				v.env3.release();
			}
		}
	}

	void setVoiceFrequency(uint32_t tag, float freqHz) noexcept LMMS_NONBLOCKING
	{
		if (freqHz <= 1.0f || !std::isfinite(freqHz)) { return; }
		const float clamped = std::clamp(freqHz, 12.0f, 18000.0f);
		for (int i = 0; i < m_heldCount; ++i)
		{
			if (m_heldStack[static_cast<size_t>(i)].tag == tag)
			{
				m_heldStack[static_cast<size_t>(i)].freqHz = clamped;
			}
		}
		for (auto& v : m_voices)
		{
			if (v.active && v.tag == tag)
			{
				v.targetFreqHz = clamped;
				v.targetLog2Freq = std::log2(clamped);
				if (m_glideMs <= 0.5f)
				{
					v.baseFreqHz = clamped;
					v.currentLog2Freq = v.targetLog2Freq;
				}
			}
		}
	}

	void allNotesOff() noexcept LMMS_NONBLOCKING
	{
		m_heldCount = 0;
		for (auto& v : m_voices)
		{
			if (v.active)
			{
				v.ampEnv.release();
				v.modEnv.release();
				v.env3.release();
			}
		}
	}

	void allSoundOff() noexcept LMMS_NONBLOCKING
	{
		m_heldCount = 0;
		for (auto& v : m_voices)
		{
			if (v.active)
			{
				v.fastKill = true;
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

		m_phaseRandA = std::clamp(std::isfinite(p.oscAPhaseRand) ? p.oscAPhaseRand : 0.85f, 0.0f, 1.0f);
		m_phaseRandB = std::clamp(std::isfinite(p.oscBPhaseRand) ? p.oscBPhaseRand : 0.85f, 0.0f, 1.0f);
		m_voiceMode = p.voiceMode;
		m_glideMs = std::clamp(std::isfinite(p.glideMs) ? p.glideMs : 0.0f, 0.0f, 1000.0f);
		m_glideAlways = p.glideAlways;

		for (int i = 0; i < frames; ++i)
		{
			outBuf[i] = SampleFrame{0.0f, 0.0f};
		}

		// Compute Wave Sequencer & LFO phase rates (tiny arithmetic)
		static constexpr double kRateStepsPerBeat[7] = {
			0.25, 0.5, 1.0, 2.0, 3.0, 4.0, 8.0
		};
		const int seqLen = std::clamp(p.wseqSteps, 2, kSeqMaxSteps);
		const int rateIdx = std::clamp(p.wseqRateIdx, 0, 6);
		const double seqIncPerSample = (safeBpm / 60.0) * kRateStepsPerBeat[rateIdx] / sr;

		static constexpr double kLfoSyncCyclesPerBeat[9] = {
			0.25, 0.5, 1.0, 1.5, 2.0, 3.0, 4.0, 6.0, 8.0
		};
		std::array<float, 2> lfoInc{};
		for (int l = 0; l < 2; ++l)
		{
			const auto& lp = p.lfo[static_cast<size_t>(l)];
			double hz = std::clamp(std::isfinite(lp.rateHz) ? static_cast<double>(lp.rateHz) : 2.0, 0.05, 30.0);
			if (lp.sync)
			{
				const int sIdx = std::clamp(lp.rateSyncIdx, 0, 8);
				hz = (safeBpm / 60.0) * kLfoSyncCyclesPerBeat[sIdx];
			}
			lfoInc[static_cast<size_t>(l)] = static_cast<float>(hz / sr);
		}
		const float minLfoInc = static_cast<float>(0.02 / sr);
		const float maxLfoInc = static_cast<float>(80.0 / sr);

		// Count active voices BEFORE computing unison tables / envelope coeffs / pow/exp!
		int activeCount = 0;
		for (const auto& v : m_voices)
		{
			if (v.active) { ++activeCount; }
		}
		m_activeVoices.store(activeCount, std::memory_order_relaxed);

		const float baseMx = std::clamp(std::isfinite(p.morphX) ? p.morphX : 0.5f, 0.0f, 1.0f);
		const float baseMy = std::clamp(std::isfinite(p.morphY) ? p.morphY : 0.5f, 0.0f, 1.0f);
		const MorphOffsets baseMorph = evalMorphOffsets(baseMx, baseMy, p.morphMode);
		const float targetPitchBend = std::clamp(std::isfinite(p.pitchBendSemis) ? p.pitchBendSemis : 0.0f, -48.0f, 48.0f);
		const float targetBaseCutHz = std::clamp(std::isfinite(p.filterCutoffHz) ? p.filterCutoffHz : 6500.0f, 20.0f, 20000.0f);
		const float targetBaseCutLog = std::log2(targetBaseCutHz);
		const float targetBaseRes = std::clamp(std::isfinite(p.filterRes) ? p.filterRes : 0.2f, 0.0f, 0.97f);
		const float targetMasterLin = std::pow(10.0f, std::clamp(p.masterGainDb, -24.0f, 12.0f) / 20.0f) * 0.42f;
		const float targetModWheel = std::clamp(std::isfinite(p.modWheel) ? p.modWheel : 0.0f, 0.0f, 1.0f);
		const float targetAftertouch = std::clamp(std::isfinite(p.aftertouch) ? p.aftertouch : 0.0f, 0.0f, 1.0f);
		std::array<float, kMacroCount> targetMacros{};
		for (int k = 0; k < kMacroCount; ++k)
		{
			targetMacros[static_cast<size_t>(k)] = std::clamp(
				std::isfinite(p.macros[static_cast<size_t>(k)]) ? p.macros[static_cast<size_t>(k)] : 0.0f,
				0.0f, 1.0f);
		}
		const float peakDecay = std::exp(-static_cast<float>(frames) / (0.12f * srF));

		// Fast zero-CPU idle path: advance free-running LFOs & Wave Sequencer and snap smoothers
		if (activeCount == 0)
		{
			m_smoothMacros = targetMacros;
			m_smoothPitchBend = targetPitchBend;
			m_smoothModWheel = targetModWheel;
			m_smoothAftertouch = targetAftertouch;
			m_smoothMasterLin = targetMasterLin;
			m_smoothCutLog = targetBaseCutLog;
			m_smoothRes = targetBaseRes;
			m_smoothInit = true;
			m_lastFilterMode = p.filterMode;

			for (int l = 0; l < 2; ++l)
			{
				const float fp = m_freeLfoPhase[static_cast<size_t>(l)] + lfoInc[static_cast<size_t>(l)] * static_cast<float>(frames);
				m_freeLfoPhase[static_cast<size_t>(l)] = fp - std::floor(fp);
			}
			if (p.wseqEnabled)
			{
				m_seqPhase = std::fmod(m_seqPhase + seqIncPerSample * static_cast<double>(frames), static_cast<double>(seqLen));
				m_activeSeqStep.store(static_cast<int>(m_seqPhase) % seqLen, std::memory_order_relaxed);
				const float phaseNorm = std::clamp(
					static_cast<float>(m_seqPhase / static_cast<double>(seqLen)), 0.0f, 1.0f);
				m_activeSeqPhaseNorm.store(phaseNorm, std::memory_order_relaxed);
				if (p.wseqCurveMode && p.wseqCurve)
				{
					m_seqCurveSmooth = p.wseqCurve->evaluate(phaseNorm);
					m_seqCurveSmoothInit = true;
				}
			}
			m_livePosA.store(std::clamp(p.oscAPos + baseMorph.posAOff, 0.0f, 1.0f), std::memory_order_relaxed);
			m_livePosB.store(std::clamp(p.oscBPos + baseMorph.posBOff, 0.0f, 1.0f), std::memory_order_relaxed);
			for (int g = 0; g < kVisGrains; ++g)
			{
				m_visGrainEnvA[static_cast<size_t>(g)].store(0.0f, std::memory_order_relaxed);
				m_visGrainEnvB[static_cast<size_t>(g)].store(0.0f, std::memory_order_relaxed);
			}
			m_visSamplerPosA.store(-1.0f, std::memory_order_relaxed);
			m_visSamplerPosB.store(-1.0f, std::memory_order_relaxed);
			const float previewPeak = renderPreviewSlice(outBuf, frames, sr, p, targetMasterLin);
			const float decayed = std::max(previewPeak, m_outputPeak.load(std::memory_order_relaxed) * peakDecay);
			m_outputPeak.store(decayed < 1e-5f ? 0.0f : decayed, std::memory_order_relaxed);
			return;
		}

		if (!m_smoothInit)
		{
			m_smoothMacros = targetMacros;
			m_smoothPitchBend = targetPitchBend;
			m_smoothModWheel = targetModWheel;
			m_smoothAftertouch = targetAftertouch;
			m_smoothMasterLin = targetMasterLin;
			m_smoothCutLog = targetBaseCutLog;
			m_smoothRes = targetBaseRes;
			m_smoothInit = true;
		}

		// Clear stale voice filter states cleanly when switching filter topology mid-note
		if (p.filterMode != m_lastFilterMode)
		{
			m_lastFilterMode = p.filterMode;
			for (auto& v : m_voices)
			{
				v.svfL1.reset();
				v.svfL2.reset();
				v.svfR1.reset();
				v.svfR2.reset();
				if (v.combDirty)
				{
					v.combL.fill(0.0f);
					v.combR.fill(0.0f);
					v.combWrite = 0;
					v.combLpL = 0.0f;
					v.combLpR = 0.0f;
					v.combDirty = false;
				}
			}
		}

		const float seqGlide = std::clamp(std::isfinite(p.wseqGlide) ? p.wseqGlide : 0.25f, 0.0f, 1.0f);
		const double invSeqLen = 1.0 / static_cast<double>(seqLen);
		const float seqCurveSmoothCoeff = (seqGlide > 0.005f)
			? (1.0f - std::exp(-1.0f / std::max(1.0f, (seqGlide * seqGlide * 0.055f) * srF)))
			: 1.0f;

		// Pack active Mod Matrix slots so unused slots have zero per-sample overhead
		ModSlot activeMods[kModMatrixSlots]{};
		int activeModCount = 0;
		bool hasMorphMod = false;
		bool hasDetuneMod = false;
		bool hasLfoRateMod[2] = {false, false};
		for (int m = 0; m < kModMatrixSlots; ++m)
		{
			const auto& slot = p.modMatrix[static_cast<size_t>(m)];
			if (slot.source != WaveForgeModSource::None
				&& slot.dest != WaveForgeModDest::None
				&& std::isfinite(slot.amount)
				&& std::abs(slot.amount) > 0.001f)
			{
				activeMods[activeModCount] = ModSlot{slot.source, slot.dest, std::clamp(slot.amount, -1.0f, 1.0f)};
				if (slot.dest == WaveForgeModDest::MorphX || slot.dest == WaveForgeModDest::MorphY)
				{
					hasMorphMod = true;
				}
				if (slot.dest == WaveForgeModDest::UnisonDetune)
				{
					hasDetuneMod = true;
				}
				if (slot.dest == WaveForgeModDest::Lfo1Rate) { hasLfoRateMod[0] = true; }
				if (slot.dest == WaveForgeModDest::Lfo2Rate) { hasLfoRateMod[1] = true; }
				++activeModCount;
			}
		}

		// Precompute unison voice detune ratios, blend weights, and stereo pan weights
		const int uniA = std::clamp(p.oscAUnison, 1, kMaxUnison);
		const int uniB = std::clamp(p.oscBUnison, 1, kMaxUnison);
		std::array<float, kMaxUnison> detRatioA{};
		std::array<float, kMaxUnison> uniPanLA{};
		std::array<float, kMaxUnison> uniPanRA{};
		std::array<float, kMaxUnison> detRatioB{};
		std::array<float, kMaxUnison> uniPanLB{};
		std::array<float, kMaxUnison> uniPanRB{};
		buildUnisonTable(uniA, p.oscADetune, p.oscASpread, p.oscABlend, detRatioA, uniPanLA, uniPanRA);
		buildUnisonTable(uniB, p.oscBDetune, p.oscBSpread, p.oscBBlend, detRatioB, uniPanLB, uniPanRB);

		const float smpPitchA = (p.oscAEngine != WaveForgeOscEngine::Wavetable && std::isfinite(p.oscASamplePitch))
			? std::clamp(p.oscASamplePitch, -24.0f, 24.0f) : 0.0f;
		const float smpPitchB = (p.oscBEngine != WaveForgeOscEngine::Wavetable && std::isfinite(p.oscBSamplePitch))
			? std::clamp(p.oscBSamplePitch, -24.0f, 24.0f) : 0.0f;
		const float octSemiA = static_cast<float>(std::clamp(p.oscAOctave, -2, 2) * 12 + std::clamp(p.oscASemi, -12, 12)) + smpPitchA;
		const float octSemiB = static_cast<float>(std::clamp(p.oscBOctave, -2, 2) * 12 + std::clamp(p.oscBSemi, -12, 12)) + smpPitchB;
		const float basePitchMulA = std::exp2(octSemiA / 12.0f);
		const float basePitchMulB = std::exp2(octSemiB / 12.0f);
		const float subMul = (p.subOctave <= -2) ? 0.25f : 0.5f;

		const float ctrlSmooth = 1.0f - std::exp(-1.0f / std::max(1.0f, 0.006f * srF));
		const float fastKillStep = 1.0f / std::max(1.0f, 0.0025f * srF);
		const float combDampAlpha = 1.0f - std::exp(-2.0f * std::numbers::pi_v<float> * 9000.0f / srF);
		const float coloredNoiseAlpha = 1.0f - std::exp(-2.0f * std::numbers::pi_v<float> * 2000.0f / srF);
		const float glideSec = m_glideMs * 0.001f;
		const float glideCoeff = (glideSec > 0.0005f)
			? (1.0f - std::exp(-1.0f / std::max(1.0f, (glideSec * 0.22f) * srF)))
			: 1.0f;

		const float baseDriveDb = std::clamp(std::isfinite(p.filterDriveDb) ? p.filterDriveDb : 0.0f, 0.0f, 18.0f);
		const float baseDriveLin = std::pow(10.0f, baseDriveDb / 20.0f);
		const float baseDriveInvNorm = (p.filterDriveMode == WaveForgeDriveMode::Tube)
			? (1.0f / std::pow(baseDriveLin, 0.48f))
			: (1.0f / std::sqrt(baseDriveLin));

		// Precompute per-sample envelope increments & rational curve tension parameters (zero pow per sample!)
		const EnvCoeffs ampC = makeEnvCoeffs(p.ampAttackSec, p.ampDecaySec, p.ampSustain, p.ampReleaseSec, p.ampCurve, srF);
		const EnvCoeffs modC = makeEnvCoeffs(p.modAttackSec, p.modDecaySec, p.modSustain, p.modReleaseSec, p.modCurve, srF);
		const EnvCoeffs env3C = makeEnvCoeffs(p.env3AttackSec, p.env3DecaySec, p.env3Sustain, p.env3ReleaseSec, p.env3Curve, srF);

		const WaveForgeTransientSample* transSrc = (p.transientSample && p.transientSample->length > 0)
			? p.transientSample
			: &m_defaultTransient;
		const double transStep = (transSrc->sampleRate > 1000.0) ? (transSrc->sampleRate / sr) : 1.0;

		float blockPeak = 0.0f;
		float lastLivePosA = p.oscAPos;
		float lastLivePosB = p.oscBPos;
		int lastStep = 0;
		float lastPhaseNorm = 0.0f;

		for (int i = 0; i < frames; ++i)
		{
			// Smooth Macro knobs, Pitch Bend, MIDI CC1/AT, Master Gain & Filter Cutoff/Res (zero zipper noise)
			for (int k = 0; k < kMacroCount; ++k)
			{
				m_smoothMacros[static_cast<size_t>(k)] +=
					(targetMacros[static_cast<size_t>(k)] - m_smoothMacros[static_cast<size_t>(k)]) * ctrlSmooth;
			}
			m_smoothPitchBend += (targetPitchBend - m_smoothPitchBend) * ctrlSmooth;
			m_smoothModWheel += (targetModWheel - m_smoothModWheel) * ctrlSmooth;
			m_smoothAftertouch += (targetAftertouch - m_smoothAftertouch) * ctrlSmooth;
			m_smoothMasterLin += (targetMasterLin - m_smoothMasterLin) * ctrlSmooth;
			m_smoothCutLog += (targetBaseCutLog - m_smoothCutLog) * ctrlSmooth;
			m_smoothRes += (targetBaseRes - m_smoothRes) * ctrlSmooth;

			const float bendMul = (std::abs(m_smoothPitchBend) > 1e-4f)
				? std::exp2(m_smoothPitchBend / 12.0f)
				: 1.0f;
			const float pitchMulA = basePitchMulA * bendMul;
			const float pitchMulB = basePitchMulB * bendMul;

			// Advance global free-running LFO phases
			for (int l = 0; l < 2; ++l)
			{
				float fp = m_freeLfoPhase[static_cast<size_t>(l)] + lfoInc[static_cast<size_t>(l)];
				if (fp >= 1.0f) { fp -= std::floor(fp); }
				m_freeLfoPhase[static_cast<size_t>(l)] = fp;
			}

			// Evaluate Wave Sequencer at sample i (Bars mode or Breakpoint Curve MSEG mode)
			float seqWaveVal = 0.0f;
			float seqPitchMul = 1.0f;
			if (p.wseqEnabled)
			{
				const int s0 = static_cast<int>(m_seqPhase) % seqLen;
				lastStep = s0;
				const float phaseNorm = std::clamp(static_cast<float>(m_seqPhase * invSeqLen), 0.0f, 1.0f);
				lastPhaseNorm = phaseNorm;

				if (p.wseqCurveMode && p.wseqCurve)
				{
					const float rawVal = p.wseqCurve->evaluate(phaseNorm);
					if (!m_seqCurveSmoothInit || seqCurveSmoothCoeff >= 0.9999f)
					{
						m_seqCurveSmooth = rawVal;
						m_seqCurveSmoothInit = true;
					}
					else
					{
						m_seqCurveSmooth += (rawVal - m_seqCurveSmooth) * seqCurveSmoothCoeff;
					}
					seqWaveVal = m_seqCurveSmooth;
					seqPitchMul = 1.0f;
				}
				else
				{
					const int s1 = (s0 + 1) % seqLen;
					const float frac = static_cast<float>(m_seqPhase - std::floor(m_seqPhase));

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
						seqPitchMul = std::exp2(semi / 12.0f);
					}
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

				// Smooth exponential (log2) portamento pitch glide
				if (std::abs(v.currentLog2Freq - v.targetLog2Freq) > 1e-5f)
				{
					if (glideCoeff >= 0.9999f)
					{
						v.currentLog2Freq = v.targetLog2Freq;
						v.baseFreqHz = v.targetFreqHz;
					}
					else
					{
						v.currentLog2Freq += (v.targetLog2Freq - v.currentLog2Freq) * glideCoeff;
						v.baseFreqHz = std::exp2(v.currentLog2Freq);
					}
				}

				// Fast de-click fadeout for CC120 All Sound Off / Poly->Mono handoff
				if (v.fastKill)
				{
					v.ampEnv.level -= fastKillStep;
					if (v.ampEnv.level <= 0.0f)
					{
						v.ampEnv.level = 0.0f;
						v.active = false;
						v.fastKill = false;
						continue;
					}
				}
				else
				{
					// Step 3 per-voice curved ADSR envelopes
					stepEnv(v.ampEnv, ampC);
					if (v.ampEnv.stage == EnvStage::Release && v.ampEnv.level < 1e-4f)
					{
						v.ampEnv.level = 0.0f;
						v.active = false;
						continue;
					}
					stepEnv(v.modEnv, modC);
					stepEnv(v.env3, env3C);
				}

				// Step 2 per-voice LFOs (retrig or free-running; rate-modulated LFOs step per-voice)
				float lfoVal[2] = {0.0f, 0.0f};
				for (int l = 0; l < 2; ++l)
				{
					const auto& lp = p.lfo[static_cast<size_t>(l)];
					auto& ls = v.lfo[static_cast<size_t>(l)];
					float ph = 0.0f;
					bool wrapped = false;
					if (lp.retrigger || hasLfoRateMod[l])
					{
						float effInc = lfoInc[static_cast<size_t>(l)];
						if (hasLfoRateMod[l])
						{
							effInc = std::clamp(
								effInc * std::exp2(std::clamp(ls.rateModOct, -4.0f, 4.0f)),
								minLfoInc, maxLfoInc);
						}
						ls.phase += effInc;
						if (ls.phase >= 1.0f)
						{
							ls.phase -= std::floor(ls.phase);
							wrapped = true;
						}
						ph = ls.phase;
					}
					else
					{
						ph = m_freeLfoPhase[static_cast<size_t>(l)] + ls.freeOffset;
						if (ph >= 1.0f) { ph -= 1.0f; }
						if (ph < ls.lastFreeWrap) { wrapped = true; }
						ls.lastFreeWrap = ph;
					}
					if (wrapped && lp.shape == WaveForgeLfoShape::SampleHold)
					{
						ls.shVal = nextRand01() * 2.0f - 1.0f;
					}
					lfoVal[l] = evalLfoWave(ph, lp.shape, ls.shVal);
				}

				// Evaluate Per-Voice Mod Matrix (active slots only)
				float mOscAPos = 0.0f, mOscBPos = 0.0f;
				float mOscAWarp = 0.0f, mOscBWarp = 0.0f;
				float mPitchSemi = 0.0f, mPitchASemi = 0.0f, mPitchBSemi = 0.0f;
				float mCutOct = 0.0f, mRes = 0.0f, mDriveDb = 0.0f;
				float mDetune = 0.0f, mMorphX = 0.0f, mMorphY = 0.0f;
				float mPan = 0.0f, mLevel = 0.0f, mNoise = 0.0f, mSub = 0.0f;
				float mLfo1RateOct = 0.0f, mLfo2RateOct = 0.0f;

				// Fast keytrack octave offset from C4 (log2(261.6256) = 8.031384f; zero std::log2 per sample!)
				const float voiceKeyOct = v.currentLog2Freq - 8.031384f;

				if (activeModCount > 0)
				{
					const float keyNorm = std::clamp(voiceKeyOct * 0.25f, -1.0f, 1.0f);
					for (int m = 0; m < activeModCount; ++m)
					{
						float srcVal = 0.0f;
						switch (activeMods[m].source)
						{
							case WaveForgeModSource::None:       srcVal = 0.0f; break;
							case WaveForgeModSource::Env1:       srcVal = v.ampEnv.level; break;
							case WaveForgeModSource::Env2:       srcVal = v.modEnv.level; break;
							case WaveForgeModSource::Env3:       srcVal = v.env3.level; break;
							case WaveForgeModSource::Lfo1:       srcVal = lfoVal[0]; break;
							case WaveForgeModSource::Lfo2:       srcVal = lfoVal[1]; break;
							case WaveForgeModSource::Velocity:   srcVal = v.velocity; break;
							case WaveForgeModSource::Keytrack:   srcVal = keyNorm; break;
							case WaveForgeModSource::ModWheel:   srcVal = m_smoothModWheel; break;
							case WaveForgeModSource::Aftertouch: srcVal = m_smoothAftertouch; break;
							case WaveForgeModSource::Macro1:     srcVal = m_smoothMacros[0]; break;
							case WaveForgeModSource::Macro2:     srcVal = m_smoothMacros[1]; break;
							case WaveForgeModSource::Macro3:     srcVal = m_smoothMacros[2]; break;
							case WaveForgeModSource::Macro4:         srcVal = m_smoothMacros[3]; break;
							case WaveForgeModSource::ModWheelLfo1:   srcVal = m_smoothModWheel * lfoVal[0]; break;
							case WaveForgeModSource::AftertouchLfo1: srcVal = m_smoothAftertouch * lfoVal[0]; break;
						}
						const float delta = srcVal * activeMods[m].amount;
						switch (activeMods[m].dest)
						{
							case WaveForgeModDest::None:         break;
							case WaveForgeModDest::OscAPos:      mOscAPos += delta; break;
							case WaveForgeModDest::OscBPos:      mOscBPos += delta; break;
							case WaveForgeModDest::OscAWarp:     mOscAWarp += delta; break;
							case WaveForgeModDest::OscBWarp:     mOscBWarp += delta; break;
							case WaveForgeModDest::PitchAll:     mPitchSemi += delta * 24.0f; break;
							case WaveForgeModDest::OscAPitch:    mPitchASemi += delta * 24.0f; break;
							case WaveForgeModDest::OscBPitch:    mPitchBSemi += delta * 24.0f; break;
							case WaveForgeModDest::FilterCutoff: mCutOct += delta * 5.0f; break;
							case WaveForgeModDest::FilterRes:    mRes += delta * 0.65f; break;
							case WaveForgeModDest::FilterDrive:  mDriveDb += delta * 14.0f; break;
							case WaveForgeModDest::UnisonDetune: mDetune += delta; break;
							case WaveForgeModDest::MorphX:       mMorphX += delta * 0.5f; break;
							case WaveForgeModDest::MorphY:       mMorphY += delta * 0.5f; break;
							case WaveForgeModDest::VoicePan:     mPan += delta; break;
							case WaveForgeModDest::VoiceLevel:   mLevel += delta; break;
							case WaveForgeModDest::NoiseLevel:   mNoise += delta; break;
							case WaveForgeModDest::SubLevel:     mSub += delta; break;
							case WaveForgeModDest::Lfo1Rate:     mLfo1RateOct += delta * 4.0f; break;
							case WaveForgeModDest::Lfo2Rate:     mLfo2RateOct += delta * 4.0f; break;
						}
					}
				}
				v.lfo[0].rateModOct = mLfo1RateOct;
				v.lfo[1].rateModOct = mLfo2RateOct;

				const MorphOffsets morph = hasMorphMod
					? evalMorphOffsets(std::clamp(baseMx + mMorphX, 0.0f, 1.0f),
						std::clamp(baseMy + mMorphY, 0.0f, 1.0f), p.morphMode)
					: baseMorph;

				// Resolve effective wavetable positions + warp + filter offset
				float posA = p.oscAPos + morph.posAOff + v.modEnv.level * p.modToPosA * 0.7f + mOscAPos;
				float posB = p.oscBPos + morph.posBOff + mOscBPos;
				float seqCutOct = 0.0f;
				if (p.wseqEnabled)
				{
					switch (p.wseqTarget)
					{
						case WaveForgeSeqTarget::OscABPos:
							posA = seqWaveVal + mOscAPos;
							posB = seqWaveVal + mOscBPos;
							break;
						case WaveForgeSeqTarget::OscAPos:
							posA = seqWaveVal + mOscAPos;
							break;
						case WaveForgeSeqTarget::MorphX:
							posA = p.oscAPos + (seqWaveVal - 0.5f) * 0.8f + mOscAPos;
							posB = p.oscBPos - (seqWaveVal - 0.5f) * 0.5f + mOscBPos;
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

				const float warpA = std::clamp(p.oscAWarpAmt + morph.warpOff + mOscAWarp, 0.0f, 1.0f);
				const float warpB = std::clamp(p.oscBWarpAmt + morph.warpOff * 0.6f + mOscBWarp, 0.0f, 1.0f);

				const float voicePitchMul = (std::abs(mPitchSemi) > 1e-4f)
					? std::exp2(std::clamp(mPitchSemi, -48.0f, 48.0f) / 12.0f)
					: 1.0f;
				const float modPitchAMul = (std::abs(mPitchASemi) > 1e-4f)
					? std::exp2(std::clamp(mPitchASemi, -48.0f, 48.0f) / 12.0f)
					: 1.0f;
				const float modPitchBMul = (std::abs(mPitchBSemi) > 1e-4f)
					? std::exp2(std::clamp(mPitchBSemi, -48.0f, 48.0f) / 12.0f)
					: 1.0f;
				const float detScale = hasDetuneMod ? std::clamp(1.0f + mDetune * 1.5f, 0.0f, 3.0f) : 1.0f;

				// Render OSC B first (needed if OSC A uses FM B->A or RM B->A)
				float bL = 0.0f;
				float bR = 0.0f;
				float bMono = 0.0f;
				const bool bIsGran = (p.oscBEngine == WaveForgeOscEngine::Granular);
				const bool bIsSmp = (p.oscBEngine == WaveForgeOscEngine::Sampler);
				const bool bHasSrc = (bIsGran || bIsSmp) ? true : (p.bankB != nullptr);
				const bool needB = bHasSrc && (p.oscBLevel > 0.001f
					|| p.oscAWarpMode == WaveForgeWarpMode::FmBtoA
					|| p.oscAWarpMode == WaveForgeWarpMode::RmBtoA);
				if (needB)
				{
					const float freqB = v.baseFreqHz * pitchMulB * seqPitchMul * voicePitchMul * modPitchBMul;
					if (bIsGran)
					{
						const WaveForgeGranularSample& gSrcB = (p.granularB && !p.granularB->frames.empty())
							? *p.granularB : m_defaultGranular;
						const float sprayB = std::clamp(p.oscBDetune * detScale, 0.0f, 1.0f);
						if (isSpectralGranularMode(p.oscBGranMode))
						{
							renderSpectralGranularOsc(
								v.specB, gSrcB, freqB, posB, warpB,
								uniB, sprayB, p.oscBSpread, p.oscBPhaseRand,
								p.oscBSampleStart, p.oscBSampleEnd, p.oscBSampleGainDb, p.oscBGrainEdge,
								p.oscBGranMode, p.oscBSpec, sr, bL, bR);
						}
						else
						{
							renderGranularOsc(
								v.grainsB, v.grainSpawnTimerB, gSrcB, freqB, posB, warpB,
								uniB, sprayB, p.oscBSpread, p.oscBPhaseRand,
								p.oscBSampleStart, p.oscBSampleEnd, p.oscBSampleGainDb, p.oscBGrainEdge,
								p.oscBGranMode, sr, bL, bR);
						}
						bMono = 0.5f * (bL + bR);
					}
					else if (bIsSmp)
					{
						const WaveForgeGranularSample& sSrcB = (p.granularB && !p.granularB->frames.empty())
							? *p.granularB : m_defaultGranular;
						renderSamplerOsc(
							v.samplerB, sSrcB, freqB, posB, warpB, uniB,
							detRatioB, uniPanLB, uniPanRB, detScale, hasDetuneMod,
							p.oscBDetune, p.oscBPhaseRand,
							p.oscBSampleStart, p.oscBSampleEnd, p.oscBSampleGainDb,
							p.oscBSamplerMode, sr, bL, bR);
						bMono = 0.5f * (bL + bR);
					}
					else
					{
						for (int u = 0; u < uniB; ++u)
						{
							const float dr = hasDetuneMod
								? (1.0f + (detRatioB[static_cast<size_t>(u)] - 1.0f) * detScale)
								: detRatioB[static_cast<size_t>(u)];
							const float uf = freqB * dr;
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
						bMono /= static_cast<float>(uniB);
					}
				}

				// Render OSC A
				float aL = 0.0f;
				float aR = 0.0f;
				const bool aIsGran = (p.oscAEngine == WaveForgeOscEngine::Granular);
				const bool aIsSmp = (p.oscAEngine == WaveForgeOscEngine::Sampler);
				const bool aHasSrc = (aIsGran || aIsSmp) ? true : (p.bankA != nullptr);
				if (aHasSrc && p.oscALevel > 0.001f)
				{
					const float freqA = v.baseFreqHz * pitchMulA * seqPitchMul * voicePitchMul * modPitchAMul;
					if (aIsGran)
					{
						const WaveForgeGranularSample& gSrcA = (p.granularA && !p.granularA->frames.empty())
							? *p.granularA : m_defaultGranular;
						const float sprayA = std::clamp(p.oscADetune * detScale, 0.0f, 1.0f);
						if (isSpectralGranularMode(p.oscAGranMode))
						{
							renderSpectralGranularOsc(
								v.specA, gSrcA, freqA, posA, warpA,
								uniA, sprayA, p.oscASpread, p.oscAPhaseRand,
								p.oscASampleStart, p.oscASampleEnd, p.oscASampleGainDb, p.oscAGrainEdge,
								p.oscAGranMode, p.oscASpec, sr, aL, aR);
						}
						else
						{
							renderGranularOsc(
								v.grainsA, v.grainSpawnTimerA, gSrcA, freqA, posA, warpA,
								uniA, sprayA, p.oscASpread, p.oscAPhaseRand,
								p.oscASampleStart, p.oscASampleEnd, p.oscASampleGainDb, p.oscAGrainEdge,
								p.oscAGranMode, sr, aL, aR);
						}
					}
					else if (aIsSmp)
					{
						const WaveForgeGranularSample& sSrcA = (p.granularA && !p.granularA->frames.empty())
							? *p.granularA : m_defaultGranular;
						renderSamplerOsc(
							v.samplerA, sSrcA, freqA, posA, warpA, uniA,
							detRatioA, uniPanLA, uniPanRA, detScale, hasDetuneMod,
							p.oscADetune, p.oscAPhaseRand,
							p.oscASampleStart, p.oscASampleEnd, p.oscASampleGainDb,
							p.oscASamplerMode, sr, aL, aR);
					}
					else
					{
						for (int u = 0; u < uniA; ++u)
						{
							const float dr = hasDetuneMod
								? (1.0f + (detRatioA[static_cast<size_t>(u)] - 1.0f) * detScale)
								: detRatioA[static_cast<size_t>(u)];
							const float uf = freqA * dr;
							const float inc = uf * invSr;
							float ph = v.phaseA[static_cast<size_t>(u)];
							const float s = evalOscSample(*p.bankA, ph, inc, posA, p.oscAWarpMode, warpA, bMono);
							ph += inc;
							if (ph >= 1.0f) { ph -= std::floor(ph); }
							v.phaseA[static_cast<size_t>(u)] = ph;

							aL += s * uniPanLA[static_cast<size_t>(u)];
							aR += s * uniPanRA[static_cast<size_t>(u)];
						}
					}
				}

				// Sub Oscillator (clean phase-locked sine, tracks pitch bend too)
				float subSample = 0.0f;
				const float effSubLvl = std::clamp(p.subLevel + mSub, 0.0f, 1.5f);
				if (effSubLvl > 0.001f)
				{
					const float subInc = v.baseFreqHz * subMul * bendMul * seqPitchMul * voicePitchMul * invSr;
					subSample = std::sin(v.subPhase * 2.0f * std::numbers::pi_v<float>) * effSubLvl * morph.subScale;
					v.subPhase += subInc;
					if (v.subPhase >= 1.0f) { v.subPhase -= std::floor(v.subPhase); }
				}

				// Noise / Attack Transient Layer (Colored / White / Pink / One-Shot Transient)
				float noiseSample = 0.0f;
				const float effNoiseLvl = std::clamp(p.noiseLevel + mNoise, 0.0f, 1.5f);
				if (effNoiseLvl > 0.001f)
				{
					switch (p.noiseMode)
					{
						case WaveForgeNoiseMode::Colored:
						{
							const float white = nextRand01() * 2.0f - 1.0f;
							v.noiseLp += coloredNoiseAlpha * (white - v.noiseLp);
							if (std::abs(v.noiseLp) < 1e-20f) { v.noiseLp = 0.0f; }
							noiseSample = v.noiseLp * effNoiseLvl * 0.45f;
							break;
						}
						case WaveForgeNoiseMode::White:
						{
							const float white = nextRand01() * 2.0f - 1.0f;
							noiseSample = white * effNoiseLvl * 0.35f;
							break;
						}
						case WaveForgeNoiseMode::Pink:
						{
							// Lightweight Paul Kellet 3-stage pinking filter
							const float white = nextRand01() * 2.0f - 1.0f;
							v.pink0 = 0.99765f * v.pink0 + white * 0.0990460f;
							v.pink1 = 0.96300f * v.pink1 + white * 0.2965164f;
							v.pink2 = 0.57000f * v.pink2 + white * 1.0526913f;
							const float pink = (v.pink0 + v.pink1 + v.pink2 + white * 0.1848f) * 0.16f;
							noiseSample = pink * effNoiseLvl * 0.48f;
							break;
						}
						case WaveForgeNoiseMode::Transient:
						{
							const int tIdx = static_cast<int>(v.transientPos);
							if (tIdx >= 0 && tIdx < transSrc->length)
							{
								const int tNext = std::min(tIdx + 1, transSrc->length - 1);
								const float frac = static_cast<float>(v.transientPos - static_cast<double>(tIdx));
								const float ts = transSrc->data[static_cast<size_t>(tIdx)]
									+ (transSrc->data[static_cast<size_t>(tNext)] - transSrc->data[static_cast<size_t>(tIdx)]) * frac;
								noiseSample = ts * effNoiseLvl * 0.85f;
								v.transientPos += transStep;
							}
							break;
						}
					}
				}

				// Route each source to Filter Bus vs Direct (Filter Bypass) Bus
				float filtL = 0.0f, filtR = 0.0f;
				float dirL = 0.0f, dirR = 0.0f;

				const float scaledAL = aL * p.oscALevel * morph.gainA;
				const float scaledAR = aR * p.oscALevel * morph.gainA;
				if (p.oscABypassFilter) { dirL += scaledAL; dirR += scaledAR; }
				else { filtL += scaledAL; filtR += scaledAR; }

				const float scaledBL = bL * p.oscBLevel * morph.gainB;
				const float scaledBR = bR * p.oscBLevel * morph.gainB;
				if (p.oscBBypassFilter) { dirL += scaledBL; dirR += scaledBR; }
				else { filtL += scaledBL; filtR += scaledBR; }

				if (p.subBypassFilter) { dirL += subSample; dirR += subSample; }
				else { filtL += subSample; filtR += subSample; }

				if (p.noiseBypassFilter) { dirL += noiseSample; dirR += noiseSample; }
				else { filtL += noiseSample; filtR += noiseSample; }

				// ZDF / Formant / Comb Filter + Pre/Post Soft/Tube/Fold Drive
				const float keyOct = voiceKeyOct * p.filterKeytrack;
				const float envOct = v.modEnv.level * p.filterEnvAmt * 5.5f;
				const float effCutHz = std::clamp(
					std::exp2(m_smoothCutLog + keyOct + envOct + morph.cutOct + seqCutOct + mCutOct),
					24.0f,
					srF * 0.44f);
				const float effRes = std::clamp(m_smoothRes + mRes, 0.0f, 0.97f);

				const bool hasDriveMod = (std::abs(mDriveDb) > 0.05f);
				const float effDriveLin = hasDriveMod
					? std::pow(10.0f, std::clamp(baseDriveDb + mDriveDb, 0.0f, 24.0f) / 20.0f)
					: baseDriveLin;
				const float effDriveInvNorm = hasDriveMod
					? ((p.filterDriveMode == WaveForgeDriveMode::Tube)
						? (1.0f / std::pow(effDriveLin, 0.48f))
						: (1.0f / std::sqrt(effDriveLin)))
					: baseDriveInvNorm;

				if (!p.filterDrivePost && effDriveLin > 1.01f)
				{
					filtL = applyDrive(filtL, effDriveLin, effDriveInvNorm, p.filterDriveMode);
					filtR = applyDrive(filtR, effDriveLin, effDriveInvNorm, p.filterDriveMode);
				}

				processVoiceFilter(v, filtL, filtR, effCutHz, effRes, srF, combDampAlpha, p.filterMode);

				if (p.filterDrivePost && effDriveLin > 1.01f)
				{
					filtL = applyDrive(filtL, effDriveLin, effDriveInvNorm, p.filterDriveMode);
					filtR = applyDrive(filtR, effDriveLin, effDriveInvNorm, p.filterDriveMode);
				}

				const float sigL = filtL + dirL;
				const float sigR = filtR + dirR;

				const float gain = v.ampEnv.level * v.velocity * std::clamp(1.0f + mLevel, 0.0f, 2.0f);
				const float effPan = std::clamp(v.pan + mPan, -1.0f, 1.0f);
				const float pL = (effPan > 0.0f) ? (1.0f - effPan * 0.5f) : 1.0f;
				const float pR = (effPan < 0.0f) ? (1.0f + effPan * 0.5f) : 1.0f;
				mixL += sigL * gain * pL;
				mixR += sigR * gain * pR;
			}

			// Master gain & gentle safety saturation
			float outL = mixL * m_smoothMasterLin;
			float outR = mixR * m_smoothMasterLin;
			if (std::abs(outL) > 0.92f) { outL = 0.92f * fastTanh(outL * (1.0f / 0.92f)); }
			if (std::abs(outR) > 0.92f) { outR = 0.92f * fastTanh(outR * (1.0f / 0.92f)); }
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

		// Mix lock-free sample slice preview on top of active voices if auditioning
		blockPeak = std::max(blockPeak, renderPreviewSlice(outBuf, frames, sr, p, m_smoothMasterLin));

		// Recount active voices after release tails finish & capture newest voice's grain cloud / sampler cursor for UI
		int remaining = 0;
		const Voice* newest = nullptr;
		for (const auto& v : m_voices)
		{
			if (v.active)
			{
				++remaining;
				if (!newest || v.age > newest->age) { newest = &v; }
			}
		}
		m_activeVoices.store(remaining, std::memory_order_relaxed);
		if (p.wseqEnabled)
		{
			m_activeSeqStep.store(lastStep, std::memory_order_relaxed);
			m_activeSeqPhaseNorm.store(lastPhaseNorm, std::memory_order_relaxed);
		}
		m_livePosA.store(lastLivePosA, std::memory_order_relaxed);
		m_livePosB.store(lastLivePosB, std::memory_order_relaxed);

		auto publishGrains = [](const auto& pool, const WaveForgeGranularSample* src,
			std::array<std::atomic<float>, kVisGrains>& posOut,
			std::array<std::atomic<float>, kVisGrains>& envOut,
			bool enabled) noexcept LMMS_NONBLOCKING
		{
			if (!enabled || !src || src->frames.size() < 2)
			{
				for (int g = 0; g < kVisGrains; ++g)
				{
					envOut[static_cast<size_t>(g)].store(0.0f, std::memory_order_relaxed);
				}
				return;
			}
			const double invMax = 1.0 / static_cast<double>(src->frames.size() - 1);
			int outIdx = 0;
			for (int i = 0; i < kMaxGrainsPerOsc && outIdx < kVisGrains; ++i)
			{
				const auto& gr = pool[static_cast<size_t>(i)];
				if (!gr.active) { continue; }
				const float pn = std::clamp(static_cast<float>(gr.samplePos * invMax), 0.0f, 1.0f);
				const float ep = std::clamp(gr.envPhase, 0.0f, 1.0f);
				const float envVal = std::sin(ep * std::numbers::pi_v<float>);
				posOut[static_cast<size_t>(outIdx)].store(pn, std::memory_order_relaxed);
				envOut[static_cast<size_t>(outIdx)].store(envVal, std::memory_order_relaxed);
				++outIdx;
			}
			while (outIdx < kVisGrains)
			{
				envOut[static_cast<size_t>(outIdx++)].store(0.0f, std::memory_order_relaxed);
			}
		};
		auto publishSamplerPos = [](const SamplerState& st, const WaveForgeGranularSample* src,
			std::atomic<float>& outPos, bool enabled) noexcept LMMS_NONBLOCKING
		{
			if (!enabled || !src || src->frames.size() < 2 || !st.initialized || st.stopped)
			{
				outPos.store(-1.0f, std::memory_order_relaxed);
				return;
			}
			const double invMax = 1.0 / static_cast<double>(src->frames.size() - 1);
			outPos.store(std::clamp(static_cast<float>(st.pos[0] * invMax), 0.0f, 1.0f), std::memory_order_relaxed);
		};
		if (newest)
		{
			const WaveForgeGranularSample* gA = (p.granularA && !p.granularA->frames.empty()) ? p.granularA : &m_defaultGranular;
			const WaveForgeGranularSample* gB = (p.granularB && !p.granularB->frames.empty()) ? p.granularB : &m_defaultGranular;
			publishGrains(newest->grainsA, gA, m_visGrainPosA, m_visGrainEnvA, p.oscAEngine == WaveForgeOscEngine::Granular);
			publishGrains(newest->grainsB, gB, m_visGrainPosB, m_visGrainEnvB, p.oscBEngine == WaveForgeOscEngine::Granular);
			publishSamplerPos(newest->samplerA, gA, m_visSamplerPosA, p.oscAEngine == WaveForgeOscEngine::Sampler);
			publishSamplerPos(newest->samplerB, gB, m_visSamplerPosB, p.oscBEngine == WaveForgeOscEngine::Sampler);
		}
		else
		{
			for (int g = 0; g < kVisGrains; ++g)
			{
				m_visGrainEnvA[static_cast<size_t>(g)].store(0.0f, std::memory_order_relaxed);
				m_visGrainEnvB[static_cast<size_t>(g)].store(0.0f, std::memory_order_relaxed);
			}
			m_visSamplerPosA.store(-1.0f, std::memory_order_relaxed);
			m_visSamplerPosB.store(-1.0f, std::memory_order_relaxed);
		}

		const float prevPeak = m_outputPeak.load(std::memory_order_relaxed);
		m_outputPeak.store(std::max(blockPeak, prevPeak * peakDecay), std::memory_order_relaxed);
	}

	// Lock-free Sample Slice Audition / Preview controls (GUI thread -> RT thread)
	void startPreview(int oscSlot, bool loop) noexcept LMMS_NONBLOCKING
	{
		const int s = std::clamp(oscSlot, 0, 1);
		m_previewLoop.store(loop, std::memory_order_relaxed);
		m_previewReqSlot.store(s, std::memory_order_relaxed);
		m_previewPlayingSlot.store(s, std::memory_order_relaxed);
		m_previewPlaying.store(true, std::memory_order_relaxed);
		m_previewReqSeq.fetch_add(1u, std::memory_order_release);
	}
	void stopPreview() noexcept LMMS_NONBLOCKING
	{
		m_previewReqSlot.store(-1, std::memory_order_relaxed);
		m_previewPlaying.store(false, std::memory_order_relaxed);
		m_previewPlayingSlot.store(-1, std::memory_order_relaxed);
		m_visPreviewPos.store(-1.0f, std::memory_order_relaxed);
		m_previewReqSeq.fetch_add(1u, std::memory_order_release);
	}
	void setPreviewLoop(bool loop) noexcept LMMS_NONBLOCKING
	{
		m_previewLoop.store(loop, std::memory_order_relaxed);
	}
	bool isPreviewPlaying() const noexcept { return m_previewPlaying.load(std::memory_order_relaxed); }
	int previewOscSlot() const noexcept { return m_previewPlayingSlot.load(std::memory_order_relaxed); }
	float visPreviewPos() const noexcept { return m_visPreviewPos.load(std::memory_order_relaxed); }
	bool hasPendingOrActivePreview() const noexcept
	{
		return m_previewPlaying.load(std::memory_order_relaxed)
			|| (m_previewReqSeq.load(std::memory_order_acquire) != m_rtPreviewAckSeq.load(std::memory_order_relaxed));
	}

	// Lock-free UI telemetry accessors
	int activeVoices() const noexcept { return m_activeVoices.load(std::memory_order_relaxed); }
	int activeSeqStep() const noexcept { return m_activeSeqStep.load(std::memory_order_relaxed); }
	float activeSeqPhaseNorm() const noexcept { return m_activeSeqPhaseNorm.load(std::memory_order_relaxed); }
	float livePosA() const noexcept { return m_livePosA.load(std::memory_order_relaxed); }
	float livePosB() const noexcept { return m_livePosB.load(std::memory_order_relaxed); }
	float outputPeak() const noexcept { return m_outputPeak.load(std::memory_order_relaxed); }
	float visSamplerPos(int oscSlot) const noexcept
	{
		return (oscSlot == 0)
			? m_visSamplerPosA.load(std::memory_order_relaxed)
			: m_visSamplerPosB.load(std::memory_order_relaxed);
	}
	float visGrainPos(int oscSlot, int idx) const noexcept
	{
		if (idx < 0 || idx >= kVisGrains) { return 0.0f; }
		return (oscSlot == 0)
			? m_visGrainPosA[static_cast<size_t>(idx)].load(std::memory_order_relaxed)
			: m_visGrainPosB[static_cast<size_t>(idx)].load(std::memory_order_relaxed);
	}
	float visGrainEnv(int oscSlot, int idx) const noexcept
	{
		if (idx < 0 || idx >= kVisGrains) { return 0.0f; }
		return (oscSlot == 0)
			? m_visGrainEnvA[static_cast<size_t>(idx)].load(std::memory_order_relaxed)
			: m_visGrainEnvB[static_cast<size_t>(idx)].load(std::memory_order_relaxed);
	}
	float scopeSample(int idx) const noexcept
	{
		return m_scope[static_cast<size_t>(idx & (kScopeSize - 1))].load(std::memory_order_relaxed);
	}
	float voiceFrequency(int slot) const noexcept
	{
		if (slot < 0 || slot >= kMaxVoices) { return 0.0f; }
		return m_voices[static_cast<size_t>(slot)].active ? m_voices[static_cast<size_t>(slot)].baseFreqHz : 0.0f;
	}

private:
	enum class EnvStage : int { Attack = 0, Decay = 1, Release = 2 };

	struct EnvCoeffs
	{
		float atkInc = 0.01f;
		float decInc = 0.001f;
		float sustain = 0.7f;
		float relInc = 0.001f;
		float atkK = 0.3f;
		bool atkConvex = false;
		float decK = 3.0f;
	};

	struct EnvState
	{
		EnvStage stage = EnvStage::Release;
		float pos = 0.0f;
		float startVal = 0.0f;
		float level = 0.0f;

		void trigger() noexcept LMMS_NONBLOCKING
		{
			stage = EnvStage::Attack;
			pos = 0.0f;
			startVal = level;
		}
		void release() noexcept LMMS_NONBLOCKING
		{
			stage = EnvStage::Release;
			pos = 0.0f;
			startVal = level;
		}
	};

	struct LfoState
	{
		float phase = 0.0f;
		float freeOffset = 0.0f;
		float shVal = 0.0f;
		float lastFreeWrap = 0.0f;
		float rateModOct = 0.0f;
	};

	struct MorphOffsets
	{
		float posAOff = 0.0f;
		float posBOff = 0.0f;
		float gainA = 1.0f;
		float gainB = 1.0f;
		float subScale = 1.0f;
		float warpOff = 0.0f;
		float cutOct = 0.0f;
	};

	struct Svf2
	{
		float ic1 = 0.0f;
		float ic2 = 0.0f;

		void reset() noexcept LMMS_NONBLOCKING
		{
			ic1 = 0.0f;
			ic2 = 0.0f;
		}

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
			if (!std::isfinite(ic1) || std::abs(ic1) > 1e4f || std::abs(ic1) < 1e-20f) { ic1 = 0.0f; }
			if (!std::isfinite(ic2) || std::abs(ic2) > 1e4f || std::abs(ic2) < 1e-20f) { ic2 = 0.0f; }
			lp = v2;
			bp = v1;
			hp = x - k * v1 - v2;
		}
	};

	struct HeldNote
	{
		uint32_t tag = 0;
		float freqHz = 220.0f;
		float velocity = 0.8f;
		float pan = 0.0f;
	};

	struct Grain
	{
		bool active = false;
		double samplePos = 0.0;
		double sampleStep = 1.0;
		float envPhase = 0.0f;
		float envInc = 0.001f;
		float panL = 1.0f;
		float panR = 1.0f;
		float gain = 1.0f;
	};

	struct SamplerState
	{
		bool initialized = false;
		bool stopped = false;
		int ageSamples = 0;
		float startLatch = 0.0f;
		std::array<bool, kMaxUnison> voiceStopped{};
		std::array<bool, kMaxUnison> loopWrapped{};
		std::array<double, kMaxUnison> pos{};
		std::array<double, kMaxUnison> dir{1.0, 1.0, 1.0, 1.0, 1.0, 1.0, 1.0, 1.0};
		std::array<double, kMaxUnison> scrubVel{};
	};

	struct SpectralState
	{
		static constexpr int kPartials = WaveForgeGranularSample::kSpecPartials;
		bool initialized = false;
		int updateCounter = 0;
		uint32_t rng = 0x517cc1b7u;
		std::array<float, kPartials> phase{};
		std::array<float, kPartials> curFreqHz{};
		std::array<float, kPartials> tgtFreqHz{};
		std::array<float, kPartials> curAmp{};
		std::array<float, kPartials> tgtAmp{};
		std::array<float, kPartials> panL{};
		std::array<float, kPartials> panR{};
		std::array<float, kPartials> gate{};
		std::array<float, kPartials> driftHz{};
	};

	struct Voice
	{
		bool active = false;
		bool fastKill = false;
		uint32_t tag = 0;
		uint64_t age = 0;
		float baseFreqHz = 220.0f;
		float targetFreqHz = 220.0f;
		float currentLog2Freq = 7.78136f;
		float targetLog2Freq = 7.78136f;
		float velocity = 0.8f;
		float pan = 0.0f;

		std::array<float, kMaxUnison> phaseA{};
		std::array<float, kMaxUnison> phaseB{};
		std::array<Grain, kMaxGrainsPerOsc> grainsA{};
		std::array<Grain, kMaxGrainsPerOsc> grainsB{};
		float grainSpawnTimerA = 0.0f;
		float grainSpawnTimerB = 0.0f;
		SamplerState samplerA{};
		SamplerState samplerB{};
		SpectralState specA{};
		SpectralState specB{};
		float subPhase = 0.0f;
		float noiseLp = 0.0f;
		float pink0 = 0.0f;
		float pink1 = 0.0f;
		float pink2 = 0.0f;
		double transientPos = 0.0;

		EnvState ampEnv{};
		EnvState modEnv{};
		EnvState env3{};
		std::array<LfoState, 2> lfo{};

		Svf2 svfL1{}, svfL2{};
		Svf2 svfR1{}, svfR2{};

		// Per-voice fixed-size Comb filter delay lines (zero allocations)
		std::array<float, kCombMaxDelay> combL{};
		std::array<float, kCombMaxDelay> combR{};
		int combWrite = 0;
		float combLpL = 0.0f;
		float combLpR = 0.0f;
		bool combDirty = false;
	};

	static EnvCoeffs makeEnvCoeffs(
		float atkSec, float decSec, float sustain, float relSec, float curve, float srF) noexcept LMMS_NONBLOCKING
	{
		EnvCoeffs c;
		c.atkInc = 1.0f / std::max(1.0f, srF * std::clamp(atkSec, 0.001f, 5.0f));
		c.decInc = 1.0f / std::max(1.0f, srF * std::clamp(decSec, 0.005f, 8.0f));
		c.sustain = std::clamp(sustain, 0.0f, 1.0f);
		c.relInc = 1.0f / std::max(1.0f, srF * std::clamp(relSec, 0.005f, 10.0f));
		const float cv = std::clamp(std::isfinite(curve) ? curve : 0.0f, -1.0f, 1.0f);
		// Decay/Release curve: cv=0 -> smooth exponential (k=3), cv=+1 -> snappy pluck (k=12), cv=-1 -> linear-ish (k=0.25)
		c.decK = 3.0f * std::pow(4.0f, cv);
		// Attack curve: cv<0 -> fast punchy concave rise, cv>0 -> slow convex swell
		c.atkConvex = (cv > 0.05f);
		c.atkK = std::abs(cv) * 4.5f;
		return c;
	}

	static inline float rationalCurve(float t, float k) noexcept LMMS_NONBLOCKING
	{
		return (t * (1.0f + k)) / (1.0f + k * t);
	}

	static inline void stepEnv(EnvState& e, const EnvCoeffs& c) noexcept LMMS_NONBLOCKING
	{
		switch (e.stage)
		{
			case EnvStage::Attack:
			{
				e.pos += c.atkInc;
				if (e.pos >= 1.0f)
				{
					e.level = 1.0f;
					e.stage = EnvStage::Decay;
					e.pos = 0.0f;
					e.startVal = 1.0f;
				}
				else
				{
					const float shaped = c.atkConvex
						? (1.0f - rationalCurve(1.0f - e.pos, c.atkK))
						: rationalCurve(e.pos, c.atkK);
					e.level = e.startVal + (1.0f - e.startVal) * shaped;
				}
				break;
			}
			case EnvStage::Decay:
			{
				if (e.pos < 1.0f)
				{
					e.pos = std::min(1.0f, e.pos + c.decInc);
					const float shaped = rationalCurve(e.pos, c.decK);
					e.level = c.sustain + (e.startVal - c.sustain) * (1.0f - shaped);
				}
				else
				{
					e.level = c.sustain;
				}
				break;
			}
			case EnvStage::Release:
			{
				e.pos = std::min(1.0f, e.pos + c.relInc);
				const float shaped = rationalCurve(e.pos, c.decK);
				e.level = e.startVal * (1.0f - shaped);
				break;
			}
		}
	}

	static inline float evalLfoWave(float ph, WaveForgeLfoShape shape, float shVal) noexcept LMMS_NONBLOCKING
	{
		switch (shape)
		{
			case WaveForgeLfoShape::Sine:
				return std::sin(ph * 2.0f * std::numbers::pi_v<float>);
			case WaveForgeLfoShape::Triangle:
				return 1.0f - 4.0f * std::abs(ph - 0.5f);
			case WaveForgeLfoShape::SawUp:
				return 2.0f * ph - 1.0f;
			case WaveForgeLfoShape::SawDown:
				return 1.0f - 2.0f * ph;
			case WaveForgeLfoShape::Square:
				return (ph < 0.5f) ? 1.0f : -1.0f;
			case WaveForgeLfoShape::SampleHold:
				return shVal;
		}
		return 0.0f;
	}

	static inline MorphOffsets evalMorphOffsets(float mx, float my, WaveForgeMorphMode mode) noexcept LMMS_NONBLOCKING
	{
		MorphOffsets m;
		switch (mode)
		{
			case WaveForgeMorphMode::Vector4Corner:
			{
				const float dx = (mx - 0.5f) * 2.0f;
				const float dy = (my - 0.5f) * 2.0f;
				m.posAOff = dx * 0.35f - dy * 0.30f;
				m.posBOff = -dx * 0.25f - dy * 0.35f;
				m.gainA = std::clamp(1.0f - std::max(0.0f, dx) * 0.65f, 0.25f, 1.25f);
				m.gainB = std::clamp(1.0f + std::min(0.0f, dx) * 0.65f + std::max(0.0f, dx) * 0.35f, 0.25f, 1.35f);
				m.subScale = std::clamp(1.0f + dy * 0.65f, 0.3f, 1.65f);
				m.warpOff = std::max(0.0f, dx * 0.3f - dy * 0.25f);
				m.cutOct = -dy * 1.8f;
				break;
			}
			case WaveForgeMorphMode::WaveAxWaveB:
				m.posAOff = (mx - 0.5f);
				m.posBOff = (0.5f - my);
				break;
			case WaveForgeMorphMode::WarpXFilter:
				m.warpOff = (mx - 0.5f) * 0.9f;
				m.cutOct = (0.5f - my) * 5.0f;
				break;
		}
		return m;
	}

	static inline float fastTanh(float x) noexcept LMMS_NONBLOCKING
	{
		const float xc = std::clamp(x, -3.0f, 3.0f);
		const float x2 = xc * xc;
		return xc * (27.0f + x2) / (27.0f + 9.0f * x2);
	}

	static inline int fastCeilLog2Positive(float ratio) noexcept LMMS_NONBLOCKING
	{
		if (ratio <= 1.0f) { return 0; }
		const uint32_t bits = std::bit_cast<uint32_t>(ratio);
		const int exp = static_cast<int>((bits >> 23) & 0xFFu) - 127;
		const bool hasFrac = (bits & 0x007FFFFFu) != 0u;
		return exp + (hasFrac ? 1 : 0);
	}

	static inline float applyDrive(float x, float driveLin, float invNorm, WaveForgeDriveMode mode) noexcept LMMS_NONBLOCKING
	{
		switch (mode)
		{
			case WaveForgeDriveMode::Soft:
				return fastTanh(x * driveLin) * invNorm;
			case WaveForgeDriveMode::Tube:
			{
				// Asymmetric warm triode saturation (adds rich 2nd harmonics)
				const float d = x * driveLin;
				const float shaped = (d >= 0.0f) ? fastTanh(d * 1.18f) : fastTanh(d * 0.82f);
				return shaped * invNorm;
			}
			case WaveForgeDriveMode::Fold:
			{
				// Aggressive wavefolder for Tearout / Riddim / Acid grit
				return std::sin(std::clamp(x * driveLin * 1.15f, -18.0f, 18.0f)) * 0.92f;
			}
		}
		return x;
	}

	static void buildUnisonTable(
		int count, float detune, float spread, float blend,
		std::array<float, kMaxUnison>& detRatio,
		std::array<float, kMaxUnison>& panL,
		std::array<float, kMaxUnison>& panR) noexcept LMMS_NONBLOCKING
	{
		const float detSemi = std::clamp(detune, 0.0f, 1.0f) * 0.55f; // up to +-55 cents
		const float sp = std::clamp(spread, 0.0f, 1.0f);
		const float bl = std::clamp(std::isfinite(blend) ? blend : 0.75f, 0.0f, 1.0f);
		if (count <= 1)
		{
			detRatio[0] = 1.0f;
			panL[0] = 1.0f;
			panR[0] = 1.0f;
			return;
		}
		float energySq = 0.0f;
		std::array<float, kMaxUnison> weights{};
		for (int u = 0; u < count; ++u)
		{
			const float norm = (2.0f * static_cast<float>(u) / static_cast<float>(count - 1)) - 1.0f; // -1..+1
			detRatio[static_cast<size_t>(u)] = std::pow(2.0f, (norm * detSemi) / 12.0f);
			// Blend controls outer detuned voices vs center voice weight
			const float edge = std::abs(norm);
			const float w = (1.0f - edge * (1.0f - bl)) * 0.85f + 0.15f * bl;
			weights[static_cast<size_t>(u)] = w;
			energySq += w * w;
		}
		const float invNorm = 1.0f / std::sqrt(std::max(0.1f, energySq));
		for (int u = 0; u < count; ++u)
		{
			const float norm = (2.0f * static_cast<float>(u) / static_cast<float>(count - 1)) - 1.0f;
			const float p = norm * sp;
			const float w = weights[static_cast<size_t>(u)] * invNorm;
			panL[static_cast<size_t>(u)] = std::cos((p + 1.0f) * 0.25f * std::numbers::pi_v<float>) * 1.41421356f * w;
			panR[static_cast<size_t>(u)] = std::sin((p + 1.0f) * 0.25f * std::numbers::pi_v<float>) * 1.41421356f * w;
		}
	}

	static float sampleBankMip(
		const WaveForgeWavetableBank& bank, float phase01, float phaseInc, float framePos01) noexcept LMMS_NONBLOCKING
	{
		const float maxHarmonics = 0.45f / std::max(1e-6f, phaseInc);
		int mip = 0;
		if (maxHarmonics < 255.0f)
		{
			const float ratio = 256.0f / std::max(1.0f, maxHarmonics);
			mip = std::clamp(fastCeilLog2Positive(ratio), 0, WaveForgeWavetableBank::kNumMips - 1);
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
				const float split = 0.5f - amt * 0.42f;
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
				const float prod = phase * ratio;
				wp = prod - std::floor(prod);
				effInc *= ratio;
				envWindow = std::min(1.0f, std::min(phase * 16.0f, (1.0f - phase) * 16.0f));
				break;
			}
			case WaveForgeWarpMode::Formant:
			{
				const float ratio = 1.0f + amt * 5.0f;
				const float prod = phase * ratio;
				wp = prod - std::floor(prod);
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
			case WaveForgeWarpMode::Asym:
			{
				// Asymmetric phase skew: compresses one half-cycle and expands the other
				const float skew = amt * 0.38f;
				wp = phase + skew * std::sin(phase * 2.0f * std::numbers::pi_v<float>) * 0.35f;
				wp = std::clamp(wp - std::floor(wp), 0.0f, 0.9999f);
				effInc *= (1.0f + amt * 2.2f);
				break;
			}
			case WaveForgeWarpMode::Quantize:
			{
				// Phase staircase quantization (32 -> 4 steps for chiptune / riddim digital grit)
				const float steps = std::max(4.0f, 36.0f - amt * 32.0f);
				wp = std::floor(phase * steps) / steps;
				effInc *= (1.0f + amt * 1.5f);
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
		else if (mode == WaveForgeWarpMode::Quantize && amt > 0.02f)
		{
			const float levels = std::max(3.0f, 24.0f - amt * 20.0f);
			s = std::round(s * levels) / levels;
		}
		return s;
	}

	static void processVoiceFilter(
		Voice& v, float& l, float& r, float cutHz, float res01, float srF, float combDampAlpha, WaveForgeFilterMode mode) noexcept LMMS_NONBLOCKING
	{
		if (mode == WaveForgeFilterMode::CombPos || mode == WaveForgeFilterMode::CombNeg)
		{
			v.combDirty = true;
			// Comb- (negative feedback) resonates at odd harmonics of sr / (2 * delay),
			// so halve the delay length to keep Comb- tuned in exact unison with Comb+ and CUTOFF.
			const float delayScale = (mode == WaveForgeFilterMode::CombNeg) ? 0.5f : 1.0f;
			const float delaySamples = std::clamp(
				(srF * delayScale) / std::max(24.0f, cutHz),
				2.0f,
				static_cast<float>(kCombMaxDelay - 3));
			const int dInt = static_cast<int>(delaySamples);
			const float dFrac = delaySamples - static_cast<float>(dInt);
			const int mask = kCombMaxDelay - 1;
			const int r0 = (v.combWrite - dInt) & mask;
			const int r1 = (r0 - 1) & mask;

			const float delL = v.combL[static_cast<size_t>(r0)]
				+ (v.combL[static_cast<size_t>(r1)] - v.combL[static_cast<size_t>(r0)]) * dFrac;
			const float delR = v.combR[static_cast<size_t>(r0)]
				+ (v.combR[static_cast<size_t>(r1)] - v.combR[static_cast<size_t>(r0)]) * dFrac;

			// Sample-rate-invariant HF damping inside feedback loop (~9 kHz)
			v.combLpL += combDampAlpha * (delL - v.combLpL);
			v.combLpR += combDampAlpha * (delR - v.combLpR);
			if (std::abs(v.combLpL) < 1e-18f) { v.combLpL = 0.0f; }
			if (std::abs(v.combLpR) < 1e-18f) { v.combLpR = 0.0f; }

			const float fbSign = (mode == WaveForgeFilterMode::CombPos) ? 1.0f : -1.0f;
			const float fb = fbSign * std::clamp(0.25f + res01 * 0.70f, 0.25f, 0.94f);
			const float inL = fastTanh((l + v.combLpL * fb) * 0.92f) * (1.0f / 0.92f);
			const float inR = fastTanh((r + v.combLpR * fb) * 0.92f) * (1.0f / 0.92f);

			v.combL[static_cast<size_t>(v.combWrite)] = std::isfinite(inL) ? inL : 0.0f;
			v.combR[static_cast<size_t>(v.combWrite)] = std::isfinite(inR) ? inR : 0.0f;
			v.combWrite = (v.combWrite + 1) & mask;

			l = inL * 0.72f;
			r = inR * 0.72f;
			return;
		}

		if (mode == WaveForgeFilterMode::Formant)
		{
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

		const float g = std::tan(std::numbers::pi_v<float> * std::clamp(cutHz, 24.0f, srF * 0.44f) / srF);
		const float k = (mode == WaveForgeFilterMode::Bp12)
			? std::max(0.04f, 2.0f - 2.06f * res01)
			: (2.0f - 1.92f * res01);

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
			{
				// Keep high-Q bandpass noise RMS level while allowing sharp pitched whistling
				const float bpNorm = std::min(1.0f, 0.35f + 0.65f * std::sqrt(k));
				l = bpL * bpNorm;
				r = bpR * bpNorm;
				break;
			}
			case WaveForgeFilterMode::Notch:
				l = lpL + hpL; r = lpR + hpR;
				break;
			case WaveForgeFilterMode::Formant:
			case WaveForgeFilterMode::CombPos:
			case WaveForgeFilterMode::CombNeg:
				break;
		}
	}

	void pushHeldNote(uint32_t tag, float freqHz, float velocity, float pan) noexcept LMMS_NONBLOCKING
	{
		// Remove existing entry for same tag if any
		removeHeldNote(tag);
		if (m_heldCount >= kMaxVoices)
		{
			for (int i = 1; i < kMaxVoices; ++i)
			{
				m_heldStack[static_cast<size_t>(i - 1)] = m_heldStack[static_cast<size_t>(i)];
			}
			m_heldCount = kMaxVoices - 1;
		}
		m_heldStack[static_cast<size_t>(m_heldCount++)] = HeldNote{tag, freqHz, velocity, pan};
	}

	void removeHeldNote(uint32_t tag) noexcept LMMS_NONBLOCKING
	{
		for (int i = 0; i < m_heldCount; ++i)
		{
			if (m_heldStack[static_cast<size_t>(i)].tag == tag)
			{
				for (int j = i + 1; j < m_heldCount; ++j)
				{
					m_heldStack[static_cast<size_t>(j - 1)] = m_heldStack[static_cast<size_t>(j)];
				}
				--m_heldCount;
				return;
			}
		}
	}

	void initFreshVoice(
		Voice& v, int slot, uint32_t tag, float startHz, float targetHz, float vel, float pan, bool preserveEnvLevel = false) noexcept LMMS_NONBLOCKING
	{
		// Avoid zero-filling 64 KB comb arrays on every NoteOn; only clear comb buffers if dirty!
		const float prevAmpLevel = (preserveEnvLevel && v.active) ? v.ampEnv.level : 0.0f;
		const float prevModLevel = (preserveEnvLevel && v.active) ? v.modEnv.level : 0.0f;
		const float prevEnv3Level = (preserveEnvLevel && v.active) ? v.env3.level : 0.0f;

		v.active = true;
		v.fastKill = false;
		v.tag = tag;
		v.age = ++m_voiceAgeCounter;
		v.baseFreqHz = std::clamp(startHz, 12.0f, 18000.0f);
		v.targetFreqHz = std::clamp(targetHz, 12.0f, 18000.0f);
		v.currentLog2Freq = std::log2(v.baseFreqHz);
		v.targetLog2Freq = std::log2(v.targetFreqHz);
		v.velocity = vel;
		v.pan = pan;

		v.noiseLp = 0.0f;
		v.pink0 = 0.0f;
		v.pink1 = 0.0f;
		v.pink2 = 0.0f;

		if (!preserveEnvLevel)
		{
			v.svfL1.reset();
			v.svfL2.reset();
			v.svfR1.reset();
			v.svfR2.reset();
		}
		if (v.combDirty)
		{
			v.combL.fill(0.0f);
			v.combR.fill(0.0f);
			v.combWrite = 0;
			v.combLpL = 0.0f;
			v.combLpR = 0.0f;
			v.combDirty = false;
		}

		v.ampEnv.level = prevAmpLevel;
		v.modEnv.level = prevModLevel;
		v.env3.level = prevEnv3Level;
		v.ampEnv.trigger();
		v.modEnv.trigger();
		v.env3.trigger();

		// Initialize per-voice LFOs (retrig starts at 0; free picks up running phase + tiny voice offset)
		for (int l = 0; l < 2; ++l)
		{
			v.lfo[static_cast<size_t>(l)].phase = 0.0f;
			v.lfo[static_cast<size_t>(l)].freeOffset = std::fmod(static_cast<float>(slot) * 0.073f, 1.0f);
			v.lfo[static_cast<size_t>(l)].shVal = nextRand01() * 2.0f - 1.0f;
			v.lfo[static_cast<size_t>(l)].lastFreeWrap = m_freeLfoPhase[static_cast<size_t>(l)];
			v.lfo[static_cast<size_t>(l)].rateModOct = 0.0f;
		}

		// Initialize unison phases according to Phase Random (0% = punchy phase-locked bass)
		if (!preserveEnvLevel)
		{
			for (int u = 0; u < kMaxUnison; ++u)
			{
				v.phaseA[static_cast<size_t>(u)] = (u == 0 && m_phaseRandA < 0.99f)
					? 0.0f
					: (nextRand01() * m_phaseRandA);
				v.phaseB[static_cast<size_t>(u)] = (u == 0 && m_phaseRandB < 0.99f)
					? 0.0f
					: (nextRand01() * m_phaseRandB);
			}
			for (auto& g : v.grainsA) { g = Grain{}; }
			for (auto& g : v.grainsB) { g = Grain{}; }
			v.grainSpawnTimerA = 0.0f;
			v.grainSpawnTimerB = 0.0f;
			v.subPhase = 0.0f;
		}
		v.samplerA = SamplerState{};
		v.samplerB = SamplerState{};
		v.specA = SpectralState{};
		v.specB = SpectralState{};
		v.specA.rng = 0x517cc1b7u ^ (v.tag * 2654435761u);
		v.specB.rng = 0x9e3779b9u ^ (v.tag * 2246822519u);
		v.transientPos = 0.0;
	}

	static inline SampleFrame sampleHermite(const std::vector<SampleFrame>& frames, double idx) noexcept LMMS_NONBLOCKING
	{
		const int n = static_cast<int>(frames.size());
		if (n <= 0) { return SampleFrame(0.0f, 0.0f); }
		if (n == 1) { return frames[0]; }
		const double clamped = std::clamp(idx, 0.0, static_cast<double>(n - 1));
		const int i1 = std::clamp(static_cast<int>(clamped), 0, n - 1);
		const float t = static_cast<float>(clamped - static_cast<double>(i1));
		const int i0 = std::max(0, i1 - 1);
		const int i2 = std::min(n - 1, i1 + 1);
		const int i3 = std::min(n - 1, i1 + 2);

		const auto& f0 = frames[static_cast<size_t>(i0)];
		const auto& f1 = frames[static_cast<size_t>(i1)];
		const auto& f2 = frames[static_cast<size_t>(i2)];
		const auto& f3 = frames[static_cast<size_t>(i3)];

		auto evalCh = [t](float y0, float y1, float y2, float y3) noexcept -> float {
			const float c0 = y1;
			const float c1 = 0.5f * (y2 - y0);
			const float c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3;
			const float c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
			return ((c3 * t + c2) * t + c1) * t + c0;
		};
		return SampleFrame(evalCh(f0[0], f1[0], f2[0], f3[0]), evalCh(f0[1], f1[1], f2[1], f3[1]));
	}

	static inline void sanitizeSampleRegion(
		size_t numFrames,
		float trimStart01,
		float trimEnd01,
		double& regStart,
		double& regEnd,
		double& regSpan) noexcept LMMS_NONBLOCKING
	{
		const double maxIdx = (numFrames > 1) ? static_cast<double>(numFrames - 1) : 0.0;
		const float rawS = std::isfinite(trimStart01) ? trimStart01 : 0.0f;
		const float rawE = std::isfinite(trimEnd01) ? trimEnd01 : 1.0f;
		if (rawS <= 0.0f && rawE >= 1.0f)
		{
			regStart = 0.0;
			regEnd = maxIdx;
			regSpan = std::max(1.0, maxIdx);
			return;
		}
		const float s0 = std::clamp(rawS, 0.0f, 0.995f);
		const float e0 = std::clamp(rawE, s0 + 0.005f, 1.0f);
		regStart = std::clamp(static_cast<double>(s0) * maxIdx, 0.0, std::max(0.0, maxIdx - 1.0));
		regEnd = std::clamp(std::max(regStart + 1.0, static_cast<double>(e0) * maxIdx), regStart, maxIdx);
		regSpan = std::max(1.0, regEnd - regStart);
	}

	static inline float sampleGainDbToLinear(float gainDb) noexcept LMMS_NONBLOCKING
	{
		if (!std::isfinite(gainDb) || std::abs(gainDb) < 1e-3f) { return 1.0f; }
		return std::pow(10.0f, std::clamp(gainDb, -18.0f, 24.0f) * 0.05f);
	}

	void renderSamplerOsc(
		SamplerState& st,
		const WaveForgeGranularSample& sample,
		float freqHz,
		float pos01,
		float lenNorm,
		int unison,
		const std::array<float, kMaxUnison>& detRatio,
		const std::array<float, kMaxUnison>& panL,
		const std::array<float, kMaxUnison>& panR,
		float detScale,
		bool hasDetuneMod,
		float xfadeNorm,
		float tapeNorm,
		float trimStart01,
		float trimEnd01,
		float sampleGainDb,
		WaveForgeSamplerMode mode,
		double sr,
		float& outL,
		float& outR) noexcept LMMS_NONBLOCKING
	{
		outL = 0.0f;
		outR = 0.0f;
		const size_t len = sample.frames.size();
		if (len == 0 || st.stopped) { return; }
		const float extraGain = sampleGainDbToLinear(sampleGainDb);
		if (len == 1)
		{
			outL = sample.frames[0][0] * extraGain;
			outR = sample.frames[0][1] * extraGain;
			return;
		}

		const double safeSr = std::max(8000.0, sr);
		const double maxIdx = static_cast<double>(len - 1);
		double regStart = 0.0;
		double regEnd = maxIdx;
		double regSpan = std::max(1.0, maxIdx);
		sanitizeSampleRegion(len, trimStart01, trimEnd01, regStart, regEnd, regSpan);

		const float cleanPos = std::clamp(std::isfinite(pos01) ? pos01 : 0.0f, 0.0f, 1.0f);
		const float ln = std::clamp(std::isfinite(lenNorm) ? lenNorm : 1.0f, 0.0f, 1.0f);
		const int uni = std::clamp(unison, 1, kMaxUnison);
		const float tape = std::clamp(std::isfinite(tapeNorm) ? tapeNorm : 0.5f, 0.0f, 1.0f);

		if (!st.initialized)
		{
			st.initialized = true;
			st.stopped = false;
			st.ageSamples = 0;
			st.startLatch = cleanPos;

			const double minWin = std::min(regSpan, std::max(64.0, 0.035 * safeSr));
			const double initStart = regStart + static_cast<double>(cleanPos) * std::max(0.0, regSpan - minWin);
			const double initRem = std::max(minWin, regEnd - initStart);
			const double initWinLen = std::max(1.0, minWin + static_cast<double>(ln) * (initRem - minWin));
			const double initEnd = std::min(regEnd, initStart + initWinLen);
			const double scrubRange = std::max(1.0, regSpan * std::max(0.05, static_cast<double>(ln)));

			for (int u = 0; u < kMaxUnison; ++u)
			{
				st.voiceStopped[static_cast<size_t>(u)] = false;
				st.loopWrapped[static_cast<size_t>(u)] = false;
				st.scrubVel[static_cast<size_t>(u)] = 0.0;
				const double uSpread = (u > 0)
					? std::min(0.15 * initWinLen, static_cast<double>(u) * static_cast<double>(tape) * 0.0035 * safeSr)
					: 0.0;
				if (mode == WaveForgeSamplerMode::Reverse)
				{
					st.pos[static_cast<size_t>(u)] = std::clamp(initEnd - uSpread, initStart, initEnd);
					st.dir[static_cast<size_t>(u)] = -1.0;
				}
				else if (mode == WaveForgeSamplerMode::Scrub)
				{
					st.pos[static_cast<size_t>(u)] = std::clamp(regStart + static_cast<double>(cleanPos) * scrubRange, regStart, regEnd);
					st.dir[static_cast<size_t>(u)] = 1.0;
				}
				else
				{
					st.pos[static_cast<size_t>(u)] = std::clamp(initStart + uSpread, initStart, initEnd);
					st.dir[static_cast<size_t>(u)] = 1.0;
				}
			}
		}

		float sumL = 0.0f;
		float sumR = 0.0f;

		const float baseSmpGain = (std::isfinite(sample.samplerGain) && sample.samplerGain > 0.0f)
			? std::clamp(sample.samplerGain, 0.1f, 6.0f)
			: 1.0f;
		const float smpGain = baseSmpGain * extraGain;

		if (mode == WaveForgeSamplerMode::Scrub)
		{
			const double scrubRange = std::max(1.0, regSpan * std::max(0.05, static_cast<double>(ln)));
			const double baseTarget = regStart + static_cast<double>(cleanPos) * scrubRange;
			const double tauSec = 0.003 + static_cast<double>(tape * tape) * 0.055; // 3 ms .. 58 ms platter inertia
			const double omega = 2.0 / (tauSec * safeSr);
			const double omegaSq = omega * omega;
			const double twoOmega = 2.0 * omega;

			for (int u = 0; u < uni; ++u)
			{
				const size_t uz = static_cast<size_t>(u);
				const double uNorm = (uni > 1)
					? ((2.0 * static_cast<double>(u) / static_cast<double>(uni - 1)) - 1.0)
					: 0.0;
				const double targetU = std::clamp(
					baseTarget + uNorm * static_cast<double>(tape) * 0.0025 * safeSr,
					regStart,
					regEnd);
				double p = st.pos[uz];
				double vel = st.scrubVel[uz];
				const double acc = omegaSq * (targetU - p) - twoOmega * vel;
				vel = std::clamp(vel + acc, -16.0, 16.0);
				p = std::clamp(p + vel, regStart, regEnd);
				st.pos[uz] = p;
				st.scrubVel[uz] = vel;

				// Magnetic tape-head DC gate: zero DC thump when platter glides to standstill
				const float motionGain = std::clamp(static_cast<float>(std::abs(vel) * 32.0), 0.0f, 1.0f);
				if (motionGain > 1e-4f)
				{
					const SampleFrame f = sampleHermite(sample.frames, p);
					sumL += f[0] * motionGain * panL[uz];
					sumR += f[1] * motionGain * panR[uz];
				}
			}
			++st.ageSamples;
			outL = sumL * smpGain;
			outR = sumR * smpGain;
			return;
		}

		const float effStart01 = (mode == WaveForgeSamplerMode::OneShot || mode == WaveForgeSamplerMode::Reverse)
			? st.startLatch
			: cleanPos;
		const double minWin = std::min(regSpan, std::max(64.0, 0.035 * safeSr));
		const double startIdx = regStart + static_cast<double>(effStart01) * std::max(0.0, regSpan - minWin);
		const double remAfterStart = std::max(minWin, regEnd - startIdx);
		const double effWinLen = std::max(1.0, minWin + static_cast<double>(ln) * (remAfterStart - minWin));
		const double endIdx = std::min(regEnd, startIdx + effWinLen);

		const float rootHz = (sample.rootFreqHz > 10.0f && std::isfinite(sample.rootFreqHz))
			? sample.rootFreqHz : 261.6256f;
		const double srcSr = (sample.sampleRate > 1000.0 && std::isfinite(sample.sampleRate))
			? sample.sampleRate : safeSr;
		const double baseStep = std::clamp(
			(static_cast<double>(std::max(12.0f, freqHz)) / static_cast<double>(rootHz)) * (srcSr / safeSr),
			0.03125,
			16.0);

		const bool needAttackDeclick = (mode == WaveForgeSamplerMode::Reverse) || (startIdx > 4.0);
		const int declickSamples = std::max(16, static_cast<int>(0.002 * safeSr));
		const float attackGain = (!needAttackDeclick || st.ageSamples >= declickSamples)
			? 1.0f
			: (static_cast<float>(st.ageSamples) / static_cast<float>(declickSamples));

		const float xf = std::clamp(std::isfinite(xfadeNorm) ? xfadeNorm : 0.25f, 0.0f, 1.0f);
		const double xfLen = std::clamp(
			effWinLen * (0.015 + static_cast<double>(xf) * 0.435),
			std::min(32.0, effWinLen * 0.45),
			effWinLen * 0.45);
		const double loopSpan = std::max(1.0, effWinLen - xfLen);
		const double tailFadeLen = std::min(effWinLen * 0.25, std::max(32.0, 0.004 * safeSr));

		bool anyAlive = false;
		for (int u = 0; u < uni; ++u)
		{
			const size_t uz = static_cast<size_t>(u);
			if (st.voiceStopped[uz]) { continue; }

			const float dr = hasDetuneMod
				? (1.0f + (detRatio[uz] - 1.0f) * detScale)
				: detRatio[uz];
			const double step = std::max(1e-4, baseStep * static_cast<double>(std::max(0.125f, dr)));
			double p = st.pos[uz];

			switch (mode)
			{
				case WaveForgeSamplerMode::OneShot:
				{
					if (p >= endIdx)
					{
						st.voiceStopped[uz] = true;
						break;
					}
					anyAlive = true;
					const SampleFrame f = sampleHermite(sample.frames, p);
					float tailGain = 1.0f;
					if (endIdx - p < tailFadeLen)
					{
						tailGain = std::clamp(static_cast<float>((endIdx - p) / tailFadeLen), 0.0f, 1.0f);
					}
					const float g = attackGain * tailGain;
					sumL += f[0] * g * panL[uz];
					sumR += f[1] * g * panR[uz];
					p += step;
					if (p >= endIdx) { st.voiceStopped[uz] = true; }
					st.pos[uz] = p;
					break;
				}
				case WaveForgeSamplerMode::Reverse:
				{
					if (p <= startIdx)
					{
						st.voiceStopped[uz] = true;
						break;
					}
					anyAlive = true;
					const SampleFrame f = sampleHermite(sample.frames, p);
					float tailGain = 1.0f;
					if (p - startIdx < tailFadeLen)
					{
						tailGain = std::clamp(static_cast<float>((p - startIdx) / tailFadeLen), 0.0f, 1.0f);
					}
					const float g = attackGain * tailGain;
					sumL += f[0] * g * panL[uz];
					sumR += f[1] * g * panR[uz];
					p -= step;
					if (p <= startIdx) { st.voiceStopped[uz] = true; }
					st.pos[uz] = p;
					break;
				}
				case WaveForgeSamplerMode::Loop:
				{
					anyAlive = true;
					if (p < startIdx) { p = startIdx; }
					if (p >= endIdx)
					{
						p = (startIdx + xfLen) + std::fmod(p - endIdx, loopSpan);
						st.loopWrapped[uz] = true;
					}
					p = std::clamp(p, startIdx, endIdx);

					SampleFrame f = sampleHermite(sample.frames, p);
					if (xfLen > 4.0 && p >= endIdx - xfLen)
					{
						const double t = std::clamp((p - (endIdx - xfLen)) / xfLen, 0.0, 1.0);
						const float wB = 0.5f - 0.5f * std::cos(static_cast<float>(t) * std::numbers::pi_v<float>);
						const float wA = 1.0f - wB;
						const double tapBPos = std::clamp(startIdx + t * xfLen, 0.0, maxIdx);
						const SampleFrame fB = sampleHermite(sample.frames, tapBPos);
						f[0] = f[0] * wA + fB[0] * wB;
						f[1] = f[1] * wA + fB[1] * wB;
					}
					sumL += f[0] * attackGain * panL[uz];
					sumR += f[1] * attackGain * panR[uz];

					p += step;
					if (p >= endIdx)
					{
						p = (startIdx + xfLen) + std::fmod(p - endIdx, loopSpan);
						st.loopWrapped[uz] = true;
					}
					st.pos[uz] = std::clamp(p, startIdx, endIdx);
					break;
				}
				case WaveForgeSamplerMode::PingPong:
				default:
				{
					anyAlive = true;
					double d = (st.dir[uz] >= 0.0) ? 1.0 : -1.0;
					if (p < startIdx) { p = startIdx; d = 1.0; }
					if (p > endIdx) { p = endIdx; d = -1.0; }

					const SampleFrame f = sampleHermite(sample.frames, p);
					sumL += f[0] * attackGain * panL[uz];
					sumR += f[1] * attackGain * panR[uz];

					p += d * step;
					if (p >= endIdx)
					{
						p = 2.0 * endIdx - p;
						d = -1.0;
					}
					if (p <= startIdx)
					{
						p = 2.0 * startIdx - p;
						d = 1.0;
					}
					st.pos[uz] = std::clamp(p, startIdx, endIdx);
					st.dir[uz] = d;
					break;
				}
			}
		}

		++st.ageSamples;
		if (!anyAlive) { st.stopped = true; }
		outL = sumL * smpGain;
		outR = sumR * smpGain;
	}

	static float fastSin01(float phase01) noexcept LMMS_NONBLOCKING
	{
		static constexpr int kLutSize = 256;
		static const std::array<float, kLutSize + 1> kLut = []() {
			std::array<float, kLutSize + 1> t{};
			constexpr float kTwoPi = 2.0f * std::numbers::pi_v<float>;
			for (int i = 0; i <= kLutSize; ++i)
			{
				t[static_cast<size_t>(i)] = std::sin(kTwoPi * static_cast<float>(i) / static_cast<float>(kLutSize));
			}
			return t;
		}();
		float p = phase01 - std::floor(phase01);
		const float fIdx = p * static_cast<float>(kLutSize);
		const int i0 = static_cast<int>(fIdx) & (kLutSize - 1);
		const float frac = fIdx - static_cast<float>(i0);
		return kLut[static_cast<size_t>(i0)] + frac * (kLut[static_cast<size_t>(i0 + 1)] - kLut[static_cast<size_t>(i0)]);
	}

	static float specRand01(uint32_t& state) noexcept LMMS_NONBLOCKING
	{
		state = state * 1664525u + 1013904223u;
		return static_cast<float>((state >> 8) & 0x00FFFFFFu) * (1.0f / 16777216.0f);
	}

	void renderSpectralGranularOsc(
		SpectralState& st,
		const WaveForgeGranularSample& sample,
		float freqHz,
		float pos01,
		float sizeNorm,
		int density,
		float spray,
		float spread,
		float pitchJitter,
		float trimStart01,
		float trimEnd01,
		float sampleGainDb,
		float grainEdge,
		WaveForgeGranularMode mode,
		const WaveForgeSpectralParams& sp,
		double sr,
		float& outL,
		float& outR) noexcept LMMS_NONBLOCKING
	{
		outL = 0.0f;
		outR = 0.0f;
		const size_t nSpec = sample.spectralFrames.size();
		if (nSpec == 0) { return; }

		const float srF = static_cast<float>(std::max(8000.0, sr));
		const float invSr = 1.0f / srF;
		const float nyqLimit = srF * 0.44f;
		const float gainLin = sampleGainDbToLinear(sampleGainDb);

		// Resolve mode defaults with open-code parameter overrides
		const float edge = std::clamp(std::isfinite(grainEdge) ? grainEdge : 0.0f, 0.0f, 1.0f);
		const float sz = std::clamp(std::isfinite(sizeNorm) ? sizeNorm : 0.4f, 0.0f, 1.0f);
		const float spSpread = std::clamp(std::isfinite(spread) ? spread : 0.65f, 0.0f, 1.0f);
		const float spSpray = std::clamp(std::isfinite(spray) ? spray : 0.25f, 0.0f, 1.0f);
		const float jit = std::clamp(std::isfinite(pitchJitter) ? pitchJitter : 0.0f, 0.0f, 1.0f);

		float snap = sp.snap;
		if (snap < 0.0f)
		{
			if (mode == WaveForgeGranularMode::SpecHarm) { snap = 0.65f + 0.35f * edge; }
			else if (mode == WaveForgeGranularMode::SpecCloud) { snap = 0.15f + 0.55f * edge; }
			else { snap = 0.20f * edge; }
		}
		snap = std::clamp(snap, 0.0f, 1.0f);

		float dropout = sp.dropout;
		if (dropout < 0.0f)
		{
			if (mode == WaveForgeGranularMode::SpecCloud) { dropout = 0.25f + 0.45f * spSpray; }
			else if (mode == WaveForgeGranularMode::SpecHarm) { dropout = 0.08f * spSpray; }
			else { dropout = 0.0f; }
		}
		dropout = std::clamp(dropout, 0.0f, 0.92f);

		const float formantMul = std::exp2(std::clamp(sp.formant, -24.0f, 24.0f) / 12.0f);
		const float inharm = std::clamp(sp.inharm, -1.0f, 1.0f);
		const float tilt = std::clamp(sp.tilt, -1.0f, 1.0f);

		const int maxPartials = (sp.partials >= 4)
			? std::clamp(sp.partials, 4, SpectralState::kPartials)
			: std::clamp(6 + std::clamp(density, 1, 8) * 3, 8, SpectralState::kPartials);

		int phaseMode = sp.phaseMode;
		if (phaseMode < 0)
		{
			if (mode == WaveForgeGranularMode::SpecBlur) { phaseMode = 2; }      // Wander (PaulStretch wash)
			else if (mode == WaveForgeGranularMode::SpecCloud) { phaseMode = 1; } // Random
			else { phaseMode = 0; }                                              // Coherent
		}

		int stereoMode = sp.stereoMode;
		if (stereoMode < 0)
		{
			if (mode == WaveForgeGranularMode::SpecCloud) { stereoMode = 2; }    // Scatter
			else if (mode == WaveForgeGranularMode::SpecBlur) { stereoMode = 3; } // HighsWide
			else { stereoMode = 1; }                                             // AlternatePartials
		}

		if (!st.initialized)
		{
			st.initialized = true;
			st.updateCounter = 0;
			for (int p = 0; p < SpectralState::kPartials; ++p)
			{
				const size_t idx = static_cast<size_t>(p);
				st.phase[idx] = (phaseMode == 0) ? 0.0f : specRand01(st.rng);
				st.curFreqHz[idx] = std::max(20.0f, freqHz) * static_cast<float>(p + 1);
				st.tgtFreqHz[idx] = st.curFreqHz[idx];
				st.curAmp[idx] = 0.0f;
				st.tgtAmp[idx] = 0.0f;
				st.gate[idx] = 1.0f;
				st.driftHz[idx] = (specRand01(st.rng) * 2.0f - 1.0f) * (0.35f + 0.12f * static_cast<float>(p));
				float pan = 0.0f;
				if (stereoMode == 1) { pan = (p % 2 == 0) ? -1.0f : 1.0f; }
				else if (stereoMode == 2) { pan = specRand01(st.rng) * 2.0f - 1.0f; }
				else if (stereoMode == 3)
				{
					const float hi = static_cast<float>(p) / static_cast<float>(SpectralState::kPartials - 1);
					pan = ((p % 2 == 0) ? -1.0f : 1.0f) * hi;
				}
				pan *= spSpread;
				const float ang = (pan * 0.5f + 0.5f) * (0.5f * std::numbers::pi_v<float>);
				st.panL[idx] = std::cos(ang);
				st.panR[idx] = std::sin(ang);
			}
		}

		// Control-rate spectral frame lookup & crystalline grain update (every 32 samples)
		if (st.updateCounter <= 0)
		{
			st.updateCounter = 32;

			const float tStart = std::clamp(std::isfinite(trimStart01) ? trimStart01 : 0.0f, 0.0f, 0.99f);
			const float tEnd = std::clamp(std::isfinite(trimEnd01) ? trimEnd01 : 1.0f, tStart + 0.01f, 1.0f);
			const float centerNorm = tStart + std::clamp(std::isfinite(pos01) ? pos01 : 0.5f, 0.0f, 1.0f) * (tEnd - tStart);

			float samplePosNorm = centerNorm;
			if (mode != WaveForgeGranularMode::SpecBlur && spSpray > 0.005f)
			{
				const float off = (specRand01(st.rng) * 2.0f - 1.0f) * spSpray * 0.16f * (tEnd - tStart);
				samplePosNorm = std::clamp(centerNorm + off, tStart, tEnd);
			}

			const float fPos = samplePosNorm * static_cast<float>(nSpec > 1 ? (nSpec - 1) : 0);
			const size_t f0 = std::min(nSpec - 1, static_cast<size_t>(std::max(0.0f, std::floor(fPos))));
			const size_t f1 = std::min(nSpec - 1, f0 + 1);
			const float frac = fPos - static_cast<float>(f0);
			const auto& fr0 = sample.spectralFrames[f0];
			const auto& fr1 = sample.spectralFrames[f1];

			// Gate refresh probability scales inversely with Size (larger Size = longer spectral grains)
			const float refreshProb = (0.012f + (1.0f - sz) * 0.09f);
			const float noteHz = std::max(16.0f, std::isfinite(freqHz) ? freqHz : 220.0f);

			for (int p = 0; p < SpectralState::kPartials; ++p)
			{
				const size_t idx = static_cast<size_t>(p);
				if (p >= maxPartials)
				{
					st.tgtAmp[idx] = 0.0f;
					continue;
				}

				const bool has0 = (p < fr0.count);
				const bool has1 = (p < fr1.count);
				if (!has0 && !has1)
				{
					st.tgtAmp[idx] = 0.0f;
					continue;
				}

				const float r0 = has0 ? fr0.partials[idx].freqRatio : fr1.partials[idx].freqRatio;
				const float r1 = has1 ? fr1.partials[idx].freqRatio : fr0.partials[idx].freqRatio;
				const float a0 = has0 ? fr0.partials[idx].amp : 0.0f;
				const float a1 = has1 ? fr1.partials[idx].amp : 0.0f;

				float ratio = r0 + frac * (r1 - r0);
				float amp = a0 + frac * (a1 - a0);

				// Apply formant shift & inharmonicity, then harmonic snap toward note's overtone series
				ratio = std::max(0.125f, ratio * formantMul);
				if (std::abs(inharm) > 0.001f)
				{
					ratio = std::pow(ratio, 1.0f + inharm * 0.35f);
				}
				if (snap > 0.001f)
				{
					const float nearestHarm = std::max(1.0f, std::round(ratio));
					ratio += snap * (nearestHarm - ratio);
				}

				float pHz = noteHz * ratio;
				if (phaseMode == 2)
				{
					// PaulStretch-style micro-wander for buzz-free infinite freeze
					pHz += st.driftHz[idx] * (0.4f + 1.8f * spSpray + 1.2f * jit);
				}
				else if (jit > 0.01f)
				{
					pHz *= (1.0f + st.driftHz[idx] * jit * 0.012f);
				}

				// Spectral tilt (-1 warm/dark, +1 bright/glassy)
				if (std::abs(tilt) > 0.001f)
				{
					const float tiltGain = std::pow(static_cast<float>(p + 1) * 0.16f, tilt * 0.75f);
					amp *= std::clamp(tiltGain, 0.08f, 3.0f);
				}

				// Crystalline spectral grain gating & pan scatter
				if (dropout > 0.01f)
				{
					if (specRand01(st.rng) < refreshProb)
					{
						st.gate[idx] = (specRand01(st.rng) >= dropout) ? 1.0f : 0.0f;
						if (stereoMode == 2 && st.gate[idx] > 0.5f)
						{
							const float pan = (specRand01(st.rng) * 2.0f - 1.0f) * spSpread;
							const float ang = (pan * 0.5f + 0.5f) * (0.5f * std::numbers::pi_v<float>);
							st.panL[idx] = std::cos(ang);
							st.panR[idx] = std::sin(ang);
						}
					}
				}
				else
				{
					st.gate[idx] = 1.0f;
				}

				if (pHz >= nyqLimit || pHz < 16.0f)
				{
					amp = 0.0f;
				}
				st.tgtFreqHz[idx] = std::clamp(pHz, 16.0f, nyqLimit);
				st.tgtAmp[idx] = amp * st.gate[idx];
			}
		}
		--st.updateCounter;

		// Time-smear smoothing coefficient from Size (small Size = snappy/sparkly, large Size = lush/smeared)
		const float smearSec = (mode == WaveForgeGranularMode::SpecBlur)
			? (0.045f + sz * 0.35f)
			: (0.008f + sz * sz * 0.14f);
		const float ampAlpha = std::clamp(1.0f - std::exp(-invSr / smearSec), 0.0002f, 0.25f);
		const float freqAlpha = std::clamp(ampAlpha * 2.5f, 0.0005f, 0.35f);

		float sumL = 0.0f;
		float sumR = 0.0f;
		for (int p = 0; p < maxPartials; ++p)
		{
			const size_t idx = static_cast<size_t>(p);
			st.curAmp[idx] += ampAlpha * (st.tgtAmp[idx] - st.curAmp[idx]);
			st.curFreqHz[idx] += freqAlpha * (st.tgtFreqHz[idx] - st.curFreqHz[idx]);
			const float a = st.curAmp[idx];
			if (a < 1e-5f) { continue; }

			float ph = st.phase[idx] + st.curFreqHz[idx] * invSr;
			if (ph >= 1.0f) { ph -= std::floor(ph); }
			st.phase[idx] = ph;

			const float s = fastSin01(ph) * a;
			sumL += s * st.panL[idx];
			sumR += s * st.panR[idx];
		}

		// Compensate gain for partial count & dropout so spectral modes match standard granular loudness
		const float normGain = 0.72f * gainLin / (1.0f - dropout * 0.45f);
		outL = sumL * normGain;
		outR = sumR * normGain;
	}

	void renderGranularOsc(
		std::array<Grain, kMaxGrainsPerOsc>& pool,
		float& spawnTimer,
		const WaveForgeGranularSample& sample,
		float freqHz,
		float pos01,
		float sizeNorm,
		int density,
		float spray,
		float spread,
		float pitchJitter,
		float trimStart01,
		float trimEnd01,
		float sampleGainDb,
		float grainEdge,
		WaveForgeGranularMode mode,
		double sr,
		float& outL,
		float& outR) noexcept LMMS_NONBLOCKING
	{
		outL = 0.0f;
		outR = 0.0f;
		const size_t len = sample.frames.size();
		if (len == 0) { return; }
		const float gainLin = sampleGainDbToLinear(sampleGainDb);
		if (len == 1)
		{
			outL = sample.frames[0][0] * gainLin;
			outR = sample.frames[0][1] * gainLin;
			return;
		}

		const float srF = static_cast<float>(std::max(8000.0, sr));
		const float sz = std::clamp(std::isfinite(sizeNorm) ? sizeNorm : 0.35f, 0.0f, 1.0f);
		const float grainSec = 0.015f + sz * sz * 0.265f; // 15 ms .. 280 ms
		const float grainSamples = std::max(64.0f, grainSec * srF);
		const int dens = std::clamp(density, 1, 8);
		const float spawnInterval = grainSamples / static_cast<float>(dens);
		const double maxIdx = static_cast<double>(len - 1);
		double regStart = 0.0;
		double regEnd = maxIdx;
		double regSpan = std::max(1.0, maxIdx);
		sanitizeSampleRegion(len, trimStart01, trimEnd01, regStart, regEnd, regSpan);
		const double regUpper = std::max(regStart, std::min(maxIdx - 1e-4, regEnd - 1e-4));

		if (spawnTimer <= 0.0f)
		{
			int slot = -1;
			float oldestPhase = -1.0f;
			for (int i = 0; i < kMaxGrainsPerOsc; ++i)
			{
				if (!pool[static_cast<size_t>(i)].active)
				{
					slot = i;
					break;
				}
				if (pool[static_cast<size_t>(i)].envPhase > oldestPhase)
				{
					oldestPhase = pool[static_cast<size_t>(i)].envPhase;
					slot = i;
				}
			}
			if (slot >= 0)
			{
				Grain& g = pool[static_cast<size_t>(slot)];
				g.active = true;
				g.envPhase = 0.0f;
				g.envInc = 1.0f / grainSamples;

				const float center = std::clamp(std::isfinite(pos01) ? pos01 : 0.5f, 0.0f, 1.0f);
				double startPos = regStart + static_cast<double>(center) * regSpan;
				if (mode != WaveForgeGranularMode::Freeze && spray > 0.001f)
				{
					const float offset = (nextRand01() * 2.0f - 1.0f) * std::clamp(spray, 0.0f, 1.0f) * 0.18f;
					startPos += static_cast<double>(offset) * regSpan;
					if (regSpan > 1e-4)
					{
						double rel = std::fmod(startPos - regStart, regSpan);
						if (rel < 0.0) { rel += regSpan; }
						startPos = regStart + rel;
					}
				}
				g.samplePos = std::clamp(startPos, regStart, regUpper);

				const float rootHz = (sample.rootFreqHz > 10.0f && std::isfinite(sample.rootFreqHz))
					? sample.rootFreqHz : 261.6256f;
				const double srcSr = (sample.sampleRate > 1000.0 && std::isfinite(sample.sampleRate))
					? sample.sampleRate : sr;
				double step = std::clamp(
					(static_cast<double>(std::max(12.0f, freqHz)) / static_cast<double>(rootHz)) * (srcSr / sr),
					0.0625, 8.0);

				switch (mode)
				{
					case WaveForgeGranularMode::Shimmer:
						if (nextRand01() < 0.35f) { step *= 2.0; }
						break;
					case WaveForgeGranularMode::SubCloud:
						if (nextRand01() < 0.35f) { step *= 0.5; }
						break;
					case WaveForgeGranularMode::Reverse:
						if (nextRand01() < 0.55f) { step = -step; }
						break;
					case WaveForgeGranularMode::Chaos:
					{
						const float r = nextRand01();
						if (r < 0.25f) { step *= 2.0; }
						else if (r < 0.45f) { step *= 1.498307; }
						else if (r < 0.65f) { step *= 0.5; }
						if (nextRand01() < 0.50f) { step = -step; }
						break;
					}
					case WaveForgeGranularMode::Freeze:
					case WaveForgeGranularMode::Smooth:
					default:
						break;
				}
				if (mode != WaveForgeGranularMode::Freeze && pitchJitter > 0.001f)
				{
					const float jit = std::clamp(pitchJitter, 0.0f, 1.0f);
					step *= static_cast<double>(1.0f + (nextRand01() * 2.0f - 1.0f) * jit * 0.035f);
				}
				g.sampleStep = std::clamp(step, -16.0, 16.0);

				const float pan = (nextRand01() * 2.0f - 1.0f) * std::clamp(spread, 0.0f, 1.0f);
				g.panL = (pan > 0.0f) ? (1.0f - pan * 0.65f) : 1.0f;
				g.panR = (pan < 0.0f) ? (1.0f + pan * 0.65f) : 1.0f;
				g.gain = 1.0f;
			}
			spawnTimer += spawnInterval;
		}
		spawnTimer -= 1.0f;

		float sumL = 0.0f;
		float sumR = 0.0f;
		const float hannScale = static_cast<float>(kHannTableSize);
		const float edge01 = std::isfinite(grainEdge) ? std::clamp(grainEdge, 0.0f, 1.0f) : 0.0f;
		const float taper = 1.0f - edge01 * 0.96f; // 1.0 = Hann bell, 0.04 = 96% flat-top (2% cosine fade each side)
		const float halfTaper = 0.5f * taper;
		const float invTaper = 1.0f / taper;
		for (int i = 0; i < kMaxGrainsPerOsc; ++i)
		{
			Grain& g = pool[static_cast<size_t>(i)];
			if (!g.active) { continue; }

			// Continuous Tukey window lookup reusing m_hannTable (0% = Hann, 100% = flat-top plateau)
			const float ph = std::clamp(g.envPhase, 0.0f, 0.9999f);
			float win = 1.0f;
			if (ph < halfTaper)
			{
				const float hPos = std::clamp(ph * invTaper, 0.0f, 0.5f) * hannScale;
				const int hIdx = static_cast<int>(hPos);
				const float hFrac = hPos - static_cast<float>(hIdx);
				const float w0 = m_hannTable[static_cast<size_t>(hIdx)];
				const float w1 = m_hannTable[static_cast<size_t>(hIdx + 1)];
				win = w0 + (w1 - w0) * hFrac;
			}
			else if (ph > 1.0f - halfTaper)
			{
				const float hPos = std::clamp(0.5f + (ph - (1.0f - halfTaper)) * invTaper, 0.5f, 0.9999f) * hannScale;
				const int hIdx = static_cast<int>(hPos);
				const float hFrac = hPos - static_cast<float>(hIdx);
				const float w0 = m_hannTable[static_cast<size_t>(hIdx)];
				const float w1 = m_hannTable[static_cast<size_t>(hIdx + 1)];
				win = w0 + (w1 - w0) * hFrac;
			}
			win *= g.gain;

			// Keep sample position cleanly inside [regStart, regEnd) with C0-continuous ping-pong reflection
			const double sp = std::clamp(g.samplePos, regStart, regUpper);

			const size_t i0 = std::min(static_cast<size_t>(sp), len - 2);
			const float frac = static_cast<float>(sp - static_cast<double>(i0));
			const auto& f0 = sample.frames[i0];
			const auto& f1 = sample.frames[i0 + 1];
			const float sL = f0[0] + (f1[0] - f0[0]) * frac;
			const float sR = f0[1] + (f1[1] - f0[1]) * frac;

			sumL += sL * win * g.panL;
			sumR += sR * win * g.panR;

			g.samplePos += g.sampleStep;
			if (g.samplePos < regStart)
			{
				g.samplePos = 2.0 * regStart - g.samplePos;
				g.sampleStep = -g.sampleStep;
			}
			else if (g.samplePos >= regEnd)
			{
				g.samplePos = 2.0 * regEnd - g.samplePos;
				g.sampleStep = -g.sampleStep;
			}
			g.samplePos = std::clamp(g.samplePos, regStart, regUpper);

			g.envPhase += g.envInc;
			if (g.envPhase >= 1.0f) { g.active = false; }
		}

		const float norm = (1.0f / std::sqrt(std::max(1.0f, static_cast<float>(dens) * 0.55f))) * gainLin;
		outL = sumL * norm;
		outR = sumR * norm;
	}

	float renderPreviewSlice(
		SampleFrame* outBuf,
		int frames,
		double sr,
		const Params& p,
		float masterLin) noexcept LMMS_NONBLOCKING
	{
		const uint32_t reqSeq = m_previewReqSeq.load(std::memory_order_acquire);
		if (reqSeq != m_rtPreviewAckSeq.load(std::memory_order_relaxed))
		{
			m_rtPreviewAckSeq.store(reqSeq, std::memory_order_relaxed);
			const int reqSlot = m_previewReqSlot.load(std::memory_order_relaxed);
			if (reqSlot < 0)
			{
				m_rtPreviewActive = false;
				m_previewPlaying.store(false, std::memory_order_relaxed);
				m_previewPlayingSlot.store(-1, std::memory_order_relaxed);
				m_visPreviewPos.store(-1.0f, std::memory_order_relaxed);
				return 0.0f;
			}
			m_rtPreviewSlot = std::clamp(reqSlot, 0, 1);
			const WaveForgeGranularSample* src = (m_rtPreviewSlot == 0)
				? ((p.granularA && !p.granularA->frames.empty()) ? p.granularA : &m_defaultGranular)
				: ((p.granularB && !p.granularB->frames.empty()) ? p.granularB : &m_defaultGranular);
			if (!src || src->frames.size() < 2)
			{
				m_rtPreviewActive = false;
				m_previewPlaying.store(false, std::memory_order_relaxed);
				m_previewPlayingSlot.store(-1, std::memory_order_relaxed);
				m_visPreviewPos.store(-1.0f, std::memory_order_relaxed);
				return 0.0f;
			}
			double regStart = 0.0;
			double regEnd = static_cast<double>(src->frames.size() - 1);
			double regSpan = std::max(1.0, regEnd);
			sanitizeSampleRegion(
				src->frames.size(),
				(m_rtPreviewSlot == 0) ? p.oscASampleStart : p.oscBSampleStart,
				(m_rtPreviewSlot == 0) ? p.oscASampleEnd : p.oscBSampleEnd,
				regStart, regEnd, regSpan);
			m_rtPreviewActive = true;
			m_rtPreviewFramePos = regStart;
			m_rtPreviewAge = 0;
			m_previewPlaying.store(true, std::memory_order_relaxed);
			m_previewPlayingSlot.store(m_rtPreviewSlot, std::memory_order_relaxed);
		}

		if (!m_rtPreviewActive || frames <= 0) { return 0.0f; }

		const WaveForgeGranularSample* src = (m_rtPreviewSlot == 0)
			? ((p.granularA && !p.granularA->frames.empty()) ? p.granularA : &m_defaultGranular)
			: ((p.granularB && !p.granularB->frames.empty()) ? p.granularB : &m_defaultGranular);
		if (!src || src->frames.size() < 2)
		{
			m_rtPreviewActive = false;
			m_previewPlaying.store(false, std::memory_order_relaxed);
			m_previewPlayingSlot.store(-1, std::memory_order_relaxed);
			m_visPreviewPos.store(-1.0f, std::memory_order_relaxed);
			return 0.0f;
		}

		const double safeSr = std::max(8000.0, sr);
		const double maxIdx = static_cast<double>(src->frames.size() - 1);
		double regStart = 0.0;
		double regEnd = maxIdx;
		double regSpan = std::max(1.0, maxIdx);
		sanitizeSampleRegion(
			src->frames.size(),
			(m_rtPreviewSlot == 0) ? p.oscASampleStart : p.oscBSampleStart,
			(m_rtPreviewSlot == 0) ? p.oscASampleEnd : p.oscBSampleEnd,
			regStart, regEnd, regSpan);

		const float gainDb = (m_rtPreviewSlot == 0) ? p.oscASampleGainDb : p.oscBSampleGainDb;
		const bool isSmp = ((m_rtPreviewSlot == 0) ? p.oscAEngine : p.oscBEngine) == WaveForgeOscEngine::Sampler;
		const float baseSmpGain = (isSmp && std::isfinite(src->samplerGain) && src->samplerGain > 0.0f)
			? std::clamp(src->samplerGain, 0.1f, 6.0f)
			: 1.0f;
		const float oscLvl = std::clamp((m_rtPreviewSlot == 0) ? p.oscALevel : p.oscBLevel, 0.25f, 2.0f);
		const float gain = sampleGainDbToLinear(gainDb) * baseSmpGain * oscLvl * std::clamp(masterLin * 1.45f, 0.15f, 1.5f);

		const double srcSr = (src->sampleRate > 1000.0 && std::isfinite(src->sampleRate))
			? src->sampleRate : safeSr;
		const float rawPitchSemi = (m_rtPreviewSlot == 0) ? p.oscASamplePitch : p.oscBSamplePitch;
		const double pitchSemi = std::isfinite(rawPitchSemi) ? std::clamp(static_cast<double>(rawPitchSemi), -24.0, 24.0) : 0.0;
		const double step = std::clamp((srcSr / safeSr) * std::exp2(pitchSemi / 12.0), 0.03125, 16.0);
		const double fadeLen = std::min(regSpan * 0.25, std::max(32.0, 0.0035 * safeSr));
		const uint64_t attackFadeSamples = static_cast<uint64_t>(std::max(16.0, 0.003 * safeSr));
		const bool loop = m_previewLoop.load(std::memory_order_relaxed);

		if (m_rtPreviewFramePos < regStart) { m_rtPreviewFramePos = regStart; }

		float peak = 0.0f;
		for (int i = 0; i < frames; ++i)
		{
			if (m_rtPreviewFramePos >= regEnd)
			{
				if (loop)
				{
					m_rtPreviewFramePos = regStart + std::fmod(m_rtPreviewFramePos - regStart, regSpan);
					m_rtPreviewAge = 0;
				}
				else
				{
					m_rtPreviewActive = false;
					m_previewPlaying.store(false, std::memory_order_relaxed);
					m_previewPlayingSlot.store(-1, std::memory_order_relaxed);
					m_visPreviewPos.store(-1.0f, std::memory_order_relaxed);
					return peak;
				}
			}

			const SampleFrame s = sampleHermite(src->frames, m_rtPreviewFramePos);
			float env = (m_rtPreviewAge >= attackFadeSamples)
				? 1.0f
				: (static_cast<float>(m_rtPreviewAge) / static_cast<float>(attackFadeSamples));
			if (fadeLen > 1.0 && (regEnd - m_rtPreviewFramePos) < fadeLen)
			{
				const float tail = std::clamp(static_cast<float>((regEnd - m_rtPreviewFramePos) / fadeLen), 0.0f, 1.0f);
				env *= tail;
			}

			float outL = outBuf[i][0] + s[0] * gain * env;
			float outR = outBuf[i][1] + s[1] * gain * env;
			if (std::abs(outL) > 0.92f) { outL = 0.92f * fastTanh(outL * (1.0f / 0.92f)); }
			if (std::abs(outR) > 0.92f) { outR = 0.92f * fastTanh(outR * (1.0f / 0.92f)); }
			outBuf[i][0] = outL;
			outBuf[i][1] = outR;
			peak = std::max(peak, std::max(std::abs(outL), std::abs(outR)));

			m_rtPreviewFramePos += step;
			++m_rtPreviewAge;
		}

		m_visPreviewPos.store(
			std::clamp(static_cast<float>(m_rtPreviewFramePos / std::max(1.0, maxIdx)), 0.0f, 1.0f),
			std::memory_order_relaxed);
		return peak;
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
	std::array<HeldNote, kMaxVoices> m_heldStack{};
	int m_heldCount = 0;
	float m_lastPlayedFreqHz = 0.0f;
	WaveForgeVoiceMode m_voiceMode = WaveForgeVoiceMode::Poly;
	float m_glideMs = 0.0f;
	bool m_glideAlways = false;
	std::array<float, kMacroCount> m_smoothMacros{0.0f, 0.0f, 0.0f, 0.0f};
	float m_smoothPitchBend = 0.0f;
	float m_smoothModWheel = 0.0f;
	float m_smoothAftertouch = 0.0f;
	float m_smoothMasterLin = 0.42f;
	float m_smoothCutLog = 12.666f; // log2(6500)
	float m_smoothRes = 0.2f;
	bool m_smoothInit = false;
	WaveForgeFilterMode m_lastFilterMode = WaveForgeFilterMode::Lp24;

	std::array<float, kHannTableSize + 1> m_hannTable{};
	WaveForgeTransientSample m_defaultTransient{};
	WaveForgeGranularSample m_defaultGranular{};
	double m_seqPhase = 0.0;
	float m_seqCurveSmooth = 0.5f;
	bool m_seqCurveSmoothInit = false;
	std::array<float, 2> m_freeLfoPhase{0.0f, 0.25f};
	float m_phaseRandA = 0.85f;
	float m_phaseRandB = 0.85f;
	uint64_t m_voiceAgeCounter = 0;
	uint32_t m_rng = 0x7A41C39Du;
	int m_scopeWrite = 0;

	// Lock-free Sample Slice Preview / Audition state
	std::atomic<uint32_t> m_previewReqSeq{0};
	std::atomic<uint32_t> m_rtPreviewAckSeq{0};
	std::atomic<int> m_previewReqSlot{-1};
	std::atomic<bool> m_previewLoop{false};
	std::atomic<bool> m_previewPlaying{false};
	std::atomic<int> m_previewPlayingSlot{-1};
	std::atomic<float> m_visPreviewPos{-1.0f};
	bool m_rtPreviewActive = false;
	int m_rtPreviewSlot = 0;
	double m_rtPreviewFramePos = 0.0;
	uint64_t m_rtPreviewAge = 0;

	std::atomic<int> m_activeVoices{0};
	std::atomic<int> m_activeSeqStep{0};
	std::atomic<float> m_activeSeqPhaseNorm{0.0f};
	std::atomic<float> m_livePosA{0.2f};
	std::atomic<float> m_livePosB{0.5f};
	std::atomic<float> m_outputPeak{0.0f};
	std::array<std::atomic<float>, kScopeSize> m_scope{};
	std::array<std::atomic<float>, kVisGrains> m_visGrainPosA{};
	std::array<std::atomic<float>, kVisGrains> m_visGrainEnvA{};
	std::array<std::atomic<float>, kVisGrains> m_visGrainPosB{};
	std::array<std::atomic<float>, kVisGrains> m_visGrainEnvB{};
	std::atomic<float> m_visSamplerPosA{-1.0f};
	std::atomic<float> m_visSamplerPosB{-1.0f};
};

} // namespace lmms

#endif // OPENLOOPS_WAVEFORGE_DSP_H
