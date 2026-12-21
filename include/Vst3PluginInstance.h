/*
 * Vst3PluginInstance.h - Live VST3 plugin instance (component, processor, controller, audio, MIDI, state)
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

#ifndef OPENLOOPS_VST3_PLUGIN_INSTANCE_H
#define OPENLOOPS_VST3_PLUGIN_INSTANCE_H

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

#include "pluginterfaces/vst/vsttypes.h"

#include "SampleFrame.h"
#include "lmms_export.h"

namespace Steinberg
{
namespace Vst
{
class IComponent;
class IAudioProcessor;
class IEditController;
class IConnectionPoint;
} // namespace Vst
} // namespace Steinberg

class QWidget;

namespace lmms
{

struct Vst3LibraryHandle;
struct Vst3PluginInfo;

//! A factory program list exposed through IUnitInfo (or synthesized from a program-change parameter)
struct LMMS_EXPORT Vst3ProgramList
{
	int32_t id = -1;
	std::string name;
	std::vector<std::string> programNames;
	Steinberg::Vst::ParamID programParamId = 0;
	bool hasProgramParam = false;
};

struct LMMS_EXPORT Vst3ParamInfo
{
	Steinberg::Vst::ParamID id = 0;
	std::string name;
	std::string shortTitle;
	std::string units;
	double defaultValue = 0.0;
	int32_t stepCount = 0;
	int32_t flags = 0;
	Steinberg::Vst::UnitID unitId = 0;

	bool canAutomate() const;
	bool isReadOnly() const;
	bool isHidden() const;
	bool isBypass() const;
	bool isList() const;
	bool isProgramChange() const;
	bool isStepped() const { return stepCount > 0; }
};

struct LMMS_EXPORT Vst3TransportInfo
{
	bool playing = false;
	double tempo = 120.0;
	int32_t timeSigNum = 4;
	int32_t timeSigDen = 4;
	int64_t projectTimeSamples = 0;
	double projectTimeMusic = 0.0;
	double barPositionMusic = 0.0;
	bool cycleActive = false;
	double cycleStartMusic = 0.0;
	double cycleEndMusic = 4.0;
};

class LMMS_EXPORT Vst3PluginInstance
{
public:
	using ParamChangedCallback = std::function<void(Steinberg::Vst::ParamID, double)>;
	using ParamEditStateCallback = std::function<void(Steinberg::Vst::ParamID, bool)>;
	using ParamRescanCallback = std::function<void()>;

	Vst3PluginInstance(
		std::shared_ptr<Vst3LibraryHandle> library,
		const Vst3PluginInfo& info);
	~Vst3PluginInstance();

	Vst3PluginInstance(const Vst3PluginInstance&) = delete;
	Vst3PluginInstance& operator=(const Vst3PluginInstance&) = delete;

	bool isValid() const { return m_valid; }
	const std::string& pluginId() const { return m_pluginId; }
	const std::string& pluginName() const { return m_pluginName; }
	const std::string& pluginVendor() const { return m_pluginVendor; }
	bool isInstrument() const { return m_isInstrument; }

	bool activate(double sampleRate, uint32_t maxFrames);
	void deactivate();
	double sampleRate() const { return m_sampleRate; }
	uint32_t maxFrames() const { return m_maxFrames; }
	uint32_t latencySamples() const;

	//! Query exposed VST3 parameters from IEditController
	std::vector<Vst3ParamInfo> queryParams() const;
	bool getParamNormalized(Steinberg::Vst::ParamID id, double& outNorm) const;
	bool setParamNormalized(Steinberg::Vst::ParamID id, double normValue, int32_t sampleOffset = 0);
	std::string formatParamValue(Steinberg::Vst::ParamID id, double normValue) const;

	//! Queue note / expression / MIDI events for the next audio process() block
	void pushNoteOn(int16_t channel, int16_t pitch, float velocity, int32_t noteId = -1, int32_t sampleOffset = 0);
	void pushNoteOff(int16_t channel, int16_t pitch, float velocity, int32_t noteId = -1, int32_t sampleOffset = 0);
	void pushPolyPressure(int16_t channel, int16_t pitch, float pressure, int32_t noteId = -1, int32_t sampleOffset = 0);
	void pushMidiCc(int16_t channel, int16_t ccNumber, double normalizedValue, int32_t sampleOffset = 0);
	void pushPitchBend(int16_t channel, double normalizedValue, int32_t sampleOffset = 0);
	void pushChannelPressure(int16_t channel, double normalizedValue, int32_t sampleOffset = 0);

	//! Process one stereo block of frames (inBuf may be nullptr for instruments)
	void process(
		const SampleFrame* inBuf,
		SampleFrame* outBuf,
		uint32_t frames,
		const Vst3TransportInfo& transport);

	//! Save/load component + controller binary state via IBStream
	bool saveState(std::vector<uint8_t>& compStateOut, std::vector<uint8_t>& ctrlStateOut) const;
	bool loadState(std::span<const uint8_t> compStateIn, std::span<const uint8_t> ctrlStateIn);

	//! Callbacks invoked on parameter changes or edit gestures (beginEdit/endEdit)
	void setParamChangedCallback(ParamChangedCallback cb);
	void setParamEditStateCallback(ParamEditStateCallback cb);
	void setParamRescanCallback(ParamRescanCallback cb);

	//! Notify host callbacks (called internally by HostComponentHandler and unit tests)
	void notifyBeginEdit(Steinberg::Vst::ParamID id);
	void notifyPerformEdit(Steinberg::Vst::ParamID id, double valueNormalized);
	void notifyEndEdit(Steinberg::Vst::ParamID id);
	void notifyRestartComponent(int32_t flags);

	//! Drain parameter changes produced on the audio thread (invoke on main thread)
	void flushOutputParamChanges();

	// ------------------------------------------------------------------
	// Native plugin editor (IPlugView) hosting — Linux X11 / XWayland
	// ------------------------------------------------------------------
	using GuiClosedCallback = std::function<void()>;
	using GuiResizeCallback = std::function<void(uint32_t, uint32_t)>;

	const std::string& bundlePath() const { return m_bundlePath; }

	//! True when the controller provides an "editor" view supporting X11 embedding
	bool hasGui() const;
	//! True when the editor can be embedded into a Qt widget (X11/XCB QPA, not Wayland)
	bool isEmbeddedGuiSupported() const;
	//! Open the editor: embedded into parentContainer (X11), or in a host-owned floating
	//! window when parentContainer is nullptr (Qt top-level on X11, XWayland window on Wayland)
	bool openGui(QWidget* parentContainer);
	//! Detach and destroy the editor (IPlugView::removed() runs before host windows die)
	void closeGui();
	bool isGuiOpen() const;
	bool isGuiFloating() const;
	bool getGuiSize(uint32_t& width, uint32_t& height) const;
	void setGuiClosedCallback(GuiClosedCallback cb);
	void setGuiResizeCallback(GuiResizeCallback cb);

	//! Internal: IPlugFrame::resizeView() handler
	bool handleViewResizeRequest(int32_t width, int32_t height);
	//! Diagnostics: number of live Linux::IRunLoop registrations (fd handlers + timers)
	size_t runLoopRegistrationCount() const;

	// ------------------------------------------------------------------
	// Factory programs (IUnitInfo program lists / program-change params)
	// ------------------------------------------------------------------
	std::vector<Vst3ProgramList> programLists() const;
	bool selectProgram(int32_t listId, int32_t programIndex);

private:
	struct GuiHost;

	void requestGuiCloseFromHost();

	std::shared_ptr<std::atomic<bool>> m_alive = std::make_shared<std::atomic<bool>>(true);
	std::string m_bundlePath;
	mutable int m_hasGuiCache = -1;
	std::unique_ptr<GuiHost> m_gui;
	GuiClosedCallback m_guiClosedCb;
	GuiResizeCallback m_guiResizeCb;

	struct PendingNoteEvent
	{
		enum class Kind : uint8_t { NoteOn, NoteOff, PolyPressure };
		Kind kind = Kind::NoteOn;
		int32_t sampleOffset = 0;
		int16_t channel = 0;
		int16_t pitch = 0;
		float value = 0.0f;
		int32_t noteId = -1;
	};

	struct PendingParamPoint
	{
		Steinberg::Vst::ParamID id = 0;
		double value = 0.0;
		int32_t sampleOffset = 0;
	};

	struct Impl;

	void buildMidiMappingCache();
	void setupBuses();
	bool lookupMidiMapping(int16_t channel, int16_t cc, Steinberg::Vst::ParamID& outId) const;

	std::shared_ptr<Vst3LibraryHandle> m_library;
	std::string m_pluginId;
	std::string m_pluginName;
	std::string m_pluginVendor;
	bool m_isInstrument = false;
	bool m_valid = false;
	bool m_singleComponent = false;
	bool m_active = false;
	bool m_processing = false;

	double m_sampleRate = 44100.0;
	uint32_t m_maxFrames = 256;
	int32_t m_numAudioInputs = 0;
	int32_t m_numAudioOutputs = 0;
	int32_t m_numInputChannels = 0;
	int32_t m_numOutputChannels = 0;

	Steinberg::Vst::IComponent* m_component = nullptr;
	Steinberg::Vst::IAudioProcessor* m_processor = nullptr;
	Steinberg::Vst::IEditController* m_controller = nullptr;
	Steinberg::Vst::IConnectionPoint* m_compConn = nullptr;
	Steinberg::Vst::IConnectionPoint* m_ctrlConn = nullptr;

	std::unique_ptr<Impl> m_impl;

	// Preallocated audio-thread buffers
	std::vector<float> m_inL;
	std::vector<float> m_inR;
	std::vector<float> m_outL;
	std::vector<float> m_outR;
	std::vector<std::vector<float>> m_extraInChannels;
	std::vector<std::vector<float>> m_extraOutChannels;
	std::vector<float*> m_inPtrs;
	std::vector<float*> m_outPtrs;

	// Lock-free bounded MPSC ring for staging MIDI/param updates from GUI/MIDI/RT into process()
	template <typename T, size_t Cap>
	struct LockFreeMpscRing
	{
		static_assert((Cap & (Cap - 1)) == 0, "Cap must be power of two");
		struct Slot
		{
			std::atomic<bool> ready{false};
			T value{};
		};
		std::array<Slot, Cap> entries{};
		std::atomic<uint32_t> writePos{0};
		std::atomic<uint32_t> readPos{0};

		bool push(const T& v) noexcept
		{
			uint32_t w = writePos.load(std::memory_order_relaxed);
			for (;;)
			{
				const uint32_t r = readPos.load(std::memory_order_acquire);
				if (static_cast<uint32_t>(w - r) >= Cap) { return false; }
				if (writePos.compare_exchange_weak(w, w + 1u,
					std::memory_order_acq_rel, std::memory_order_relaxed))
				{
					Slot& s = entries[w & (Cap - 1)];
					s.value = v;
					s.ready.store(true, std::memory_order_release);
					return true;
				}
			}
		}

		template <typename Fn>
		void drain(Fn&& fn) noexcept
		{
			uint32_t r = readPos.load(std::memory_order_relaxed);
			while (true)
			{
				Slot& s = entries[r & (Cap - 1)];
				if (!s.ready.load(std::memory_order_acquire)) { break; }
				fn(s.value);
				s.ready.store(false, std::memory_order_release);
				++r;
				readPos.store(r, std::memory_order_release);
			}
		}
	};

	LockFreeMpscRing<PendingNoteEvent, 1024> m_eventRing;
	LockFreeMpscRing<PendingParamPoint, 4096> m_paramRing;

	// Audio-thread output parameter changes queued for main-thread flush
	std::mutex m_outParamMutex;
	std::vector<PendingParamPoint> m_pendingOutParams;
	std::atomic<bool> m_outParamFlushQueued{false};

	// Cached IMidiMapping: key = (channel << 8) | cc (cc 0..129)
	std::unordered_map<uint16_t, Steinberg::Vst::ParamID> m_midiCcMap;

	// Main-thread callbacks
	std::mutex m_cbMutex;
	ParamChangedCallback m_paramChangedCb;
	ParamEditStateCallback m_paramEditStateCb;
	ParamRescanCallback m_paramRescanCb;
};

} // namespace lmms

#endif // OPENLOOPS_VST3_PLUGIN_INSTANCE_H
