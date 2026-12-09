/*
 * AsyncAudioJob.cpp - Non-blocking offline DSP / bounce / external-tool job seam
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

#include "AsyncAudioJob.h"

#include <algorithm>
#include <chrono>

#include <QMetaObject>
#include <sndfile.h>

namespace lmms
{

// ============================================================================
// AsyncAudioJob
// ============================================================================

AsyncAudioJob::AsyncAudioJob(QString title)
	: m_title(std::move(title))
{
}

QString AsyncAudioJob::statusMessage() const
{
	std::lock_guard<std::mutex> lock(m_textMutex);
	return m_statusMessage;
}

QString AsyncAudioJob::errorMessage() const
{
	std::lock_guard<std::mutex> lock(m_textMutex);
	return m_errorMessage;
}

void AsyncAudioJob::setProgress(float fraction, const QString& message)
{
	m_progress.store(std::clamp(fraction, 0.0f, 1.0f), std::memory_order_relaxed);
	if (!message.isEmpty())
	{
		std::lock_guard<std::mutex> lock(m_textMutex);
		m_statusMessage = message;
	}
}

void AsyncAudioJob::setErrorMessage(const QString& err)
{
	std::lock_guard<std::mutex> lock(m_textMutex);
	m_errorMessage = err;
}

// ============================================================================
// OfflineDspBounceJob
// ============================================================================

OfflineDspBounceJob::OfflineDspBounceJob(
	QString title,
	std::vector<SampleFrame> inputFrames,
	sample_rate_t sampleRate,
	ChunkProcessor processor,
	QString outputWavPath,
	f_cnt_t chunkSize)
	: AsyncAudioJob(std::move(title))
	, m_inputFrames(std::move(inputFrames))
	, m_sampleRate(sampleRate > 0 ? sampleRate : 44100)
	, m_processor(std::move(processor))
	, m_outputWavPath(std::move(outputWavPath))
	, m_chunkSize(std::max<f_cnt_t>(1, chunkSize))
{
}

bool OfflineDspBounceJob::execute(JobContext& ctx)
{
	const f_cnt_t totalFrames = static_cast<f_cnt_t>(m_inputFrames.size());
	m_outputFrames.assign(static_cast<size_t>(totalFrames), SampleFrame{0.0f, 0.0f});

	ctx.reportProgress(0.0f, QStringLiteral("Processing audio..."));

	f_cnt_t pos = 0;
	while (pos < totalFrames)
	{
		if (ctx.isCancelled()) { return false; }

		const f_cnt_t n = std::min<f_cnt_t>(m_chunkSize, totalFrames - pos);
		if (m_processor)
		{
			m_processor(
				m_inputFrames.data() + pos,
				m_outputFrames.data() + pos,
				n,
				pos);
		}
		else
		{
			std::copy_n(m_inputFrames.data() + pos, static_cast<size_t>(n), m_outputFrames.data() + pos);
		}

		pos += n;
		const float frac = totalFrames > 0
			? static_cast<float>(pos) / static_cast<float>(totalFrames)
			: 1.0f;
		ctx.reportProgress(m_outputWavPath.isEmpty() ? frac : frac * 0.9f);
	}

	if (!m_outputWavPath.isEmpty())
	{
		if (ctx.isCancelled()) { return false; }
		ctx.reportProgress(0.92f, QStringLiteral("Writing WAV output..."));

		SF_INFO sfInfo{};
		sfInfo.samplerate = static_cast<int>(m_sampleRate);
		sfInfo.channels = 2;
		sfInfo.format = SF_FORMAT_WAV | SF_FORMAT_FLOAT;

		const QByteArray pathBytes = m_outputWavPath.toUtf8();
		SNDFILE* sf = sf_open(pathBytes.constData(), SFM_WRITE, &sfInfo);
		if (!sf)
		{
			ctx.setError(QStringLiteral("Failed to open WAV output '%1': %2")
				.arg(m_outputWavPath, QString::fromUtf8(sf_strerror(nullptr))));
			return false;
		}

		std::vector<float> interleaved;
		interleaved.reserve(static_cast<size_t>(totalFrames) * 2);
		for (const SampleFrame& f : m_outputFrames)
		{
			interleaved.push_back(f[0]);
			interleaved.push_back(f[1]);
		}

		const sf_count_t written = sf_writef_float(sf, interleaved.data(), totalFrames);
		sf_close(sf);

		if (written != static_cast<sf_count_t>(totalFrames))
		{
			ctx.setError(QStringLiteral("Short write to WAV output '%1'").arg(m_outputWavPath));
			return false;
		}
	}

	ctx.reportProgress(1.0f, QStringLiteral("Done"));
	return true;
}

// ============================================================================
// AsyncJobManager
// ============================================================================

AsyncJobManager::AsyncJobManager(QObject* parent)
	: QObject(parent)
	, m_worker(&AsyncJobManager::workerLoop, this)
{
}

AsyncJobManager::~AsyncJobManager()
{
	shutdown();
}

AsyncJobManager* AsyncJobManager::instance()
{
	static AsyncJobManager s_instance;
	return &s_instance;
}

void AsyncJobManager::shutdown()
{
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		if (m_stopping) { return; }
		m_stopping = true;
		for (auto& [id, j] : m_jobs)
		{
			if (j && (j->status() == AsyncAudioJob::Status::Pending
				|| j->status() == AsyncAudioJob::Status::Running))
			{
				j->cancel();
			}
		}
	}
	m_queueCv.notify_all();
	if (m_worker.joinable())
	{
		m_worker.join();
	}
}

uint64_t AsyncJobManager::submit(std::shared_ptr<AsyncAudioJob> job)
{
	if (!job) { return 0; }
	uint64_t assignedId = 0;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		if (m_stopping) { return 0; }
		assignedId = m_nextId++;
		job->setId(assignedId);
		job->setStatus(AsyncAudioJob::Status::Pending);
		m_jobs[assignedId] = job;
		m_pending.push_back(std::move(job));
	}
	m_queueCv.notify_one();
	return assignedId;
}

bool AsyncJobManager::cancel(uint64_t jobId)
{
	std::lock_guard<std::mutex> lock(m_mutex);
	auto it = m_jobs.find(jobId);
	if (it == m_jobs.end() || !it->second) { return false; }
	it->second->cancel();
	return true;
}

std::shared_ptr<AsyncAudioJob> AsyncJobManager::job(uint64_t jobId) const
{
	std::lock_guard<std::mutex> lock(m_mutex);
	auto it = m_jobs.find(jobId);
	return it != m_jobs.end() ? it->second : nullptr;
}

std::vector<std::shared_ptr<AsyncAudioJob>> AsyncJobManager::jobs() const
{
	std::lock_guard<std::mutex> lock(m_mutex);
	std::vector<std::shared_ptr<AsyncAudioJob>> out;
	out.reserve(m_jobs.size());
	for (const auto& [id, j] : m_jobs)
	{
		out.push_back(j);
	}
	return out;
}

bool AsyncJobManager::waitForJob(uint64_t jobId, int timeoutMs)
{
	std::unique_lock<std::mutex> lock(m_mutex);
	auto isDone = [&]() -> bool {
		auto it = m_jobs.find(jobId);
		if (it == m_jobs.end() || !it->second) { return true; }
		const auto st = it->second->status();
		return st == AsyncAudioJob::Status::Completed
			|| st == AsyncAudioJob::Status::Failed
			|| st == AsyncAudioJob::Status::Cancelled;
	};
	if (timeoutMs < 0)
	{
		m_doneCv.wait(lock, isDone);
		return true;
	}
	return m_doneCv.wait_for(lock, std::chrono::milliseconds(timeoutMs), isDone);
}

void AsyncJobManager::workerLoop()
{
	for (;;)
	{
		std::shared_ptr<AsyncAudioJob> current;
		{
			std::unique_lock<std::mutex> lock(m_mutex);
			m_queueCv.wait(lock, [this]() { return m_stopping || !m_pending.empty(); });
			if (m_stopping && m_pending.empty()) { return; }
			current = std::move(m_pending.front());
			m_pending.pop_front();
		}

		if (!current) { continue; }
		const quint64 jid = static_cast<quint64>(current->id());

		if (current->isCancelled())
		{
			current->setStatus(AsyncAudioJob::Status::Cancelled);
			m_doneCv.notify_all();
			QMetaObject::invokeMethod(this, [this, jid]() {
				emit jobFinished(jid, static_cast<int>(AsyncAudioJob::Status::Cancelled), QString());
			}, Qt::QueuedConnection);
			continue;
		}

		current->setStatus(AsyncAudioJob::Status::Running);
		const QString title = current->title();
		QMetaObject::invokeMethod(this, [this, jid, title]() {
			emit jobStarted(jid, title);
		}, Qt::QueuedConnection);

		AsyncAudioJob::JobContext ctx(*current, [this, jid](float p, const QString& msg) {
			QMetaObject::invokeMethod(this, [this, jid, p, msg]() {
				emit jobProgress(jid, p, msg);
			}, Qt::QueuedConnection);
		});

		bool ok = false;
		try
		{
			ok = current->execute(ctx);
		}
		catch (const std::exception& ex)
		{
			ctx.setError(QString::fromUtf8(ex.what()));
			ok = false;
		}
		catch (...)
		{
			ctx.setError(QStringLiteral("Unknown exception in AsyncAudioJob"));
			ok = false;
		}

		AsyncAudioJob::Status finalStatus = AsyncAudioJob::Status::Completed;
		if (current->isCancelled())
		{
			finalStatus = AsyncAudioJob::Status::Cancelled;
		}
		else if (!ok)
		{
			finalStatus = AsyncAudioJob::Status::Failed;
		}

		current->setStatus(finalStatus);
		const QString errMsg = current->errorMessage();
		m_doneCv.notify_all();

		QMetaObject::invokeMethod(this, [this, jid, finalStatus, errMsg]() {
			emit jobFinished(jid, static_cast<int>(finalStatus), errMsg);
		}, Qt::QueuedConnection);
	}
}

} // namespace lmms
