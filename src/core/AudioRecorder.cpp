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

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QRegularExpression>
#include <sndfile.h>

#include "AudioEngine.h"
#include "AudioTools.h"
#include "ConfigManager.h"
#include "Engine.h"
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
}

AudioRecorder::~AudioRecorder()
{
	if (isRecording() || m_writerThread.joinable())
	{
		stopRecording(false);
	}
}

void AudioRecorder::setInputChannelMode(InputChannelMode mode) noexcept
{
	m_inputMode.store(static_cast<int>(mode), std::memory_order_relaxed);
}

InputChannelMode AudioRecorder::inputChannelMode() const noexcept
{
	return static_cast<InputChannelMode>(m_inputMode.load(std::memory_order_relaxed));
}

void AudioRecorder::setInputGainDb(float db) noexcept
{
	const float clamped = std::clamp(db, -24.0f, 24.0f);
	m_inputGainDb.store(clamped, std::memory_order_relaxed);
	m_inputGainLinear.store(AudioTools::dbToLinear(clamped), std::memory_order_relaxed);
}

float AudioRecorder::inputGainDb() const noexcept
{
	return m_inputGainDb.load(std::memory_order_relaxed);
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
	if (isRecording()) { return false; }
	if (m_writerThread.joinable()) { m_writerThread.join(); }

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

	m_sndFile = sf;
	m_wavPath = wavPath;
	m_outputDir = dir;
	m_sampleRate = sr;
	m_startPos = startPos;
	m_targetTrack = targetTrack;

	// Compute sample-exact count-in pre-roll duration from project tempo & time signature
	const int ciBars = m_countInBars.load(std::memory_order_relaxed);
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
	m_triggered.store(!m_autoThresholdEnabled.load(std::memory_order_relaxed), std::memory_order_relaxed);

	m_ringWrite.store(0, std::memory_order_relaxed);
	m_ringRead.store(0, std::memory_order_relaxed);
	m_framesRecorded.store(0, std::memory_order_relaxed);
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

	emit recordingStarted(m_wavPath);
	return true;
}

RecordingResult AudioRecorder::splitTake(const TimePos& nextStartPos, bool mutePreviousClip)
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
	if (mutePreviousClip && prev.createdClip)
	{
		prev.createdClip->setMuted(true);
	}

	++m_takeNumber;
	// Start next take immediately without re-triggering count-in pre-roll
	const int savedCountIn = m_countInBars.exchange(0, std::memory_order_relaxed);
	startRecording(track, nextStartPos, sr, dir);
	m_countInBars.store(savedCountIn, std::memory_order_relaxed);
	return prev;
}

RecordingResult AudioRecorder::stopRecording(bool createClipOnTrack)
{
	RecordingResult res;
	res.wavPath = m_wavPath;
	res.sampleRate = m_sampleRate;
	res.startPos = m_startPos;
	res.track = m_targetTrack.data();

	const bool wasRecording = m_recording.exchange(false, std::memory_order_acq_rel);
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
		auto* clip = dynamic_cast<SampleClip*>(m_targetTrack->createClip(m_startPos));
		if (clip)
		{
			clip->setSampleFile(res.wavPath);
			clip->setDeclickMode(DeclickMode::Transient);
			res.createdClip = clip;
			if (Song* song = Engine::getSong())
			{
				song->setModified();
			}
		}
	}

	res.ok = true;
	emit recordingStopped(res.wavPath, static_cast<int>(res.framesRecorded));
	return res;
}

void AudioRecorder::captureBlock(const SampleFrame* src, f_cnt_t frames) noexcept
{
	if (frames <= 0)
	{
		m_monitorFrames.store(0, std::memory_order_relaxed);
		return;
	}

	const f_cnt_t count = std::min<f_cnt_t>(frames, static_cast<f_cnt_t>(m_monitorBuffer.size()));
	const auto mode = static_cast<InputChannelMode>(m_inputMode.load(std::memory_order_relaxed));
	const float gain = m_inputGainLinear.load(std::memory_order_relaxed);

	float blockPeakL = 0.0f;
	float blockPeakR = 0.0f;

	for (f_cnt_t i = 0; i < count; ++i)
	{
		float inL = src ? src[i][0] : 0.0f;
		float inR = src ? src[i][1] : 0.0f;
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
		m_monitorBuffer[static_cast<size_t>(i)] = SampleFrame{outL, outR};

		blockPeakL = std::max(blockPeakL, std::abs(outL));
		blockPeakR = std::max(blockPeakR, std::abs(outR));
	}

	m_monitorFrames.store(count, std::memory_order_relaxed);
	atomicMaxFloat(m_inputPeakL, blockPeakL);
	atomicMaxFloat(m_inputPeakR, blockPeakR);

	if (!m_recording.load(std::memory_order_acquire))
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

	// 2. Edison-style "On Input" threshold trigger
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
