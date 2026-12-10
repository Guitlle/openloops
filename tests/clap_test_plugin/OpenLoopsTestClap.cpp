/*
 * OpenLoopsTestClap.cpp - Real spec-compliant CLAP test plugin bundle
 *
 * Exports two CLAP plugins:
 *  1. org.openloops.test.sine_synth (CLAP Instrument: sine synth + gain/detune params + state + latency)
 *  2. org.openloops.test.gain_fx    (CLAP Audio Effect: stereo gain + state + latency)
 *
 * Copyright (c) 2026 OpenLoops Studio Contributors
 * Licensed under MIT / GPL-2.0-or-later.
 */

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

#include <clap/clap.h>

namespace
{

constexpr double kTwoPi = 6.28318530717958647692;

// ============================================================================
// 1. Test Sine Synth (CLAP Instrument)
// ============================================================================

struct TestSynth
{
	clap_plugin_t plugin{};
	const clap_host_t* host = nullptr;
	const clap_host_thread_check_t* hostThreadCheck = nullptr;
	const clap_host_timer_support_t* hostTimerSupport = nullptr;
	bool activated = false;
	double sampleRate = 44100.0;
	double gain = 0.5;
	double gainMod = 0.0;
	double detuneSemis = 0.0;

	struct Voice
	{
		bool active = false;
		int16_t key = 69;
		double velocity = 1.0;
		double phase = 0.0;
		double pan = 0.5;
		double exprVolume = 1.0;
	};
	Voice voice{};
};

constexpr clap_id kSynthParamGain = 1;
constexpr clap_id kSynthParamDetune = 2;

const char* const kSynthFeatures[] = {
	CLAP_PLUGIN_FEATURE_INSTRUMENT,
	CLAP_PLUGIN_FEATURE_SYNTHESIZER,
	CLAP_PLUGIN_FEATURE_STEREO,
	nullptr
};

const clap_plugin_descriptor_t kSynthDescriptor = {
	CLAP_VERSION,
	"org.openloops.test.sine_synth",
	"OpenLoops Test Sine Synth",
	"OpenLoops Studio",
	"https://github.com/Guitlle/openloops",
	"",
	"",
	"1.0.0",
	"Minimal CLAP sine synthesizer for automated host testing.",
	kSynthFeatures
};

uint32_t synthAudioPortsCount(const clap_plugin_t*, bool isInput) { return isInput ? 0 : 1; }
bool synthAudioPortsGet(const clap_plugin_t*, uint32_t index, bool isInput, clap_audio_port_info_t* info)
{
	if (isInput || index > 0) { return false; }
	*info = {};
	info->id = 0;
	std::snprintf(info->name, sizeof(info->name), "Main Out");
	info->channel_count = 2;
	info->flags = CLAP_AUDIO_PORT_IS_MAIN;
	info->port_type = CLAP_PORT_STEREO;
	info->in_place_pair = CLAP_INVALID_ID;
	return true;
}
const clap_plugin_audio_ports_t kSynthAudioPorts = { &synthAudioPortsCount, &synthAudioPortsGet };

uint32_t synthNotePortsCount(const clap_plugin_t*, bool isInput) { return isInput ? 1 : 0; }
bool synthNotePortsGet(const clap_plugin_t*, uint32_t index, bool isInput, clap_note_port_info_t* info)
{
	if (!isInput || index > 0) { return false; }
	*info = {};
	info->id = 0;
	info->supported_dialects = CLAP_NOTE_DIALECT_CLAP | CLAP_NOTE_DIALECT_MIDI;
	info->preferred_dialect = CLAP_NOTE_DIALECT_CLAP;
	std::snprintf(info->name, sizeof(info->name), "Note In");
	return true;
}
const clap_plugin_note_ports_t kSynthNotePorts = { &synthNotePortsCount, &synthNotePortsGet };

uint32_t synthParamsCount(const clap_plugin_t*) { return 2; }
bool synthParamsGetInfo(const clap_plugin_t*, uint32_t idx, clap_param_info_t* info)
{
	*info = {};
	if (idx == 0)
	{
		info->id = kSynthParamGain;
		info->flags = CLAP_PARAM_IS_AUTOMATABLE | CLAP_PARAM_IS_MODULATABLE;
		std::snprintf(info->name, sizeof(info->name), "Gain");
		std::snprintf(info->module, sizeof(info->module), "Output");
		info->min_value = 0.0;
		info->max_value = 1.0;
		info->default_value = 0.5;
		return true;
	}
	if (idx == 1)
	{
		info->id = kSynthParamDetune;
		info->flags = CLAP_PARAM_IS_AUTOMATABLE;
		std::snprintf(info->name, sizeof(info->name), "Detune");
		std::snprintf(info->module, sizeof(info->module), "Oscillator");
		info->min_value = -12.0;
		info->max_value = 12.0;
		info->default_value = 0.0;
		return true;
	}
	return false;
}
bool synthParamsGetValue(const clap_plugin_t* p, clap_id id, double* out)
{
	auto* s = static_cast<TestSynth*>(p->plugin_data);
	if (id == kSynthParamGain) { *out = s->gain; return true; }
	if (id == kSynthParamDetune) { *out = s->detuneSemis; return true; }
	return false;
}
bool synthParamsValueToText(const clap_plugin_t*, clap_id id, double v, char* buf, uint32_t sz)
{
	if (id == kSynthParamGain) { std::snprintf(buf, sz, "%.2f", v); return true; }
	if (id == kSynthParamDetune) { std::snprintf(buf, sz, "%.1f st", v); return true; }
	return false;
}
bool synthParamsTextToValue(const clap_plugin_t*, clap_id, const char* txt, double* out)
{
	return std::sscanf(txt, "%lf", out) == 1;
}
void synthApplyEvents(TestSynth* s, const clap_input_events_t* in)
{
	if (!in) { return; }
	const uint32_t n = in->size(in);
	for (uint32_t i = 0; i < n; ++i)
	{
		const clap_event_header_t* h = in->get(in, i);
		if (!h || h->space_id != CLAP_CORE_EVENT_SPACE_ID) { continue; }
		if (h->type == CLAP_EVENT_NOTE_ON)
		{
			const auto* ev = reinterpret_cast<const clap_event_note_t*>(h);
			s->voice.active = true;
			s->voice.key = ev->key;
			s->voice.velocity = ev->velocity;
			s->voice.phase = 0.0;
			s->voice.pan = 0.5;
			s->voice.exprVolume = 1.0;
		}
		else if (h->type == CLAP_EVENT_NOTE_OFF)
		{
			const auto* ev = reinterpret_cast<const clap_event_note_t*>(h);
			if (s->voice.active && (ev->key == -1 || ev->key == s->voice.key))
			{
				s->voice.active = false;
			}
		}
		else if (h->type == CLAP_EVENT_NOTE_EXPRESSION)
		{
			const auto* ev = reinterpret_cast<const clap_event_note_expression_t*>(h);
			if (s->voice.active && (ev->key == -1 || ev->key == s->voice.key))
			{
				if (ev->expression_id == CLAP_NOTE_EXPRESSION_PAN)
				{
					s->voice.pan = std::clamp(ev->value, 0.0, 1.0);
				}
				else if (ev->expression_id == CLAP_NOTE_EXPRESSION_VOLUME)
				{
					s->voice.exprVolume = std::clamp(ev->value, 0.0, 4.0);
				}
			}
		}
		else if (h->type == CLAP_EVENT_PARAM_VALUE)
		{
			const auto* ev = reinterpret_cast<const clap_event_param_value_t*>(h);
			if (ev->param_id == kSynthParamGain) { s->gain = std::clamp(ev->value, 0.0, 1.0); }
			else if (ev->param_id == kSynthParamDetune) { s->detuneSemis = std::clamp(ev->value, -12.0, 12.0); }
		}
		else if (h->type == CLAP_EVENT_PARAM_MOD)
		{
			const auto* ev = reinterpret_cast<const clap_event_param_mod_t*>(h);
			if (ev->param_id == kSynthParamGain) { s->gainMod = ev->amount; }
		}
	}
}
void synthParamsFlush(const clap_plugin_t* p, const clap_input_events_t* in, const clap_output_events_t*)
{
	auto* s = static_cast<TestSynth*>(p->plugin_data);
	// Strictly enforce CLAP spec: clap_plugin_params.flush is [active ? audio-thread : main-thread]
	// (mirrors clap-helpers CheckingLevel::Maximal plugins such as Odin 2).
	if (s && s->hostThreadCheck)
	{
		if (s->activated)
		{
			if (s->hostThreadCheck->is_audio_thread && !s->hostThreadCheck->is_audio_thread(s->host))
			{
				std::abort();
			}
		}
		else
		{
			if (s->hostThreadCheck->is_main_thread && !s->hostThreadCheck->is_main_thread(s->host))
			{
				std::abort();
			}
		}
	}
	synthApplyEvents(s, in);
}
const clap_plugin_params_t kSynthParams = {
	&synthParamsCount, &synthParamsGetInfo, &synthParamsGetValue,
	&synthParamsValueToText, &synthParamsTextToValue, &synthParamsFlush
};

bool synthStateSave(const clap_plugin_t* p, const clap_ostream_t* stream)
{
	auto* s = static_cast<TestSynth*>(p->plugin_data);
	double vals[2] = { s->gain, s->detuneSemis };
	return stream->write(stream, vals, sizeof(vals)) == static_cast<int64_t>(sizeof(vals));
}
bool synthStateLoad(const clap_plugin_t* p, const clap_istream_t* stream)
{
	auto* s = static_cast<TestSynth*>(p->plugin_data);
	double vals[2] = {};
	if (stream->read(stream, vals, sizeof(vals)) != static_cast<int64_t>(sizeof(vals))) { return false; }
	s->gain = std::clamp(vals[0], 0.0, 1.0);
	s->detuneSemis = std::clamp(vals[1], -12.0, 12.0);
	return true;
}
const clap_plugin_state_t kSynthState = { &synthStateSave, &synthStateLoad };

uint32_t synthLatencyGet(const clap_plugin_t* p)
{
	auto* s = static_cast<TestSynth*>(p->plugin_data);
	// Strictly require activated state (mirrors Surge XT CLAP validator)
	if (!s || !s->activated) { return 0; }
	return 64;
}
const clap_plugin_latency_t kSynthLatency = { &synthLatencyGet };

bool synthInit(const clap_plugin_t* p)
{
	auto* s = static_cast<TestSynth*>(p->plugin_data);
	if (s && s->host && s->host->get_extension)
	{
		s->hostThreadCheck = static_cast<const clap_host_thread_check_t*>(
			s->host->get_extension(s->host, CLAP_EXT_THREAD_CHECK));
		s->hostTimerSupport = static_cast<const clap_host_timer_support_t*>(
			s->host->get_extension(s->host, CLAP_EXT_TIMER_SUPPORT));
		if (s->hostThreadCheck && s->hostThreadCheck->is_main_thread
			&& !s->hostThreadCheck->is_main_thread(s->host))
		{
			return false;
		}
		if (!s->hostTimerSupport) { return false; }
	}
	return true;
}
void synthDestroy(const clap_plugin_t* p) { delete static_cast<TestSynth*>(p->plugin_data); }
bool synthActivate(const clap_plugin_t* p, double sr, uint32_t, uint32_t)
{
	auto* s = static_cast<TestSynth*>(p->plugin_data);
	if (s->hostThreadCheck && s->hostThreadCheck->is_main_thread
		&& !s->hostThreadCheck->is_main_thread(s->host))
	{
		return false;
	}
	s->sampleRate = sr;
	s->activated = true;
	return true;
}
void synthDeactivate(const clap_plugin_t* p)
{
	static_cast<TestSynth*>(p->plugin_data)->activated = false;
}
bool synthStartProcessing(const clap_plugin_t* p)
{
	auto* s = static_cast<TestSynth*>(p->plugin_data);
	if (!s->activated) { return false; }
	if (s->hostThreadCheck && s->hostThreadCheck->is_audio_thread
		&& !s->hostThreadCheck->is_audio_thread(s->host))
	{
		return false;
	}
	return true;
}
void synthStopProcessing(const clap_plugin_t*) {}
void synthReset(const clap_plugin_t* p)
{
	auto* s = static_cast<TestSynth*>(p->plugin_data);
	s->voice = {};
	s->gainMod = 0.0;
}

clap_process_status synthProcess(const clap_plugin_t* p, const clap_process_t* proc)
{
	auto* s = static_cast<TestSynth*>(p->plugin_data);
	synthApplyEvents(s, proc->in_events);

	if (proc->audio_outputs_count == 0 || !proc->audio_outputs[0].data32)
	{
		return CLAP_PROCESS_CONTINUE;
	}
	float* outL = proc->audio_outputs[0].data32[0];
	float* outR = proc->audio_outputs[0].data32[1];

	if (!s->voice.active)
	{
		std::memset(outL, 0, proc->frames_count * sizeof(float));
		std::memset(outR, 0, proc->frames_count * sizeof(float));
		return CLAP_PROCESS_SLEEP;
	}

	const double freq = 440.0 * std::pow(2.0, (static_cast<double>(s->voice.key) - 69.0 + s->detuneSemis) / 12.0);
	const double phaseInc = kTwoPi * freq / s->sampleRate;
	const double effectiveGain = std::clamp(s->gain + s->gainMod, 0.0, 1.0);
	const double amp = effectiveGain * s->voice.velocity * s->voice.exprVolume;
	const double gainL = s->voice.pan <= 0.5 ? 1.0 : 2.0 * (1.0 - s->voice.pan);
	const double gainR = s->voice.pan >= 0.5 ? 1.0 : 2.0 * s->voice.pan;

	for (uint32_t i = 0; i < proc->frames_count; ++i)
	{
		const double sample = std::sin(s->voice.phase) * amp;
		outL[i] = static_cast<float>(sample * gainL);
		outR[i] = static_cast<float>(sample * gainR);
		s->voice.phase += phaseInc;
		if (s->voice.phase >= kTwoPi) { s->voice.phase -= kTwoPi; }
	}
	return CLAP_PROCESS_CONTINUE;
}

bool synthPresetLoadFromLocation(
	const clap_plugin_t* p, uint32_t locationKind, const char* location, const char* loadKey)
{
	auto* s = static_cast<TestSynth*>(p->plugin_data);
	if (!s || locationKind != CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN || !loadKey) { return false; }

	if (std::strcmp(loadKey, "warm_sub") == 0)
	{
		s->gain = 0.8;
		s->detuneSemis = -12.0;
	}
	else if (std::strcmp(loadKey, "bright_lead") == 0)
	{
		s->gain = 0.65;
		s->detuneSemis = 7.0;
	}
	else
	{
		return false;
	}

	if (s->host && s->host->get_extension)
	{
		if (const auto* hostPresetLoad = static_cast<const clap_host_preset_load_t*>(
				s->host->get_extension(s->host, CLAP_EXT_PRESET_LOAD));
			hostPresetLoad && hostPresetLoad->loaded)
		{
			hostPresetLoad->loaded(s->host, locationKind, location, loadKey);
		}
	}
	return true;
}

const clap_plugin_preset_load_t kSynthPresetLoad = { &synthPresetLoadFromLocation };

const void* synthGetExtension(const clap_plugin_t*, const char* id)
{
	if (std::strcmp(id, CLAP_EXT_AUDIO_PORTS) == 0) { return &kSynthAudioPorts; }
	if (std::strcmp(id, CLAP_EXT_NOTE_PORTS) == 0) { return &kSynthNotePorts; }
	if (std::strcmp(id, CLAP_EXT_PARAMS) == 0) { return &kSynthParams; }
	if (std::strcmp(id, CLAP_EXT_STATE) == 0) { return &kSynthState; }
	if (std::strcmp(id, CLAP_EXT_LATENCY) == 0) { return &kSynthLatency; }
	if (std::strcmp(id, CLAP_EXT_PRESET_LOAD) == 0
		|| std::strcmp(id, CLAP_EXT_PRESET_LOAD_COMPAT) == 0)
	{
		return &kSynthPresetLoad;
	}
	return nullptr;
}
void synthOnMainThread(const clap_plugin_t*) {}

// ============================================================================
// 2. Test Stereo Gain Effect (CLAP Audio Effect)
// ============================================================================

struct TestGainFx
{
	clap_plugin_t plugin{};
	const clap_host_t* host = nullptr;
	double gain = 1.0;
	double gainMod = 0.0;
};

constexpr clap_id kFxParamGain = 10;

const char* const kFxFeatures[] = {
	CLAP_PLUGIN_FEATURE_AUDIO_EFFECT,
	CLAP_PLUGIN_FEATURE_UTILITY,
	CLAP_PLUGIN_FEATURE_STEREO,
	nullptr
};

const clap_plugin_descriptor_t kFxDescriptor = {
	CLAP_VERSION,
	"org.openloops.test.gain_fx",
	"OpenLoops Test Gain FX",
	"OpenLoops Studio",
	"https://github.com/Guitlle/openloops",
	"",
	"",
	"1.0.0",
	"Minimal CLAP stereo gain effect for automated host testing.",
	kFxFeatures
};

uint32_t fxAudioPortsCount(const clap_plugin_t*, bool) { return 1; }
bool fxAudioPortsGet(const clap_plugin_t*, uint32_t index, bool isInput, clap_audio_port_info_t* info)
{
	if (index > 0) { return false; }
	*info = {};
	info->id = 0;
	std::snprintf(info->name, sizeof(info->name), isInput ? "Main In" : "Main Out");
	info->channel_count = 2;
	info->flags = CLAP_AUDIO_PORT_IS_MAIN;
	info->port_type = CLAP_PORT_STEREO;
	info->in_place_pair = 0;
	return true;
}
const clap_plugin_audio_ports_t kFxAudioPorts = { &fxAudioPortsCount, &fxAudioPortsGet };

uint32_t fxParamsCount(const clap_plugin_t*) { return 1; }
bool fxParamsGetInfo(const clap_plugin_t*, uint32_t idx, clap_param_info_t* info)
{
	if (idx != 0) { return false; }
	*info = {};
	info->id = kFxParamGain;
	info->flags = CLAP_PARAM_IS_AUTOMATABLE | CLAP_PARAM_IS_MODULATABLE;
	std::snprintf(info->name, sizeof(info->name), "Gain");
	std::snprintf(info->module, sizeof(info->module), "Utility");
	info->min_value = 0.0;
	info->max_value = 4.0;
	info->default_value = 1.0;
	return true;
}
bool fxParamsGetValue(const clap_plugin_t* p, clap_id id, double* out)
{
	if (id != kFxParamGain) { return false; }
	*out = static_cast<TestGainFx*>(p->plugin_data)->gain;
	return true;
}
bool fxParamsValueToText(const clap_plugin_t*, clap_id, double v, char* buf, uint32_t sz)
{
	std::snprintf(buf, sz, "%.2fx", v);
	return true;
}
bool fxParamsTextToValue(const clap_plugin_t*, clap_id, const char* txt, double* out)
{
	return std::sscanf(txt, "%lf", out) == 1;
}
void fxApplySingleEvent(TestGainFx* fx, const clap_event_header_t* h)
{
	if (!h || h->space_id != CLAP_CORE_EVENT_SPACE_ID) { return; }
	if (h->type == CLAP_EVENT_PARAM_VALUE)
	{
		const auto* ev = reinterpret_cast<const clap_event_param_value_t*>(h);
		if (ev->param_id == kFxParamGain)
		{
			fx->gain = std::clamp(ev->value, 0.0, 4.0);
		}
	}
	else if (h->type == CLAP_EVENT_PARAM_MOD)
	{
		const auto* ev = reinterpret_cast<const clap_event_param_mod_t*>(h);
		if (ev->param_id == kFxParamGain)
		{
			fx->gainMod = ev->amount;
		}
	}
}
void fxApplyEvents(TestGainFx* fx, const clap_input_events_t* in)
{
	if (!in) { return; }
	const uint32_t n = in->size(in);
	for (uint32_t i = 0; i < n; ++i)
	{
		fxApplySingleEvent(fx, in->get(in, i));
	}
}
void fxParamsFlush(const clap_plugin_t* p, const clap_input_events_t* in, const clap_output_events_t*)
{
	fxApplyEvents(static_cast<TestGainFx*>(p->plugin_data), in);
}
const clap_plugin_params_t kFxParams = {
	&fxParamsCount, &fxParamsGetInfo, &fxParamsGetValue,
	&fxParamsValueToText, &fxParamsTextToValue, &fxParamsFlush
};

bool fxStateSave(const clap_plugin_t* p, const clap_ostream_t* stream)
{
	double g = static_cast<TestGainFx*>(p->plugin_data)->gain;
	return stream->write(stream, &g, sizeof(g)) == static_cast<int64_t>(sizeof(g));
}
bool fxStateLoad(const clap_plugin_t* p, const clap_istream_t* stream)
{
	double g = 1.0;
	if (stream->read(stream, &g, sizeof(g)) != static_cast<int64_t>(sizeof(g))) { return false; }
	static_cast<TestGainFx*>(p->plugin_data)->gain = std::clamp(g, 0.0, 4.0);
	return true;
}
const clap_plugin_state_t kFxState = { &fxStateSave, &fxStateLoad };

uint32_t fxLatencyGet(const clap_plugin_t*) { return 32; }
const clap_plugin_latency_t kFxLatency = { &fxLatencyGet };

bool fxInit(const clap_plugin_t*) { return true; }
void fxDestroy(const clap_plugin_t* p) { delete static_cast<TestGainFx*>(p->plugin_data); }
bool fxActivate(const clap_plugin_t*, double, uint32_t, uint32_t) { return true; }
void fxDeactivate(const clap_plugin_t*) {}
bool fxStartProcessing(const clap_plugin_t*) { return true; }
void fxStopProcessing(const clap_plugin_t*) {}
void fxReset(const clap_plugin_t* p) { static_cast<TestGainFx*>(p->plugin_data)->gainMod = 0.0; }

clap_process_status fxProcess(const clap_plugin_t* p, const clap_process_t* proc)
{
	auto* fx = static_cast<TestGainFx*>(p->plugin_data);
	const clap_input_events_t* inEv = proc->in_events;
	const uint32_t numEv = inEv ? inEv->size(inEv) : 0;
	uint32_t evIdx = 0;

	if (proc->audio_inputs_count == 0 || proc->audio_outputs_count == 0)
	{
		fxApplyEvents(fx, inEv);
		return CLAP_PROCESS_CONTINUE;
	}

	const float* inL = proc->audio_inputs[0].data32[0];
	const float* inR = proc->audio_inputs[0].data32[1];
	float* outL = proc->audio_outputs[0].data32[0];
	float* outR = proc->audio_outputs[0].data32[1];

	for (uint32_t i = 0; i < proc->frames_count; ++i)
	{
		while (evIdx < numEv)
		{
			const clap_event_header_t* h = inEv->get(inEv, evIdx);
			if (!h || h->time <= i)
			{
				fxApplySingleEvent(fx, h);
				++evIdx;
			}
			else
			{
				break;
			}
		}
		const float g = static_cast<float>(std::clamp(fx->gain + fx->gainMod, 0.0, 4.0));
		outL[i] = inL[i] * g;
		outR[i] = inR[i] * g;
	}
	while (evIdx < numEv)
	{
		fxApplySingleEvent(fx, inEv->get(inEv, evIdx++));
	}
	return CLAP_PROCESS_CONTINUE;
}

const void* fxGetExtension(const clap_plugin_t*, const char* id)
{
	if (std::strcmp(id, CLAP_EXT_AUDIO_PORTS) == 0) { return &kFxAudioPorts; }
	if (std::strcmp(id, CLAP_EXT_PARAMS) == 0) { return &kFxParams; }
	if (std::strcmp(id, CLAP_EXT_STATE) == 0) { return &kFxState; }
	if (std::strcmp(id, CLAP_EXT_LATENCY) == 0) { return &kFxLatency; }
	return nullptr;
}
void fxOnMainThread(const clap_plugin_t*) {}

// ============================================================================
// 3. Test Sidechain Ducker (2-input-bus CLAP Audio Effect: Main + Sidechain)
// ============================================================================

struct TestSidechainDucker
{
	clap_plugin_t plugin{};
	const clap_host_t* host = nullptr;
};

const char* const kScFeatures[] = {
	CLAP_PLUGIN_FEATURE_AUDIO_EFFECT,
	CLAP_PLUGIN_FEATURE_COMPRESSOR,
	CLAP_PLUGIN_FEATURE_STEREO,
	nullptr
};

const clap_plugin_descriptor_t kScDescriptor = {
	CLAP_VERSION,
	"org.openloops.test.sidechain_ducker",
	"OpenLoops Test Sidechain Ducker",
	"OpenLoops Studio",
	"https://github.com/Guitlle/openloops",
	"",
	"",
	"1.0.0",
	"Minimal 2-bus CLAP sidechain ducker for automated multi-bus and PDC testing.",
	kScFeatures
};

uint32_t scAudioPortsCount(const clap_plugin_t*, bool isInput) { return isInput ? 2 : 1; }
bool scAudioPortsGet(const clap_plugin_t*, uint32_t index, bool isInput, clap_audio_port_info_t* info)
{
	*info = {};
	if (isInput)
	{
		if (index == 0)
		{
			info->id = 0;
			std::snprintf(info->name, sizeof(info->name), "Main In");
			info->channel_count = 2;
			info->flags = CLAP_AUDIO_PORT_IS_MAIN;
			info->port_type = CLAP_PORT_STEREO;
			info->in_place_pair = 0;
			return true;
		}
		if (index == 1)
		{
			info->id = 1;
			std::snprintf(info->name, sizeof(info->name), "Sidechain In");
			info->channel_count = 2;
			info->flags = 0;
			info->port_type = CLAP_PORT_STEREO;
			info->in_place_pair = CLAP_INVALID_ID;
			return true;
		}
		return false;
	}
	if (index != 0) { return false; }
	info->id = 0;
	std::snprintf(info->name, sizeof(info->name), "Main Out");
	info->channel_count = 2;
	info->flags = CLAP_AUDIO_PORT_IS_MAIN;
	info->port_type = CLAP_PORT_STEREO;
	info->in_place_pair = 0;
	return true;
}
const clap_plugin_audio_ports_t kScAudioPorts = { &scAudioPortsCount, &scAudioPortsGet };

uint32_t scLatencyGet(const clap_plugin_t*) { return 0; }
const clap_plugin_latency_t kScLatency = { &scLatencyGet };

bool scInit(const clap_plugin_t*) { return true; }
void scDestroy(const clap_plugin_t* p) { delete static_cast<TestSidechainDucker*>(p->plugin_data); }
bool scActivate(const clap_plugin_t*, double, uint32_t, uint32_t) { return true; }
void scDeactivate(const clap_plugin_t*) {}
bool scStartProcessing(const clap_plugin_t*) { return true; }
void scStopProcessing(const clap_plugin_t*) {}
void scReset(const clap_plugin_t*) {}

clap_process_status scProcess(const clap_plugin_t*, const clap_process_t* proc)
{
	if (proc->audio_inputs_count == 0 || proc->audio_outputs_count == 0)
	{
		return CLAP_PROCESS_CONTINUE;
	}
	const float* inL = proc->audio_inputs[0].data32[0];
	const float* inR = proc->audio_inputs[0].data32[1];
	float* outL = proc->audio_outputs[0].data32[0];
	float* outR = proc->audio_outputs[0].data32[1];

	const bool hasSc = proc->audio_inputs_count >= 2
		&& proc->audio_inputs[1].data32 != nullptr
		&& proc->audio_inputs[1].channel_count >= 2;
	const float* scL = hasSc ? proc->audio_inputs[1].data32[0] : nullptr;
	const float* scR = hasSc ? proc->audio_inputs[1].data32[1] : nullptr;

	for (uint32_t i = 0; i < proc->frames_count; ++i)
	{
		const float scLevel = hasSc ? std::max(std::fabs(scL[i]), std::fabs(scR[i])) : 0.0f;
		const float duckGain = std::clamp(1.0f - scLevel, 0.0f, 1.0f);
		outL[i] = inL[i] * duckGain;
		outR[i] = inR[i] * duckGain;
	}
	return CLAP_PROCESS_CONTINUE;
}

const void* scGetExtension(const clap_plugin_t*, const char* id)
{
	if (std::strcmp(id, CLAP_EXT_AUDIO_PORTS) == 0) { return &kScAudioPorts; }
	if (std::strcmp(id, CLAP_EXT_LATENCY) == 0) { return &kScLatency; }
	return nullptr;
}
void scOnMainThread(const clap_plugin_t*) {}

// ============================================================================
// CLAP Factory & Entry
// ============================================================================

uint32_t factoryGetPluginCount(const clap_plugin_factory_t*) { return 3; }
const clap_plugin_descriptor_t* factoryGetDescriptor(const clap_plugin_factory_t*, uint32_t idx)
{
	if (idx == 0) { return &kSynthDescriptor; }
	if (idx == 1) { return &kFxDescriptor; }
	if (idx == 2) { return &kScDescriptor; }
	return nullptr;
}

const clap_plugin_t* factoryCreatePlugin(
	const clap_plugin_factory_t*, const clap_host_t* host, const char* pluginId)
{
	if (!host || !pluginId) { return nullptr; }
	if (std::strcmp(pluginId, kSynthDescriptor.id) == 0)
	{
		auto* s = new TestSynth();
		s->host = host;
		s->plugin.desc = &kSynthDescriptor;
		s->plugin.plugin_data = s;
		s->plugin.init = &synthInit;
		s->plugin.destroy = &synthDestroy;
		s->plugin.activate = &synthActivate;
		s->plugin.deactivate = &synthDeactivate;
		s->plugin.start_processing = &synthStartProcessing;
		s->plugin.stop_processing = &synthStopProcessing;
		s->plugin.reset = &synthReset;
		s->plugin.process = &synthProcess;
		s->plugin.get_extension = &synthGetExtension;
		s->plugin.on_main_thread = &synthOnMainThread;
		return &s->plugin;
	}
	if (std::strcmp(pluginId, kFxDescriptor.id) == 0)
	{
		auto* fx = new TestGainFx();
		fx->host = host;
		fx->plugin.desc = &kFxDescriptor;
		fx->plugin.plugin_data = fx;
		fx->plugin.init = &fxInit;
		fx->plugin.destroy = &fxDestroy;
		fx->plugin.activate = &fxActivate;
		fx->plugin.deactivate = &fxDeactivate;
		fx->plugin.start_processing = &fxStartProcessing;
		fx->plugin.stop_processing = &fxStopProcessing;
		fx->plugin.reset = &fxReset;
		fx->plugin.process = &fxProcess;
		fx->plugin.get_extension = &fxGetExtension;
		fx->plugin.on_main_thread = &fxOnMainThread;
		return &fx->plugin;
	}
	if (std::strcmp(pluginId, kScDescriptor.id) == 0)
	{
		auto* sc = new TestSidechainDucker();
		sc->host = host;
		sc->plugin.desc = &kScDescriptor;
		sc->plugin.plugin_data = sc;
		sc->plugin.init = &scInit;
		sc->plugin.destroy = &scDestroy;
		sc->plugin.activate = &scActivate;
		sc->plugin.deactivate = &scDeactivate;
		sc->plugin.start_processing = &scStartProcessing;
		sc->plugin.stop_processing = &scStopProcessing;
		sc->plugin.reset = &scReset;
		sc->plugin.process = &scProcess;
		sc->plugin.get_extension = &scGetExtension;
		sc->plugin.on_main_thread = &scOnMainThread;
		return &sc->plugin;
	}
	return nullptr;
}

const clap_plugin_factory_t kFactory = {
	&factoryGetPluginCount,
	&factoryGetDescriptor,
	&factoryCreatePlugin
};

// ============================================================================
// CLAP Preset Discovery Factory (2 built-in synth presets for automated testing)
// ============================================================================

struct TestPresetProvider
{
	clap_preset_discovery_provider_t provider{};
	const clap_preset_discovery_indexer_t* indexer = nullptr;
};

const clap_preset_discovery_provider_descriptor_t kPresetProviderDesc = {
	CLAP_VERSION,
	"org.openloops.test.presets",
	"OpenLoops Test Presets",
	"OpenLoops Studio"
};

bool presetProviderInit(const clap_preset_discovery_provider_t* p)
{
	auto* self = static_cast<TestPresetProvider*>(p->provider_data);
	if (!self || !self->indexer || !self->indexer->declare_location) { return false; }

	clap_preset_discovery_soundpack_t sp{};
	sp.flags = CLAP_PRESET_DISCOVERY_IS_FACTORY_CONTENT;
	sp.id = "factory_bank";
	sp.name = "Factory";
	sp.vendor = "OpenLoops Studio";
	if (self->indexer->declare_soundpack)
	{
		self->indexer->declare_soundpack(self->indexer, &sp);
	}

	clap_preset_discovery_location_t loc{};
	loc.flags = CLAP_PRESET_DISCOVERY_IS_FACTORY_CONTENT;
	loc.name = "Factory";
	loc.kind = CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN;
	loc.location = nullptr;
	return self->indexer->declare_location(self->indexer, &loc);
}

void presetProviderDestroy(const clap_preset_discovery_provider_t* p)
{
	delete static_cast<TestPresetProvider*>(p->provider_data);
}

bool presetProviderGetMetadata(
	const clap_preset_discovery_provider_t*,
	uint32_t locationKind,
	const char*,
	const clap_preset_discovery_metadata_receiver_t* receiver)
{
	if (!receiver || !receiver->begin_preset || locationKind != CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN)
	{
		return false;
	}

	const clap_universal_plugin_id_t synthUid{ "clap", kSynthDescriptor.id };

	if (receiver->begin_preset(receiver, "Warm Sub", "warm_sub"))
	{
		if (receiver->add_plugin_id) { receiver->add_plugin_id(receiver, &synthUid); }
		if (receiver->set_soundpack_id) { receiver->set_soundpack_id(receiver, "factory_bank"); }
		if (receiver->add_feature) { receiver->add_feature(receiver, "Bass"); }
		if (receiver->add_creator) { receiver->add_creator(receiver, "OpenLoops"); }
	}
	if (receiver->begin_preset(receiver, "Bright Lead", "bright_lead"))
	{
		if (receiver->add_plugin_id) { receiver->add_plugin_id(receiver, &synthUid); }
		if (receiver->set_soundpack_id) { receiver->set_soundpack_id(receiver, "factory_bank"); }
		if (receiver->add_feature) { receiver->add_feature(receiver, "Lead"); }
		if (receiver->add_creator) { receiver->add_creator(receiver, "OpenLoops"); }
	}
	return true;
}

const void* presetProviderGetExtension(const clap_preset_discovery_provider_t*, const char*) { return nullptr; }

uint32_t presetFactoryCount(const clap_preset_discovery_factory_t*) { return 1; }
const clap_preset_discovery_provider_descriptor_t* presetFactoryGetDesc(
	const clap_preset_discovery_factory_t*, uint32_t idx)
{
	return idx == 0 ? &kPresetProviderDesc : nullptr;
}
const clap_preset_discovery_provider_t* presetFactoryCreate(
	const clap_preset_discovery_factory_t*,
	const clap_preset_discovery_indexer_t* indexer,
	const char* providerId)
{
	if (!indexer || !providerId || std::strcmp(providerId, kPresetProviderDesc.id) != 0)
	{
		return nullptr;
	}
	auto* tp = new TestPresetProvider();
	tp->indexer = indexer;
	tp->provider.desc = &kPresetProviderDesc;
	tp->provider.provider_data = tp;
	tp->provider.init = &presetProviderInit;
	tp->provider.destroy = &presetProviderDestroy;
	tp->provider.get_metadata = &presetProviderGetMetadata;
	tp->provider.get_extension = &presetProviderGetExtension;
	return &tp->provider;
}

const clap_preset_discovery_factory_t kPresetDiscoveryFactory = {
	&presetFactoryCount,
	&presetFactoryGetDesc,
	&presetFactoryCreate
};

bool entryInit(const char*) { return true; }
void entryDeinit() {}
const void* entryGetFactory(const char* factoryId)
{
	if (factoryId && std::strcmp(factoryId, CLAP_PLUGIN_FACTORY_ID) == 0)
	{
		return &kFactory;
	}
	if (factoryId && (std::strcmp(factoryId, CLAP_PRESET_DISCOVERY_FACTORY_ID) == 0
		|| std::strcmp(factoryId, CLAP_PRESET_DISCOVERY_FACTORY_ID_COMPAT) == 0))
	{
		return &kPresetDiscoveryFactory;
	}
	return nullptr;
}

} // namespace

extern "C" CLAP_EXPORT const clap_plugin_entry_t clap_entry = {
	CLAP_VERSION,
	&entryInit,
	&entryDeinit,
	&entryGetFactory
};
