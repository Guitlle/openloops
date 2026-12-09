/*
 * AsyncAudioJob.h - Non-blocking offline DSP / bounce / external-tool job seam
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

#ifndef OPENLOOPS_ASYNC_AUDIO_JOB_H
#define OPENLOOPS_ASYNC_AUDIO_JOB_H

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

#include <QObject>
#include <QString>

#include "LmmsTypes.h"
#include "SampleFrame.h"
#include "lmms_export.h"

namespace lmms
{

/**
 * Abstract base class for long-running offline audio/DSP jobs (track freeze/bounce,
 * waveform/loudness analysis, or future optional external stem/MIDI processors).
 *
 * Jobs execute strictly off the real-time audio thread and report progress/completion
 * back to the main thread via AsyncJobManager.
 */
class LMMS_EXPORT AsyncAudioJob
{
public:
	enum class Status
	{
		Pending = 0,
		Running = 1,
		Completed = 2,
		Failed = 3,
		Cancelled = 4
	};

	class JobContext
	{
	public:
		JobContext(
			AsyncAudioJob& job,
			std::function<void(float, const QString&)> progressSink)
			: m_job(job)
			, m_progressSink(std::move(progressSink))
		{}

		bool isCancelled() const noexcept { return m_job.isCancelled(); }

		void reportProgress(float fraction, const QString& message = {})
		{
			m_job.setProgress(fraction, message);
			if (m_progressSink) { m_progressSink(m_job.progress(), message); }
		}

		void setError(const QString& error)
		{
			m_job.setErrorMessage(error);
		}

	private:
		AsyncAudioJob& m_job;
		std::function<void(float, const QString&)> m_progressSink;
	};

	explicit AsyncAudioJob(QString title);
	virtual ~AsyncAudioJob() = default;

	uint64_t id() const noexcept { return m_id; }
	const QString& title() const noexcept { return m_title; }

	Status status() const noexcept { return m_status.load(std::memory_order_acquire); }
	float progress() const noexcept { return m_progress.load(std::memory_order_relaxed); }

	QString statusMessage() const;
	QString errorMessage() const;

	void cancel() noexcept { m_cancelled.store(true, std::memory_order_release); }
	bool isCancelled() const noexcept { return m_cancelled.load(std::memory_order_acquire); }

	//! Override in subclasses. Return true on success, false on failure (set error via ctx.setError()).
	virtual bool execute(JobContext& ctx) = 0;

private:
	friend class AsyncJobManager;
	friend class JobContext;

	void setId(uint64_t id) noexcept { m_id = id; }
	void setStatus(Status s) noexcept { m_status.store(s, std::memory_order_release); }
	void setProgress(float fraction, const QString& message);
	void setErrorMessage(const QString& err);

	uint64_t m_id = 0;
	QString m_title;
	std::atomic<Status> m_status{Status::Pending};
	std::atomic<float> m_progress{0.0f};
	std::atomic<bool> m_cancelled{false};

	mutable std::mutex m_textMutex;
	QString m_statusMessage;
	QString m_errorMessage;
};

/**
 * Concrete offline DSP / bounce job: processes stereo audio in chunked blocks off the
 * audio thread, reports progress, honors cooperative cancellation, stores the rendered
 * stereo PCM result, and optionally writes a 32-bit float WAV file via libsndfile.
 */
class LMMS_EXPORT OfflineDspBounceJob : public AsyncAudioJob
{
public:
	//! Chunk callback: receives (inputChunk, outputChunk, frameCount, startFrame)
	using ChunkProcessor = std::function<void(const SampleFrame*, SampleFrame*, f_cnt_t, f_cnt_t)>;

	OfflineDspBounceJob(
		QString title,
		std::vector<SampleFrame> inputFrames,
		sample_rate_t sampleRate,
		ChunkProcessor processor,
		QString outputWavPath = {},
		f_cnt_t chunkSize = 256);

	bool execute(JobContext& ctx) override;

	const std::vector<SampleFrame>& outputFrames() const noexcept { return m_outputFrames; }
	const QString& outputWavPath() const noexcept { return m_outputWavPath; }
	sample_rate_t sampleRate() const noexcept { return m_sampleRate; }

private:
	std::vector<SampleFrame> m_inputFrames;
	std::vector<SampleFrame> m_outputFrames;
	sample_rate_t m_sampleRate = 44100;
	ChunkProcessor m_processor;
	QString m_outputWavPath;
	f_cnt_t m_chunkSize = 256;
};

/**
 * Background FIFO worker manager for AsyncAudioJobs.
 * Emits Qt signals on the manager's owning thread via QueuedConnection.
 */
class LMMS_EXPORT AsyncJobManager : public QObject
{
	Q_OBJECT
public:
	explicit AsyncJobManager(QObject* parent = nullptr);
	~AsyncJobManager() override;

	static AsyncJobManager* instance();

	uint64_t submit(std::shared_ptr<AsyncAudioJob> job);
	bool cancel(uint64_t jobId);
	std::shared_ptr<AsyncAudioJob> job(uint64_t jobId) const;
	std::vector<std::shared_ptr<AsyncAudioJob>> jobs() const;

	//! Block until job reaches a terminal state (Completed, Failed, Cancelled) or timeout expires.
	bool waitForJob(uint64_t jobId, int timeoutMs = -1);

	void shutdown();

signals:
	void jobStarted(quint64 jobId, QString title);
	void jobProgress(quint64 jobId, float progress, QString message);
	void jobFinished(quint64 jobId, int status, QString errorMessage);

private:
	void workerLoop();

	mutable std::mutex m_mutex;
	std::condition_variable m_queueCv;
	std::condition_variable m_doneCv;
	std::deque<std::shared_ptr<AsyncAudioJob>> m_pending;
	std::unordered_map<uint64_t, std::shared_ptr<AsyncAudioJob>> m_jobs;
	uint64_t m_nextId = 1;
	bool m_stopping = false;
	std::thread m_worker;
};

} // namespace lmms

#endif // OPENLOOPS_ASYNC_AUDIO_JOB_H
