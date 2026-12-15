/*
 * NesSynth.h - Authentic NES 2A03 APU CLAP Synthesizer (ported from LMMS Nescaline)
 *
 * Copyright (c) 2014 Vesa Kivimäki, 2026 OpenLoops Studio Contributors
 * Licensed under GNU GPL v2 or later.
 */

#pragma once

#include <array>
#include <cstdint>

#include "ClapSynthBase.h"

namespace ol::chiptune
{

class NesSynth : public ClapSynthBase
{
public:
	NesSynth(const clap_plugin_descriptor_t* desc, const clap_host_t* host);

	static const clap_plugin_descriptor_t& descriptorInfo();
	static const std::vector<PresetDef>& factoryPresets();

protected:
	void onActivate(double sampleRate) override;
	void onReset() override;
	void onNoteOn(int noteId, int key, float velocity) override;
	void onNoteOff(int noteId, int key) override;
	void onPitchBend(float semitones) override;
	void renderAudio(float* outL, float* outR, uint32_t numFrames) override;

private:
	static constexpr size_t kMaxVoices = 12;

	struct Voice
	{
		bool active = false;
		bool releasing = false;
		int noteId = -1;
		int key = 60;
		float velocity = 1.0f;
		float releaseGain = 1.0f;
		uint64_t age = 0;

		double phase1 = 0.0;
		double phase2 = 0.0;
		double phase3 = 0.0;
		double noisePhase = 0.0;
		double vibPhase = 0.0;
		double envTimer = 0.0;
		double sweepTimer = 0.0;

		int env1 = 15;
		int env2 = 15;
		int env4 = 15;
		float freq1 = 440.0f;
		float freq2 = 440.0f;
		float freq3 = 440.0f;
		int noiseIdx = 0;
		uint16_t lfsr = 1;
		float lastOut = 0.0f;
	};

	std::array<Voice, kMaxVoices> m_voices{};
	uint64_t m_voiceCounter = 0;
	float m_pitchBend = 0.0f;
};

} // namespace ol::chiptune
