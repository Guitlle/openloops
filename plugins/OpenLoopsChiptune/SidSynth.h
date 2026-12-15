/*
 * SidSynth.h - Commodore 64 MOS 6581/8580 SID CLAP Synthesizer (with original LMMS SID presets)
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

class SidSynth : public ClapSynthBase
{
public:
	SidSynth(const clap_plugin_descriptor_t* desc, const clap_host_t* host);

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
	static constexpr size_t kMaxVoices = 8;

	struct OscState
	{
		double phase = 0.0;
		uint32_t lfsr = 0x7FFFF8;
		float env = 0.0f;
		int stage = 0; // 0=Off, 1=Attack, 2=Decay, 3=Sustain, 4=Release
	};

	struct Voice
	{
		bool active = false;
		bool gate = false;
		int noteId = -1;
		int key = 60;
		float velocity = 1.0f;
		uint64_t age = 0;
		OscState osc[3]{};
		float lp = 0.0f;
		float bp = 0.0f;
	};

	std::array<Voice, kMaxVoices> m_voices{};
	uint64_t m_voiceCounter = 0;
	float m_pitchBend = 0.0f;
};

} // namespace ol::chiptune
