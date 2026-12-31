/*
 * LoopDeck.h - Lock-free RT-safe live looping engine for OpenLoops Studio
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

#ifndef OPENLOOPS_LOOP_DECK_H
#define OPENLOOPS_LOOP_DECK_H

#include <QDomDocument>
#include <QDomElement>
#include <QObject>
#include <QPointer>
#include <QString>

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>

#include "AudioBuffer.h"
#include "AudioRecorder.h"
#include "LmmsTypes.h"
#include "MidiEvent.h"
#include "SampleFrame.h"
#include "TimePos.h"
#include "lmms_export.h"
#include "rt/RtPrimitives.h"

namespace lmms
{

class InstrumentTrack;
class PatternTrack;
class SampleTrack;
class Track;

enum class LoopKind : int
{
	Audio = 0,
	Midi = 1,
	Pattern = 2
};

enum class LoopTransportState : int
{
	Empty = 0,
	ArmedRecord = 1,
	Recording = 2,
	Playing = 3,
	Overdubbing = 4,
	Muted = 5,
	Stopped = 6
};

enum class LoopQuantizeMode : int
{
	Free = 0,
	Beat = 1,
	Bar = 2,
	Cycle = 3
};

enum class LoopCaptureMode : int
{
	RetroPrevCycle = 0,    // T-1: commit exact previous completed cycle immediately
	RetroCurrentCycle = 1, // T: arm commit at current cycle wrap (repeats from T+1)
	Live = 2               // T+1: normal forward live record / overdub (default)
};

enum class LoopClockMode : int
{
	LockedToSong = 0,
	FreeFirstLoopSetsBpm = 1
};

enum class LoopPendingAction : int
{
	None = 0,
	Record = 1,
	FinishRecord = 2,
	Play = 3,
	Overdub = 4,
	FinishOverdub = 5,
	Mute = 6,
	Unmute = 7,
	Stop = 8,
	CommitRetroCycle = 9
};

enum class LoopMomentaryModifier : int
{
	Fill = 0,     // Tight 16th-note rhythmic stutter/gate fill while held
	Wash = 1,     // Stereo feedback shimmer/wash swell while held
	TapeStop = 2  // Exponential tape brake 1.0 -> 0.0 while held, snap-back on release
};

enum class LoopBindingTarget : int
{
	LoopPrimaryPedal = 0, // Tap=Rec/Play/Overdub, DoubleTap=Stop, Hold=UndoLayer
	LoopMute = 1,
	LoopCommitRetro = 2,
	RecallState = 3,
	MomentaryFill = 4,
	MomentaryWash = 5,
	MomentaryTapeStop = 6,
	TogglePrintToSong = 7
};

struct LoopLayerSnapshot
{
	uint32_t layerId = 0;
	bool muted = false;
	float gain = 1.0f;
};

struct LoopEntrySnapshot
{
	uint32_t loopId = 0;
	bool active = true;   // Playing (true) vs Muted (false)
	bool stopped = false; // Stopped (resets phase)
	float speedRatio = 1.0f;
	bool reversed = false;
	bool gateEnabled = false;
	std::vector<LoopLayerSnapshot> layers;
};

struct LoopDeckState
{
	uint32_t id = 0;
	QString name;
	std::vector<LoopEntrySnapshot> loops;
};

struct LoopMidiBinding
{
	uint32_t id = 0;
	int channel = -1; // -1 = any MIDI channel, 0..15 = specific channel
	bool isNote = false; // false = CC, true = Note
	int number = 64; // CC number or MIDI note
	LoopBindingTarget target = LoopBindingTarget::LoopPrimaryPedal;
	uint32_t targetId = 0; // loopId or stateId
};

struct TunerReading
{
	bool valid = false;
	float frequencyHz = 0.0f;
	int midiNote = 69;
	float cents = 0.0f; // -50 .. +50
	QString noteName;
};

struct AudioLoopLayer
{
	uint32_t id = 0;
	QString name;
	QString wavPath;
	sample_rate_t sampleRate = 48000;
	std::shared_ptr<const std::vector<SampleFrame>> samples;
	std::array<float, 64> overview{};
	float gain = 1.0f;
	bool muted = false;
	bool reversed = false;
	float speedRatio = 1.0f; // 0.5, 1.0, 2.0
	double phaseOffsetBeats = 0.0; // Non-destructive circular slip/rotate (positive shifts sound earlier)
};

struct MidiLoopNote
{
	double startBeat = 0.0;
	double lengthBeats = 0.25;
	int key = 60;
	int velocity = 100;
};

struct MidiLoopLayer
{
	uint32_t id = 0;
	QString name;
	std::vector<MidiLoopNote> notes;
	bool muted = false;
	double phaseOffsetBeats = 0.0; // Non-destructive circular slip/rotate
};

struct PatternLoopLayer
{
	uint32_t id = 0;
	QString name;
	QString patternName;
	int patternIndex = 0;
	QPointer<PatternTrack> patternTrack;
	bool muted = false;
	double phaseOffsetBeats = 0.0; // Non-destructive circular slip/rotate
};

struct LoopSlotConfig
{
	uint32_t id = 0;
	QString name;
	LoopKind kind = LoopKind::Audio;
	int mixerChannel = 0;          // Target MixerChannel for Audio loops
	QString instrumentTrackName;   // Target InstrumentTrack name for MIDI loops
	QPointer<InstrumentTrack> instrumentTrack;

	double lengthBeats = 4.0;      // e.g. 4.0 (1 bar), 16.0 (4 bars), 1.75 (7/16 polymetric)
	bool autoLength = true;        // Open-ended initial recording adopts exact played bars instead of cropping
	int stepsPerCycle = 16;        // Visual ring tick count (e.g. 16 for 4/4, 7 for 7/16)
	double phaseOffsetBeats = 0.0; // Non-destructive circular slip/rotate (persisted in .olp XML)

	float gain = 1.0f;
	bool reversed = false;
	float speedRatio = 1.0f;       // 0.5, 1.0, 2.0

	// Real-time Euclidean rhythmic gate (applied non-destructively to Audio loops)
	bool gateEnabled = false;
	int gateSteps = 8;
	int gatePulses = 5;
	int gateRotation = 0;
	float gateDepth = 0.85f;
};

struct LoopSlotTelemetry
{
	float phase = 0.0f;
	float phaseOffsetFrac = 0.0f;
	LoopTransportState state = LoopTransportState::Empty;
	LoopPendingAction pending = LoopPendingAction::None;
	float beatsUntilPending = 0.0f;
	float peakLevel = 0.0f;
	int layerCount = 0;
	double lengthBeats = 4.0;
};

struct LoopExportResult
{
	bool ok = false;
	int clipsCreated = 0;
	QString message;
};

struct FlowMidiNote
{
	double startBeat = 0.0;
	double endBeat = 0.0;
	int key = 60;
	int velocity = 100;
	QPointer<InstrumentTrack> track;
};

struct FlowSnapshot
{
	double windowStartBeat = 0.0;
	double windowEndBeat = 0.0;
	double bpm = 120.0;
	sample_rate_t sampleRate = 48000;
	int beatsPerBar = 4;
	int64_t retroStartWritePos = 0;
	int64_t retroEndWritePos = 0;
	std::vector<SampleFrame> audioFrames;
	std::vector<float> overviewPeaks;
	std::vector<FlowMidiNote> midiNotes;
	std::vector<FlowTagSpan> tagSpans;

	bool valid() const noexcept { return windowEndBeat > windowStartBeat; }
	double windowBeats() const noexcept { return std::max(0.0, windowEndBeat - windowStartBeat); }
};

class LoopStateClip;

struct LoopStateLaneInfo
{
	uint32_t loopId = 0;
	QString name;
	LoopKind kind = LoopKind::Audio;
	double lengthBeats = 4.0;
	int activeLayers = 0;
	int totalLayers = 0;
};

struct LoopStateSummary
{
	uint32_t stateId = 0;
	QString name;
	bool found = false;
	std::vector<LoopStateLaneInfo> activeLanes;
};

struct TimelineSlice
{
	uint32_t stateId = 0;
	uint32_t clipTag = 0;
	double startBeat = 0.0;
	double endBeat = 0.0;
	f_cnt_t frameStart = 0;
	f_cnt_t frameCount = 0;
	double clipStartAgeFrames = 1000.0; // Frames elapsed since clip start at frameStart
	double clipEndRemFrames = 1000.0;   // Frames remaining until clip end after frameStart + frameCount
};

class LMMS_EXPORT LoopDeckEngine : public QObject
{
	Q_OBJECT
public:
	static constexpr size_t kMaxLoops = 16;
	static constexpr size_t kMaxLayersPerLoop = 16;
	static constexpr double kMaxRecordSeconds = 180.0; // 3 min -> 64+ bars even at slow tempos
	static constexpr size_t kRetroMidiCapacity = 65536; // ~32,768 full notes (20+ min)
	static constexpr size_t kRetroMidiMask = kRetroMidiCapacity - 1;
	static constexpr f_cnt_t kSeamCrossfadeFrames = 64;

	explicit LoopDeckEngine(f_cnt_t framesPerPeriod = 256, QObject* parent = nullptr);
	~LoopDeckEngine() override;

	LoopDeckEngine(const LoopDeckEngine&) = delete;
	LoopDeckEngine& operator=(const LoopDeckEngine&) = delete;

	void setFramesPerPeriod(f_cnt_t framesPerPeriod);

	// ---- Zero-overhead RT guard ----
	bool isActiveRT() const noexcept { return m_active.load(std::memory_order_relaxed); }
	void setDeckOpen(bool open) noexcept;
	bool isDeckOpen() const noexcept { return m_deckOpen.load(std::memory_order_relaxed); }

	// ---- Global transport / clock / quantize / metronome settings ----
	void setQuantizeMode(LoopQuantizeMode mode);
	LoopQuantizeMode quantizeMode() const noexcept { return static_cast<LoopQuantizeMode>(m_quantizeMode.load(std::memory_order_relaxed)); }

	void setCaptureMode(LoopCaptureMode mode);
	LoopCaptureMode captureMode() const noexcept { return static_cast<LoopCaptureMode>(m_captureMode.load(std::memory_order_relaxed)); }

	void setClockMode(LoopClockMode mode);
	LoopClockMode clockMode() const noexcept { return static_cast<LoopClockMode>(m_clockMode.load(std::memory_order_relaxed)); }

	void setRunning(bool running);
	bool isRunning() const noexcept { return m_running.load(std::memory_order_relaxed); }
	void playAllLoops();
	void stopAllLoops();
	void syncAllLoopsPhase();

	void setTempoBpm(double bpm);
	double tempoBpm() const noexcept;

	void setMetronomeEnabled(bool enabled);
	void syncMetronomeFromSong(bool enabled);
	bool isMetronomeEnabled() const noexcept { return m_metronomeEnabled.load(std::memory_order_relaxed); }
	void setMetronomeGain(float gain);
	float metronomeGain() const noexcept { return m_metronomeGain.load(std::memory_order_relaxed); }
	int currentBeatInBar() const noexcept { return m_currentBeatInBar.load(std::memory_order_relaxed); }
	float beatFlash() const noexcept { return m_beatFlash.load(std::memory_order_relaxed); }

	double masterBeat() const noexcept { return m_masterBeat.load(std::memory_order_relaxed); }
	int beatsPerBar() const noexcept;

	// ---- Loop card management (main/RPC thread) ----
	uint32_t addLoop(LoopKind kind, const QString& name = QString(), double lengthBeats = 4.0, int mixerChannel = 0, InstrumentTrack* midiTarget = nullptr);
	bool removeLoop(uint32_t loopId);
	void clearAll();
	size_t loopCount() const;
	std::vector<uint32_t> loopIds() const;
	bool getLoopConfig(uint32_t loopId, LoopSlotConfig& outCfg) const;
	bool updateLoopConfig(uint32_t loopId, const LoopSlotConfig& cfg);
	bool getAudioLayers(uint32_t loopId, std::vector<AudioLoopLayer>& outLayers) const;
	bool getMidiLayers(uint32_t loopId, std::vector<MidiLoopLayer>& outLayers) const;
	bool getPatternLayers(uint32_t loopId, std::vector<PatternLoopLayer>& outLayers) const;
	uint32_t addPatternLayer(uint32_t loopId, PatternTrack* patternTrack, const QString& layerName = QString());
	static std::vector<PatternTrack*> availablePatternTracks();
	LoopSlotTelemetry telemetry(uint32_t loopId) const noexcept;

	// ---- Primary looper actions (pedal / UI / RPC) ----
	bool triggerPrimaryAction(uint32_t loopId); // Empty->Rec, Rec->Play, Play->Overdub, Overdub->Play, Muted/Stopped->Play
	bool toggleMute(uint32_t loopId);
	bool stopLoop(uint32_t loopId);
	bool clearLoop(uint32_t loopId);
	bool undoLastLayer(uint32_t loopId);

	// ---- Non-destructive Phase Slip / Rotate & Master Sync ----
	bool setLoopPhaseOffset(uint32_t loopId, double offsetBeats);
	bool nudgeLoopPhase(uint32_t loopId, double deltaBeats);
	bool setLayerPhaseOffset(uint32_t loopId, uint32_t layerId, double offsetBeats);
	bool nudgeLayerPhase(uint32_t loopId, uint32_t layerId, double deltaBeats);
	bool syncLoopPhase(uint32_t loopId);

	// ---- Peelable Layer controls ----
	bool setLayerMuted(uint32_t loopId, uint32_t layerId, bool muted);
	bool setLayerGain(uint32_t loopId, uint32_t layerId, float gain);
	bool setLayerReversed(uint32_t loopId, uint32_t layerId, bool reversed);
	bool setLayerSpeed(uint32_t loopId, uint32_t layerId, float speedRatio);
	bool removeLayer(uint32_t loopId, uint32_t layerId);
	//! Move a peelable audio or MIDI layer from srcLoopId to dstLoopId (dstLoopId == 0 creates a new loop).
	//! Returns the destination loopId (or 0 on failure). Updates States referencing this layer cleanly.
	uint32_t moveLayerToLoop(uint32_t srcLoopId, uint32_t layerId, uint32_t dstLoopId = 0);
	bool replaceAudioLayerSamples(uint32_t loopId, uint32_t layerId, std::vector<SampleFrame> samples, sample_rate_t sr, bool saveToDisk = true);

	// Direct layer injection (also handy for drag-drop / testing / scripting)
	uint32_t addAudioLayerDirect(uint32_t loopId, std::vector<SampleFrame> samples, sample_rate_t sr, const QString& layerName = QString(), bool saveToDisk = true);
	uint32_t addMidiLayerDirect(uint32_t loopId, std::vector<MidiLoopNote> notes, const QString& layerName = QString());

	// ---- Retrospective Commit (-2b / -4b / -8b) & Live Flow Ribbon Extraction + Preview ----
	void setFlowCaptureActive(bool active);
	bool isFlowCaptureActive() const noexcept { return m_flowCaptureActive.load(std::memory_order_relaxed); }
	bool commitRetrospective(uint32_t loopId, double bars = 4.0);
	std::vector<FlowMidiNote> recentFlowMidiNotes(double windowBeats, double* outWindowEndBeat = nullptr) const;
	FlowSnapshot captureFlowSnapshot(double windowBars = 8.0, bool includeAudioFrames = true) const;
	//! Extract [selStartBeat, selEndBeat) from a FlowSnapshot into a new playing Loop Card.
	//! kindMode: -1 = Auto (Audio if live audio signal present, else MIDI if notes present), 0 = Audio, 1 = MIDI.
	uint32_t extractFlowToNewLoop(
		const FlowSnapshot& snap,
		double selStartBeat,
		double selEndBeat,
		int kindMode = -1,
		const QString& name = QString(),
		bool alignAsPlayed = true);
	//! Extract [selStartBeat, selEndBeat) from a FlowSnapshot as a new peelable overdub layer on loopId.
	//! If enableInStateId != 0, ensures the newly created layer is active in that State as well.
	bool extractFlowToLoopLayer(
		uint32_t loopId,
		const FlowSnapshot& snap,
		double selStartBeat,
		double selEndBeat,
		bool alignAsPlayed = true,
		uint32_t enableInStateId = 0);
	//! Extract [selStartBeat, selEndBeat) from a FlowSnapshot directly onto a Song Editor track
	//! (SampleTrack or InstrumentTrack; nullptr creates a new track). Aligns to exact recorded Song tick when alignAsPlayed is true.
	LoopExportResult extractFlowToSongTrack(
		const FlowSnapshot& snap,
		double selStartBeat,
		double selEndBeat,
		int kindMode = -1,
		Track* targetTrack = nullptr,
		bool alignAsPlayed = true);
	//! Extract [selStartBeat, selEndBeat) MIDI notes from a FlowSnapshot into the current Pattern Editor clip.
	LoopExportResult extractFlowToPattern(
		const FlowSnapshot& snap,
		double selStartBeat,
		double selEndBeat,
		InstrumentTrack* targetTrack = nullptr);
	//! Enable a specific (loopId, layerId) inside an existing Loop Deck State.
	bool enableLayerInState(uint32_t stateId, uint32_t loopId, uint32_t layerId);

	//! RT-safe looping audition of the highlighted Flow Ribbon selection before extracting.
	bool startFlowPreview(const FlowSnapshot& snap, double selStartBeat, double selEndBeat, int kindMode = -1);
	bool updateFlowPreviewBounds(double selStartBeat, double selEndBeat);
	void stopFlowPreview();
	bool isFlowPreviewPlaying() const noexcept { return m_flowPreviewActive.load(std::memory_order_relaxed); }
	float flowPreviewPhase() const noexcept { return m_flowPreviewPhaseTel.load(std::memory_order_relaxed); }

	// ---- Live Print to Song & Direct Export ----
	void setPrintToSongEnabled(bool enabled);
	bool isPrintToSongEnabled() const noexcept { return m_printingToSong.load(std::memory_order_relaxed); }
	LoopExportResult finishPrintToSong();
	LoopExportResult exportLoopToSong(uint32_t loopId, const TimePos& startPos = TimePos(0), bool expandTakeLanes = false, int repeatCount = 1);
	LoopExportResult exportLayerToSong(uint32_t loopId, uint32_t layerId, const TimePos& startPos = TimePos(0));

	// ---- Real-time audio thread entry points (non-blocking, zero allocation) ----
	void processMidiBlockRT(f_cnt_t frames, double bpm, sample_rate_t sampleRate) noexcept;
	void processAudioBlockRT(const SampleFrame* liveInput, f_cnt_t frames, sample_rate_t sampleRate) noexcept;
	void captureLiveMidiRT(InstrumentTrack* track, const MidiEvent& ev) noexcept;
	//! Sample-accurate RT metronome click synthesizer (zero allocations; returns peak amplitude rendered)
	float synthesizeMetronomeBlock(
		SampleFrame* out,
		f_cnt_t frames,
		double prevBeat,
		double deltaBeats,
		sample_rate_t sampleRate,
		int beatsPerBarArg) noexcept;

	// ---- Phase 2: Latched Performance States (Intro / Verse / Chorus / Bridge) ----
	uint32_t captureState(const QString& name = QString());
	bool updateStateFromCurrent(uint32_t stateId);
	bool renameState(uint32_t stateId, const QString& name);
	bool removeState(uint32_t stateId);
	std::vector<LoopDeckState> states() const;
	bool recallState(uint32_t stateId);
	uint32_t activeStateId() const noexcept { return m_activeStateId.load(std::memory_order_relaxed); }
	uint32_t queuedStateId() const noexcept { return m_queuedStateId.load(std::memory_order_relaxed); }
	float beatsUntilQueuedState() const noexcept { return m_beatsUntilQueuedState.load(std::memory_order_relaxed); }
	bool isActiveStateDirty() const;
	LoopExportResult stampStateToSong(uint32_t stateId, const TimePos& startPos = TimePos(0), int bars = 4);
	//! Place a live-linked LoopStateClip on the Song Editor timeline (auto-creates "Loop Deck" track if needed).
	//! If startPos < 0, appends at the next unoccupied bar; if bars <= 0, uses recommendedBarsForState().
	LoopStateClip* placeStateOnSong(uint32_t stateId, const TimePos& startPos = TimePos(-1), int bars = 0);
	//! Ensure every Loop Deck State has a 1:1 Virtual Pattern track row in the Song Editor (safe to call after loadProject).
	void syncVirtualPatternTracks();
	int recommendedBarsForState(uint32_t stateId) const;
	LoopStateSummary describeStateForClip(uint32_t stateId, const QString& fallbackName = QString()) const;
	uint32_t findStateIdByName(const QString& name) const;

	// ---- Pass 2: Sample-accurate RT Song Timeline State Playback (live + offline export) ----
	void beginSongBlockRT() noexcept;
	void addTimelineSliceRT(const TimelineSlice& slice) noexcept;
	bool hasTimelineWorkRT() const noexcept
	{
		return m_timelineSliceCount.load(std::memory_order_relaxed) > 0
			|| m_timelineHasActiveMidi.load(std::memory_order_relaxed)
			|| m_soloBypassedCount.load(std::memory_order_relaxed) > 0;
	}
	bool hasTimelineAudioRT() const noexcept
	{
		return m_timelineSliceCount.load(std::memory_order_relaxed) > 0;
	}
	bool isTimelineDrivingRT() const noexcept
	{
		return m_timelineDriving.load(std::memory_order_relaxed);
	}
	void processTimelineMidiBlockRT(f_cnt_t frames, double bpm, sample_rate_t sampleRate) noexcept;
	void processTimelineAudioBlockRT(f_cnt_t frames, double bpm, sample_rate_t sampleRate) noexcept;

	// ---- Phase 2: Momentary Performance Modifiers (Hold-to-Engage) ----
	void setMomentaryModifier(LoopMomentaryModifier mod, bool active);
	bool isMomentaryActive(LoopMomentaryModifier mod) const noexcept;
	float tapeStopSpeed() const noexcept { return m_tapeSpeedTelemetry.load(std::memory_order_relaxed); }

	// ---- Phase 2: MIDI / Footswitch Bindings & Tap / Double-Tap / Hold Gestures ----
	bool hasMidiInputInterestRT() const noexcept { return m_hasMidiInterest.load(std::memory_order_relaxed); }
	bool handleMidiEventRT(const MidiEvent& ev) noexcept;
	uint32_t addMidiBinding(const LoopMidiBinding& binding);
	bool removeMidiBinding(uint32_t bindingId);
	void clearMidiBindings();
	std::vector<LoopMidiBinding> midiBindings() const;

	void beginMidiLearn(LoopBindingTarget target, uint32_t targetId);
	void cancelMidiLearn();
	bool isMidiLearning() const noexcept { return m_midiLearnActive.load(std::memory_order_relaxed); }
	QString midiLearnTargetLabel() const;

	// Deterministic pedal gesture entry points (used by live MIDI bindings & unit tests)
	void feedPedalEvent(uint32_t bindingId, bool pressed, int64_t timestampMs);
	void tickPedalGestures(int64_t nowMs);

	// ---- Main-thread flush of completed RT recordings, MIDI bindings & auto-BPM detections ----
	void processPendingMainThreadEvents();

	// ---- .olp XML Persistence ----
	bool hasPersistentState() const;
	void saveSettings(QDomDocument& doc, QDomElement& parent) const;
	void loadSettings(const QDomElement& elem);
	void resolveInstrumentTargets();
	//! Detach an InstrumentTrack cleanly before its destructor runs silenceAllNotes() (prevents zombie NotePlayHandles).
	void detachInstrumentTrack(InstrumentTrack* track);

	// ---- Pure helpers (also unit-tested) ----
	static void applySeamCrossfade(std::vector<SampleFrame>& buf, f_cnt_t fadeFrames = kSeamCrossfadeFrames);
	static std::array<float, 64> computeOverview(const std::vector<SampleFrame>& buf);
	static bool euclideanGateActive(int step, int totalSteps, int pulses, int rotation) noexcept;
	static double inferBpmFromDuration(double seconds, int beatsPerBar, int& outBars) noexcept;
	static TunerReading detectPitch(const std::vector<SampleFrame>& samples, sample_rate_t sr);

signals:
	void deckChanged();
	void loopStateChanged(uint32_t loopId);
	void statesChanged();
	void momentaryChanged(int mod, bool active);
	void midiBindingsChanged();
	void midiLearnChanged(bool active, const QString& label);
	void tempoDetected(double bpm, int bars);
	void metronomeChanged(bool enabled);
	void flowPreviewChanged(bool active);
	void printToSongChanged(bool active);
	void statusMessage(const QString& msg);

private:
	static constexpr size_t kWashBufFrames = 16384;
	static constexpr size_t kWashBufMask = kWashBufFrames - 1;
	static constexpr int64_t kDoubleTapWindowMs = 320;
	static constexpr int64_t kHoldThresholdMs = 550;

	struct PendingMidiControlEvent
	{
		int channel = 0;
		bool isNote = false;
		int number = 0;
		bool pressed = false;
		int64_t timestampMs = 0;
	};

	struct PedalGestureState
	{
		bool isDown = false;
		bool holdFired = false;
		bool wallClock = false;
		int64_t downMs = 0;
		int64_t lastTapMs = -10000;
	};

	struct PendingAudioCommit
	{
		uint32_t loopId = 0;
		bool isInitialLoop = false;
		bool detectTempo = false;
		bool syncFreeLengthBeats = false;
		size_t overdubStartPos = 0;
		size_t targetCycleFrames = 0;
		sample_rate_t sampleRate = 48000;
		double bpmAtRecord = 120.0;
		double recStartMasterBeat = 0.0;
		size_t frameCount = 0;
		std::vector<SampleFrame> samples;
	};

	struct PendingMidiCommit
	{
		uint32_t loopId = 0;
		bool isInitialLoop = false;
		bool detectTempo = false;
		double recordedBeats = 4.0;
		double recordedSeconds = 2.0;
		double recStartMasterBeat = 0.0;
		std::vector<MidiLoopNote> notes;
	};

	struct PendingRetroCycleCommit
	{
		uint32_t loopId = 0;
		double windowStartBeat = 0.0;
		double windowEndBeat = 0.0;
		uint64_t endRetroAudioFrame = 0;
		double bpmAtCommit = 120.0;
		sample_rate_t sampleRate = 48000;
	};

	struct ActiveMidiNote
	{
		int key = 60;
		int velocity = 100;
		double startBeat = 0.0;
	};

	struct PlayingMidiNote
	{
		int key = 60;
		double offAtLoopBeat = 0.0;
	};

	struct PrintSegment
	{
		uint32_t loopId = 0;
		double startSongBeat = 0.0;
		double endSongBeat = 0.0;
	};

	struct RetroMidiEvent
	{
		double beat = 0.0;
		InstrumentTrack* track = nullptr;
		int key = 60;
		int velocity = 100;
		bool isNoteOn = true;
		bool isSustain = false; // true when event is CC 64 (isNoteOn = pedal down >= 64)
	};

	struct LoopSlot
	{
		LoopSlotConfig cfg;
		LoopTransportState state = LoopTransportState::Empty;
		LoopPendingAction pending = LoopPendingAction::None;
		double pendingTriggerBeat = -1.0;
		double pendingRetroStartBeat = -1.0;

		double phaseBeats = 0.0;
		double prevPhaseBeats = 0.0;
		double audioReadPos = 0.0;
		float gateEnv = 1.0f;

		std::vector<AudioLoopLayer> audioLayers;
		std::vector<MidiLoopLayer> midiLayers;
		std::vector<PatternLoopLayer> patternLayers;

		// Active RT recording state (pre-allocated off-RT when armed/recording)
		std::vector<SampleFrame> recAudioBuf;
		size_t recAudioWritePos = 0;
		size_t recOverdubStartPos = 0;
		double recStartMasterBeat = 0.0;
		double recStartSeconds = 0.0;
		double recElapsedSeconds = 0.0;

		std::vector<ActiveMidiNote> recActiveNotes;
		std::vector<MidiLoopNote> recFinishedNotes;
		std::vector<PlayingMidiNote> playingMidiNotes;

		// Print-to-song tracking
		bool printSegmentOpen = false;
		double printSegmentStartBeat = 0.0;

		// Lock-free UI telemetry
		std::atomic<float> telPhase{0.0f};
		std::atomic<float> telPhaseOffsetFrac{0.0f};
		std::atomic<int> telState{static_cast<int>(LoopTransportState::Empty)};
		std::atomic<int> telPending{static_cast<int>(LoopPendingAction::None)};
		std::atomic<float> telBeatsUntilPending{0.0f};
		std::atomic<float> telPeak{0.0f};
		std::atomic<int> telLayerCount{0};
		std::atomic<double> telLengthBeats{4.0};
	};

	void refreshActiveFlagLocked() noexcept;
	void refreshMidiInterestLocked() noexcept;
	void syncSlotPhaseToMasterLocked(LoopSlot& slot, double masterBeatNow) noexcept;
	void silenceFlowPreviewMidiRT() noexcept;
	void watchInstrumentTrack(InstrumentTrack* track);
	LoopSlot* findSlotLocked(uint32_t loopId);
	const LoopSlot* findSlotLocked(uint32_t loopId) const;
	void clearDeckStateOnly();
	bool isDeckPlayingLocked() const noexcept;
	LoopDeckState* findStateLocked(uint32_t stateId);
	const LoopDeckState* findStateLocked(uint32_t stateId) const;
	LoopDeckState buildStateSnapshotLocked(uint32_t id, const QString& name) const;
	void applyStateLocked(const LoopDeckState& st, double nowBeat, bool keepStopped = false) noexcept;
	double nextQuantizeBoundaryLocked(const LoopSlot& slot, double nowBeat) const noexcept;
	double nextGlobalQuantizeBoundaryLocked(double nowBeat) const noexcept;
	void applyPendingActionRT(LoopSlot& slot, double nowBeat, double bpm, sample_rate_t sr) noexcept;
	void silencePlayingMidiNotesRT(LoopSlot& slot) noexcept;
	void finalizeAudioRecordingRT(LoopSlot& slot, double bpm, sample_rate_t sr) noexcept;
	void finalizeMidiRecordingRT(LoopSlot& slot, double bpm) noexcept;
	QString saveAudioLayerWav(uint32_t loopId, uint32_t layerId, const std::vector<SampleFrame>& samples, sample_rate_t sr) const;
	bool loadAudioLayerWav(const QString& path, std::vector<SampleFrame>& outSamples, sample_rate_t& outSr) const;
	std::vector<SampleFrame> renderFlattenedAudio(const LoopSlot& slot, sample_rate_t& outSr, const LoopEntrySnapshot* stateOverride = nullptr) const;
	LoopExportResult exportLoopToSongInternal(uint32_t loopId, const TimePos& startPos, bool expandTakeLanes, int repeatCount, const LoopEntrySnapshot* stateOverride);
	void closeOpenPrintSegmentLocked(LoopSlot& slot, double endBeat);
	void dispatchBindingAction(const LoopMidiBinding& b, bool pressed, int64_t timestampMs, bool wallClock = true);
	void feedPedalGesture(uint32_t bindingId, uint32_t targetLoopId, bool pressed, int64_t timestampMs, bool wallClock);
	void tickPedalGesturesInternal(int64_t nowMs, bool wallClockOnly);

	mutable std::mutex m_mutex;
	mutable std::mutex m_telMapMutex; // Protects m_telSlotMap so telemetry() never contends with RT m_mutex
	std::vector<std::unique_ptr<LoopSlot>> m_slots;
	std::vector<std::pair<uint32_t, const LoopSlot*>> m_telSlotMap;
	uint32_t m_nextLoopId = 1;
	uint32_t m_nextLayerId = 1;

	// Phase 2: Latched States
	std::vector<LoopDeckState> m_states;
	std::unordered_map<uint32_t, uint32_t> m_loadedStateIdMap;
	uint32_t m_nextStateId = 1;
	std::atomic<uint32_t> m_activeStateId{0};
	std::atomic<uint32_t> m_queuedStateId{0};
	double m_queuedStateTriggerBeat = -1.0;
	std::atomic<float> m_beatsUntilQueuedState{0.0f};
	std::atomic<bool> m_pendingStateUiRefresh{false};

	// Phase 2: Momentary Performance Modifiers (RT wait-free atomics)
	std::atomic<bool> m_momentaryFill{false};
	std::atomic<bool> m_momentaryWash{false};
	std::atomic<bool> m_momentaryTapeStop{false};
	float m_tapeSpeedCurrent = 1.0f;
	std::atomic<float> m_tapeSpeedTelemetry{1.0f};
	float m_washWetEnv = 0.0f;
	float m_washLpL = 0.0f;
	float m_washLpR = 0.0f;
	std::vector<SampleFrame> m_washDelayBuf;
	std::vector<SampleFrame> m_washSendScratch;
	size_t m_washWritePos = 0;

	// Phase 2: MIDI Bindings & Learn + Tap/Double-Tap/Hold Gesture State
	std::vector<LoopMidiBinding> m_midiBindings;
	uint32_t m_nextBindingId = 1;
	std::atomic<bool> m_hasMidiInterest{false};
	std::atomic<bool> m_midiLearnActive{false};
	LoopBindingTarget m_midiLearnTarget = LoopBindingTarget::LoopPrimaryPedal;
	uint32_t m_midiLearnTargetId = 0;
	std::unordered_map<uint32_t, PedalGestureState> m_pedalStates;
	std::atomic<int64_t> m_lastMidiDedupeKey{0};
	std::atomic<int64_t> m_lastMidiDedupeMs{0};

	std::atomic<bool> m_active{false};
	std::atomic<bool> m_deckOpen{false};
	std::atomic<bool> m_flowCaptureActive{false};
	std::atomic<bool> m_running{true};
	std::atomic<int> m_quantizeMode{static_cast<int>(LoopQuantizeMode::Bar)};
	std::atomic<int> m_captureMode{static_cast<int>(LoopCaptureMode::Live)};
	std::atomic<int> m_clockMode{static_cast<int>(LoopClockMode::LockedToSong)};
	std::atomic<double> m_masterBeat{0.0};
	std::atomic<double> m_lastBpm{120.0};
	std::atomic<sample_rate_t> m_lastSampleRate{48000};
	std::atomic<bool> m_printingToSong{false};
	std::atomic<bool> m_hasPendingMainEvents{false};

	// Phase 3: Built-in Loop Deck Metronome (RT-safe click synth + visual beat pulse)
	std::atomic<bool> m_metronomeEnabled{false};
	std::atomic<float> m_metronomeGain{0.65f};
	std::atomic<int> m_currentBeatInBar{0};
	std::atomic<float> m_beatFlash{0.0f};
	double m_blockPrevBeat = 0.0;
	double m_blockDeltaBeats = 0.0;
	int64_t m_lastClickBeatIdx = -1;
	float m_clickEnv = 0.0f;
	float m_clickDecay = 0.996f;
	float m_clickPhase = 0.0f;
	float m_clickPhaseInc = 0.0f;
	bool m_clickIsDownbeat = false;

	// Phase 3a: RT-safe Looping Flow Selection Preview (protected by m_mutex on control/RT try_lock)
	std::atomic<bool> m_flowPreviewActive{false};
	std::atomic<float> m_flowPreviewPhaseTel{0.0f};
	FlowSnapshot m_flowPreviewSnap;
	int m_flowPreviewKindMode = -1;
	double m_flowPreviewStartBeat = 0.0;
	double m_flowPreviewEndBeat = 0.0;
	double m_flowPreviewLenBeats = 4.0;
	double m_flowPreviewPhaseBeats = 0.0;
	double m_flowPreviewAudioPos = 0.0;
	sample_rate_t m_flowPreviewAudioSr = 48000;
	std::shared_ptr<const std::vector<SampleFrame>> m_flowPreviewAudio;
	std::vector<MidiLoopNote> m_flowPreviewMidi;
	QPointer<InstrumentTrack> m_flowPreviewTrack;
	std::vector<PlayingMidiNote> m_flowPreviewPlayingNotes;

	double m_printStartBeat = 0.0;
	std::vector<PrintSegment> m_printSegments;

	// Pending RT->Main commits & MIDI control events
	std::mutex m_commitMutex;
	std::vector<PendingAudioCommit> m_pendingAudioCommits;
	std::vector<PendingMidiCommit> m_pendingMidiCommits;
	std::vector<PendingRetroCycleCommit> m_pendingRetroCommits;
	std::vector<PendingMidiControlEvent> m_pendingMidiControlEvents;

	bool commitRetrospectiveWindow(
		uint32_t loopId,
		double windowStartBeat,
		double windowEndBeat,
		uint64_t endRetroAudioFrame,
		double bpm,
		sample_rate_t sr,
		const QString& layerLabel);

	// Lock-free rolling MIDI retrospective ring (written on RT/MIDI thread, read safely on main thread)
	rt::SeqlockRing<RetroMidiEvent, kRetroMidiCapacity> m_retroMidiRing;

	// Pass 2: RT Song Timeline State Playback (zero allocations, zero overhead when unused)
	struct TimelinePlayingNote
	{
		uint32_t slotId = 0;
		uint32_t clipTag = 0;
		InstrumentTrack* track = nullptr;
		int key = 60;
		double endClipBeat = 0.0;
	};
	struct TimelineClipCursor
	{
		uint32_t clipTag = 0;
		uint32_t stateId = 0;
		double endBeat = -1.0;
	};
	static constexpr size_t kMaxTimelineSlices = 8;
	std::array<TimelineSlice, kMaxTimelineSlices> m_timelineSlices{};
	std::atomic<size_t> m_timelineSliceCount{0};
	std::atomic<bool> m_timelineDriving{false};
	std::atomic<bool> m_timelineHasActiveMidi{false};
	std::array<TimelineClipCursor, kMaxTimelineSlices> m_prevTimelineCursors{};
	size_t m_prevTimelineCursorCount = 0;
	std::vector<TimelinePlayingNote> m_timelinePlayingNotes;
	void silenceTimelineMidiRT(uint32_t onlyClipTag = 0) noexcept;

	static constexpr size_t kMaxSoloBypassTracks = 32;
	std::array<InstrumentTrack*, kMaxSoloBypassTracks> m_soloBypassedTracks{};
	std::atomic<size_t> m_soloBypassedCount{0};
	void clearSoloBypassedTracksRT() noexcept;

	// Pre-allocated RT mix scratch buffer (no heap allocation during normal processAudioBlockRT)
	std::unique_ptr<AudioBuffer> m_rtMixScratch;
};

} // namespace lmms

#endif // OPENLOOPS_LOOP_DECK_H
