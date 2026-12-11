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
#include <unordered_map>

#include <QCoreApplication>
#include <QDebug>
#include <QGuiApplication>
#include <QMetaObject>
#include <QSocketNotifier>
#include <QThread>
#include <QTimer>
#include <QWidget>

#include "lmmsversion.h"

#if !defined(_WIN32) && !defined(__APPLE__) && __has_include(<X11/Xlib.h>)
#define OPENLOOPS_HAS_X11_HEADERS 1
#include <dlfcn.h>
#include <X11/Xlib.h>
#undef None
#undef Bool
#undef Status
#undef KeyPress
#undef KeyRelease
#undef FocusIn
#undef FocusOut
#undef FontChange
#undef CursorShape
#endif

namespace lmms
{

namespace
{

// Marks whether the current thread is actively inside an audio-thread CLAP call.
// Guarantees hostIsAudioThread() == true and hostIsMainThread() == false inside
// start_processing(), process(), and stop_processing() — even in single-threaded
// offline freeze/bounce or headless unit tests!
thread_local bool t_inClapAudioCallback = false;

struct AudioThreadScope
{
	bool prev = false;
	AudioThreadScope() : prev(t_inClapAudioCallback) { t_inClapAudioCallback = true; }
	~AudioThreadScope() { t_inClapAudioCallback = prev; }
};

bool isWaylandPlatform()
{
	return QGuiApplication::instance() != nullptr
		&& QGuiApplication::platformName().contains(QStringLiteral("wayland"), Qt::CaseInsensitive);
}

void retireQObject(QObject* obj)
{
	if (!obj) { return; }
	obj->disconnect();
	if (QCoreApplication::instance())
	{
		obj->deleteLater();
	}
	else
	{
		delete obj;
	}
}

#ifdef OPENLOOPS_HAS_X11_HEADERS
struct X11Api
{
	void* lib = nullptr;
	int (*initThreads)() = nullptr;
	Display* (*openDisplay)(const char*) = nullptr;
	int (*closeDisplay)(Display*) = nullptr;
	int (*defaultScreen)(Display*) = nullptr;
	Window (*rootWindow)(Display*, int) = nullptr;
	unsigned long (*blackPixel)(Display*, int) = nullptr;
	Window (*createSimpleWindow)(Display*, Window, int, int, unsigned int, unsigned int, unsigned int, unsigned long, unsigned long) = nullptr;
	int (*destroyWindow)(Display*, Window) = nullptr;
	int (*mapWindow)(Display*, Window) = nullptr;
	int (*mapRaised)(Display*, Window) = nullptr;
	int (*unmapWindow)(Display*, Window) = nullptr;
	int (*resizeWindow)(Display*, Window, unsigned int, unsigned int) = nullptr;
	int (*storeName)(Display*, Window, const char*) = nullptr;
	Atom (*internAtom)(Display*, const char*, int) = nullptr;
	int (*setWMProtocols)(Display*, Window, Atom*, int) = nullptr;
	int (*selectInput)(Display*, Window, long) = nullptr;
	int (*changeProperty)(Display*, Window, Atom, Atom, int, int, const unsigned char*, int) = nullptr;
	int (*sendEvent)(Display*, Window, int, long, XEvent*) = nullptr;
	int (*flush)(Display*) = nullptr;
	int (*sync)(Display*, int) = nullptr;
	int (*pending)(Display*) = nullptr;
	int (*nextEvent)(Display*, XEvent*) = nullptr;
	int (*connectionNumber)(Display*) = nullptr;
	int (*(*setErrorHandler)(int (*)(Display*, XErrorEvent*)))(Display*, XErrorEvent*) = nullptr;

	bool loaded() const { return lib != nullptr && openDisplay != nullptr; }

	static int nonFatalXErrorHandler(Display*, XErrorEvent* ev)
	{
		if (ev)
		{
			qWarning() << "CLAP X11 non-fatal error: code=" << static_cast<int>(ev->error_code)
					   << "req=" << static_cast<int>(ev->request_code)
					   << "minor=" << static_cast<int>(ev->minor_code);
		}
		return 0;
	}

	static const X11Api& inst()
	{
		static X11Api api = []() {
			X11Api a;
			a.lib = dlopen("libX11.so.6", RTLD_LAZY | RTLD_LOCAL);
			if (!a.lib) { a.lib = dlopen("libX11.so", RTLD_LAZY | RTLD_LOCAL); }
			if (!a.lib) { return a; }
			auto loadSym = [&](auto& fn, const char* name) {
				fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(dlsym(a.lib, name));
			};
			loadSym(a.initThreads, "XInitThreads");
			loadSym(a.openDisplay, "XOpenDisplay");
			loadSym(a.closeDisplay, "XCloseDisplay");
			loadSym(a.defaultScreen, "XDefaultScreen");
			loadSym(a.rootWindow, "XRootWindow");
			loadSym(a.blackPixel, "XBlackPixel");
			loadSym(a.createSimpleWindow, "XCreateSimpleWindow");
			loadSym(a.destroyWindow, "XDestroyWindow");
			loadSym(a.mapWindow, "XMapWindow");
			loadSym(a.mapRaised, "XMapRaised");
			loadSym(a.unmapWindow, "XUnmapWindow");
			loadSym(a.resizeWindow, "XResizeWindow");
			loadSym(a.storeName, "XStoreName");
			loadSym(a.internAtom, "XInternAtom");
			loadSym(a.setWMProtocols, "XSetWMProtocols");
			loadSym(a.selectInput, "XSelectInput");
			loadSym(a.changeProperty, "XChangeProperty");
			loadSym(a.sendEvent, "XSendEvent");
			loadSym(a.flush, "XFlush");
			loadSym(a.sync, "XSync");
			loadSym(a.pending, "XPending");
			loadSym(a.nextEvent, "XNextEvent");
			loadSym(a.connectionNumber, "XConnectionNumber");
			loadSym(a.setErrorHandler, "XSetErrorHandler");
			if (!a.openDisplay || !a.closeDisplay || !a.createSimpleWindow || !a.destroyWindow
				|| !a.mapWindow || !a.resizeWindow || !a.flush || !a.pending || !a.nextEvent
				|| !a.connectionNumber || !a.defaultScreen || !a.rootWindow || !a.blackPixel)
			{
				dlclose(a.lib);
				a = X11Api{};
				return a;
			}
			if (a.initThreads) { a.initThreads(); }
			if (isWaylandPlatform() && a.setErrorHandler)
			{
				a.setErrorHandler(&X11Api::nonFatalXErrorHandler);
			}
			return a;
		}();
		return api;
	}
};
#endif

} // namespace

struct ClapPluginInstance::HostEventSupport
{
	struct FdWatch
	{
		QSocketNotifier* read = nullptr;
		QSocketNotifier* write = nullptr;
		QSocketNotifier* error = nullptr;
		clap_posix_fd_flags_t flags = 0;

		void clear()
		{
			if (read) { read->setEnabled(false); retireQObject(read); read = nullptr; }
			if (write) { write->setEnabled(false); retireQObject(write); write = nullptr; }
			if (error) { error->setEnabled(false); retireQObject(error); error = nullptr; }
			flags = 0;
		}
	};

	QTimer* pumpTimer = nullptr;
	std::unordered_map<clap_id, QTimer*> timers;
	clap_id nextTimerId = 1;
	std::unordered_map<int, FdWatch> fdWatches;

#ifdef OPENLOOPS_HAS_X11_HEADERS
	Display* x11Display = nullptr;
	Window x11Window = 0;
	Atom wmProtocolsAtom = 0;
	Atom wmDeleteAtom = 0;
	QSocketNotifier* x11Notifier = nullptr;
	uint32_t x11Width = 0;
	uint32_t x11Height = 0;

	void destroyXWaylandWindow()
	{
		if (x11Notifier)
		{
			x11Notifier->setEnabled(false);
			retireQObject(x11Notifier);
			x11Notifier = nullptr;
		}
		const auto& x11 = X11Api::inst();
		if (x11Display && x11.loaded())
		{
			if (x11Window != 0)
			{
				x11.destroyWindow(x11Display, x11Window);
				x11Window = 0;
			}
			if (x11.sync) { x11.sync(x11Display, 0); }
			else { x11.flush(x11Display); }
			x11.closeDisplay(x11Display);
			x11Display = nullptr;
		}
		wmProtocolsAtom = 0;
		wmDeleteAtom = 0;
		x11Width = 0;
		x11Height = 0;
	}
#endif

	~HostEventSupport()
	{
		if (pumpTimer)
		{
			pumpTimer->stop();
			retireQObject(pumpTimer);
			pumpTimer = nullptr;
		}
		for (auto& [id, timer] : timers)
		{
			if (timer) { timer->stop(); retireQObject(timer); }
		}
		timers.clear();
		for (auto& [fd, watch] : fdWatches)
		{
			watch.clear();
		}
		fdWatches.clear();
#ifdef OPENLOOPS_HAS_X11_HEADERS
		destroyXWaylandWindow();
#endif
	}
};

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

void ClapPluginInstance::InputEventList::clampTimes(uint32_t frames)
{
	if (frames == 0) { return; }
	const uint32_t maxTime = frames - 1;
	for (auto& ev : m_events)
	{
		if (ev.header.time > maxTime)
		{
			ev.header.time = maxTime;
		}
	}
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
	ensureEventSupport();
}

ClapPluginInstance::~ClapPluginInstance()
{
	if (m_alive) { m_alive->store(false, std::memory_order_release); }
	closeGui();
	cleanupEventSupport();

	{
		std::lock_guard<std::mutex> lock(m_processMutex);
		stopProcessingLocked();
		deactivateLocked();

		if (m_plugin && m_plugin->destroy)
		{
			m_plugin->destroy(m_plugin);
			m_plugin = nullptr;
		}
		m_state.store(State::Created, std::memory_order_release);
	}
}

void ClapPluginInstance::ensureEventSupport()
{
	if (m_eventSupport) { return; }
	QCoreApplication* app = QCoreApplication::instance();
	if (!app || QThread::currentThread() != app->thread()) { return; }

	m_eventSupport = std::make_unique<HostEventSupport>();
	m_eventSupport->pumpTimer = new QTimer();
	m_eventSupport->pumpTimer->setInterval(16);
	auto alive = m_alive;
	QObject::connect(m_eventSupport->pumpTimer, &QTimer::timeout, m_eventSupport->pumpTimer, [this, alive]() {
		if (!alive || !alive->load(std::memory_order_acquire)) { return; }
		processMainThreadCallbacks();
	});
	m_eventSupport->pumpTimer->start();
}

void ClapPluginInstance::cleanupEventSupport()
{
	m_eventSupport.reset();
}

void ClapPluginInstance::initHostStruct()
{
	m_host.clap_version = CLAP_VERSION;
	m_host.host_data = this;
	m_host.name = "OpenLoops Studio";
	m_host.vendor = "OpenLoops Studio Contributors";
	m_host.url = "https://github.com/Guitlle/openloops";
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
	m_extTimerSupport = static_cast<const clap_plugin_timer_support_t*>(
		m_plugin->get_extension(m_plugin, CLAP_EXT_TIMER_SUPPORT));
	m_extPosixFdSupport = static_cast<const clap_plugin_posix_fd_support_t*>(
		m_plugin->get_extension(m_plugin, CLAP_EXT_POSIX_FD_SUPPORT));
	m_extPresetLoad = static_cast<const clap_plugin_preset_load_t*>(
		m_plugin->get_extension(m_plugin, CLAP_EXT_PRESET_LOAD));

	// Respect the plugin's declared note port dialect (e.g. JUCE / Odin 2 CLAP builds
	// often prefer or only support CLAP_NOTE_DIALECT_MIDI rather than CLAP_EVENT_NOTE_ON).
	m_prefersMidiNotes = false;
	if (m_extNotePorts && m_extNotePorts->count && m_extNotePorts->get
		&& m_extNotePorts->count(m_plugin, true) > 0)
	{
		clap_note_port_info_t info{};
		if (m_extNotePorts->get(m_plugin, 0, true, &info))
		{
			const bool supportsClap = (info.supported_dialects & CLAP_NOTE_DIALECT_CLAP) != 0;
			const bool supportsMidi = (info.supported_dialects & CLAP_NOTE_DIALECT_MIDI) != 0;
			if (supportsMidi && (!supportsClap || info.preferred_dialect == CLAP_NOTE_DIALECT_MIDI))
			{
				m_prefersMidiNotes = true;
			}
		}
	}
	if (!m_extPresetLoad)
	{
		m_extPresetLoad = static_cast<const clap_plugin_preset_load_t*>(
			m_plugin->get_extension(m_plugin, CLAP_EXT_PRESET_LOAD_COMPAT));
	}

	queryAudioPortLayout();
	queryParamCookies();
}

void ClapPluginInstance::queryAudioPortLayout()
{
	m_inPortChannels.clear();
	m_outPortChannels.clear();

	if (m_plugin && m_extAudioPorts && m_extAudioPorts->count)
	{
		m_audioInPorts = m_extAudioPorts->count(m_plugin, true);
		m_audioOutPorts = m_extAudioPorts->count(m_plugin, false);

		m_inPortChannels.reserve(m_audioInPorts);
		for (uint32_t i = 0; i < m_audioInPorts; ++i)
		{
			uint32_t ch = 2;
			if (m_extAudioPorts->get)
			{
				clap_audio_port_info_t info{};
				if (m_extAudioPorts->get(m_plugin, i, true, &info) && info.channel_count > 0)
				{
					ch = std::clamp<uint32_t>(info.channel_count, 1u, 16u);
				}
			}
			m_inPortChannels.push_back(ch);
		}

		m_outPortChannels.reserve(m_audioOutPorts);
		for (uint32_t i = 0; i < m_audioOutPorts; ++i)
		{
			uint32_t ch = 2;
			if (m_extAudioPorts->get)
			{
				clap_audio_port_info_t info{};
				if (m_extAudioPorts->get(m_plugin, i, false, &info) && info.channel_count > 0)
				{
					ch = std::clamp<uint32_t>(info.channel_count, 1u, 16u);
				}
			}
			m_outPortChannels.push_back(ch);
		}
	}
	else
	{
		m_audioInPorts = 1;
		m_audioOutPorts = 1;
		m_inPortChannels.push_back(2);
		m_outPortChannels.push_back(2);
	}
}

void ClapPluginInstance::queryParamCookies()
{
	m_paramCookies.clear();
	if (!m_plugin || !m_extParams || !m_extParams->count || !m_extParams->get_info)
	{
		return;
	}
	const uint32_t count = m_extParams->count(m_plugin);
	m_paramCookies.reserve(count);
	for (uint32_t i = 0; i < count; ++i)
	{
		clap_param_info_t info{};
		if (m_extParams->get_info(m_plugin, i, &info))
		{
			m_paramCookies.emplace_back(info.id, info.cookie);
		}
	}
	std::sort(m_paramCookies.begin(), m_paramCookies.end(),
		[](const auto& a, const auto& b) { return a.first < b.first; });
}

void* ClapPluginInstance::cookieForParam(clap_id id) const
{
	auto it = std::lower_bound(m_paramCookies.begin(), m_paramCookies.end(), id,
		[](const auto& entry, clap_id target) { return entry.first < target; });
	if (it != m_paramCookies.end() && it->first == id)
	{
		return it->second;
	}
	return nullptr;
}

void ClapPluginInstance::updateLatency()
{
	// Per CLAP spec, clap_plugin_latency.get() must only be called on [main-thread] when activated.
	const auto cur = m_state.load(std::memory_order_acquire);
	if (cur != State::Activated && cur != State::Processing) { return; }
	if (!hostIsMainThread(&m_host)) { return; }

	if (m_plugin && m_extLatency && m_extLatency->get)
	{
		m_latencySamples.store(m_extLatency->get(m_plugin), std::memory_order_relaxed);
	}
}

bool ClapPluginInstance::activate(double sampleRate, uint32_t minFrames, uint32_t maxFrames)
{
	if (!isValid() || maxFrames == 0) { return false; }

	std::lock_guard<std::mutex> lock(m_processMutex);
	stopProcessingLocked();
	deactivateLocked();

	// Re-query audio port counts & channel layouts while inactive
	queryAudioPortLayout();

	m_sampleRate = sampleRate;
	m_maxFrames = maxFrames;

	auto allocPorts = [maxFrames](
		const std::vector<uint32_t>& chCounts,
		std::vector<AudioPortBuffers>& ports,
		std::vector<clap_audio_buffer_t>& clapBufs) {
		ports.clear();
		clapBufs.clear();
		ports.resize(chCounts.size());
		clapBufs.resize(chCounts.size());
		for (size_t p = 0; p < chCounts.size(); ++p)
		{
			const uint32_t ch = std::max<uint32_t>(chCounts[p], 1u);
			ports[p].channelCount = ch;
			ports[p].channels.assign(ch, std::vector<float>(maxFrames, 0.0f));
			ports[p].ptrs.resize(ch);
			for (uint32_t c = 0; c < ch; ++c)
			{
				ports[p].ptrs[c] = ports[p].channels[c].data();
			}
			clapBufs[p] = clap_audio_buffer_t{};
			clapBufs[p].data32 = ports[p].ptrs.data();
			clapBufs[p].data64 = nullptr;
			clapBufs[p].channel_count = ch;
			clapBufs[p].latency = 0;
			clapBufs[p].constant_mask = 0;
		}
	};

	allocPorts(m_inPortChannels, m_inPorts, m_inClapBufs);
	allocPorts(m_outPortChannels, m_outPorts, m_outClapBufs);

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
	std::lock_guard<std::mutex> lock(m_processMutex);
	deactivateLocked();
}

void ClapPluginInstance::deactivateLocked()
{
	if (!m_plugin) { return; }
	if (m_state.load(std::memory_order_acquire) == State::Processing)
	{
		stopProcessingLocked();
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

	AudioThreadScope audioScope;
	m_audioThreadId.store(std::this_thread::get_id(), std::memory_order_relaxed);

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
	std::lock_guard<std::mutex> lock(m_processMutex);
	stopProcessingLocked();
}

void ClapPluginInstance::stopProcessingLocked()
{
	if (!m_plugin) { return; }
	if (m_state.load(std::memory_order_acquire) == State::Processing)
	{
		AudioThreadScope audioScope;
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

	// Non-blocking try_lock guarantees zero RT stalls while preventing concurrent
	// main-thread activate()/deactivate()/destroy()/loadState()/saveState() from racing with process().
	std::unique_lock<std::mutex> lock(m_processMutex, std::try_to_lock);
	if (!lock.owns_lock())
	{
		for (uint32_t i = 0; i < frames; ++i)
		{
			output[i][0] = 0.0f;
			output[i][1] = 0.0f;
		}
		return;
	}

	const auto cur = m_state.load(std::memory_order_acquire);
	if (!m_plugin || !m_plugin->process || m_maxFrames == 0
		|| (cur != State::Processing && cur != State::Activated))
	{
		for (uint32_t i = 0; i < frames; ++i)
		{
			output[i][0] = 0.0f;
			output[i][1] = 0.0f;
		}
		return;
	}

	AudioThreadScope audioScope;
	m_audioThreadId.store(std::this_thread::get_id(), std::memory_order_relaxed);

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

	auto fillPortFromStereo = [n](AudioPortBuffers& port, const SampleFrame* src) {
		if (src && port.channelCount >= 2)
		{
			float* ch0 = port.channels[0].data();
			float* ch1 = port.channels[1].data();
			for (uint32_t i = 0; i < n; ++i)
			{
				ch0[i] = src[i][0];
				ch1[i] = src[i][1];
			}
			for (uint32_t c = 2; c < port.channelCount; ++c)
			{
				std::fill_n(port.channels[c].data(), n, 0.0f);
			}
		}
		else if (src && port.channelCount == 1)
		{
			float* ch0 = port.channels[0].data();
			for (uint32_t i = 0; i < n; ++i)
			{
				ch0[i] = 0.5f * (src[i][0] + src[i][1]);
			}
		}
		else
		{
			for (uint32_t c = 0; c < port.channelCount; ++c)
			{
				std::fill_n(port.channels[c].data(), n, 0.0f);
			}
		}
	};

	// Populate ALL declared input ports (port 0 = main, port 1 = sidechain/aux, 2+ = silent)
	for (size_t p = 0; p < m_inPorts.size(); ++p)
	{
		if (p == 0) { fillPortFromStereo(m_inPorts[p], input); }
		else if (p == 1) { fillPortFromStereo(m_inPorts[p], sidechainInput); }
		else { fillPortFromStereo(m_inPorts[p], nullptr); }
		m_inClapBufs[p].constant_mask = 0;
		m_inClapBufs[p].latency = 0;
	}

	// Zero ALL declared output ports
	for (size_t p = 0; p < m_outPorts.size(); ++p)
	{
		for (uint32_t c = 0; c < m_outPorts[p].channelCount; ++c)
		{
			std::fill_n(m_outPorts[p].channels[c].data(), n, 0.0f);
		}
		m_outClapBufs[p].constant_mask = 0;
		m_outClapBufs[p].latency = 0;
	}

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

	m_flushRequested.store(false, std::memory_order_relaxed);
	m_inEvents.clear();
	drainPendingEventsInto(m_inEvents);
	m_inEvents.clampTimes(n);
	m_inEvents.sortByTime();
	m_outEvents.clear();

	clap_process_t proc{};
	proc.steady_time = m_steadyTime;
	proc.frames_count = n;
	proc.transport = &transport;
	proc.audio_inputs = m_inClapBufs.empty() ? nullptr : m_inClapBufs.data();
	proc.audio_outputs = m_outClapBufs.empty() ? nullptr : m_outClapBufs.data();
	proc.audio_inputs_count = static_cast<uint32_t>(m_inClapBufs.size());
	proc.audio_outputs_count = static_cast<uint32_t>(m_outClapBufs.size());
	proc.in_events = m_inEvents.clapList();
	proc.out_events = m_outEvents.clapList();

	m_plugin->process(m_plugin, &proc);
	m_steadyTime += n;

	queueOutputParamEvents(m_outEvents);

	// Interleave main output port (port 0) back to SampleFrame
	if (!m_outPorts.empty() && m_outPorts[0].channelCount >= 2)
	{
		const float* outL = m_outPorts[0].channels[0].data();
		const float* outR = m_outPorts[0].channels[1].data();
		for (uint32_t i = 0; i < n; ++i)
		{
			output[i][0] = outL[i];
			output[i][1] = outR[i];
		}
	}
	else if (!m_outPorts.empty() && m_outPorts[0].channelCount == 1)
	{
		const float* outM = m_outPorts[0].channels[0].data();
		for (uint32_t i = 0; i < n; ++i)
		{
			output[i][0] = outM[i];
			output[i][1] = outM[i];
		}
	}
	else
	{
		for (uint32_t i = 0; i < n; ++i)
		{
			output[i][0] = 0.0f;
			output[i][1] = 0.0f;
		}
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
	if (m_prefersMidiNotes)
	{
		const uint8_t ch = static_cast<uint8_t>(std::clamp<int>(channel, 0, 15));
		const uint8_t k = static_cast<uint8_t>(std::clamp<int>(key, 0, 127));
		const uint8_t vel7 = static_cast<uint8_t>(std::clamp<int>(
			static_cast<int>(std::lround(std::clamp(velocity, 0.0, 1.0) * 127.0)), 1, 127));
		pushMidi(static_cast<uint8_t>(0x90u | ch), k, vel7, sampleOffset);
		return;
	}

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
	if (m_prefersMidiNotes)
	{
		const uint8_t ch = static_cast<uint8_t>(std::clamp<int>(channel, 0, 15));
		const uint8_t k = static_cast<uint8_t>(std::clamp<int>(key, 0, 127));
		const uint8_t vel7 = static_cast<uint8_t>(std::clamp<int>(
			static_cast<int>(std::lround(std::clamp(velocity, 0.0, 1.0) * 127.0)), 0, 127));
		pushMidi(static_cast<uint8_t>(0x80u | ch), k, vel7, sampleOffset);
		return;
	}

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
	ev.paramValue.cookie = cookieForParam(id);
	ev.paramValue.note_id = -1;
	ev.paramValue.port_index = -1;
	ev.paramValue.channel = -1;
	ev.paramValue.key = -1;
	ev.paramValue.value = value;

	m_pendingEvents.tryPush(ev);

	// Per CLAP spec (clap_plugin_params.flush: [active ? audio-thread : main-thread]):
	// - When Initialized (inactive), flush() is valid on the main thread.
	// - When Activated or Processing (active), flush() may ONLY run on the audio thread
	//   and must never run concurrently with process(). Leave the event queued in
	//   m_pendingEvents so the audio thread delivers it in process() (preserving sampleOffset).
	if (m_state.load(std::memory_order_acquire) == State::Initialized)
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
	ev.paramMod.cookie = cookieForParam(id);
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

	const auto st = m_state.load(std::memory_order_acquire);
	if (st == State::Processing) { return; }

	if (st == State::Activated)
	{
		// Active plugin: CLAP spec requires audio-thread only and forbids calling
		// concurrently with process(). Never invoke flush() from the main thread while active.
		if (!t_inClapAudioCallback)
		{
			const auto audioTid = m_audioThreadId.load(std::memory_order_relaxed);
			if (audioTid == std::thread::id{} || std::this_thread::get_id() != audioTid)
			{
				return;
			}
		}

		AudioThreadScope audioScope;
		InputEventList in;
		OutputEventList out;
		drainPendingEventsInto(in);
		in.sortByTime();
		m_extParams->flush(m_plugin, in.clapList(), out.clapList());
		queueOutputParamEvents(out);
		return;
	}

	if (st == State::Initialized)
	{
		// Inactive plugin: CLAP spec requires main-thread.
		if (!hostIsMainThread(&m_host)) { return; }

		InputEventList in;
		OutputEventList out;
		drainPendingEventsInto(in);
		in.sortByTime();
		m_extParams->flush(m_plugin, in.clapList(), out.clapList());
		queueOutputParamEvents(out);
		drainOutputParamCallbacks();
	}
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

void ClapPluginInstance::setParamRescanCallback(ParamRescanCallback cb)
{
	std::lock_guard<std::mutex> lock(m_callbackMutex);
	m_paramRescanCb = std::move(cb);
}

// ============================================================================
// State Serialization
// ============================================================================

std::vector<uint8_t> ClapPluginInstance::saveState() const
{
	std::vector<uint8_t> buffer;
	if (!m_plugin || !m_extState || !m_extState->save) { return buffer; }

	// Serialize against audio-thread process() (which uses non-blocking try_to_lock)
	std::lock_guard<std::mutex> lock(m_processMutex);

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

	// Prevent concurrent audio-thread process() while plugin rebuilds internal state
	// (critical for JUCE/clap-juce-extensions synths such as Odin 2).
	std::lock_guard<std::mutex> lock(m_processMutex);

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
// Native Preset Loading (CLAP_EXT_PRESET_LOAD)
// ============================================================================

bool ClapPluginInstance::loadPresetFromLocation(
	uint32_t locationKind, const std::string& location, const std::string& loadKey)
{
	if (!m_plugin || !m_extPresetLoad || !m_extPresetLoad->from_location) { return false; }

	bool ok = false;
	{
		// Serialize against audio-thread process() (which uses non-blocking try_to_lock)
		std::lock_guard<std::mutex> lock(m_processMutex);
		ok = m_extPresetLoad->from_location(
			m_plugin,
			locationKind,
			location.empty() ? nullptr : location.c_str(),
			loadKey.empty() ? nullptr : loadKey.c_str());
	}

	if (ok)
	{
		m_paramsRescanFlags.fetch_or(CLAP_PARAM_RESCAN_VALUES, std::memory_order_acq_rel);
	}
	return ok;
}

void ClapPluginInstance::setPresetLoadedCallback(PresetLoadedCallback cb)
{
	std::lock_guard<std::mutex> lock(m_callbackMutex);
	m_presetLoadedCb = std::move(cb);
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

bool ClapPluginInstance::isEmbeddedGuiSupported() const
{
	if (!m_plugin || !m_extGui || !m_extGui->is_api_supported) { return false; }
	if (isWaylandPlatform())
	{
		// Under Wayland, Qt widget winId() is a Wayland surface, not an X11 Window ID.
		// X11 plugins (like Surge XT / JUCE CLAPs) are hosted in a real XWayland window instead.
		return false;
	}
	return m_extGui->is_api_supported(m_plugin, nativeWindowApi(), false);
}

bool ClapPluginInstance::openGui(QWidget* parentContainer)
{
	if (!hasGui()) { return false; }
	if (m_guiOpen) { return true; }

	ensureEventSupport();

	const char* api = nativeWindowApi();
	const bool onWayland = isWaylandPlatform();
	const bool supportsNonFloating = m_extGui->is_api_supported(m_plugin, api, false);
	const bool supportsFloating = m_extGui->is_api_supported(m_plugin, api, true);

	qDebug() << "CLAP GUI open:" << QString::fromStdString(m_pluginId)
			 << "wayland=" << onWayland
			 << "nonFloating=" << supportsNonFloating
			 << "floating=" << supportsFloating;

	// 1. Wayland path: NEVER pass Qt's Wayland winId() to CLAP_WINDOW_API_X11.
	// Prefer a host-managed XWayland X11 window (supportsNonFloating) over plugin-managed
	// floating windows so we own window creation, XSync, sizing, title, and WM_DELETE_WINDOW.
	if (onWayland)
	{
#ifdef OPENLOOPS_HAS_X11_HEADERS
		if (supportsNonFloating && m_eventSupport)
		{
			const auto& x11 = X11Api::inst();
			if (!x11.loaded())
			{
				qWarning() << "CLAP: libX11.so.6 not available for XWayland GUI hosting";
			}
			else
			{
				if (!m_extGui->create || !m_extGui->create(m_plugin, api, false))
				{
					qWarning() << "CLAP GUI: create(non-floating) failed for" << QString::fromStdString(m_pluginId);
					return false;
				}

				uint32_t w = 900;
				uint32_t h = 600;
				if (m_extGui->get_size)
				{
					uint32_t pw = 0;
					uint32_t ph = 0;
					if (m_extGui->get_size(m_plugin, &pw, &ph) && pw > 0 && ph > 0)
					{
						w = pw;
						h = ph;
					}
				}

				Display* dpy = x11.openDisplay(nullptr);
				if (!dpy)
				{
					qWarning() << "CLAP: XOpenDisplay(nullptr) failed — is XWayland running?";
					if (m_extGui->destroy) { m_extGui->destroy(m_plugin); }
					return false;
				}

				const int screen = x11.defaultScreen(dpy);
				const Window root = x11.rootWindow(dpy, screen);
				const unsigned long black = x11.blackPixel(dpy, screen);
				const Window xwin = x11.createSimpleWindow(dpy, root, 0, 0, w, h, 0, black, black);
				if (xwin == 0)
				{
					x11.closeDisplay(dpy);
					if (m_extGui->destroy) { m_extGui->destroy(m_plugin); }
					return false;
				}

				const char* title = (descriptor() && descriptor()->name && descriptor()->name[0] != '\0')
					? descriptor()->name
					: m_pluginId.c_str();
				if (x11.storeName) { x11.storeName(dpy, xwin, title); }

				Atom wmProtocols = 0;
				Atom wmDelete = 0;
				if (x11.internAtom && x11.setWMProtocols)
				{
					wmProtocols = x11.internAtom(dpy, "WM_PROTOCOLS", 0);
					wmDelete = x11.internAtom(dpy, "WM_DELETE_WINDOW", 0);
					if (wmDelete != 0)
					{
						x11.setWMProtocols(dpy, xwin, &wmDelete, 1);
					}
				}
				if (x11.selectInput)
				{
					x11.selectInput(dpy, xwin, StructureNotifyMask);
				}

				x11.mapWindow(dpy, xwin);
				// XSync (not just XFlush) ensures XWayland has realized xwin before the plugin's
				// own separate X11 connection calls XGetWindowAttributes / XReparentWindow.
				if (x11.sync) { x11.sync(dpy, 0); }
				else { x11.flush(dpy); }

				// Publish X11 handles BEFORE set_parent()/show() so hostGuiRequestResize()
				// works immediately if the plugin resizes itself during attachment.
				m_eventSupport->x11Display = dpy;
				m_eventSupport->x11Window = xwin;
				m_eventSupport->wmProtocolsAtom = wmProtocols;
				m_eventSupport->wmDeleteAtom = wmDelete;
				m_eventSupport->x11Width = w;
				m_eventSupport->x11Height = h;

				clap_window_t win{};
				win.api = api;
				win.x11 = static_cast<clap_xwnd>(xwin);
				if (m_extGui->set_parent && !m_extGui->set_parent(m_plugin, &win))
				{
					qWarning() << "CLAP GUI: set_parent() failed for" << QString::fromStdString(m_pluginId);
					m_eventSupport->destroyXWaylandWindow();
					if (m_extGui->destroy) { m_extGui->destroy(m_plugin); }
					return false;
				}

				// Many embedded CLAP plugins (e.g. older clap-juce-extensions builds like Odin 2)
				// make the editor visible inside set_parent() and leave guiShow() returning false
				// (clap::helpers::Plugin's default). Call show() per spec, but do NOT tear down
				// an already-attached embedded window if show() returns false.
				if (m_extGui->show && !m_extGui->show(m_plugin))
				{
					qDebug() << "CLAP GUI: show() returned false in embedded XWayland mode for"
							 << QString::fromStdString(m_pluginId) << "(continuing — set_parent succeeded)";
				}

				// Re-check plugin size after set_parent()/show() in case it adjusted its scale/size
				if (m_extGui->get_size)
				{
					uint32_t pw = 0;
					uint32_t ph = 0;
					if (m_extGui->get_size(m_plugin, &pw, &ph) && pw > 0 && ph > 0
						&& (pw != m_eventSupport->x11Width || ph != m_eventSupport->x11Height))
					{
						x11.resizeWindow(dpy, xwin, pw, ph);
						m_eventSupport->x11Width = pw;
						m_eventSupport->x11Height = ph;
					}
				}

				if (x11.mapRaised) { x11.mapRaised(dpy, xwin); }
				else { x11.mapWindow(dpy, xwin); }

				// Keep XWayland plugin windows above OpenLoops and request compositor activation
				// so plugins like Odin 2 don't open hidden behind the main Wayland window.
				if (x11.internAtom && x11.changeProperty)
				{
					const Atom wmState = x11.internAtom(dpy, "_NET_WM_STATE", 0);
					const Atom wmStateAbove = x11.internAtom(dpy, "_NET_WM_STATE_ABOVE", 0);
					const Atom atomType = x11.internAtom(dpy, "ATOM", 0);
					if (wmState && wmStateAbove && atomType)
					{
						x11.changeProperty(dpy, xwin, wmState, atomType, 32, PropModeAppend,
							reinterpret_cast<const unsigned char*>(&wmStateAbove), 1);
					}
				}
				if (x11.internAtom && x11.sendEvent)
				{
					const Atom activeAtom = x11.internAtom(dpy, "_NET_ACTIVE_WINDOW", 0);
					if (activeAtom)
					{
						XEvent ev{};
						ev.xclient.type = ClientMessage;
						ev.xclient.window = xwin;
						ev.xclient.message_type = activeAtom;
						ev.xclient.format = 32;
						ev.xclient.data.l[0] = 1; // source indication: application
						ev.xclient.data.l[1] = CurrentTime;
						x11.sendEvent(dpy, root, 0, SubstructureRedirectMask | SubstructureNotifyMask, &ev);
					}
				}

				if (x11.sync) { x11.sync(dpy, 0); }
				else { x11.flush(dpy); }

				const int xfd = x11.connectionNumber(dpy);
				m_eventSupport->x11Notifier = new QSocketNotifier(xfd, QSocketNotifier::Read);
				auto alive = m_alive;
				QObject::connect(m_eventSupport->x11Notifier, &QSocketNotifier::activated,
					m_eventSupport->x11Notifier, [this, alive]() {
						if (!alive || !alive->load(std::memory_order_acquire)) { return; }
						pumpXWaylandEvents();
					});

				m_guiParentContainer = nullptr;
				m_guiOpen = true;
				m_guiFloating = true;
				qDebug() << "CLAP GUI opened (xwayland):" << QString::fromStdString(m_pluginId)
						 << "xwin=" << static_cast<qulonglong>(xwin)
						 << "size=" << m_eventSupport->x11Width << "x" << m_eventSupport->x11Height;
				return true;
			}
		}
#endif

		if (supportsFloating)
		{
			if (!m_extGui->create || !m_extGui->create(m_plugin, api, true))
			{
				qWarning() << "CLAP GUI: create(floating) failed for" << QString::fromStdString(m_pluginId);
				return false;
			}
			if (m_extGui->suggest_title && descriptor() && descriptor()->name)
			{
				m_extGui->suggest_title(m_plugin, descriptor()->name);
			}
			if (m_extGui->show && !m_extGui->show(m_plugin))
			{
				qWarning() << "CLAP GUI: show(floating) failed for" << QString::fromStdString(m_pluginId);
				if (m_extGui->destroy) { m_extGui->destroy(m_plugin); }
				return false;
			}
			m_guiParentContainer = nullptr;
			m_guiOpen = true;
			m_guiFloating = true;
			qDebug() << "CLAP GUI opened (floating):" << QString::fromStdString(m_pluginId);
			return true;
		}

		return false;
	}

	// 2. Native X11 / Win32 / Cocoa path: embed directly inside parentContainer when supported
	const bool canEmbed = parentContainer != nullptr && supportsNonFloating;
	const bool floating = !canEmbed;
	if (floating && !supportsFloating) { return false; }

	if (!m_extGui->create || !m_extGui->create(m_plugin, api, floating))
	{
		return false;
	}

	if (!floating && parentContainer)
	{
		uint32_t w = 640;
		uint32_t h = 400;
		if (m_extGui->get_size && m_extGui->get_size(m_plugin, &w, &h) && w > 0 && h > 0)
		{
			parentContainer->setFixedSize(static_cast<int>(w), static_cast<int>(h));
		}

		parentContainer->setAttribute(Qt::WA_NativeWindow, true);
		clap_window_t win{};
		win.api = api;
#if defined(_WIN32)
		win.win32 = reinterpret_cast<clap_hwnd>(parentContainer->winId());
#elif defined(__APPLE__)
		win.cocoa = reinterpret_cast<clap_nsview>(parentContainer->winId());
#else
		win.x11 = static_cast<clap_xwnd>(parentContainer->winId());
		// Commit Qt's XCB CreateWindow before the plugin's separate X11 connection calls
		// XGetWindowAttributes / XReparentWindow (avoids BadWindow aborts on X11/XWayland).
		QGuiApplication::sync();
#endif
		if (m_extGui->set_parent && !m_extGui->set_parent(m_plugin, &win))
		{
			if (m_extGui->destroy) { m_extGui->destroy(m_plugin); }
			return false;
		}
	}
	else if (floating && m_extGui->suggest_title && descriptor() && descriptor()->name)
	{
		m_extGui->suggest_title(m_plugin, descriptor()->name);
	}

	if (m_extGui->show && !m_extGui->show(m_plugin))
	{
		if (floating)
		{
			if (m_extGui->destroy) { m_extGui->destroy(m_plugin); }
			return false;
		}
		qDebug() << "CLAP GUI: show() returned false in embedded mode for"
				 << QString::fromStdString(m_pluginId) << "(continuing — set_parent succeeded)";
	}

	m_guiParentContainer = floating ? nullptr : parentContainer;
	m_guiOpen = true;
	m_guiFloating = floating;
	return true;
}

void ClapPluginInstance::pumpXWaylandEvents()
{
#ifdef OPENLOOPS_HAS_X11_HEADERS
	if (!m_eventSupport || !m_eventSupport->x11Display) { return; }
	const auto& x11Api = X11Api::inst();
	if (!x11Api.loaded()) { return; }
	Display* d = m_eventSupport->x11Display;
	bool shouldClose = false;
	while (d && x11Api.pending(d) > 0)
	{
		XEvent ev{};
		x11Api.nextEvent(d, &ev);
		if (ev.type == ClientMessage
			&& ev.xclient.format == 32
			&& m_eventSupport->wmProtocolsAtom != 0
			&& ev.xclient.message_type == m_eventSupport->wmProtocolsAtom
			&& m_eventSupport->wmDeleteAtom != 0
			&& static_cast<Atom>(ev.xclient.data.l[0]) == m_eventSupport->wmDeleteAtom)
		{
			qDebug() << "CLAP GUI: WM_DELETE_WINDOW received for" << QString::fromStdString(m_pluginId);
			shouldClose = true;
		}
		else if (ev.type == ConfigureNotify
			&& ev.xconfigure.window == m_eventSupport->x11Window)
		{
			const uint32_t nw = static_cast<uint32_t>(std::max(1, ev.xconfigure.width));
			const uint32_t nh = static_cast<uint32_t>(std::max(1, ev.xconfigure.height));
			if ((nw != m_eventSupport->x11Width || nh != m_eventSupport->x11Height)
				&& m_plugin && m_extGui && m_extGui->can_resize && m_extGui->can_resize(m_plugin))
			{
				uint32_t adjW = nw;
				uint32_t adjH = nh;
				if (m_extGui->adjust_size) { m_extGui->adjust_size(m_plugin, &adjW, &adjH); }
				if (m_extGui->set_size && m_extGui->set_size(m_plugin, adjW, adjH))
				{
					m_eventSupport->x11Width = adjW;
					m_eventSupport->x11Height = adjH;
				}
			}
		}
		else if (ev.type == DestroyNotify && ev.xdestroywindow.window == m_eventSupport->x11Window)
		{
			qDebug() << "CLAP GUI: X11 DestroyNotify for host window" << QString::fromStdString(m_pluginId);
			shouldClose = true;
		}
		else if (ev.type == UnmapNotify && ev.xunmap.window == m_eventSupport->x11Window)
		{
			qDebug() << "CLAP GUI: X11 UnmapNotify for host window" << QString::fromStdString(m_pluginId);
		}
	}
	if (shouldClose && m_eventSupport && m_eventSupport->pumpTimer)
	{
		auto alive = m_alive;
		QTimer::singleShot(0, m_eventSupport->pumpTimer, [this, alive]() {
			if (!alive || !alive->load(std::memory_order_acquire)) { return; }
			closeGui();
			GuiClosedCallback cb;
			{
				std::lock_guard<std::mutex> lock(m_callbackMutex);
				cb = m_guiClosedCb;
			}
			if (cb) { cb(); }
		});
	}
#endif
}

void ClapPluginInstance::closeGui()
{
	if (!m_guiOpen || !m_plugin || !m_extGui) { return; }
	qDebug() << "CLAP GUI close:" << QString::fromStdString(m_pluginId);
	if (m_extGui->hide) { m_extGui->hide(m_plugin); }
	if (m_extGui->destroy) { m_extGui->destroy(m_plugin); }
#ifdef OPENLOOPS_HAS_X11_HEADERS
	if (m_eventSupport)
	{
		m_eventSupport->destroyXWaylandWindow();
	}
#endif
	m_guiParentContainer = nullptr;
	m_guiOpen = false;
	m_guiFloating = false;
}

bool ClapPluginInstance::getGuiSize(uint32_t& width, uint32_t& height) const
{
	if (!m_guiOpen || !m_plugin || !m_extGui || !m_extGui->get_size) { return false; }
	return m_extGui->get_size(m_plugin, &width, &height);
}

void ClapPluginInstance::setGuiResizeCallback(GuiResizeCallback cb)
{
	std::lock_guard<std::mutex> lock(m_callbackMutex);
	m_guiResizeCb = std::move(cb);
}

void ClapPluginInstance::setGuiClosedCallback(GuiClosedCallback cb)
{
	std::lock_guard<std::mutex> lock(m_callbackMutex);
	m_guiClosedCb = std::move(cb);
}

void ClapPluginInstance::processMainThreadCallbacks()
{
	if (!m_plugin || !hostIsMainThread(&m_host)) { return; }

	if (m_restartRequested.exchange(false, std::memory_order_acq_rel))
	{
		const auto st = m_state.load(std::memory_order_acquire);
		if ((st == State::Activated || st == State::Processing) && m_maxFrames > 0)
		{
			activate(m_sampleRate, 1, m_maxFrames);
		}
	}

	if (m_callbackRequested.exchange(false, std::memory_order_acq_rel))
	{
		if (m_plugin->on_main_thread) { m_plugin->on_main_thread(m_plugin); }
	}

	if (m_latencyChangedRequested.exchange(false, std::memory_order_acq_rel))
	{
		updateLatency();
	}

	if (const clap_param_rescan_flags rescanFlags = m_paramsRescanFlags.exchange(0, std::memory_order_acq_rel);
		rescanFlags != 0)
	{
		ParamRescanCallback cb;
		{
			std::lock_guard<std::mutex> lock(m_callbackMutex);
			cb = m_paramRescanCb;
		}
		if (cb) { cb(rescanFlags); }
	}

	if (m_flushRequested.load(std::memory_order_acquire))
	{
		const auto st = m_state.load(std::memory_order_acquire);
		if (st == State::Initialized)
		{
			m_flushRequested.store(false, std::memory_order_release);
			flushParams();
		}
		else if (st == State::Processing)
		{
			// process() already flushes in/out parameter events on every audio block.
			m_flushRequested.store(false, std::memory_order_release);
		}
		// When State::Activated (active, not yet processing), leave the flush to the
		// audio thread's process() call per CLAP spec [active ? audio-thread : main-thread].
	}
	drainOutputParamCallbacks();
	pumpXWaylandEvents();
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
	static const clap_host_timer_support_t hostTimerExt = {
		&ClapPluginInstance::hostTimerRegister,
		&ClapPluginInstance::hostTimerUnregister
	};
#if !defined(_WIN32)
	static const clap_host_posix_fd_support_t hostPosixFdExt = {
		&ClapPluginInstance::hostPosixFdRegister,
		&ClapPluginInstance::hostPosixFdModify,
		&ClapPluginInstance::hostPosixFdUnregister
	};
#endif
	static const clap_host_preset_load_t hostPresetLoadExt = {
		&ClapPluginInstance::hostPresetLoadOnError,
		&ClapPluginInstance::hostPresetLoadLoaded
	};

	if (std::strcmp(extensionId, CLAP_EXT_LOG) == 0) { return &hostLogExt; }
	if (std::strcmp(extensionId, CLAP_EXT_THREAD_CHECK) == 0) { return &hostThreadCheckExt; }
	if (std::strcmp(extensionId, CLAP_EXT_PARAMS) == 0) { return &hostParamsExt; }
	if (std::strcmp(extensionId, CLAP_EXT_LATENCY) == 0) { return &hostLatencyExt; }
	if (std::strcmp(extensionId, CLAP_EXT_STATE) == 0) { return &hostStateExt; }
	if (std::strcmp(extensionId, CLAP_EXT_GUI) == 0) { return &hostGuiExt; }
	if (std::strcmp(extensionId, CLAP_EXT_TIMER_SUPPORT) == 0) { return &hostTimerExt; }
#if !defined(_WIN32)
	if (std::strcmp(extensionId, CLAP_EXT_POSIX_FD_SUPPORT) == 0) { return &hostPosixFdExt; }
#endif
	if (std::strcmp(extensionId, CLAP_EXT_PRESET_LOAD) == 0
		|| std::strcmp(extensionId, CLAP_EXT_PRESET_LOAD_COMPAT) == 0)
	{
		return &hostPresetLoadExt;
	}
	return nullptr;
}

void ClapPluginInstance::hostRequestRestart(const clap_host_t* host)
{
	auto* self = static_cast<ClapPluginInstance*>(host->host_data);
	if (self) { self->m_restartRequested.store(true, std::memory_order_release); }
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
	if (t_inClapAudioCallback) { return false; }
	if (QCoreApplication* app = QCoreApplication::instance())
	{
		return QThread::currentThread() == app->thread();
	}
	auto* self = static_cast<const ClapPluginInstance*>(host->host_data);
	return self && std::this_thread::get_id() == self->m_mainThreadId;
}

bool ClapPluginInstance::hostIsAudioThread(const clap_host_t* host)
{
	if (t_inClapAudioCallback) { return true; }
	auto* self = static_cast<const ClapPluginInstance*>(host->host_data);
	if (!self) { return false; }
	const auto tid = self->m_audioThreadId.load(std::memory_order_relaxed);
	return tid != std::thread::id{} && std::this_thread::get_id() == tid;
}

void ClapPluginInstance::hostParamsRescan(const clap_host_t* host, clap_param_rescan_flags flags)
{
	auto* self = static_cast<ClapPluginInstance*>(host->host_data);
	if (self)
	{
		self->m_paramsRescanFlags.fetch_or(flags, std::memory_order_acq_rel);
	}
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
	if (!self) { return; }
	if (hostIsMainThread(host))
	{
		self->updateLatency();
	}
	else
	{
		self->m_latencyChangedRequested.store(true, std::memory_order_release);
	}
}

void ClapPluginInstance::hostStateMarkDirty(const clap_host_t*) {}
void ClapPluginInstance::hostGuiResizeHintsChanged(const clap_host_t*) {}

bool ClapPluginInstance::hostGuiRequestResize(const clap_host_t* host, uint32_t width, uint32_t height)
{
	auto* self = static_cast<ClapPluginInstance*>(host->host_data);
	if (!self || width == 0 || height == 0) { return false; }

	if (QCoreApplication* app = QCoreApplication::instance();
		app && QThread::currentThread() != app->thread())
	{
		auto alive = self->m_alive;
		QMetaObject::invokeMethod(app, [alive, host, width, height]() {
			if (!alive || !alive->load(std::memory_order_acquire)) { return; }
			hostGuiRequestResize(host, width, height);
		}, Qt::QueuedConnection);
		return true;
	}

	qDebug() << "CLAP GUI request_resize:" << QString::fromStdString(self->m_pluginId)
			 << width << "x" << height;

	GuiResizeCallback resizeCb;
	{
		std::lock_guard<std::mutex> lock(self->m_callbackMutex);
		resizeCb = self->m_guiResizeCb;
	}

#ifdef OPENLOOPS_HAS_X11_HEADERS
	if (self->m_eventSupport && self->m_eventSupport->x11Display && self->m_eventSupport->x11Window != 0)
	{
		const auto& x11 = X11Api::inst();
		if (x11.loaded())
		{
			x11.resizeWindow(self->m_eventSupport->x11Display, self->m_eventSupport->x11Window, width, height);
			if (x11.sync) { x11.sync(self->m_eventSupport->x11Display, 0); }
			else { x11.flush(self->m_eventSupport->x11Display); }
			self->m_eventSupport->x11Width = width;
			self->m_eventSupport->x11Height = height;
		}
		if (resizeCb) { resizeCb(width, height); }
		return true;
	}
#endif

	if (self->m_guiParentContainer)
	{
		self->m_guiParentContainer->setFixedSize(static_cast<int>(width), static_cast<int>(height));
		if (resizeCb) { resizeCb(width, height); }
		return true;
	}

	if (resizeCb)
	{
		resizeCb(width, height);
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

	if (QCoreApplication* app = QCoreApplication::instance();
		app && QThread::currentThread() != app->thread())
	{
		auto alive = self->m_alive;
		QMetaObject::invokeMethod(app, [alive, host, wasDestroyed]() {
			if (!alive || !alive->load(std::memory_order_acquire)) { return; }
			hostGuiClosed(host, wasDestroyed);
		}, Qt::QueuedConnection);
		return;
	}

	qDebug() << "CLAP GUI hostGuiClosed:" << QString::fromStdString(self->m_pluginId)
			 << "wasDestroyed=" << wasDestroyed;

	if (wasDestroyed)
	{
#ifdef OPENLOOPS_HAS_X11_HEADERS
		if (self->m_eventSupport) { self->m_eventSupport->destroyXWaylandWindow(); }
#endif
		self->m_guiParentContainer = nullptr;
		self->m_guiOpen = false;
		self->m_guiFloating = false;
	}
	GuiClosedCallback closedCb;
	{
		std::lock_guard<std::mutex> lock(self->m_callbackMutex);
		closedCb = self->m_guiClosedCb;
	}
	if (closedCb) { closedCb(); }
}

bool ClapPluginInstance::hostTimerRegister(const clap_host_t* host, uint32_t periodMs, clap_id* timerId)
{
	auto* self = static_cast<ClapPluginInstance*>(host->host_data);
	if (!self || !timerId || !hostIsMainThread(host)) { return false; }
	self->ensureEventSupport();
	if (!self->m_eventSupport) { return false; }

	const clap_id id = self->m_eventSupport->nextTimerId++;
	auto* timer = new QTimer();
	timer->setInterval(static_cast<int>(std::max<uint32_t>(periodMs, 10u)));
	auto alive = self->m_alive;
	QObject::connect(timer, &QTimer::timeout, timer, [self, alive, id]() {
		if (!alive || !alive->load(std::memory_order_acquire)) { return; }
		if (self->m_plugin && self->m_extTimerSupport && self->m_extTimerSupport->on_timer)
		{
			self->m_extTimerSupport->on_timer(self->m_plugin, id);
		}
	});
	self->m_eventSupport->timers[id] = timer;
	timer->start();
	*timerId = id;
	return true;
}

bool ClapPluginInstance::hostTimerUnregister(const clap_host_t* host, clap_id timerId)
{
	auto* self = static_cast<ClapPluginInstance*>(host->host_data);
	if (!self || !self->m_eventSupport || !hostIsMainThread(host)) { return false; }
	auto it = self->m_eventSupport->timers.find(timerId);
	if (it == self->m_eventSupport->timers.end()) { return false; }
	if (it->second)
	{
		it->second->stop();
		retireQObject(it->second);
	}
	self->m_eventSupport->timers.erase(it);
	return true;
}

bool ClapPluginInstance::hostPosixFdRegister(const clap_host_t* host, int fd, clap_posix_fd_flags_t flags)
{
	auto* self = static_cast<ClapPluginInstance*>(host->host_data);
	if (!self || fd < 0 || !hostIsMainThread(host)) { return false; }
	self->ensureEventSupport();
	if (!self->m_eventSupport) { return false; }
	if (self->m_eventSupport->fdWatches.count(fd) > 0)
	{
		return hostPosixFdModify(host, fd, flags);
	}
	self->m_eventSupport->fdWatches[fd] = HostEventSupport::FdWatch{};
	return hostPosixFdModify(host, fd, flags);
}

bool ClapPluginInstance::hostPosixFdModify(const clap_host_t* host, int fd, clap_posix_fd_flags_t flags)
{
	auto* self = static_cast<ClapPluginInstance*>(host->host_data);
	if (!self || !self->m_eventSupport || fd < 0 || !hostIsMainThread(host)) { return false; }
	auto it = self->m_eventSupport->fdWatches.find(fd);
	if (it == self->m_eventSupport->fdWatches.end()) { return false; }

	auto& w = it->second;
	auto alive = self->m_alive;
	auto syncNotifier = [self, alive, fd](QSocketNotifier*& notifier, QSocketNotifier::Type type,
		clap_posix_fd_flags_t flagBit, bool enabled) {
		if (enabled)
		{
			if (!notifier)
			{
				notifier = new QSocketNotifier(fd, type);
				QObject::connect(notifier, &QSocketNotifier::activated, notifier, [self, alive, fd, flagBit]() {
					if (!alive || !alive->load(std::memory_order_acquire)) { return; }
					if (self->m_plugin && self->m_extPosixFdSupport && self->m_extPosixFdSupport->on_fd)
					{
						self->m_extPosixFdSupport->on_fd(self->m_plugin, fd, flagBit);
					}
				});
			}
			notifier->setEnabled(true);
		}
		else if (notifier)
		{
			notifier->setEnabled(false);
			retireQObject(notifier);
			notifier = nullptr;
		}
	};

	syncNotifier(w.read, QSocketNotifier::Read, CLAP_POSIX_FD_READ, (flags & CLAP_POSIX_FD_READ) != 0);
	syncNotifier(w.write, QSocketNotifier::Write, CLAP_POSIX_FD_WRITE, (flags & CLAP_POSIX_FD_WRITE) != 0);
	syncNotifier(w.error, QSocketNotifier::Exception, CLAP_POSIX_FD_ERROR, (flags & CLAP_POSIX_FD_ERROR) != 0);
	w.flags = flags;
	return true;
}

bool ClapPluginInstance::hostPosixFdUnregister(const clap_host_t* host, int fd)
{
	auto* self = static_cast<ClapPluginInstance*>(host->host_data);
	if (!self || !self->m_eventSupport || !hostIsMainThread(host)) { return false; }
	auto it = self->m_eventSupport->fdWatches.find(fd);
	if (it == self->m_eventSupport->fdWatches.end()) { return false; }
	it->second.clear();
	self->m_eventSupport->fdWatches.erase(it);
	return true;
}

void ClapPluginInstance::hostPresetLoadOnError(
	const clap_host_t* host, uint32_t locationKind, const char* location,
	const char* loadKey, int32_t osError, const char* msg)
{
	auto* self = static_cast<ClapPluginInstance*>(host->host_data);
	qWarning() << "CLAP preset-load error:"
			   << (self ? QString::fromStdString(self->m_pluginId) : QString())
			   << "kind=" << locationKind
			   << "location=" << (location ? location : "")
			   << "loadKey=" << (loadKey ? loadKey : "")
			   << "osError=" << osError
			   << "msg=" << (msg ? msg : "");
}

void ClapPluginInstance::hostPresetLoadLoaded(
	const clap_host_t* host, uint32_t locationKind, const char* location, const char* loadKey)
{
	auto* self = static_cast<ClapPluginInstance*>(host->host_data);
	if (!self) { return; }

	const std::string locStr = location ? location : "";
	const std::string keyStr = loadKey ? loadKey : "";

	if (QCoreApplication* app = QCoreApplication::instance();
		app && QThread::currentThread() != app->thread())
	{
		auto alive = self->m_alive;
		QMetaObject::invokeMethod(app, [self, alive, locationKind, locStr, keyStr]() {
			if (!alive || !alive->load(std::memory_order_acquire)) { return; }
			PresetLoadedCallback cb;
			{
				std::lock_guard<std::mutex> lock(self->m_callbackMutex);
				cb = self->m_presetLoadedCb;
			}
			if (cb) { cb(locationKind, locStr, keyStr); }
		}, Qt::QueuedConnection);
		return;
	}

	PresetLoadedCallback cb;
	{
		std::lock_guard<std::mutex> lock(self->m_callbackMutex);
		cb = self->m_presetLoadedCb;
	}
	if (cb) { cb(locationKind, locStr, keyStr); }
}

} // namespace lmms
