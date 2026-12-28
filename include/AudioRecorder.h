/*
 * AudioRecorder.h - Lock-free RT-safe live audio recorder and input monitor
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

#ifndef OPENLOOPS_AUDIO_RECORDER_H
#define OPENLOOPS_AUDIO_RECORDER_H

#include <QColor>
#include <QObject>
#include <QPointer>
#include <QString>

class QDomDocument;
class QDomElement;
class QTimer;

#include <array>
#include <atomic>
#include <cstddef>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include <sndfile.h>

#include "LmmsTypes.h"
#include "SampleFrame.h"
#include "TimePos.h"
#include "lmms_export.h"

namespace lmms
{

class AudioBuffer;
class EffectChain;
class SampleClip;
class SampleTrack;

enum class InputChannelMode : int
{
	Stereo = 0,     // L -> L, R -> R
	MonoLeft = 1,   // L -> L & R
	MonoRight = 2,  // R -> L & R
	MonoSum = 3     // 0.5*(L+R) -> L & R
};

struct RetroBucketMeta
{
	double masterBeat = 0.0;
	int32_t songTick = -1;
	uint8_t fromSong = 0;
};

struct FlowTagSpan
{
	uint32_t clipTag = 0;
	uint32_t stateId = 0;
	QString stateName;
	QColor color;
	uint64_t startRetroFrame = 0;
	uint64_t endRetroFrame = 0;
	tick_t startSongTick = 0;
	tick_t endSongTick = 0;
};

struct RecordingResult
{
	bool ok = false;
	QString wavPath;
	f_cnt_t framesRecorded = 0;
	f_cnt_t droppedFrames = 0;
	sample_rate_t sampleRate = 44100;
	TimePos startPos{0};
	SampleTrack* track = nullptr;
	SampleClip* createdClip = nullptr;
	QString error;
};

class LMMS_EXPORT AudioRecorder : public QObject
{
	Q_OBJECT
public:
	static constexpr size_t kDiskRingCapacity = 262144; // 2^18 frames (~5.46s @ 48 kHz)
	static constexpr size_t kDiskRingMask = kDiskRingCapacity - 1;
	static constexpr size_t kRetroRingCapacity = 67108864; // 2^26 frames (~1398s / 23.3 min @ 48 kHz -> 20+ min default retro)
	static constexpr size_t kRetroRingMask = kRetroRingCapacity - 1;
	static constexpr size_t kRetroPeakBucketFrames = 512;
	static constexpr size_t kRetroPeakCapacity = kRetroRingCapacity / kRetroPeakBucketFrames;
	static constexpr size_t kRetroPeakMask = kRetroPeakCapacity - 1;
	static constexpr size_t kLiveOverviewBuckets = 256;
	static constexpr size_t kMaxFlowTagSpans = 64;

	explicit AudioRecorder(QObject* parent = nullptr);
	~AudioRecorder() override;

	AudioRecorder(const AudioRecorder&) = delete;
	AudioRecorder& operator=(const AudioRecorder&) = delete;

	//! Pre-allocate RT scratch buffers for the configured audio period size (call on main thread).
	void prepareBuffers(f_cnt_t framesPerPeriod);
	//! Create Input FX chain once Engine::audioEngine() & Engine::getSong() are initialized.
	void initInputFxChain();
	//! Release Input FX chain before Engine teardown.
	void shutdownInputFxChain();

	// ---- Configuration (safe from GUI/RPC threads) ----
	void setInputChannelMode(InputChannelMode mode) noexcept;
	InputChannelMode inputChannelMode() const noexcept;

	void setInputGainDb(float db) noexcept;
	float inputGainDb() const noexcept;

	void setInputMuted(bool muted) noexcept;
	bool isInputMuted() const noexcept;

	//! Pre-capture input conditioning (applies to Song Recording, Flow Ribbon, Loop Deck, and live monitoring).
	void setDcOffsetFilterEnabled(bool enabled) noexcept;
	bool isDcOffsetFilterEnabled() const noexcept;
	void setHpfFreqHz(int hz) noexcept; // 0 = Off, 40, 80, 120
	int hpfFreqHz() const noexcept;
	void setPhaseInvertEnabled(bool enabled) noexcept;
	bool isPhaseInvertEnabled() const noexcept;

	//! Direct live input monitoring (routes conditioned + Input FX signal to Master unless an armed track monitors it).
	void setDirectMonitorEnabled(bool enabled) noexcept;
	bool isDirectMonitorEnabled() const noexcept;

	//! Pre-capture Input FX chain (Gate, EQ, Compressor, Amp Sim, CLAP plugins).
	EffectChain* inputFxChain() const noexcept { return m_inputFxChain.get(); }

	//! Project XML persistence for the Mixer IN strip (conditioning, latency offset, monitor, Input FX chain).
	void saveSettings(QDomDocument& doc, QDomElement& parent) const;
	void loadSettings(const QDomElement& elem);
	void resetInputStrip();

	void setCountInBars(int bars) noexcept;
	int countInBars() const noexcept;

	//! Edison-style "On Input" recording trigger: wait until input peak exceeds threshold dBFS before writing frames.
	void setAutoThresholdEnabled(bool enabled) noexcept;
	bool isAutoThresholdEnabled() const noexcept;
	void setAutoThresholdDb(float db) noexcept;
	float autoThresholdDb() const noexcept;

	//! Recording round-trip latency compensation (auto-aligns recorded takes to the beat grid).
	void setLatencyCompEnabled(bool enabled) noexcept;
	bool isLatencyCompEnabled() const noexcept;
	void setLatencyOffsetMs(float ms) noexcept;
	float latencyOffsetMs() const noexcept;
	f_cnt_t effectiveLatencyCompFrames(sample_rate_t sampleRate) const noexcept;

	//! Retrospective Audio Capture ("Always-Listening" rolling buffer for rescuing unrecorded ideas).
	void setRetroCaptureEnabled(bool enabled) noexcept;
	bool isRetroCaptureEnabled() const noexcept;
	double retroAvailableSeconds() const noexcept;
	uint64_t retroWritePos() const noexcept { return m_retroWritePos.load(std::memory_order_acquire); }
	void clearRetroBuffer() noexcept;

	//! Record musical clock metadata for the current audio block (called from RT thread before/during capture).
	void setRetroClockContextRT(double masterBeat, int32_t songTick, bool fromSong) noexcept;
	//! Record an active Song LoopStateClip slice for Flow Ribbon intact-span tagging (wait-free RT).
	void recordFlowTagSliceRT(uint32_t clipTag, uint32_t stateId, tick_t startSongTick, tick_t endSongTick) noexcept;

	//! Query recorded musical timestamp for a specific retrospective ring frame position.
	bool lookupRetroMetaAtFrame(uint64_t retroFrame, RetroBucketMeta& outMeta) const noexcept;
	//! Snapshot of intact Flow Ribbon section spans overlapping [windowStartFrame, windowEndFrame].
	std::vector<FlowTagSpan> snapshotFlowTagSpans(uint64_t windowStartFrame, uint64_t windowEndFrame) const;

	//! Loop-Recording Auto-Take Lanes: automatically split each loop cycle into sequential Take Lanes (1..N).
	void setLoopAutoTakeLanes(bool enabled) noexcept;
	bool isLoopAutoTakeLanes() const noexcept;

	//! Auto Punch-In / Punch-Out: capture audio only inside [punchIn, punchOut) (defaults to Song loop range).
	void setPunchInOutEnabled(bool enabled) noexcept;
	bool isPunchInOutEnabled() const noexcept;
	void setPunchRange(const TimePos& inPos, const TimePos& outPos) noexcept;
	TimePos punchInPos() const noexcept;
	TimePos punchOutPos() const noexcept;
	bool isWaitingForPunchIn() const noexcept;
	bool isPunchActive() const noexcept;

	//! Arm an explicit active punch window for the current recording session (called by Song::playAndRecord).
	void armPunchWindow(tick_t punchInTick, tick_t punchOutTick, bool stopOnPunchOut, tick_t initialPlayheadTick) noexcept;

	//! Dump the last `maxSeconds` from the always-listening rolling input buffer to a WAV clip on targetTrack.
	RecordingResult dumpRetrospectiveCapture(
		SampleTrack* targetTrack,
		double maxSeconds = 20.0,
		const TimePos& startPos = TimePos(0),
		const QString& outputDir = {});

	//! Copy up to `requestedFrames` of recent audio from the rolling retrospective ring buffer into memory
	//! (used by Loop Deck's Commit -2b/-4b/-8b and Flow Ribbon without intermediate disk I/O).
	bool copyRetrospectiveFrames(
		std::vector<SampleFrame>& out,
		f_cnt_t requestedFrames,
		sample_rate_t* outSampleRate = nullptr,
		uint64_t* outEndWritePos = nullptr) const;

	//! Copy an explicit absolute frame range [startRetroFrame, endRetroFrame) from the rolling retro buffer.
	bool copyRetrospectiveRange(
		std::vector<SampleFrame>& out,
		uint64_t startRetroFrame,
		uint64_t endRetroFrame,
		sample_rate_t* outSampleRate = nullptr) const;

	//! Lock-free peak envelope bins over the most recent `windowFrames` of the retrospective ring buffer
	//! for live Flow Ribbon visualization (zero audio-thread stalls).
	bool computeRetrospectivePeaks(
		std::vector<float>& outPeaks,
		size_t numBins,
		f_cnt_t windowFrames,
		sample_rate_t* outSampleRate = nullptr,
		uint64_t* outEndWritePos = nullptr) const;
	//! Lock-free peak envelope bins over an arbitrary [startFrame, endFrame) slice of the retrospective ring
	//! (enables <0.1 ms zooming and panning across 20+ minutes without copying raw PCM).
	bool computeRetrospectivePeaksRange(
		std::vector<float>& outPeaks,
		size_t numBins,
		int64_t startFrame,
		int64_t endFrame) const;

	// ---- Recording lifecycle (call from main/control thread) ----
	bool startRecording(
		SampleTrack* targetTrack,
		const TimePos& startPos,
		sample_rate_t sampleRate,
		const QString& outputDir = {});

	RecordingResult stopRecording(bool createClipOnTrack = true);

	//! Finalize the current take into a WAV clip and immediately start a new take WAV.
	//! When useTakeLanes is true, places each finished take on sequential Take Lanes (1, 2, 3...) for swipe comping.
	RecordingResult splitTake(const TimePos& nextStartPos, bool mutePreviousClip = false, bool useTakeLanes = false);

	//! Drain any lock-free RT transport notifications (loop wrap auto-take split, punch-out auto-stop) on the main thread.
	void processPendingTransportEvents();

	bool isRecording() const noexcept { return m_recording.load(std::memory_order_acquire); }
	bool isInCountIn() const noexcept { return m_recording.load(std::memory_order_acquire) && m_countInRemainingFrames.load(std::memory_order_relaxed) > 0; }
	bool isWaitingForInput() const noexcept { return m_recording.load(std::memory_order_acquire) && !isInCountIn() && !isWaitingForPunchIn() && !m_triggered.load(std::memory_order_relaxed); }
	int countInBeatsRemaining() const noexcept;
	int takeNumber() const noexcept { return m_takeNumber; }
	f_cnt_t framesRecorded() const noexcept { return static_cast<f_cnt_t>(m_framesRecorded.load(std::memory_order_relaxed)); }
	f_cnt_t droppedFrames() const noexcept { return static_cast<f_cnt_t>(m_droppedFrames.load(std::memory_order_relaxed)); }
	double recordedSeconds() const noexcept;
	QString currentWavPath() const { return m_wavPath; }
	SampleTrack* targetTrack() const;

	// ---- Real-time audio thread entry points (wait-free, zero allocations) ----
	void captureBlock(const SampleFrame* src, f_cnt_t frames) noexcept;
	void updateTransportTickRT(tick_t currentTick) noexcept;
	void notifyLoopWrapRT(tick_t loopBeginTick) noexcept;

	// ---- Live input monitor buffer (populated during renderStageNoteSetup before renderStageEffects) ----
	const SampleFrame* monitorBuffer() const noexcept { return m_monitorBuffer.data(); }
	f_cnt_t monitorFrames() const noexcept { return m_monitorFrames.load(std::memory_order_relaxed); }

	// ---- UI Metering (lock-free atomic read/reset) ----
	float inputPeakLeft() const noexcept { return m_inputPeakL.load(std::memory_order_relaxed); }
	float inputPeakRight() const noexcept { return m_inputPeakR.load(std::memory_order_relaxed); }
	void consumeInputPeaks(float& outLeft, float& outRight) noexcept;

	//! Non-destructive smoothed live peaks (safe for multiple meters: Mixer IN strip, Song Editor & Loop Deck pills).
	float livePeakLeft() const noexcept { return m_livePeakL.load(std::memory_order_relaxed); }
	float livePeakRight() const noexcept { return m_livePeakR.load(std::memory_order_relaxed); }

	//! Snapshot of recent live recording peak levels for waveform drawing while recording.
	std::vector<float> liveOverviewSnapshot() const;

signals:
	void recordingStarted(const QString& wavPath);
	void recordingStopped(const QString& wavPath, int framesRecorded);
	void takeAutoSplit(int completedTakeLane, int nextTakeNumber);
	void inputSettingsChanged();

private:
	struct RtFlowTagSpan
	{
		uint32_t clipTag = 0;
		uint32_t stateId = 0;
		uint64_t startRetroFrame = 0;
		uint64_t endRetroFrame = 0;
		tick_t startSongTick = 0;
		tick_t endSongTick = 0;
		bool valid = false;
	};

	void writerThreadLoop();
	void drainRingToDisk(SNDFILE* sf, std::vector<SampleFrame>& chunkBuf);
	static void atomicMaxFloat(std::atomic<float>& target, float value) noexcept;
	void updateHpfCoefficients(int hz, sample_rate_t sr) noexcept;
	bool startRecordingInternal(
		SampleTrack* targetTrack,
		const TimePos& startPos,
		sample_rate_t sampleRate,
		const QString& outputDir,
		const std::vector<SampleFrame>* seedFrames,
		bool isContinuationTake = false);

	// Pre-allocated lock-free SPSC disk streaming ringbuffer
	std::vector<SampleFrame> m_diskRing;
	alignas(64) std::atomic<size_t> m_ringWrite{0};
	alignas(64) std::atomic<size_t> m_ringRead{0};

	// Lazily allocated lock-free rolling retrospective capture buffer + 512-frame peak & clock-meta caches
	mutable std::mutex m_retroAllocMutex;
	std::vector<SampleFrame> m_retroRing;
	std::vector<float> m_retroPeakRing;
	std::vector<RetroBucketMeta> m_retroMetaRing;
	alignas(64) std::atomic<uint64_t> m_retroWritePos{0};
	std::atomic<bool> m_retroReady{false};
	std::atomic<bool> m_retroEnabled{false};

	// RT clock metadata & intact Flow Tag spans (fixed-size, zero RT allocations)
	std::atomic<double> m_rtClockBeat{0.0};
	std::atomic<int32_t> m_rtSongTick{-1};
	std::atomic<uint8_t> m_rtFromSong{0};
	mutable std::mutex m_tagSpanMutex;
	std::array<RtFlowTagSpan, kMaxFlowTagSpans> m_flowTagSpans{};
	size_t m_flowTagWriteIdx = 0;

	// Pre-allocated live monitoring scratch buffer & Input FX chain
	std::vector<SampleFrame> m_monitorBuffer;
	std::atomic<f_cnt_t> m_monitorFrames{0};
	std::unique_ptr<EffectChain> m_inputFxChain;
	std::unique_ptr<AudioBuffer> m_fxScratch;

	// Pre-capture conditioning DSP state (RT thread only)
	float m_dcPrevInL = 0.0f;
	float m_dcPrevInR = 0.0f;
	float m_dcPrevOutL = 0.0f;
	float m_dcPrevOutR = 0.0f;
	float m_hpfZ1L = 0.0f;
	float m_hpfZ2L = 0.0f;
	float m_hpfZ1R = 0.0f;
	float m_hpfZ2R = 0.0f;
	struct HpfCoeffs
	{
		float b0 = 1.0f;
		float b1 = 0.0f;
		float b2 = 0.0f;
		float a1 = 0.0f;
		float a2 = 0.0f;
	};
	std::atomic<uint32_t> m_hpfSeq{0};
	HpfCoeffs m_hpfCoeffs{};
	HpfCoeffs m_rtHpfCoeffs{};
	std::atomic<bool> m_filterResetRequested{false};

	// Atomic RT parameters
	std::atomic<int> m_inputMode{static_cast<int>(InputChannelMode::Stereo)};
	std::atomic<float> m_inputGainDb{0.0f};
	std::atomic<float> m_inputGainLinear{1.0f};
	std::atomic<bool> m_inputMuted{false};
	std::atomic<bool> m_dcFilterEnabled{false};
	std::atomic<int> m_hpfFreqHz{0};
	std::atomic<bool> m_phaseInvertEnabled{false};
	std::atomic<bool> m_directMonitorEnabled{false};
	std::atomic<int> m_countInBars{0};
	std::atomic<bool> m_autoThresholdEnabled{false};
	std::atomic<float> m_autoThresholdDb{-36.0f};
	std::atomic<float> m_autoThresholdLinear{0.0158489f};
	std::atomic<bool> m_latencyCompEnabled{true};
	std::atomic<float> m_latencyOffsetMs{0.0f};
	std::atomic<bool> m_loopAutoTakeLanes{true};
	std::atomic<bool> m_punchInOutEnabled{false};
	std::atomic<int> m_configPunchInTick{-1};
	std::atomic<int> m_configPunchOutTick{-1};

	// Active RT Punch-In/Out & Loop-Split coordination (strictly lock-free)
	std::atomic<bool> m_punchWindowArmed{false};
	std::atomic<bool> m_punchActive{true};
	std::atomic<bool> m_punchHasEntered{false};
	std::atomic<bool> m_stopOnPunchOut{false};
	std::atomic<int> m_activePunchInTick{0};
	std::atomic<int> m_activePunchOutTick{0};
	std::atomic<bool> m_pendingLoopSplit{false};
	std::atomic<int> m_pendingSplitTick{0};
	std::atomic<uint64_t> m_pendingSplitFrame{0};
	std::atomic<bool> m_pendingPunchStop{false};

	// Atomic metering & counters
	std::atomic<float> m_inputPeakL{0.0f};
	std::atomic<float> m_inputPeakR{0.0f};
	std::atomic<float> m_livePeakL{0.0f};
	std::atomic<float> m_livePeakR{0.0f};
	std::atomic<bool> m_recording{false};
	std::atomic<bool> m_triggered{true};
	std::atomic<uint64_t> m_countInRemainingFrames{0};
	std::atomic<uint64_t> m_latencySkipRemainingFrames{0};
	std::atomic<uint64_t> m_framesPerBeat{22050};
	std::atomic<bool> m_writerStopRequested{false};
	std::atomic<uint32_t> m_captureDepth{0};
	std::atomic<uint64_t> m_framesRecorded{0};
	std::atomic<uint64_t> m_droppedFrames{0};

	// Live waveform overview buckets while recording
	std::array<std::atomic<float>, kLiveOverviewBuckets> m_liveBuckets{};
	std::atomic<size_t> m_liveBucketPos{0};
	float m_currentBucketPeak{0.0f};
	uint32_t m_currentBucketFrames{0};

	// Session state (main thread + background writer)
	SNDFILE* m_sndFile = nullptr;
	std::thread m_writerThread;
	QString m_wavPath;
	QString m_outputDir;
	sample_rate_t m_sampleRate = 44100;
	TimePos m_startPos{0};
	int m_takeNumber = 1;
	QPointer<SampleTrack> m_targetTrack;
	QTimer* m_transportPollTimer = nullptr;
};

} // namespace lmms

#endif // OPENLOOPS_AUDIO_RECORDER_H
