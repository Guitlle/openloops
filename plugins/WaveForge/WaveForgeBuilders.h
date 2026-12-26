/*
 * WaveForgeBuilders.h - Off-RT FFT/Mipmap Wavetable Builder, STFT Spectral Frame Analyzer,
 *                       Microtonal/Scala Tuning Builder, and Breakpoint Wave-Sequencer Curve
 *
 * Copyright (c) 2026 OpenLoops Studio Contributors
 */

#ifndef OPENLOOPS_WAVEFORGE_BUILDERS_H
#define OPENLOOPS_WAVEFORGE_BUILDERS_H

#include "WaveForgeTypes.h"

namespace lmms
{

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

} // namespace lmms

#endif // OPENLOOPS_WAVEFORGE_BUILDERS_H
