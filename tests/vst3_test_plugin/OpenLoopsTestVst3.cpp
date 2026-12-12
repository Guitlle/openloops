/*
 * OpenLoopsTestVst3.cpp - Spec-compliant Linux VST3 test bundle (Single-Component Synth + Split-Controller FX)
 *
 * Copyright (c) 2026 OpenLoops Studio Contributors
 */

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include <unistd.h>

#define INIT_CLASS_IID
#include "pluginterfaces/base/funknown.h"
#include "pluginterfaces/base/ibstream.h"
#include "pluginterfaces/base/ipluginbase.h"
#include "pluginterfaces/gui/iplugview.h"
#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include "pluginterfaces/vst/ivstcomponent.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"
#include "pluginterfaces/vst/ivstevents.h"
#include "pluginterfaces/vst/ivstmessage.h"
#include "pluginterfaces/vst/ivstmidicontrollers.h"
#include "pluginterfaces/vst/ivstparameterchanges.h"
#include "pluginterfaces/vst/ivstunits.h"

using namespace Steinberg;
using namespace Steinberg::Vst;

struct OpenLoopsTestVst3GuiStats
{
	int32_t attachedCount;
	int32_t removedCount;
	int32_t timerTicks;
	int32_t fdEvents;
	int32_t onSizeCount;
	int32_t lastWidth;
	int32_t lastHeight;
};

namespace
{

constexpr TUID kSynthCid = INLINE_UID(0xA1B2C3D4, 0xE5F64789, 0x90123456, 0x78900001);
constexpr TUID kFxProcCid = INLINE_UID(0xA1B2C3D4, 0xE5F64789, 0x90123456, 0x78900002);
constexpr TUID kFxCtrlCid = INLINE_UID(0xA1B2C3D4, 0xE5F64789, 0x90123456, 0x78900003);

constexpr ParamID kSynthGainId = 100;
constexpr ParamID kSynthCutoffId = 101;
constexpr ParamID kSynthProgramId = 102;
constexpr ParamID kFxGainId = 200;

constexpr ProgramListID kFactoryProgramListId = 1;

struct AtomicGuiStats
{
	std::atomic<int32_t> attachedCount{0};
	std::atomic<int32_t> removedCount{0};
	std::atomic<int32_t> timerTicks{0};
	std::atomic<int32_t> fdEvents{0};
	std::atomic<int32_t> onSizeCount{0};
	std::atomic<int32_t> lastWidth{0};
	std::atomic<int32_t> lastHeight{0};
};
AtomicGuiStats g_guiStats;

// ---------------------------------------------------------------------------
// Test IPlugView exercising X11EmbedWindowID, Linux::IRunLoop, and resizeView
// ---------------------------------------------------------------------------
class TestVst3PlugView final
	: public IPlugView
	, public Linux::ITimerHandler
	, public Linux::IEventHandler
{
public:
	TestVst3PlugView() = default;
	~TestVst3PlugView()
	{
		teardownRunLoop();
	}

	tresult PLUGIN_API queryInterface(const TUID _iid, void** obj) override
	{
		if (FUnknownPrivate::iidEqual(_iid, FUnknown::iid)
			|| FUnknownPrivate::iidEqual(_iid, IPlugView::iid))
		{
			addRef();
			*obj = static_cast<IPlugView*>(this);
			return kResultOk;
		}
		if (FUnknownPrivate::iidEqual(_iid, Linux::ITimerHandler::iid))
		{
			addRef();
			*obj = static_cast<Linux::ITimerHandler*>(this);
			return kResultOk;
		}
		if (FUnknownPrivate::iidEqual(_iid, Linux::IEventHandler::iid))
		{
			addRef();
			*obj = static_cast<Linux::IEventHandler*>(this);
			return kResultOk;
		}
		*obj = nullptr;
		return kNoInterface;
	}
	uint32 PLUGIN_API addRef() override { return static_cast<uint32>(++m_refCount); }
	uint32 PLUGIN_API release() override
	{
		const int32 c = --m_refCount;
		if (c == 0) { delete this; return 0; }
		return static_cast<uint32>(c);
	}

	tresult PLUGIN_API isPlatformTypeSupported(FIDString type) override
	{
		return (type && std::strcmp(type, kPlatformTypeX11EmbedWindowID) == 0)
			? kResultTrue
			: kResultFalse;
	}

	tresult PLUGIN_API attached(void*, FIDString type) override
	{
		if (!type || std::strcmp(type, kPlatformTypeX11EmbedWindowID) != 0)
		{
			return kResultFalse;
		}
		++g_guiStats.attachedCount;

		if (m_frame)
		{
			void* rlPtr = nullptr;
			if (m_frame->queryInterface(Linux::IRunLoop::iid, &rlPtr) == kResultOk && rlPtr)
			{
				m_runLoop = static_cast<Linux::IRunLoop*>(rlPtr);
				m_runLoop->registerTimer(this, 10);
				if (::pipe(m_pipeFds) == 0)
				{
					m_runLoop->registerEventHandler(this, m_pipeFds[0]);
					const char b = 'x';
					[[maybe_unused]] const ssize_t n = ::write(m_pipeFds[1], &b, 1);
				}
			}
		}
		return kResultOk;
	}

	tresult PLUGIN_API removed() override
	{
		teardownRunLoop();
		++g_guiStats.removedCount;
		return kResultOk;
	}

	tresult PLUGIN_API onWheel(float) override { return kResultFalse; }
	tresult PLUGIN_API onKeyDown(char16, int16, int16) override { return kResultFalse; }
	tresult PLUGIN_API onKeyUp(char16, int16, int16) override { return kResultFalse; }

	tresult PLUGIN_API getSize(ViewRect* size) override
	{
		if (!size) { return kInvalidArgument; }
		*size = ViewRect(0, 0, m_width, m_height);
		return kResultOk;
	}

	tresult PLUGIN_API onSize(ViewRect* newSize) override
	{
		if (!newSize) { return kInvalidArgument; }
		m_width = std::max<int32>(1, newSize->getWidth());
		m_height = std::max<int32>(1, newSize->getHeight());
		g_guiStats.lastWidth.store(m_width);
		g_guiStats.lastHeight.store(m_height);
		++g_guiStats.onSizeCount;
		return kResultOk;
	}

	tresult PLUGIN_API onFocus(TBool) override { return kResultOk; }

	tresult PLUGIN_API setFrame(IPlugFrame* frame) override
	{
		m_frame = frame;
		return kResultOk;
	}

	tresult PLUGIN_API canResize() override { return kResultTrue; }

	tresult PLUGIN_API checkSizeConstraint(ViewRect* rect) override
	{
		if (!rect) { return kInvalidArgument; }
		if (rect->getWidth() < 200) { rect->right = rect->left + 200; }
		if (rect->getHeight() < 120) { rect->bottom = rect->top + 120; }
		return kResultOk;
	}

	// Linux::ITimerHandler
	void PLUGIN_API onTimer() override
	{
		const int32_t tick = ++g_guiStats.timerTicks;
		if (tick == 1 && m_frame && !m_requestedResize)
		{
			m_requestedResize = true;
			ViewRect target(0, 0, 500, 320);
			m_frame->resizeView(this, &target);
		}
	}

	// Linux::IEventHandler
	void PLUGIN_API onFDIsSet(Linux::FileDescriptor fd) override
	{
		if (fd == m_pipeFds[0])
		{
			char buf[16];
			const ssize_t n = ::read(fd, buf, sizeof(buf));
			if (n > 0)
			{
				++g_guiStats.fdEvents;
			}
		}
	}

private:
	void teardownRunLoop()
	{
		if (m_runLoop)
		{
			m_runLoop->unregisterTimer(this);
			if (m_pipeFds[0] >= 0)
			{
				m_runLoop->unregisterEventHandler(this);
			}
			m_runLoop->release();
			m_runLoop = nullptr;
		}
		if (m_pipeFds[0] >= 0) { ::close(m_pipeFds[0]); m_pipeFds[0] = -1; }
		if (m_pipeFds[1] >= 0) { ::close(m_pipeFds[1]); m_pipeFds[1] = -1; }
	}

	std::atomic<int32> m_refCount{1};
	IPlugFrame* m_frame = nullptr;
	Linux::IRunLoop* m_runLoop = nullptr;
	int m_pipeFds[2] = {-1, -1};
	int32 m_width = 420;
	int32 m_height = 260;
	bool m_requestedResize = false;
};

void copyAsciiToTChar(const char* src, TChar* dst, size_t cap)
{
	if (!dst || cap == 0) { return; }
	size_t i = 0;
	for (; src && src[i] != '\0' && i + 1 < cap; ++i)
	{
		dst[i] = static_cast<TChar>(static_cast<unsigned char>(src[i]));
	}
	dst[i] = 0;
}

// ---------------------------------------------------------------------------
// 1. Single-Component Test VST3 Synth (IComponent + IAudioProcessor + IEditController + IMidiMapping)
// ---------------------------------------------------------------------------
class TestVst3Synth final
	: public IComponent
	, public IAudioProcessor
	, public IEditController
	, public IMidiMapping
	, public IUnitInfo
{
public:
	TestVst3Synth() = default;
	~TestVst3Synth() = default;

	tresult PLUGIN_API queryInterface(const TUID _iid, void** obj) override
	{
		if (FUnknownPrivate::iidEqual(_iid, FUnknown::iid)
			|| FUnknownPrivate::iidEqual(_iid, IPluginBase::iid)
			|| FUnknownPrivate::iidEqual(_iid, IComponent::iid))
		{
			addRef();
			*obj = static_cast<IComponent*>(this);
			return kResultOk;
		}
		if (FUnknownPrivate::iidEqual(_iid, IAudioProcessor::iid))
		{
			addRef();
			*obj = static_cast<IAudioProcessor*>(this);
			return kResultOk;
		}
		if (FUnknownPrivate::iidEqual(_iid, IEditController::iid))
		{
			addRef();
			*obj = static_cast<IEditController*>(this);
			return kResultOk;
		}
		if (FUnknownPrivate::iidEqual(_iid, IMidiMapping::iid))
		{
			addRef();
			*obj = static_cast<IMidiMapping*>(this);
			return kResultOk;
		}
		if (FUnknownPrivate::iidEqual(_iid, IUnitInfo::iid))
		{
			addRef();
			*obj = static_cast<IUnitInfo*>(this);
			return kResultOk;
		}
		*obj = nullptr;
		return kNoInterface;
	}

	uint32 PLUGIN_API addRef() override { return static_cast<uint32>(++m_refCount); }
	uint32 PLUGIN_API release() override
	{
		const int32 c = --m_refCount;
		if (c == 0)
		{
			delete this;
			return 0;
		}
		return static_cast<uint32>(c);
	}

	// IPluginBase
	tresult PLUGIN_API initialize(FUnknown*) override { return kResultOk; }
	tresult PLUGIN_API terminate() override { return kResultOk; }

	// IComponent
	tresult PLUGIN_API getControllerClassId(TUID) override { return kNotImplemented; }
	tresult PLUGIN_API setIoMode(IoMode) override { return kResultOk; }
	int32 PLUGIN_API getBusCount(MediaType type, BusDirection dir) override
	{
		if (type == kAudio && dir == kOutput) { return 1; }
		if (type == kEvent && dir == kInput) { return 1; }
		return 0;
	}
	tresult PLUGIN_API getBusInfo(MediaType type, BusDirection dir, int32 index, BusInfo& bus) override
	{
		if (index != 0) { return kInvalidArgument; }
		std::memset(&bus, 0, sizeof(bus));
		bus.mediaType = type;
		bus.direction = dir;
		bus.busType = kMain;
		bus.flags = BusInfo::kDefaultActive;
		if (type == kAudio && dir == kOutput)
		{
			bus.channelCount = 2;
			copyAsciiToTChar("Stereo Out", bus.name, 128);
			return kResultOk;
		}
		if (type == kEvent && dir == kInput)
		{
			bus.channelCount = 16;
			copyAsciiToTChar("Event In", bus.name, 128);
			return kResultOk;
		}
		return kInvalidArgument;
	}
	tresult PLUGIN_API getRoutingInfo(RoutingInfo&, RoutingInfo&) override { return kNotImplemented; }
	tresult PLUGIN_API activateBus(MediaType, BusDirection, int32, TBool) override { return kResultOk; }
	tresult PLUGIN_API setActive(TBool) override { return kResultOk; }

	tresult PLUGIN_API setState(IBStream* state) override
	{
		if (!state) { return kInvalidArgument; }
		double vals[2] = {};
		int32 readBytes = 0;
		if (state->read(vals, sizeof(vals), &readBytes) != kResultOk || readBytes != sizeof(vals))
		{
			return kResultFalse;
		}
		m_gain = std::clamp(vals[0], 0.0, 1.0);
		m_cutoff = std::clamp(vals[1], 0.0, 1.0);
		return kResultOk;
	}
	tresult PLUGIN_API getState(IBStream* state) override
	{
		if (!state) { return kInvalidArgument; }
		double vals[2] = {m_gain, m_cutoff};
		int32 written = 0;
		return state->write(vals, sizeof(vals), &written);
	}

	// IAudioProcessor
	tresult PLUGIN_API setBusArrangements(SpeakerArrangement*, int32 numIns, SpeakerArrangement* outs, int32 numOuts) override
	{
		return (numIns == 0 && numOuts == 1 && outs && outs[0] == SpeakerArr::kStereo) ? kResultOk : kResultFalse;
	}
	tresult PLUGIN_API getBusArrangement(BusDirection dir, int32 index, SpeakerArrangement& arr) override
	{
		if (dir == kOutput && index == 0)
		{
			arr = SpeakerArr::kStereo;
			return kResultOk;
		}
		return kInvalidArgument;
	}
	tresult PLUGIN_API canProcessSampleSize(int32 symbolicSampleSize) override
	{
		return symbolicSampleSize == kSample32 ? kResultTrue : kResultFalse;
	}
	uint32 PLUGIN_API getLatencySamples() override { return 64; }
	tresult PLUGIN_API setupProcessing(ProcessSetup& setup) override
	{
		m_sampleRate = setup.sampleRate > 0.0 ? setup.sampleRate : 44100.0;
		return kResultOk;
	}
	tresult PLUGIN_API setProcessing(TBool) override { return kResultOk; }
	tresult PLUGIN_API process(ProcessData& data) override
	{
		if (data.inputParameterChanges)
		{
			const int32 n = data.inputParameterChanges->getParameterCount();
			for (int32 i = 0; i < n; ++i)
			{
				auto* q = data.inputParameterChanges->getParameterData(i);
				if (!q || q->getPointCount() <= 0) { continue; }
				int32 offset = 0;
				ParamValue val = 0.0;
				if (q->getPoint(q->getPointCount() - 1, offset, val) == kResultOk)
				{
					if (q->getParameterId() == kSynthGainId) { m_gain = std::clamp(val, 0.0, 1.0); }
					else if (q->getParameterId() == kSynthCutoffId) { m_cutoff = std::clamp(val, 0.0, 1.0); }
				}
			}
		}

		if (data.inputEvents)
		{
			const int32 n = data.inputEvents->getEventCount();
			for (int32 i = 0; i < n; ++i)
			{
				Event ev{};
				if (data.inputEvents->getEvent(i, ev) != kResultOk) { continue; }
				if (ev.type == Event::kNoteOnEvent)
				{
					m_noteActive = true;
					m_freq = 440.0 * std::pow(2.0, (static_cast<double>(ev.noteOn.pitch) - 69.0) / 12.0);
					m_vel = ev.noteOn.velocity;
				}
				else if (ev.type == Event::kNoteOffEvent)
				{
					m_noteActive = false;
				}
			}
		}

		if (data.numOutputs < 1 || !data.outputs || !data.outputs[0].channelBuffers32) { return kResultOk; }
		float* outL = data.outputs[0].channelBuffers32[0];
		float* outR = data.outputs[0].numChannels > 1 ? data.outputs[0].channelBuffers32[1] : nullptr;

		const double phaseInc = 2.0 * 3.14159265358979323846 * m_freq / m_sampleRate;
		const float amp = static_cast<float>(m_gain * (0.25 + 0.75 * m_cutoff) * m_vel);
		for (int32 s = 0; s < data.numSamples; ++s)
		{
			const float sample = m_noteActive ? (amp * static_cast<float>(std::sin(m_phase))) : 0.0f;
			if (m_noteActive) { m_phase += phaseInc; }
			outL[s] = sample;
			if (outR) { outR[s] = sample; }
		}
		return kResultOk;
	}
	uint32 PLUGIN_API getTailSamples() override { return 0; }

	// IEditController
	tresult PLUGIN_API setComponentState(IBStream* state) override { return setState(state); }
	int32 PLUGIN_API getParameterCount() override { return 3; }
	tresult PLUGIN_API getParameterInfo(int32 paramIndex, ParameterInfo& info) override
	{
		std::memset(&info, 0, sizeof(info));
		if (paramIndex == 0)
		{
			info.id = kSynthGainId;
			copyAsciiToTChar("Gain", info.title, 128);
			copyAsciiToTChar("Gain", info.shortTitle, 128);
			info.defaultNormalizedValue = 0.5;
			info.unitId = kRootUnitId;
			info.flags = ParameterInfo::kCanAutomate;
			return kResultOk;
		}
		if (paramIndex == 1)
		{
			info.id = kSynthCutoffId;
			copyAsciiToTChar("Cutoff", info.title, 128);
			copyAsciiToTChar("Cut", info.shortTitle, 128);
			copyAsciiToTChar("Hz", info.units, 128);
			info.defaultNormalizedValue = 0.75;
			info.unitId = kRootUnitId;
			info.flags = ParameterInfo::kCanAutomate;
			return kResultOk;
		}
		if (paramIndex == 2)
		{
			info.id = kSynthProgramId;
			copyAsciiToTChar("Program", info.title, 128);
			copyAsciiToTChar("Prog", info.shortTitle, 128);
			info.stepCount = 2; // 3 programs: 0, 1, 2
			info.defaultNormalizedValue = 0.0;
			info.unitId = kRootUnitId;
			info.flags = ParameterInfo::kIsProgramChange | ParameterInfo::kIsList;
			return kResultOk;
		}
		return kInvalidArgument;
	}
	tresult PLUGIN_API getParamStringByValue(ParamID id, ParamValue valueNormalized, String128 string) override
	{
		if (id == kSynthProgramId)
		{
			const int idx = std::clamp(static_cast<int>(std::lround(valueNormalized * 2.0)), 0, 2);
			static constexpr const char* kNames[3] = {"Init", "Bright", "Dark"};
			copyAsciiToTChar(kNames[idx], string, 128);
			return kResultOk;
		}
		char buf[32];
		std::snprintf(buf, sizeof(buf), "%.2f", valueNormalized);
		copyAsciiToTChar(buf, string, 128);
		return kResultOk;
	}
	tresult PLUGIN_API getParamValueByString(ParamID, TChar*, ParamValue&) override { return kNotImplemented; }
	ParamValue PLUGIN_API normalizedParamToPlain(ParamID, ParamValue valueNormalized) override { return valueNormalized; }
	ParamValue PLUGIN_API plainParamToNormalized(ParamID, ParamValue plainValue) override { return plainValue; }
	ParamValue PLUGIN_API getParamNormalized(ParamID id) override
	{
		if (id == kSynthGainId) { return m_gain; }
		if (id == kSynthCutoffId) { return m_cutoff; }
		if (id == kSynthProgramId) { return static_cast<double>(m_program) / 2.0; }
		return 0.0;
	}
	tresult PLUGIN_API setParamNormalized(ParamID id, ParamValue value) override
	{
		if (id == kSynthGainId) { m_gain = std::clamp(value, 0.0, 1.0); return kResultOk; }
		if (id == kSynthCutoffId) { m_cutoff = std::clamp(value, 0.0, 1.0); return kResultOk; }
		if (id == kSynthProgramId)
		{
			const int idx = std::clamp(static_cast<int>(std::lround(std::clamp(value, 0.0, 1.0) * 2.0)), 0, 2);
			m_program = idx;
			if (idx == 0) { m_gain = 0.5; m_cutoff = 0.75; }
			else if (idx == 1) { m_gain = 0.8; m_cutoff = 1.0; }
			else { m_gain = 0.35; m_cutoff = 0.2; }
			if (m_handler) { m_handler->restartComponent(kParamValuesChanged); }
			return kResultOk;
		}
		return kInvalidArgument;
	}
	tresult PLUGIN_API setComponentHandler(IComponentHandler* handler) override
	{
		m_handler = handler;
		return kResultOk;
	}
	IPlugView* PLUGIN_API createView(FIDString name) override
	{
		if (name && std::strcmp(name, ViewType::kEditor) == 0)
		{
			return new TestVst3PlugView();
		}
		return nullptr;
	}

	// IMidiMapping: map CC 74 -> Cutoff, PitchBend -> Gain
	tresult PLUGIN_API getMidiControllerAssignment(
		int32 busIndex, int16, CtrlNumber midiControllerNumber, ParamID& id) override
	{
		if (busIndex != 0) { return kResultFalse; }
		if (midiControllerNumber == 74)
		{
			id = kSynthCutoffId;
			return kResultOk;
		}
		if (midiControllerNumber == kPitchBend)
		{
			id = kSynthGainId;
			return kResultOk;
		}
		return kResultFalse;
	}

	// IUnitInfo
	int32 PLUGIN_API getUnitCount() override { return 1; }
	tresult PLUGIN_API getUnitInfo(int32 unitIndex, UnitInfo& info) override
	{
		if (unitIndex != 0) { return kInvalidArgument; }
		std::memset(&info, 0, sizeof(info));
		info.id = kRootUnitId;
		info.parentUnitId = kNoParentUnitId;
		copyAsciiToTChar("Root", info.name, 128);
		info.programListId = kFactoryProgramListId;
		return kResultOk;
	}
	int32 PLUGIN_API getProgramListCount() override { return 1; }
	tresult PLUGIN_API getProgramListInfo(int32 listIndex, ProgramListInfo& info) override
	{
		if (listIndex != 0) { return kInvalidArgument; }
		std::memset(&info, 0, sizeof(info));
		info.id = kFactoryProgramListId;
		copyAsciiToTChar("Factory", info.name, 128);
		info.programCount = 3;
		return kResultOk;
	}
	tresult PLUGIN_API getProgramName(ProgramListID listId, int32 programIndex, String128 name) override
	{
		if (listId != kFactoryProgramListId || programIndex < 0 || programIndex >= 3) { return kInvalidArgument; }
		static constexpr const char* kNames[3] = {"Init", "Bright", "Dark"};
		copyAsciiToTChar(kNames[programIndex], name, 128);
		return kResultOk;
	}
	tresult PLUGIN_API getProgramInfo(ProgramListID, int32, Steinberg::Vst::CString, String128) override { return kResultFalse; }
	tresult PLUGIN_API hasProgramPitchNames(ProgramListID, int32) override { return kResultFalse; }
	tresult PLUGIN_API getProgramPitchName(ProgramListID, int32, int16, String128) override { return kResultFalse; }
	UnitID PLUGIN_API getSelectedUnit() override { return kRootUnitId; }
	tresult PLUGIN_API selectUnit(UnitID) override { return kResultOk; }
	tresult PLUGIN_API getUnitByBus(MediaType, BusDirection, int32, int32, UnitID& unitId) override
	{
		unitId = kRootUnitId;
		return kResultOk;
	}
	tresult PLUGIN_API setUnitProgramData(int32, int32, IBStream*) override { return kNotImplemented; }

private:
	std::atomic<int32> m_refCount{1};
	IComponentHandler* m_handler = nullptr;
	double m_sampleRate = 44100.0;
	double m_gain = 0.5;
	double m_cutoff = 0.75;
	int m_program = 0;
	double m_phase = 0.0;
	double m_freq = 440.0;
	float m_vel = 1.0f;
	bool m_noteActive = false;
};

// ---------------------------------------------------------------------------
// 2. Split-Component Test VST3 Gain FX (separate Processor & EditController!)
// ---------------------------------------------------------------------------
class TestVst3FxProcessor final : public IComponent, public IAudioProcessor, public IConnectionPoint
{
public:
	tresult PLUGIN_API queryInterface(const TUID _iid, void** obj) override
	{
		if (FUnknownPrivate::iidEqual(_iid, FUnknown::iid)
			|| FUnknownPrivate::iidEqual(_iid, IPluginBase::iid)
			|| FUnknownPrivate::iidEqual(_iid, IComponent::iid))
		{
			addRef();
			*obj = static_cast<IComponent*>(this);
			return kResultOk;
		}
		if (FUnknownPrivate::iidEqual(_iid, IAudioProcessor::iid))
		{
			addRef();
			*obj = static_cast<IAudioProcessor*>(this);
			return kResultOk;
		}
		if (FUnknownPrivate::iidEqual(_iid, IConnectionPoint::iid))
		{
			addRef();
			*obj = static_cast<IConnectionPoint*>(this);
			return kResultOk;
		}
		*obj = nullptr;
		return kNoInterface;
	}
	uint32 PLUGIN_API addRef() override { return static_cast<uint32>(++m_refCount); }
	uint32 PLUGIN_API release() override
	{
		const int32 c = --m_refCount;
		if (c == 0) { delete this; return 0; }
		return static_cast<uint32>(c);
	}

	tresult PLUGIN_API initialize(FUnknown*) override { return kResultOk; }
	tresult PLUGIN_API terminate() override { return kResultOk; }

	tresult PLUGIN_API getControllerClassId(TUID classId) override
	{
		std::memcpy(classId, kFxCtrlCid, sizeof(TUID));
		return kResultOk;
	}
	tresult PLUGIN_API setIoMode(IoMode) override { return kResultOk; }
	int32 PLUGIN_API getBusCount(MediaType type, BusDirection) override { return type == kAudio ? 1 : 0; }
	tresult PLUGIN_API getBusInfo(MediaType type, BusDirection dir, int32 index, BusInfo& bus) override
	{
		if (type != kAudio || index != 0) { return kInvalidArgument; }
		std::memset(&bus, 0, sizeof(bus));
		bus.mediaType = kAudio;
		bus.direction = dir;
		bus.channelCount = 2;
		bus.busType = kMain;
		bus.flags = BusInfo::kDefaultActive;
		copyAsciiToTChar(dir == kInput ? "Stereo In" : "Stereo Out", bus.name, 128);
		return kResultOk;
	}
	tresult PLUGIN_API getRoutingInfo(RoutingInfo&, RoutingInfo&) override { return kNotImplemented; }
	tresult PLUGIN_API activateBus(MediaType, BusDirection, int32, TBool) override { return kResultOk; }
	tresult PLUGIN_API setActive(TBool) override { return kResultOk; }
	tresult PLUGIN_API setState(IBStream* state) override
	{
		if (!state) { return kInvalidArgument; }
		double g = 0.5;
		int32 readBytes = 0;
		if (state->read(&g, sizeof(g), &readBytes) != kResultOk || readBytes != sizeof(g)) { return kResultFalse; }
		m_gain = std::clamp(g, 0.0, 1.0);
		return kResultOk;
	}
	tresult PLUGIN_API getState(IBStream* state) override
	{
		if (!state) { return kInvalidArgument; }
		int32 written = 0;
		return state->write(&m_gain, sizeof(m_gain), &written);
	}

	tresult PLUGIN_API setBusArrangements(SpeakerArrangement* ins, int32 numIns, SpeakerArrangement* outs, int32 numOuts) override
	{
		return (numIns == 1 && numOuts == 1 && ins && outs
			&& ins[0] == SpeakerArr::kStereo && outs[0] == SpeakerArr::kStereo)
			? kResultOk : kResultFalse;
	}
	tresult PLUGIN_API getBusArrangement(BusDirection, int32 index, SpeakerArrangement& arr) override
	{
		if (index != 0) { return kInvalidArgument; }
		arr = SpeakerArr::kStereo;
		return kResultOk;
	}
	tresult PLUGIN_API canProcessSampleSize(int32 symbolicSampleSize) override
	{
		return symbolicSampleSize == kSample32 ? kResultTrue : kResultFalse;
	}
	uint32 PLUGIN_API getLatencySamples() override { return 0; }
	tresult PLUGIN_API setupProcessing(ProcessSetup&) override { return kResultOk; }
	tresult PLUGIN_API setProcessing(TBool) override { return kResultOk; }
	tresult PLUGIN_API process(ProcessData& data) override
	{
		if (data.inputParameterChanges)
		{
			const int32 n = data.inputParameterChanges->getParameterCount();
			for (int32 i = 0; i < n; ++i)
			{
				auto* q = data.inputParameterChanges->getParameterData(i);
				if (!q || q->getPointCount() <= 0) { continue; }
				int32 offset = 0;
				ParamValue val = 0.0;
				if (q->getParameterId() == kFxGainId && q->getPoint(q->getPointCount() - 1, offset, val) == kResultOk)
				{
					m_gain = std::clamp(val, 0.0, 1.0);
				}
			}
		}

		if (data.numInputs < 1 || data.numOutputs < 1 || !data.inputs || !data.outputs) { return kResultOk; }
		const float mult = static_cast<float>(m_gain * 2.0); // 0.5 -> 1.0x, 1.0 -> 2.0x
		for (int32 ch = 0; ch < std::min(data.inputs[0].numChannels, data.outputs[0].numChannels); ++ch)
		{
			const float* in = data.inputs[0].channelBuffers32[ch];
			float* out = data.outputs[0].channelBuffers32[ch];
			for (int32 s = 0; s < data.numSamples; ++s)
			{
				out[s] = in[s] * mult;
			}
		}
		return kResultOk;
	}
	uint32 PLUGIN_API getTailSamples() override { return 0; }

	// IConnectionPoint
	tresult PLUGIN_API connect(IConnectionPoint* other) override { m_peer = other; return kResultOk; }
	tresult PLUGIN_API disconnect(IConnectionPoint*) override { m_peer = nullptr; return kResultOk; }
	tresult PLUGIN_API notify(IMessage*) override { return kResultOk; }

private:
	std::atomic<int32> m_refCount{1};
	double m_gain = 0.5;
	IConnectionPoint* m_peer = nullptr;
};

class TestVst3FxController final : public IEditController, public IConnectionPoint
{
public:
	tresult PLUGIN_API queryInterface(const TUID _iid, void** obj) override
	{
		if (FUnknownPrivate::iidEqual(_iid, FUnknown::iid)
			|| FUnknownPrivate::iidEqual(_iid, IPluginBase::iid)
			|| FUnknownPrivate::iidEqual(_iid, IEditController::iid))
		{
			addRef();
			*obj = static_cast<IEditController*>(this);
			return kResultOk;
		}
		if (FUnknownPrivate::iidEqual(_iid, IConnectionPoint::iid))
		{
			addRef();
			*obj = static_cast<IConnectionPoint*>(this);
			return kResultOk;
		}
		*obj = nullptr;
		return kNoInterface;
	}
	uint32 PLUGIN_API addRef() override { return static_cast<uint32>(++m_refCount); }
	uint32 PLUGIN_API release() override
	{
		const int32 c = --m_refCount;
		if (c == 0) { delete this; return 0; }
		return static_cast<uint32>(c);
	}

	tresult PLUGIN_API initialize(FUnknown*) override { return kResultOk; }
	tresult PLUGIN_API terminate() override { return kResultOk; }

	tresult PLUGIN_API setComponentState(IBStream* state) override
	{
		if (!state) { return kInvalidArgument; }
		double g = 0.5;
		int32 readBytes = 0;
		if (state->read(&g, sizeof(g), &readBytes) == kResultOk && readBytes == sizeof(g))
		{
			m_gain = std::clamp(g, 0.0, 1.0);
			return kResultOk;
		}
		return kResultFalse;
	}
	tresult PLUGIN_API setState(IBStream*) override { return kResultOk; }
	tresult PLUGIN_API getState(IBStream*) override { return kResultOk; }
	int32 PLUGIN_API getParameterCount() override { return 1; }
	tresult PLUGIN_API getParameterInfo(int32 paramIndex, ParameterInfo& info) override
	{
		if (paramIndex != 0) { return kInvalidArgument; }
		std::memset(&info, 0, sizeof(info));
		info.id = kFxGainId;
		copyAsciiToTChar("Gain", info.title, 128);
		copyAsciiToTChar("Gain", info.shortTitle, 128);
		info.defaultNormalizedValue = 0.5;
		info.flags = ParameterInfo::kCanAutomate;
		return kResultOk;
	}
	tresult PLUGIN_API getParamStringByValue(ParamID, ParamValue v, String128 str) override
	{
		char buf[32];
		std::snprintf(buf, sizeof(buf), "%.2fx", v * 2.0);
		copyAsciiToTChar(buf, str, 128);
		return kResultOk;
	}
	tresult PLUGIN_API getParamValueByString(ParamID, TChar*, ParamValue&) override { return kNotImplemented; }
	ParamValue PLUGIN_API normalizedParamToPlain(ParamID, ParamValue v) override { return v * 2.0; }
	ParamValue PLUGIN_API plainParamToNormalized(ParamID, ParamValue p) override { return p * 0.5; }
	ParamValue PLUGIN_API getParamNormalized(ParamID id) override { return id == kFxGainId ? m_gain : 0.0; }
	tresult PLUGIN_API setParamNormalized(ParamID id, ParamValue v) override
	{
		if (id != kFxGainId) { return kInvalidArgument; }
		m_gain = std::clamp(v, 0.0, 1.0);
		return kResultOk;
	}
	tresult PLUGIN_API setComponentHandler(IComponentHandler* h) override { m_handler = h; return kResultOk; }
	IPlugView* PLUGIN_API createView(FIDString) override { return nullptr; }

	tresult PLUGIN_API connect(IConnectionPoint* other) override { m_peer = other; return kResultOk; }
	tresult PLUGIN_API disconnect(IConnectionPoint*) override { m_peer = nullptr; return kResultOk; }
	tresult PLUGIN_API notify(IMessage*) override { return kResultOk; }

private:
	std::atomic<int32> m_refCount{1};
	double m_gain = 0.5;
	IComponentHandler* m_handler = nullptr;
	IConnectionPoint* m_peer = nullptr;
};

// ---------------------------------------------------------------------------
// IPluginFactory2 exposing Synth, FX Processor, and FX EditController
// ---------------------------------------------------------------------------
class TestVst3Factory final : public IPluginFactory2
{
public:
	tresult PLUGIN_API queryInterface(const TUID _iid, void** obj) override
	{
		if (FUnknownPrivate::iidEqual(_iid, FUnknown::iid)
			|| FUnknownPrivate::iidEqual(_iid, IPluginFactory::iid)
			|| FUnknownPrivate::iidEqual(_iid, IPluginFactory2::iid))
		{
			addRef();
			*obj = static_cast<IPluginFactory2*>(this);
			return kResultOk;
		}
		*obj = nullptr;
		return kNoInterface;
	}
	uint32 PLUGIN_API addRef() override { return static_cast<uint32>(++m_refCount); }
	uint32 PLUGIN_API release() override
	{
		const int32 c = --m_refCount;
		if (c == 0) { delete this; return 0; }
		return static_cast<uint32>(c);
	}

	tresult PLUGIN_API getFactoryInfo(PFactoryInfo* info) override
	{
		if (!info) { return kInvalidArgument; }
		*info = {};
		std::strcpy(info->vendor, "OpenLoops Test Vendor");
		std::strcpy(info->url, "https://openloops.local");
		std::strcpy(info->email, "test@openloops.local");
		info->flags = PFactoryInfo::kUnicode;
		return kResultOk;
	}

	int32 PLUGIN_API countClasses() override { return 3; }

	tresult PLUGIN_API getClassInfo(int32 index, PClassInfo* info) override
	{
		PClassInfo2 info2{};
		if (getClassInfo2(index, &info2) != kResultOk) { return kInvalidArgument; }
		std::memcpy(info->cid, info2.cid, sizeof(TUID));
		info->cardinality = info2.cardinality;
		std::strcpy(info->category, info2.category);
		std::strcpy(info->name, info2.name);
		return kResultOk;
	}

	tresult PLUGIN_API getClassInfo2(int32 index, PClassInfo2* info) override
	{
		if (!info) { return kInvalidArgument; }
		*info = {};
		info->cardinality = PClassInfo::kManyInstances;
		std::strcpy(info->vendor, "OpenLoops Test Vendor");
		std::strcpy(info->version, "1.0.0");
		std::strcpy(info->sdkVersion, "VST 3.8.1");
		if (index == 0)
		{
			std::memcpy(info->cid, kSynthCid, sizeof(TUID));
			std::strcpy(info->category, kVstAudioEffectClass);
			std::strcpy(info->name, "OpenLoops Test VST3 Synth");
			std::strcpy(info->subCategories, "Instrument|Synth");
			return kResultOk;
		}
		if (index == 1)
		{
			std::memcpy(info->cid, kFxProcCid, sizeof(TUID));
			std::strcpy(info->category, kVstAudioEffectClass);
			std::strcpy(info->name, "OpenLoops Test VST3 Gain");
			std::strcpy(info->subCategories, "Fx|Dynamics");
			return kResultOk;
		}
		if (index == 2)
		{
			std::memcpy(info->cid, kFxCtrlCid, sizeof(TUID));
			std::strcpy(info->category, kVstComponentControllerClass);
			std::strcpy(info->name, "OpenLoops Test VST3 Gain Controller");
			return kResultOk;
		}
		return kInvalidArgument;
	}

	tresult PLUGIN_API createInstance(FIDString cid, FIDString _iid, void** obj) override
	{
		if (!cid || !_iid || !obj) { return kInvalidArgument; }
		*obj = nullptr;
		FUnknown* inst = nullptr;
		if (FUnknownPrivate::iidEqual(cid, kSynthCid))
		{
			inst = static_cast<IComponent*>(new TestVst3Synth());
		}
		else if (FUnknownPrivate::iidEqual(cid, kFxProcCid))
		{
			inst = static_cast<IComponent*>(new TestVst3FxProcessor());
		}
		else if (FUnknownPrivate::iidEqual(cid, kFxCtrlCid))
		{
			inst = static_cast<IEditController*>(new TestVst3FxController());
		}
		else
		{
			return kNoInterface;
		}
		const tresult res = inst->queryInterface(_iid, obj);
		inst->release();
		return res;
	}

private:
	std::atomic<int32> m_refCount{1};
};

} // namespace

extern "C"
{

__attribute__((visibility("default"))) bool ModuleEntry(void*) { return true; }
__attribute__((visibility("default"))) bool ModuleExit() { return true; }

__attribute__((visibility("default"))) IPluginFactory* PLUGIN_API GetPluginFactory()
{
	return new TestVst3Factory();
}

__attribute__((visibility("default"))) void openloops_test_vst3_gui_reset_stats()
{
	g_guiStats.attachedCount.store(0);
	g_guiStats.removedCount.store(0);
	g_guiStats.timerTicks.store(0);
	g_guiStats.fdEvents.store(0);
	g_guiStats.onSizeCount.store(0);
	g_guiStats.lastWidth.store(0);
	g_guiStats.lastHeight.store(0);
}

__attribute__((visibility("default"))) void openloops_test_vst3_gui_stats(OpenLoopsTestVst3GuiStats* out)
{
	if (!out) { return; }
	out->attachedCount = g_guiStats.attachedCount.load();
	out->removedCount = g_guiStats.removedCount.load();
	out->timerTicks = g_guiStats.timerTicks.load();
	out->fdEvents = g_guiStats.fdEvents.load();
	out->onSizeCount = g_guiStats.onSizeCount.load();
	out->lastWidth = g_guiStats.lastWidth.load();
	out->lastHeight = g_guiStats.lastHeight.load();
}

} // extern "C"
