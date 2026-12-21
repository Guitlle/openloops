/*
 * MidiFx.h - Stackable RT-safe MIDI FX chain with FoxDot-inspired grammar:
 *            Scale Lock, Chord & Strum (chromatic + diatonic), Arpeggiator,
 *            Probability & Humanize, Note Echo, Stutter, Follow Track,
 *            per-device cycle conditions (Always / Every N Notes / On Bar X of Y),
 *            and deterministic Bake-to-MIDI.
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
#include <QHash>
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
	Stutter = 5,
	Follow = 6,
	Pattern = 7,
	Count
};

enum class MidiFxConditionMode : int
{
	Always = 0,
	EveryNNotes = 1, //!< Trigger on every N-th incoming NoteOn (1-based offset 1..N)
	OnBarOfCycle = 2 //!< Trigger on bar `condOffset` (1-based) of every `condInterval`-bar cycle
};

/**
 * Lock-free cross-track pitch bus enabling FoxDot-style `p2.follow(p1)` without
 * dangling pointers or audio-thread locks.
 */
struct LMMS_EXPORT MidiLivePitchSnapshot
{
	int lastRootKey = -1;
	uint64_t activeMaskLo = 0; //!< MIDI keys 0..63
	uint64_t activeMaskHi = 0; //!< MIDI keys 64..127
};

class LMMS_EXPORT MidiLivePitchBus
{
public:
	static constexpr size_t kSlots = 256;

	static uint32_t allocateTrackUid();
	static void unregisterTrack(uint32_t uid);
	static void publishNoteOn(uint32_t uid, int key);
	static void publishNoteOff(uint32_t uid, int key);
	static void clearTrack(uint32_t uid);
	static MidiLivePitchSnapshot readSnapshot(uint32_t uid);
};

struct LMMS_EXPORT MidiFxDeviceConfig
{
	uint32_t id = 0;
	MidiFxType type = MidiFxType::ScaleLock;
	bool enabled = true;

	// Universal FoxDot-style cycle condition ("When")
	int condMode = 0;          //!< 0=Always, 1=EveryNNotes, 2=OnBarOfCycle
	int condInterval = 4;      //!< 2..16 (every N notes or Y-bar cycle)
	int condOffset = 4;        //!< 1..condInterval (1-based position in cycle)

	// ScaleLock params
	int scaleRoot = 0;         //!< 0=C .. 11=B
	int scaleType = 1;         //!< 0=Major, 1=Minor, 2=HarmonicMinor, 3=Dorian, 4=Phrygian, 5=PhrygianDom, 6=Lydian, 7=Mixolydian, 8=PentMin, 9=PentMaj, 10=Blues, 11=WholeTone
	int scaleMode = 0;         //!< 0=SnapNearest, 1=SnapUp, 2=SnapDown, 3=FilterOut

	// ChordStrum params
	int chordType = 2;         //!< 0..13 chromatic chords, 14=DiatonicTriad, 15=Diatonic7th, 16=DiatonicPower, 17=DiatonicSus4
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
	int echoPitchShift = 0;    //!< -12..+12 semitones (or scale steps if echoDiatonic)
	bool echoDiatonic = false; //!< Step pitch shift in scale degrees (FoxDot .offadd)
	int echoPanSpread = 50;    //!< -100..+100 alternating stereo spread

	// Stutter params (FoxDot .stutter(n, dur, pan))
	int stutterDivision = 2;   //!< 0=1/8, 1=1/16, 2=1/16T, 3=1/32, 4=1/64
	int stutterCount = 4;      //!< 2..8 hits
	float stutterGate = 70.0f; //!< 10..100%
	int stutterPitchStep = 0;  //!< -12..+12 semitones (or scale steps if stutterDiatonic)
	bool stutterDiatonic = false;
	int stutterPanSpread = 70; //!< -100..+100 alternating stereo pan
	float stutterVelRamp = -15.0f; //!< -60..+60% across stutter hits

	// Follow params (FoxDot p2.follow(p1))
	QString followTrackName;   //!< Source InstrumentTrack name to follow
	uint32_t followTrackUid = 0; //!< Resolved runtime UID in MidiLivePitchBus
	int followMode = 0;        //!< 0=FollowRoot (transpose by pitch class), 1=FollowChord (replace with held chord), 2=FollowScale (snap to held pitch classes)
	int followTranspose = 0;   //!< -24..+24 semitones

	// Live Pattern params (FoxDot / Tidal / Strudel mini-notation)
	QString patternNotes = QStringLiteral("0 2 4 <7 5>"); //!< Scale-degree / mini-notation melody expression
	QString patternDur = QStringLiteral("1");             //!< FoxDot-style step duration multipliers
	QString patternOct = QStringLiteral("0");             //!< Per-note octave offsets (-4..+4)
	QString patternVel = QStringLiteral("100");           //!< Per-note velocity (1..200)
	int patternRate = 1;       //!< 0=1/16, 1=1/8, 2=1/8T, 3=1/4, 4=1/32, 5=1 Bar, 6=2 Bars, 7=1/2 Bar
	int patternRoot = 0;       //!< 0=C .. 11=B
	int patternScale = 2;      //!< 0=Upstream Scale Lock, 1..12=Major..WholeTone, 13=Chromatic (12-st)
	int patternBaseOctave = 4; //!< 0..7 (4 = C4 = MIDI 60)
	float patternGate = 80.0f; //!< 10..150%
	float patternSwing = 0.0f; //!< 0..75%
	int patternInputMode = 0;  //!< 0=Auto (Transpose from input), 1=Fixed Root, 2=Layer (Thru)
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
	static constexpr size_t kMaxPatternNodes = 128;
	static constexpr size_t kMaxScalarPatternNodes = 48;
	static constexpr size_t kMaxClipSpansPerBlock = 64;

	struct PatternDiagnostics
	{
		bool valid = true;
		int topSteps = 0;
		int layerCount = 1;
		int cyclePasses = 1;
		QString summary;
		QString error;
	};

	struct PatternLiveStatus
	{
		bool active = false;
		int passIndex = 0;
		int lastKey = -1;
	};

	struct PreviewHit
	{
		float start01 = 0.0f;
		float end01 = 0.0f;
		int midiKey = 60;
		int velocity = 100;
	};

	enum class PatternNodeKind : uint8_t
	{
		Atom = 0,
		Rest = 1,
		Tie = 2,
		Seq = 3,
		Alt = 4,
		Chord = 5,
		Euclid = 6,
		Stack = 7
	};

	struct PatternNode
	{
		PatternNodeKind kind = PatternNodeKind::Rest;
		bool isLiteralMidi = false;
		bool literalHasOctave = false;
		uint8_t repeatCount = 1;
		uint8_t slowDiv = 1;       //!< /N slow divisor (1..16 cycles)
		uint8_t atomVelPct = 100;
		uint8_t probPct = 100;     //!< ? probability (0..100%)
		int8_t octaveShift = 0;    //!< Inline ' (+1) / , (-1) octave offset
		uint8_t euclidPulses = 0;
		uint8_t euclidSteps = 0;
		int8_t euclidRot = 0;
		uint16_t childCount = 0;
		int16_t firstChild = -1;
		int16_t nextSibling = -1;
		uint16_t altStride = 1;
		float value = 0.0f;
		float weight = 1.0f;
	};

	template <size_t MaxNodes>
	struct CompiledPatternTree
	{
		std::array<PatternNode, MaxNodes> nodes{};
		uint16_t nodeCount = 0;
		int16_t rootIdx = -1;
		uint16_t topStepCount = 0;
		uint16_t layerCount = 1;
		uint16_t cyclePasses = 1;
		bool valid = false;
		bool empty = true;
	};

	struct CompiledMidiPattern
	{
		CompiledPatternTree<kMaxPatternNodes> notes;
		CompiledPatternTree<kMaxScalarPatternNodes> dur;
		CompiledPatternTree<kMaxScalarPatternNodes> oct;
		CompiledPatternTree<kMaxScalarPatternNodes> vel;
		bool valid = false;
	};

	//! Pure-POD immutable snapshot owned by a MidiClip in `</>` Live-Code mode (zero QStrings, RT-safe).
	struct ClipCodeSnapshot
	{
		uint64_t revision = 0;
		CompiledMidiPattern compiled{};
		int patternRate = 5;       //!< Default 1 Bar (Cycle)
		int patternRoot = 0;       //!< 0=C .. 11=B
		int patternScale = 2;      //!< 0=Upstream, 1..12=Scales, 13=Chromatic / Drums
		int patternBaseOctave = 4; //!< 0..7 (4=C4, 2=C2 Drums)
		float patternGate = 80.0f;
		float patternSwing = 0.0f;
	};

	explicit MidiFxChain(QObject* parent = nullptr);
	~MidiFxChain() override = default;

	MidiFxChain(const MidiFxChain&) = delete;
	MidiFxChain& operator=(const MidiFxChain&) = delete;

	// Metadata & shared pattern compiler helpers for UI, MidiClip & RPC/CLI
	static QString typeName(MidiFxType type);
	static QString typeKey(MidiFxType type);
	static MidiFxType typeFromKey(const QString& key);
	static QStringList scaleNames();
	static QStringList chordNames();
	static QStringList arpRateNames();
	static QStringList arpDirectionNames();
	static QStringList echoDivisionNames();
	static QStringList stutterDivisionNames();
	static QStringList followModeNames();
	static QStringList patternRateNames();
	static QStringList patternRateShortNames();
	static QStringList patternScaleNames();
	static QStringList patternInputModeNames();
	static QStringList conditionModeNames();
	static QStringList noteRootNames();
	static PatternDiagnostics validatePatternConfig(
		const MidiFxDeviceConfig& cfg,
		const QHash<QString, int>* customMnemonics = nullptr);
	static bool compilePatternForClip(
		const MidiFxDeviceConfig& cfg,
		CompiledMidiPattern& outPat,
		QString* errOut = nullptr,
		const QHash<QString, int>* customMnemonics = nullptr);
	static tick_t computePatternLoopTicks(const CompiledMidiPattern& pat, int rateMode);
	static std::vector<PreviewHit> previewPatternPassHits(
		const MidiFxDeviceConfig& cfg,
		int passIndex = 0,
		const QHash<QString, int>* customMnemonics = nullptr);
	static std::vector<Note> bakeStandaloneCodeConfig(
		const MidiFxDeviceConfig& cfg, tick_t clipLengthTicks, double bpm = 120.0, double sampleRate = 44100.0,
		const QHash<QString, int>* customMnemonics = nullptr);

	// Main-thread chain management
	void recompilePatterns() { syncConfigToRt(false); }
	const std::vector<MidiFxDeviceConfig>& devices() const { return m_devices; }
	size_t deviceCount() const { return m_devices.size(); }
	bool isEmpty() const { return m_devices.empty(); }
	bool hasEnabledDevices() const { return m_hasEnabledDevices.load(std::memory_order_acquire); }
	bool hasEnabledPatternGenerator() const { return m_hasEnabledPatternGen.load(std::memory_order_acquire); }
	bool hasPendingClipCodeWork() const { return m_hasClipCodeWork.load(std::memory_order_acquire); }
	PatternLiveStatus patternLiveStatus(size_t deviceIndex) const;
	PatternLiveStatus clipCodeLiveStatus() const;

	uint32_t addDevice(MidiFxType type);
	uint32_t addDevice(const MidiFxDeviceConfig& config);
	bool removeDevice(size_t index);
	bool moveDevice(size_t fromIndex, size_t toIndex);
	bool setDeviceConfig(size_t index, const MidiFxDeviceConfig& config);
	bool setDeviceEnabled(size_t index, bool enabled);
	void setAllEnabled(bool enabled);
	void clear();

	//! Resolve followTrackName -> followTrackUid on all Follow devices (main thread).
	void resolveFollowTargets();

	// Audio-thread & live MIDI input API (RT-safe)
	//! Push a timed sequenced note (with known lengthFrames; schedules NoteOff automatically).
	void pushSequencedNote(
		int key, int volume, int panning, f_cnt_t frameOffset, f_cnt_t lengthFrames, bool isStep = false);
	//! Push an active clip/pattern tick presence window so Live Pattern MIDI FX devices play during the block/pattern.
	void pushClipTickSpan(
		tick_t clipRelTick, tick_t clipEndTick, f_cnt_t frameOffset, f_cnt_t framesPerTick, uintptr_t clipId = 0);
	//! Push a per-clip `</>` Live-Code tick window (evaluated at Stage 0 before rack MIDI FX devices).
	void pushClipCodeTickSpan(
		const ClipCodeSnapshot* snapshot, tick_t clipRelTick, tick_t clipEndTick,
		f_cnt_t frameOffset, f_cnt_t framesPerTick, uintptr_t clipId = 0);
	//! Push live keyboard / PianoView NoteOn or NoteOff from any thread (lock-free).
	void pushLiveMidiEvent(MidiFxEvent::Type type, int key, int volume, int panning, f_cnt_t frameOffset = 0);
	//! Reset all RT state (held arp notes, pending strum/echo schedules, cycle counters) on stop/silence.
	void reset();

	//! Process one audio block of `frames` samples through the entire MIDI FX chain.
	//! `currentBar` is the 0-based musical bar index used by OnBarOfCycle conditions.
	size_t processBlock(
		f_cnt_t frames, double bpm, double sampleRate,
		MidiFxEvent* outEvents, size_t outCapacity,
		int currentBar = 0);

	// Offline deterministic Bake-to-MIDI (uses an isolated copy of the current chain config)
	std::vector<Note> bakeNotes(const NoteVector& sourceNotes, const MidiFxBakeOptions& opts) const;
	std::vector<Note> bakeClip(const MidiClip& clip, double bpm, double sampleRate) const;

	// XML persistence (<midifxchain>)
	void saveSettings(QDomDocument& doc, QDomElement& parent) const;
	void loadSettings(const QDomElement& element);

signals:
	void chainChanged();

private:
	struct ScaleContext
	{
		bool active = false;
		int root = 0;
		int scaleType = 1; // Default C Minor if diatonic used without upstream ScaleLock
	};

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

	struct ClipTickSpan
	{
		tick_t clipRelTick = 0;
		tick_t clipEndTick = DefaultTicksPerBar;
		f_cnt_t frameOffset = 0;
		f_cnt_t framesPerTick = 1;
		uintptr_t clipId = 0;
	};

	struct ClipCodeTickSpan
	{
		const ClipCodeSnapshot* snapshot = nullptr;
		tick_t clipRelTick = 0;
		tick_t clipEndTick = DefaultTicksPerBar;
		f_cnt_t frameOffset = 0;
		f_cnt_t framesPerTick = 1;
		uintptr_t clipId = 0;
	};

	struct PatternEngine;

	struct DeviceRuntime
	{
		MidiFxDeviceConfig config;
		uint64_t rngState = 1337u;
		uint64_t nextOutTag = 1u;
		uint64_t noteCounter = 0u;
		bool strumFlip = false;

		// ScaleLock / Probability / ChordStrum / Echo / Stutter / Follow note-off tracking
		std::array<TrackedMapping, kMaxTrackedNotes> mappings{};

		// Delayed output scheduler
		std::array<ScheduledEvent, kMaxScheduledEvents> scheduled{};

		// Arpeggiator runtime state
		std::array<HeldArpNote, 32> heldNotes{};
		uint64_t heldOrderCounter = 0;
		double arpPhaseFrames = 0.0;
		int arpStepIndex = 0;
		int arpCurrentKey = -1;
		uint64_t arpCurrentTag = 0;

		// Live Pattern runtime state (100% POD / allocation-free)
		CompiledMidiPattern compiledPattern{};
		int64_t patLoopOffsetTicks = 0;
		tick_t patPrevClipTick = -1;
		uintptr_t patPrevClipId = 0;
		int64_t patLastSpanBlockFrame = -1000000;
		int64_t patCursorPass = 0;
		double patCursorPassStartTick = 0.0;
		uint64_t patCursorNoteOrdinal = 0;
		std::array<uint64_t, 6> patLastOpenTags{};
		uint8_t patLastOpenTagCount = 0;
		int patLastEmittedPass = 0;
		int patLastEmittedKey = -1;
		int64_t patLastActiveBlockFrame = -1000000;
		double patLiveAuditionTick = 0.0;
		bool patLiveAuditionWasHeld = false;

		void resetState();
		bool hasActiveScheduledEvents() const noexcept;
		bool shouldTriggerOnNote(int currentBar);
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
	void recordUndo(const QString& label, std::vector<MidiFxDeviceConfig> before);
	void processDevice(
		DeviceRuntime& dev,
		const MidiFxEvent* inBuf, size_t inCount,
		MidiFxEvent* outBuf, size_t& outCount, size_t outCap,
		int64_t blockStartFrame, f_cnt_t frames, double bpm, double sampleRate,
		int currentBar, ScaleContext& scaleCtx,
		const ClipTickSpan* clipSpans, size_t clipSpanCount);

	void processScaleLock(DeviceRuntime& dev, const MidiFxEvent* inBuf, size_t inCount,
		MidiFxEvent* outBuf, size_t& outCount, size_t outCap,
		int currentBar, ScaleContext& scaleCtx);
	void processChordStrum(DeviceRuntime& dev, const MidiFxEvent* inBuf, size_t inCount,
		MidiFxEvent* outBuf, size_t& outCount, size_t outCap,
		int64_t blockStartFrame, f_cnt_t frames, double sampleRate,
		int currentBar, const ScaleContext& scaleCtx);
	void processArpeggiator(DeviceRuntime& dev, const MidiFxEvent* inBuf, size_t inCount,
		MidiFxEvent* outBuf, size_t& outCount, size_t outCap,
		int64_t blockStartFrame, f_cnt_t frames, double bpm, double sampleRate,
		int currentBar);
	void processProbabilityHumanize(DeviceRuntime& dev, const MidiFxEvent* inBuf, size_t inCount,
		MidiFxEvent* outBuf, size_t& outCount, size_t outCap,
		int64_t blockStartFrame, f_cnt_t frames, double sampleRate,
		int currentBar);
	void processNoteEcho(DeviceRuntime& dev, const MidiFxEvent* inBuf, size_t inCount,
		MidiFxEvent* outBuf, size_t& outCount, size_t outCap,
		int64_t blockStartFrame, f_cnt_t frames, double bpm, double sampleRate,
		int currentBar, const ScaleContext& scaleCtx);
	void processStutter(DeviceRuntime& dev, const MidiFxEvent* inBuf, size_t inCount,
		MidiFxEvent* outBuf, size_t& outCount, size_t outCap,
		int64_t blockStartFrame, f_cnt_t frames, double bpm, double sampleRate,
		int currentBar, const ScaleContext& scaleCtx);
	void processFollow(DeviceRuntime& dev, const MidiFxEvent* inBuf, size_t inCount,
		MidiFxEvent* outBuf, size_t& outCount, size_t outCap,
		int currentBar);
	void processPattern(DeviceRuntime& dev, const MidiFxEvent* inBuf, size_t inCount,
		MidiFxEvent* outBuf, size_t& outCount, size_t outCap,
		int64_t blockStartFrame, f_cnt_t frames, double bpm, double sampleRate,
		int currentBar, ScaleContext& scaleCtx,
		const ClipTickSpan* clipSpans, size_t clipSpanCount);

	// Main-thread authoritative device list
	std::vector<MidiFxDeviceConfig> m_devices;
	uint32_t m_nextDeviceId = 1;
	std::atomic<bool> m_hasEnabledDevices{false};
	std::atomic<bool> m_hasEnabledPatternGen{false};
	std::atomic<bool> m_hasClipCodeWork{false};

	// Audio-thread runtime state (guarded by try_to_lock on audio thread)
	mutable std::mutex m_rtMutex;
	std::array<DeviceRuntime, kMaxDevices> m_rtDevices{};
	size_t m_rtDeviceCount = 0;
	DeviceRuntime m_clipCodeRuntime{};
	uint64_t m_clipCodeLastRevision = 0;
	int64_t m_rtFrameCursor = 0;
	uint64_t m_nextInputTag = 1;
	std::array<uint64_t, NumKeys> m_liveKeyTags{};

	// Input staging for current block (sequenced notes + clip tick spans + auto-scheduled NoteOffs + live queue)
	std::array<MidiFxEvent, kMaxEventsPerBlock> m_stagedInput{};
	size_t m_stagedInputCount = 0;
	std::array<ClipTickSpan, kMaxClipSpansPerBlock> m_stagedClipSpans{};
	size_t m_stagedClipSpanCount = 0;
	std::array<ClipCodeTickSpan, kMaxClipSpansPerBlock> m_stagedClipCodeSpans{};
	size_t m_stagedClipCodeSpanCount = 0;
	std::array<ScheduledEvent, kMaxScheduledEvents> m_inputNoteOffs{};
	LockFreeRingQueue<MidiFxEvent, 256> m_liveInputQueue;

	// Ping-pong scratch buffers for zero-allocation multi-device chaining
	std::array<MidiFxEvent, kMaxEventsPerBlock> m_pingBuf{};
	std::array<MidiFxEvent, kMaxEventsPerBlock> m_pongBuf{};
};

} // namespace lmms

#endif // OPENLOOPS_MIDI_FX_H
