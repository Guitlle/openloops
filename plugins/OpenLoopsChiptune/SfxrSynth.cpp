/*
 * SfxrSynth.cpp - DrPetter Retro Game SFX CLAP Synthesizer (ported from LMMS Sfxr)
 *
 * Copyright (c) 2007 Tomas Pettersson, 2014 Wong Cho Ching, 2026 OpenLoops Studio Contributors
 * Licensed under GNU GPL v2 or later.
 */

#include "SfxrSynth.h"

#include <algorithm>
#include <cmath>

namespace ol::chiptune
{

namespace
{

enum SfxrParam : uint32_t
{
	P_WAVE = 0,
	P_ATT, P_HOLD, P_SUS, P_DEC,
	P_START_FREQ, P_MIN_FREQ, P_SLIDE, P_DSLIDE, P_VIB_DEPTH, P_VIB_SPEED,
	P_CHANGE_AMT, P_CHANGE_SPEED,
	P_SQR_DUTY, P_SQR_SWEEP,
	P_REPEAT_SPEED,
	P_PHASER_OFFSET, P_PHASER_SWEEP,
	P_LP_CUT, P_LP_SWEEP, P_LP_RES,
	P_HP_CUT, P_HP_SWEEP
};

inline float fastRandSigned(uint32_t& state)
{
	state = state * 1664525u + 1013904223u;
	return (static_cast<float>((state >> 8) & 0xFFFFu) / 32767.5f) - 1.0f;
}

const char* const kSfxrFeatures[] = {
	CLAP_PLUGIN_FEATURE_INSTRUMENT,
	CLAP_PLUGIN_FEATURE_SYNTHESIZER,
	nullptr
};

const clap_plugin_descriptor_t kSfxrDesc = {
	CLAP_VERSION,
	"com.openloops.chiptune.sfxr",
	"OpenLoops Sfxr",
	"OpenLoops Studio",
	"https://github.com/Guitlle/openloops",
	"",
	"",
	"1.0.0",
	"Classic retro 8-bit game SFX synthesizer (Pickup, Laser, Explosion, Powerup, Hit, Jump, Blip)",
	kSfxrFeatures
};

} // namespace

const clap_plugin_descriptor_t& SfxrSynth::descriptorInfo()
{
	return kSfxrDesc;
}

const std::vector<PresetDef>& SfxrSynth::factoryPresets()
{
	static const std::vector<PresetDef> kPresets = {
		{"sfxr_pickup", "Pickup / Coin", "FX", {
			{P_WAVE, 0}, {P_START_FREQ, 0.55}, {P_ATT, 0.0}, {P_HOLD, 0.08}, {P_DEC, 0.35}, {P_SUS, 0.45},
			{P_CHANGE_SPEED, 0.58}, {P_CHANGE_AMT, 0.38}, {P_SQR_DUTY, 0.5}, {P_LP_CUT, 1.0}
		}},
		{"sfxr_laser", "Laser / Shoot", "FX", {
			{P_WAVE, 0}, {P_START_FREQ, 0.68}, {P_MIN_FREQ, 0.18}, {P_SLIDE, -0.35}, {P_DSLIDE, -0.05},
			{P_SQR_DUTY, 0.35}, {P_SQR_SWEEP, -0.15}, {P_ATT, 0.0}, {P_HOLD, 0.15}, {P_DEC, 0.28}, {P_LP_CUT, 1.0}
		}},
		{"sfxr_explosion", "Explosion", "FX", {
			{P_WAVE, 3}, {P_START_FREQ, 0.22}, {P_SLIDE, -0.18}, {P_ATT, 0.0}, {P_HOLD, 0.22}, {P_DEC, 0.55}, {P_SUS, 0.65},
			{P_PHASER_OFFSET, 0.25}, {P_PHASER_SWEEP, -0.15}, {P_LP_CUT, 0.85}
		}},
		{"sfxr_powerup", "Powerup", "FX", {
			{P_WAVE, 0}, {P_START_FREQ, 0.28}, {P_SLIDE, 0.26}, {P_REPEAT_SPEED, 0.52},
			{P_ATT, 0.0}, {P_HOLD, 0.26}, {P_DEC, 0.38}, {P_SQR_DUTY, 0.45}, {P_LP_CUT, 1.0}
		}},
		{"sfxr_hit", "Hit / Hurt", "FX", {
			{P_WAVE, 3}, {P_START_FREQ, 0.42}, {P_SLIDE, -0.45}, {P_ATT, 0.0}, {P_HOLD, 0.06}, {P_DEC, 0.22},
			{P_HP_CUT, 0.15}, {P_LP_CUT, 0.9}
		}},
		{"sfxr_jump", "Jump", "FX", {
			{P_WAVE, 0}, {P_SQR_DUTY, 0.4}, {P_START_FREQ, 0.32}, {P_SLIDE, 0.22},
			{P_ATT, 0.0}, {P_HOLD, 0.16}, {P_DEC, 0.26}, {P_LP_CUT, 1.0}
		}},
		{"sfxr_blip", "Blip / Select", "FX", {
			{P_WAVE, 0}, {P_SQR_DUTY, 0.5}, {P_START_FREQ, 0.48},
			{P_ATT, 0.0}, {P_HOLD, 0.08}, {P_DEC, 0.12}, {P_HP_CUT, 0.1}, {P_LP_CUT, 1.0}
		}}
	};
	return kPresets;
}

SfxrSynth::SfxrSynth(const clap_plugin_descriptor_t* desc, const clap_host_t* host)
	: ClapSynthBase(desc, host)
{
	registerParams({
		{P_WAVE, "wave", "Waveform", "Oscillator", 0, 3, 0, true, {"Square", "Sawtooth", "Sine", "Noise"}},
		// Envelope
		{P_ATT, "att", "Attack", "Envelope", 0.0, 1.0, 0.0, false},
		{P_HOLD, "hold", "Sustain Time", "Envelope", 0.0, 1.0, 0.25, false},
		{P_SUS, "sus", "Sustain Punch", "Envelope", 0.0, 1.0, 0.0, false},
		{P_DEC, "dec", "Decay", "Envelope", 0.0, 1.0, 0.35, false},
		// Frequency
		{P_START_FREQ, "startFreq", "Start Frequency", "Pitch", 0.0, 1.0, 0.4, false},
		{P_MIN_FREQ, "minFreq", "Min Frequency", "Pitch", 0.0, 1.0, 0.0, false},
		{P_SLIDE, "slide", "Slide", "Pitch", -1.0, 1.0, 0.0, false},
		{P_DSLIDE, "dSlide", "Delta Slide", "Pitch", -1.0, 1.0, 0.0, false},
		{P_VIB_DEPTH, "vibDepth", "Vibrato Depth", "Pitch", 0.0, 1.0, 0.0, false},
		{P_VIB_SPEED, "vibSpeed", "Vibrato Speed", "Pitch", 0.0, 1.0, 0.0, false},
		// Arpeggio / Duty / Repeat
		{P_CHANGE_AMT, "changeAmt", "Change Amount", "Arp & Duty", -1.0, 1.0, 0.0, false},
		{P_CHANGE_SPEED, "changeSpeed", "Change Speed", "Arp & Duty", 0.0, 1.0, 0.0, false},
		{P_SQR_DUTY, "sqrDuty", "Square Duty", "Arp & Duty", 0.0, 1.0, 0.5, false},
		{P_SQR_SWEEP, "sqrSweep", "Duty Sweep", "Arp & Duty", -1.0, 1.0, 0.0, false},
		{P_REPEAT_SPEED, "repeatSpeed", "Repeat Speed", "Arp & Duty", 0.0, 1.0, 0.0, false},
		// Phaser & Filter
		{P_PHASER_OFFSET, "phaserOffset", "Phaser Offset", "FX & Filter", -1.0, 1.0, 0.0, false},
		{P_PHASER_SWEEP, "phaserSweep", "Phaser Sweep", "FX & Filter", -1.0, 1.0, 0.0, false},
		{P_LP_CUT, "lpCut", "LP Cutoff", "FX & Filter", 0.0, 1.0, 1.0, false},
		{P_LP_SWEEP, "lpSweep", "LP Sweep", "FX & Filter", -1.0, 1.0, 0.0, false},
		{P_LP_RES, "lpRes", "LP Resonance", "FX & Filter", 0.0, 1.0, 0.0, false},
		{P_HP_CUT, "hpCut", "HP Cutoff", "FX & Filter", 0.0, 1.0, 0.0, false},
		{P_HP_SWEEP, "hpSweep", "HP Sweep", "FX & Filter", -1.0, 1.0, 0.0, false}
	});
	registerPresets(factoryPresets());
}

void SfxrSynth::onActivate(double /*sampleRate*/) { onReset(); }

void SfxrSynth::onReset()
{
	for (auto& v : m_voices) { v = Voice{}; }
}

void SfxrSynth::initVoice(Voice& v, int key, float velocity, bool restart)
{
	const float pitchScale = std::pow(2.0f, (static_cast<float>(key) - 60.0f) / 12.0f);
	const float startF = static_cast<float>(paramValue(P_START_FREQ));
	const float minF = static_cast<float>(paramValue(P_MIN_FREQ));
	const float slide = static_cast<float>(paramValue(P_SLIDE));
	const float dSlide = static_cast<float>(paramValue(P_DSLIDE));

	v.fperiod = 100.0 / (startF * startF * pitchScale + 0.001);
	v.period = std::max(8, static_cast<int>(v.fperiod));
	v.fmaxperiod = 100.0 / (minF * minF + 0.001);
	v.fslide = 1.0 - std::pow(static_cast<double>(slide), 3.0) * 0.01;
	v.fdslide = -std::pow(static_cast<double>(dSlide), 3.0) * 0.000001;
	v.squareDuty = 0.5f - static_cast<float>(paramValue(P_SQR_DUTY)) * 0.5f;
	v.squareSlide = -static_cast<float>(paramValue(P_SQR_SWEEP)) * 0.00005f;

	const float chAmt = static_cast<float>(paramValue(P_CHANGE_AMT));
	v.arpMod = (chAmt >= 0.0f)
		? (1.0 - std::pow(static_cast<double>(chAmt), 2.0) * 0.9)
		: (1.0 + std::pow(static_cast<double>(chAmt), 2.0) * 10.0);
	v.arpTime = 0;
	const float chSpd = static_cast<float>(paramValue(P_CHANGE_SPEED));
	v.arpLimit = (chSpd >= 0.999f) ? 0 : static_cast<int>(std::pow(1.0f - chSpd, 2.0f) * 20000.0f + 32.0f);

	if (!restart)
	{
		v.active = true;
		v.key = key;
		v.velocity = std::clamp(velocity, 0.05f, 1.0f);
		v.phase = 0;
		v.fltp = 0.0f;
		v.fltdp = 0.0f;
		const float lpCut = static_cast<float>(paramValue(P_LP_CUT));
		v.fltw = std::pow(lpCut, 3.0f) * 0.1f;
		v.fltwD = 1.0f + static_cast<float>(paramValue(P_LP_SWEEP)) * 0.0001f;
		v.fltdmp = 5.0f / (1.0f + std::pow(static_cast<float>(paramValue(P_LP_RES)), 2.0f) * 20.0f) * (0.01f + v.fltw);
		if (v.fltdmp > 0.8f) { v.fltdmp = 0.8f; }
		v.fltphp = 0.0f;
		v.flthp = std::pow(static_cast<float>(paramValue(P_HP_CUT)), 2.0f) * 0.1f;
		v.flthpD = 1.0f + static_cast<float>(paramValue(P_HP_SWEEP)) * 0.0003f;

		v.vibPhase = 0.0f;
		v.vibSpeed = std::pow(static_cast<float>(paramValue(P_VIB_SPEED)), 2.0f) * 0.01f;
		v.vibAmp = static_cast<float>(paramValue(P_VIB_DEPTH)) * 0.5f;

		v.envVol = 0.0f;
		v.envStage = 0;
		v.envTime = 0;
		const float att = static_cast<float>(paramValue(P_ATT));
		const float hold = static_cast<float>(paramValue(P_HOLD));
		const float dec = static_cast<float>(paramValue(P_DEC));
		v.envLength[0] = static_cast<int>(att * att * 100000.0f);
		v.envLength[1] = static_cast<int>(hold * hold * 100000.0f);
		v.envLength[2] = std::max(128, static_cast<int>(dec * dec * 100000.0f));

		const float phOff = static_cast<float>(paramValue(P_PHASER_OFFSET));
		const float phSwp = static_cast<float>(paramValue(P_PHASER_SWEEP));
		v.fphase = std::pow(phOff, 2.0f) * 1020.0f;
		if (phOff < 0.0f) { v.fphase = -v.fphase; }
		v.fdphase = std::pow(phSwp, 2.0f) * 1.0f;
		if (phSwp < 0.0f) { v.fdphase = -v.fdphase; }
		v.iphase = std::min(1023, std::abs(static_cast<int>(v.fphase)));
		v.ipp = 0;
		std::fill(std::begin(v.phaserBuf), std::end(v.phaserBuf), 0.0f);

		v.rng = 0x1337BEEFu ^ static_cast<uint32_t>(m_voiceCounter * 2654435761u);
		for (int i = 0; i < 32; ++i) { v.noiseBuf[i] = fastRandSigned(v.rng); }

		v.repTime = 0;
		const float repSpd = static_cast<float>(paramValue(P_REPEAT_SPEED));
		v.repLimit = (repSpd <= 0.0001f) ? 0 : static_cast<int>(std::pow(1.0f - repSpd, 2.0f) * 20000.0f + 32.0f);
	}
}

void SfxrSynth::onNoteOn(int noteId, int key, float velocity)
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
	slot->noteId = noteId;
	slot->age = ++m_voiceCounter;
	initVoice(*slot, key, velocity, false);
}

void SfxrSynth::onNoteOff(int /*noteId*/, int /*key*/)
{
	// Sfxr is a one-shot retro SFX generator that runs through its Attack/Sustain/Decay envelope
}

void SfxrSynth::renderAudio(float* outL, float* outR, uint32_t numFrames)
{
	const int wave = std::clamp(paramInt(P_WAVE), 0, 3);
	const float susPunch = static_cast<float>(paramValue(P_SUS));
	const float lpCut = static_cast<float>(paramValue(P_LP_CUT));

	for (uint32_t i = 0; i < numFrames; ++i)
	{
		float mix = 0.0f;
		for (auto& v : m_voices)
		{
			if (!v.active) { continue; }

			++v.repTime;
			if (v.repLimit != 0 && v.repTime >= v.repLimit)
			{
				v.repTime = 0;
				initVoice(v, v.key, v.velocity, true);
			}

			++v.arpTime;
			if (v.arpLimit != 0 && v.arpTime >= v.arpLimit)
			{
				v.arpLimit = 0;
				v.fperiod *= v.arpMod;
			}

			v.fslide += v.fdslide;
			v.fperiod = std::clamp(v.fperiod * v.fslide, 8.0, 1000000.0);
			if (v.fperiod > v.fmaxperiod)
			{
				v.fperiod = v.fmaxperiod;
				if (paramValue(P_MIN_FREQ) > 0.0) { v.active = false; continue; }
			}

			double rfperiod = v.fperiod;
			if (v.vibAmp > 0.0f)
			{
				v.vibPhase += v.vibSpeed;
				rfperiod = v.fperiod * (1.0 + std::sin(v.vibPhase) * v.vibAmp);
			}
			v.period = std::clamp(static_cast<int>(rfperiod), 8, 1000000);

			v.squareDuty = std::clamp(v.squareDuty + v.squareSlide, 0.0f, 0.5f);

			++v.envTime;
			while (v.envStage < 3 && v.envTime > v.envLength[v.envStage])
			{
				v.envTime = 0;
				++v.envStage;
			}
			if (v.envStage >= 3) { v.active = false; continue; }

			if (v.envStage == 0)
			{
				v.envVol = (v.envLength[0] > 0) ? (static_cast<float>(v.envTime) / static_cast<float>(v.envLength[0])) : 1.0f;
			}
			else if (v.envStage == 1)
			{
				const float t = (v.envLength[1] > 0) ? (static_cast<float>(v.envTime) / static_cast<float>(v.envLength[1])) : 1.0f;
				v.envVol = 1.0f + std::pow(1.0f - t, 1.0f) * 2.0f * susPunch;
			}
			else
			{
				v.envVol = 1.0f - (static_cast<float>(v.envTime) / static_cast<float>(v.envLength[2]));
			}

			v.fphase += v.fdphase;
			v.iphase = std::min(1023, std::abs(static_cast<int>(v.fphase)));

			if (v.flthpD != 0.0f)
			{
				v.flthp = std::clamp(v.flthp * v.flthpD, 0.00001f, 0.1f);
			}

			float ssample = 0.0f;
			// 8x internal supersampling (authentic DrPetter sfxr loop)
			for (int si = 0; si < 8; ++si)
			{
				++v.phase;
				if (v.phase >= v.period)
				{
					v.phase %= v.period;
					if (wave == 3)
					{
						for (int n = 0; n < 32; ++n) { v.noiseBuf[n] = fastRandSigned(v.rng); }
					}
				}
				const float fp = static_cast<float>(v.phase) / static_cast<float>(v.period);
				float sample = 0.0f;
				switch (wave)
				{
					case 0: sample = (fp < v.squareDuty) ? 0.5f : -0.5f; break;
					case 1: sample = 1.0f - fp * 2.0f; break;
					case 2: sample = std::sin(fp * 6.28318530718f); break;
					case 3: sample = v.noiseBuf[std::clamp(v.phase * 32 / v.period, 0, 31)]; break;
				}

				const float pp = v.fltp;
				v.fltw = std::clamp(v.fltw * v.fltwD, 0.0f, 0.1f);
				if (lpCut < 0.999f)
				{
					v.fltdp += (sample - v.fltp) * v.fltw;
					v.fltdp -= v.fltdp * v.fltdmp;
				}
				else
				{
					v.fltp = sample;
					v.fltdp = 0.0f;
				}
				v.fltp += v.fltdp;

				v.fltphp += v.fltp - pp;
				v.fltphp -= v.fltphp * v.flthp;
				sample = v.fltphp;

				v.phaserBuf[v.ipp & 1023] = sample;
				sample += v.phaserBuf[(v.ipp - v.iphase + 1024) & 1023];
				v.ipp = (v.ipp + 1) & 1023;

				ssample += sample * v.envVol;
			}
			mix += (ssample / 8.0f) * 0.35f * v.velocity;
		}
		const float s = std::tanh(mix);
		outL[i] = s;
		outR[i] = s;
	}
}

} // namespace ol::chiptune
