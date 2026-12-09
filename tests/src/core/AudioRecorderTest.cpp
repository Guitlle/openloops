/*
 * AudioRecorderTest.cpp - Lock-free live audio recording, monitoring, and RPC tests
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

#include <cmath>
#include <numbers>
#include <vector>

#include <QFileInfo>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QTest>

#include "AudioEngine.h"
#include "AudioRecorder.h"
#include "Engine.h"
#include "OpenLoopsRpcServer.h"
#include "SampleBuffer.h"
#include "SampleClip.h"
#include "SampleTrack.h"
#include "Song.h"

using namespace lmms;

class AudioRecorderTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		qputenv("OPENLOOPS_DISABLE_RPC", "1");
		Engine::init(true);
	}

	void cleanupTestCase()
	{
		Engine::destroy();
	}

	void recordStereoStreamToWavAndCreateClip()
	{
		QTemporaryDir tmpDir;
		QVERIFY(tmpDir.isValid());

		Song* song = Engine::getSong();
		AudioEngine* ae = Engine::audioEngine();
		AudioRecorder* rec = ae->audioRecorder();
		QVERIFY(song && ae && rec);

		auto* track = dynamic_cast<SampleTrack*>(Track::create(Track::Type::Sample, song));
		QVERIFY(track != nullptr);
		track->setName(QStringLiteral("Vocal Take"));
		track->setRecordArmed(true);

		rec->setInputChannelMode(InputChannelMode::Stereo);
		rec->setInputGainDb(0.0f);

		const sample_rate_t sr = ae->inputSampleRate();
		const f_cnt_t fpp = ae->framesPerPeriod();
		const int periods = 12;
		const f_cnt_t totalFrames = fpp * periods;

		QVERIFY(rec->startRecording(track, TimePos(DefaultTicksPerBar), sr, tmpDir.path()));
		QVERIFY(rec->isRecording());

		std::vector<SampleFrame> block(static_cast<size_t>(fpp));
		for (int p = 0; p < periods; ++p)
		{
			for (f_cnt_t i = 0; i < fpp; ++i)
			{
				const int globalIdx = p * fpp + i;
				const float sL = 0.5f * std::sin(2.0f * std::numbers::pi_v<float> * 440.0f * globalIdx / sr);
				const float sR = 0.25f * std::cos(2.0f * std::numbers::pi_v<float> * 880.0f * globalIdx / sr);
				block[static_cast<size_t>(i)] = SampleFrame{sL, sR};
			}
			ae->pushInputFrames(block.data(), fpp);
			ae->renderNextPeriod();
		}

		float peakL = 0.0f, peakR = 0.0f;
		rec->consumeInputPeaks(peakL, peakR);
		QVERIFY(peakL > 0.45f && peakL <= 0.51f);
		QVERIFY(peakR > 0.22f && peakR <= 0.26f);

		const RecordingResult res = rec->stopRecording(true);
		QVERIFY(res.ok);
		QCOMPARE(res.droppedFrames, f_cnt_t{0});
		QCOMPARE(res.framesRecorded, totalFrames);
		QVERIFY(QFileInfo::exists(res.wavPath));
		QVERIFY(res.createdClip != nullptr);
		QCOMPARE(res.createdClip->startPosition(), TimePos(DefaultTicksPerBar));
		QCOMPARE(res.createdClip->declickMode(), DeclickMode::Transient);

		auto decoded = SampleBuffer::fromFile(res.wavPath);
		QVERIFY(decoded != nullptr);
		QCOMPARE(static_cast<f_cnt_t>(decoded->size()), totalFrames);
		QVERIFY(std::abs(decoded->data()[100][0] - 0.5f * std::sin(2.0f * std::numbers::pi_v<float> * 440.0f * 100 / sr)) < 1e-4f);
		QVERIFY(std::abs(decoded->data()[100][1] - 0.25f * std::cos(2.0f * std::numbers::pi_v<float> * 880.0f * 100 / sr)) < 1e-4f);
	}

	void inputChannelModesAndLiveMonitoring()
	{
		Song* song = Engine::getSong();
		AudioEngine* ae = Engine::audioEngine();
		AudioRecorder* rec = ae->audioRecorder();
		QVERIFY(song && ae && rec);

		auto* track = dynamic_cast<SampleTrack*>(Track::create(Track::Type::Sample, song));
		QVERIFY(track != nullptr);
		track->setRecordArmed(true);
		track->setMonitorInput(true);
		QVERIFY(track->audioBusHandle()->liveInputMonitor());

		// MonoLeft should mirror Left channel into both L and R
		rec->setInputChannelMode(InputChannelMode::MonoLeft);
		rec->setInputGainDb(6.0206f); // ~2x gain

		const f_cnt_t fpp = ae->framesPerPeriod();
		std::vector<SampleFrame> block(static_cast<size_t>(fpp), SampleFrame{0.25f, -0.75f});
		ae->pushInputFrames(block.data(), fpp);
		ae->renderNextPeriod();

		QCOMPARE(rec->monitorFrames(), fpp);
		QVERIFY(std::abs(rec->monitorBuffer()[0][0] - 0.5f) < 0.02f);
		QVERIFY(std::abs(rec->monitorBuffer()[0][1] - 0.5f) < 0.02f);

		// MonoSum averages L and R
		rec->setInputChannelMode(InputChannelMode::MonoSum);
		rec->setInputGainDb(0.0f);
		ae->pushInputFrames(block.data(), fpp);
		ae->renderNextPeriod();
		QVERIFY(std::abs(rec->monitorBuffer()[0][0] - (-0.25f)) < 1e-4f);
		QVERIFY(std::abs(rec->monitorBuffer()[0][1] - (-0.25f)) < 1e-4f);

		// Disabling monitor turns off AudioBusHandle live monitor
		track->setMonitorInput(false);
		QVERIFY(!track->audioBusHandle()->liveInputMonitor());
		rec->setInputChannelMode(InputChannelMode::Stereo);
	}

	void rpcRecordingAndClipToolsWorkflow()
	{
		QTemporaryDir tmpDir;
		QVERIFY(tmpDir.isValid());

		OpenLoopsRpcServer rpc;
		auto call = [&](const QString& method, const QJsonObject& params = {}) -> QJsonObject {
			QJsonObject req;
			req["jsonrpc"] = "2.0";
			req["id"] = 1;
			req["method"] = method;
			req["params"] = params;
			return rpc.dispatchRequest(req);
		};

		// Arm track via RPC
		QJsonObject armResp = call("track_arm", QJsonObject{{"track", "RPC Vocals"}, {"armed", true}, {"monitor", false}});
		QVERIFY(armResp.contains("result"));
		QCOMPARE(armResp["result"].toObject()["armed"].toBool(), true);

		// Start recording via RPC
		QJsonObject startResp = call("record_start", QJsonObject{{"track", "RPC Vocals"}, {"output_dir", tmpDir.path()}});
		QVERIFY(startResp.contains("result"));
		QCOMPARE(startResp["result"].toObject()["recording"].toBool(), true);

		// Push 4 periods of audio
		AudioEngine* ae = Engine::audioEngine();
		const f_cnt_t fpp = ae->framesPerPeriod();
		std::vector<SampleFrame> block(static_cast<size_t>(fpp), SampleFrame{0.2f, 0.2f});
		for (int i = 0; i < 4; ++i)
		{
			ae->pushInputFrames(block.data(), fpp);
			ae->renderNextPeriod();
		}

		QJsonObject statusResp = call("record_status");
		QVERIFY(statusResp["result"].toObject()["recording"].toBool());
		QCOMPARE(statusResp["result"].toObject()["frames_recorded"].toInt(), static_cast<int>(fpp * 4));

		// Stop recording via RPC
		QJsonObject stopResp = call("record_stop", QJsonObject{{"create_clip", true}});
		QVERIFY(stopResp["result"].toObject()["ok"].toBool());
		QVERIFY(stopResp["result"].toObject()["created_clip"].toBool());

		// Normalize recorded clip via RPC
		QJsonObject normResp = call("clip_audio_tools", QJsonObject{
			{"track", "RPC Vocals"}, {"clip_index", 0}, {"op", "normalize"}, {"target_db", -1.0}
		});
		QVERIFY(normResp.contains("result"));
		QVERIFY(normResp["result"].toObject()["gain_db"].toDouble() > 10.0);
	}
};

QTEST_GUILESS_MAIN(AudioRecorderTest)
#include "AudioRecorderTest.moc"
