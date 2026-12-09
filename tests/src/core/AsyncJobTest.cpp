/*
 * AsyncJobTest.cpp - Unit tests for AsyncAudioJob, OfflineDspBounceJob, and AsyncJobManager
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

#include <atomic>
#include <chrono>
#include <cmath>
#include <thread>
#include <vector>

#include <QDir>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QtTest>
#include <sndfile.h>

#include "AsyncAudioJob.h"

using namespace lmms;

namespace
{

class CancellableSlowJob : public AsyncAudioJob
{
public:
	explicit CancellableSlowJob(std::atomic<bool>& startedFlag)
		: AsyncAudioJob(QStringLiteral("Slow Cancellable Job"))
		, m_startedFlag(startedFlag)
	{}

	bool execute(JobContext& ctx) override
	{
		m_startedFlag.store(true, std::memory_order_release);
		for (int step = 0; step < 200; ++step)
		{
			if (ctx.isCancelled()) { return false; }
			ctx.reportProgress(static_cast<float>(step) / 200.0f);
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		}
		return true;
	}

private:
	std::atomic<bool>& m_startedFlag;
};

class FailingJob : public AsyncAudioJob
{
public:
	FailingJob() : AsyncAudioJob(QStringLiteral("Failing Job")) {}
	bool execute(JobContext& ctx) override
	{
		ctx.setError(QStringLiteral("Simulated DSP failure"));
		return false;
	}
};

} // namespace

class AsyncJobTest : public QObject
{
	Q_OBJECT

private slots:
	void offlineBounceProcessesAudioAndWritesWav()
	{
		QTemporaryDir tmpDir;
		QVERIFY(tmpDir.isValid());
		const QString wavPath = tmpDir.filePath(QStringLiteral("bounce_out.wav"));

		constexpr f_cnt_t totalFrames = 1024;
		std::vector<SampleFrame> input(totalFrames);
		for (f_cnt_t i = 0; i < totalFrames; ++i)
		{
			input[i][0] = 0.25f;
			input[i][1] = -0.15f;
		}

		const auto mainThreadId = std::this_thread::get_id();
		std::atomic<bool> ranOnWorkerThread{false};

		auto job = std::make_shared<OfflineDspBounceJob>(
			QStringLiteral("Bounce 2x Gain"),
			input,
			48000,
			[&](const SampleFrame* in, SampleFrame* out, f_cnt_t frames, f_cnt_t) {
				if (std::this_thread::get_id() != mainThreadId)
				{
					ranOnWorkerThread.store(true, std::memory_order_relaxed);
				}
				for (f_cnt_t f = 0; f < frames; ++f)
				{
					out[f][0] = in[f][0] * 2.0f;
					out[f][1] = in[f][1] * 2.0f;
				}
			},
			wavPath,
			128);

		AsyncJobManager mgr;
		const uint64_t jid = mgr.submit(job);
		QVERIFY(jid > 0);
		QVERIFY(mgr.waitForJob(jid, 5000));

		QVERIFY(ranOnWorkerThread.load());
		QCOMPARE(job->status(), AsyncAudioJob::Status::Completed);
		QCOMPARE(job->progress(), 1.0f);
		QCOMPARE(job->outputFrames().size(), static_cast<size_t>(totalFrames));
		QVERIFY(std::fabs(job->outputFrames()[500][0] - 0.50f) < 1e-5f);
		QVERIFY(std::fabs(job->outputFrames()[500][1] + 0.30f) < 1e-5f);

		// Read WAV back via libsndfile and verify sample-exact output
		QVERIFY(QFileInfo::exists(wavPath));
		SF_INFO info{};
		SNDFILE* sf = sf_open(wavPath.toUtf8().constData(), SFM_READ, &info);
		QVERIFY(sf != nullptr);
		QCOMPARE(info.samplerate, 48000);
		QCOMPARE(info.channels, 2);
		QCOMPARE(info.frames, static_cast<sf_count_t>(totalFrames));

		std::vector<float> readBack(static_cast<size_t>(totalFrames) * 2, 0.0f);
		QCOMPARE(sf_readf_float(sf, readBack.data(), totalFrames), static_cast<sf_count_t>(totalFrames));
		sf_close(sf);

		QVERIFY(std::fabs(readBack[0] - 0.50f) < 1e-5f);
		QVERIFY(std::fabs(readBack[1] + 0.30f) < 1e-5f);
	}

	void cooperativeCancellationAndFailureHandling()
	{
		AsyncJobManager mgr;

		std::atomic<bool> started{false};
		auto slow = std::make_shared<CancellableSlowJob>(started);
		const uint64_t slowId = mgr.submit(slow);

		// Wait until worker actually enters execute(), then cancel mid-flight
		for (int i = 0; i < 200 && !started.load(std::memory_order_acquire); ++i)
		{
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		}
		QVERIFY(started.load());
		QVERIFY(mgr.cancel(slowId));
		QVERIFY(mgr.waitForJob(slowId, 5000));
		QCOMPARE(slow->status(), AsyncAudioJob::Status::Cancelled);

		// Verify failure path preserves error message
		auto failJob = std::make_shared<FailingJob>();
		const uint64_t failId = mgr.submit(failJob);
		QVERIFY(mgr.waitForJob(failId, 5000));
		QCOMPARE(failJob->status(), AsyncAudioJob::Status::Failed);
		QCOMPARE(failJob->errorMessage(), QStringLiteral("Simulated DSP failure"));
	}
};

QTEST_GUILESS_MAIN(AsyncJobTest)
#include "AsyncJobTest.moc"
