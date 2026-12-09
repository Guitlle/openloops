/*
 * ClapPluginInstance.cpp - Native CLAP plugin instance host wrapper
 *
 * Copyright (c) 2026 OpenLoops Studio Contributors
 *
 * This file is part of OpenLoops Studio (forked from LMMS).
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 */

#include "ClapPluginInstance.h"
#include "ClapLibraryHandle.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include <QDebug>
#include <QWidget>

#include "lmmsversion.h"

namespace lmms
{

// ============================================================================
// Event Lists
// ============================================================================

ClapPluginInstance::InputEventList::InputEventList()
{
	m_events.reserve(kMaxEventsPerBlock);
	m_vtable.ctx = this;
	m_vtable.size = &InputEventList::sizeCb;
	m_vtable.get = &InputEventList::getCb;
}

void ClapPluginInstance::InputEventList::sortByTime()
{
	// Stable in-place insertion sort: O(n) for nearly-sorted audio buffers, 0 heap allocations.
	for (size_t i = 1; i < m_events.size(); ++i)
	{
		const QueuedEvent key = m_events[i];
		size_t j = i;
		while (j > 0 && m_events[j - 1].header.time > key.header.time)
		{
			m_events[j] = m_events[j - 1];
			--j;
		}
		m_events[j] = key;
	}
}

uint32_t ClapPluginInstance::InputEventList::sizeCb(const clap_input_events_t* list)
{
	auto* self = static_cast<const InputEventList*>(list->ctx);
	return static_cast<uint32_t>(self->m_events.size());
}

const clap_event_header_t* ClapPluginInstance::InputEventList::getCb(
	const clap_input_events_t* list, uint32_t index)
{
	auto* self = static_cast<const InputEventList*>(list->ctx);
	return &self->m_events[index].header;
}

ClapPluginInstance::OutputEventList::OutputEventList()
{
	m_events.reserve(kMaxEventsPerBlock);
	m_vtable.ctx = this;
	m_vtable.try_push = &OutputEventList::tryPushCb;
}

bool ClapPluginInstance::OutputEventList::tryPushCb(
	const clap_output_events_t* list, const clap_event_header_t* event)
{
	if (!event || event->size > sizeof(QueuedEvent)) { return false; }
	auto* self = static_cast<OutputEventList*>(list->ctx);
	if (self->m_events.size() >= self->m_events.capacity()) { return false; }
	QueuedEvent q{};
	std::memcpy(&q, event, event->size);
	self->m_events.push_back(q);
	return true;
}

// ============================================================================
// ClapPluginInstance Lifecycle
// ============================================================================

ClapPluginInstance::ClapPluginInstance(
	std::shared_ptr<ClapLibraryHandle> library,
	const std::string& pluginId)
	: m_library(std::move(library))
	, m_pluginId(pluginId)
	, m_mainThreadId(std::this_thread::get_id())
{
	initHostStruct();

	if (!m_library || !m_library->factory || !m_library->factory->create_plugin)
	{
		return;
	}

	m_plugin = m_library->factory->create_plugin(
		m_library->factory, &m_host, m_pluginId.c_str());
	if (!m_plugin)
	{
		qWarning() << "CLAP: Failed to create plugin instance for" << QString::fromStdString(m_pluginId);
		return;
	}

	if (!m_plugin->init || !m_plugin->init(m_plugin))
	{
		qWarning() << "CLAP: plugin->init() failed for" << QString::fromStdString(m_pluginId);
		if (m_plugin->destroy) { m_plugin->destroy(m_plugin); }
		m_plugin = nullptr;
		return;
	}

	m_state.store(State::Initialized, std::memory_order_release);
	queryExtensions();
	updateLatency();
}

ClapPluginInstance::~ClapPluginInstance()
{
	closeGui();
	stopProcessing();
	deactivate();

	if (m_plugin && m_plugin->destroy)
	{
		m_plugin->destroy(m_plugin);
		m_plugin = nullptr;
	}
	m_state.store(State::Created, std::memory_order_release);
}

void ClapPluginInstance::initHostStruct()
{
	m_host.clap_version = CLAP_VERSION;
	m_host.host_data = this;
	m_host.name = "OpenLoops Studio";
	m_host.vendor = "OpenLoops Studio Contributors";
	m_host.url = "https://github.com/openloops-daw/openloops";
	m_host.version = LMMS_VERSION;
	m_host.get_extension = &ClapPluginInstance::hostGetExtension;
	m_host.request_restart = &ClapPluginInstance::hostRequestRestart;
	m_host.request_process = &ClapPluginInstance::hostRequestProcess;
	m_host.request_callback = &ClapPluginInstance::hostRequestCallback;
}

void ClapPluginInstance::queryExtensions()
{
	if (!m_plugin || !m_plugin->get_extension) { return; }

	m_extAudioPorts = static_cast<const clap_plugin_audio_ports_t*>(
		m_plugin->get_extension(m_plugin, CLAP_EXT_AUDIO_PORTS));
	m_extNotePorts = static_cast<const clap_plugin_note_ports_t*>(
		m_plugin->get_extension(m_plugin, CLAP_EXT_NOTE_PORTS));
	m_extParams = static_cast<const clap_plugin_params_t*>(
		m_plugin->get_extension(m_plugin, CLAP_EXT_PARAMS));
	m_extState = static_cast<const clap_plugin_state_t*>(
		m_plugin->get_extension(m_plugin, CLAP_EXT_STATE));
	m_extLatency = static_cast<const clap_plugin_latency_t*>(
		m_plugin->get_extension(m_plugin, CLAP_EXT_LATENCY));
	m_extGui = static_cast<const clap_plugin_gui_t*>(
		m_plugin->get_extension(m_plugin, CLAP_EXT_GUI));

	if (m_extAudioPorts && m_extAudioPorts->count)
	{
		m_audioInPorts = m_extAudioPorts->count(m_plugin, true);
		m_audioOutPorts = m_extAudioPorts->count(m_plugin, false);
	}
	else
	{
		m_audioInPorts = 1;
		m_audioOutPorts = 1;
	}
}

void ClapPluginInstance::updateLatency()
{
	if (m_plugin && m_extLatency && m_extLatency->get)
	{
		m_latencySamples.store(m_extLatency->get(m_plugin), std::memory_order_relaxed);
	}
}

bool ClapPluginInstance::activate(double sampleRate, uint32_t minFrames, uint32_t maxFrames)
{
	if (!isValid() || maxFrames == 0) { return false; }

	const auto cur = m_state.load(std::memory_order_acquire);
	if (cur == State::Processing) { stopProcessing(); }
	if (m_state.load(std::memory_order_acquire) == State::Activated) { deactivate(); }

	m_sampleRate = sampleRate;
	m_maxFrames = maxFrames;
	m_inLeft.assign(maxFrames, 0.0f);
	m_inRight.assign(maxFrames, 0.0f);
	m_sidechainLeft.assign(maxFrames, 0.0f);
	m_sidechainRight.assign(maxFrames, 0.0f);
	m_outLeft.assign(maxFrames, 0.0f);
	m_outRight.assign(maxFrames, 0.0f);

	if (m_plugin->activate && !m_plugin->activate(m_plugin, sampleRate, minFrames, maxFrames))
	{
		qWarning() << "CLAP: activate() failed for" << QString::fromStdString(m_pluginId);
		return false;
	}

	m_state.store(State::Activated, std::memory_order_release);
	updateLatency();
	return true;
}

void ClapPluginInstance::deactivate()
{
	if (!m_plugin) { return; }
	if (m_state.load(std::memory_order_acquire) == State::Processing)
	{
		stopProcessing();
	}
	if (m_state.load(std::memory_order_acquire) == State::Activated)
	{
		if (m_plugin->deactivate) { m_plugin->deactivate(m_plugin); }
		m_state.store(State::Initialized, std::memory_order_release);
	}
}

bool ClapPluginInstance::startProcessing()
{
	if (!m_plugin) { return false; }
	const auto cur = m_state.load(std::memory_order_acquire);
	if (cur == State::Processing) { return true; }
	if (cur != State::Activated) { return false; }

	if (m_plugin->start_processing && !m_plugin->start_processing(m_plugin))
	{
		qWarning() << "CLAP: start_processing() failed for" << QString::fromStdString(m_pluginId);
		return false;
	}

	m_state.store(State::Processing, std::memory_order_release);
	return true;
}

void ClapPluginInstance::stopProcessing()
{
	if (!m_plugin) { return; }
	if (m_state.load(std::memory_order_acquire) == State::Processing)
	{
		if (m_plugin->stop_processing) { m_plugin->stop_processing(m_plugin); }
		m_state.store(State::Activated, std::memory_order_release);
	}
}

// ============================================================================
// Audio & Event Processing
// ============================================================================

void ClapPluginInstance::process(
	const SampleFrame* input,
	SampleFrame* output,
	uint32_t frames,
	const ClapTransportInfo& transportInfo,
	const SampleFrame* sidechainInput)
{
	if (!output || frames == 0) { return; }

	const auto cur = m_state.load(std::memory_order_acquire);
	if (!m_plugin || !m_plugin->process || (cur != State::Processing && cur != State::Activated))
	{
		for (uint32_t i = 0; i < frames; ++i)
		{
			output[i][0] = 0.0f;
			output[i][1] = 0.0f;
		}
		return;
	}

	if (cur == State::Activated && !startProcessing())
	{
		for (uint32_t i = 0; i < frames; ++i)
		{
			output[i][0] = 0.0f;
			output[i][1] = 0.0f;
		}
		return;
	}

	const uint32_t n = std::min(frames, m_maxFrames);
	m_audioThreadId.store(std::this_thread::get_id(), std::memory_order_relaxed);

	// Deinterleave main input into pre-allocated planar buffers
	if (input)
	{
		for (uint32_t i = 0; i < n; ++i)
		{
			m_inLeft[i] = input[i][0];
			m_inRight[i] = input[i][1];
		}
	}
	else
	{
		std::fill_n(m_inLeft.begin(), n, 0.0f);
		std::fill_n(m_inRight.begin(), n, 0.0f);
	}

	// Deinterleave optional sidechain / aux input bus (bus 1)
	if (m_audioInPorts >= 2)
	{
		if (sidechainInput)
		{
			for (uint32_t i = 0; i < n; ++i)
			{
				m_sidechainLeft[i] = sidechainInput[i][0];
				m_sidechainRight[i] = sidechainInput[i][1];
			}
		}
		else
		{
			std::fill_n(m_sidechainLeft.begin(), n, 0.0f);
			std::fill_n(m_sidechainRight.begin(), n, 0.0f);
		}
	}

	std::fill_n(m_outLeft.begin(), n, 0.0f);
	std::fill_n(m_outRight.begin(), n, 0.0f);

	float* inPtrs[2] = { m_inLeft.data(), m_inRight.data() };
	float* scPtrs[2] = { m_sidechainLeft.data(), m_sidechainRight.data() };
	float* outPtrs[2] = { m_outLeft.data(), m_outRight.data() };

	clap_audio_buffer_t inBufs[2]{};
	inBufs[0].data32 = inPtrs;
	inBufs[0].data64 = nullptr;
	inBufs[0].channel_count = 2;
	inBufs[0].latency = 0;
	inBufs[0].constant_mask = 0;

	inBufs[1].data32 = scPtrs;
	inBufs[1].data64 = nullptr;
	inBufs[1].channel_count = 2;
	inBufs[1].latency = 0;
	inBufs[1].constant_mask = 0;

	clap_audio_buffer_t outBuf{};
	outBuf.data32 = outPtrs;
	outBuf.data64 = nullptr;
	outBuf.channel_count = 2;
	outBuf.latency = 0;
	outBuf.constant_mask = 0;

	clap_event_transport_t transport{};
	transport.header.size = sizeof(clap_event_transport_t);
	transport.header.time = 0;
	transport.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
	transport.header.type = CLAP_EVENT_TRANSPORT;
	transport.header.flags = 0;
	transport.flags = CLAP_TRANSPORT_HAS_TEMPO | CLAP_TRANSPORT_HAS_BEATS_TIMELINE
		| CLAP_TRANSPORT_HAS_TIME_SIGNATURE
		| (transportInfo.isPlaying ? CLAP_TRANSPORT_IS_PLAYING : 0)
		| (transportInfo.isLoopActive ? CLAP_TRANSPORT_IS_LOOP_ACTIVE : 0);
	transport.song_pos_beats = static_cast<clap_beattime>(
		std::llround(transportInfo.songPosBeats * static_cast<double>(CLAP_BEATTIME_FACTOR)));
	transport.bar_start = static_cast<clap_beattime>(
		std::llround(transportInfo.barStartBeats * static_cast<double>(CLAP_BEATTIME_FACTOR)));
	transport.bar_number = transportInfo.barNumber;
	transport.loop_start_beats = static_cast<clap_beattime>(
		std::llround(transportInfo.loopStartBeats * static_cast<double>(CLAP_BEATTIME_FACTOR)));
	transport.loop_end_beats = static_cast<clap_beattime>(
		std::llround(transportInfo.loopEndBeats * static_cast<double>(CLAP_BEATTIME_FACTOR)));
	transport.tempo = transportInfo.tempo;
	transport.tempo_inc = 0.0;
	transport.tsig_num = transportInfo.tsigNum;
	transport.tsig_denom = transportInfo.tsigDenom;

	m_inEvents.clear();
	drainPendingEventsInto(m_inEvents);
	m_inEvents.sortByTime();
	m_outEvents.clear();

	const uint32_t activeInPorts = std::min<uint32_t>(m_audioInPorts, 2);

	clap_process_t proc{};
	proc.steady_time = m_steadyTime;
	proc.frames_count = n;
	proc.transport = &transport;
	proc.audio_inputs = activeInPorts > 0 ? inBufs : nullptr;
	proc.audio_outputs = m_audioOutPorts > 0 ? &outBuf : nullptr;
	proc.audio_inputs_count = activeInPorts;
	proc.audio_outputs_count = m_audioOutPorts > 0 ? 1 : 0;
	proc.in_events = m_inEvents.clapList();
	proc.out_events = m_outEvents.clapList();

	m_plugin->process(m_plugin, &proc);
	m_steadyTime += n;

	queueOutputParamEvents(m_outEvents);

	// Interleave output back to SampleFrame
	for (uint32_t i = 0; i < n; ++i)
	{
		output[i][0] = m_outLeft[i];
		output[i][1] = m_outRight[i];
	}
	for (uint32_t i = n; i < frames; ++i)
	{
		output[i][0] = 0.0f;
		output[i][1] = 0.0f;
	}
}

void ClapPluginInstance::drainPendingEventsInto(InputEventList& dst)
{
	QueuedEvent ev{};
	while (m_pendingEvents.tryPop(ev))
	{
		dst.push(ev);
	}
}

void ClapPluginInstance::queueOutputParamEvents(const OutputEventList& out)
{
	for (const auto& ev : out.events())
	{
		if (ev.header.space_id == CLAP_CORE_EVENT_SPACE_ID
			&& ev.header.type == CLAP_EVENT_PARAM_VALUE)
		{
			m_outParamEvents.tryPush(ParamChangeEvent{ ev.paramValue.param_id, ev.paramValue.value });
		}
	}
}

void ClapPluginInstance::drainOutputParamCallbacks()
{
	ParamChangedCallback cb;
	{
		std::lock_guard<std::mutex> lock(m_callbackMutex);
		cb = m_paramChangedCb;
	}

	ParamChangeEvent ev{};
	while (m_outParamEvents.tryPop(ev))
	{
		if (cb) { cb(ev.id, ev.value); }
	}
}

void ClapPluginInstance::pushNoteOn(
	int16_t channel, int16_t key, double velocity, int32_t noteId, uint32_t sampleOffset)
{
	QueuedEvent ev{};
	ev.note.header.size = sizeof(clap_event_note_t);
	ev.note.header.time = sampleOffset;
	ev.note.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
	ev.note.header.type = CLAP_EVENT_NOTE_ON;
	ev.note.header.flags = 0;
	ev.note.note_id = noteId;
	ev.note.port_index = 0;
	ev.note.channel = channel;
	ev.note.key = key;
	ev.note.velocity = std::clamp(velocity, 0.0, 1.0);

	m_pendingEvents.tryPush(ev);
}

void ClapPluginInstance::pushNoteOff(
	int16_t channel, int16_t key, double velocity, int32_t noteId, uint32_t sampleOffset)
{
	QueuedEvent ev{};
	ev.note.header.size = sizeof(clap_event_note_t);
	ev.note.header.time = sampleOffset;
	ev.note.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
	ev.note.header.type = CLAP_EVENT_NOTE_OFF;
	ev.note.header.flags = 0;
	ev.note.note_id = noteId;
	ev.note.port_index = 0;
	ev.note.channel = channel;
	ev.note.key = key;
	ev.note.velocity = std::clamp(velocity, 0.0, 1.0);

	m_pendingEvents.tryPush(ev);
}

void ClapPluginInstance::pushNoteExpression(
	int16_t channel, int16_t key, clap_note_expression exprId, double value, int32_t noteId, uint32_t sampleOffset)
{
	QueuedEvent ev{};
	ev.expr.header.size = sizeof(clap_event_note_expression_t);
	ev.expr.header.time = sampleOffset;
	ev.expr.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
	ev.expr.header.type = CLAP_EVENT_NOTE_EXPRESSION;
	ev.expr.header.flags = 0;
	ev.expr.expression_id = exprId;
	ev.expr.note_id = noteId;
	ev.expr.port_index = 0;
	ev.expr.channel = channel;
	ev.expr.key = key;
	ev.expr.value = value;

	m_pendingEvents.tryPush(ev);
}

void ClapPluginInstance::pushMidi(uint8_t status, uint8_t data1, uint8_t data2, uint32_t sampleOffset)
{
	QueuedEvent ev{};
	ev.midi.header.size = sizeof(clap_event_midi_t);
	ev.midi.header.time = sampleOffset;
	ev.midi.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
	ev.midi.header.type = CLAP_EVENT_MIDI;
	ev.midi.header.flags = 0;
	ev.midi.port_index = 0;
	ev.midi.data[0] = status;
	ev.midi.data[1] = data1;
	ev.midi.data[2] = data2;

	m_pendingEvents.tryPush(ev);
}

// ============================================================================
// Parameters
// ============================================================================

std::vector<ClapParamInfo> ClapPluginInstance::queryParams() const
{
	std::vector<ClapParamInfo> result;
	if (!m_plugin || !m_extParams || !m_extParams->count || !m_extParams->get_info)
	{
		return result;
	}

	const uint32_t count = m_extParams->count(m_plugin);
	result.reserve(count);
	for (uint32_t i = 0; i < count; ++i)
	{
		clap_param_info_t info{};
		if (m_extParams->get_info(m_plugin, i, &info))
		{
			ClapParamInfo p;
			p.id = info.id;
			p.name = info.name;
			p.module = info.module;
			p.minValue = info.min_value;
			p.maxValue = info.max_value;
			p.defaultValue = info.default_value;
			p.flags = info.flags;
			result.push_back(std::move(p));
		}
	}
	return result;
}

bool ClapPluginInstance::getParamValue(clap_id id, double& outValue) const
{
	if (!m_plugin || !m_extParams || !m_extParams->get_value) { return false; }
	return m_extParams->get_value(m_plugin, id, &outValue);
}

void ClapPluginInstance::setParamValue(clap_id id, double value, uint32_t sampleOffset)
{
	QueuedEvent ev{};
	ev.paramValue.header.size = sizeof(clap_event_param_value_t);
	ev.paramValue.header.time = sampleOffset;
	ev.paramValue.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
	ev.paramValue.header.type = CLAP_EVENT_PARAM_VALUE;
	ev.paramValue.header.flags = 0;
	ev.paramValue.param_id = id;
	ev.paramValue.cookie = nullptr;
	ev.paramValue.note_id = -1;
	ev.paramValue.port_index = -1;
	ev.paramValue.channel = -1;
	ev.paramValue.key = -1;
	ev.paramValue.value = value;

	m_pendingEvents.tryPush(ev);

	if (m_state.load(std::memory_order_acquire) != State::Processing)
	{
		flushParams();
	}
}

void ClapPluginInstance::pushParamMod(
	clap_id id, double amount,
	int16_t channel, int16_t key, int32_t noteId,
	uint32_t sampleOffset)
{
	QueuedEvent ev{};
	ev.paramMod.header.size = sizeof(clap_event_param_mod_t);
	ev.paramMod.header.time = sampleOffset;
	ev.paramMod.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
	ev.paramMod.header.type = CLAP_EVENT_PARAM_MOD;
	ev.paramMod.header.flags = 0;
	ev.paramMod.param_id = id;
	ev.paramMod.cookie = nullptr;
	ev.paramMod.note_id = noteId;
	ev.paramMod.port_index = (channel >= 0 || key >= 0 || noteId >= 0) ? 0 : -1;
	ev.paramMod.channel = channel;
	ev.paramMod.key = key;
	ev.paramMod.amount = amount;

	m_pendingEvents.tryPush(ev);
}

void ClapPluginInstance::flushParams()
{
	if (!m_plugin || !m_extParams || !m_extParams->flush) { return; }
	if (m_state.load(std::memory_order_acquire) == State::Processing) { return; }

	InputEventList in;
	OutputEventList out;
	drainPendingEventsInto(in);
	in.sortByTime();
	m_extParams->flush(m_plugin, in.clapList(), out.clapList());
	queueOutputParamEvents(out);
	drainOutputParamCallbacks();
}

std::string ClapPluginInstance::paramValueToText(clap_id id, double value) const
{
	if (!m_plugin || !m_extParams || !m_extParams->value_to_text)
	{
		return std::to_string(value);
	}
	char buf[128] = {};
	if (m_extParams->value_to_text(m_plugin, id, value, buf, sizeof(buf)))
	{
		return std::string(buf);
	}
	return std::to_string(value);
}

void ClapPluginInstance::setParamChangedCallback(ParamChangedCallback cb)
{
	std::lock_guard<std::mutex> lock(m_callbackMutex);
	m_paramChangedCb = std::move(cb);
}

// ============================================================================
// State Serialization
// ============================================================================

std::vector<uint8_t> ClapPluginInstance::saveState() const
{
	std::vector<uint8_t> buffer;
	if (!m_plugin || !m_extState || !m_extState->save) { return buffer; }

	clap_ostream_t stream{};
	stream.ctx = &buffer;
	stream.write = [](const clap_ostream_t* s, const void* data, uint64_t size) -> int64_t {
		auto* dst = static_cast<std::vector<uint8_t>*>(s->ctx);
		const auto* bytes = static_cast<const uint8_t*>(data);
		dst->insert(dst->end(), bytes, bytes + size);
		return static_cast<int64_t>(size);
	};

	if (!m_extState->save(m_plugin, &stream))
	{
		buffer.clear();
	}
	return buffer;
}

bool ClapPluginInstance::loadState(std::span<const uint8_t> data)
{
	if (!m_plugin || !m_extState || !m_extState->load || data.empty()) { return false; }

	struct ReadCtx
	{
		std::span<const uint8_t> data;
		size_t offset = 0;
	};
	ReadCtx ctx{ data, 0 };

	clap_istream_t stream{};
	stream.ctx = &ctx;
	stream.read = [](const clap_istream_t* s, void* out, uint64_t size) -> int64_t {
		auto* c = static_cast<ReadCtx*>(s->ctx);
		const size_t remaining = c->data.size() - c->offset;
		if (remaining == 0) { return 0; }
		const size_t toRead = std::min<size_t>(remaining, static_cast<size_t>(size));
		std::memcpy(out, c->data.data() + c->offset, toRead);
		c->offset += toRead;
		return static_cast<int64_t>(toRead);
	};

	return m_extState->load(m_plugin, &stream);
}

// ============================================================================
// Native GUI
// ============================================================================

static const char* nativeWindowApi()
{
#if defined(_WIN32)
	return CLAP_WINDOW_API_WIN32;
#elif defined(__APPLE__)
	return CLAP_WINDOW_API_COCOA;
#else
	return CLAP_WINDOW_API_X11;
#endif
}

bool ClapPluginInstance::hasGui() const
{
	if (!m_plugin || !m_extGui || !m_extGui->is_api_supported) { return false; }
	const char* api = nativeWindowApi();
	return m_extGui->is_api_supported(m_plugin, api, false)
		|| m_extGui->is_api_supported(m_plugin, api, true);
}

bool ClapPluginInstance::openGui(QWidget* parentContainer)
{
	if (!hasGui()) { return false; }
	if (m_guiOpen) { return true; }

	const char* api = nativeWindowApi();
	const bool canEmbed = parentContainer != nullptr && m_extGui->is_api_supported(m_plugin, api, false);
	const bool floating = !canEmbed;

	if (!m_extGui->create || !m_extGui->create(m_plugin, api, floating))
	{
		return false;
	}

	if (!floating && parentContainer)
	{
		uint32_t w = 640;
		uint32_t h = 400;
		if (m_extGui->get_size && m_extGui->get_size(m_plugin, &w, &h))
		{
			parentContainer->setMinimumSize(static_cast<int>(w), static_cast<int>(h));
			parentContainer->resize(static_cast<int>(w), static_cast<int>(h));
		}

		clap_window_t win{};
		win.api = api;
#if defined(_WIN32)
		win.win32 = reinterpret_cast<clap_hwnd>(parentContainer->winId());
#elif defined(__APPLE__)
		win.cocoa = reinterpret_cast<clap_nsview>(parentContainer->winId());
#else
		win.x11 = static_cast<clap_xwnd>(parentContainer->winId());
#endif
		if (m_extGui->set_parent && !m_extGui->set_parent(m_plugin, &win))
		{
			if (m_extGui->destroy) { m_extGui->destroy(m_plugin); }
			return false;
		}
	}

	if (m_extGui->show && !m_extGui->show(m_plugin))
	{
		if (m_extGui->destroy) { m_extGui->destroy(m_plugin); }
		return false;
	}

	m_guiOpen = true;
	m_guiFloating = floating;
	return true;
}

void ClapPluginInstance::closeGui()
{
	if (!m_guiOpen || !m_plugin || !m_extGui) { return; }
	if (m_extGui->hide) { m_extGui->hide(m_plugin); }
	if (m_extGui->destroy) { m_extGui->destroy(m_plugin); }
	m_guiOpen = false;
	m_guiFloating = false;
}

bool ClapPluginInstance::getGuiSize(uint32_t& width, uint32_t& height) const
{
	if (!m_guiOpen || !m_plugin || !m_extGui || !m_extGui->get_size) { return false; }
	return m_extGui->get_size(m_plugin, &width, &height);
}

void ClapPluginInstance::processMainThreadCallbacks()
{
	if (!m_plugin) { return; }
	if (m_callbackRequested.exchange(false, std::memory_order_acq_rel))
	{
		if (m_plugin->on_main_thread) { m_plugin->on_main_thread(m_plugin); }
	}
	if (m_flushRequested.exchange(false, std::memory_order_acq_rel))
	{
		flushParams();
	}
	drainOutputParamCallbacks();
}

// ============================================================================
// CLAP Host Callbacks
// ============================================================================

const void* ClapPluginInstance::hostGetExtension(const clap_host_t*, const char* extensionId)
{
	if (!extensionId) { return nullptr; }

	static const clap_host_log_t hostLogExt = { &ClapPluginInstance::hostLog };
	static const clap_host_thread_check_t hostThreadCheckExt = {
		&ClapPluginInstance::hostIsMainThread,
		&ClapPluginInstance::hostIsAudioThread
	};
	static const clap_host_params_t hostParamsExt = {
		&ClapPluginInstance::hostParamsRescan,
		&ClapPluginInstance::hostParamsClear,
		&ClapPluginInstance::hostParamsRequestFlush
	};
	static const clap_host_latency_t hostLatencyExt = {
		&ClapPluginInstance::hostLatencyChanged
	};
	static const clap_host_state_t hostStateExt = {
		&ClapPluginInstance::hostStateMarkDirty
	};
	static const clap_host_gui_t hostGuiExt = {
		&ClapPluginInstance::hostGuiResizeHintsChanged,
		&ClapPluginInstance::hostGuiRequestResize,
		&ClapPluginInstance::hostGuiRequestShow,
		&ClapPluginInstance::hostGuiRequestHide,
		&ClapPluginInstance::hostGuiClosed
	};

	if (std::strcmp(extensionId, CLAP_EXT_LOG) == 0) { return &hostLogExt; }
	if (std::strcmp(extensionId, CLAP_EXT_THREAD_CHECK) == 0) { return &hostThreadCheckExt; }
	if (std::strcmp(extensionId, CLAP_EXT_PARAMS) == 0) { return &hostParamsExt; }
	if (std::strcmp(extensionId, CLAP_EXT_LATENCY) == 0) { return &hostLatencyExt; }
	if (std::strcmp(extensionId, CLAP_EXT_STATE) == 0) { return &hostStateExt; }
	if (std::strcmp(extensionId, CLAP_EXT_GUI) == 0) { return &hostGuiExt; }
	return nullptr;
}

void ClapPluginInstance::hostRequestRestart(const clap_host_t* host)
{
	auto* self = static_cast<ClapPluginInstance*>(host->host_data);
	if (self) { self->m_callbackRequested.store(true, std::memory_order_release); }
}

void ClapPluginInstance::hostRequestProcess(const clap_host_t*) {}

void ClapPluginInstance::hostRequestCallback(const clap_host_t* host)
{
	auto* self = static_cast<ClapPluginInstance*>(host->host_data);
	if (self) { self->m_callbackRequested.store(true, std::memory_order_release); }
}

void ClapPluginInstance::hostLog(const clap_host_t*, clap_log_severity severity, const char* msg)
{
	if (!msg) { return; }
	if (severity >= CLAP_LOG_ERROR) { qWarning() << "CLAP [err]:" << msg; }
	else if (severity == CLAP_LOG_WARNING) { qWarning() << "CLAP [warn]:" << msg; }
	else { qDebug() << "CLAP:" << msg; }
}

bool ClapPluginInstance::hostIsMainThread(const clap_host_t* host)
{
	auto* self = static_cast<const ClapPluginInstance*>(host->host_data);
	return self && std::this_thread::get_id() == self->m_mainThreadId;
}

bool ClapPluginInstance::hostIsAudioThread(const clap_host_t* host)
{
	auto* self = static_cast<const ClapPluginInstance*>(host->host_data);
	return self && std::this_thread::get_id() == self->m_audioThreadId.load(std::memory_order_relaxed);
}

void ClapPluginInstance::hostParamsRescan(const clap_host_t* host, clap_param_rescan_flags)
{
	auto* self = static_cast<ClapPluginInstance*>(host->host_data);
	if (self) { self->m_callbackRequested.store(true, std::memory_order_release); }
}

void ClapPluginInstance::hostParamsClear(const clap_host_t*, clap_id, clap_param_clear_flags) {}

void ClapPluginInstance::hostParamsRequestFlush(const clap_host_t* host)
{
	auto* self = static_cast<ClapPluginInstance*>(host->host_data);
	if (self) { self->m_flushRequested.store(true, std::memory_order_release); }
}

void ClapPluginInstance::hostLatencyChanged(const clap_host_t* host)
{
	auto* self = static_cast<ClapPluginInstance*>(host->host_data);
	if (self) { self->updateLatency(); }
}

void ClapPluginInstance::hostStateMarkDirty(const clap_host_t*) {}
void ClapPluginInstance::hostGuiResizeHintsChanged(const clap_host_t*) {}

bool ClapPluginInstance::hostGuiRequestResize(const clap_host_t* host, uint32_t width, uint32_t height)
{
	auto* self = static_cast<ClapPluginInstance*>(host->host_data);
	if (!self) { return false; }
	if (self->m_guiResizeCb)
	{
		self->m_guiResizeCb(width, height);
		return true;
	}
	return false;
}

bool ClapPluginInstance::hostGuiRequestShow(const clap_host_t*) { return true; }
bool ClapPluginInstance::hostGuiRequestHide(const clap_host_t*) { return true; }

void ClapPluginInstance::hostGuiClosed(const clap_host_t* host, bool wasDestroyed)
{
	auto* self = static_cast<ClapPluginInstance*>(host->host_data);
	if (!self) { return; }
	if (wasDestroyed) { self->m_guiOpen = false; }
	if (self->m_guiClosedCb) { self->m_guiClosedCb(); }
}

} // namespace lmms
