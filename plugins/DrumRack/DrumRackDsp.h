/*
 * DrumRackDsp.h - RT-safe 16-pad polyphonic drum sampler DSP engine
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
		float decayMs = 5000.0f;     // 20 .. 5000 ms (>= 4950 ms = full sample)
		int chokeGroup = 0;          // 0 = Off, 1..4 = Choke group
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

		// Choke any active voices in the same choke group (even if this pad has no sample loaded,
		// so a silent choke pad still works, or standard closed->open hi-hat choke).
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
		float prev = m_padActivity[static_cast<size_t>(padIndex)].load(std::memory_order_relaxed);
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
		// Constant-power stereo pan law
		const float angle = (combinedPan + 1.0f) * 0.25f * 3.14159265358979323846f;
		const float baseGain = vel * std::max(0.0f, params.gain);

		const float pitchRatio = std::exp2(std::clamp(params.pitchSemitones, -24.0f, 24.0f) / 12.0f);
		const double step = static_cast<double>(pitchRatio)
			* (static_cast<double>(std::max(8000.0f, sample.sampleRate)) / static_cast<double>(sr));

		// Exponential decay envelope (decayMs >= 4950 ms plays full one-shot without artificial decay)
		float decayCoeff = 1.0f;
		int holdSamples = 0;
		if (params.decayMs < 4950.0f)
		{
			const float decaySec = std::clamp(params.decayMs, 20.0f, 4950.0f) * 0.001f;
			// -60 dB (0.001) at decaySec
			decayCoeff = std::exp(-6.907755278982137f / std::max(1.0f, decaySec * sr));
			holdSamples = static_cast<int>(0.005f * sr); // 5 ms transient hold
		}

		slot->active = true;
		slot->padIndex = padIndex;
		slot->chokeGroup = std::clamp(params.chokeGroup, 0, kMaxChokeGroups);
		slot->data = sample.data;
		slot->numFrames = sample.numFrames;
		slot->playPos = 0.0;
		slot->step = std::max(0.01, step);
		slot->delayFrames = offset;
		slot->gainL = baseGain * std::cos(angle) * 1.4142135623730951f;
		slot->gainR = baseGain * std::sin(angle) * 1.4142135623730951f;
		slot->env = 1.0f;
		slot->decayCoeff = decayCoeff;
		slot->decayHoldRemaining = holdSamples;
		slot->choking = false;
		slot->chokeDelayFrames = 0;
		slot->chokeGain = 1.0f;
		slot->chokeStep = 0.0f;
		slot->age = ++m_triggerCounter;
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

		// Collect active non-zero aux channels (bounded by kNumPads)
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
		double playPos = 0.0;
		double step = 1.0;
		int delayFrames = 0;
		float gainL = 1.0f;
		float gainR = 1.0f;
		float env = 1.0f;
		float decayCoeff = 1.0f;
		int decayHoldRemaining = 0;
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

		const bool unitStep = std::abs(v.step - 1.0) < 1e-6 && std::abs(v.playPos - std::floor(v.playPos)) < 1e-6;

		for (int f = 0; f < frames; ++f)
		{
			if (v.delayFrames > 0)
			{
				--v.delayFrames;
				continue;
			}

			if (v.playPos >= static_cast<double>(nFrames))
			{
				v.active = false;
				break;
			}

			float sL = 0.0f;
			float sR = 0.0f;

			if (unitStep)
			{
				const size_t idx = static_cast<size_t>(v.playPos);
				sL = data[idx][0];
				sR = data[idx][1];
			}
			else
			{
				const size_t i1 = static_cast<size_t>(v.playPos);
				const float frac = static_cast<float>(v.playPos - static_cast<double>(i1));
				const size_t i0 = (i1 > 0) ? (i1 - 1) : 0;
				const size_t i2 = (i1 + 1 < nFrames) ? (i1 + 1) : (nFrames - 1);
				const size_t i3 = (i1 + 2 < nFrames) ? (i1 + 2) : (nFrames - 1);
				sL = cubicHermite(data[i0][0], data[i1][0], data[i2][0], data[i3][0], frac);
				sR = cubicHermite(data[i0][1], data[i1][1], data[i2][1], data[i3][1], frac);
			}

			float amp = v.env;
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

			v.playPos += v.step;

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
