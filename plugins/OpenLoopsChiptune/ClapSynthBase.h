/*
 * ClapSynthBase.h - Shared zero-dependency RT-safe CLAP synth base class
 *
 * Copyright (c) 2026 OpenLoops Studio Contributors
 * Licensed under GNU GPL v2 or later.
 */

#pragma once

#include <atomic>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include <clap/clap.h>

namespace ol::chiptune
{

struct ParamDef
{
	uint32_t id = 0;
	const char* key = "";
	const char* name = "";
	const char* module = "";
	double minVal = 0.0;
	double maxVal = 1.0;
	double defaultVal = 0.0;
	bool stepped = false;
	std::vector<const char*> enumLabels;
};

struct PresetDef
{
	const char* id = "";
	const char* name = "";
	const char* category = "Synth";
	std::vector<std::pair<uint32_t, double>> values;
};

class ClapSynthBase
{
public:
	ClapSynthBase(const clap_plugin_descriptor_t* desc, const clap_host_t* host);
	virtual ~ClapSynthBase() = default;

	const clap_plugin_t* clapPlugin() const { return &m_plugin; }
	const clap_plugin_descriptor_t* descriptor() const { return m_desc; }
	const clap_host_t* host() const { return m_host; }

	const std::vector<ParamDef>& paramDefs() const { return m_paramDefs; }
	const std::vector<PresetDef>& presetDefs() const { return m_presets; }
	double getParam(uint32_t id) const;
	bool loadPresetById(const char* loadKey);

	static ClapSynthBase* fromPlugin(const clap_plugin_t* p)
	{
		return static_cast<ClapSynthBase*>(p ? p->plugin_data : nullptr);
	}

protected:
	void registerParams(std::vector<ParamDef> defs);
	void registerPresets(std::vector<PresetDef> presets);
	void setParamDirect(uint32_t id, double value);

	double paramValue(uint32_t id) const;
	int paramInt(uint32_t id) const;
	bool paramBool(uint32_t id) const;
	double sampleRate() const { return m_sampleRate; }

	// Subclass DSP hooks (called on audio thread)
	virtual void onActivate(double sampleRate) {}
	virtual void onReset() {}
	virtual void onNoteOn(int noteId, int key, float velocity) = 0;
	virtual void onNoteOff(int noteId, int key) = 0;
	virtual void onPitchBend(float semitones) {}
	virtual void onParamChanged(uint32_t id, double value) {}
	virtual void renderAudio(float* outL, float* outR, uint32_t numFrames) = 0;

private:
	void applyEvent(const clap_event_header_t* ev);
	bool saveState(const clap_ostream_t* stream) const;
	bool loadState(const clap_istream_t* stream);

	static bool clapInit(const clap_plugin_t* plugin);
	static void clapDestroy(const clap_plugin_t* plugin);
	static bool clapActivate(const clap_plugin_t* plugin, double sampleRate, uint32_t minFrames, uint32_t maxFrames);
	static void clapDeactivate(const clap_plugin_t* plugin);
	static bool clapStartProcessing(const clap_plugin_t* plugin);
	static void clapStopProcessing(const clap_plugin_t* plugin);
	static void clapReset(const clap_plugin_t* plugin);
	static clap_process_status clapProcess(const clap_plugin_t* plugin, const clap_process_t* process);
	static const void* clapGetExtension(const clap_plugin_t* plugin, const char* id);
	static void clapOnMainThread(const clap_plugin_t* plugin);

	clap_plugin_t m_plugin{};
	const clap_plugin_descriptor_t* m_desc = nullptr;
	const clap_host_t* m_host = nullptr;

	double m_sampleRate = 44100.0;
	std::vector<ParamDef> m_paramDefs;
	std::vector<PresetDef> m_presets;
	std::vector<std::atomic<double>> m_paramValues;

	static const clap_plugin_audio_ports_t s_audioPortsExt;
	static const clap_plugin_note_ports_t s_notePortsExt;
	static const clap_plugin_params_t s_paramsExt;
	static const clap_plugin_state_t s_stateExt;
	static const clap_plugin_preset_load_t s_presetLoadExt;
};

} // namespace ol::chiptune
