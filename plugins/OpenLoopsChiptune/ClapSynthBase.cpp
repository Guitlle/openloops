/*
 * ClapSynthBase.cpp - Shared zero-dependency RT-safe CLAP synth base implementation
 *
 * Copyright (c) 2026 OpenLoops Studio Contributors
 * Licensed under GNU GPL v2 or later.
 */

#include "ClapSynthBase.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sstream>

namespace ol::chiptune
{

namespace
{

void copyString(char* dst, size_t dstSize, const char* src)
{
	if (!dst || dstSize == 0) { return; }
	if (!src) { dst[0] = '\0'; return; }
	std::strncpy(dst, src, dstSize - 1);
	dst[dstSize - 1] = '\0';
}

} // namespace

ClapSynthBase::ClapSynthBase(const clap_plugin_descriptor_t* desc, const clap_host_t* host)
	: m_desc(desc)
	, m_host(host)
{
	m_plugin.desc = desc;
	m_plugin.plugin_data = this;
	m_plugin.init = &ClapSynthBase::clapInit;
	m_plugin.destroy = &ClapSynthBase::clapDestroy;
	m_plugin.activate = &ClapSynthBase::clapActivate;
	m_plugin.deactivate = &ClapSynthBase::clapDeactivate;
	m_plugin.start_processing = &ClapSynthBase::clapStartProcessing;
	m_plugin.stop_processing = &ClapSynthBase::clapStopProcessing;
	m_plugin.reset = &ClapSynthBase::clapReset;
	m_plugin.process = &ClapSynthBase::clapProcess;
	m_plugin.get_extension = &ClapSynthBase::clapGetExtension;
	m_plugin.on_main_thread = &ClapSynthBase::clapOnMainThread;
}

void ClapSynthBase::registerParams(std::vector<ParamDef> defs)
{
	m_paramDefs = std::move(defs);
	std::vector<std::atomic<double>> vals(m_paramDefs.size());
	for (size_t i = 0; i < m_paramDefs.size(); ++i)
	{
		vals[i].store(m_paramDefs[i].defaultVal, std::memory_order_relaxed);
	}
	m_paramValues = std::move(vals);
}

void ClapSynthBase::registerPresets(std::vector<PresetDef> presets)
{
	m_presets = std::move(presets);
}

double ClapSynthBase::getParam(uint32_t id) const
{
	for (size_t i = 0; i < m_paramDefs.size(); ++i)
	{
		if (m_paramDefs[i].id == id)
		{
			return m_paramValues[i].load(std::memory_order_relaxed);
		}
	}
	return 0.0;
}

void ClapSynthBase::setParamDirect(uint32_t id, double value)
{
	if (!std::isfinite(value)) { return; }
	for (size_t i = 0; i < m_paramDefs.size(); ++i)
	{
		if (m_paramDefs[i].id == id)
		{
			const auto& def = m_paramDefs[i];
			double v = std::clamp(value, def.minVal, def.maxVal);
			if (def.stepped) { v = std::round(v); }
			m_paramValues[i].store(v, std::memory_order_relaxed);
			onParamChanged(id, v);
			return;
		}
	}
}

double ClapSynthBase::paramValue(uint32_t id) const
{
	return getParam(id);
}

int ClapSynthBase::paramInt(uint32_t id) const
{
	return static_cast<int>(std::lround(getParam(id)));
}

bool ClapSynthBase::paramBool(uint32_t id) const
{
	return getParam(id) >= 0.5;
}

bool ClapSynthBase::loadPresetById(const char* loadKey)
{
	if (!loadKey || !loadKey[0]) { return false; }
	for (const auto& preset : m_presets)
	{
		if (std::strcmp(preset.id, loadKey) == 0 || std::strcmp(preset.name, loadKey) == 0)
		{
			// Reset all params to defaults first, then apply sparse preset overrides
			for (size_t i = 0; i < m_paramDefs.size(); ++i)
			{
				const double defVal = m_paramDefs[i].defaultVal;
				m_paramValues[i].store(defVal, std::memory_order_relaxed);
				onParamChanged(m_paramDefs[i].id, defVal);
			}
			for (const auto& [pid, pval] : preset.values)
			{
				setParamDirect(pid, pval);
			}
			if (m_host && m_host->get_extension)
			{
				if (const auto* hostParams = static_cast<const clap_host_params_t*>(
						m_host->get_extension(m_host, CLAP_EXT_PARAMS)))
				{
					if (hostParams->rescan)
					{
						hostParams->rescan(m_host, CLAP_PARAM_RESCAN_VALUES);
					}
				}
			}
			return true;
		}
	}
	return false;
}

void ClapSynthBase::applyEvent(const clap_event_header_t* ev)
{
	if (!ev) { return; }
	if (ev->space_id != CLAP_CORE_EVENT_SPACE_ID) { return; }

	switch (ev->type)
	{
		case CLAP_EVENT_NOTE_ON:
		{
			const auto* ne = reinterpret_cast<const clap_event_note_t*>(ev);
			onNoteOn(ne->note_id, ne->key, static_cast<float>(ne->velocity));
			break;
		}
		case CLAP_EVENT_NOTE_OFF:
		case CLAP_EVENT_NOTE_CHOKE:
		{
			const auto* ne = reinterpret_cast<const clap_event_note_t*>(ev);
			onNoteOff(ne->note_id, ne->key);
			break;
		}
		case CLAP_EVENT_PARAM_VALUE:
		{
			const auto* pe = reinterpret_cast<const clap_event_param_value_t*>(ev);
			setParamDirect(pe->param_id, pe->value);
			break;
		}
		case CLAP_EVENT_MIDI:
		{
			const auto* me = reinterpret_cast<const clap_event_midi_t*>(ev);
			const uint8_t status = me->data[0] & 0xF0;
			const uint8_t d1 = me->data[1] & 0x7F;
			const uint8_t d2 = me->data[2] & 0x7F;
			if (status == 0x90 && d2 > 0)
			{
				onNoteOn(-1, d1, static_cast<float>(d2) / 127.0f);
			}
			else if (status == 0x80 || (status == 0x90 && d2 == 0))
			{
				onNoteOff(-1, d1);
			}
			else if (status == 0xE0)
			{
				const int raw = (static_cast<int>(d2) << 7) | static_cast<int>(d1);
				const float norm = static_cast<float>(raw - 8192) / 8192.0f;
				onPitchBend(norm * 2.0f);
			}
			break;
		}
		default:
			break;
	}
}

bool ClapSynthBase::saveState(const clap_ostream_t* stream) const
{
	if (!stream || !stream->write) { return false; }
	std::ostringstream oss;
	oss << "OPENLOOPS_CHIPTUNE_STATE_V1\n";
	for (size_t i = 0; i < m_paramDefs.size(); ++i)
	{
		oss << m_paramDefs[i].key << "=" << m_paramValues[i].load(std::memory_order_relaxed) << "\n";
	}
	const std::string data = oss.str();
	size_t written = 0;
	while (written < data.size())
	{
		const int64_t n = stream->write(stream, data.data() + written, data.size() - written);
		if (n <= 0) { return false; }
		written += static_cast<size_t>(n);
	}
	return true;
}

bool ClapSynthBase::loadState(const clap_istream_t* stream)
{
	if (!stream || !stream->read) { return false; }
	std::string data;
	char buf[1024];
	for (;;)
	{
		const int64_t n = stream->read(stream, buf, sizeof(buf));
		if (n < 0) { return false; }
		if (n == 0) { break; }
		data.append(buf, static_cast<size_t>(n));
		if (data.size() > 262144) { return false; }
	}
	std::istringstream iss(data);
	std::string line;
	if (!std::getline(iss, line) || line.rfind("OPENLOOPS_CHIPTUNE_STATE_V1", 0) != 0)
	{
		return false;
	}
	while (std::getline(iss, line))
	{
		const size_t eq = line.find('=');
		if (eq == std::string::npos) { continue; }
		const std::string key = line.substr(0, eq);
		const double val = std::strtod(line.c_str() + eq + 1, nullptr);
		for (size_t i = 0; i < m_paramDefs.size(); ++i)
		{
			if (key == m_paramDefs[i].key)
			{
				setParamDirect(m_paramDefs[i].id, val);
				break;
			}
		}
	}
	return true;
}

// ---- CLAP lifecycle callbacks ----

bool ClapSynthBase::clapInit(const clap_plugin_t* /*plugin*/) { return true; }

void ClapSynthBase::clapDestroy(const clap_plugin_t* plugin)
{
	delete fromPlugin(plugin);
}

bool ClapSynthBase::clapActivate(const clap_plugin_t* plugin, double sampleRate, uint32_t, uint32_t)
{
	auto* self = fromPlugin(plugin);
	if (!self) { return false; }
	self->m_sampleRate = (sampleRate > 1000.0) ? sampleRate : 44100.0;
	self->onActivate(self->m_sampleRate);
	return true;
}

void ClapSynthBase::clapDeactivate(const clap_plugin_t*) {}
bool ClapSynthBase::clapStartProcessing(const clap_plugin_t*) { return true; }
void ClapSynthBase::clapStopProcessing(const clap_plugin_t*) {}

void ClapSynthBase::clapReset(const clap_plugin_t* plugin)
{
	if (auto* self = fromPlugin(plugin)) { self->onReset(); }
}

clap_process_status ClapSynthBase::clapProcess(const clap_plugin_t* plugin, const clap_process_t* process)
{
	auto* self = fromPlugin(plugin);
	if (!self || !process || process->audio_outputs_count < 1 || !process->audio_outputs)
	{
		return CLAP_PROCESS_SLEEP;
	}
	float* outL = process->audio_outputs[0].data32[0];
	float* outR = (process->audio_outputs[0].channel_count > 1)
		? process->audio_outputs[0].data32[1]
		: outL;
	const uint32_t totalFrames = process->frames_count;
	const uint32_t evCount = process->in_events ? process->in_events->size(process->in_events) : 0;

	uint32_t evIdx = 0;
	uint32_t framePos = 0;
	while (framePos < totalFrames)
	{
		while (evIdx < evCount)
		{
			const clap_event_header_t* ev = process->in_events->get(process->in_events, evIdx);
			if (ev->time > framePos) { break; }
			self->applyEvent(ev);
			++evIdx;
		}
		uint32_t nextEventFrame = totalFrames;
		if (evIdx < evCount)
		{
			const clap_event_header_t* ev = process->in_events->get(process->in_events, evIdx);
			nextEventFrame = std::min(totalFrames, ev->time);
		}
		const uint32_t chunk = nextEventFrame - framePos;
		if (chunk > 0)
		{
			self->renderAudio(outL + framePos, outR + framePos, chunk);
			framePos += chunk;
		}
	}
	while (evIdx < evCount)
	{
		self->applyEvent(process->in_events->get(process->in_events, evIdx));
		++evIdx;
	}
	return CLAP_PROCESS_CONTINUE;
}

void ClapSynthBase::clapOnMainThread(const clap_plugin_t*) {}

const void* ClapSynthBase::clapGetExtension(const clap_plugin_t*, const char* id)
{
	if (!id) { return nullptr; }
	if (std::strcmp(id, CLAP_EXT_AUDIO_PORTS) == 0) { return &s_audioPortsExt; }
	if (std::strcmp(id, CLAP_EXT_NOTE_PORTS) == 0) { return &s_notePortsExt; }
	if (std::strcmp(id, CLAP_EXT_PARAMS) == 0) { return &s_paramsExt; }
	if (std::strcmp(id, CLAP_EXT_STATE) == 0) { return &s_stateExt; }
	if (std::strcmp(id, CLAP_EXT_PRESET_LOAD) == 0
		|| std::strcmp(id, CLAP_EXT_PRESET_LOAD_COMPAT) == 0)
	{
		return &s_presetLoadExt;
	}
	return nullptr;
}

// ---- Extensions ----

const clap_plugin_audio_ports_t ClapSynthBase::s_audioPortsExt = {
	/* count */ [](const clap_plugin_t*, bool isInput) -> uint32_t { return isInput ? 0 : 1; },
	/* get */ [](const clap_plugin_t*, uint32_t index, bool isInput, clap_audio_port_info_t* info) -> bool {
		if (isInput || index != 0 || !info) { return false; }
		*info = {};
		info->id = 0;
		copyString(info->name, sizeof(info->name), "Main Stereo Out");
		info->flags = CLAP_AUDIO_PORT_IS_MAIN;
		info->channel_count = 2;
		info->port_type = CLAP_PORT_STEREO;
		info->in_place_pair = CLAP_INVALID_ID;
		return true;
	}
};

const clap_plugin_note_ports_t ClapSynthBase::s_notePortsExt = {
	/* count */ [](const clap_plugin_t*, bool isInput) -> uint32_t { return isInput ? 1 : 0; },
	/* get */ [](const clap_plugin_t*, uint32_t index, bool isInput, clap_note_port_info_t* info) -> bool {
		if (!isInput || index != 0 || !info) { return false; }
		*info = {};
		info->id = 0;
		copyString(info->name, sizeof(info->name), "MIDI / CLAP Note In");
		info->supported_dialects = CLAP_NOTE_DIALECT_CLAP | CLAP_NOTE_DIALECT_MIDI;
		info->preferred_dialect = CLAP_NOTE_DIALECT_CLAP;
		return true;
	}
};

const clap_plugin_params_t ClapSynthBase::s_paramsExt = {
	/* count */ [](const clap_plugin_t* p) -> uint32_t {
		auto* s = fromPlugin(p);
		return s ? static_cast<uint32_t>(s->m_paramDefs.size()) : 0;
	},
	/* get_info */ [](const clap_plugin_t* p, uint32_t index, clap_param_info_t* info) -> bool {
		auto* s = fromPlugin(p);
		if (!s || !info || index >= s->m_paramDefs.size()) { return false; }
		const auto& d = s->m_paramDefs[index];
		*info = {};
		info->id = d.id;
		info->flags = CLAP_PARAM_IS_AUTOMATABLE;
		if (d.stepped) { info->flags |= CLAP_PARAM_IS_STEPPED; }
		copyString(info->name, sizeof(info->name), d.name);
		copyString(info->module, sizeof(info->module), d.module);
		info->min_value = d.minVal;
		info->max_value = d.maxVal;
		info->default_value = d.defaultVal;
		return true;
	},
	/* get_value */ [](const clap_plugin_t* p, clap_id paramId, double* outValue) -> bool {
		auto* s = fromPlugin(p);
		if (!s || !outValue) { return false; }
		for (size_t i = 0; i < s->m_paramDefs.size(); ++i)
		{
			if (s->m_paramDefs[i].id == paramId)
			{
				*outValue = s->m_paramValues[i].load(std::memory_order_relaxed);
				return true;
			}
		}
		return false;
	},
	/* value_to_text */ [](const clap_plugin_t* p, clap_id paramId, double value, char* outBuf, uint32_t outSize) -> bool {
		auto* s = fromPlugin(p);
		if (!s || !outBuf || outSize == 0) { return false; }
		for (const auto& d : s->m_paramDefs)
		{
			if (d.id == paramId)
			{
				if (!d.enumLabels.empty())
				{
					const int idx = std::clamp(static_cast<int>(std::lround(value)), 0, static_cast<int>(d.enumLabels.size()) - 1);
					copyString(outBuf, outSize, d.enumLabels[static_cast<size_t>(idx)]);
					return true;
				}
				if (d.stepped && d.minVal == 0.0 && d.maxVal == 1.0)
				{
					copyString(outBuf, outSize, value >= 0.5 ? "On" : "Off");
					return true;
				}
				if (d.stepped)
				{
					std::snprintf(outBuf, outSize, "%d", static_cast<int>(std::lround(value)));
				}
				else
				{
					std::snprintf(outBuf, outSize, "%.2f", value);
				}
				return true;
			}
		}
		return false;
	},
	/* text_to_value */ [](const clap_plugin_t* p, clap_id paramId, const char* text, double* outValue) -> bool {
		auto* s = fromPlugin(p);
		if (!s || !text || !outValue) { return false; }
		for (const auto& d : s->m_paramDefs)
		{
			if (d.id == paramId)
			{
				for (size_t i = 0; i < d.enumLabels.size(); ++i)
				{
					if (std::strcmp(text, d.enumLabels[i]) == 0)
					{
						*outValue = static_cast<double>(i);
						return true;
					}
				}
				*outValue = std::clamp(std::strtod(text, nullptr), d.minVal, d.maxVal);
				return true;
			}
		}
		return false;
	},
	/* flush */ [](const clap_plugin_t* p, const clap_input_events_t* in, const clap_output_events_t*) {
		auto* s = fromPlugin(p);
		if (!s || !in) { return; }
		const uint32_t n = in->size(in);
		for (uint32_t i = 0; i < n; ++i)
		{
			s->applyEvent(in->get(in, i));
		}
	}
};

const clap_plugin_state_t ClapSynthBase::s_stateExt = {
	/* save */ [](const clap_plugin_t* p, const clap_ostream_t* stream) -> bool {
		auto* s = fromPlugin(p);
		return s ? s->saveState(stream) : false;
	},
	/* load */ [](const clap_plugin_t* p, const clap_istream_t* stream) -> bool {
		auto* s = fromPlugin(p);
		return s ? s->loadState(stream) : false;
	}
};

const clap_plugin_preset_load_t ClapSynthBase::s_presetLoadExt = {
	/* from_location */ [](const clap_plugin_t* p, uint32_t locationKind, const char* /*location*/, const char* loadKey) -> bool {
		auto* s = fromPlugin(p);
		if (!s || locationKind != CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN) { return false; }
		return s->loadPresetById(loadKey);
	}
};

} // namespace ol::chiptune
