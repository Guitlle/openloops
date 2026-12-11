/*
 * ClapPluginInstance.h - Native CLAP plugin instance host wrapper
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

#ifndef OPENLOOPS_CLAP_PLUGIN_INSTANCE_H
#define OPENLOOPS_CLAP_PLUGIN_INSTANCE_H

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <thread>
#include <vector>

#include <clap/clap.h>

#include <QPointer>

#include "LmmsTypes.h"
#include "LockFreeRingQueue.h"
#include "SampleFrame.h"
#include "lmms_export.h"

class QWidget;

namespace lmms
{

struct ClapLibraryHandle;

struct LMMS_EXPORT ClapParamInfo
{
	clap_id id = CLAP_INVALID_ID;
	std::string name;
	std::string module;
	double minValue = 0.0;
	double maxValue = 1.0;
	double defaultValue = 0.0;
	clap_param_info_flags flags = 0;

	bool isAutomatable() const { return (flags & CLAP_PARAM_IS_AUTOMATABLE) != 0; }
	bool isStepped() const { return (flags & CLAP_PARAM_IS_STEPPED) != 0; }
	bool isHidden() const { return (flags & CLAP_PARAM_IS_HIDDEN) != 0; }
	bool isReadOnly() const { return (flags & CLAP_PARAM_IS_READONLY) != 0; }
	bool isModulatable() const { return (flags & CLAP_PARAM_IS_MODULATABLE) != 0; }
};

struct LMMS_EXPORT ClapTransportInfo
{
	double tempo = 120.0;
	double songPosBeats = 0.0;
	double barStartBeats = 0.0;
	int32_t barNumber = 0;
	uint16_t tsigNum = 4;
	uint16_t tsigDenom = 4;
	bool isPlaying = false;
	bool isLoopActive = false;
	double loopStartBeats = 0.0;
	double loopEndBeats = 0.0;
};

/**
 * Clean CLAP-based plugin instance seam.
 *
 * Enforces explicit CLAP lifecycle state transitions:
 *   Created -> Initialized -> Activated -> Processing
 * and isolates real-time audio processing from Qt/UI state.
 */
class LMMS_EXPORT ClapPluginInstance
{
public:
	enum class State
	{
		Created,
		Initialized,
		Activated,
		Processing
	};

	using ParamChangedCallback = std::function<void(clap_id, double)>;
	using ParamRescanCallback = std::function<void(clap_param_rescan_flags)>;
	using GuiResizeCallback = std::function<void(uint32_t, uint32_t)>;
	using GuiClosedCallback = std::function<void()>;
	using PresetLoadedCallback = std::function<void(uint32_t, const std::string&, const std::string&)>;

	ClapPluginInstance(
		std::shared_ptr<ClapLibraryHandle> library,
		const std::string& pluginId);
	~ClapPluginInstance();

	ClapPluginInstance(const ClapPluginInstance&) = delete;
	ClapPluginInstance& operator=(const ClapPluginInstance&) = delete;

	bool isValid() const { return m_plugin != nullptr && m_state != State::Created; }
	State state() const { return m_state.load(std::memory_order_acquire); }
	const std::string& pluginId() const { return m_pluginId; }
	const clap_plugin_descriptor_t* descriptor() const { return m_plugin ? m_plugin->desc : nullptr; }

	// Lifecycle [main-thread]
	bool activate(double sampleRate, uint32_t minFrames, uint32_t maxFrames);
	double sampleRate() const { return m_sampleRate; }
	uint32_t maxFrames() const { return m_maxFrames; }
	void deactivate();
	bool startProcessing();
	void stopProcessing();

	// Audio processing [audio-thread]
	void process(
		const SampleFrame* input,
		SampleFrame* output,
		uint32_t frames,
		const ClapTransportInfo& transport = {},
		const SampleFrame* sidechainInput = nullptr);

	// Note & MIDI event queueing (lock-free, thread-safe -> drained on audio thread)
	void pushNoteOn(int16_t channel, int16_t key, double velocity, int32_t noteId = -1, uint32_t sampleOffset = 0);
	void pushNoteOff(int16_t channel, int16_t key, double velocity = 0.0, int32_t noteId = -1, uint32_t sampleOffset = 0);
	void pushNoteExpression(int16_t channel, int16_t key, clap_note_expression exprId, double value, int32_t noteId = -1, uint32_t sampleOffset = 0);
	void pushMidi(uint8_t status, uint8_t data1, uint8_t data2, uint32_t sampleOffset = 0);

	// Parameters
	std::vector<ClapParamInfo> queryParams() const;
	bool getParamValue(clap_id id, double& outValue) const;
	void setParamValue(clap_id id, double value, uint32_t sampleOffset = 0);
	void pushParamMod(
		clap_id id, double amount,
		int16_t channel = -1, int16_t key = -1, int32_t noteId = -1,
		uint32_t sampleOffset = 0);
	void flushParams();
	std::string paramValueToText(clap_id id, double value) const;

	void setParamChangedCallback(ParamChangedCallback cb);
	void setParamRescanCallback(ParamRescanCallback cb);

	// Latency reporting (used by automatic DAG PDC)
	uint32_t latencySamples() const { return m_latencySamples.load(std::memory_order_relaxed); }

	// State serialization (CLAP_EXT_STATE)
	bool supportsState() const { return m_extState != nullptr; }
	std::vector<uint8_t> saveState() const;
	bool loadState(std::span<const uint8_t> data);

	// Native Preset Loading (CLAP_EXT_PRESET_LOAD)
	bool supportsPresetLoad() const { return m_extPresetLoad != nullptr && m_extPresetLoad->from_location != nullptr; }
	bool loadPresetFromLocation(uint32_t locationKind, const std::string& location, const std::string& loadKey = {});
	void setPresetLoadedCallback(PresetLoadedCallback cb);

	// Native GUI (CLAP_EXT_GUI)
	bool hasGui() const;
	bool isEmbeddedGuiSupported() const;
	bool openGui(QWidget* parentContainer = nullptr);
	void closeGui();
	bool isGuiOpen() const { return m_guiOpen; }
	bool isGuiFloating() const { return m_guiFloating; }
	bool getGuiSize(uint32_t& width, uint32_t& height) const;
	void setGuiResizeCallback(GuiResizeCallback cb);
	void setGuiClosedCallback(GuiClosedCallback cb);

	// Call periodically from main thread to service host->request_callback() and param feedback
	void processMainThreadCallbacks();

	// Audio port counts
	uint32_t audioInputPortCount() const { return m_audioInPorts; }
	uint32_t audioOutputPortCount() const { return m_audioOutPorts; }
	bool hasSidechainInput() const { return m_audioInPorts >= 2; }

private:
	struct HostEventSupport;

	struct QueuedEvent
	{
		union
		{
			clap_event_header_t header;
			clap_event_note_t note;
			clap_event_note_expression_t expr;
			clap_event_param_value_t paramValue;
			clap_event_param_mod_t paramMod;
			clap_event_midi_t midi;
		};
	};

	struct ParamChangeEvent
	{
		clap_id id = CLAP_INVALID_ID;
		double value = 0.0;
	};

	static constexpr size_t kMaxEventsPerBlock = 2048;

	struct AudioPortBuffers
	{
		uint32_t channelCount = 0;
		std::vector<std::vector<float>> channels;
		std::vector<float*> ptrs;
	};

	class InputEventList
	{
	public:
		InputEventList();
		void clear() { m_events.clear(); }
		void push(const QueuedEvent& ev)
		{
			if (m_events.size() < m_events.capacity())
			{
				m_events.push_back(ev);
			}
		}
		void clampTimes(uint32_t frames);
		void sortByTime();
		const clap_input_events_t* clapList() const { return &m_vtable; }

	private:
		static uint32_t sizeCb(const clap_input_events_t* list);
		static const clap_event_header_t* getCb(const clap_input_events_t* list, uint32_t index);

		std::vector<QueuedEvent> m_events;
		clap_input_events_t m_vtable{};
	};

	class OutputEventList
	{
	public:
		OutputEventList();
		void clear() { m_events.clear(); }
		const std::vector<QueuedEvent>& events() const { return m_events; }
		const clap_output_events_t* clapList() const { return &m_vtable; }

	private:
		static bool tryPushCb(const clap_output_events_t* list, const clap_event_header_t* event);

		std::vector<QueuedEvent> m_events;
		clap_output_events_t m_vtable{};
	};

	void initHostStruct();
	void queryExtensions();
	void queryAudioPortLayout();
	void queryParamCookies();
	void* cookieForParam(clap_id id) const;
	void updateLatency();
	void ensureEventSupport();
	void cleanupEventSupport();
	void pumpXWaylandEvents();
	void drainPendingEventsInto(InputEventList& dst);
	void queueOutputParamEvents(const OutputEventList& out);
	void drainOutputParamCallbacks();
	void stopProcessingLocked();
	void deactivateLocked();

	// CLAP host callbacks
	static const void* hostGetExtension(const clap_host_t* host, const char* extensionId);
	static void hostRequestRestart(const clap_host_t* host);
	static void hostRequestProcess(const clap_host_t* host);
	static void hostRequestCallback(const clap_host_t* host);

	// Host extension structs
	static void hostLog(const clap_host_t* host, clap_log_severity severity, const char* msg);
	static bool hostIsMainThread(const clap_host_t* host);
	static bool hostIsAudioThread(const clap_host_t* host);
	static void hostParamsRescan(const clap_host_t* host, clap_param_rescan_flags flags);
	static void hostParamsClear(const clap_host_t* host, clap_id paramId, clap_param_clear_flags flags);
	static void hostParamsRequestFlush(const clap_host_t* host);
	static void hostLatencyChanged(const clap_host_t* host);
	static void hostStateMarkDirty(const clap_host_t* host);
	static void hostGuiResizeHintsChanged(const clap_host_t* host);
	static bool hostGuiRequestResize(const clap_host_t* host, uint32_t width, uint32_t height);
	static bool hostGuiRequestShow(const clap_host_t* host);
	static bool hostGuiRequestHide(const clap_host_t* host);
	static void hostGuiClosed(const clap_host_t* host, bool wasDestroyed);
	static bool hostTimerRegister(const clap_host_t* host, uint32_t periodMs, clap_id* timerId);
	static bool hostTimerUnregister(const clap_host_t* host, clap_id timerId);
	static bool hostPosixFdRegister(const clap_host_t* host, int fd, clap_posix_fd_flags_t flags);
	static bool hostPosixFdModify(const clap_host_t* host, int fd, clap_posix_fd_flags_t flags);
	static bool hostPosixFdUnregister(const clap_host_t* host, int fd);
	static void hostPresetLoadOnError(const clap_host_t* host, uint32_t locationKind, const char* location,
		const char* loadKey, int32_t osError, const char* msg);
	static void hostPresetLoadLoaded(const clap_host_t* host, uint32_t locationKind, const char* location,
		const char* loadKey);

	std::shared_ptr<ClapLibraryHandle> m_library;
	std::string m_pluginId;
	clap_host_t m_host{};
	const clap_plugin_t* m_plugin = nullptr;

	// Plugin extensions
	const clap_plugin_audio_ports_t* m_extAudioPorts = nullptr;
	const clap_plugin_note_ports_t* m_extNotePorts = nullptr;
	bool m_prefersMidiNotes = false;
	const clap_plugin_params_t* m_extParams = nullptr;
	const clap_plugin_state_t* m_extState = nullptr;
	const clap_plugin_latency_t* m_extLatency = nullptr;
	const clap_plugin_gui_t* m_extGui = nullptr;
	const clap_plugin_timer_support_t* m_extTimerSupport = nullptr;
	const clap_plugin_posix_fd_support_t* m_extPosixFdSupport = nullptr;
	const clap_plugin_preset_load_t* m_extPresetLoad = nullptr;

	// State & threading
	std::atomic<State> m_state{State::Created};
	std::thread::id m_mainThreadId;
	std::atomic<std::thread::id> m_audioThreadId{};
	std::atomic<bool> m_callbackRequested{false};
	std::atomic<bool> m_flushRequested{false};
	std::atomic<bool> m_restartRequested{false};
	std::atomic<bool> m_latencyChangedRequested{false};
	std::atomic<clap_param_rescan_flags> m_paramsRescanFlags{0};
	std::atomic<uint32_t> m_latencySamples{0};
	// Guards lifecycle transitions (activate/deactivate/destroy/loadState/saveState) against concurrent process().
	// Audio thread uses try_to_lock so it NEVER blocks.
	mutable std::mutex m_processMutex;
	std::shared_ptr<std::atomic<bool>> m_alive = std::make_shared<std::atomic<bool>>(true);

	// Parameter cookie lookup (populated on main thread during init/queryExtensions, read-only during RT)
	std::vector<std::pair<clap_id, void*>> m_paramCookies;

	// Audio buffers (pre-allocated on activate for ALL declared input/output ports & channel counts)
	double m_sampleRate = 44100.0;
	uint32_t m_maxFrames = 0;
	int64_t m_steadyTime = 0;
	uint32_t m_audioInPorts = 0;
	uint32_t m_audioOutPorts = 0;
	std::vector<uint32_t> m_inPortChannels;
	std::vector<uint32_t> m_outPortChannels;
	std::vector<AudioPortBuffers> m_inPorts;
	std::vector<AudioPortBuffers> m_outPorts;
	std::vector<clap_audio_buffer_t> m_inClapBufs;
	std::vector<clap_audio_buffer_t> m_outClapBufs;

	// Lock-free RT event queues (zero mutexes / zero allocations on the RT audio thread)
	LockFreeRingQueue<QueuedEvent, kMaxEventsPerBlock> m_pendingEvents;
	LockFreeRingQueue<ParamChangeEvent, 512> m_outParamEvents;
	InputEventList m_inEvents;
	OutputEventList m_outEvents;

	// Callbacks (invoked on main thread only)
	mutable std::mutex m_callbackMutex;
	ParamChangedCallback m_paramChangedCb;
	ParamRescanCallback m_paramRescanCb;
	GuiResizeCallback m_guiResizeCb;
	GuiClosedCallback m_guiClosedCb;
	PresetLoadedCallback m_presetLoadedCb;

	// GUI & main-thread event loop state
	std::unique_ptr<HostEventSupport> m_eventSupport;
	QPointer<QWidget> m_guiParentContainer;
	bool m_guiOpen = false;
	bool m_guiFloating = false;
};

} // namespace lmms

#endif // OPENLOOPS_CLAP_PLUGIN_INSTANCE_H
