/*
 * AirwindowsClippers.h - Authentic MIT-licensed Airwindows saturation & clipping DSP
 *   (PurestDrive, Mackity, ClipOnly2)
 *
 * Original algorithms Copyright (c) 2016-2026 Chris Johnson (Airwindows)
 * Source: https://github.com/airwindows/airwindows
 *
 * MIT License:
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in all
 * copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 */

#ifndef OPENLOOPS_AIRWINDOWS_CLIPPERS_H
#define OPENLOOPS_AIRWINDOWS_CLIPPERS_H

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

namespace lmms::airwindows
{

//! Per-channel stateful DSP for Airwindows PurestDrive, Mackity, and ClipOnly2.
//! Zero heap allocations; safe to run inside oversampled RT audio loops.
struct ClipperChannelState
{
	// PurestDrive state
	double pdPrevSin = 0.0;

	// Mackity state (2x DF1 biquad lowpass + 2x 1-pole coupling HPF)
	double mackIirA = 0.0;
	double mackIirB = 0.0;
	double mackX1A = 0.0, mackX2A = 0.0, mackY1A = 0.0, mackY2A = 0.0;
	double mackX1B = 0.0, mackX2B = 0.0, mackY1B = 0.0, mackY2B = 0.0;
	double mackCachedSr = 0.0;
	double mackIirAmtA = 0.001860867;
	double mackIirAmtB = 0.000287496;
	double mackB0A = 1.0, mackB1A = 0.0, mackB2A = 0.0, mackA1A = 0.0, mackA2A = 0.0;
	double mackB0B = 1.0, mackB1B = 0.0, mackB2B = 0.0, mackA1B = 0.0, mackA2B = 0.0;

	// ClipOnly2 state
	double coLastSample = 0.0;
	bool coWasPosClip = false;
	bool coWasNegClip = false;
	std::array<double, 17> coIntermediate{};

	void reset() noexcept
	{
		pdPrevSin = 0.0;
		mackIirA = mackIirB = 0.0;
		mackX1A = mackX2A = mackY1A = mackY2A = 0.0;
		mackX1B = mackX2B = mackY1B = mackY2B = 0.0;
		coLastSample = 0.0;
		coWasPosClip = false;
		coWasNegClip = false;
		coIntermediate.fill(0.0);
	}

	void updateMackityCoeffs(double effectiveSr) noexcept
	{
		const double sr = std::max(8000.0, effectiveSr);
		if (std::abs(sr - mackCachedSr) < 1.0) { return; }
		mackCachedSr = sr;

		const double overallscale = sr / 44100.0;
		mackIirAmtA = std::clamp(0.001860867 / overallscale, 1e-6, 0.25);
		mackIirAmtB = std::clamp(0.000287496 / overallscale, 1e-6, 0.25);

		const double fc = std::min(19160.0 / sr, 0.47);
		constexpr double kQA = 0.431684981684982;
		constexpr double kQB = 1.1582298;

		const double K = std::tan(std::numbers::pi * fc);
		const double k2 = K * K;

		const double normA = 1.0 / (1.0 + K / kQA + k2);
		mackB0A = k2 * normA;
		mackB1A = 2.0 * mackB0A;
		mackB2A = mackB0A;
		mackA1A = 2.0 * (k2 - 1.0) * normA;
		mackA2A = (1.0 - K / kQA + k2) * normA;

		const double normB = 1.0 / (1.0 + K / kQB + k2);
		mackB0B = k2 * normB;
		mackB1B = 2.0 * mackB0B;
		mackB2B = mackB0B;
		mackA1B = 2.0 * (k2 - 1.0) * normB;
		mackA2B = (1.0 - K / kQB + k2) * normB;
	}

	//! Airwindows PurestDrive (normalized to ceiling = 1.0).
	inline float processPurestDrive(float u, float knee) noexcept
	{
		constexpr double kHalfPi = std::numbers::pi * 0.5;
		const double dry = std::clamp(static_cast<double>(u), -kHalfPi, kHalfPi);
		const double intensity = 0.25 + 0.75 * static_cast<double>(std::clamp(knee, 0.0f, 1.0f));
		const double shaped = std::sin(dry);
		const double apply = (std::abs(pdPrevSin + shaped) * 0.5) * intensity;
		const double out = (dry * (1.0 - apply)) + (shaped * apply);
		pdPrevSin = shaped;
		return static_cast<float>(std::clamp(out, -1.0, 1.0));
	}

	//! Airwindows Mackity console overdrive (normalized to ceiling = 1.0).
	inline float processMackity(float u, float knee, double effectiveSr) noexcept
	{
		updateMackityCoeffs(effectiveSr);

		double s = static_cast<double>(u);
		if (std::abs(mackIirA) < 1.18e-37) { mackIirA = 0.0; }
		mackIirA = (mackIirA * (1.0 - mackIirAmtA)) + (s * mackIirAmtA);
		s -= mackIirA;

		// Knee shapes console input trim sensitivity (0.85x..2.0x)
		const double trim = 0.85 + 1.15 * static_cast<double>(std::clamp(knee, 0.0f, 1.0f));
		s *= trim;

		// Pre-clip console lowpass (19.16 kHz, Q=0.4317)
		const double outA = mackB0A * s + mackB1A * mackX1A + mackB2A * mackX2A
			- mackA1A * mackY1A - mackA2A * mackY2A;
		mackX2A = mackX1A; mackX1A = s;
		mackY2A = mackY1A; mackY1A = outA;
		s = outA;

		// Quintic console soft-clipper stage: u - 0.1768 * u^5
		s = std::clamp(s, -1.0, 1.0);
		const double s2 = s * s;
		s -= (s2 * s2 * s) * 0.1768;

		// Post-clip console lowpass (19.16 kHz, Q=1.1582)
		const double outB = mackB0B * s + mackB1B * mackX1B + mackB2B * mackX2B
			- mackA1B * mackY1B - mackA2B * mackY2B;
		mackX2B = mackX1B; mackX1B = s;
		mackY2B = mackY1B; mackY1B = outB;
		s = outB;

		if (std::abs(mackIirB) < 1.18e-37) { mackIirB = 0.0; }
		mackIirB = (mackIirB * (1.0 - mackIirAmtB)) + (s * mackIirAmtB);
		s -= mackIirB;

		// Restore unity peak level after 0.1768 quintic headroom (1 / 0.8232 ~= 1.2148)
		return static_cast<float>(std::clamp(s * 1.18, -1.0, 1.0));
	}

	//! Airwindows ClipOnly2 slew-smoothing mastering clipper (normalized to ceiling = 1.0).
	inline float processClipOnly2(float u, double effectiveSr) noexcept
	{
		const int spacing = std::clamp(
			static_cast<int>(std::floor(std::max(8000.0, effectiveSr) / 44100.0)),
			1, 16);

		double s = std::clamp(static_cast<double>(u), -4.0, 4.0);
		if (coWasPosClip)
		{
			if (s < coLastSample) { coLastSample = 0.7058208 + (s * 0.2609148); }
			else { coLastSample = 0.2491717 + (coLastSample * 0.7390851); }
		}
		coWasPosClip = false;
		if (s > 0.9549925859)
		{
			coWasPosClip = true;
			s = 0.7058208 + (coLastSample * 0.2609148);
		}

		if (coWasNegClip)
		{
			if (s > coLastSample) { coLastSample = -0.7058208 + (s * 0.2609148); }
			else { coLastSample = -0.2491717 + (coLastSample * 0.7390851); }
		}
		coWasNegClip = false;
		if (s < -0.9549925859)
		{
			coWasNegClip = true;
			s = -0.7058208 + (coLastSample * 0.2609148);
		}

		coIntermediate[static_cast<size_t>(spacing)] = s;
		const double out = coLastSample;
		for (int x = spacing; x > 0; --x)
		{
			coIntermediate[static_cast<size_t>(x - 1)] = coIntermediate[static_cast<size_t>(x)];
		}
		coLastSample = coIntermediate[0];

		return static_cast<float>(std::clamp(out, -1.0, 1.0));
	}
};

} // namespace lmms::airwindows

#endif // OPENLOOPS_AIRWINDOWS_CLIPPERS_H
