/*
 * AudioRecorder.cpp - Lock-free RT-safe live audio recorder and input monitor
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

#include "AudioRecorder.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QDomDocument>
#include <QDomElement>
#include <QFile>
#include <QPointer>
#include <QRegularExpression>
#include <QThread>
#include <QTimer>
#include <numbers>
#include <sndfile.h>

#include "AudioBuffer.h"
#include "AudioDevice.h"
#include "AudioEngine.h"
#include "AudioTools.h"
#include "ConfigManager.h"
#include "EffectChain.h"
#include "Engine.h"
#include "LoopDeck.h"
#include "LoopStateClip.h"
#include "ProjectJournal.h"
#include "SampleClip.h"
#include "SampleTrack.h"
#include "Song.h"

namespace lmms
{

namespace
{

QString sanitizeRecordingStem(const QString& name)
{
	QString clean = name;
	clean.replace(QRegularExpression(QStringLiteral("[^A-Za-z0-9_\\-]+")), QStringLiteral("_"));
	clean = clean.trimmed();
	while (clean.startsWith('_')) { clean.remove(0, 1); }
	while (clean.endsWith('_')) { clean.chop(1); }
	if (clean.isEmpty()) { clean = QStringLiteral("recording"); }
	return clean.left(48);
}

constexpr uint32_t kFramesPerOverviewBucket = 2048;

} // namespace

AudioRecorder::AudioRecorder(QObject* parent)
	: QObject(parent)
	, m_diskRing(kDiskRingCapacity, SampleFrame{0.0f, 0.0f})
	, m_monitorBuffer(MAXIMUM_BUFFER_SIZE, SampleFrame{0.0f, 0.0f})
{
	for (auto& b : m_liveBuckets)
	{
		b.store(0.0f, std::memory_order_relaxed);
	}
	m_transportPollTimer = new QTimer(this);
	m_transportPollTimer->setInterval(15);
	connect(m_transportPollTimer, &QTimer::timeout, this, &AudioRecorder::processPendingTransportEvents);
}

AudioRecorder::~AudioRecorder()
{
	if (m_transportPollTimer) { m_transportPollTimer->stop(); }
	if (isRecording() || m_writerThread.joinable())
	{
		stopRecording(false);
	}
	shutdownInputFxChain();
}

void AudioRecorder::initInputFxChain()
{
	if (!m_inputFxChain)
	{
		m_inputFxChain = std::make_unique<EffectChain>(nullptr);
	}
}

void AudioRecorder::shutdownInputFxChain()
{
	if (m_inputFxChain)
	{
		if (auto* ae = Engine::audioEngine()) { ae->requestChangeInModel(); }
		m_inputFxChain->clear();
		m_inputFxChain.reset();
		if (auto* ae = Engine::audioEngine()) { ae->doneChangeInModel(); }
	}
}

void AudioRecorder::prepareBuffers(f_cnt_t framesPerPeriod)
{
	if (framesPerPeriod <= 0) { return; }
	if (!m_fxScratch || m_fxScratch->frames() != framesPerPeriod)
	{
		auto nextScratch = std::make_unique<AudioBuffer>(framesPerPeriod, DEFAULT_CHANNELS);
		if (auto* ae = Engine::audioEngine()) { ae->requestChangeInModel(); }
		m_fxScratch = std::move(nextScratch);
		if (auto* ae = Engine::audioEngine()) { ae->doneChangeInModel(); }
	}
	const int hz = m_hpfFreqHz.load(std::memory_order_relaxed);
	if (hz > 0)
	{
		sample_rate_t sr = 44100;
		if (auto* ae = Engine::audioEngine(); ae && ae->inputSampleRate() > 0)
		{
			sr = ae->inputSampleRate();
		}
		updateHpfCoefficients(hz, sr);
	}
}

void AudioRecorder::updateHpfCoefficients(int hz, sample_rate_t sr) noexcept
{
	HpfCoeffs next{};
	if (hz > 0 && sr > 0)
	{
		// 2nd-order Butterworth high-pass biquad (Q = 1 / sqrt(2))
		const double fc = std::clamp(static_cast<double>(hz), 10.0, static_cast<double>(sr) * 0.45);
		const double w0 = 2.0 * std::numbers::pi * fc / static_cast<double>(sr);
		const double cosW0 = std::cos(w0);
		const double sinW0 = std::sin(w0);
		const double alpha = sinW0 / std::numbers::sqrt2;
		const double a0 = 1.0 + alpha;
		next.b0 = static_cast<float>(((1.0 + cosW0) * 0.5) / a0);
		next.b1 = static_cast<float>((-(1.0 + cosW0)) / a0);
		next.b2 = static_cast<float>(((1.0 + cosW0) * 0.5) / a0);
		next.a1 = static_cast<float>((-2.0 * cosW0) / a0);
		next.a2 = static_cast<float>((1.0 - alpha) / a0);
	}

	// Seqlock publish: odd sequence while writing, even + release when complete (zero coefficient tearing)
	const uint32_t seq = m_hpfSeq.load(std::memory_order_relaxed);
	m_hpfSeq.store(seq + 1u, std::memory_order_release);
	std::atomic_thread_fence(std::memory_order_acq_rel);
	m_hpfCoeffs = next;
	std::atomic_thread_fence(std::memory_order_release);
	m_hpfSeq.store(seq + 2u, std::memory_order_release);
}

void AudioRecorder::setInputChannelMode(InputChannelMode mode) noexcept
{
	m_inputMode.store(static_cast<int>(mode), std::memory_order_relaxed);
	emit inputSettingsChanged();
}

InputChannelMode AudioRecorder::inputChannelMode() const noexcept
{
	return static_cast<InputChannelMode>(m_inputMode.load(std::memory_order_relaxed));
}

void AudioRecorder::setInputGainDb(float db) noexcept
{
	const float clamped = std::clamp(db, -60.0f, 24.0f);
	m_inputGainDb.store(clamped, std::memory_order_relaxed);
	const float lin = (clamped <= -59.95f) ? 0.0f : AudioTools::dbToLinear(clamped);
	m_inputGainLinear.store(lin, std::memory_order_relaxed);
	emit inputSettingsChanged();
}

float AudioRecorder::inputGainDb() const noexcept
{
	return m_inputGainDb.load(std::memory_order_relaxed);
}

void AudioRecorder::setInputMuted(bool muted) noexcept
{
	m_inputMuted.store(muted, std::memory_order_relaxed);
	emit inputSettingsChanged();
}

bool AudioRecorder::isInputMuted() const noexcept
{
	return m_inputMuted.load(std::memory_order_relaxed);
}

void AudioRecorder::setDcOffsetFilterEnabled(bool enabled) noexcept
{
	m_dcFilterEnabled.store(enabled, std::memory_order_relaxed);
	emit inputSettingsChanged();
}

bool AudioRecorder::isDcOffsetFilterEnabled() const noexcept
{
	return m_dcFilterEnabled.load(std::memory_order_relaxed);
}

void AudioRecorder::setHpfFreqHz(int hz) noexcept
{
	const int clamped = (hz <= 0) ? 0 : std::clamp(hz, 20, 300);
	sample_rate_t sr = 44100;
	if (auto* ae = Engine::audioEngine(); ae && ae->inputSampleRate() > 0)
	{
		sr = ae->inputSampleRate();
	}
	updateHpfCoefficients(clamped, sr);
	m_hpfFreqHz.store(clamped, std::memory_order_release);
	emit inputSettingsChanged();
}

int AudioRecorder::hpfFreqHz() const noexcept
{
	return m_hpfFreqHz.load(std::memory_order_relaxed);
}

void AudioRecorder::setPhaseInvertEnabled(bool enabled) noexcept
{
	m_phaseInvertEnabled.store(enabled, std::memory_order_relaxed);
	emit inputSettingsChanged();
}

bool AudioRecorder::isPhaseInvertEnabled() const noexcept
{
	return m_phaseInvertEnabled.load(std::memory_order_relaxed);
}

void AudioRecorder::setDirectMonitorEnabled(bool enabled) noexcept
{
	if (enabled)
	{
		if (AudioEngine* ae = Engine::audioEngine())
		{
			if (AudioDevice* dev = ae->audioDev(); dev && !dev->supportsCapture())
			{
				dev->ensureCaptureReady();
			}
		}
	}
	m_directMonitorEnabled.store(enabled, std::memory_order_relaxed);
	emit inputSettingsChanged();
}

bool AudioRecorder::isDirectMonitorEnabled() const noexcept
{
	return m_directMonitorEnabled.load(std::memory_order_relaxed);
}

void AudioRecorder::resetInputStrip()
{
	m_filterResetRequested.store(true, std::memory_order_release);
	setInputChannelMode(InputChannelMode::Stereo);
	setInputGainDb(0.0f);
	setInputMuted(false);
	setDcOffsetFilterEnabled(false);
	setHpfFreqHz(0);
	setPhaseInvertEnabled(false);
	setDirectMonitorEnabled(false);
	setLatencyCompEnabled(true);
	setLatencyOffsetMs(0.0f);
	if (m_inputFxChain)
	{
		m_inputFxChain->clear();
	}
	emit inputSettingsChanged();
}

void AudioRecorder::saveSettings(QDomDocument& doc, QDomElement& parent) const
{
	QDomElement el = doc.createElement(QStringLiteral("audioinput"));
	el.setAttribute(QStringLiteral("mode"), static_cast<int>(inputChannelMode()));
	el.setAttribute(QStringLiteral("gain_db"), static_cast<double>(inputGainDb()));
	el.setAttribute(QStringLiteral("mute"), isInputMuted() ? 1 : 0);
	el.setAttribute(QStringLiteral("dc_filter"), isDcOffsetFilterEnabled() ? 1 : 0);
	el.setAttribute(QStringLiteral("hpf_hz"), hpfFreqHz());
	el.setAttribute(QStringLiteral("phase_invert"), isPhaseInvertEnabled() ? 1 : 0);
	el.setAttribute(QStringLiteral("monitor"), isDirectMonitorEnabled() ? 1 : 0);
	el.setAttribute(QStringLiteral("latency_comp"), isLatencyCompEnabled() ? 1 : 0);
	el.setAttribute(QStringLiteral("latency_offset_ms"), static_cast<double>(latencyOffsetMs()));
	if (m_inputFxChain)
	{
		m_inputFxChain->saveState(doc, el);
	}
	parent.appendChild(el);
}

void AudioRecorder::loadSettings(const QDomElement& elem)
{
	if (elem.isNull()) { return; }
	m_filterResetRequested.store(true, std::memory_order_release);
	const int modeInt = std::clamp(elem.attribute(QStringLiteral("mode"), QStringLiteral("0")).toInt(), 0, 3);
	setInputChannelMode(static_cast<InputChannelMode>(modeInt));
	setInputGainDb(elem.attribute(QStringLiteral("gain_db"), QStringLiteral("0")).toFloat());
	setInputMuted(elem.attribute(QStringLiteral("mute"), QStringLiteral("0")).toInt() != 0);
	setDcOffsetFilterEnabled(elem.attribute(QStringLiteral("dc_filter"), QStringLiteral("0")).toInt() != 0);
	setHpfFreqHz(elem.attribute(QStringLiteral("hpf_hz"), QStringLiteral("0")).toInt());
	setPhaseInvertEnabled(elem.attribute(QStringLiteral("phase_invert"), QStringLiteral("0")).toInt() != 0);
	setDirectMonitorEnabled(elem.attribute(QStringLiteral("monitor"), QStringLiteral("0")).toInt() != 0);
	setLatencyCompEnabled(elem.attribute(QStringLiteral("latency_comp"), QStringLiteral("1")).toInt() != 0);
	setLatencyOffsetMs(elem.attribute(QStringLiteral("latency_offset_ms"), QStringLiteral("0")).toFloat());
	if (m_inputFxChain)
	{
		if (auto* ae = Engine::audioEngine()) { ae->requestChangeInModel(); }
		m_inputFxChain->clear();
		const QDomElement fxEl = elem.firstChildElement(m_inputFxChain->nodeName());
		if (!fxEl.isNull())
		{
			m_inputFxChain->restoreState(fxEl);
		}
		if (auto* ae = Engine::audioEngine()) { ae->doneChangeInModel(); }
	}
	emit inputSettingsChanged();
}

void AudioRecorder::setCountInBars(int bars) noexcept
{
	m_countInBars.store(std::clamp(bars, 0, 4), std::memory_order_relaxed);
}

int AudioRecorder::countInBars() const noexcept
{
	return m_countInBars.load(std::memory_order_relaxed);
}

void AudioRecorder::setAutoThresholdEnabled(bool enabled) noexcept
{
	m_autoThresholdEnabled.store(enabled, std::memory_order_relaxed);
}

bool AudioRecorder::isAutoThresholdEnabled() const noexcept
{
	return m_autoThresholdEnabled.load(std::memory_order_relaxed);
}

void AudioRecorder::setAutoThresholdDb(float db) noexcept
{
	const float clamped = std::clamp(db, -60.0f, -3.0f);
	m_autoThresholdDb.store(clamped, std::memory_order_relaxed);
	m_autoThresholdLinear.store(AudioTools::dbToLinear(clamped), std::memory_order_relaxed);
}

float AudioRecorder::autoThresholdDb() const noexcept
{
	return m_autoThresholdDb.load(std::memory_order_relaxed);
}

void AudioRecorder::setLatencyCompEnabled(bool enabled) noexcept
{
	m_latencyCompEnabled.store(enabled, std::memory_order_relaxed);
	emit inputSettingsChanged();
}

bool AudioRecorder::isLatencyCompEnabled() const noexcept
{
	return m_latencyCompEnabled.load(std::memory_order_relaxed);
}

void AudioRecorder::setLatencyOffsetMs(float ms) noexcept
{
	m_latencyOffsetMs.store(std::clamp(ms, -200.0f, 200.0f), std::memory_order_relaxed);
	emit inputSettingsChanged();
}

float AudioRecorder::latencyOffsetMs() const noexcept
{
	return m_latencyOffsetMs.load(std::memory_order_relaxed);
}

f_cnt_t AudioRecorder::effectiveLatencyCompFrames(sample_rate_t sampleRate) const noexcept
{
	if (!m_latencyCompEnabled.load(std::memory_order_relaxed)) { return 0; }
	const sample_rate_t sr = sampleRate > 0 ? sampleRate : 44100;
	long long hwFrames = 0;
	if (AudioEngine* ae = Engine::audioEngine())
	{
		if (ae->audioDev() && ae->audioDev()->supportsCapture())
		{
			hwFrames = static_cast<long long>(ae->audioDev()->estimatedRoundTripLatencyFrames());
		}
	}
	const long long userFrames = std::llround(
		static_cast<double>(m_latencyOffsetMs.load(std::memory_order_relaxed)) * 0.001 * static_cast<double>(sr));
	return static_cast<f_cnt_t>(std::max<long long>(0LL, hwFrames + userFrames));
}

void AudioRecorder::setRetroCaptureEnabled(bool enabled) noexcept
{
	if (enabled && !m_retroReady.load(std::memory_order_acquire))
	{
		try
		{
			std::lock_guard<std::mutex> lock(m_retroAllocMutex);
			if (!m_retroReady.load(std::memory_order_relaxed))
			{
				m_retroRing.assign(kRetroRingCapacity, SampleFrame{0.0f, 0.0f});
				m_retroPeakRing.assign(kRetroPeakCapacity, 0.0f);
				m_retroMetaRing.assign(kRetroPeakCapacity, RetroBucketMeta{});
				m_retroWritePos.store(0, std::memory_order_release);
				m_retroReady.store(true, std::memory_order_release);
			}
		}
		catch (...)
		{
			m_retroEnabled.store(false, std::memory_order_release);
			return;
		}
	}
	m_retroEnabled.store(enabled, std::memory_order_release);
}

bool AudioRecorder::isRetroCaptureEnabled() const noexcept
{
	return m_retroEnabled.load(std::memory_order_relaxed);
}

double AudioRecorder::retroAvailableSeconds() const noexcept
{
	if (!m_retroReady.load(std::memory_order_acquire)) { return 0.0; }
	const uint64_t written = m_retroWritePos.load(std::memory_order_acquire);
	const uint64_t avail = std::min<uint64_t>(written, static_cast<uint64_t>(kRetroRingCapacity - 16384));
	sample_rate_t sr = m_sampleRate > 0 ? m_sampleRate : 44100;
	if (AudioEngine* ae = Engine::audioEngine(); ae && ae->inputSampleRate() > 0)
	{
		sr = ae->inputSampleRate();
	}
	return static_cast<double>(avail) / static_cast<double>(sr);
}

void AudioRecorder::clearRetroBuffer() noexcept
{
	m_retroWritePos.store(0, std::memory_order_release);
	std::lock_guard<std::mutex> lock(m_tagSpanMutex);
	for (auto& sp : m_flowTagSpans)
	{
		sp = RtFlowTagSpan{};
	}
	m_flowTagWriteIdx = 0;
}

void AudioRecorder::setRetroClockContextRT(double masterBeat, int32_t songTick, bool fromSong) noexcept
{
	m_rtClockBeat.store(masterBeat, std::memory_order_relaxed);
	m_rtSongTick.store(songTick, std::memory_order_relaxed);
	m_rtFromSong.store(fromSong ? 1u : 0u, std::memory_order_relaxed);
}

void AudioRecorder::recordFlowTagSliceRT(
	uint32_t clipTag, uint32_t stateId, tick_t startSongTick, tick_t endSongTick) noexcept
{
	if (clipTag == 0 || stateId == 0 || !m_retroEnabled.load(std::memory_order_acquire)
		|| !m_retroReady.load(std::memory_order_acquire))
	{
		return;
	}
	std::unique_lock<std::mutex> lock(m_tagSpanMutex, std::try_to_lock);
	if (!lock.owns_lock()) { return; }

	const uint64_t curEnd = m_retroWritePos.load(std::memory_order_relaxed);
	const uint64_t periodFrames = static_cast<uint64_t>(std::max<f_cnt_t>(1, m_monitorFrames.load(std::memory_order_relaxed)));
	const uint64_t curStart = (curEnd >= periodFrames) ? (curEnd - periodFrames) : 0u;
	const uint64_t maxGap = std::max<uint64_t>(periodFrames * 4u, 4096u);

	// Extend the most recent span for this clipTag if contiguous (same pass, no loop wrap jump backward)
	for (size_t i = 0; i < kMaxFlowTagSpans; ++i)
	{
		const size_t idx = (m_flowTagWriteIdx + kMaxFlowTagSpans - 1u - i) % kMaxFlowTagSpans;
		RtFlowTagSpan& sp = m_flowTagSpans[idx];
		if (!sp.valid) { continue; }
		if (sp.clipTag == clipTag
			&& sp.stateId == stateId
			&& curStart <= sp.endRetroFrame + maxGap
			&& startSongTick >= sp.endSongTick - 12)
		{
			sp.endRetroFrame = std::max(sp.endRetroFrame, curEnd);
			sp.endSongTick = std::max(sp.endSongTick, endSongTick);
			return;
		}
	}

	// Open a brand-new intact span (handles irregular overlaps and repeated Song loop takes cleanly)
	RtFlowTagSpan& dst = m_flowTagSpans[m_flowTagWriteIdx];
	dst.clipTag = clipTag;
	dst.stateId = stateId;
	dst.startRetroFrame = curStart;
	dst.endRetroFrame = curEnd;
	dst.startSongTick = startSongTick;
	dst.endSongTick = endSongTick;
	dst.valid = true;
	m_flowTagWriteIdx = (m_flowTagWriteIdx + 1u) % kMaxFlowTagSpans;
}

bool AudioRecorder::lookupRetroMetaAtFrame(uint64_t retroFrame, RetroBucketMeta& outMeta) const noexcept
{
	if (!m_retroReady.load(std::memory_order_acquire) || m_retroMetaRing.empty())
	{
		return false;
	}
	const uint64_t w = m_retroWritePos.load(std::memory_order_acquire);
	const uint64_t minValid = (w > static_cast<uint64_t>(kRetroRingCapacity - 16384))
		? (w - static_cast<uint64_t>(kRetroRingCapacity - 16384))
		: 0u;
	if (retroFrame < minValid || retroFrame >= w)
	{
		return false;
	}
	const size_t bucketIdx = static_cast<size_t>((retroFrame / kRetroPeakBucketFrames) & kRetroPeakMask);
	outMeta = m_retroMetaRing[bucketIdx];
	return true;
}

std::vector<FlowTagSpan> AudioRecorder::snapshotFlowTagSpans(uint64_t windowStartFrame, uint64_t windowEndFrame) const
{
	std::vector<FlowTagSpan> out;
	if (windowEndFrame <= windowStartFrame) { return out; }

	std::array<RtFlowTagSpan, kMaxFlowTagSpans> copy{};
	{
		std::lock_guard<std::mutex> lock(m_tagSpanMutex);
		copy = m_flowTagSpans;
	}

	auto* ae = Engine::audioEngine();
	auto* deck = ae ? ae->loopDeck() : nullptr;

	for (const auto& sp : copy)
	{
		if (!sp.valid || sp.endRetroFrame <= sp.startRetroFrame) { continue; }
		if (sp.endRetroFrame <= windowStartFrame || sp.startRetroFrame >= windowEndFrame) { continue; }

		FlowTagSpan res;
		res.clipTag = sp.clipTag;
		res.stateId = sp.stateId;
		res.startRetroFrame = sp.startRetroFrame;
		res.endRetroFrame = sp.endRetroFrame;
		res.startSongTick = sp.startSongTick;
		res.endSongTick = sp.endSongTick;
		res.color = LoopStateClip::defaultColorForState(sp.stateId);
		res.stateName = QStringLiteral("State %1").arg(sp.stateId);
		if (deck)
		{
			const LoopStateSummary sum = deck->describeStateForClip(sp.stateId);
			if (!sum.name.isEmpty()) { res.stateName = sum.name; }
		}
		out.push_back(std::move(res));
	}

	std::sort(out.begin(), out.end(), [](const FlowTagSpan& a, const FlowTagSpan& b) {
		if (a.startRetroFrame != b.startRetroFrame) { return a.startRetroFrame < b.startRetroFrame; }
		return (a.endRetroFrame - a.startRetroFrame) > (b.endRetroFrame - b.startRetroFrame);
	});
	return out;
}

void AudioRecorder::setLoopAutoTakeLanes(bool enabled) noexcept
{
	m_loopAutoTakeLanes.store(enabled, std::memory_order_relaxed);
}

bool AudioRecorder::isLoopAutoTakeLanes() const noexcept
{
	return m_loopAutoTakeLanes.load(std::memory_order_relaxed);
}

void AudioRecorder::setPunchInOutEnabled(bool enabled) noexcept
{
	m_punchInOutEnabled.store(enabled, std::memory_order_relaxed);
}

bool AudioRecorder::isPunchInOutEnabled() const noexcept
{
	return m_punchInOutEnabled.load(std::memory_order_relaxed);
}

void AudioRecorder::setPunchRange(const TimePos& inPos, const TimePos& outPos) noexcept
{
	m_configPunchInTick.store(static_cast<int>(inPos.getTicks()), std::memory_order_relaxed);
	m_configPunchOutTick.store(static_cast<int>(outPos.getTicks()), std::memory_order_relaxed);
}

TimePos AudioRecorder::punchInPos() const noexcept
{
	const int t = m_configPunchInTick.load(std::memory_order_relaxed);
	return t >= 0 ? TimePos(t) : TimePos(-1);
}

TimePos AudioRecorder::punchOutPos() const noexcept
{
	const int t = m_configPunchOutTick.load(std::memory_order_relaxed);
	return t >= 0 ? TimePos(t) : TimePos(-1);
}

bool AudioRecorder::isWaitingForPunchIn() const noexcept
{
	return m_recording.load(std::memory_order_acquire)
		&& m_punchWindowArmed.load(std::memory_order_acquire)
		&& !m_punchActive.load(std::memory_order_acquire);
}

bool AudioRecorder::isPunchActive() const noexcept
{
	return m_recording.load(std::memory_order_acquire)
		&& m_punchWindowArmed.load(std::memory_order_acquire)
		&& m_punchActive.load(std::memory_order_acquire);
}

void AudioRecorder::armPunchWindow(
	tick_t punchInTick, tick_t punchOutTick, bool stopOnPunchOut, tick_t initialPlayheadTick) noexcept
{
	if (punchOutTick <= punchInTick)
	{
		m_punchWindowArmed.store(false, std::memory_order_release);
		m_punchActive.store(true, std::memory_order_release);
		return;
	}
	m_activePunchInTick.store(static_cast<int>(punchInTick), std::memory_order_relaxed);
	m_activePunchOutTick.store(static_cast<int>(punchOutTick), std::memory_order_relaxed);
	m_stopOnPunchOut.store(stopOnPunchOut, std::memory_order_relaxed);
	const bool inside = (initialPlayheadTick >= punchInTick && initialPlayheadTick < punchOutTick);
	m_punchHasEntered.store(inside, std::memory_order_relaxed);
	m_punchActive.store(inside, std::memory_order_release);
	m_punchWindowArmed.store(true, std::memory_order_release);
}

void AudioRecorder::updateTransportTickRT(tick_t currentTick) noexcept
{
	if (!m_recording.load(std::memory_order_acquire)) { return; }
	if (!m_punchWindowArmed.load(std::memory_order_acquire)) { return; }

	const int inTick = m_activePunchInTick.load(std::memory_order_relaxed);
	const int outTick = m_activePunchOutTick.load(std::memory_order_relaxed);
	const int cur = static_cast<int>(currentTick);

	if (cur >= inTick && cur < outTick)
	{
		m_punchHasEntered.store(true, std::memory_order_relaxed);
		m_punchActive.store(true, std::memory_order_release);
	}
	else
	{
		const bool wasInside = m_punchActive.exchange(false, std::memory_order_acq_rel);
		if (cur >= outTick && m_stopOnPunchOut.load(std::memory_order_relaxed)
			&& (wasInside || m_punchHasEntered.load(std::memory_order_relaxed)))
		{
			m_pendingPunchStop.store(true, std::memory_order_release);
		}
	}
}

void AudioRecorder::notifyLoopWrapRT(tick_t loopBeginTick) noexcept
{
	if (!m_recording.load(std::memory_order_acquire)) { return; }
	if (!m_loopAutoTakeLanes.load(std::memory_order_relaxed)) { return; }
	if (m_framesRecorded.load(std::memory_order_relaxed) == 0) { return; }

	// Mark the exact recorded frame boundary so main-thread split carries over zero-drop post-wrap frames to Take N+1
	if (!m_pendingLoopSplit.load(std::memory_order_acquire))
	{
		m_pendingSplitTick.store(static_cast<int>(loopBeginTick), std::memory_order_relaxed);
		m_pendingSplitFrame.store(m_framesRecorded.load(std::memory_order_relaxed), std::memory_order_relaxed);
		m_pendingLoopSplit.store(true, std::memory_order_release);
	}
}

bool AudioRecorder::copyRetrospectiveFrames(
	std::vector<SampleFrame>& out,
	f_cnt_t requestedFrames,
	sample_rate_t* outSampleRate,
	uint64_t* outEndWritePos) const
{
	out.clear();
	if (outEndWritePos) { *outEndWritePos = 0; }
	AudioEngine* ae = Engine::audioEngine();
	const sample_rate_t sr = (ae && ae->inputSampleRate() > 0)
		? ae->inputSampleRate()
		: (m_sampleRate > 0 ? m_sampleRate : 44100);
	if (outSampleRate) { *outSampleRate = sr; }

	if (requestedFrames <= 0 || !m_retroReady.load(std::memory_order_acquire)) { return false; }

	const uint64_t w = m_retroWritePos.load(std::memory_order_acquire);
	const uint64_t maxSafe = static_cast<uint64_t>(kRetroRingCapacity - 16384);
	const uint64_t avail = std::min<uint64_t>(w, maxSafe);
	if (avail == 0) { return false; }

	const uint64_t endPos = w;
	if (outEndWritePos) { *outEndWritePos = endPos; }
	const uint64_t want = std::min<uint64_t>(avail, static_cast<uint64_t>(requestedFrames));
	if (want == 0) { return false; }

	out.resize(static_cast<size_t>(requestedFrames));
	const uint64_t startIdx = endPos - want;
	const size_t padLead = static_cast<size_t>(requestedFrames) - static_cast<size_t>(want);
	for (uint64_t i = 0; i < want; ++i)
	{
		out[padLead + static_cast<size_t>(i)] =
			m_retroRing[static_cast<size_t>((startIdx + i) & kRetroRingMask)];
	}
	return true;
}

bool AudioRecorder::copyRetrospectiveRange(
	std::vector<SampleFrame>& out,
	uint64_t startRetroFrame,
	uint64_t endRetroFrame,
	sample_rate_t* outSampleRate) const
{
	out.clear();
	AudioEngine* ae = Engine::audioEngine();
	const sample_rate_t sr = (ae && ae->inputSampleRate() > 0)
		? ae->inputSampleRate()
		: (m_sampleRate > 0 ? m_sampleRate : 44100);
	if (outSampleRate) { *outSampleRate = sr; }

	if (endRetroFrame <= startRetroFrame || !m_retroReady.load(std::memory_order_acquire))
	{
		return false;
	}

	const uint64_t reqLen = endRetroFrame - startRetroFrame;
	if (reqLen == 0 || reqLen > static_cast<uint64_t>(kRetroRingCapacity))
	{
		return false;
	}

	const uint64_t w = m_retroWritePos.load(std::memory_order_acquire);
	const uint64_t maxSafe = static_cast<uint64_t>(kRetroRingCapacity - 16384);
	const uint64_t minValid = (w > maxSafe) ? (w - maxSafe) : 0u;

	// Audio played on the beat arrives in m_retroRing +latencyShift frames later due to
	// output + input round-trip latency, so read [start + L, end + L) to align it back to beat 1.
	const uint64_t latencyShift = static_cast<uint64_t>(effectiveLatencyCompFrames(sr));
	const uint64_t adjStart = startRetroFrame + latencyShift;
	const uint64_t adjEnd = endRetroFrame + latencyShift;
	if (adjEnd <= minValid || adjStart >= w)
	{
		return false;
	}

	const uint64_t clampedStart = std::max(adjStart, minValid);
	const uint64_t clampedEnd = std::min(adjEnd, w);
	if (clampedEnd <= clampedStart)
	{
		return false;
	}

	out.assign(static_cast<size_t>(reqLen), SampleFrame{0.0f, 0.0f});
	const size_t dstOffset = static_cast<size_t>(clampedStart - adjStart);
	const uint64_t want = clampedEnd - clampedStart;
	for (uint64_t i = 0; i < want; ++i)
	{
		out[dstOffset + static_cast<size_t>(i)] =
			m_retroRing[static_cast<size_t>((clampedStart + i) & kRetroRingMask)];
	}
	return true;
}

bool AudioRecorder::computeRetrospectivePeaks(
	std::vector<float>& outPeaks,
	size_t numBins,
	f_cnt_t windowFrames,
	sample_rate_t* outSampleRate,
	uint64_t* outEndWritePos) const
{
	outPeaks.assign(numBins, 0.0f);
	AudioEngine* ae = Engine::audioEngine();
	const sample_rate_t sr = (ae && ae->inputSampleRate() > 0)
		? ae->inputSampleRate()
		: (m_sampleRate > 0 ? m_sampleRate : 44100);
	if (outSampleRate) { *outSampleRate = sr; }

	if (!m_retroReady.load(std::memory_order_acquire))
	{
		if (outEndWritePos) { *outEndWritePos = 0; }
		return false;
	}

	const uint64_t w = m_retroWritePos.load(std::memory_order_acquire);
	if (numBins == 0 || windowFrames <= 0)
	{
		if (outEndWritePos) { *outEndWritePos = w; }
		return false;
	}

	const uint64_t maxSafe = static_cast<uint64_t>(kRetroRingCapacity - 16384);
	const uint64_t avail = std::min<uint64_t>(w, maxSafe);
	if (avail == 0)
	{
		if (outEndWritePos) { *outEndWritePos = w; }
		return false;
	}

	const uint64_t endPos = w;
	if (outEndWritePos) { *outEndWritePos = endPos; }
	const uint64_t winU = static_cast<uint64_t>(windowFrames);
	const uint64_t want = std::min<uint64_t>(avail, winU);
	if (want == 0) { return false; }

	const uint64_t startIdx = endPos - want;
	const uint64_t padLead = winU - want;
	const double framesPerBin = static_cast<double>(winU) / static_cast<double>(numBins);
	const bool usePeakCache = (framesPerBin >= static_cast<double>(kRetroPeakBucketFrames));
	const uint64_t stride = std::max<uint64_t>(1u, static_cast<uint64_t>(framesPerBin / 64.0));

	for (size_t b = 0; b < numBins; ++b)
	{
		const uint64_t binStart = static_cast<uint64_t>(static_cast<double>(b) * framesPerBin);
		const uint64_t binEnd = std::min<uint64_t>(
			winU, static_cast<uint64_t>(static_cast<double>(b + 1) * framesPerBin));
		if (binEnd <= padLead || binEnd <= binStart) { continue; }

		const uint64_t s0 = (binStart > padLead) ? (binStart - padLead) : 0u;
		const uint64_t s1 = std::min<uint64_t>(want, binEnd - padLead);
		float peak = 0.0f;
		if (usePeakCache)
		{
			const uint64_t b0 = (startIdx + s0) / kRetroPeakBucketFrames;
			const uint64_t b1 = (startIdx + s1 - 1u) / kRetroPeakBucketFrames;
			for (uint64_t kb = b0; kb <= b1; ++kb)
			{
				peak = std::max(peak, m_retroPeakRing[static_cast<size_t>(kb & kRetroPeakMask)]);
			}
		}
		else
		{
			for (uint64_t i = s0; i < s1; i += stride)
			{
				const SampleFrame& sf = m_retroRing[static_cast<size_t>((startIdx + i) & kRetroRingMask)];
				peak = std::max(peak, std::max(std::abs(sf[0]), std::abs(sf[1])));
			}
		}
		outPeaks[b] = std::min(1.0f, peak);
	}
	return true;
}

bool AudioRecorder::computeRetrospectivePeaksRange(
	std::vector<float>& outPeaks,
	size_t numBins,
	int64_t startFrame,
	int64_t endFrame) const
{
	outPeaks.assign(numBins, 0.0f);
	if (!m_retroReady.load(std::memory_order_acquire) || numBins == 0 || endFrame <= startFrame)
	{
		return false;
	}

	const uint64_t w = m_retroWritePos.load(std::memory_order_acquire);
	const uint64_t maxSafe = static_cast<uint64_t>(kRetroRingCapacity - 16384);
	const uint64_t avail = std::min<uint64_t>(w, maxSafe);
	if (avail == 0)
	{
		return false;
	}

	const int64_t ringEarliest = static_cast<int64_t>(w - avail);
	const int64_t ringLatest = static_cast<int64_t>(w);
	const double span = static_cast<double>(endFrame - startFrame);
	const double framesPerBin = span / static_cast<double>(numBins);
	const bool usePeakCache = (framesPerBin >= static_cast<double>(kRetroPeakBucketFrames));
	const int64_t stride = std::max<int64_t>(1, static_cast<int64_t>(framesPerBin / 64.0));

	for (size_t b = 0; b < numBins; ++b)
	{
		const int64_t bStart = startFrame + static_cast<int64_t>(static_cast<double>(b) * framesPerBin);
		const int64_t bEnd = startFrame + static_cast<int64_t>(static_cast<double>(b + 1) * framesPerBin);
		const int64_t s0 = std::max(bStart, ringEarliest);
		const int64_t s1 = std::min(bEnd, ringLatest);
		if (s1 <= s0) { continue; }

		float peak = 0.0f;
		if (usePeakCache)
		{
			const uint64_t k0 = static_cast<uint64_t>(s0) / kRetroPeakBucketFrames;
			const uint64_t k1 = static_cast<uint64_t>(s1 - 1) / kRetroPeakBucketFrames;
			for (uint64_t kb = k0; kb <= k1; ++kb)
			{
				peak = std::max(peak, m_retroPeakRing[static_cast<size_t>(kb & kRetroPeakMask)]);
			}
		}
		else
		{
			for (int64_t f = s0; f < s1; f += stride)
			{
				const SampleFrame& sf = m_retroRing[static_cast<size_t>(static_cast<uint64_t>(f) & kRetroRingMask)];
				peak = std::max(peak, std::max(std::abs(sf[0]), std::abs(sf[1])));
			}
		}
		outPeaks[b] = std::min(1.0f, peak);
	}
	return true;
}

RecordingResult AudioRecorder::dumpRetrospectiveCapture(
	SampleTrack* targetTrack,
	double maxSeconds,
	const TimePos& startPos,
	const QString& outputDir)
{
	RecordingResult res;
	AudioEngine* ae = Engine::audioEngine();
	const sample_rate_t sr = (ae && ae->inputSampleRate() > 0) ? ae->inputSampleRate() : (m_sampleRate > 0 ? m_sampleRate : 44100);
	res.sampleRate = sr;
	res.startPos = startPos;

	if (!m_retroReady.load(std::memory_order_acquire))
	{
		res.ok = false;
		res.error = QStringLiteral("Retrospective audio buffer is not enabled");
		return res;
	}

	// Copy from the rolling ringbuffer immediately before any disk/UI I/O so RT capture cannot lap our read window
	const uint64_t w = m_retroWritePos.load(std::memory_order_acquire);
	const uint64_t maxSafe = static_cast<uint64_t>(kRetroRingCapacity - 16384);
	const uint64_t avail = std::min<uint64_t>(w, maxSafe);
	const double clampedSec = std::clamp(maxSeconds, 0.05, 300.0);
	const uint64_t want = std::min<uint64_t>(avail, static_cast<uint64_t>(std::llround(clampedSec * static_cast<double>(sr))));

	if (want == 0)
	{
		res.ok = false;
		res.error = QStringLiteral("Retrospective audio buffer is empty");
		return res;
	}

	std::vector<SampleFrame> snapshot(static_cast<size_t>(want));
	const uint64_t startIdx = w - want;
	for (uint64_t i = 0; i < want; ++i)
	{
		snapshot[static_cast<size_t>(i)] = m_retroRing[static_cast<size_t>((startIdx + i) & kRetroRingMask)];
	}

	QString dir = outputDir;
	if (dir.isEmpty())
	{
		dir = ConfigManager::inst()->workingDir() + QStringLiteral("/recordings");
	}
	if (!QDir().mkpath(dir))
	{
		res.ok = false;
		res.error = QStringLiteral("Failed to create recordings directory");
		return res;
	}

	SampleTrack* track = targetTrack;
	if (!track)
	{
		if (Song* song = Engine::getSong())
		{
			track = dynamic_cast<SampleTrack*>(Track::create(Track::Type::Sample, song));
			if (track) { track->setName(QStringLiteral("Audio Capture")); }
		}
	}
	res.track = track;

	const QString stem = track ? sanitizeRecordingStem(track->name()) : QStringLiteral("retro_capture");
	const qint64 stamp = QDateTime::currentMSecsSinceEpoch();
	const QString wavPath = QDir(dir).filePath(QStringLiteral("%1_retro_%2.wav").arg(stem).arg(stamp));

	SF_INFO sfInfo{};
	sfInfo.samplerate = sr;
	sfInfo.channels = 2;
	sfInfo.format = SF_FORMAT_WAV | SF_FORMAT_FLOAT;
	const QByteArray encoded = QFile::encodeName(wavPath);
	SNDFILE* sf = sf_open(encoded.constData(), SFM_WRITE, &sfInfo);
	if (!sf)
	{
		res.ok = false;
		res.error = QStringLiteral("Failed to open retrospective WAV for writing");
		return res;
	}
	sf_writef_float(sf, reinterpret_cast<const float*>(snapshot.data()), static_cast<sf_count_t>(want));
	sf_write_sync(sf);
	sf_close(sf);

	if (track)
	{
		if (auto* clip = dynamic_cast<SampleClip*>(track->createClip(startPos)))
		{
			clip->setSampleFile(wavPath);
			clip->setDeclickMode(DeclickMode::Transient);
			res.createdClip = clip;
			if (Song* song = Engine::getSong()) { song->setModified(); }
		}
	}

	res.ok = true;
	res.wavPath = wavPath;
	res.framesRecorded = static_cast<f_cnt_t>(want);
	return res;
}

int AudioRecorder::countInBeatsRemaining() const noexcept
{
	if (!isRecording()) { return 0; }
	const uint64_t rem = m_countInRemainingFrames.load(std::memory_order_relaxed);
	if (rem == 0) { return 0; }
	const uint64_t fpb = std::max<uint64_t>(1, m_framesPerBeat.load(std::memory_order_relaxed));
	return static_cast<int>((rem + fpb - 1) / fpb);
}

double AudioRecorder::recordedSeconds() const noexcept
{
	if (m_sampleRate <= 0) { return 0.0; }
	return static_cast<double>(m_framesRecorded.load(std::memory_order_relaxed))
		/ static_cast<double>(m_sampleRate);
}

SampleTrack* AudioRecorder::targetTrack() const
{
	return m_targetTrack.data();
}

void AudioRecorder::atomicMaxFloat(std::atomic<float>& target, float value) noexcept
{
	float current = target.load(std::memory_order_relaxed);
	while (value > current
		&& !target.compare_exchange_weak(current, value, std::memory_order_relaxed, std::memory_order_relaxed))
	{
	}
}

void AudioRecorder::consumeInputPeaks(float& outLeft, float& outRight) noexcept
{
	outLeft = m_inputPeakL.exchange(0.0f, std::memory_order_relaxed);
	outRight = m_inputPeakR.exchange(0.0f, std::memory_order_relaxed);
}

std::vector<float> AudioRecorder::liveOverviewSnapshot() const
{
	const size_t total = m_liveBucketPos.load(std::memory_order_acquire);
	const size_t count = std::min(total, kLiveOverviewBuckets);
	std::vector<float> out(count, 0.0f);
	const size_t start = (total > kLiveOverviewBuckets) ? (total - kLiveOverviewBuckets) : 0;
	for (size_t i = 0; i < count; ++i)
	{
		out[i] = m_liveBuckets[(start + i) % kLiveOverviewBuckets].load(std::memory_order_relaxed);
	}
	return out;
}

bool AudioRecorder::startRecording(
	SampleTrack* targetTrack,
	const TimePos& startPos,
	sample_rate_t sampleRate,
	const QString& outputDir)
{
	return startRecordingInternal(targetTrack, startPos, sampleRate, outputDir, nullptr);
}

bool AudioRecorder::startRecordingInternal(
	SampleTrack* targetTrack,
	const TimePos& startPos,
	sample_rate_t sampleRate,
	const QString& outputDir,
	const std::vector<SampleFrame>* seedFrames,
	bool isContinuationTake)
{
	if (isRecording()) { return false; }
	if (m_writerThread.joinable()) { m_writerThread.join(); }

	if (AudioEngine* ae = Engine::audioEngine())
	{
		if (AudioDevice* dev = ae->audioDev(); dev && !dev->supportsCapture())
		{
			dev->ensureCaptureReady();
		}
	}

	QString dir = outputDir;
	if (dir.isEmpty())
	{
		dir = ConfigManager::inst()->workingDir() + QStringLiteral("/recordings");
	}
	if (!QDir().mkpath(dir))
	{
		return false;
	}

	const QString stem = targetTrack ? sanitizeRecordingStem(targetTrack->name()) : QStringLiteral("audio_take");
	const qint64 stamp = QDateTime::currentMSecsSinceEpoch();
	const QString wavPath = QDir(dir).filePath(
		QStringLiteral("%1_t%2_%3.wav").arg(stem).arg(m_takeNumber).arg(stamp));

	const sample_rate_t sr = sampleRate > 0 ? sampleRate : 44100;
	SF_INFO sfInfo{};
	sfInfo.samplerate = sr;
	sfInfo.channels = 2;
	sfInfo.format = SF_FORMAT_WAV | SF_FORMAT_FLOAT;

	const QByteArray encoded = QFile::encodeName(wavPath);
	SNDFILE* sf = sf_open(encoded.constData(), SFM_WRITE, &sfInfo);
	if (!sf)
	{
		return false;
	}

	uint64_t initialFrames = 0;
	if (seedFrames && !seedFrames->empty())
	{
		sf_writef_float(sf, reinterpret_cast<const float*>(seedFrames->data()), static_cast<sf_count_t>(seedFrames->size()));
		initialFrames = static_cast<uint64_t>(seedFrames->size());
	}

	m_sndFile = sf;
	m_wavPath = wavPath;
	m_outputDir = dir;
	m_sampleRate = sr;
	m_startPos = startPos;
	m_targetTrack = targetTrack;

	// Compute sample-exact count-in pre-roll duration from project tempo & time signature
	const int ciBars = isContinuationTake ? 0 : m_countInBars.load(std::memory_order_relaxed);
	double bpm = 120.0;
	int num = 4;
	int den = 4;
	if (Song* song = Engine::getSong())
	{
		bpm = std::max(20.0, static_cast<double>(song->getTempo()));
		num = std::max(1, song->getTimeSigModel().getNumerator());
		den = std::max(1, song->getTimeSigModel().getDenominator());
	}
	const double beatsPerBar = static_cast<double>(num) * (4.0 / static_cast<double>(den));
	const double framesPerBeat = static_cast<double>(sr) * (60.0 / bpm);
	m_framesPerBeat.store(static_cast<uint64_t>(std::max<long long>(1LL, std::llround(framesPerBeat))), std::memory_order_relaxed);
	const uint64_t ciFrames = (ciBars > 0)
		? static_cast<uint64_t>(std::llround(static_cast<double>(ciBars) * beatsPerBar * framesPerBeat))
		: 0;
	m_countInRemainingFrames.store(ciFrames, std::memory_order_relaxed);

	const bool autoThresh = m_autoThresholdEnabled.load(std::memory_order_relaxed);
	m_triggered.store(!autoThresh || initialFrames > 0 || isContinuationTake, std::memory_order_relaxed);
	const uint64_t latSkip = (autoThresh || initialFrames > 0 || isContinuationTake)
		? 0ULL
		: static_cast<uint64_t>(effectiveLatencyCompFrames(sr));
	m_latencySkipRemainingFrames.store(latSkip, std::memory_order_relaxed);

	m_punchWindowArmed.store(false, std::memory_order_relaxed);
	m_punchActive.store(true, std::memory_order_relaxed);
	m_punchHasEntered.store(false, std::memory_order_relaxed);
	m_stopOnPunchOut.store(false, std::memory_order_relaxed);
	m_pendingLoopSplit.store(false, std::memory_order_relaxed);
	m_pendingPunchStop.store(false, std::memory_order_relaxed);

	m_ringWrite.store(0, std::memory_order_relaxed);
	m_ringRead.store(0, std::memory_order_relaxed);
	m_framesRecorded.store(initialFrames, std::memory_order_relaxed);
	m_droppedFrames.store(0, std::memory_order_relaxed);
	m_liveBucketPos.store(0, std::memory_order_relaxed);
	m_currentBucketPeak = 0.0f;
	m_currentBucketFrames = 0;
	for (auto& b : m_liveBuckets)
	{
		b.store(0.0f, std::memory_order_relaxed);
	}

	m_writerStopRequested.store(false, std::memory_order_release);
	m_writerThread = std::thread(&AudioRecorder::writerThreadLoop, this);
	m_recording.store(true, std::memory_order_release);

	if (m_transportPollTimer && QCoreApplication::instance() && QThread::currentThread() == this->thread())
	{
		m_transportPollTimer->start();
	}

	emit recordingStarted(m_wavPath);
	return true;
}

void AudioRecorder::processPendingTransportEvents()
{
	if (!isRecording()) { return; }

	// 1. Auto Punch-Out completion: finalize clip cleanly and clear Song recording indicator (allowing post-roll playback)
	if (m_pendingPunchStop.exchange(false, std::memory_order_acq_rel))
	{
		stopRecording(true);
		if (Song* song = Engine::getSong())
		{
			song->clearRecordingFlag();
		}
		return;
	}

	// 2. Loop-Record Auto-Take Lanes: split take seamlessly at the exact RT loop-wrap frame boundary
	if (m_pendingLoopSplit.exchange(false, std::memory_order_acq_rel))
	{
		const TimePos nextPos(m_pendingSplitTick.load(std::memory_order_relaxed));
		const uint64_t splitFrame = m_pendingSplitFrame.load(std::memory_order_relaxed);

		// Snapshot punch window state so looped punch-recording stays armed across takes
		const bool keepPunch = m_punchWindowArmed.load(std::memory_order_relaxed);
		const int pIn = m_activePunchInTick.load(std::memory_order_relaxed);
		const int pOut = m_activePunchOutTick.load(std::memory_order_relaxed);
		const bool stopOut = m_stopOnPunchOut.load(std::memory_order_relaxed);

		SampleTrack* track = m_targetTrack.data();
		const sample_rate_t sr = m_sampleRate;
		const QString dir = m_outputDir;

		// Stop current take WITHOUT creating clip yet so we can slice any post-wrap carryover frames cleanly
		RecordingResult prev = stopRecording(false);
		std::vector<SampleFrame> carryover;

		if (prev.ok && !prev.wavPath.isEmpty())
		{
			if (splitFrame > 0 && static_cast<uint64_t>(prev.framesRecorded) > splitFrame)
			{
				if (auto fullBuf = SampleBuffer::fromFile(prev.wavPath); fullBuf && fullBuf->size() > splitFrame)
				{
					const size_t total = fullBuf->size();
					const size_t cut = static_cast<size_t>(splitFrame);
					carryover.assign(fullBuf->data() + cut, fullBuf->data() + total);
					auto trimmedTake = AudioTools::crop(*fullBuf, 0, static_cast<f_cnt_t>(cut));
					AudioTools::writeWavFile(*trimmedTake, prev.wavPath);
					prev.framesRecorded = static_cast<f_cnt_t>(cut);
				}
			}

			int assignedLane = 1;
			if (track)
			{
				const int nextLane = track->numTakeLanes() + 1;
				assignedLane = nextLane;
				if (auto* clip = dynamic_cast<SampleClip*>(track->createClip(prev.startPos)))
				{
					clip->setSampleFile(prev.wavPath);
					clip->setDeclickMode(DeclickMode::Transient);
					clip->setTakeLane(nextLane);
					track->setTakeLanesExpanded(true);
					if (Song* song = Engine::getSong()) { song->setModified(); }
				}
			}

			++m_takeNumber;
			startRecordingInternal(track, nextPos, sr, dir, carryover.empty() ? nullptr : &carryover, true);

			if (keepPunch)
			{
				armPunchWindow(pIn, pOut, stopOut, nextPos.getTicks());
			}
			emit takeAutoSplit(assignedLane, m_takeNumber);
		}
	}
}

RecordingResult AudioRecorder::splitTake(const TimePos& nextStartPos, bool mutePreviousClip, bool useTakeLanes)
{
	if (!isRecording())
	{
		RecordingResult err;
		err.ok = false;
		err.error = QStringLiteral("Recorder is not active");
		return err;
	}

	SampleTrack* track = m_targetTrack.data();
	const sample_rate_t sr = m_sampleRate;
	const QString dir = m_outputDir;

	RecordingResult prev = stopRecording(true);
	if (prev.createdClip)
	{
		if (useTakeLanes && track)
		{
			if (prev.createdClip->takeLane() == 0)
			{
				const int nextLane = track->numTakeLanes() + 1;
				prev.createdClip->setTakeLane(nextLane);
			}
			track->setTakeLanesExpanded(true);
		}
		else if (mutePreviousClip)
		{
			prev.createdClip->setMuted(true);
		}
	}

	++m_takeNumber;
	// Start next take immediately without re-triggering count-in or latency skip
	startRecordingInternal(track, nextStartPos, sr, dir, nullptr, true);
	return prev;
}

RecordingResult AudioRecorder::stopRecording(bool createClipOnTrack)
{
	if (m_transportPollTimer && QCoreApplication::instance() && QThread::currentThread() == this->thread())
	{
		m_transportPollTimer->stop();
	}

	RecordingResult res;
	res.wavPath = m_wavPath;
	res.sampleRate = m_sampleRate;
	res.startPos = m_startPos;
	res.track = m_targetTrack.data();

	const bool wasRecording = m_recording.exchange(false, std::memory_order_acq_rel);
	m_punchWindowArmed.store(false, std::memory_order_release);
	m_punchActive.store(true, std::memory_order_release);
	m_pendingLoopSplit.store(false, std::memory_order_release);
	m_pendingPunchStop.store(false, std::memory_order_release);

	// Wait briefly for any in-flight RT captureBlock() to finish pushing to the SPSC ring before draining
	for (int spin = 0; spin < 200 && m_captureDepth.load(std::memory_order_acquire) > 0; ++spin)
	{
		std::this_thread::yield();
		if (spin > 32) { std::this_thread::sleep_for(std::chrono::microseconds(100)); }
	}
	m_writerStopRequested.store(true, std::memory_order_release);

	if (m_writerThread.joinable())
	{
		m_writerThread.join();
	}

	if (m_sndFile)
	{
		sf_write_sync(m_sndFile);
		sf_close(m_sndFile);
		m_sndFile = nullptr;
	}

	res.framesRecorded = static_cast<f_cnt_t>(m_framesRecorded.load(std::memory_order_acquire));
	res.droppedFrames = static_cast<f_cnt_t>(m_droppedFrames.load(std::memory_order_acquire));

	if (!wasRecording && res.framesRecorded == 0)
	{
		res.ok = false;
		res.error = QStringLiteral("Recorder was not active");
		return res;
	}

	if (res.framesRecorded <= 0)
	{
		// Remove empty recording file
		if (!res.wavPath.isEmpty())
		{
			QFile::remove(res.wavPath);
		}
		res.ok = false;
		res.error = QStringLiteral("No audio frames were recorded");
		emit recordingStopped(QString{}, 0);
		return res;
	}

	if (createClipOnTrack && m_targetTrack)
	{
		const int existingTakeLanes = m_targetTrack->numTakeLanes();
		auto* clip = dynamic_cast<SampleClip*>(m_targetTrack->createClip(m_startPos));
		if (clip)
		{
			clip->setSampleFile(res.wavPath);
			clip->setDeclickMode(DeclickMode::Transient);
			int assignedTakeLane = 0;
			// If this track already uses Take Lanes (multi-take recording), preserve the final take on the next Take Lane
			if (existingTakeLanes > 0)
			{
				assignedTakeLane = existingTakeLanes + 1;
				clip->setTakeLane(assignedTakeLane);
				m_targetTrack->setTakeLanesExpanded(true);
			}
			res.createdClip = clip;
			if (Song* song = Engine::getSong())
			{
				song->setModified();
			}

			if (auto* journal = Engine::projectJournal();
				journal && journal->isJournalling() && !journal->isApplyingHistory())
			{
				QPointer<SampleTrack> safeTrack(m_targetTrack);
				auto clipPtr = std::make_shared<QPointer<SampleClip>>(clip);
				const TimePos startPos = m_startPos;
				const QString wavPath = res.wavPath;
				const QString label = m_targetTrack->name().isEmpty()
					? tr("Record Audio")
					: tr("Record Audio — %1").arg(m_targetTrack->name());
				journal->pushCommand(
					label,
					[clipPtr]() {
						if (!(*clipPtr)) { return; }
						SampleClip* c = clipPtr->data();
						*clipPtr = nullptr;
						if (auto* ae = Engine::audioEngine()) { ae->requestChangeInModel(); }
						delete c;
						if (auto* ae = Engine::audioEngine()) { ae->doneChangeInModel(); }
					},
					[safeTrack, clipPtr, startPos, wavPath, assignedTakeLane]() {
						if (!safeTrack) { return; }
						auto* recreated = dynamic_cast<SampleClip*>(safeTrack->createClip(startPos));
						if (!recreated) { return; }
						recreated->setSampleFile(wavPath);
						recreated->setDeclickMode(DeclickMode::Transient);
						if (assignedTakeLane > 0)
						{
							recreated->setTakeLane(assignedTakeLane);
							safeTrack->setTakeLanesExpanded(true);
						}
						*clipPtr = recreated;
					},
					QStringLiteral("Audio"));
			}
		}
	}

	res.ok = true;
	emit recordingStopped(res.wavPath, static_cast<int>(res.framesRecorded));
	return res;
}

void AudioRecorder::captureBlock(const SampleFrame* src, f_cnt_t frames) noexcept
{
	struct CaptureDepthGuard
	{
		std::atomic<uint32_t>& depth;
		explicit CaptureDepthGuard(std::atomic<uint32_t>& d) noexcept : depth(d)
		{
			depth.fetch_add(1, std::memory_order_acq_rel);
		}
		~CaptureDepthGuard() noexcept
		{
			depth.fetch_sub(1, std::memory_order_release);
		}
	} depthGuard{m_captureDepth};

	if (frames <= 0)
	{
		m_monitorFrames.store(0, std::memory_order_relaxed);
		return;
	}

	const f_cnt_t count = std::min<f_cnt_t>(frames, static_cast<f_cnt_t>(m_monitorBuffer.size()));
	const auto mode = static_cast<InputChannelMode>(m_inputMode.load(std::memory_order_relaxed));
	const float gain = m_inputMuted.load(std::memory_order_relaxed)
		? 0.0f
		: (m_inputGainLinear.load(std::memory_order_relaxed)
			* (m_phaseInvertEnabled.load(std::memory_order_relaxed) ? -1.0f : 1.0f));
	const bool dcOn = m_dcFilterEnabled.load(std::memory_order_relaxed);
	const bool hpfOn = (m_hpfFreqHz.load(std::memory_order_acquire) > 0);
	if (m_filterResetRequested.exchange(false, std::memory_order_acq_rel))
	{
		m_dcPrevInL = m_dcPrevInR = m_dcPrevOutL = m_dcPrevOutR = 0.0f;
		m_hpfZ1L = m_hpfZ2L = m_hpfZ1R = m_hpfZ2R = 0.0f;
	}
	if (!dcOn)
	{
		m_dcPrevInL = m_dcPrevInR = m_dcPrevOutL = m_dcPrevOutR = 0.0f;
	}
	if (!hpfOn)
	{
		m_hpfZ1L = m_hpfZ2L = m_hpfZ1R = m_hpfZ2R = 0.0f;
	}
	else
	{
		// Lock-free seqlock read: only adopt new 5-tuple when writer is not mid-update
		const uint32_t seq0 = m_hpfSeq.load(std::memory_order_acquire);
		if ((seq0 & 1u) == 0u)
		{
			const HpfCoeffs candidate = m_hpfCoeffs;
			std::atomic_thread_fence(std::memory_order_acquire);
			const uint32_t seq1 = m_hpfSeq.load(std::memory_order_acquire);
			if (seq0 == seq1)
			{
				m_rtHpfCoeffs = candidate;
			}
		}
	}
	const float b0 = m_rtHpfCoeffs.b0;
	const float b1 = m_rtHpfCoeffs.b1;
	const float b2 = m_rtHpfCoeffs.b2;
	const float a1 = m_rtHpfCoeffs.a1;
	const float a2 = m_rtHpfCoeffs.a2;

	constexpr float kDcR = 0.9992f; // ~6 Hz @ 48 kHz 1-pole DC blocker

	for (f_cnt_t i = 0; i < count; ++i)
	{
		const float inL = src ? src[i][0] : 0.0f;
		const float inR = src ? src[i][1] : 0.0f;
		float outL = 0.0f;
		float outR = 0.0f;

		switch (mode)
		{
		case InputChannelMode::MonoLeft:
			outL = outR = inL;
			break;
		case InputChannelMode::MonoRight:
			outL = outR = inR;
			break;
		case InputChannelMode::MonoSum:
			outL = outR = 0.5f * (inL + inR);
			break;
		case InputChannelMode::Stereo:
		default:
			outL = inL;
			outR = inR;
			break;
		}

		outL *= gain;
		outR *= gain;

		if (dcOn)
		{
			const float yL = outL - m_dcPrevInL + kDcR * m_dcPrevOutL;
			const float yR = outR - m_dcPrevInR + kDcR * m_dcPrevOutR;
			m_dcPrevInL = outL;
			m_dcPrevInR = outR;
			m_dcPrevOutL = (std::abs(yL) < 1e-20f) ? 0.0f : yL;
			m_dcPrevOutR = (std::abs(yR) < 1e-20f) ? 0.0f : yR;
			outL = m_dcPrevOutL;
			outR = m_dcPrevOutR;
		}

		if (hpfOn)
		{
			const float yL = b0 * outL + m_hpfZ1L;
			m_hpfZ1L = b1 * outL - a1 * yL + m_hpfZ2L;
			m_hpfZ2L = b2 * outL - a2 * yL;
			if (std::abs(m_hpfZ1L) < 1e-20f) { m_hpfZ1L = 0.0f; }
			if (std::abs(m_hpfZ2L) < 1e-20f) { m_hpfZ2L = 0.0f; }

			const float yR = b0 * outR + m_hpfZ1R;
			m_hpfZ1R = b1 * outR - a1 * yR + m_hpfZ2R;
			m_hpfZ2R = b2 * outR - a2 * yR;
			if (std::abs(m_hpfZ1R) < 1e-20f) { m_hpfZ1R = 0.0f; }
			if (std::abs(m_hpfZ2R) < 1e-20f) { m_hpfZ2R = 0.0f; }

			outL = yL;
			outR = yR;
		}

		m_monitorBuffer[static_cast<size_t>(i)] = SampleFrame{outL, outR};
	}

	// Pre-capture Input FX chain (zero RT allocation via pre-allocated m_fxScratch)
	if (m_inputFxChain && m_inputFxChain->isEnabled() && !m_inputFxChain->effects().empty()
		&& m_fxScratch && m_fxScratch->frames() >= count)
	{
		float* bufL = m_fxScratch->buffer(0).data();
		float* bufR = m_fxScratch->buffer(1).data();
		for (f_cnt_t i = 0; i < count; ++i)
		{
			bufL[i] = m_monitorBuffer[static_cast<size_t>(i)][0];
			bufR[i] = m_monitorBuffer[static_cast<size_t>(i)][1];
		}
		for (f_cnt_t i = count; i < m_fxScratch->frames(); ++i)
		{
			bufL[i] = 0.0f;
			bufR[i] = 0.0f;
		}
		m_fxScratch->updateAllSilenceFlags();
		m_inputFxChain->processAudioBuffer(*m_fxScratch);
		for (f_cnt_t i = 0; i < count; ++i)
		{
			m_monitorBuffer[static_cast<size_t>(i)] = SampleFrame{bufL[i], bufR[i]};
		}
	}

	float blockPeakL = 0.0f;
	float blockPeakR = 0.0f;
	for (f_cnt_t i = 0; i < count; ++i)
	{
		blockPeakL = std::max(blockPeakL, std::abs(m_monitorBuffer[static_cast<size_t>(i)][0]));
		blockPeakR = std::max(blockPeakR, std::abs(m_monitorBuffer[static_cast<size_t>(i)][1]));
	}

	m_monitorFrames.store(count, std::memory_order_relaxed);
	atomicMaxFloat(m_inputPeakL, blockPeakL);
	atomicMaxFloat(m_inputPeakR, blockPeakR);
	// Smooth non-destructive live peaks so Mixer IN strip + Song Editor & Loop Deck pills all meter cleanly
	const float prevLiveL = m_livePeakL.load(std::memory_order_relaxed);
	const float prevLiveR = m_livePeakR.load(std::memory_order_relaxed);
	m_livePeakL.store(blockPeakL >= prevLiveL ? blockPeakL : prevLiveL * 0.88f, std::memory_order_relaxed);
	m_livePeakR.store(blockPeakR >= prevLiveR ? blockPeakR : prevLiveR * 0.88f, std::memory_order_relaxed);

	// Always-listening lock-free retrospective rolling capture buffer + 512-frame peak & clock-meta cache
	if (m_retroEnabled.load(std::memory_order_acquire) && m_retroReady.load(std::memory_order_acquire))
	{
		const uint64_t rw = m_retroWritePos.load(std::memory_order_relaxed);
		const RetroBucketMeta blockMeta{
			m_rtClockBeat.load(std::memory_order_relaxed),
			m_rtSongTick.load(std::memory_order_relaxed),
			m_rtFromSong.load(std::memory_order_relaxed)};
		for (f_cnt_t i = 0; i < count; ++i)
		{
			const uint64_t pos = rw + static_cast<uint64_t>(i);
			const SampleFrame& sf = m_monitorBuffer[static_cast<size_t>(i)];
			m_retroRing[static_cast<size_t>(pos & kRetroRingMask)] = sf;
			const float pk = std::max(std::abs(sf[0]), std::abs(sf[1]));
			const size_t bucketIdx = static_cast<size_t>((pos / kRetroPeakBucketFrames) & kRetroPeakMask);
			if ((pos % kRetroPeakBucketFrames) == 0)
			{
				m_retroPeakRing[bucketIdx] = pk;
				if (bucketIdx < m_retroMetaRing.size())
				{
					m_retroMetaRing[bucketIdx] = blockMeta;
				}
			}
			else if (pk > m_retroPeakRing[bucketIdx])
			{
				m_retroPeakRing[bucketIdx] = pk;
			}
		}
		m_retroWritePos.store(rw + static_cast<uint64_t>(count), std::memory_order_release);
	}

	if (!m_recording.load(std::memory_order_acquire))
	{
		return;
	}

	// 0. Auto Punch-In / Punch-Out gate (live monitoring & retrospective buffer stay active during pre/post-roll)
	if (!m_punchActive.load(std::memory_order_acquire))
	{
		return;
	}

	size_t startOffset = 0;
	const size_t totalCount = static_cast<size_t>(count);

	// 1. Sample-accurate Count-In pre-roll
	const uint64_t ciRem = m_countInRemainingFrames.load(std::memory_order_relaxed);
	if (ciRem > 0)
	{
		if (totalCount <= ciRem)
		{
			m_countInRemainingFrames.store(ciRem - totalCount, std::memory_order_relaxed);
			return;
		}
		startOffset = static_cast<size_t>(ciRem);
		m_countInRemainingFrames.store(0, std::memory_order_relaxed);
	}

	// 2. Round-trip latency compensation skip (aligns recorded take sample 0 to the beat downbeat)
	const uint64_t latRem = m_latencySkipRemainingFrames.load(std::memory_order_relaxed);
	if (latRem > 0)
	{
		const size_t availAfterCi = totalCount - startOffset;
		if (availAfterCi <= latRem)
		{
			m_latencySkipRemainingFrames.store(latRem - availAfterCi, std::memory_order_relaxed);
			return;
		}
		startOffset += static_cast<size_t>(latRem);
		m_latencySkipRemainingFrames.store(0, std::memory_order_relaxed);
	}

	// 3. Auto-start "On Input" threshold trigger
	if (!m_triggered.load(std::memory_order_relaxed))
	{
		const float thresh = m_autoThresholdLinear.load(std::memory_order_relaxed);
		bool hit = false;
		for (size_t i = startOffset; i < totalCount; ++i)
		{
			const float p = std::max(std::abs(m_monitorBuffer[i][0]), std::abs(m_monitorBuffer[i][1]));
			if (p >= thresh)
			{
				startOffset = i;
				hit = true;
				break;
			}
		}
		if (!hit)
		{
			return;
		}
		m_triggered.store(true, std::memory_order_release);
	}

	const size_t recordCount = totalCount - startOffset;
	if (recordCount == 0) { return; }

	// Wait-free SPSC ringbuffer push
	const size_t w = m_ringWrite.load(std::memory_order_relaxed);
	const size_t r = m_ringRead.load(std::memory_order_acquire);
	const size_t used = w - r;
	const size_t avail = kDiskRingCapacity - used;
	const size_t toWrite = std::min<size_t>(recordCount, avail);

	if (toWrite < recordCount)
	{
		m_droppedFrames.fetch_add(static_cast<uint64_t>(recordCount - toWrite), std::memory_order_relaxed);
	}

	for (size_t i = 0; i < toWrite; ++i)
	{
		const SampleFrame& f = m_monitorBuffer[startOffset + i];
		m_diskRing[(w + i) & kDiskRingMask] = f;

		const float p = std::max(std::abs(f[0]), std::abs(f[1]));
		if (p > m_currentBucketPeak) { m_currentBucketPeak = p; }
		++m_currentBucketFrames;
		if (m_currentBucketFrames >= kFramesPerOverviewBucket)
		{
			const size_t pos = m_liveBucketPos.load(std::memory_order_relaxed);
			m_liveBuckets[pos % kLiveOverviewBuckets].store(m_currentBucketPeak, std::memory_order_relaxed);
			m_liveBucketPos.store(pos + 1, std::memory_order_release);
			m_currentBucketPeak = 0.0f;
			m_currentBucketFrames = 0;
		}
	}

	if (toWrite > 0)
	{
		m_ringWrite.store(w + toWrite, std::memory_order_release);
		m_framesRecorded.fetch_add(toWrite, std::memory_order_relaxed);
	}
}

void AudioRecorder::drainRingToDisk(SNDFILE* sf, std::vector<SampleFrame>& chunkBuf)
{
	if (!sf) { return; }

	while (true)
	{
		const size_t r = m_ringRead.load(std::memory_order_relaxed);
		const size_t w = m_ringWrite.load(std::memory_order_acquire);
		const size_t avail = w - r;
		if (avail == 0) { break; }

		const size_t toRead = std::min(avail, chunkBuf.size());
		for (size_t i = 0; i < toRead; ++i)
		{
			chunkBuf[i] = m_diskRing[(r + i) & kDiskRingMask];
		}
		m_ringRead.store(r + toRead, std::memory_order_release);

		sf_writef_float(sf, reinterpret_cast<const float*>(chunkBuf.data()), static_cast<sf_count_t>(toRead));
	}
}

void AudioRecorder::writerThreadLoop()
{
	std::vector<SampleFrame> chunkBuf(4096);
	while (!m_writerStopRequested.load(std::memory_order_acquire))
	{
		const size_t r = m_ringRead.load(std::memory_order_relaxed);
		const size_t w = m_ringWrite.load(std::memory_order_acquire);
		if (w != r)
		{
			drainRingToDisk(m_sndFile, chunkBuf);
		}
		else
		{
			std::this_thread::sleep_for(std::chrono::milliseconds(2));
		}
	}
	// Final drain of all remaining buffered audio before closing WAV
	drainRingToDisk(m_sndFile, chunkBuf);
}

} // namespace lmms
