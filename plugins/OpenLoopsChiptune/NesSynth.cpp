/*
 * NesSynth.cpp - Authentic NES 2A03 APU CLAP Synthesizer (with original LMMS Nescaline presets)
 *
 * Copyright (c) 2014 Vesa Kivimäki, 2026 OpenLoops Studio Contributors
 * Licensed under GNU GPL v2 or later.
 */

#include "NesSynth.h"

#include <algorithm>
#include <cmath>

namespace ol::chiptune
{

namespace
{

enum NesParam : uint32_t
{
	P_ON1 = 0, P_CRS1, P_VOL1, P_DC1, P_ENVON1, P_ENVLOOP1, P_ENVLEN1, P_SWEEP1, P_SWAMT1, P_SWRATE1,
	P_ON2, P_CRS2, P_VOL2, P_DC2, P_ENVON2, P_ENVLOOP2, P_ENVLEN2, P_SWEEP2, P_SWAMT2, P_SWRATE2,
	P_ON3, P_CRS3, P_VOL3,
	P_ON4, P_VOL4, P_ENVON4, P_ENVLOOP4, P_ENVLEN4, P_NMODE4, P_NFRQMODE4, P_NFREQ4, P_NSWP4, P_NQ4,
	P_VIBR, P_VOL
};

constexpr float kDutyCycles[4] = {0.125f, 0.25f, 0.5f, 0.75f};
constexpr int kTriTable[32] = {
	0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15,
	15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0
};
constexpr float kNfb = 895000.0f;
constexpr float kNoiseFreqs[16] = {
	kNfb / 5.0f, kNfb / 9.0f, kNfb / 17.0f, kNfb / 33.0f,
	kNfb / 65.0f, kNfb / 97.0f, kNfb / 129.0f, kNfb / 161.0f,
	kNfb / 193.0f, kNfb / 255.0f, kNfb / 381.0f, kNfb / 509.0f,
	kNfb / 763.0f, kNfb / 1017.0f, kNfb / 2035.0f, kNfb / 4069.0f
};

inline float midiToFreq(float note)
{
	return 440.0f * std::pow(2.0f, (note - 69.0f) / 12.0f);
}

inline void stepLfsr(uint16_t& lfsr, bool metallic)
{
	const uint16_t tap = metallic ? ((lfsr & (1u << 8)) << 6) : ((lfsr & (1u << 13)) << 1);
	lfsr ^= tap;
	lfsr <<= 1;
	if (lfsr & (1u << 15)) { lfsr |= 1u; }
	if ((lfsr & 0x7FFFu) == 0) { lfsr = 1; }
}

const char* const kNesFeatures[] = {
	CLAP_PLUGIN_FEATURE_INSTRUMENT,
	CLAP_PLUGIN_FEATURE_SYNTHESIZER,
	nullptr
};

const clap_plugin_descriptor_t kNesDesc = {
	CLAP_VERSION,
	"com.openloops.chiptune.nes",
	"OpenLoops NES",
	"OpenLoops Studio",
	"https://github.com/Guitlle/openloops",
	"",
	"",
	"1.0.0",
	"Authentic NES 2A03 APU 4-channel chiptune synthesizer (ported from LMMS Nescaline)",
	kNesFeatures
};

} // namespace

const clap_plugin_descriptor_t& NesSynth::descriptorInfo()
{
	return kNesDesc;
}

const std::vector<PresetDef>& NesSynth::factoryPresets()
{
	static const std::vector<PresetDef> kPresets = {
		// Original LMMS Nescaline presets
		{"nes_detune_lead", "Detune Lead (LMMS)", "Lead", {
			{P_ON1, 1}, {P_DC1, 0}, {P_VOL1, 15}, {P_ENVLOOP1, 1}, {P_SWAMT1, 6},
			{P_ON2, 1}, {P_DC2, 3}, {P_VOL2, 15}, {P_ENVLOOP2, 1}, {P_SWEEP2, 1}, {P_SWAMT2, -3},
			{P_ON3, 0}, {P_ON4, 0}, {P_VIBR, 2}, {P_VOL, 1.0}
		}},
		{"nes_chomp", "Chomp (LMMS)", "FX", {
			{P_ON1, 0}, {P_ON2, 0}, {P_ON3, 0},
			{P_ON4, 1}, {P_VOL4, 15}, {P_ENVON4, 1}, {P_ENVLEN4, 3}, {P_NFREQ4, 10}, {P_NSWP4, -7}, {P_NQ4, 1},
			{P_VOL, 1.0}
		}},
		{"nes_engine_overheats", "Engine Overheats (LMMS)", "FX", {
			{P_ON1, 1}, {P_DC1, 0}, {P_VOL1, 15}, {P_SWEEP1, 1}, {P_SWAMT1, 6},
			{P_ON2, 0}, {P_ON3, 0}, {P_ON4, 0}, {P_VIBR, 1}, {P_VOL, 1.0}
		}},
		{"nes_fireball_flick", "Fireball Flick (LMMS)", "FX", {
			{P_ON1, 0},
			{P_ON2, 1}, {P_DC2, 3}, {P_VOL2, 15}, {P_ENVON2, 1}, {P_SWEEP2, 1}, {P_SWAMT2, 7},
			{P_ON3, 0}, {P_CRS3, -12},
			{P_ON4, 0}, {P_ENVON4, 1}, {P_ENVLEN4, 3}, {P_NFREQ4, 10},
			{P_VOL, 1.62}
		}},
		{"nes_mega_weapon", "Mega Weapon (LMMS)", "FX", {
			{P_ON1, 0}, {P_ON2, 0}, {P_ON3, 0},
			{P_ON4, 1}, {P_VOL4, 15}, {P_ENVON4, 1}, {P_ENVLEN4, 3}, {P_NMODE4, 1}, {P_NFREQ4, 10}, {P_NSWP4, -5}, {P_NQ4, 1},
			{P_VOL, 1.0}
		}},
		// Classic musical starter presets
		{"nes_classic_pulse", "Classic Pulse Lead", "Lead", {
			{P_ON1, 1}, {P_DC1, 1}, {P_VOL1, 15}, {P_ON2, 1}, {P_DC2, 2}, {P_VOL2, 10}, {P_CRS2, 12},
			{P_ON3, 0}, {P_ON4, 0}, {P_VIBR, 3}, {P_VOL, 1.0}
		}},
		{"nes_triangle_bass", "Triangle Sub Bass", "Bass", {
			{P_ON1, 0}, {P_ON2, 0}, {P_ON3, 1}, {P_CRS3, -12}, {P_VOL3, 15}, {P_ON4, 0}, {P_VOL, 1.2}
		}},
		{"nes_8bit_square_pluck", "8-Bit Pluck", "Pluck", {
			{P_ON1, 1}, {P_DC1, 1}, {P_VOL1, 15}, {P_ENVON1, 1}, {P_ENVLEN1, 4},
			{P_ON2, 1}, {P_DC2, 0}, {P_VOL2, 11}, {P_ENVON2, 1}, {P_ENVLEN2, 3},
			{P_ON3, 0}, {P_ON4, 0}, {P_VOL, 1.1}
		}}
	};
	return kPresets;
}

NesSynth::NesSynth(const clap_plugin_descriptor_t* desc, const clap_host_t* host)
	: ClapSynthBase(desc, host)
{
	registerParams({
		// Pulse 1
		{P_ON1, "on1", "Pulse 1 Enable", "Pulse 1", 0, 1, 1, true},
		{P_CRS1, "crs1", "Pulse 1 Coarse", "Pulse 1", -24, 24, 0, true},
		{P_VOL1, "vol1", "Pulse 1 Volume", "Pulse 1", 0, 15, 15, true},
		{P_DC1, "dc1", "Pulse 1 Duty", "Pulse 1", 0, 3, 0, true, {"12.5%", "25%", "50%", "75%"}},
		{P_ENVON1, "envon1", "Pulse 1 Env Enable", "Pulse 1", 0, 1, 0, true},
		{P_ENVLOOP1, "envloop1", "Pulse 1 Env Loop", "Pulse 1", 0, 1, 0, true},
		{P_ENVLEN1, "envlen1", "Pulse 1 Env Length", "Pulse 1", 0, 15, 0, true},
		{P_SWEEP1, "sweep1", "Pulse 1 Sweep", "Pulse 1", 0, 1, 0, true},
		{P_SWAMT1, "swamt1", "Pulse 1 Sweep Amt", "Pulse 1", -7, 7, 0, true},
		{P_SWRATE1, "swrate1", "Pulse 1 Sweep Rate", "Pulse 1", 0, 7, 0, true},
		// Pulse 2
		{P_ON2, "on2", "Pulse 2 Enable", "Pulse 2", 0, 1, 1, true},
		{P_CRS2, "crs2", "Pulse 2 Coarse", "Pulse 2", -24, 24, 0, true},
		{P_VOL2, "vol2", "Pulse 2 Volume", "Pulse 2", 0, 15, 15, true},
		{P_DC2, "dc2", "Pulse 2 Duty", "Pulse 2", 0, 3, 2, true, {"12.5%", "25%", "50%", "75%"}},
		{P_ENVON2, "envon2", "Pulse 2 Env Enable", "Pulse 2", 0, 1, 0, true},
		{P_ENVLOOP2, "envloop2", "Pulse 2 Env Loop", "Pulse 2", 0, 1, 0, true},
		{P_ENVLEN2, "envlen2", "Pulse 2 Env Length", "Pulse 2", 0, 15, 0, true},
		{P_SWEEP2, "sweep2", "Pulse 2 Sweep", "Pulse 2", 0, 1, 0, true},
		{P_SWAMT2, "swamt2", "Pulse 2 Sweep Amt", "Pulse 2", -7, 7, 0, true},
		{P_SWRATE2, "swrate2", "Pulse 2 Sweep Rate", "Pulse 2", 0, 7, 0, true},
		// Triangle
		{P_ON3, "on3", "Triangle Enable", "Triangle", 0, 1, 1, true},
		{P_CRS3, "crs3", "Triangle Coarse", "Triangle", -24, 24, 0, true},
		{P_VOL3, "vol3", "Triangle Volume", "Triangle", 0, 15, 15, true},
		// Noise
		{P_ON4, "on4", "Noise Enable", "Noise", 0, 1, 0, true},
		{P_VOL4, "vol4", "Noise Volume", "Noise", 0, 15, 15, true},
		{P_ENVON4, "envon4", "Noise Env Enable", "Noise", 0, 1, 0, true},
		{P_ENVLOOP4, "envloop4", "Noise Env Loop", "Noise", 0, 1, 0, true},
		{P_ENVLEN4, "envlen4", "Noise Env Length", "Noise", 0, 15, 0, true},
		{P_NMODE4, "nmode4", "Noise Metallic", "Noise", 0, 1, 0, true},
		{P_NFRQMODE4, "nfrqmode4", "Noise Note Pitch", "Noise", 0, 1, 0, true},
		{P_NFREQ4, "nfreq4", "Noise Frequency", "Noise", 0, 15, 0, true},
		{P_NSWP4, "nswp4", "Noise Sweep", "Noise", -7, 7, 0, true},
		{P_NQ4, "nq4", "Noise Quantize", "Noise", 0, 1, 1, true},
		// Master
		{P_VIBR, "vibr", "Vibrato", "Master", 0, 15, 0, true},
		{P_VOL, "vol", "Master Volume", "Master", 0.0, 2.0, 1.0, false}
	});
	registerPresets(factoryPresets());
}

void NesSynth::onActivate(double /*sampleRate*/) { onReset(); }

void NesSynth::onReset()
{
	for (auto& v : m_voices) { v = Voice{}; }
	m_pitchBend = 0.0f;
}

void NesSynth::onNoteOn(int noteId, int key, float velocity)
{
	Voice* slot = nullptr;
	for (auto& v : m_voices)
	{
		if (!v.active) { slot = &v; break; }
	}
	if (!slot)
	{
		slot = &m_voices[0];
		for (auto& v : m_voices)
		{
			if (v.age < slot->age) { slot = &v; }
		}
	}
	*slot = Voice{};
	slot->active = true;
	slot->noteId = noteId;
	slot->key = key;
	slot->velocity = std::clamp(velocity, 0.05f, 1.0f);
	slot->age = ++m_voiceCounter;
	slot->freq1 = midiToFreq(static_cast<float>(key + paramInt(P_CRS1)) + m_pitchBend);
	slot->freq2 = midiToFreq(static_cast<float>(key + paramInt(P_CRS2)) + m_pitchBend);
	slot->freq3 = midiToFreq(static_cast<float>(key + paramInt(P_CRS3)) + m_pitchBend);
	slot->noiseIdx = std::clamp(15 - paramInt(P_NFREQ4), 0, 15);
}

void NesSynth::onNoteOff(int noteId, int key)
{
	for (auto& v : m_voices)
	{
		if (v.active && !v.releasing && ((noteId >= 0 && v.noteId == noteId) || v.key == key))
		{
			v.releasing = true;
		}
	}
}

void NesSynth::onPitchBend(float semitones)
{
	m_pitchBend = semitones;
}

void NesSynth::renderAudio(float* outL, float* outR, uint32_t numFrames)
{
	const double sr = sampleRate();
	const double invSr = 1.0 / sr;

	const bool on1 = paramBool(P_ON1);
	const bool on2 = paramBool(P_ON2);
	const bool on3 = paramBool(P_ON3);
	const bool on4 = paramBool(P_ON4);
	const float vol1 = static_cast<float>(paramInt(P_VOL1)) / 15.0f;
	const float vol2 = static_cast<float>(paramInt(P_VOL2)) / 15.0f;
	const float vol3 = static_cast<float>(paramInt(P_VOL3)) / 15.0f;
	const float vol4 = static_cast<float>(paramInt(P_VOL4)) / 15.0f;
	const float dc1 = kDutyCycles[std::clamp(paramInt(P_DC1), 0, 3)];
	const float dc2 = kDutyCycles[std::clamp(paramInt(P_DC2), 0, 3)];
	const bool envOn1 = paramBool(P_ENVON1), envLoop1 = paramBool(P_ENVLOOP1);
	const int envLen1 = paramInt(P_ENVLEN1);
	const bool envOn2 = paramBool(P_ENVON2), envLoop2 = paramBool(P_ENVLOOP2);
	const int envLen2 = paramInt(P_ENVLEN2);
	const bool envOn4 = paramBool(P_ENVON4), envLoop4 = paramBool(P_ENVLOOP4);
	const int envLen4 = paramInt(P_ENVLEN4);
	const bool sweep1 = paramBool(P_SWEEP1), sweep2 = paramBool(P_SWEEP2);
	const int swAmt1 = paramInt(P_SWAMT1), swRate1 = paramInt(P_SWRATE1);
	const int swAmt2 = paramInt(P_SWAMT2), swRate2 = paramInt(P_SWRATE2);
	const bool nMode4 = paramBool(P_NMODE4), nFrqMode4 = paramBool(P_NFRQMODE4);
	const int nSwp4 = paramInt(P_NSWP4);
	const float vibr = static_cast<float>(paramInt(P_VIBR));
	const float masterVol = static_cast<float>(paramValue(P_VOL)) * 0.25f;

	for (uint32_t i = 0; i < numFrames; ++i)
	{
		float mix = 0.0f;
		for (auto& v : m_voices)
		{
			if (!v.active) { continue; }

			if (v.releasing)
			{
				v.releaseGain -= static_cast<float>(invSr / 0.008);
				if (v.releaseGain <= 0.0f)
				{
					v.active = false;
					continue;
				}
			}

			// 240 Hz NES frame sequencer clock for envelopes & sweeps
			v.envTimer += invSr * 240.0;
			if (v.envTimer >= 1.0)
			{
				v.envTimer -= 1.0;
				v.sweepTimer += 1.0;
				const int tick = static_cast<int>(v.sweepTimer);

				if (envOn1 && (tick % (envLen1 + 1) == 0))
				{
					if (v.env1 > 0) { --v.env1; }
					else if (envLoop1) { v.env1 = 15; }
				}
				if (envOn2 && (tick % (envLen2 + 1) == 0))
				{
					if (v.env2 > 0) { --v.env2; }
					else if (envLoop2) { v.env2 = 15; }
				}
				if (envOn4 && (tick % (envLen4 + 1) == 0))
				{
					if (v.env4 > 0) { --v.env4; }
					else if (envLoop4) { v.env4 = 15; }
				}
				if (sweep1 && swAmt1 != 0 && (tick % (swRate1 + 1) == 0))
				{
					const float factor = std::pow(2.0f, static_cast<float>(swAmt1) * 0.015f);
					v.freq1 = std::clamp(v.freq1 * factor, 20.0f, 16000.0f);
				}
				if (sweep2 && swAmt2 != 0 && (tick % (swRate2 + 1) == 0))
				{
					const float factor = std::pow(2.0f, static_cast<float>(swAmt2) * 0.015f);
					v.freq2 = std::clamp(v.freq2 * factor, 20.0f, 16000.0f);
				}
				if (nSwp4 != 0 && (tick % 4 == 0))
				{
					v.noiseIdx = std::clamp(v.noiseIdx + (nSwp4 > 0 ? -1 : 1), 0, 15);
				}
			}

			float vibMult = 1.0f;
			if (vibr > 0.0f)
			{
				v.vibPhase += invSr * 6.0 * 6.28318530718;
				if (v.vibPhase > 6.28318530718) { v.vibPhase -= 6.28318530718; }
				vibMult = std::pow(2.0f, (std::sin(static_cast<float>(v.vibPhase)) * vibr * 0.03f) / 12.0f);
			}

			float ch12 = 0.0f;
			if (on1)
			{
				v.phase1 += (v.freq1 * vibMult) * invSr;
				if (v.phase1 >= 1.0) { v.phase1 -= std::floor(v.phase1); }
				const float e = envOn1 ? (static_cast<float>(v.env1) / 15.0f) : 1.0f;
				ch12 += (v.phase1 < dc1 ? 1.0f : -1.0f) * vol1 * e;
			}
			if (on2)
			{
				v.phase2 += (v.freq2 * vibMult) * invSr;
				if (v.phase2 >= 1.0) { v.phase2 -= std::floor(v.phase2); }
				const float e = envOn2 ? (static_cast<float>(v.env2) / 15.0f) : 1.0f;
				ch12 += (v.phase2 < dc2 ? 1.0f : -1.0f) * vol2 * e;
			}

			float ch34 = 0.0f;
			if (on3)
			{
				v.phase3 += (v.freq3 * vibMult) * invSr;
				if (v.phase3 >= 1.0) { v.phase3 -= std::floor(v.phase3); }
				const int step = std::clamp(static_cast<int>(v.phase3 * 32.0), 0, 31);
				const float tri = (static_cast<float>(kTriTable[step]) / 7.5f) - 1.0f;
				ch34 += tri * vol3;
			}
			if (on4)
			{
				const float nf = nFrqMode4
					? midiToFreq(static_cast<float>(v.key)) * 8.0f
					: kNoiseFreqs[std::clamp(v.noiseIdx, 0, 15)];
				v.noisePhase += nf * invSr;
				while (v.noisePhase >= 1.0)
				{
					v.noisePhase -= 1.0;
					stepLfsr(v.lfsr, nMode4);
				}
				const float e = envOn4 ? (static_cast<float>(v.env4) / 15.0f) : 1.0f;
				ch34 += ((v.lfsr & (1u << 14)) ? 1.0f : -1.0f) * vol4 * e;
			}

			// Subtle NES DAC analog smoothing
			const float raw = (ch12 * 0.45f + ch34 * 0.55f) * v.velocity * v.releaseGain;
			v.lastOut = v.lastOut * 0.15f + raw * 0.85f;
			mix += v.lastOut;
		}
		const float s = std::tanh(mix * masterVol);
		outL[i] = s;
		outR[i] = s;
	}
}

} // namespace ol::chiptune
