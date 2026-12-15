/*
 * FreeBoySynth.h - Authentic Game Boy DMG PAPU CLAP Synthesizer
 *
 * Copyright (c) 2026 OpenLoops Studio Contributors
 * Licensed under GNU GPL v2 or later.
 */

#pragma once

#include <array>
#include <cstdint>

#include "ClapSynthBase.h"

namespace ol::chiptune
{

class FreeBoySynth : public ClapSynthBase
{
public:
	FreeBoySynth(const clap_plugin_descriptor_t* desc, const clap_host_t* host);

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
		double clockAccum = 0.0;
		int clockTick = 0;

		float freq1 = 440.0f;
		float freq2 = 440.0f;
		float freq3 = 440.0f;
		int env1 = 15;
		int env2 = 15;
		int env4 = 15;
		uint16_t lfsr = 0x7FFF;
	};

	std::array<Voice, kMaxVoices> m_voices{};
	uint64_t m_voiceCounter = 0;
	float m_pitchBend = 0.0f;
};

} // namespace ol::chiptune
