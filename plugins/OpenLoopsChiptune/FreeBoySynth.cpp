/*
 * FreeBoySynth.cpp - Authentic Game Boy DMG PAPU CLAP Synthesizer
 *
 * Copyright (c) 2026 OpenLoops Studio Contributors
 * Licensed under GNU GPL v2 or later.
 */

#include "FreeBoySynth.h"

#include <algorithm>
#include <cmath>

namespace ol::chiptune
{

namespace
{

enum GbParam : uint32_t
{
	P_CH1_VOL = 0, P_CH1_DUTY, P_CH1_SWEEP_TIME, P_CH1_SWEEP_DIR, P_CH1_SWEEP_SHIFT, P_CH1_ENV_LEN, P_CH1_L, P_CH1_R,
	P_CH2_VOL, P_CH2_DUTY, P_CH2_ENV_LEN, P_CH2_L, P_CH2_R,
	P_CH3_VOL, P_CH3_WAVE, P_CH3_L, P_CH3_R,
	P_CH4_VOL, P_CH4_SHORT, P_CH4_ENV_LEN, P_CH4_L, P_CH4_R,
	P_MASTER_L, P_MASTER_R
};

constexpr float kGbDuty[4] = {0.125f, 0.25f, 0.5f, 0.75f};

// 4-bit Game Boy Wave RAM presets (32 steps, values 0..15)
constexpr uint8_t kWaveTables[4][32] = {
	// 0: Triangle
	{0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,15,14,13,12,11,10,9,8,7,6,5,4,3,2,1,0},
	// 1: Sawtooth
	{0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13,14,14,15,15},
	// 2: Organ / Harmonic
	{8,11,13,15,15,13,11,9,9,10,11,10,8,6,5,6,7,6,4,2,1,1,3,5,7,8,7,5,4,4,6,8},
	// 3: Hollow Pulse
	{15,15,15,15,15,15,12,8,4,0,0,0,0,0,0,0,8,12,15,15,12,8,4,0,0,0,0,0,0,0,4,8}
};

inline float midiToFreq(float note)
{
	return 440.0f * std::pow(2.0f, (note - 69.0f) / 12.0f);
}

inline void stepGbLfsr(uint16_t& lfsr, bool shortMode)
{
	const uint16_t xorBit = (lfsr & 1u) ^ ((lfsr >> 1) & 1u);
	lfsr = static_cast<uint16_t>((lfsr >> 1) | (xorBit << 14));
	if (shortMode)
	{
		lfsr = static_cast<uint16_t>((lfsr & ~(1u << 6)) | (xorBit << 6));
	}
	if (lfsr == 0) { lfsr = 0x7FFF; }
}

const char* const kGbFeatures[] = {
	CLAP_PLUGIN_FEATURE_INSTRUMENT,
	CLAP_PLUGIN_FEATURE_SYNTHESIZER,
	nullptr
};

const clap_plugin_descriptor_t kGbDesc = {
	CLAP_VERSION,
	"com.openloops.chiptune.freeboy",
	"OpenLoops FreeBoy",
	"OpenLoops Studio",
	"https://github.com/Guitlle/openloops",
	"",
	"",
	"1.0.0",
	"Game Boy DMG 4-channel PAPU synthesizer (Pulse 1 Sweep, Pulse 2, 4-bit Wave RAM, LFSR Noise)",
	kGbFeatures
};

} // namespace

const clap_plugin_descriptor_t& FreeBoySynth::descriptorInfo()
{
	return kGbDesc;
}

const std::vector<PresetDef>& FreeBoySynth::factoryPresets()
{
	static const std::vector<PresetDef> kPresets = {
		{"gb_classic_lead", "Classic Pulse Lead", "Lead", {
			{P_CH1_VOL, 15}, {P_CH1_DUTY, 2}, {P_CH2_VOL, 10}, {P_CH2_DUTY, 1}, {P_CH3_VOL, 0}, {P_CH4_VOL, 0}
		}},
		{"gb_square_bass", "Game Boy Bass", "Bass", {
			{P_CH1_VOL, 15}, {P_CH1_DUTY, 1}, {P_CH2_VOL, 0}, {P_CH3_VOL, 3}, {P_CH3_WAVE, 0}, {P_CH4_VOL, 0}
		}},
		{"gb_duty_sweep", "Laser Sweep Lead", "FX", {
			{P_CH1_VOL, 15}, {P_CH1_DUTY, 0}, {P_CH1_SWEEP_TIME, 2}, {P_CH1_SWEEP_DIR, 1}, {P_CH1_SWEEP_SHIFT, 3},
			{P_CH1_ENV_LEN, 4}, {P_CH2_VOL, 0}, {P_CH3_VOL, 0}, {P_CH4_VOL, 0}
		}},
		{"gb_wave_organ", "4-Bit Wave Organ", "Keys", {
			{P_CH1_VOL, 6}, {P_CH1_DUTY, 2}, {P_CH2_VOL, 0}, {P_CH3_VOL, 3}, {P_CH3_WAVE, 2}, {P_CH4_VOL, 0}
		}},
		{"gb_stereo_arp", "Wide Stereo Chiptune", "Lead", {
			{P_CH1_VOL, 14}, {P_CH1_DUTY, 1}, {P_CH1_L, 1}, {P_CH1_R, 0},
			{P_CH2_VOL, 14}, {P_CH2_DUTY, 2}, {P_CH2_L, 0}, {P_CH2_R, 1},
			{P_CH3_VOL, 2}, {P_CH3_WAVE, 1}, {P_CH4_VOL, 0}
		}},
		{"gb_noise_snare", "Game Boy Noise Percussion", "Drums", {
			{P_CH1_VOL, 0}, {P_CH2_VOL, 0}, {P_CH3_VOL, 0},
			{P_CH4_VOL, 15}, {P_CH4_SHORT, 1}, {P_CH4_ENV_LEN, 2}
		}}
	};
	return kPresets;
}

FreeBoySynth::FreeBoySynth(const clap_plugin_descriptor_t* desc, const clap_host_t* host)
	: ClapSynthBase(desc, host)
{
	registerParams({
		// Channel 1 (Sweep Pulse)
		{P_CH1_VOL, "ch1_vol", "Ch1 Volume", "Ch1 Pulse", 0, 15, 15, true},
		{P_CH1_DUTY, "ch1_duty", "Ch1 Duty", "Ch1 Pulse", 0, 3, 2, true, {"12.5%", "25%", "50%", "75%"}},
		{P_CH1_SWEEP_TIME, "ch1_swtime", "Ch1 Sweep Time", "Ch1 Pulse", 0, 7, 0, true},
		{P_CH1_SWEEP_DIR, "ch1_swdir", "Ch1 Sweep Down", "Ch1 Pulse", 0, 1, 0, true},
		{P_CH1_SWEEP_SHIFT, "ch1_swshift", "Ch1 Sweep Shift", "Ch1 Pulse", 0, 7, 0, true},
		{P_CH1_ENV_LEN, "ch1_envlen", "Ch1 Env Decay", "Ch1 Pulse", 0, 7, 0, true},
		{P_CH1_L, "ch1_l", "Ch1 Left", "Ch1 Pulse", 0, 1, 1, true},
		{P_CH1_R, "ch1_r", "Ch1 Right", "Ch1 Pulse", 0, 1, 1, true},
		// Channel 2 (Pulse)
		{P_CH2_VOL, "ch2_vol", "Ch2 Volume", "Ch2 Pulse", 0, 15, 0, true},
		{P_CH2_DUTY, "ch2_duty", "Ch2 Duty", "Ch2 Pulse", 0, 3, 1, true, {"12.5%", "25%", "50%", "75%"}},
		{P_CH2_ENV_LEN, "ch2_envlen", "Ch2 Env Decay", "Ch2 Pulse", 0, 7, 0, true},
		{P_CH2_L, "ch2_l", "Ch2 Left", "Ch2 Pulse", 0, 1, 1, true},
		{P_CH2_R, "ch2_r", "Ch2 Right", "Ch2 Pulse", 0, 1, 1, true},
		// Channel 3 (Wave RAM)
		{P_CH3_VOL, "ch3_vol", "Ch3 Output Level", "Ch3 Wave", 0, 3, 0, true, {"Off", "25%", "50%", "100%"}},
		{P_CH3_WAVE, "ch3_wave", "Ch3 Waveform", "Ch3 Wave", 0, 3, 0, true, {"Triangle", "Saw", "Organ", "Hollow"}},
		{P_CH3_L, "ch3_l", "Ch3 Left", "Ch3 Wave", 0, 1, 1, true},
		{P_CH3_R, "ch3_r", "Ch3 Right", "Ch3 Wave", 0, 1, 1, true},
		// Channel 4 (LFSR Noise)
		{P_CH4_VOL, "ch4_vol", "Ch4 Volume", "Ch4 Noise", 0, 15, 0, true},
		{P_CH4_SHORT, "ch4_short", "Ch4 7-Bit Metallic", "Ch4 Noise", 0, 1, 0, true},
		{P_CH4_ENV_LEN, "ch4_envlen", "Ch4 Env Decay", "Ch4 Noise", 0, 7, 0, true},
		{P_CH4_L, "ch4_l", "Ch4 Left", "Ch4 Noise", 0, 1, 1, true},
		{P_CH4_R, "ch4_r", "Ch4 Right", "Ch4 Noise", 0, 1, 1, true},
		// Master
		{P_MASTER_L, "master_l", "Master Left Vol", "Master", 0, 7, 7, true},
		{P_MASTER_R, "master_r", "Master Right Vol", "Master", 0, 7, 7, true}
	});
	registerPresets(factoryPresets());
}

void FreeBoySynth::onActivate(double /*sampleRate*/) { onReset(); }

void FreeBoySynth::onReset()
{
	for (auto& v : m_voices) { v = Voice{}; }
	m_pitchBend = 0.0f;
}

void FreeBoySynth::onNoteOn(int noteId, int key, float velocity)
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
	const float f = midiToFreq(static_cast<float>(key) + m_pitchBend);
	slot->freq1 = f;
	slot->freq2 = f;
	slot->freq3 = f * 0.5f; // Classic Game Boy wave channel bass octave
	slot->env1 = paramInt(P_CH1_VOL);
	slot->env2 = paramInt(P_CH2_VOL);
	slot->env4 = paramInt(P_CH4_VOL);
}

void FreeBoySynth::onNoteOff(int noteId, int key)
{
	for (auto& v : m_voices)
	{
		if (v.active && !v.releasing && ((noteId >= 0 && v.noteId == noteId) || v.key == key))
		{
			v.releasing = true;
		}
	}
}

void FreeBoySynth::onPitchBend(float semitones) { m_pitchBend = semitones; }

void FreeBoySynth::renderAudio(float* outL, float* outR, uint32_t numFrames)
{
	const double invSr = 1.0 / sampleRate();
	const float dc1 = kGbDuty[std::clamp(paramInt(P_CH1_DUTY), 0, 3)];
	const float dc2 = kGbDuty[std::clamp(paramInt(P_CH2_DUTY), 0, 3)];
	const int swTime = paramInt(P_CH1_SWEEP_TIME);
	const bool swDown = paramBool(P_CH1_SWEEP_DIR);
	const int swShift = paramInt(P_CH1_SWEEP_SHIFT);
	const int envLen1 = paramInt(P_CH1_ENV_LEN);
	const int envLen2 = paramInt(P_CH2_ENV_LEN);
	const int envLen4 = paramInt(P_CH4_ENV_LEN);
	const int ch3LevelIdx = std::clamp(paramInt(P_CH3_VOL), 0, 3);
	const float ch3Gain = (ch3LevelIdx == 0) ? 0.0f : (ch3LevelIdx == 1 ? 0.25f : (ch3LevelIdx == 2 ? 0.5f : 1.0f));
	const int ch3Wave = std::clamp(paramInt(P_CH3_WAVE), 0, 3);
	const bool ch4Short = paramBool(P_CH4_SHORT);

	const bool l1 = paramBool(P_CH1_L), r1 = paramBool(P_CH1_R);
	const bool l2 = paramBool(P_CH2_L), r2 = paramBool(P_CH2_R);
	const bool l3 = paramBool(P_CH3_L), r3 = paramBool(P_CH3_R);
	const bool l4 = paramBool(P_CH4_L), r4 = paramBool(P_CH4_R);
	const float mL = (static_cast<float>(paramInt(P_MASTER_L)) / 7.0f) * 0.22f;
	const float mR = (static_cast<float>(paramInt(P_MASTER_R)) / 7.0f) * 0.22f;

	for (uint32_t i = 0; i < numFrames; ++i)
	{
		float sumL = 0.0f;
		float sumR = 0.0f;
		for (auto& v : m_voices)
		{
			if (!v.active) { continue; }
			if (v.releasing)
			{
				v.releaseGain -= static_cast<float>(invSr / 0.008);
				if (v.releaseGain <= 0.0f) { v.active = false; continue; }
			}

			// 64 Hz Game Boy envelope / 128 Hz sweep frame sequencer
			v.clockAccum += invSr * 128.0;
			if (v.clockAccum >= 1.0)
			{
				v.clockAccum -= 1.0;
				++v.clockTick;
				if (swTime > 0 && swShift > 0 && (v.clockTick % swTime == 0))
				{
					const float delta = v.freq1 / static_cast<float>(1 << swShift);
					v.freq1 = std::clamp(swDown ? (v.freq1 - delta) : (v.freq1 + delta), 20.0f, 16000.0f);
				}
				if ((v.clockTick & 1) == 0)
				{
					const int eTick = v.clockTick >> 1;
					if (envLen1 > 0 && (eTick % envLen1 == 0) && v.env1 > 0) { --v.env1; }
					if (envLen2 > 0 && (eTick % envLen2 == 0) && v.env2 > 0) { --v.env2; }
					if (envLen4 > 0 && (eTick % envLen4 == 0) && v.env4 > 0) { --v.env4; }
				}
			}

			const float scale = v.velocity * v.releaseGain;
			if (v.env1 > 0)
			{
				v.phase1 += v.freq1 * invSr;
				if (v.phase1 >= 1.0) { v.phase1 -= std::floor(v.phase1); }
				const float s = (v.phase1 < dc1 ? 1.0f : -1.0f) * (static_cast<float>(v.env1) / 15.0f) * scale;
				if (l1) { sumL += s; }
				if (r1) { sumR += s; }
			}
			if (v.env2 > 0)
			{
				v.phase2 += v.freq2 * invSr;
				if (v.phase2 >= 1.0) { v.phase2 -= std::floor(v.phase2); }
				const float s = (v.phase2 < dc2 ? 1.0f : -1.0f) * (static_cast<float>(v.env2) / 15.0f) * scale;
				if (l2) { sumL += s; }
				if (r2) { sumR += s; }
			}
			if (ch3Gain > 0.0f)
			{
				v.phase3 += v.freq3 * invSr;
				if (v.phase3 >= 1.0) { v.phase3 -= std::floor(v.phase3); }
				const int idx = std::clamp(static_cast<int>(v.phase3 * 32.0), 0, 31);
				const float s = ((static_cast<float>(kWaveTables[ch3Wave][idx]) / 7.5f) - 1.0f) * ch3Gain * scale;
				if (l3) { sumL += s; }
				if (r3) { sumR += s; }
			}
			if (v.env4 > 0)
			{
				const float nf = midiToFreq(static_cast<float>(v.key)) * 12.0f;
				v.noisePhase += nf * invSr;
				while (v.noisePhase >= 1.0)
				{
					v.noisePhase -= 1.0;
					stepGbLfsr(v.lfsr, ch4Short);
				}
				const float s = ((v.lfsr & 1u) ? -1.0f : 1.0f) * (static_cast<float>(v.env4) / 15.0f) * scale;
				if (l4) { sumL += s; }
				if (r4) { sumR += s; }
			}
		}
		outL[i] = std::tanh(sumL * mL);
		outR[i] = std::tanh(sumR * mR);
	}
}

} // namespace ol::chiptune
