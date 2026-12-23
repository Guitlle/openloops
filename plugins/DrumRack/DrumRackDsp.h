/*
 * DrumRackDsp.h - RT-safe 128-pad (8-bank) polyphonic drum sampler DSP engine
 *                 with per-pad start/end slice trim, reverse, gate mode,
 *                 attack/decay envelope, bipolar LP/HP SVF filter, and choke groups.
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

#ifndef LMMS_DRUMRACK_DSP_H
#define LMMS_DRUMRACK_DSP_H

#include "SampleFrame.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace lmms
{

class DrumRackDsp
{
public:
	static constexpr int kPadsPerBank = 16;
	static constexpr int kNumBanks = 8;
	static constexpr int kNumPads = kPadsPerBank * kNumBanks;
	static constexpr int kMaxVoices = 32;
	static constexpr int kMaxChokeGroups = 4;

	struct PadParams
	{
		float gain = 1.0f;           // Linear amplitude gain (0..2)
		float pan = 0.0f;            // -1 (left) .. +1 (right)
		float pitchSemitones = 0.0f; // -24 .. +24 semitones
		float attackMs = 0.0f;       // 0 .. 500 ms linear attack
		float decayMs = 5000.0f;     // 20 .. 5000 ms (>= 4950 ms = full sample)
		float filterTilt = 0.0f;     // -1 (LP) .. 0 (Off) .. +1 (HP)
		float startNorm = 0.0f;      // 0.0 .. 0.99 slice start
		float endNorm = 1.0f;        // 0.01 .. 1.0 slice end
		int chokeGroup = 0;          // 0 = Off, 1..4 = Choke group
		bool reverse = false;        // Reverse playback within [startNorm, endNorm]
		bool gateMode = false;       // Stop on note release (with 5 ms de-click fade)
		bool muted = false;
	};

	struct SampleView
	{
		const SampleFrame* data = nullptr;
		size_t numFrames = 0;
		float sampleRate = 44100.0f;
	};

	DrumRackDsp()
	{
		reset();
	}

	void reset()
	{
		for (auto& v : m_voices)
		{
			v = Voice{};
		}
		m_triggerCounter = 0;
		for (auto& a : m_padActivity)
		{
			a.store(0.0f, std::memory_order_relaxed);
		}
	}

	void triggerPad(
		int padIndex,
		float velocity,
		float notePan,
		int delayFrames,
		const SampleView& sample,
		const PadParams& params,
		float hostSampleRate)
	{
		if (padIndex < 0 || padIndex >= kNumPads) { return; }
		if (params.muted) { return; }

		const float vel = std::clamp(velocity, 0.0f, 2.0f);
		if (vel <= 0.0f) { return; }

		const float sr = std::max(8000.0f, hostSampleRate);
		const int offset = std::max(0, delayFrames);

		// Choke any active voices in the same choke group
		if (params.chokeGroup > 0 && params.chokeGroup <= kMaxChokeGroups)
		{
			const float chokeStep = 1.0f / std::max(1.0f, 0.003f * sr); // 3 ms de-click fade
			for (auto& v : m_voices)
			{
				if (v.active && !v.choking && v.chokeGroup == params.chokeGroup)
				{
					v.choking = true;
					v.chokeDelayFrames = offset;
					v.chokeStep = chokeStep;
				}
			}
		}

		// Record pad flash meter for UI
		const float prev = m_padActivity[static_cast<size_t>(padIndex)].load(std::memory_order_relaxed);
		const float flash = std::clamp(vel, 0.0f, 1.0f);
		if (flash > prev)
		{
			m_padActivity[static_cast<size_t>(padIndex)].store(flash, std::memory_order_relaxed);
		}

		if (!sample.data || sample.numFrames == 0) { return; }

		// Allocate free voice, or steal oldest choking voice, or steal oldest voice
		Voice* slot = nullptr;
		for (auto& v : m_voices)
		{
			if (!v.active)
			{
				slot = &v;
				break;
			}
		}
		if (!slot)
		{
			uint64_t oldestAge = UINT64_MAX;
			for (auto& v : m_voices)
			{
				if (v.choking && v.age < oldestAge)
				{
					oldestAge = v.age;
					slot = &v;
				}
			}
		}
		if (!slot)
		{
			uint64_t oldestAge = UINT64_MAX;
			for (auto& v : m_voices)
			{
				if (v.age < oldestAge)
				{
					oldestAge = v.age;
					slot = &v;
				}
			}
		}
		if (!slot) { return; }

		const float combinedPan = std::clamp(params.pan + notePan, -1.0f, 1.0f);
		const float angle = (combinedPan + 1.0f) * 0.25f * 3.14159265358979323846f;
		const float baseGain = vel * std::max(0.0f, params.gain);

		const float pitchRatio = std::exp2(std::clamp(params.pitchSemitones, -24.0f, 24.0f) / 12.0f);
		const double step = static_cast<double>(pitchRatio)
			* (static_cast<double>(std::max(8000.0f, sample.sampleRate)) / static_cast<double>(sr));

		// Slice start / end region in sample frames
		const float sNorm = std::clamp(params.startNorm, 0.0f, 0.99f);
		const float eNorm = std::clamp(params.endNorm, sNorm + 0.005f, 1.0f);
		const double startF = static_cast<double>(sNorm) * static_cast<double>(sample.numFrames);
		const double endF = std::max(startF + 1.0, static_cast<double>(eNorm) * static_cast<double>(sample.numFrames));

		// Attack ramp (add a tiny 1.5 ms anti-click ramp if start is trimmed away from 0)
		const float effAttackMs = std::max(params.attackMs, (sNorm > 0.001f || params.reverse) ? 1.5f : 0.0f);
		float attackGain = 1.0f;
		float attackStep = 0.0f;
		if (effAttackMs > 0.05f)
		{
			attackGain = 0.0f;
			attackStep = 1.0f / std::max(1.0f, effAttackMs * 0.001f * sr);
		}

		// Exponential decay envelope (decayMs >= 4950 ms plays full one-shot without artificial decay)
		float decayCoeff = 1.0f;
		int holdSamples = 0;
		if (params.decayMs < 4950.0f)
		{
			const float decaySec = std::clamp(params.decayMs, 20.0f, 4950.0f) * 0.001f;
			decayCoeff = std::exp(-6.907755278982137f / std::max(1.0f, decaySec * sr));
			holdSamples = static_cast<int>(0.005f * sr);
		}

		// Bipolar TPT SVF filter: < -0.02 = LP (20 kHz -> 180 Hz), > +0.02 = HP (25 Hz -> 7 kHz)
		int filterMode = 0;
		float filtG = 0.0f;
		constexpr float kFiltK = 1.15f; // gentle musical resonance (Q ~ 0.87)
		if (params.filterTilt < -0.02f)
		{
			filterMode = 1; // LP
			const float amt = std::clamp(-params.filterTilt, 0.0f, 1.0f);
			const float cutoff = 20000.0f * std::pow(180.0f / 20000.0f, amt);
			const float fc = std::clamp(cutoff, 40.0f, sr * 0.45f);
			filtG = std::tan(3.14159265358979323846f * fc / sr);
		}
		else if (params.filterTilt > 0.02f)
		{
			filterMode = 2; // HP
			const float amt = std::clamp(params.filterTilt, 0.0f, 1.0f);
			const float cutoff = 25.0f * std::pow(7000.0f / 25.0f, amt);
			const float fc = std::clamp(cutoff, 20.0f, sr * 0.45f);
			filtG = std::tan(3.14159265358979323846f * fc / sr);
		}

		slot->active = true;
		slot->padIndex = padIndex;
		slot->chokeGroup = std::clamp(params.chokeGroup, 0, kMaxChokeGroups);
		slot->data = sample.data;
		slot->numFrames = sample.numFrames;
		slot->startFrame = startF;
		slot->endFrame = endF;
		slot->reverse = params.reverse;
		slot->gateMode = params.gateMode;
		slot->playPos = params.reverse ? std::max(startF, endF - 1.0) : startF;
		slot->step = std::max(0.01, step);
		slot->delayFrames = offset;
		slot->gainL = baseGain * std::cos(angle) * 1.4142135623730951f;
		slot->gainR = baseGain * std::sin(angle) * 1.4142135623730951f;
		slot->attackGain = attackGain;
		slot->attackStep = attackStep;
		slot->env = 1.0f;
		slot->decayCoeff = decayCoeff;
		slot->decayHoldRemaining = holdSamples;
		slot->endFadeFrames = (eNorm < 0.999f || params.reverse) ? std::max(8.0, 0.002 * static_cast<double>(sr)) : 0.0;
		slot->filterMode = filterMode;
		slot->filtG = filtG;
		slot->filtK = kFiltK;
		slot->filtIc1L = 0.0f;
		slot->filtIc2L = 0.0f;
		slot->filtIc1R = 0.0f;
		slot->filtIc2R = 0.0f;
		slot->choking = false;
		slot->chokeDelayFrames = 0;
		slot->chokeGain = 1.0f;
		slot->chokeStep = 0.0f;
		slot->age = ++m_triggerCounter;
	}

	void releasePad(int padIndex, float hostSampleRate)
	{
		if (padIndex < 0 || padIndex >= kNumPads) { return; }
		const float sr = std::max(8000.0f, hostSampleRate);
		const float relStep = 1.0f / std::max(1.0f, 0.005f * sr); // 5 ms smooth gate release
		for (auto& v : m_voices)
		{
			if (v.active && v.gateMode && v.padIndex == padIndex && !v.choking)
			{
				v.choking = true;
				v.chokeDelayFrames = 0;
				v.chokeStep = relStep;
			}
		}
	}

	void stopPad(int padIndex, float hostSampleRate)
	{
		if (padIndex < 0 || padIndex >= kNumPads) { return; }
		const float sr = std::max(8000.0f, hostSampleRate);
		const float chokeStep = 1.0f / std::max(1.0f, 0.003f * sr);
		for (auto& v : m_voices)
		{
			if (v.active && v.padIndex == padIndex && !v.choking)
			{
				v.choking = true;
				v.chokeDelayFrames = 0;
				v.chokeStep = chokeStep;
			}
		}
	}

	static inline float softClipSample(float x) noexcept
	{
		const float ax = std::abs(x);
		if (ax <= 0.85f) { return x; }
		const float excess = (ax - 0.85f) / 0.14f;
		const float clipped = 0.85f + 0.14f * std::tanh(excess);
		return x < 0.0f ? -clipped : clipped;
	}

	static inline void softClipBuffer(SampleFrame* buf, int frames) noexcept
	{
		for (int f = 0; f < frames; ++f)
		{
			buf[f][0] = softClipSample(buf[f][0]);
			buf[f][1] = softClipSample(buf[f][1]);
		}
	}

	void render(SampleFrame* outBuf, int frames, float masterGain)
	{
		if (!outBuf || frames <= 0) { return; }

		for (int f = 0; f < frames; ++f)
		{
			outBuf[f][0] = 0.0f;
			outBuf[f][1] = 0.0f;
		}

		for (auto& v : m_voices)
		{
			if (!v.active) { continue; }
			renderVoice(v, outBuf, frames, masterGain);
		}
		softClipBuffer(outBuf, frames);
	}

	template <typename EmitAuxFn>
	void renderRouted(
		SampleFrame* mainOutBuf,
		int frames,
		float masterGain,
		const std::array<int, kNumPads>& padChannels,
		SampleFrame* auxScratch,
		EmitAuxFn&& emitAuxChannel)
	{
		if (!mainOutBuf || frames <= 0) { return; }

		for (int f = 0; f < frames; ++f)
		{
			mainOutBuf[f][0] = 0.0f;
			mainOutBuf[f][1] = 0.0f;
		}

		std::array<int, kNumPads> auxChannels{};
		int auxCount = 0;

		for (auto& v : m_voices)
		{
			if (!v.active) { continue; }
			const int ch = (v.padIndex >= 0 && v.padIndex < kNumPads)
				? padChannels[static_cast<size_t>(v.padIndex)]
				: 0;
			if (ch <= 0 || !auxScratch)
			{
				renderVoice(v, mainOutBuf, frames, masterGain);
			}
			else
			{
				bool seen = false;
				for (int i = 0; i < auxCount; ++i)
				{
					if (auxChannels[static_cast<size_t>(i)] == ch) { seen = true; break; }
				}
				if (!seen && auxCount < kNumPads)
				{
					auxChannels[static_cast<size_t>(auxCount++)] = ch;
				}
			}
		}
		softClipBuffer(mainOutBuf, frames);

		for (int i = 0; i < auxCount; ++i)
		{
			const int ch = auxChannels[static_cast<size_t>(i)];
			for (int f = 0; f < frames; ++f)
			{
				auxScratch[f][0] = 0.0f;
				auxScratch[f][1] = 0.0f;
			}
			for (auto& v : m_voices)
			{
				if (!v.active) { continue; }
				const int vCh = (v.padIndex >= 0 && v.padIndex < kNumPads)
					? padChannels[static_cast<size_t>(v.padIndex)]
					: 0;
				if (vCh == ch)
				{
					renderVoice(v, auxScratch, frames, masterGain);
				}
			}
			softClipBuffer(auxScratch, frames);
			emitAuxChannel(ch, auxScratch, frames);
		}
	}

	int activeVoiceCount() const
	{
		int count = 0;
		for (const auto& v : m_voices)
		{
			if (v.active) { ++count; }
		}
		return count;
	}

	float consumePadActivity(int padIndex, float decayFactor = 0.82f)
	{
		if (padIndex < 0 || padIndex >= kNumPads) { return 0.0f; }
		auto& slot = m_padActivity[static_cast<size_t>(padIndex)];
		const float current = slot.load(std::memory_order_relaxed);
		const float next = (current > 0.02f) ? (current * decayFactor) : 0.0f;
		slot.store(next, std::memory_order_relaxed);
		return current;
	}

private:
	struct Voice
	{
		bool active = false;
		int padIndex = 0;
		int chokeGroup = 0;
		const SampleFrame* data = nullptr;
		size_t numFrames = 0;
		double startFrame = 0.0;
		double endFrame = 0.0;
		bool reverse = false;
		bool gateMode = false;
		double playPos = 0.0;
		double step = 1.0;
		int delayFrames = 0;
		float gainL = 1.0f;
		float gainR = 1.0f;
		float attackGain = 1.0f;
		float attackStep = 0.0f;
		float env = 1.0f;
		float decayCoeff = 1.0f;
		int decayHoldRemaining = 0;
		double endFadeFrames = 0.0;
		int filterMode = 0; // 0=off, 1=LP, 2=HP
		float filtG = 0.0f;
		float filtK = 1.15f;
		float filtIc1L = 0.0f;
		float filtIc2L = 0.0f;
		float filtIc1R = 0.0f;
		float filtIc2R = 0.0f;
		bool choking = false;
		int chokeDelayFrames = 0;
		float chokeGain = 1.0f;
		float chokeStep = 0.0f;
		uint64_t age = 0;
	};

	static inline float cubicHermite(float y0, float y1, float y2, float y3, float t)
	{
		const float c0 = y1;
		const float c1 = 0.5f * (y2 - y0);
		const float c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3;
		const float c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
		return ((c3 * t + c2) * t + c1) * t + c0;
	}

	static inline void renderVoice(Voice& v, SampleFrame* outBuf, int frames, float masterGain)
	{
		const SampleFrame* data = v.data;
		const size_t nFrames = v.numFrames;
		if (!data || nFrames == 0)
		{
			v.active = false;
			return;
		}

		const bool unitStep = !v.reverse
			&& std::abs(v.step - 1.0) < 1e-6
			&& std::abs(v.playPos - std::floor(v.playPos)) < 1e-6;

		// Precompute TPT SVF coefficients once per block
		const float g = v.filtG;
		const float k = v.filtK;
		const float a1 = (v.filterMode != 0) ? (1.0f / (1.0f + g * (g + k))) : 0.0f;
		const float a2 = g * a1;
		const float a3 = g * a2;

		for (int f = 0; f < frames; ++f)
		{
			if (v.delayFrames > 0)
			{
				--v.delayFrames;
				continue;
			}

			if ((!v.reverse && v.playPos >= v.endFrame) || (v.reverse && v.playPos < v.startFrame))
			{
				v.active = false;
				break;
			}

			float sL = 0.0f;
			float sR = 0.0f;

			if (unitStep)
			{
				const size_t idx = std::min(static_cast<size_t>(v.playPos), nFrames - 1);
				sL = data[idx][0];
				sR = data[idx][1];
			}
			else
			{
				const double clampedPos = std::clamp(v.playPos, 0.0, static_cast<double>(nFrames - 1));
				const size_t i1 = static_cast<size_t>(clampedPos);
				const float frac = static_cast<float>(clampedPos - static_cast<double>(i1));
				const size_t i0 = (i1 > 0) ? (i1 - 1) : 0;
				const size_t i2 = (i1 + 1 < nFrames) ? (i1 + 1) : (nFrames - 1);
				const size_t i3 = (i1 + 2 < nFrames) ? (i1 + 2) : (nFrames - 1);
				sL = cubicHermite(data[i0][0], data[i1][0], data[i2][0], data[i3][0], frac);
				sR = cubicHermite(data[i0][1], data[i1][1], data[i2][1], data[i3][1], frac);
			}

			if (v.filterMode != 0)
			{
				// Left TPT SVF
				const float v3L = sL - v.filtIc2L;
				const float v1L = a1 * v.filtIc1L + a2 * v3L;
				const float v2L = v.filtIc2L + a2 * v.filtIc1L + a3 * v3L;
				v.filtIc1L = 2.0f * v1L - v.filtIc1L;
				v.filtIc2L = 2.0f * v2L - v.filtIc2L;

				// Right TPT SVF
				const float v3R = sR - v.filtIc2R;
				const float v1R = a1 * v.filtIc1R + a2 * v3R;
				const float v2R = v.filtIc2R + a2 * v.filtIc1R + a3 * v3R;
				v.filtIc1R = 2.0f * v1R - v.filtIc1R;
				v.filtIc2R = 2.0f * v2R - v.filtIc2R;

				if (v.filterMode == 1)
				{
					sL = v2L;
					sR = v2R;
				}
				else
				{
					sL = sL - k * v1L - v2L;
					sR = sR - k * v1R - v2R;
				}
			}

			float amp = v.env * v.attackGain;
			if (v.attackStep > 0.0f && v.attackGain < 1.0f)
			{
				v.attackGain = std::min(1.0f, v.attackGain + v.attackStep);
			}

			// Smooth micro-fade at slice boundary to prevent clicks on chopped breaks
			if (v.endFadeFrames > 0.0)
			{
				const double distToEnd = v.reverse
					? (v.playPos - v.startFrame)
					: (v.endFrame - v.playPos);
				if (distToEnd < v.endFadeFrames)
				{
					amp *= static_cast<float>(std::clamp(distToEnd / v.endFadeFrames, 0.0, 1.0));
				}
			}

			if (v.choking)
			{
				if (v.chokeDelayFrames > 0)
				{
					--v.chokeDelayFrames;
				}
				else
				{
					amp *= v.chokeGain;
					v.chokeGain -= v.chokeStep;
					if (v.chokeGain <= 0.0f)
					{
						v.active = false;
						break;
					}
				}
			}

			outBuf[f][0] += sL * v.gainL * amp * masterGain;
			outBuf[f][1] += sR * v.gainR * amp * masterGain;

			v.playPos += v.reverse ? -v.step : v.step;

			if (v.decayCoeff < 1.0f)
			{
				if (v.decayHoldRemaining > 0)
				{
					--v.decayHoldRemaining;
				}
				else
				{
					v.env *= v.decayCoeff;
					if (v.env < 1e-4f)
					{
						v.active = false;
						break;
					}
				}
			}
		}
	}

	std::array<Voice, kMaxVoices> m_voices{};
	uint64_t m_triggerCounter = 0;
	std::array<std::atomic<float>, kNumPads> m_padActivity{};
};

} // namespace lmms

#endif // LMMS_DRUMRACK_DSP_H
