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
#include <vector>

#include "AudioBuffer.h"
#include "LmmsTypes.h"
#include "MidiEvent.h"
#include "SampleFrame.h"
#include "TimePos.h"
#include "lmms_export.h"

namespace lmms
{

class InstrumentTrack;
class SampleTrack;

enum class LoopKind : int
{
	Audio = 0,
	Midi = 1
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
	Stop = 8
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
	int stepsPerCycle = 16;        // Visual ring tick count (e.g. 16 for 4/4, 7 for 7/16)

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

class LMMS_EXPORT LoopDeckEngine : public QObject
{
	Q_OBJECT
public:
	static constexpr size_t kMaxLoops = 16;
	static constexpr size_t kMaxLayersPerLoop = 16;
	static constexpr double kMaxRecordSeconds = 32.0;
	static constexpr size_t kRetroMidiCapacity = 2048;
	static constexpr size_t kRetroMidiMask = kRetroMidiCapacity - 1;
	static constexpr f_cnt_t kSeamCrossfadeFrames = 64;

	explicit LoopDeckEngine(QObject* parent = nullptr);
	~LoopDeckEngine() override;

	LoopDeckEngine(const LoopDeckEngine&) = delete;
	LoopDeckEngine& operator=(const LoopDeckEngine&) = delete;

	// ---- Zero-overhead RT guard ----
	bool isActiveRT() const noexcept { return m_active.load(std::memory_order_relaxed); }
	void setDeckOpen(bool open) noexcept;
	bool isDeckOpen() const noexcept { return m_deckOpen.load(std::memory_order_relaxed); }

	// ---- Global transport / clock / quantize settings ----
	void setQuantizeMode(LoopQuantizeMode mode);
	LoopQuantizeMode quantizeMode() const noexcept { return static_cast<LoopQuantizeMode>(m_quantizeMode.load(std::memory_order_relaxed)); }

	void setClockMode(LoopClockMode mode);
	LoopClockMode clockMode() const noexcept { return static_cast<LoopClockMode>(m_clockMode.load(std::memory_order_relaxed)); }

	void setRunning(bool running);
	bool isRunning() const noexcept { return m_running.load(std::memory_order_relaxed); }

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
	LoopSlotTelemetry telemetry(uint32_t loopId) const noexcept;

	// ---- Primary looper actions (pedal / UI / RPC) ----
	bool triggerPrimaryAction(uint32_t loopId); // Empty->Rec, Rec->Play, Play->Overdub, Overdub->Play, Muted/Stopped->Play
	bool toggleMute(uint32_t loopId);
	bool stopLoop(uint32_t loopId);
	bool clearLoop(uint32_t loopId);
	bool undoLastLayer(uint32_t loopId);

	// ---- Peelable Layer controls ----
	bool setLayerMuted(uint32_t loopId, uint32_t layerId, bool muted);
	bool setLayerGain(uint32_t loopId, uint32_t layerId, float gain);
	bool setLayerReversed(uint32_t loopId, uint32_t layerId, bool reversed);
	bool setLayerSpeed(uint32_t loopId, uint32_t layerId, float speedRatio);
	bool removeLayer(uint32_t loopId, uint32_t layerId);

	// Direct layer injection (also handy for drag-drop / testing / scripting)
	uint32_t addAudioLayerDirect(uint32_t loopId, std::vector<SampleFrame> samples, sample_rate_t sr, const QString& layerName = QString(), bool saveToDisk = true);
	uint32_t addMidiLayerDirect(uint32_t loopId, std::vector<MidiLoopNote> notes, const QString& layerName = QString());

	// ---- Retrospective Commit (-2b / -4b / -8b) ----
	bool commitRetrospective(uint32_t loopId, double bars = 4.0);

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

	// ---- Main-thread flush of completed RT recordings & auto-BPM detections ----
	void processPendingMainThreadEvents();

	// ---- .olp XML Persistence ----
	bool hasPersistentState() const;
	void saveSettings(QDomDocument& doc, QDomElement& parent) const;
	void loadSettings(const QDomElement& elem);
	void resolveInstrumentTargets();

	// ---- Pure helpers (also unit-tested) ----
	static void applySeamCrossfade(std::vector<SampleFrame>& buf, f_cnt_t fadeFrames = kSeamCrossfadeFrames);
	static std::array<float, 64> computeOverview(const std::vector<SampleFrame>& buf);
	static bool euclideanGateActive(int step, int totalSteps, int pulses, int rotation) noexcept;
	static double inferBpmFromDuration(double seconds, int beatsPerBar, int& outBars) noexcept;

signals:
	void deckChanged();
	void loopStateChanged(uint32_t loopId);
	void tempoDetected(double bpm, int bars);
	void printToSongChanged(bool active);
	void statusMessage(const QString& msg);

private:
	struct PendingAudioCommit
	{
		uint32_t loopId = 0;
		bool isInitialLoop = false;
		bool detectTempo = false;
		sample_rate_t sampleRate = 48000;
		double bpmAtRecord = 120.0;
		std::vector<SampleFrame> samples;
	};

	struct PendingMidiCommit
	{
		uint32_t loopId = 0;
		bool isInitialLoop = false;
		bool detectTempo = false;
		double recordedBeats = 4.0;
		double recordedSeconds = 2.0;
		std::vector<MidiLoopNote> notes;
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
	};

	struct LoopSlot
	{
		LoopSlotConfig cfg;
		LoopTransportState state = LoopTransportState::Empty;
		LoopPendingAction pending = LoopPendingAction::None;
		double pendingTriggerBeat = -1.0;

		double phaseBeats = 0.0;
		double prevPhaseBeats = 0.0;
		double audioReadPos = 0.0;
		float gateEnv = 1.0f;

		std::vector<AudioLoopLayer> audioLayers;
		std::vector<MidiLoopLayer> midiLayers;

		// Active RT recording state (pre-allocated off-RT when armed/recording)
		std::vector<SampleFrame> recAudioBuf;
		size_t recAudioWritePos = 0;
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
		std::atomic<int> telState{static_cast<int>(LoopTransportState::Empty)};
		std::atomic<int> telPending{static_cast<int>(LoopPendingAction::None)};
		std::atomic<float> telBeatsUntilPending{0.0f};
		std::atomic<float> telPeak{0.0f};
		std::atomic<int> telLayerCount{0};
		std::atomic<double> telLengthBeats{4.0};
	};

	void refreshActiveFlagLocked() noexcept;
	LoopSlot* findSlotLocked(uint32_t loopId);
	const LoopSlot* findSlotLocked(uint32_t loopId) const;
	double nextQuantizeBoundaryLocked(const LoopSlot& slot, double nowBeat) const noexcept;
	void applyPendingActionRT(LoopSlot& slot, double nowBeat, double bpm, sample_rate_t sr) noexcept;
	void silencePlayingMidiNotesRT(LoopSlot& slot) noexcept;
	void finalizeAudioRecordingRT(LoopSlot& slot, double bpm, sample_rate_t sr) noexcept;
	void finalizeMidiRecordingRT(LoopSlot& slot, double bpm) noexcept;
	QString saveAudioLayerWav(uint32_t loopId, uint32_t layerId, const std::vector<SampleFrame>& samples, sample_rate_t sr) const;
	bool loadAudioLayerWav(const QString& path, std::vector<SampleFrame>& outSamples, sample_rate_t& outSr) const;
	std::vector<SampleFrame> renderFlattenedAudio(const LoopSlot& slot, sample_rate_t& outSr) const;
	void closeOpenPrintSegmentLocked(LoopSlot& slot, double endBeat);

	mutable std::mutex m_mutex;
	std::vector<std::unique_ptr<LoopSlot>> m_slots;
	uint32_t m_nextLoopId = 1;
	uint32_t m_nextLayerId = 1;

	std::atomic<bool> m_active{false};
	std::atomic<bool> m_deckOpen{false};
	std::atomic<bool> m_running{true};
	std::atomic<int> m_quantizeMode{static_cast<int>(LoopQuantizeMode::Bar)};
	std::atomic<int> m_clockMode{static_cast<int>(LoopClockMode::LockedToSong)};
	std::atomic<double> m_masterBeat{0.0};
	std::atomic<double> m_lastBpm{120.0};
	std::atomic<sample_rate_t> m_lastSampleRate{48000};
	std::atomic<bool> m_printingToSong{false};
	std::atomic<bool> m_hasPendingMainEvents{false};

	double m_printStartBeat = 0.0;
	std::vector<PrintSegment> m_printSegments;

	// Pending RT->Main commits (protected by m_commitMutex, pushed only at record-end)
	std::mutex m_commitMutex;
	std::vector<PendingAudioCommit> m_pendingAudioCommits;
	std::vector<PendingMidiCommit> m_pendingMidiCommits;

	// Lock-free rolling MIDI retrospective ring (written on RT/MIDI thread, read on main thread)
	std::array<RetroMidiEvent, kRetroMidiCapacity> m_retroMidiRing{};
	alignas(64) std::atomic<uint64_t> m_retroMidiWrite{0};

	// Pre-allocated RT mix scratch buffer (no heap allocation during normal processAudioBlockRT)
	std::unique_ptr<AudioBuffer> m_rtMixScratch;
};

} // namespace lmms

#endif // OPENLOOPS_LOOP_DECK_H
