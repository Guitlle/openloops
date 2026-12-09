/*
 * AirwindowsReverbs.h - Authentic MIT-licensed Airwindows reverb algorithms
 *   (Galactic, kPlateA, ClearCoat) for ReverbSC multi-mode engine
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

#ifndef OPENLOOPS_AIRWINDOWS_REVERBS_H
#define OPENLOOPS_AIRWINDOWS_REVERBS_H

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <numbers>

namespace lmms::airwindows
{

//! Helper: Airwindows-style multi-rate cycle interpolation for 44.1k-tuned reverb matrices
inline void updateCycleInterpolation(
	int cycleEnd,
	double sampleL,
	double sampleR,
	std::array<double, 7>& lastRefL,
	std::array<double, 7>& lastRefR) noexcept
{
	if (cycleEnd == 4)
	{
		lastRefL[0] = lastRefL[4];
		lastRefL[2] = (lastRefL[0] + sampleL) * 0.5;
		lastRefL[1] = (lastRefL[0] + lastRefL[2]) * 0.5;
		lastRefL[3] = (lastRefL[2] + sampleL) * 0.5;
		lastRefL[4] = sampleL;

		lastRefR[0] = lastRefR[4];
		lastRefR[2] = (lastRefR[0] + sampleR) * 0.5;
		lastRefR[1] = (lastRefR[0] + lastRefR[2]) * 0.5;
		lastRefR[3] = (lastRefR[2] + sampleR) * 0.5;
		lastRefR[4] = sampleR;
	}
	else if (cycleEnd == 3)
	{
		lastRefL[0] = lastRefL[3];
		lastRefL[2] = (lastRefL[0] + lastRefL[0] + sampleL) / 3.0;
		lastRefL[1] = (lastRefL[0] + sampleL + sampleL) / 3.0;
		lastRefL[3] = sampleL;

		lastRefR[0] = lastRefR[3];
		lastRefR[2] = (lastRefR[0] + lastRefR[0] + sampleR) / 3.0;
		lastRefR[1] = (lastRefR[0] + sampleR + sampleR) / 3.0;
		lastRefR[3] = sampleR;
	}
	else if (cycleEnd == 2)
	{
		lastRefL[0] = lastRefL[2];
		lastRefL[1] = (lastRefL[0] + sampleL) * 0.5;
		lastRefL[2] = sampleL;

		lastRefR[0] = lastRefR[2];
		lastRefR[1] = (lastRefR[0] + sampleR) * 0.5;
		lastRefR[2] = sampleR;
	}
	else
	{
		lastRefL[0] = sampleL;
		lastRefR[0] = sampleR;
	}
}

//! ============================================================================
//! 1. Airwindows Galactic — Lush 12-delay Householder ambient/space reverb
//! ============================================================================
class GalacticReverb
{
public:
	GalacticReverb() { reset(44100.0); }

	void reset(double sampleRate) noexcept
	{
		m_sr = std::max(8000.0, sampleRate);
		aIL.fill(0.0); aJL.fill(0.0); aKL.fill(0.0); aLL.fill(0.0);
		aAL.fill(0.0); aBL.fill(0.0); aCL.fill(0.0); aDL.fill(0.0);
		aEL.fill(0.0); aFL.fill(0.0); aGL.fill(0.0); aHL.fill(0.0);
		aIR.fill(0.0); aJR.fill(0.0); aKR.fill(0.0); aLR.fill(0.0);
		aAR.fill(0.0); aBR.fill(0.0); aCR.fill(0.0); aDR.fill(0.0);
		aER.fill(0.0); aFR.fill(0.0); aGR.fill(0.0); aHR.fill(0.0);
		aML.fill(0.0); aMR.fill(0.0);
		lastRefL.fill(0.0); lastRefR.fill(0.0);
		iirAL = iirBL = iirAR = iirBR = 0.0;
		feedbackAL = feedbackBL = feedbackCL = feedbackDL = 0.0;
		feedbackAR = feedbackBR = feedbackCR = feedbackDR = 0.0;
		countA = countB = countC = countD = 0;
		countE = countF = countG = countH = 0;
		countI = countJ = countK = countL = 0;
		countM = 0;
		vibM = 3.0;
		oldfpd = 0.4294967295;
		cycle = 0;
		fpd = 17u;
	}

	inline void processSample(float inL, float inR, float sizeNorm, float colorHz, float& wetL, float& wetR) noexcept
	{
		const double overallscale = m_sr / 44100.0;
		const int cycleEnd = std::clamp(static_cast<int>(std::floor(overallscale)), 1, 4);
		if (cycle > cycleEnd - 1) { cycle = cycleEnd - 1; }

		const double sz = std::clamp(static_cast<double>(sizeNorm), 0.0, 1.0);
		// Map ReverbSC Size (0..1) -> Galactic Replace & Bigness
		const double replace = 1.0 - sz * 0.90;
		const double regen = 0.0625 + ((1.0 - replace) * 0.0625);
		const double attenuate = std::max(0.10, (1.0 - (regen / 0.125)) * 1.333);

		// Map ReverbSC Color (100..15000 Hz) -> Galactic Brightness (0.05..1.0)
		const double cHz = std::clamp(static_cast<double>(colorHz), 100.0, 15000.0);
		constexpr double kLogMin = 4.605170185988092;  // ln(100)
		constexpr double kLogSpan = 5.010635294096255; // ln(15000) - ln(100)
		const double brightness = std::clamp((std::log(cHz) - kLogMin) / kLogSpan, 0.05, 1.0);
		const double lowpass = std::clamp(std::pow(1.00001 - (1.0 - brightness), 2.0) / std::sqrt(overallscale), 0.002, 1.0);

		const double bigness = 0.25 + 0.75 * sz;
		const double sizeScale = (bigness * 1.77) + 0.1;
		constexpr double drift = 0.000018;

		const int delayI = std::clamp(static_cast<int>(3407.0 * sizeScale), 1, static_cast<int>(aIL.size()) - 2);
		const int delayJ = std::clamp(static_cast<int>(1823.0 * sizeScale), 1, static_cast<int>(aJL.size()) - 2);
		const int delayK = std::clamp(static_cast<int>(859.0 * sizeScale), 1, static_cast<int>(aKL.size()) - 2);
		const int delayL = std::clamp(static_cast<int>(331.0 * sizeScale), 1, static_cast<int>(aLL.size()) - 2);
		const int delayA = std::clamp(static_cast<int>(4801.0 * sizeScale), 1, static_cast<int>(aAL.size()) - 2);
		const int delayB = std::clamp(static_cast<int>(2909.0 * sizeScale), 1, static_cast<int>(aBL.size()) - 2);
		const int delayC = std::clamp(static_cast<int>(1153.0 * sizeScale), 1, static_cast<int>(aCL.size()) - 2);
		const int delayD = std::clamp(static_cast<int>(461.0 * sizeScale), 1, static_cast<int>(aDL.size()) - 2);
		const int delayE = std::clamp(static_cast<int>(7607.0 * sizeScale), 1, static_cast<int>(aEL.size()) - 2);
		const int delayF = std::clamp(static_cast<int>(4217.0 * sizeScale), 1, static_cast<int>(aFL.size()) - 2);
		const int delayG = std::clamp(static_cast<int>(2269.0 * sizeScale), 1, static_cast<int>(aGL.size()) - 2);
		const int delayH = std::clamp(static_cast<int>(1597.0 * sizeScale), 1, static_cast<int>(aHL.size()) - 2);
		constexpr int delayM = 256;

		double inputSampleL = static_cast<double>(inL);
		double inputSampleR = static_cast<double>(inR);
		if (std::abs(inputSampleL) < 1.18e-23) { inputSampleL = 0.0; }
		if (std::abs(inputSampleR) < 1.18e-23) { inputSampleR = 0.0; }

		vibM += (oldfpd * drift);
		if (vibM > (std::numbers::pi * 2.0))
		{
			vibM -= (std::numbers::pi * 2.0);
			fpd ^= fpd << 13; fpd ^= fpd >> 17; fpd ^= fpd << 5;
			oldfpd = 0.4294967295 + (static_cast<double>(fpd) * 0.0000000000618);
		}

		aML[static_cast<size_t>(countM)] = inputSampleL * attenuate;
		aMR[static_cast<size_t>(countM)] = inputSampleR * attenuate;
		if (++countM > delayM) { countM = 0; }

		constexpr int modM = delayM + 1;
		const double offsetML = (std::sin(vibM) + 1.0) * 127.0;
		const double offsetMR = (std::sin(vibM + std::numbers::pi * 0.5) + 1.0) * 127.0;
		const int iML = static_cast<int>(std::floor(offsetML));
		const int iMR = static_cast<int>(std::floor(offsetMR));
		const double fML = offsetML - static_cast<double>(iML);
		const double fMR = offsetMR - static_cast<double>(iMR);
		const int idxML0 = (countM + iML) % modM;
		const int idxML1 = (idxML0 + 1) % modM;
		const int idxMR0 = (countM + iMR) % modM;
		const int idxMR1 = (idxMR0 + 1) % modM;

		inputSampleL = aML[static_cast<size_t>(idxML0)] * (1.0 - fML) + aML[static_cast<size_t>(idxML1)] * fML;
		inputSampleR = aMR[static_cast<size_t>(idxMR0)] * (1.0 - fMR) + aMR[static_cast<size_t>(idxMR1)] * fMR;

		iirAL = (iirAL * (1.0 - lowpass)) + (inputSampleL * lowpass);
		iirAR = (iirAR * (1.0 - lowpass)) + (inputSampleR * lowpass);
		inputSampleL = iirAL;
		inputSampleR = iirAR;

		if (++cycle >= cycleEnd)
		{
			aIL[static_cast<size_t>(countI)] = inputSampleL + (feedbackAR * regen);
			aJL[static_cast<size_t>(countJ)] = inputSampleL + (feedbackBR * regen);
			aKL[static_cast<size_t>(countK)] = inputSampleL + (feedbackCR * regen);
			aLL[static_cast<size_t>(countL)] = inputSampleL + (feedbackDR * regen);
			aIR[static_cast<size_t>(countI)] = inputSampleR + (feedbackAL * regen);
			aJR[static_cast<size_t>(countJ)] = inputSampleR + (feedbackBL * regen);
			aKR[static_cast<size_t>(countK)] = inputSampleR + (feedbackCL * regen);
			aLR[static_cast<size_t>(countL)] = inputSampleR + (feedbackDL * regen);

			if (++countI > delayI) { countI = 0; }
			if (++countJ > delayJ) { countJ = 0; }
			if (++countK > delayK) { countK = 0; }
			if (++countL > delayL) { countL = 0; }

			const double outIL = aIL[static_cast<size_t>(countI)];
			const double outJL = aJL[static_cast<size_t>(countJ)];
			const double outKL = aKL[static_cast<size_t>(countK)];
			const double outLL = aLL[static_cast<size_t>(countL)];
			const double outIR = aIR[static_cast<size_t>(countI)];
			const double outJR = aJR[static_cast<size_t>(countJ)];
			const double outKR = aKR[static_cast<size_t>(countK)];
			const double outLR = aLR[static_cast<size_t>(countL)];

			aAL[static_cast<size_t>(countA)] = (outIL - (outJL + outKL + outLL));
			aBL[static_cast<size_t>(countB)] = (outJL - (outIL + outKL + outLL));
			aCL[static_cast<size_t>(countC)] = (outKL - (outIL + outJL + outLL));
			aDL[static_cast<size_t>(countD)] = (outLL - (outIL + outJL + outKL));
			aAR[static_cast<size_t>(countA)] = (outIR - (outJR + outKR + outLR));
			aBR[static_cast<size_t>(countB)] = (outJR - (outIR + outKR + outLR));
			aCR[static_cast<size_t>(countC)] = (outKR - (outIR + outJR + outLR));
			aDR[static_cast<size_t>(countD)] = (outLR - (outIR + outJR + outKR));

			if (++countA > delayA) { countA = 0; }
			if (++countB > delayB) { countB = 0; }
			if (++countC > delayC) { countC = 0; }
			if (++countD > delayD) { countD = 0; }

			const double outAL = aAL[static_cast<size_t>(countA)];
			const double outBL = aBL[static_cast<size_t>(countB)];
			const double outCL = aCL[static_cast<size_t>(countC)];
			const double outDL = aDL[static_cast<size_t>(countD)];
			const double outAR = aAR[static_cast<size_t>(countA)];
			const double outBR = aBR[static_cast<size_t>(countB)];
			const double outCR = aCR[static_cast<size_t>(countC)];
			const double outDR = aDR[static_cast<size_t>(countD)];

			aEL[static_cast<size_t>(countE)] = (outAL - (outBL + outCL + outDL));
			aFL[static_cast<size_t>(countF)] = (outBL - (outAL + outCL + outDL));
			aGL[static_cast<size_t>(countG)] = (outCL - (outAL + outBL + outDL));
			aHL[static_cast<size_t>(countH)] = (outDL - (outAL + outBL + outCL));
			aER[static_cast<size_t>(countE)] = (outAR - (outBR + outCR + outDR));
			aFR[static_cast<size_t>(countF)] = (outBR - (outAR + outCR + outDR));
			aGR[static_cast<size_t>(countG)] = (outCR - (outAR + outBR + outDR));
			aHR[static_cast<size_t>(countH)] = (outDR - (outAR + outBR + outCR));

			if (++countE > delayE) { countE = 0; }
			if (++countF > delayF) { countF = 0; }
			if (++countG > delayG) { countG = 0; }
			if (++countH > delayH) { countH = 0; }

			const double outEL = aEL[static_cast<size_t>(countE)];
			const double outFL = aFL[static_cast<size_t>(countF)];
			const double outGL = aGL[static_cast<size_t>(countG)];
			const double outHL = aHL[static_cast<size_t>(countH)];
			const double outER = aER[static_cast<size_t>(countE)];
			const double outFR = aFR[static_cast<size_t>(countF)];
			const double outGR = aGR[static_cast<size_t>(countG)];
			const double outHR = aHR[static_cast<size_t>(countH)];

			feedbackAL = (outEL - (outFL + outGL + outHL));
			feedbackBL = (outFL - (outEL + outGL + outHL));
			feedbackCL = (outGL - (outEL + outFL + outHL));
			feedbackDL = (outHL - (outEL + outFL + outGL));
			feedbackAR = (outER - (outFR + outGR + outHR));
			feedbackBR = (outFR - (outER + outGR + outHR));
			feedbackCR = (outGR - (outER + outFR + outHR));
			feedbackDR = (outHR - (outER + outFR + outGR));

			const double sumL = (outEL + outFL + outGL + outHL) * 0.125;
			const double sumR = (outER + outFR + outGR + outHR) * 0.125;
			updateCycleInterpolation(cycleEnd, sumL, sumR, lastRefL, lastRefR);
			cycle = 0;
		}

		inputSampleL = lastRefL[static_cast<size_t>(cycle)];
		inputSampleR = lastRefR[static_cast<size_t>(cycle)];

		iirBL = (iirBL * (1.0 - lowpass)) + (inputSampleL * lowpass);
		iirBR = (iirBR * (1.0 - lowpass)) + (inputSampleR * lowpass);

		wetL = static_cast<float>(std::clamp(iirBL, -4.0, 4.0));
		wetR = static_cast<float>(std::clamp(iirBR, -4.0, 4.0));
	}

private:
	double m_sr = 44100.0;
	double iirAL = 0.0, iirBL = 0.0, iirAR = 0.0, iirBR = 0.0;
	std::array<double, 6480> aIL{}, aIR{};
	std::array<double, 3660> aJL{}, aJR{};
	std::array<double, 1720> aKL{}, aKR{};
	std::array<double, 680> aLL{}, aLR{};
	std::array<double, 9700> aAL{}, aAR{};
	std::array<double, 6000> aBL{}, aBR{};
	std::array<double, 2320> aCL{}, aCR{};
	std::array<double, 940> aDL{}, aDR{};
	std::array<double, 15220> aEL{}, aER{};
	std::array<double, 8460> aFL{}, aFR{};
	std::array<double, 4540> aGL{}, aGR{};
	std::array<double, 3200> aHL{}, aHR{};
	std::array<double, 3111> aML{}, aMR{};
	double feedbackAL = 0.0, feedbackBL = 0.0, feedbackCL = 0.0, feedbackDL = 0.0;
	double feedbackAR = 0.0, feedbackBR = 0.0, feedbackCR = 0.0, feedbackDR = 0.0;
	std::array<double, 7> lastRefL{}, lastRefR{};
	int countA = 0, countB = 0, countC = 0, countD = 0;
	int countE = 0, countF = 0, countG = 0, countH = 0;
	int countI = 0, countJ = 0, countK = 0, countL = 0;
	int countM = 0;
	double vibM = 3.0;
	double oldfpd = 0.4294967295;
	int cycle = 0;
	uint32_t fpd = 17u;
};

//! ============================================================================
//! 2. Airwindows kPlateA — Vintage EMT-style 5x5 Householder studio plate reverb
//! ============================================================================
class KPlateAReverb
{
public:
	KPlateAReverb() { reset(44100.0); }

	void reset(double sampleRate) noexcept
	{
		m_sr = std::max(8000.0, sampleRate);
		eAL.fill(0.0); eBL.fill(0.0); eCL.fill(0.0); eDL.fill(0.0); eEL.fill(0.0);
		eFL.fill(0.0); eGL.fill(0.0); eHL.fill(0.0); eIL.fill(0.0);
		eAR.fill(0.0); eBR.fill(0.0); eCR.fill(0.0); eDR.fill(0.0); eER.fill(0.0);
		eFR.fill(0.0); eGR.fill(0.0); eHR.fill(0.0); eIR.fill(0.0);

		aAL.fill(0.0); aBL.fill(0.0); aCL.fill(0.0); aDL.fill(0.0); aEL.fill(0.0);
		aFL.fill(0.0); aGL.fill(0.0); aHL.fill(0.0); aIL.fill(0.0); aJL.fill(0.0);
		aKL.fill(0.0); aLL.fill(0.0); aML.fill(0.0); aNL.fill(0.0); aOL.fill(0.0);
		aPL.fill(0.0); aQL.fill(0.0); aRL.fill(0.0); aSL.fill(0.0); aTL.fill(0.0);
		aUL.fill(0.0); aVL.fill(0.0); aWL.fill(0.0); aXL.fill(0.0); aYL.fill(0.0);

		aAR.fill(0.0); aBR.fill(0.0); aCR.fill(0.0); aDR.fill(0.0); aER.fill(0.0);
		aFR.fill(0.0); aGR.fill(0.0); aHR.fill(0.0); aIR.fill(0.0); aJR.fill(0.0);
		aKR.fill(0.0); aLR.fill(0.0); aMR.fill(0.0); aNR.fill(0.0); aOR.fill(0.0);
		aPR.fill(0.0); aQR.fill(0.0); aRR.fill(0.0); aSR.fill(0.0); aTR.fill(0.0);
		aUR.fill(0.0); aVR.fill(0.0); aWR.fill(0.0); aXR.fill(0.0); aYR.fill(0.0);

		lastRefL.fill(0.0); lastRefR.fill(0.0);

		earlyAL = earlyAR = earlyBL = earlyBR = earlyCL = earlyCR = 0;
		earlyDL = earlyDR = earlyEL = earlyER = earlyFL = earlyFR = 0;
		earlyGL = earlyGR = earlyHL = earlyHR = earlyIL = earlyIR = 0;

		countAL = countBL = countCL = countDL = countEL = 0;
		countFL = countGL = countHL = countIL = countJL = 0;
		countKL = countLL = countML = countNL = countOL = 0;
		countPL = countQL = countRL = countSL = countTL = 0;
		countUL = countVL = countWL = countXL = countYL = 0;

		countAR = countBR = countCR = countDR = countER = 0;
		countFR = countGR = countHR = countIR = countJR = 0;
		countKR = countLR = countMR = countNR = countOR = 0;
		countPR = countQR = countRR = countSR = countTR = 0;
		countUR = countVR = countWR = countXR = countYR = 0;

		feedbackAL = feedbackBL = feedbackCL = feedbackDL = feedbackEL = 0.0;
		feedbackER = feedbackJR = feedbackOR = feedbackTR = feedbackYR = 0.0;
		iirAL = iirBL = iirAR = iirBR = 0.0;
		prevInAL = prevInAR = prevInBL = prevInBR = 0.0;
		prevMulchAL = prevMulchAR = prevMulchBL = prevMulchBR = 0.0;
		prevMulchCL = prevMulchCR = prevMulchDL = prevMulchDR = 0.0;
		prevMulchEL = prevMulchER = prevOutAL = prevOutAR = 0.0;
		toneL = toneR = 0.0;
		gainIn = 1.0;
		gainOutL = 1.0;
		gainOutR = 1.0;
		cycle = 0;

		updateFixedBiquads();
	}

	inline void processSample(float inL, float inR, float sizeNorm, float colorHz, float& wetL, float& wetR) noexcept
	{
		const double overallscale = m_sr / 44100.0;
		const int cycleEnd = std::clamp(static_cast<int>(std::floor(overallscale)), 1, 4);
		if (cycle > cycleEnd - 1) { cycle = cycleEnd - 1; }
		const double downRate = m_sr / static_cast<double>(cycleEnd);

		const double sz = std::clamp(static_cast<double>(sizeNorm), 0.0, 1.0);
		double regen = (sz * 0.415) + 0.16;
		regen = (regen * 0.0001) + 0.00024;
		const double iirAmount = (0.14 * 1000.0) / std::max(8000.0, downRate);

		double inputSampleL = static_cast<double>(inL);
		double inputSampleR = static_cast<double>(inR);
		if (std::abs(inputSampleL) < 1.18e-23) { inputSampleL = 0.0; }
		if (std::abs(inputSampleR) < 1.18e-23) { inputSampleR = 0.0; }

		if (++cycle >= cycleEnd)
		{
			double outSample = (inputSampleL + prevInAL) * 0.5;
			prevInAL = inputSampleL; inputSampleL = outSample;
			outSample = (inputSampleR + prevInAR) * 0.5;
			prevInAR = inputSampleR; inputSampleR = outSample;

			iirAL = (iirAL * (1.0 - iirAmount)) + (inputSampleL * iirAmount);
			inputSampleL -= iirAL;
			iirAR = (iirAR * (1.0 - iirAmount)) + (inputSampleR * iirAmount);
			inputSampleR -= iirAR;

			inputSampleL *= 0.5;
			inputSampleR *= 0.5;
			gainIn = std::clamp(gainIn, 0.0078125, 1.0);
			inputSampleL *= gainIn;
			inputSampleR *= gainIn;
			const double sL4 = inputSampleL * inputSampleL * inputSampleL * inputSampleL;
			const double sR4 = inputSampleR * inputSampleR * inputSampleR * inputSampleR;
			gainIn += std::sin((std::abs(inputSampleL * 4.0) > 1.0) ? 4.0 : std::abs(inputSampleL * 4.0)) * sL4;
			gainIn += std::sin((std::abs(inputSampleR * 4.0) > 1.0) ? 4.0 : std::abs(inputSampleR * 4.0)) * sR4;

			// BigFastSin overdrive stage
			inputSampleL = std::clamp(inputSampleL, -1.4137166941154, 1.4137166941154);
			inputSampleL = (inputSampleL > 0.0)
				? (inputSampleL * 0.5) * (2.8274333882308 - inputSampleL)
				: -(inputSampleL * -0.5) * (2.8274333882308 + inputSampleL);
			inputSampleR = std::clamp(inputSampleR, -1.4137166941154, 1.4137166941154);
			inputSampleR = (inputSampleR > 0.0)
				? (inputSampleR * 0.5) * (2.8274333882308 - inputSampleR)
				: -(inputSampleR * -0.5) * (2.8274333882308 + inputSampleR);

			iirBL = (iirBL * (1.0 - iirAmount)) + (inputSampleL * iirAmount);
			inputSampleL -= iirBL;
			iirBR = (iirBR * (1.0 - iirAmount)) + (inputSampleR * iirAmount);
			inputSampleR -= iirBR;

			outSample = (inputSampleL + prevInBL) * 0.5;
			prevInBL = inputSampleL; inputSampleL = outSample;
			outSample = (inputSampleR + prevInBR) * 0.5;
			prevInBR = inputSampleR; inputSampleR = outSample;

			// 9-stage early-reflection allpass diffuser
			auto apStep = [](double in, auto& buf, int& idx, int len) noexcept -> double
			{
				const int nextIdx = (idx + 1 > len) ? 0 : (idx + 1);
				double oe = in - (buf[static_cast<size_t>(nextIdx)] * 0.5);
				buf[static_cast<size_t>(idx)] = oe;
				oe *= 0.5;
				if (++idx > len) { idx = 0; }
				oe += buf[static_cast<size_t>(idx)];
				return oe;
			};

			const double oeAL = apStep(inputSampleL, eAL, earlyAL, kEarlyA);
			const double oeBL = apStep(inputSampleL, eBL, earlyBL, kEarlyB);
			const double oeCL = apStep(inputSampleL, eCL, earlyCL, kEarlyC);
			const double oeCR = apStep(inputSampleR, eCR, earlyCR, kEarlyC);
			const double oeFR = apStep(inputSampleR, eFR, earlyFR, kEarlyF);
			const double oeIR = apStep(inputSampleR, eIR, earlyIR, kEarlyI);

			const double oeDL = apStep((oeBL + oeCL) - oeAL, eDL, earlyDL, kEarlyD);
			const double oeEL = apStep((oeAL + oeCL) - oeBL, eEL, earlyEL, kEarlyE);
			const double oeFL = apStep((oeAL + oeBL) - oeCL, eFL, earlyFL, kEarlyF);
			const double oeBR = apStep((oeFR + oeIR) - oeCR, eBR, earlyBR, kEarlyB);
			const double oeER = apStep((oeCR + oeIR) - oeFR, eER, earlyER, kEarlyE);
			const double oeHR = apStep((oeCR + oeFR) - oeIR, eHR, earlyHR, kEarlyH);

			const double oeGL = apStep((oeEL + oeFL) - oeDL, eGL, earlyGL, kEarlyG);
			const double oeHL = apStep((oeDL + oeFL) - oeEL, eHL, earlyHL, kEarlyH);
			const double oeIL = apStep((oeDL + oeEL) - oeFL, eIL, earlyIL, kEarlyI);
			const double oeAR = apStep((oeER + oeHR) - oeBR, eAR, earlyAR, kEarlyA);
			const double oeDR = apStep((oeBR + oeHR) - oeER, eDR, earlyDR, kEarlyD);
			const double oeGR = apStep((oeBR + oeER) - oeHR, eGR, earlyGR, kEarlyG);

			inputSampleL = (oeGL + oeHL + oeIL) * 0.25;
			inputSampleR = (oeAR + oeDR + oeGR) * 0.25;

			// 5x5 Householder plate matrix
			auto stepLine = [](auto& buf, int& idx, int len, double val) noexcept -> double
			{
				buf[static_cast<size_t>(idx)] = val;
				if (++idx > len) { idx = 0; }
				return buf[static_cast<size_t>(idx)];
			};

			double outAL = stepLine(aAL, countAL, kDelayA, inputSampleL + (feedbackAL * regen));
			double outBL = stepLine(aBL, countBL, kDelayB, inputSampleL + (feedbackBL * regen));
			const double outCL = stepLine(aCL, countCL, kDelayC, inputSampleL + (feedbackCL * regen));
			const double outDL = stepLine(aDL, countDL, kDelayD, inputSampleL + (feedbackDL * regen));
			const double outEL = stepLine(aEL, countEL, kDelayE, inputSampleL + (feedbackEL * regen));

			double outER = stepLine(aER, countER, kDelayE, inputSampleR + (feedbackER * regen));
			double outJR = stepLine(aJR, countJR, kDelayJ, inputSampleR + (feedbackJR * regen));
			const double outOR = stepLine(aOR, countOR, kDelayO, inputSampleR + (feedbackOR * regen));
			const double outTR = stepLine(aTR, countTR, kDelayT, inputSampleR + (feedbackTR * regen));
			const double outYR = stepLine(aYR, countYR, kDelayY, inputSampleR + (feedbackYR * regen));

			outAL = fixA.processL(outAL);
			outER = fixA.processR(outER);
			outSample = (outBL + prevMulchAL) * 0.5; prevMulchAL = outBL; outBL = outSample;
			outSample = (outJR + prevMulchAR) * 0.5; prevMulchAR = outJR; outJR = outSample;

			double outFL = stepLine(aFL, countFL, kDelayF, (outAL * 3.0) - ((outBL + outCL + outDL + outEL) * 2.0));
			double outGL = stepLine(aGL, countGL, kDelayG, (outBL * 3.0) - ((outAL + outCL + outDL + outEL) * 2.0));
			const double outHL = stepLine(aHL, countHL, kDelayH, (outCL * 3.0) - ((outAL + outBL + outDL + outEL) * 2.0));
			const double outIL = stepLine(aIL, countIL, kDelayI, (outDL * 3.0) - ((outAL + outBL + outCL + outEL) * 2.0));
			const double outJL = stepLine(aJL, countJL, kDelayJ, (outEL * 3.0) - ((outAL + outBL + outCL + outDL) * 2.0));

			double outDR = stepLine(aDR, countDR, kDelayD, (outER * 3.0) - ((outJR + outOR + outTR + outYR) * 2.0));
			double outIR = stepLine(aIR, countIR, kDelayI, (outJR * 3.0) - ((outER + outOR + outTR + outYR) * 2.0));
			const double outNR = stepLine(aNR, countNR, kDelayN, (outOR * 3.0) - ((outER + outJR + outTR + outYR) * 2.0));
			const double outSR = stepLine(aSR, countSR, kDelayS, (outTR * 3.0) - ((outER + outJR + outOR + outYR) * 2.0));
			const double outXR = stepLine(aXR, countXR, kDelayX, (outYR * 3.0) - ((outER + outJR + outOR + outTR) * 2.0));

			outFL = fixB.processL(outFL);
			outDR = fixB.processR(outDR);
			outSample = (outGL + prevMulchBL) * 0.5; prevMulchBL = outGL; outGL = outSample;
			outSample = (outIR + prevMulchBR) * 0.5; prevMulchBR = outIR; outIR = outSample;

			double outKL = stepLine(aKL, countKL, kDelayK, (outFL * 3.0) - ((outGL + outHL + outIL + outJL) * 2.0));
			double outLL = stepLine(aLL, countLL, kDelayL, (outGL * 3.0) - ((outFL + outHL + outIL + outJL) * 2.0));
			const double outML = stepLine(aML, countML, kDelayM, (outHL * 3.0) - ((outFL + outGL + outIL + outJL) * 2.0));
			const double outNL = stepLine(aNL, countNL, kDelayN, (outIL * 3.0) - ((outFL + outGL + outHL + outJL) * 2.0));
			const double outOL = stepLine(aOL, countOL, kDelayO, (outJL * 3.0) - ((outFL + outGL + outHL + outIL) * 2.0));

			double outCR = stepLine(aCR, countCR, kDelayC, (outDR * 3.0) - ((outIR + outNR + outSR + outXR) * 2.0));
			double outHR = stepLine(aHR, countHR, kDelayH, (outIR * 3.0) - ((outDR + outNR + outSR + outXR) * 2.0));
			const double outMR = stepLine(aMR, countMR, kDelayM, (outNR * 3.0) - ((outDR + outIR + outSR + outXR) * 2.0));
			const double outRR = stepLine(aRR, countRR, kDelayR, (outSR * 3.0) - ((outDR + outIR + outNR + outXR) * 2.0));
			const double outWR = stepLine(aWR, countWR, kDelayW, (outXR * 3.0) - ((outDR + outIR + outNR + outSR) * 2.0));

			outKL = fixC.processL(outKL);
			outCR = fixC.processR(outCR);
			outSample = (outLL + prevMulchCL) * 0.5; prevMulchCL = outLL; outLL = outSample;
			outSample = (outHR + prevMulchCR) * 0.5; prevMulchCR = outHR; outHR = outSample;

			double outPL = stepLine(aPL, countPL, kDelayP, (outKL * 3.0) - ((outLL + outML + outNL + outOL) * 2.0));
			double outQL = stepLine(aQL, countQL, kDelayQ, (outLL * 3.0) - ((outKL + outML + outNL + outOL) * 2.0));
			const double outRL = stepLine(aRL, countRL, kDelayR, (outML * 3.0) - ((outKL + outLL + outNL + outOL) * 2.0));
			const double outSL = stepLine(aSL, countSL, kDelayS, (outNL * 3.0) - ((outKL + outLL + outML + outOL) * 2.0));
			const double outTL = stepLine(aTL, countTL, kDelayT, (outOL * 3.0) - ((outKL + outLL + outML + outNL) * 2.0));

			double outBR = stepLine(aBR, countBR, kDelayB, (outCR * 3.0) - ((outHR + outMR + outRR + outWR) * 2.0));
			double outGR = stepLine(aGR, countGR, kDelayG, (outHR * 3.0) - ((outCR + outMR + outRR + outWR) * 2.0));
			const double outLR = stepLine(aLR, countLR, kDelayL, (outMR * 3.0) - ((outCR + outHR + outRR + outWR) * 2.0));
			const double outQR = stepLine(aQR, countQR, kDelayQ, (outRR * 3.0) - ((outCR + outHR + outMR + outWR) * 2.0));
			const double outVR = stepLine(aVR, countVR, kDelayV, (outWR * 3.0) - ((outCR + outHR + outMR + outRR) * 2.0));

			outPL = fixD.processL(outPL);
			outBR = fixD.processR(outBR);
			outSample = (outQL + prevMulchDL) * 0.5; prevMulchDL = outQL; outQL = outSample;
			outSample = (outGR + prevMulchDR) * 0.5; prevMulchDR = outGR; outGR = outSample;

			const double outUL = stepLine(aUL, countUL, kDelayU, (outPL * 3.0) - ((outQL + outRL + outSL + outTL) * 2.0));
			double outVL = stepLine(aVL, countVL, kDelayV, (outQL * 3.0) - ((outPL + outRL + outSL + outTL) * 2.0));
			const double outWL = stepLine(aWL, countWL, kDelayW, (outRL * 3.0) - ((outPL + outQL + outSL + outTL) * 2.0));
			const double outXL = stepLine(aXL, countXL, kDelayX, (outSL * 3.0) - ((outPL + outQL + outRL + outTL) * 2.0));
			const double outYL = stepLine(aYL, countYL, kDelayY, (outTL * 3.0) - ((outPL + outQL + outRL + outSL) * 2.0));

			const double outAR = stepLine(aAR, countAR, kDelayA, (outBR * 3.0) - ((outGR + outLR + outQR + outVR) * 2.0));
			double outFR = stepLine(aFR, countFR, kDelayF, (outGR * 3.0) - ((outBR + outLR + outQR + outVR) * 2.0));
			const double outKR = stepLine(aKR, countKR, kDelayK, (outLR * 3.0) - ((outBR + outGR + outQR + outVR) * 2.0));
			const double outPR = stepLine(aPR, countPR, kDelayP, (outQR * 3.0) - ((outBR + outGR + outLR + outVR) * 2.0));
			const double outUR = stepLine(aUR, countUR, kDelayU, (outVR * 3.0) - ((outBR + outGR + outLR + outQR) * 2.0));

			outSample = (outVL + prevMulchEL) * 0.5; prevMulchEL = outVL; outVL = outSample;
			outSample = (outFR + prevMulchER) * 0.5; prevMulchER = outFR; outFR = outSample;

			feedbackER = ((outUL * 3.0) - ((outVL + outWL + outXL + outYL) * 2.0));
			feedbackAL = ((outAR * 3.0) - ((outFR + outKR + outPR + outUR) * 2.0));
			feedbackJR = ((outVL * 3.0) - ((outUL + outWL + outXL + outYL) * 2.0));
			feedbackBL = ((outFR * 3.0) - ((outAR + outKR + outPR + outUR) * 2.0));
			feedbackOR = ((outWL * 3.0) - ((outUL + outVL + outXL + outYL) * 2.0));
			feedbackCL = ((outKR * 3.0) - ((outAR + outFR + outPR + outUR) * 2.0));
			feedbackDL = ((outXL * 3.0) - ((outUL + outVL + outWL + outYL) * 2.0));
			feedbackTR = ((outPR * 3.0) - ((outAR + outFR + outKR + outUR) * 2.0));
			feedbackEL = ((outYL * 3.0) - ((outUL + outVL + outWL + outXL) * 2.0));
			feedbackYR = ((outUR * 3.0) - ((outAR + outFR + outKR + outPR) * 2.0));

			inputSampleL = (outUL + outVL + outWL + outXL + outYL) * 0.0016;
			inputSampleR = (outAR + outFR + outKR + outPR + outUR) * 0.0016;

			inputSampleL *= 0.5;
			inputSampleR *= 0.5;
			gainOutL = std::clamp(gainOutL, 0.0078125, 1.0);
			gainOutR = std::clamp(gainOutR, 0.0078125, 1.0);
			inputSampleL *= gainOutL;
			inputSampleR *= gainOutR;
			const double oL4 = inputSampleL * inputSampleL * inputSampleL * inputSampleL;
			const double oR4 = inputSampleR * inputSampleR * inputSampleR * inputSampleR;
			gainOutL += std::sin((std::abs(inputSampleL * 4.0) > 1.0) ? 4.0 : std::abs(inputSampleL * 4.0)) * oL4;
			gainOutR += std::sin((std::abs(inputSampleR * 4.0) > 1.0) ? 4.0 : std::abs(inputSampleR * 4.0)) * oR4;
			inputSampleL *= 2.0;
			inputSampleR *= 2.0;

			outSample = (inputSampleL + prevOutAL) * 0.5; prevOutAL = inputSampleL; inputSampleL = outSample;
			outSample = (inputSampleR + prevOutAR) * 0.5; prevOutAR = inputSampleR; inputSampleR = outSample;

			updateCycleInterpolation(cycleEnd, inputSampleL, inputSampleR, lastRefL, lastRefR);
			cycle = 0;
		}

		inputSampleL = lastRefL[static_cast<size_t>(cycle)];
		inputSampleR = lastRefR[static_cast<size_t>(cycle)];

		// BigFastArcSin output warmth stage
		inputSampleL = std::clamp(inputSampleL, -2.8, 2.8);
		inputSampleR = std::clamp(inputSampleR, -2.8, 2.8);
		inputSampleL = (inputSampleL > 0.0)
			? (inputSampleL * 2.0) / (2.8274333882308 - inputSampleL)
			: -(inputSampleL * -2.0) / (2.8274333882308 + inputSampleL);
		inputSampleR = (inputSampleR > 0.0)
			? (inputSampleR * 2.0) / (2.8274333882308 - inputSampleR)
			: -(inputSampleR * -2.0) / (2.8274333882308 + inputSampleR);

		// Smooth 1-pole tone damping mapped to ReverbSC Color knob
		const double cHz = std::clamp(static_cast<double>(colorHz), 100.0, 15000.0);
		if (cHz < 14900.0)
		{
			const double lp = 1.0 - std::exp(-2.0 * std::numbers::pi * cHz / m_sr);
			toneL += lp * (inputSampleL - toneL);
			toneR += lp * (inputSampleR - toneR);
			inputSampleL = toneL;
			inputSampleR = toneR;
		}

		wetL = static_cast<float>(std::clamp(inputSampleL, -4.0, 4.0));
		wetR = static_cast<float>(std::clamp(inputSampleR, -4.0, 4.0));
	}

private:
	struct StereoBiquad
	{
		double a0 = 1.0, a1 = 0.0, a2 = 0.0, b1 = 0.0, b2 = 0.0;
		double sL1 = 0.0, sL2 = 0.0, sR1 = 0.0, sR2 = 0.0;

		void setBandpass(double freqNorm, double reso) noexcept
		{
			const double f = std::clamp(freqNorm, 1e-5, 0.45);
			const double K = std::tan(std::numbers::pi * f);
			const double norm = 1.0 / (1.0 + K / reso + K * K);
			a0 = (K / reso) * norm;
			a1 = 0.0;
			a2 = -a0;
			b1 = 2.0 * (K * K - 1.0) * norm;
			b2 = (1.0 - K / reso + K * K) * norm;
			sL1 = sL2 = sR1 = sR2 = 0.0;
		}

		inline double processL(double in) noexcept
		{
			const double out = (in * a0) + sL1;
			sL1 = (in * a1) - (out * b1) + sL2;
			sL2 = (in * a2) - (out * b2);
			return out;
		}

		inline double processR(double in) noexcept
		{
			const double out = (in * a0) + sR1;
			sR1 = (in * a1) - (out * b1) + sR2;
			sR2 = (in * a2) - (out * b2);
			return out;
		}
	};

	void updateFixedBiquads() noexcept
	{
		const int cycleEnd = std::clamp(static_cast<int>(std::floor(m_sr / 44100.0)), 1, 4);
		const double downRate = m_sr / static_cast<double>(cycleEnd);
		const double fA = 46.0 / downRate;
		const double fD = 22.0 / downRate;
		const double fB = (fA + fA + fD) / 3.0;
		const double fC = (fA + fD + fD) / 3.0;
		fixA.setBandpass(fA, 0.0061504);
		fixB.setBandpass(fB, 0.0045802);
		fixC.setBandpass(fC, 0.0030101);
		fixD.setBandpass(fD, 0.00144);
	}

	static constexpr int kEarlyA = 61, kEarlyB = 499, kEarlyC = 107, kEarlyD = 127;
	static constexpr int kEarlyE = 607, kEarlyF = 313, kEarlyG = 563, kEarlyH = 47, kEarlyI = 409;

	static constexpr int kDelayA = 631, kDelayB = 281, kDelayC = 97, kDelayD = 709, kDelayE = 307;
	static constexpr int kDelayF = 149, kDelayG = 313, kDelayH = 37, kDelayI = 659, kDelayJ = 701;
	static constexpr int kDelayK = 13, kDelayL = 733, kDelayM = 773, kDelayN = 23, kDelayO = 61;
	static constexpr int kDelayP = 787, kDelayQ = 83, kDelayR = 691, kDelayS = 5, kDelayT = 587;
	static constexpr int kDelayU = 829, kDelayV = 449, kDelayW = 53, kDelayX = 503, kDelayY = 181;

	double m_sr = 44100.0;
	StereoBiquad fixA, fixB, fixC, fixD;

	std::array<double, kEarlyA + 5> eAL{}, eAR{};
	std::array<double, kEarlyB + 5> eBL{}, eBR{};
	std::array<double, kEarlyC + 5> eCL{}, eCR{};
	std::array<double, kEarlyD + 5> eDL{}, eDR{};
	std::array<double, kEarlyE + 5> eEL{}, eER{};
	std::array<double, kEarlyF + 5> eFL{}, eFR{};
	std::array<double, kEarlyG + 5> eGL{}, eGR{};
	std::array<double, kEarlyH + 5> eHL{}, eHR{};
	std::array<double, kEarlyI + 5> eIL{}, eIR{};

	int earlyAL = 0, earlyAR = 0, earlyBL = 0, earlyBR = 0, earlyCL = 0, earlyCR = 0;
	int earlyDL = 0, earlyDR = 0, earlyEL = 0, earlyER = 0, earlyFL = 0, earlyFR = 0;
	int earlyGL = 0, earlyGR = 0, earlyHL = 0, earlyHR = 0, earlyIL = 0, earlyIR = 0;

	std::array<double, kDelayA + 5> aAL{}, aAR{};
	std::array<double, kDelayB + 5> aBL{}, aBR{};
	std::array<double, kDelayC + 5> aCL{}, aCR{};
	std::array<double, kDelayD + 5> aDL{}, aDR{};
	std::array<double, kDelayE + 5> aEL{}, aER{};
	std::array<double, kDelayF + 5> aFL{}, aFR{};
	std::array<double, kDelayG + 5> aGL{}, aGR{};
	std::array<double, kDelayH + 5> aHL{}, aHR{};
	std::array<double, kDelayI + 5> aIL{}, aIR{};
	std::array<double, kDelayJ + 5> aJL{}, aJR{};
	std::array<double, kDelayK + 5> aKL{}, aKR{};
	std::array<double, kDelayL + 5> aLL{}, aLR{};
	std::array<double, kDelayM + 5> aML{}, aMR{};
	std::array<double, kDelayN + 5> aNL{}, aNR{};
	std::array<double, kDelayO + 5> aOL{}, aOR{};
	std::array<double, kDelayP + 5> aPL{}, aPR{};
	std::array<double, kDelayQ + 5> aQL{}, aQR{};
	std::array<double, kDelayR + 5> aRL{}, aRR{};
	std::array<double, kDelayS + 5> aSL{}, aSR{};
	std::array<double, kDelayT + 5> aTL{}, aTR{};
	std::array<double, kDelayU + 5> aUL{}, aUR{};
	std::array<double, kDelayV + 5> aVL{}, aVR{};
	std::array<double, kDelayW + 5> aWL{}, aWR{};
	std::array<double, kDelayX + 5> aXL{}, aXR{};
	std::array<double, kDelayY + 5> aYL{}, aYR{};

	int countAL = 0, countBL = 0, countCL = 0, countDL = 0, countEL = 0;
	int countFL = 0, countGL = 0, countHL = 0, countIL = 0, countJL = 0;
	int countKL = 0, countLL = 0, countML = 0, countNL = 0, countOL = 0;
	int countPL = 0, countQL = 0, countRL = 0, countSL = 0, countTL = 0;
	int countUL = 0, countVL = 0, countWL = 0, countXL = 0, countYL = 0;

	int countAR = 0, countBR = 0, countCR = 0, countDR = 0, countER = 0;
	int countFR = 0, countGR = 0, countHR = 0, countIR = 0, countJR = 0;
	int countKR = 0, countLR = 0, countMR = 0, countNR = 0, countOR = 0;
	int countPR = 0, countQR = 0, countRR = 0, countSR = 0, countTR = 0;
	int countUR = 0, countVR = 0, countWR = 0, countXR = 0, countYR = 0;

	double feedbackAL = 0.0, feedbackBL = 0.0, feedbackCL = 0.0, feedbackDL = 0.0, feedbackEL = 0.0;
	double feedbackER = 0.0, feedbackJR = 0.0, feedbackOR = 0.0, feedbackTR = 0.0, feedbackYR = 0.0;
	double iirAL = 0.0, iirBL = 0.0, iirAR = 0.0, iirBR = 0.0;
	double prevInAL = 0.0, prevInAR = 0.0, prevInBL = 0.0, prevInBR = 0.0;
	double prevMulchAL = 0.0, prevMulchAR = 0.0, prevMulchBL = 0.0, prevMulchBR = 0.0;
	double prevMulchCL = 0.0, prevMulchCR = 0.0, prevMulchDL = 0.0, prevMulchDR = 0.0;
	double prevMulchEL = 0.0, prevMulchER = 0.0, prevOutAL = 0.0, prevOutAR = 0.0;
	double toneL = 0.0, toneR = 0.0;
	double gainIn = 1.0, gainOutL = 1.0, gainOutR = 1.0;
	std::array<double, 7> lastRefL{}, lastRefR{};
	int cycle = 0;
};

//! ============================================================================
//! 3. Airwindows ClearCoat — Clean 4x4 Householder studio room/ambience reverb
//! ============================================================================
class ClearCoatReverb
{
public:
	ClearCoatReverb() { reset(44100.0); }

	void reset(double sampleRate) noexcept
	{
		m_sr = std::max(8000.0, sampleRate);
		aAL.fill(0.0); aBL.fill(0.0); aCL.fill(0.0); aDL.fill(0.0);
		aEL.fill(0.0); aFL.fill(0.0); aGL.fill(0.0); aHL.fill(0.0);
		aIL.fill(0.0); aJL.fill(0.0); aKL.fill(0.0); aLL.fill(0.0);
		aML.fill(0.0); aNL.fill(0.0); aOL.fill(0.0); aPL.fill(0.0);

		aAR.fill(0.0); aBR.fill(0.0); aCR.fill(0.0); aDR.fill(0.0);
		aER.fill(0.0); aFR.fill(0.0); aGR.fill(0.0); aHR.fill(0.0);
		aIR.fill(0.0); aJR.fill(0.0); aKR.fill(0.0); aLR.fill(0.0);
		aMR.fill(0.0); aNR.fill(0.0); aOR.fill(0.0); aPR.fill(0.0);

		lastRefL.fill(0.0); lastRefR.fill(0.0);

		countAL = countBL = countCL = countDL = countEL = countFL = countGL = countHL = 0;
		countIL = countJL = countKL = countLL = countML = countNL = countOL = countPL = 0;
		countAR = countBR = countCR = countDR = countER = countFR = countGR = countHR = 0;
		countIR = countJR = countKR = countLR = countMR = countNR = countOR = countPR = 0;

		feedbackAL = feedbackBL = feedbackCL = feedbackDL = 0.0;
		feedbackDR = feedbackHR = feedbackLR = feedbackPR = 0.0;
		prevMulchAL = prevMulchAR = 0.0;
		subAL = subAR = subBL = subBR = subCL = subCR = subDL = subDR = 0.0;
		tailL = tailR = toneL = toneR = 0.0;
		cycle = 0;
	}

	inline void processSample(float inL, float inR, float sizeNorm, float colorHz, float& wetL, float& wetR) noexcept
	{
		const double overallscale = m_sr / 44100.0;
		const int cycleEnd = std::clamp(static_cast<int>(std::floor(overallscale)), 1, 4);
		if (cycle > cycleEnd - 1) { cycle = cycleEnd - 1; }

		// Smooth click-free decay control centered around ClearCoat's 0.0416667 sweet spot (strictly < 0.0625)
		const double sz = std::clamp(static_cast<double>(sizeNorm), 0.0, 1.0);
		const double fb = 0.015 + sz * 0.044;
		const double subRate = 0.001 / overallscale;

		double inputSampleL = static_cast<double>(inL);
		double inputSampleR = static_cast<double>(inR);
		if (std::abs(inputSampleL) < 1.18e-23) { inputSampleL = 0.0; }
		if (std::abs(inputSampleR) < 1.18e-23) { inputSampleR = 0.0; }

		if (++cycle >= cycleEnd)
		{
			auto stepLine = [](auto& buf, int& idx, int len, double val) noexcept -> double
			{
				buf[static_cast<size_t>(idx)] = val;
				if (++idx > len) { idx = 0; }
				return buf[static_cast<size_t>(idx)];
			};

			const double outAL = stepLine(aAL, countAL, kShortA, inputSampleL + (feedbackAL * fb));
			const double outBL = stepLine(aBL, countBL, kShortB, inputSampleL + (feedbackBL * fb));
			const double outCL = stepLine(aCL, countCL, kShortC, inputSampleL + (feedbackCL * fb));
			const double outDL = stepLine(aDL, countDL, kShortD, inputSampleL + (feedbackDL * fb));

			const double outDR = stepLine(aDR, countDR, kShortD, inputSampleR + (feedbackDR * fb));
			const double outHR = stepLine(aHR, countHR, kShortH, inputSampleR + (feedbackHR * fb));
			const double outLR = stepLine(aLR, countLR, kShortL, inputSampleR + (feedbackLR * fb));
			const double outPR = stepLine(aPR, countPR, kShortP, inputSampleR + (feedbackPR * fb));

			const double outEL = stepLine(aEL, countEL, kShortE, outAL - (outBL + outCL + outDL));
			const double outFL = stepLine(aFL, countFL, kShortF, outBL - (outAL + outCL + outDL));
			const double outGL = stepLine(aGL, countGL, kShortG, outCL - (outAL + outBL + outDL));
			const double outHL = stepLine(aHL, countHL, kShortH, outDL - (outAL + outBL + outCL));

			const double outCR = stepLine(aCR, countCR, kShortC, outDR - (outHR + outLR + outPR));
			const double outGR = stepLine(aGR, countGR, kShortG, outHR - (outDR + outLR + outPR));
			const double outKR = stepLine(aKR, countKR, kShortK, outLR - (outDR + outHR + outPR));
			const double outOR = stepLine(aOR, countOR, kShortO, outPR - (outDR + outHR + outLR));

			const double outIL = stepLine(aIL, countIL, kShortI, outEL - (outFL + outGL + outHL));
			const double outJL = stepLine(aJL, countJL, kShortJ, outFL - (outEL + outGL + outHL));
			const double outKL = stepLine(aKL, countKL, kShortK, outGL - (outEL + outFL + outHL));
			const double outLL = stepLine(aLL, countLL, kShortL, outHL - (outEL + outFL + outGL));

			const double outBR = stepLine(aBR, countBR, kShortB, outCR - (outGR + outKR + outOR));
			const double outFR = stepLine(aFR, countFR, kShortF, outGR - (outCR + outKR + outOR));
			const double outJR = stepLine(aJR, countJR, kShortJ, outKR - (outCR + outGR + outOR));
			const double outNR = stepLine(aNR, countNR, kShortN, outOR - (outCR + outGR + outKR));

			double outML = stepLine(aML, countML, kShortM, outIL - (outJL + outKL + outLL));
			const double outNL = stepLine(aNL, countNL, kShortN, outJL - (outIL + outKL + outLL));
			const double outOL = stepLine(aOL, countOL, kShortO, outKL - (outIL + outJL + outLL));
			const double outPL = stepLine(aPL, countPL, kShortP, outLL - (outIL + outJL + outKL));

			double outAR = stepLine(aAR, countAR, kShortA, outBR - (outFR + outJR + outNR));
			const double outER = stepLine(aER, countER, kShortE, outFR - (outBR + outJR + outNR));
			const double outIR = stepLine(aIR, countIR, kShortI, outJR - (outBR + outFR + outNR));
			const double outMR = stepLine(aMR, countMR, kShortM, outNR - (outBR + outFR + outJR));

			double outSample = (outML * 3.0 + prevMulchAL) * 0.25;
			prevMulchAL = outML; outML = outSample;
			outSample = (outAR * 3.0 + prevMulchAR) * 0.25;
			prevMulchAR = outAR; outAR = outSample;

			feedbackAL = outML - (outNL + outOL + outPL);
			feedbackDR = outAR - (outER + outIR + outMR);
			feedbackBL = outNL - (outML + outOL + outPL);
			feedbackHR = outER - (outAR + outIR + outMR);
			feedbackCL = outOL - (outML + outNL + outPL);
			feedbackLR = outIR - (outAR + outER + outMR);
			feedbackDL = outPL - (outML + outNL + outOL);
			feedbackPR = outMR - (outAR + outER + outIR);

			const double sumL = std::clamp((outML + outNL + outOL + outPL) * 0.125, -1.0, 1.0);
			const double sumR = std::clamp((outAR + outER + outIR + outMR) * 0.125, -1.0, 1.0);
			updateCycleInterpolation(cycleEnd, sumL, sumR, lastRefL, lastRefR);
			cycle = 0;
		}

		inputSampleL = lastRefL[static_cast<size_t>(cycle)];
		inputSampleR = lastRefR[static_cast<size_t>(cycle)];

		// Airwindows SubTight low-end tightening stage
		double subSampleL = inputSampleL * subRate;
		double subSampleR = inputSampleR * subRate;
		auto subStage = [](double& s, double& state) noexcept
		{
			const double scale = 0.5 + std::abs(s * 0.5);
			s = state + (std::sin(state - s) * scale);
			state = s * scale;
		};
		subStage(subSampleL, subAL); subStage(subSampleR, subAR);
		subStage(subSampleL, subBL); subStage(subSampleR, subBR);
		subStage(subSampleL, subCL); subStage(subSampleR, subCR);
		subStage(subSampleL, subDL); subStage(subSampleR, subDR);
		subSampleL = std::clamp(subSampleL, -0.25, 0.25);
		subSampleR = std::clamp(subSampleR, -0.25, 0.25);
		inputSampleL -= subSampleL * 16.0;
		inputSampleR -= subSampleR * 16.0;

		if (cycleEnd > 1)
		{
			const double outL = (inputSampleL + tailL) * 0.5; tailL = inputSampleL; inputSampleL = outL;
			const double outR = (inputSampleR + tailR) * 0.5; tailR = inputSampleR; inputSampleR = outR;
		}

		// Smooth 1-pole tone damping mapped to ReverbSC Color knob
		const double cHz = std::clamp(static_cast<double>(colorHz), 100.0, 15000.0);
		if (cHz < 14900.0)
		{
			const double lp = 1.0 - std::exp(-2.0 * std::numbers::pi * cHz / m_sr);
			toneL += lp * (inputSampleL - toneL);
			toneR += lp * (inputSampleR - toneR);
			inputSampleL = toneL;
			inputSampleR = toneR;
		}

		wetL = static_cast<float>(std::clamp(inputSampleL, -4.0, 4.0));
		wetR = static_cast<float>(std::clamp(inputSampleR, -4.0, 4.0));
	}

private:
	// ClearCoat Short643 geometry (14 to 132 ms, 643 seat studio hall, scarcity 1 in 193432)
	static constexpr int kShortA = 218, kShortB = 1058, kShortC = 862, kShortD = 505;
	static constexpr int kShortE = 297, kShortF = 580, kShortG = 532, kShortH = 1387;
	static constexpr int kShortI = 120, kShortJ = 576, kShortK = 1409, kShortL = 473;
	static constexpr int kShortM = 11, kShortN = 1991, kShortO = 76, kShortP = 685;

	double m_sr = 44100.0;

	std::array<double, kShortA + 5> aAL{}, aAR{};
	std::array<double, kShortB + 5> aBL{}, aBR{};
	std::array<double, kShortC + 5> aCL{}, aCR{};
	std::array<double, kShortD + 5> aDL{}, aDR{};
	std::array<double, kShortE + 5> aEL{}, aER{};
	std::array<double, kShortF + 5> aFL{}, aFR{};
	std::array<double, kShortG + 5> aGL{}, aGR{};
	std::array<double, kShortH + 5> aHL{}, aHR{};
	std::array<double, kShortI + 5> aIL{}, aIR{};
	std::array<double, kShortJ + 5> aJL{}, aJR{};
	std::array<double, kShortK + 5> aKL{}, aKR{};
	std::array<double, kShortL + 5> aLL{}, aLR{};
	std::array<double, kShortM + 5> aML{}, aMR{};
	std::array<double, kShortN + 5> aNL{}, aNR{};
	std::array<double, kShortO + 5> aOL{}, aOR{};
	std::array<double, kShortP + 5> aPL{}, aPR{};

	int countAL = 0, countBL = 0, countCL = 0, countDL = 0, countEL = 0, countFL = 0, countGL = 0, countHL = 0;
	int countIL = 0, countJL = 0, countKL = 0, countLL = 0, countML = 0, countNL = 0, countOL = 0, countPL = 0;
	int countAR = 0, countBR = 0, countCR = 0, countDR = 0, countER = 0, countFR = 0, countGR = 0, countHR = 0;
	int countIR = 0, countJR = 0, countKR = 0, countLR = 0, countMR = 0, countNR = 0, countOR = 0, countPR = 0;

	double feedbackAL = 0.0, feedbackBL = 0.0, feedbackCL = 0.0, feedbackDL = 0.0;
	double feedbackDR = 0.0, feedbackHR = 0.0, feedbackLR = 0.0, feedbackPR = 0.0;
	double prevMulchAL = 0.0, prevMulchAR = 0.0;
	double subAL = 0.0, subAR = 0.0, subBL = 0.0, subBR = 0.0;
	double subCL = 0.0, subCR = 0.0, subDL = 0.0, subDR = 0.0;
	double tailL = 0.0, tailR = 0.0, toneL = 0.0, toneR = 0.0;
	std::array<double, 7> lastRefL{}, lastRefR{};
	int cycle = 0;
};

} // namespace lmms::airwindows

#endif // OPENLOOPS_AIRWINDOWS_REVERBS_H
