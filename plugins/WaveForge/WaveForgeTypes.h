/*
 * WaveForgeTypes.h - Core enums, spectral parameters & wavetable/granular sample structs for WaveForge
 *
 * Copyright (c) 2026 OpenLoops Studio Contributors
 */

#ifndef OPENLOOPS_WAVEFORGE_TYPES_H
#define OPENLOOPS_WAVEFORGE_TYPES_H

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

} // namespace lmms

#endif // OPENLOOPS_WAVEFORGE_TYPES_H
