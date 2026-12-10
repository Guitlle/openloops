/*
 * MidiFx.h - Stackable RT-safe MIDI FX chain (Scale Lock, Chord & Strum,
 *            Arpeggiator, Probability & Humanize, Note Echo) + Bake-to-MIDI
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

#ifndef OPENLOOPS_MIDI_FX_H
#define OPENLOOPS_MIDI_FX_H

#include <array>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <vector>

#include <QDomDocument>
#include <QDomElement>
#include <QObject>
#include <QString>
#include <QStringList>

#include "LmmsTypes.h"
#include "LockFreeRingQueue.h"
#include "Note.h"
#include "lmms_export.h"

namespace lmms
{

class MidiClip;

enum class MidiFxType : int
{
	ScaleLock = 0,
	ChordStrum = 1,
	Arpeggiator = 2,
	ProbabilityHumanize = 3,
	NoteEcho = 4,
	Count
};

struct LMMS_EXPORT MidiFxDeviceConfig
{
	uint32_t id = 0;
	MidiFxType type = MidiFxType::ScaleLock;
	bool enabled = true;

	// ScaleLock params
	int scaleRoot = 0;         //!< 0=C .. 11=B
	int scaleType = 1;         //!< 0=Major, 1=Minor, 2=HarmonicMinor, 3=Dorian, 4=Phrygian, 5=PhrygianDom, 6=Lydian, 7=Mixolydian, 8=PentMin, 9=PentMaj, 10=Blues, 11=WholeTone
	int scaleMode = 0;         //!< 0=SnapNearest, 1=SnapUp, 2=SnapDown, 3=FilterOut

	// ChordStrum params
	int chordType = 2;         //!< 0=Power5, 1=Major, 2=Minor, 3=Sus2, 4=Sus4, 5=Dim, 6=Aug, 7=Maj7, 8=Min7, 9=Dom7, 10=Min9, 11=Maj9, 12=Octave, 13=Oct5th
	int chordInversion = 0;    //!< 0..3
	int chordOctaves = 1;      //!< 1..3
	float strumMs = 0.0f;      //!< 0..120 ms between chord voices
	int strumDirection = 0;    //!< 0=Up, 1=Down, 2=Alternate
	float velocityRamp = 0.0f; //!< -50..+50% across voices

	// Arpeggiator params
	int arpRate = 3;           //!< 0=1/4, 1=1/8, 2=1/8T, 3=1/16, 4=1/16T, 5=1/32
	int arpDirection = 0;      //!< 0=Up, 1=Down, 2=UpDown, 3=DownUp, 4=Converge, 5=Random, 6=AsPlayed
	int arpOctaves = 1;        //!< 1..4
	float arpGate = 80.0f;     //!< 10..150%
	float arpSwing = 0.0f;     //!< 0..75%
	int arpRatchet = 1;        //!< 1..4 sub-hits per step
	float arpAccent = 15.0f;   //!< 0..100% velocity accent on step 0

	// ProbabilityHumanize params
	float probChance = 100.0f;       //!< 0..100%
	float humanizeVelPct = 15.0f;    //!< 0..60%
	float humanizeTimingMs = 0.0f;   //!< 0..40 ms
	int pitchRandRange = 0;          //!< 0..12 semitones
	float pitchRandChance = 25.0f;   //!< 0..100%
	uint32_t randomSeed = 1337u;

	// NoteEcho params
	int echoDivision = 3;      //!< 0=1/16, 1=1/8T, 2=1/8, 3=3/16 (1/8D), 4=1/4, 5=3/8 (1/4D)
	int echoRepeats = 3;       //!< 1..8
	float echoDecayPct = 68.0f;//!< 20..95%
	int echoPitchShift = 0;    //!< -12..+12 semitones per echo
	int echoPanSpread = 50;    //!< -100..+100 alternating stereo spread
};

struct MidiFxEvent
{
	enum class Type : uint8_t
	{
		NoteOn = 0,
		NoteOff = 1
	};

	Type type = Type::NoteOn;
	int key = 60;
	int volume = DefaultVolume;
	int panning = DefaultPanning;
	f_cnt_t frameOffset = 0;
	f_cnt_t lengthFrames = 0; //!< Non-zero when exact note length is known; 0 = live/indefinite
	uint64_t tag = 0;
	bool isStep = false;
};

struct LMMS_EXPORT MidiFxBakeOptions
{
	double bpm = 120.0;
	double sampleRate = 44100.0;
	tick_t clipLengthTicks = DefaultTicksPerBar;
	tick_t maxTailTicks = DefaultTicksPerBar * 2;
};

/**
 * Stackable, RT-safe MIDI FX chain owned by an InstrumentTrack.
 *
 * Audio-thread contract:
 *  - Zero heap allocations inside processBlock().
 *  - Non-blocking try_to_lock against GUI edits.
 *  - Fixed-capacity pre-allocated event and scheduler arrays.
 */
class LMMS_EXPORT MidiFxChain : public QObject
{
	Q_OBJECT
public:
	static constexpr size_t kMaxDevices = 12;
	static constexpr size_t kMaxEventsPerBlock = 512;
	static constexpr size_t kMaxScheduledEvents = 512;
	static constexpr size_t kMaxTrackedNotes = 128;

	explicit MidiFxChain(QObject* parent = nullptr);
	~MidiFxChain() override = default;

	MidiFxChain(const MidiFxChain&) = delete;
	MidiFxChain& operator=(const MidiFxChain&) = delete;

	// Metadata helpers for UI
	static QString typeName(MidiFxType type);
	static QString typeKey(MidiFxType type);
	static MidiFxType typeFromKey(const QString& key);
	static QStringList scaleNames();
	static QStringList chordNames();
	static QStringList arpRateNames();
	static QStringList arpDirectionNames();
	static QStringList echoDivisionNames();
	static QStringList noteRootNames();

	// Main-thread chain management
	const std::vector<MidiFxDeviceConfig>& devices() const { return m_devices; }
	size_t deviceCount() const { return m_devices.size(); }
	bool isEmpty() const { return m_devices.empty(); }
	bool hasEnabledDevices() const { return m_hasEnabledDevices.load(std::memory_order_acquire); }

	uint32_t addDevice(MidiFxType type);
	uint32_t addDevice(const MidiFxDeviceConfig& config);
	bool removeDevice(size_t index);
	bool moveDevice(size_t fromIndex, size_t toIndex);
	bool setDeviceConfig(size_t index, const MidiFxDeviceConfig& config);
	bool setDeviceEnabled(size_t index, bool enabled);
	void setAllEnabled(bool enabled);
	void clear();

	// Audio-thread & live MIDI input API (RT-safe)
	//! Push a timed sequenced note (with known lengthFrames; schedules NoteOff automatically).
	void pushSequencedNote(
		int key, int volume, int panning, f_cnt_t frameOffset, f_cnt_t lengthFrames, bool isStep = false);
	//! Push live keyboard / PianoView NoteOn or NoteOff from any thread (lock-free).
	void pushLiveMidiEvent(MidiFxEvent::Type type, int key, int volume, int panning, f_cnt_t frameOffset = 0);
	//! Reset all RT state (held arp notes, pending strum/echo schedules) on stop/silence.
	void reset();

	//! Process one audio block of `frames` samples through the entire MIDI FX chain.
	//! Appends resulting NoteOn/NoteOff events into `outEvents` (up to `outCapacity`).
	//! Returns the number of events written.
	size_t processBlock(
		f_cnt_t frames, double bpm, double sampleRate,
		MidiFxEvent* outEvents, size_t outCapacity);

	// Offline deterministic Bake-to-MIDI (uses an isolated copy of the current chain config)
	std::vector<Note> bakeNotes(const NoteVector& sourceNotes, const MidiFxBakeOptions& opts) const;
	std::vector<Note> bakeClip(const MidiClip& clip, double bpm, double sampleRate) const;

	// XML persistence (<midifxchain>)
	void saveSettings(QDomDocument& doc, QDomElement& parent) const;
	void loadSettings(const QDomElement& element);

signals:
	void chainChanged();

private:
	struct ScheduledEvent
	{
		bool active = false;
		int64_t dueFrame = 0;
		MidiFxEvent event;
	};

	struct TrackedMapping
	{
		bool active = false;
		uint64_t inTag = 0;
		int inKey = 0;
		int count = 0;
		std::array<int, 16> outKeys{};
		std::array<uint64_t, 16> outTags{};
	};

	struct HeldArpNote
	{
		bool active = false;
		uint64_t tag = 0;
		int key = 60;
		int volume = DefaultVolume;
		int panning = DefaultPanning;
		uint64_t order = 0;
	};

	struct DeviceRuntime
	{
		MidiFxDeviceConfig config;
		uint64_t rngState = 1337u;
		uint64_t nextOutTag = 1u;
		bool strumFlip = false;

		// ScaleLock / Probability / ChordStrum note-off tracking
		std::array<TrackedMapping, kMaxTrackedNotes> mappings{};

		// Delayed output scheduler (used by ChordStrum, ProbabilityHumanize, NoteEcho, Arpeggiator)
		std::array<ScheduledEvent, kMaxScheduledEvents> scheduled{};

		// Arpeggiator runtime state
		std::array<HeldArpNote, 32> heldNotes{};
		uint64_t heldOrderCounter = 0;
		double arpPhaseFrames = 0.0;
		int arpStepIndex = 0;
		int arpCurrentKey = -1;
		uint64_t arpCurrentTag = 0;

		void resetState();
		bool scheduleEvent(int64_t dueFrame, const MidiFxEvent& ev);
		void cancelScheduledByTag(uint64_t tag);
		int64_t findScheduledFrameByTag(uint64_t tag) const;
		void drainDueEvents(
			int64_t blockStartFrame, f_cnt_t frames,
			MidiFxEvent* outBuf, size_t& outCount, size_t outCap);
		uint32_t nextRand();
		float nextRand01();
	};

	void syncConfigToRt(bool resetRuntime);
	void processDevice(
		DeviceRuntime& dev,
		const MidiFxEvent* inBuf, size_t inCount,
		MidiFxEvent* outBuf, size_t& outCount, size_t outCap,
		int64_t blockStartFrame, f_cnt_t frames, double bpm, double sampleRate);

	void processScaleLock(DeviceRuntime& dev, const MidiFxEvent* inBuf, size_t inCount,
		MidiFxEvent* outBuf, size_t& outCount, size_t outCap);
	void processChordStrum(DeviceRuntime& dev, const MidiFxEvent* inBuf, size_t inCount,
		MidiFxEvent* outBuf, size_t& outCount, size_t outCap,
		int64_t blockStartFrame, f_cnt_t frames, double sampleRate);
	void processArpeggiator(DeviceRuntime& dev, const MidiFxEvent* inBuf, size_t inCount,
		MidiFxEvent* outBuf, size_t& outCount, size_t outCap,
		int64_t blockStartFrame, f_cnt_t frames, double bpm, double sampleRate);
	void processProbabilityHumanize(DeviceRuntime& dev, const MidiFxEvent* inBuf, size_t inCount,
		MidiFxEvent* outBuf, size_t& outCount, size_t outCap,
		int64_t blockStartFrame, f_cnt_t frames, double sampleRate);
	void processNoteEcho(DeviceRuntime& dev, const MidiFxEvent* inBuf, size_t inCount,
		MidiFxEvent* outBuf, size_t& outCount, size_t outCap,
		int64_t blockStartFrame, f_cnt_t frames, double bpm, double sampleRate);

	// Main-thread authoritative device list
	std::vector<MidiFxDeviceConfig> m_devices;
	uint32_t m_nextDeviceId = 1;
	std::atomic<bool> m_hasEnabledDevices{false};

	// Audio-thread runtime state (guarded by try_to_lock on audio thread)
	mutable std::mutex m_rtMutex;
	std::array<DeviceRuntime, kMaxDevices> m_rtDevices{};
	size_t m_rtDeviceCount = 0;
	int64_t m_rtFrameCursor = 0;
	uint64_t m_nextInputTag = 1;
	std::array<uint64_t, NumKeys> m_liveKeyTags{};

	// Input staging for current block (sequenced notes + auto-scheduled NoteOffs + live queue)
	std::array<MidiFxEvent, kMaxEventsPerBlock> m_stagedInput{};
	size_t m_stagedInputCount = 0;
	std::array<ScheduledEvent, kMaxScheduledEvents> m_inputNoteOffs{};
	LockFreeRingQueue<MidiFxEvent, 256> m_liveInputQueue;

	// Ping-pong scratch buffers for zero-allocation multi-device chaining
	std::array<MidiFxEvent, kMaxEventsPerBlock> m_pingBuf{};
	std::array<MidiFxEvent, kMaxEventsPerBlock> m_pongBuf{};
};

} // namespace lmms

#endif // OPENLOOPS_MIDI_FX_H
