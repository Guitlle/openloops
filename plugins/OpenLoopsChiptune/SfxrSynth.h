/*
 * SfxrSynth.h - DrPetter Retro Game SFX CLAP Synthesizer (ported from LMMS Sfxr)
 *
 * Copyright (c) 2007 Tomas Pettersson, 2014 Wong Cho Ching, 2026 OpenLoops Studio Contributors
 * Licensed under GNU GPL v2 or later.
 */

#pragma once

#include <array>
#include <cstdint>

#include "ClapSynthBase.h"

namespace ol::chiptune
{

class SfxrSynth : public ClapSynthBase
{
public:
	SfxrSynth(const clap_plugin_descriptor_t* desc, const clap_host_t* host);

	static const clap_plugin_descriptor_t& descriptorInfo();
	static const std::vector<PresetDef>& factoryPresets();

protected:
	void onActivate(double sampleRate) override;
	void onReset() override;
	void onNoteOn(int noteId, int key, float velocity) override;
	void onNoteOff(int noteId, int key) override;
	void renderAudio(float* outL, float* outR, uint32_t numFrames) override;

private:
	static constexpr size_t kMaxVoices = 8;

	struct Voice
	{
		bool active = false;
		int noteId = -1;
		int key = 60;
		float velocity = 1.0f;
		uint64_t age = 0;

		int phase = 0;
		double fperiod = 100.0;
		double fmaxperiod = 100.0;
		double fslide = 1.0;
		double fdslide = 0.0;
		int period = 100;
		float squareDuty = 0.5f;
		float squareSlide = 0.0f;

		int envStage = 0;
		int envTime = 0;
		int envLength[3] = {0, 1000, 1000};
		float envVol = 0.0f;

		float fltp = 0.0f;
		float fltdp = 0.0f;
		float fltw = 0.1f;
		float fltwD = 1.0f;
		float fltdmp = 0.5f;
		float fltphp = 0.0f;
		float flthp = 0.0f;
		float flthpD = 1.0f;

		float vibPhase = 0.0f;
		float vibSpeed = 0.0f;
		float vibAmp = 0.0f;

		int arpTime = 0;
		int arpLimit = 0;
		double arpMod = 1.0;

		int repTime = 0;
		int repLimit = 0;

		float fphase = 0.0f;
		float fdphase = 0.0f;
		int iphase = 0;
		int ipp = 0;
		float phaserBuf[1024]{};
		float noiseBuf[32]{};
		uint32_t rng = 0x12345678u;
	};

	void initVoice(Voice& v, int key, float velocity, bool restart);

	std::array<Voice, kMaxVoices> m_voices{};
	uint64_t m_voiceCounter = 0;
};

} // namespace ol::chiptune
