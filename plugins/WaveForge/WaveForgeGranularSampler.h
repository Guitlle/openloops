/*
 * WaveForgeGranularSampler.h - Linear/Loop/Scrub Sampler, Time-Domain Granular Cloud,
 *                              64-Partial Spectral Granular (SpecCloud/SpecHarm/SpecBlur),
 *                              and RT Sample Slice Audition implementations for WaveForgeDsp
 *
 * Copyright (c) 2026 OpenLoops Studio Contributors
 */

#ifndef OPENLOOPS_WAVEFORGE_GRANULAR_SAMPLER_H
#define OPENLOOPS_WAVEFORGE_GRANULAR_SAMPLER_H

namespace lmms
{

inline void WaveForgeDsp::renderSamplerOsc(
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

inline void WaveForgeDsp::renderSpectralGranularOsc(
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

inline void WaveForgeDsp::renderGranularOsc(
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

inline float WaveForgeDsp::renderPreviewSlice(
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

} // namespace lmms

#endif // OPENLOOPS_WAVEFORGE_GRANULAR_SAMPLER_H
