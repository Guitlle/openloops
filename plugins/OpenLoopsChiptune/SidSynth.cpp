/*
 * SidSynth.cpp - Commodore 64 MOS 6581/8580 SID CLAP Synthesizer (with original LMMS SID presets)
 *
 * Copyright (c) 2026 OpenLoops Studio Contributors
 * Licensed under GNU GPL v2 or later.
 */

#include "SidSynth.h"

#include <algorithm>
#include <cmath>

namespace ol::chiptune
{

namespace
{

enum SidParam : uint32_t
{
	// Voice 0
	P_A0 = 0, P_D0, P_S0, P_R0, P_PW0, P_CRS0, P_WF0, P_SYNC0, P_RING0, P_FLT0, P_TEST0,
	// Voice 1
	P_A1, P_D1, P_S1, P_R1, P_PW1, P_CRS1, P_WF1, P_SYNC1, P_RING1, P_FLT1, P_TEST1,
	// Voice 2
	P_A2, P_D2, P_S2, P_R2, P_PW2, P_CRS2, P_WF2, P_SYNC2, P_RING2, P_FLT2, P_TEST2,
	// Filter & Global
	P_FLT_FC, P_FLT_RES, P_FLT_MODE, P_V3_OFF, P_CHIP, P_VOL
};

// Authentic MOS 6581/8580 ADSR timing tables (seconds)
constexpr float kSidAttackSec[16] = {
	0.002f, 0.008f, 0.016f, 0.024f, 0.038f, 0.056f, 0.068f, 0.080f,
	0.100f, 0.250f, 0.500f, 0.800f, 1.000f, 3.000f, 5.000f, 8.000f
};
constexpr float kSidDecayRelSec[16] = {
	0.006f, 0.024f, 0.048f, 0.072f, 0.114f, 0.168f, 0.204f, 0.240f,
	0.300f, 0.750f, 1.500f, 2.400f, 3.000f, 9.000f, 15.00f, 24.00f
};

inline float midiToFreq(float note)
{
	return 440.0f * std::pow(2.0f, (note - 69.0f) / 12.0f);
}

inline void stepSidNoise(uint32_t& lfsr)
{
	const uint32_t bit = ((lfsr >> 22) ^ (lfsr >> 17)) & 1u;
	lfsr = ((lfsr << 1) | bit) & 0x7FFFFFu;
	if (lfsr == 0) { lfsr = 0x7FFFF8u; }
}

const char* const kSidFeatures[] = {
	CLAP_PLUGIN_FEATURE_INSTRUMENT,
	CLAP_PLUGIN_FEATURE_SYNTHESIZER,
	nullptr
};

const clap_plugin_descriptor_t kSidDesc = {
	CLAP_VERSION,
	"com.openloops.chiptune.sid",
	"OpenLoops SID",
	"OpenLoops Studio",
	"https://github.com/Guitlle/openloops",
	"",
	"",
	"1.0.0",
	"Commodore 64 MOS 6581/8580 3-voice SID synthesizer (with original LMMS SID presets)",
	kSidFeatures
};

} // namespace

const clap_plugin_descriptor_t& SidSynth::descriptorInfo()
{
	return kSidDesc;
}

const std::vector<PresetDef>& SidSynth::factoryPresets()
{
	// Exact parameter values extracted from LMMS data/presets/SID/*.xpf
	// LMMS waveform index: 0=Pulse, 1=Triangle, 2=Saw, 3=Noise
	static const std::vector<PresetDef> kPresets = {
		{"sid_bass", "Bass (LMMS)", "Bass", {
			{P_A0, 1}, {P_D0, 8}, {P_S0, 6}, {P_R0, 6}, {P_PW0, 2048}, {P_CRS0, -12}, {P_WF0, 2}, {P_TEST0, 0},
			{P_A1, 2}, {P_D1, 8}, {P_S1, 0}, {P_R1, 7}, {P_PW1, 2048}, {P_CRS1, 0}, {P_WF1, 1}, {P_TEST1, 1},
			{P_A2, 0}, {P_D2, 0}, {P_S2, 5}, {P_R2, 5}, {P_PW2, 2048}, {P_CRS2, 0}, {P_WF2, 2}, {P_TEST2, 1},
			{P_FLT_FC, 1024}, {P_FLT_RES, 8}, {P_FLT_MODE, 2}, {P_V3_OFF, 0}, {P_CHIP, 1}, {P_VOL, 15}
		}},
		{"sid_cheesy_guitar", "Cheesy Guitar (LMMS)", "Lead", {
			{P_A0, 0}, {P_D0, 8}, {P_S0, 15}, {P_R0, 8}, {P_PW0, 2048}, {P_WF0, 2},
			{P_A1, 0}, {P_D1, 7}, {P_S1, 15}, {P_R1, 8}, {P_PW1, 2048}, {P_WF1, 0},
			{P_A2, 8}, {P_D2, 8}, {P_S2, 15}, {P_R2, 8}, {P_PW2, 2048}, {P_WF2, 1},
			{P_FLT_FC, 1024}, {P_FLT_RES, 8}, {P_FLT_MODE, 2}, {P_V3_OFF, 1}, {P_CHIP, 1}, {P_VOL, 15}
		}},
		{"sid_lead", "Lead (LMMS)", "Lead", {
			{P_A0, 0}, {P_D0, 8}, {P_S0, 15}, {P_R0, 8}, {P_PW0, 2048}, {P_CRS0, 0}, {P_WF0, 1}, {P_RING0, 1},
			{P_A1, 0}, {P_D1, 8}, {P_S1, 15}, {P_R1, 8}, {P_PW1, 2048}, {P_CRS1, 12}, {P_WF1, 1},
			{P_A2, 0}, {P_D2, 8}, {P_S2, 15}, {P_R2, 8}, {P_PW2, 0}, {P_CRS2, 0}, {P_WF2, 2},
			{P_FLT_FC, 1782}, {P_FLT_RES, 0}, {P_FLT_MODE, 2}, {P_V3_OFF, 0}, {P_CHIP, 1}, {P_VOL, 15}
		}},
		{"sid_mad_mind", "Mad Mind (LMMS)", "Lead", {
			{P_A0, 0}, {P_D0, 8}, {P_S0, 15}, {P_R0, 8}, {P_PW0, 2048}, {P_WF0, 2},
			{P_A1, 0}, {P_D1, 7}, {P_S1, 15}, {P_R1, 8}, {P_PW1, 2048}, {P_WF1, 0},
			{P_A2, 8}, {P_D2, 8}, {P_S2, 15}, {P_R2, 8}, {P_PW2, 2048}, {P_WF2, 1},
			{P_FLT_FC, 1024}, {P_FLT_RES, 8}, {P_FLT_MODE, 2}, {P_V3_OFF, 1}, {P_CHIP, 1}, {P_VOL, 15}
		}},
		{"sid_overdrive", "Overdrive (LMMS)", "Lead", {
			{P_A0, 0}, {P_D0, 8}, {P_S0, 15}, {P_R0, 8}, {P_PW0, 2048}, {P_WF0, 2},
			{P_A1, 0}, {P_D1, 8}, {P_S1, 15}, {P_R1, 8}, {P_PW1, 2048}, {P_WF1, 1},
			{P_A2, 8}, {P_D2, 8}, {P_S2, 15}, {P_R2, 8}, {P_PW2, 2048}, {P_WF2, 1},
			{P_FLT_FC, 1096}, {P_FLT_RES, 8}, {P_FLT_MODE, 2}, {P_V3_OFF, 1}, {P_CHIP, 1}, {P_VOL, 15}
		}},
		{"sid_pad", "Pad (LMMS)", "Pad", {
			{P_A0, 2}, {P_D0, 8}, {P_S0, 14}, {P_R0, 5}, {P_PW0, 2048}, {P_WF0, 1},
			{P_A1, 8}, {P_D1, 8}, {P_S1, 12}, {P_R1, 7}, {P_PW1, 2048}, {P_WF1, 2},
			{P_A2, 4}, {P_D2, 0}, {P_S2, 1}, {P_R2, 0}, {P_PW2, 2048}, {P_WF2, 3},
			{P_FLT_FC, 1024}, {P_FLT_RES, 8}, {P_FLT_MODE, 2}, {P_V3_OFF, 1}, {P_CHIP, 1}, {P_VOL, 15}
		}}
	};
	return kPresets;
}

SidSynth::SidSynth(const clap_plugin_descriptor_t* desc, const clap_host_t* host)
	: ClapSynthBase(desc, host)
{
	const std::vector<const char*> wfLabels = {"Pulse", "Triangle", "Sawtooth", "Noise"};
	registerParams({
		// Voice 1
		{P_A0, "attack0", "V1 Attack", "Voice 1", 0, 15, 0, true},
		{P_D0, "decay0", "V1 Decay", "Voice 1", 0, 15, 8, true},
		{P_S0, "sustain0", "V1 Sustain", "Voice 1", 0, 15, 15, true},
		{P_R0, "release0", "V1 Release", "Voice 1", 0, 15, 8, true},
		{P_PW0, "pulsewidth0", "V1 Pulse Width", "Voice 1", 0, 4095, 2048, true},
		{P_CRS0, "coarse0", "V1 Coarse", "Voice 1", -24, 24, 0, true},
		{P_WF0, "waveform0", "V1 Waveform", "Voice 1", 0, 3, 2, true, wfLabels},
		{P_SYNC0, "sync0", "V1 Sync", "Voice 1", 0, 1, 0, true},
		{P_RING0, "ringmod0", "V1 Ring Mod", "Voice 1", 0, 1, 0, true},
		{P_FLT0, "filtered0", "V1 Filtered", "Voice 1", 0, 1, 0, true},
		{P_TEST0, "test0", "V1 Test (Mute)", "Voice 1", 0, 1, 0, true},
		// Voice 2
		{P_A1, "attack1", "V2 Attack", "Voice 2", 0, 15, 0, true},
		{P_D1, "decay1", "V2 Decay", "Voice 2", 0, 15, 8, true},
		{P_S1, "sustain1", "V2 Sustain", "Voice 2", 0, 15, 15, true},
		{P_R1, "release1", "V2 Release", "Voice 2", 0, 15, 8, true},
		{P_PW1, "pulsewidth1", "V2 Pulse Width", "Voice 2", 0, 4095, 2048, true},
		{P_CRS1, "coarse1", "V2 Coarse", "Voice 2", -24, 24, 0, true},
		{P_WF1, "waveform1", "V2 Waveform", "Voice 2", 0, 3, 1, true, wfLabels},
		{P_SYNC1, "sync1", "V2 Sync", "Voice 2", 0, 1, 0, true},
		{P_RING1, "ringmod1", "V2 Ring Mod", "Voice 2", 0, 1, 0, true},
		{P_FLT1, "filtered1", "V2 Filtered", "Voice 2", 0, 1, 0, true},
		{P_TEST1, "test1", "V2 Test (Mute)", "Voice 2", 0, 1, 0, true},
		// Voice 3
		{P_A2, "attack2", "V3 Attack", "Voice 3", 0, 15, 0, true},
		{P_D2, "decay2", "V3 Decay", "Voice 3", 0, 15, 8, true},
		{P_S2, "sustain2", "V3 Sustain", "Voice 3", 0, 15, 15, true},
		{P_R2, "release2", "V3 Release", "Voice 3", 0, 15, 8, true},
		{P_PW2, "pulsewidth2", "V3 Pulse Width", "Voice 3", 0, 4095, 2048, true},
		{P_CRS2, "coarse2", "V3 Coarse", "Voice 3", -24, 24, 0, true},
		{P_WF2, "waveform2", "V3 Waveform", "Voice 3", 0, 3, 0, true, wfLabels},
		{P_SYNC2, "sync2", "V3 Sync", "Voice 3", 0, 1, 0, true},
		{P_RING2, "ringmod2", "V3 Ring Mod", "Voice 3", 0, 1, 0, true},
		{P_FLT2, "filtered2", "V3 Filtered", "Voice 3", 0, 1, 0, true},
		{P_TEST2, "test2", "V3 Test (Mute)", "Voice 3", 0, 1, 0, true},
		// Filter & Global
		{P_FLT_FC, "filterFC", "Filter Cutoff", "Filter & Chip", 0, 2047, 1024, true},
		{P_FLT_RES, "filterResonance", "Filter Resonance", "Filter & Chip", 0, 15, 8, true},
		{P_FLT_MODE, "filterMode", "Filter Mode", "Filter & Chip", 0, 2, 2, true, {"HighPass", "BandPass", "LowPass"}},
		{P_V3_OFF, "voice3Off", "Voice 3 Off", "Filter & Chip", 0, 1, 0, true},
		{P_CHIP, "chipModel", "Chip Model", "Filter & Chip", 0, 1, 1, true, {"MOS 6581", "MOS 8580"}},
		{P_VOL, "volume", "Master Volume", "Filter & Chip", 0, 15, 15, true}
	});
	registerPresets(factoryPresets());
}

void SidSynth::onActivate(double /*sampleRate*/) { onReset(); }

void SidSynth::onReset()
{
	for (auto& v : m_voices) { v = Voice{}; }
	m_pitchBend = 0.0f;
}

void SidSynth::onNoteOn(int noteId, int key, float velocity)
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
	slot->gate = true;
	slot->noteId = noteId;
	slot->key = key;
	slot->velocity = std::clamp(velocity, 0.05f, 1.0f);
	slot->age = ++m_voiceCounter;
	for (int o = 0; o < 3; ++o)
	{
		slot->osc[o].stage = 1; // Attack
		slot->osc[o].env = 0.0f;
	}
}

void SidSynth::onNoteOff(int noteId, int key)
{
	for (auto& v : m_voices)
	{
		if (v.active && v.gate && ((noteId >= 0 && v.noteId == noteId) || v.key == key))
		{
			v.gate = false;
			for (int o = 0; o < 3; ++o)
			{
				if (v.osc[o].stage != 0) { v.osc[o].stage = 4; } // Release
			}
		}
	}
}

void SidSynth::onPitchBend(float semitones) { m_pitchBend = semitones; }

void SidSynth::renderAudio(float* outL, float* outR, uint32_t numFrames)
{
	const float sr = static_cast<float>(sampleRate());
	const float invSr = 1.0f / sr;

	const int atk[3] = {paramInt(P_A0), paramInt(P_A1), paramInt(P_A2)};
	const int dec[3] = {paramInt(P_D0), paramInt(P_D1), paramInt(P_D2)};
	const float sus[3] = {paramInt(P_S0) / 15.0f, paramInt(P_S1) / 15.0f, paramInt(P_S2) / 15.0f};
	const int rel[3] = {paramInt(P_R0), paramInt(P_R1), paramInt(P_R2)};
	const float pw[3] = {
		std::clamp(paramInt(P_PW0) / 4095.0f, 0.02f, 0.98f),
		std::clamp(paramInt(P_PW1) / 4095.0f, 0.02f, 0.98f),
		std::clamp(paramInt(P_PW2) / 4095.0f, 0.02f, 0.98f)
	};
	const int crs[3] = {paramInt(P_CRS0), paramInt(P_CRS1), paramInt(P_CRS2)};
	const int wf[3] = {paramInt(P_WF0), paramInt(P_WF1), paramInt(P_WF2)};
	const bool sync[3] = {paramBool(P_SYNC0), paramBool(P_SYNC1), paramBool(P_SYNC2)};
	const bool ring[3] = {paramBool(P_RING0), paramBool(P_RING1), paramBool(P_RING2)};
	const bool flt[3] = {paramBool(P_FLT0), paramBool(P_FLT1), paramBool(P_FLT2)};
	const bool test[3] = {paramBool(P_TEST0), paramBool(P_TEST1), paramBool(P_TEST2)};

	const float fcHz = 30.0f + (static_cast<float>(paramInt(P_FLT_FC)) / 2047.0f) * 11500.0f;
	const float fCoeff = std::min(0.85f, 2.0f * std::sin(3.14159265f * std::min(fcHz, sr * 0.4f) / sr));
	const float qDamp = std::max(0.15f, 1.0f - (static_cast<float>(paramInt(P_FLT_RES)) / 15.0f) * 0.85f);
	const int fltMode = paramInt(P_FLT_MODE); // 0=HP, 1=BP, 2=LP
	const bool v3Off = paramBool(P_V3_OFF);
	const bool is6581 = (paramInt(P_CHIP) == 0);
	const float masterVol = (static_cast<float>(paramInt(P_VOL)) / 15.0f) * 0.22f;

	for (uint32_t i = 0; i < numFrames; ++i)
	{
		float mix = 0.0f;
		for (auto& v : m_voices)
		{
			if (!v.active) { continue; }

			bool anyOscAlive = false;
			bool wrapped[3] = {false, false, false};
			double prevPhase[3] = {v.osc[0].phase, v.osc[1].phase, v.osc[2].phase};

			// Step oscillator phases first (so hard sync & ring mod use current-sample partner phase)
			for (int o = 0; o < 3; ++o)
			{
				if (test[o]) { continue; }
				const float freq = midiToFreq(static_cast<float>(v.key + crs[o]) + m_pitchBend);
				v.osc[o].phase += freq * invSr;
				if (v.osc[o].phase >= 1.0)
				{
					v.osc[o].phase -= std::floor(v.osc[o].phase);
					wrapped[o] = true;
					if (wf[o] == 3) { stepSidNoise(v.osc[o].lfsr); }
				}
			}
			// Hard sync: V0 synced by V2, V1 synced by V0, V2 synced by V1
			const int modSrc[3] = {2, 0, 1};
			for (int o = 0; o < 3; ++o)
			{
				if (sync[o] && wrapped[modSrc[o]]) { v.osc[o].phase = 0.0; }
			}

			float toFilter = 0.0f;
			float dry = 0.0f;
			for (int o = 0; o < 3; ++o)
			{
				auto& os = v.osc[o];
				// Step ADSR envelope
				if (os.stage == 1)
				{
					os.env += invSr / kSidAttackSec[std::clamp(atk[o], 0, 15)];
					if (os.env >= 1.0f) { os.env = 1.0f; os.stage = 2; }
				}
				else if (os.stage == 2)
				{
					const float target = sus[o];
					os.env -= invSr / kSidDecayRelSec[std::clamp(dec[o], 0, 15)];
					if (os.env <= target) { os.env = target; os.stage = 3; }
				}
				else if (os.stage == 4)
				{
					os.env -= invSr / kSidDecayRelSec[std::clamp(rel[o], 0, 15)];
					if (os.env <= 0.0005f) { os.env = 0.0f; os.stage = 0; }
				}
				if (os.stage != 0) { anyOscAlive = true; }
				if (test[o] || (o == 2 && v3Off) || os.env <= 0.0f) { continue; }

				const float ph = static_cast<float>(os.phase);
				float sample = 0.0f;
				switch (wf[o])
				{
					case 0: // Pulse
						sample = (ph < pw[o]) ? 1.0f : -1.0f;
						break;
					case 1: // Triangle (with optional SID ring modulation by partner MSB)
					{
						float tri = (ph < 0.5f) ? (4.0f * ph - 1.0f) : (3.0f - 4.0f * ph);
						if (ring[o] && prevPhase[modSrc[o]] >= 0.5) { tri = -tri; }
						sample = tri;
						break;
					}
					case 2: // Sawtooth
						sample = 2.0f * ph - 1.0f;
						break;
					case 3: // 23-bit LFSR Noise
						sample = (static_cast<float>((os.lfsr >> 15) & 0xFFu) / 127.5f) - 1.0f;
						break;
				}
				sample *= os.env;
				if (flt[o]) { toFilter += sample; }
				else { dry += sample; }
			}

			if (!anyOscAlive && !v.gate)
			{
				v.active = false;
				continue;
			}

			// Multimode State-Variable SID filter (with 6581 warm saturation & stability clamp)
			const float fltIn = is6581 ? std::tanh(toFilter * 1.15f) : toFilter;
			const float hp = fltIn - v.lp - qDamp * v.bp;
			v.bp = std::clamp(v.bp + fCoeff * hp, -4.0f, 4.0f);
			v.lp = std::clamp(v.lp + fCoeff * v.bp, -4.0f, 4.0f);
			const float fltOut = (fltMode == 0) ? hp : ((fltMode == 1) ? v.bp : v.lp);

			mix += (dry + fltOut) * v.velocity;
		}
		const float s = std::tanh(mix * masterVol);
		outL[i] = s;
		outR[i] = s;
	}
}

} // namespace ol::chiptune
