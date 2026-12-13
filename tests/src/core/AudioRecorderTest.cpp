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

#include <QDomDocument>
#include <QFileInfo>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QTest>

#include "AudioDevice.h"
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
		// Stop background AudioDummy polling thread so manual renderNextPeriod() calls are 100% deterministic
		if (auto* dev = Engine::audioEngine()->audioDev())
		{
			dev->stopProcessing();
		}
	}

	void cleanup()
	{
		if (auto* ae = Engine::audioEngine(); ae && ae->audioRecorder() && ae->audioRecorder()->isRecording())
		{
			ae->audioRecorder()->stopRecording(false);
		}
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

	void autoThresholdCountInAndSplitTake()
	{
		QTemporaryDir tmpDir;
		QVERIFY(tmpDir.isValid());

		AudioEngine* ae = Engine::audioEngine();
		AudioRecorder* rec = ae->audioRecorder();
		Song* song = Engine::getSong();
		auto* track = dynamic_cast<SampleTrack*>(Track::create(Track::Type::Sample, song));
		QVERIFY(track != nullptr);
		track->setName("Take Comp Track");

		// 1. Auto-threshold ("On Input"): silent blocks must NOT record until signal exceeds -20 dBFS (0.1)
		rec->setCountInBars(0);
		rec->setAutoThresholdDb(-20.0f);
		rec->setAutoThresholdEnabled(true);
		QVERIFY(rec->startRecording(track, TimePos(0), 48000, tmpDir.path()));
		QVERIFY(rec->isWaitingForInput());

		std::vector<SampleFrame> quiet(512, SampleFrame{0.01f, 0.01f});
		rec->captureBlock(quiet.data(), 512);
		QVERIFY(rec->isWaitingForInput());
		QCOMPARE(rec->framesRecorded(), f_cnt_t{0});

		// Signal crosses threshold at sample 100 -> should record remaining 412 samples!
		std::vector<SampleFrame> triggerBlock(512, SampleFrame{0.01f, 0.01f});
		for (size_t i = 100; i < 512; ++i) { triggerBlock[i] = SampleFrame{0.4f, 0.4f}; }
		rec->captureBlock(triggerBlock.data(), 512);
		QVERIFY(!rec->isWaitingForInput());
		QCOMPARE(rec->framesRecorded(), f_cnt_t{412});

		// 2. Split Take: finalizes Take 1 into clip (muted) and starts Take 2 immediately
		const int takeBefore = rec->takeNumber();
		RecordingResult prev = rec->splitTake(TimePos(DefaultTicksPerBar), true);
		QVERIFY(prev.ok);
		QCOMPARE(prev.framesRecorded, f_cnt_t{412});
		QVERIFY(prev.createdClip != nullptr);
		QVERIFY(prev.createdClip->isMuted());
		QVERIFY(rec->isRecording());
		QCOMPARE(rec->takeNumber(), takeBefore + 1);

		// Disable auto-threshold for Take 2 capture & stop
		rec->setAutoThresholdEnabled(false);
		std::vector<SampleFrame> loud(512, SampleFrame{0.5f, 0.5f});
		rec->captureBlock(loud.data(), 512);
		RecordingResult take2 = rec->stopRecording(true);
		QVERIFY(take2.ok);
		QCOMPARE(take2.framesRecorded, f_cnt_t{512});
		QCOMPARE(track->numOfClips(), 2);

		// 3. Count-in pre-roll: 1 bar @ 120 BPM, 4/4, 48000 Hz = 96000 frames skipped before recording
		song->setTempo(120);
		rec->setCountInBars(1);
		rec->setAutoThresholdEnabled(false);
		QVERIFY(rec->startRecording(track, TimePos(0), 48000, tmpDir.path()));
		QVERIFY(rec->isInCountIn());
		QCOMPARE(rec->countInBeatsRemaining(), 4);

		// Feed 1 bar (96000 frames) -> still 0 recorded frames
		std::vector<SampleFrame> chunk(1000, SampleFrame{0.3f, 0.3f});
		for (int i = 0; i < 96; ++i) { rec->captureBlock(chunk.data(), 1000); }
		QCOMPARE(rec->framesRecorded(), f_cnt_t{0});
		QVERIFY(!rec->isInCountIn());

		// Next 1000 frames are recorded right on the downbeat!
		rec->captureBlock(chunk.data(), 1000);
		QCOMPARE(rec->framesRecorded(), f_cnt_t{1000});

		RecordingResult ciRes = rec->stopRecording(false);
		QVERIFY(ciRes.ok);
		QCOMPARE(ciRes.framesRecorded, f_cnt_t{1000});
		rec->setCountInBars(0);
	}

	void latencyCompensationAndRetrospectiveCapture()
	{
		QTemporaryDir tmpDir;
		QVERIFY(tmpDir.isValid());

		AudioEngine* ae = Engine::audioEngine();
		AudioRecorder* rec = ae->audioRecorder();
		Song* song = Engine::getSong();
		auto* track = dynamic_cast<SampleTrack*>(Track::create(Track::Type::Sample, song));
		QVERIFY(track != nullptr);
		track->setName("Retro & Latency Track");

		// 1. Retrospective Audio Capture ("Always-Listening" while NOT recording!)
		rec->clearRetroBuffer();
		rec->setRetroCaptureEnabled(true);
		QVERIFY(!rec->isRecording());

		std::vector<SampleFrame> jamBlock(1024, SampleFrame{0.35f, -0.35f});
		for (int i = 0; i < 4; ++i)
		{
			rec->captureBlock(jamBlock.data(), 1024);
		}
		QVERIFY(rec->retroAvailableSeconds() > 0.05);

		RecordingResult retroRes = rec->dumpRetrospectiveCapture(track, 10.0, TimePos(0), tmpDir.path());
		QVERIFY2(retroRes.ok, qPrintable(retroRes.error));
		QCOMPARE(retroRes.framesRecorded, f_cnt_t{4096});
		QVERIFY(QFileInfo::exists(retroRes.wavPath));
		QVERIFY(retroRes.createdClip != nullptr);

		// 2. Round-Trip Latency Compensation: 10 ms @ 48 kHz = 480 frames skipped cleanly before capturing
		rec->setLatencyCompEnabled(true);
		rec->setLatencyOffsetMs(10.0f);
		QCOMPARE(rec->effectiveLatencyCompFrames(48000), f_cnt_t{480});

		QVERIFY(rec->startRecording(track, TimePos(0), 48000, tmpDir.path()));
		std::vector<SampleFrame> block(1000, SampleFrame{0.25f, 0.25f});
		rec->captureBlock(block.data(), 1000);
		QCOMPARE(rec->framesRecorded(), f_cnt_t{520}); // 1000 - 480 latency comp frames!

		// 3. splitTake with useTakeLanes = true places takes into Take Lanes 1..N
		RecordingResult splitRes = rec->splitTake(TimePos(0), false, true);
		QVERIFY(splitRes.ok);
		QVERIFY(splitRes.createdClip != nullptr);
		QCOMPARE(splitRes.createdClip->takeLane(), 1);
		QVERIFY(track->takeLanesExpanded());

		rec->stopRecording(false);
		rec->setLatencyOffsetMs(0.0f);
	}

	void auditRegressionsCountInTakeLanesAndStaleHandle()
	{
		QTemporaryDir tmpDir;
		QVERIFY(tmpDir.isValid());

		AudioEngine* ae = Engine::audioEngine();
		AudioRecorder* rec = ae->audioRecorder();
		Song* song = Engine::getSong();
		QVERIFY(ae && rec && song);

		// 1. Multi-take splitTake(..., true) + final stopRecording(true) assigns sequential lanes 1, 2, 3 (no skipped lanes)
		auto* takeTrack = dynamic_cast<SampleTrack*>(Track::create(Track::Type::Sample, song));
		QVERIFY(takeTrack != nullptr);
		takeTrack->setName("Sequential Takes");
		rec->setCountInBars(0);
		rec->setAutoThresholdEnabled(false);
		rec->setLatencyCompEnabled(false);

		std::vector<SampleFrame> blk(512, SampleFrame{0.3f, 0.3f});
		QVERIFY(rec->startRecording(takeTrack, TimePos(0), 48000, tmpDir.path()));
		rec->captureBlock(blk.data(), 512);
		RecordingResult t1 = rec->splitTake(TimePos(0), false, true);
		QVERIFY(t1.ok && t1.createdClip != nullptr);
		QCOMPARE(t1.createdClip->takeLane(), 1);

		rec->captureBlock(blk.data(), 512);
		RecordingResult t2 = rec->splitTake(TimePos(0), false, true);
		QVERIFY(t2.ok && t2.createdClip != nullptr);
		QCOMPARE(t2.createdClip->takeLane(), 2);

		rec->captureBlock(blk.data(), 512);
		RecordingResult t3 = rec->stopRecording(true);
		QVERIFY(t3.ok && t3.createdClip != nullptr);
		QCOMPARE(t3.createdClip->takeLane(), 3);
		QCOMPARE(takeTrack->numTakeLanes(), 3);

		// 2. Song::playAndRecord() count-in alignment:
		//    - Starting at bar 2 with 1-bar count-in rolls playhead back to bar 1 so recording punches in at bar 2
		for (Track* t : song->tracks())
		{
			if (auto* st = dynamic_cast<SampleTrack*>(t)) { st->setRecordArmed(false); }
		}
		auto* ciTrack = dynamic_cast<SampleTrack*>(Track::create(Track::Type::Sample, song));
		ciTrack->setRecordArmed(true);
		rec->setCountInBars(1);
		song->setPlayPos(2 * DefaultTicksPerBar, Song::PlayMode::Song);
		song->playAndRecord();
		QVERIFY(song->isRecording());
		QVERIFY(rec->isRecording());
		QCOMPARE(song->getPlayPos(Song::PlayMode::Song).getTicks(), DefaultTicksPerBar);
		RecordingResult stopped1 = rec->stopRecording(false);
		QCOMPARE(stopped1.startPos.getTicks(), 2 * DefaultTicksPerBar);
		song->stop();

		//    - Starting at bar 0 (Bar 1) with 1-bar count-in holds playhead parked during count-in and lands clip right on Bar 1 (tick 0)
		song->setPlayPos(0, Song::PlayMode::Song);
		song->playAndRecord();
		QVERIFY(rec->isRecording());
		QCOMPARE(song->getPlayPos(Song::PlayMode::Song).getTicks(), tick_t{0});
		RecordingResult stopped2 = rec->stopRecording(false);
		QCOMPARE(stopped2.startPos.getTicks(), tick_t{0});
		song->stop();
		rec->setCountInBars(0);
		rec->setLatencyCompEnabled(true);

		// 3. AudioEngine::removePlayHandle must NOT crash if given a stale/unregistered handle pointer
		auto* dummyPtr = reinterpret_cast<PlayHandle*>(static_cast<uintptr_t>(0x1234));
		ae->removePlayHandle(nullptr);
		ae->removePlayHandle(dummyPtr);
	}

	void loopRecordAutoTakeLanesAndAutoPunchInOut()
	{
		QTemporaryDir tmpDir;
		QVERIFY(tmpDir.isValid());

		AudioEngine* ae = Engine::audioEngine();
		AudioRecorder* rec = ae->audioRecorder();
		Song* song = Engine::getSong();
		QVERIFY(ae && rec && song);

		// 1. Loop-Record Auto-Take Lanes with zero-drop post-wrap carryover slicing
		auto* loopTrack = dynamic_cast<SampleTrack*>(Track::create(Track::Type::Sample, song));
		QVERIFY(loopTrack != nullptr);
		loopTrack->setName("Loop Auto Takes");
		rec->setCountInBars(0);
		rec->setAutoThresholdEnabled(false);
		rec->setLatencyCompEnabled(false);
		rec->setLoopAutoTakeLanes(true);

		QVERIFY(rec->startRecording(loopTrack, TimePos(0), 48000, tmpDir.path()));

		// Cycle 1: 1024 frames of +0.25f before wrap, then RT loop wrap occurs, then 256 carryover frames of -0.45f arrive before main thread polls
		std::vector<SampleFrame> take1Blk(1024, SampleFrame{0.25f, 0.25f});
		std::vector<SampleFrame> take2Carry(256, SampleFrame{-0.45f, -0.45f});
		rec->captureBlock(take1Blk.data(), 1024);
		rec->notifyLoopWrapRT(0);
		rec->captureBlock(take2Carry.data(), 256);

		// Main thread processes pending loop split -> Take 1 gets exact 1024 frames on Lane 1, Take 2 starts seeded with the 256 carryover frames!
		rec->processPendingTransportEvents();
		QVERIFY(rec->isRecording());
		QCOMPARE(loopTrack->numTakeLanes(), 1);
		QCOMPARE(rec->framesRecorded(), f_cnt_t{256});

		// Feed rest of Take 2 (768 frames) and stop -> Lane 2 has exact 1024 frames starting with -0.45f!
		std::vector<SampleFrame> take2Rest(768, SampleFrame{-0.45f, -0.45f});
		rec->captureBlock(take2Rest.data(), 768);
		RecordingResult finalTake = rec->stopRecording(true);
		QVERIFY(finalTake.ok);
		QCOMPARE(finalTake.framesRecorded, f_cnt_t{1024});
		QVERIFY(finalTake.createdClip != nullptr);
		QCOMPARE(finalTake.createdClip->takeLane(), 2);
		QCOMPARE(loopTrack->numTakeLanes(), 2);

		// Verify Take 1 was cleanly sliced to exact 1024 frames (+0.25f) and Take 2 starts with the carried-over -0.45f!
		auto* clip1 = dynamic_cast<SampleClip*>(loopTrack->getClip(0));
		QVERIFY(clip1 != nullptr);
		QCOMPARE(clip1->sample().sampleSize(), f_cnt_t{1024});
		QVERIFY(std::abs(clip1->sample().buffer().data()[1023][0] - 0.25f) < 1e-4f);
		QVERIFY(std::abs(finalTake.createdClip->sample().buffer().data()[0][0] - (-0.45f)) < 1e-4f);

		// 2. Auto Punch-In / Punch-Out with Pre-Roll:
		//    Punch window [Bar 1, Bar 2) while playhead starts at Bar 0 (pre-roll).
		for (Track* t : song->tracks())
		{
			if (auto* st = dynamic_cast<SampleTrack*>(t)) { st->setRecordArmed(false); }
		}
		auto* punchTrack = dynamic_cast<SampleTrack*>(Track::create(Track::Type::Sample, song));
		punchTrack->setName("Auto Punch Track");
		punchTrack->setRecordArmed(true);

		song->getTimeline(Song::PlayMode::Song).setLoopEnabled(false);
		rec->setPunchInOutEnabled(true);
		rec->setPunchRange(TimePos(DefaultTicksPerBar), TimePos(2 * DefaultTicksPerBar));
		song->setPlayPos(0, Song::PlayMode::Song);
		song->playAndRecord();

		QVERIFY(rec->isRecording());
		QVERIFY(rec->isWaitingForPunchIn());
		QVERIFY(!rec->isPunchActive());

		// During pre-roll (tick < Bar 1): captured blocks must NOT be written to disk!
		std::vector<SampleFrame> preRollBlk(512, SampleFrame{0.1f, 0.1f});
		rec->updateTransportTickRT(DefaultTicksPerBar / 2);
		rec->captureBlock(preRollBlk.data(), 512);
		QCOMPARE(rec->framesRecorded(), f_cnt_t{0});

		// Cross punch-in (Bar 1): recording punches in!
		std::vector<SampleFrame> punchBlk(512, SampleFrame{0.6f, 0.6f});
		rec->updateTransportTickRT(DefaultTicksPerBar);
		QVERIFY(rec->isPunchActive());
		QVERIFY(!rec->isWaitingForPunchIn());
		rec->captureBlock(punchBlk.data(), 512);
		QCOMPARE(rec->framesRecorded(), f_cnt_t{512});

		// Cross punch-out (Bar 2): gates off capture and triggers automatic punch-out finalization!
		rec->updateTransportTickRT(2 * DefaultTicksPerBar);
		QVERIFY(!rec->isPunchActive());
		rec->captureBlock(preRollBlk.data(), 512);
		QCOMPARE(rec->framesRecorded(), f_cnt_t{512}); // post-roll audio ignored!

		rec->processPendingTransportEvents();
		QVERIFY(!rec->isRecording());
		QVERIFY(!song->isRecording());
		QCOMPARE(punchTrack->numOfClips(), 1);
		auto* punchedClip = dynamic_cast<SampleClip*>(punchTrack->getClip(0));
		QVERIFY(punchedClip != nullptr);
		QCOMPARE(punchedClip->startPosition().getTicks(), DefaultTicksPerBar);
		QCOMPARE(punchedClip->sample().sampleSize(), f_cnt_t{512});

		song->stop();
		rec->setPunchInOutEnabled(false);
		rec->setPunchRange(TimePos(-1), TimePos(-1));
		rec->setLatencyCompEnabled(true);
	}

	void captureDeviceInterfaceFallback()
	{
		AudioEngine* ae = Engine::audioEngine();
		QVERIFY(ae && ae->audioDev());
		AudioDevice* dev = ae->audioDev();
		// Dummy backend exposes no capture devices and rejects hot-switching with a clear message
		QVERIFY(dev->availableCaptureDevices().isEmpty());
		QVERIFY(dev->currentCaptureDevice().isEmpty());
		QString err;
		QVERIFY(!dev->setCaptureDevice(QStringLiteral("Nonexistent Mic"), &err));
		QVERIFY(!err.isEmpty());
	}

	void bar1CountInMetronomeAndClipAlignment()
	{
		AudioEngine* ae = Engine::audioEngine();
		AudioRecorder* rec = ae ? ae->audioRecorder() : nullptr;
		Song* song = Engine::getSong();
		QVERIFY(ae && rec && song);

		// Ensure global Metronome is OFF — count-in must still fire audible clicks!
		song->metronome().setActive(false);
		QVERIFY(!song->metronome().active());

		for (Track* t : song->tracks())
		{
			if (auto* st = dynamic_cast<SampleTrack*>(t)) { st->setRecordArmed(false); }
		}
		auto* bar1Track = dynamic_cast<SampleTrack*>(Track::create(Track::Type::Sample, song));
		QVERIFY(bar1Track != nullptr);
		bar1Track->setName(QStringLiteral("Bar1 CountIn Track"));
		bar1Track->setRecordArmed(true);

		song->getTimeline(Song::PlayMode::Song).setLoopEnabled(false);
		rec->setPunchInOutEnabled(false);
		rec->setAutoThresholdEnabled(false);
		rec->setLatencyCompEnabled(false);
		rec->setCountInBars(1);

		song->setPlayPos(0, Song::PlayMode::Song);
		song->playAndRecord();

		QVERIFY(rec->isRecording());
		QVERIFY(rec->isInCountIn());
		QCOMPARE(song->getPlayPos(Song::PlayMode::Song).getTicks(), tick_t{0});

		// Step half a bar of output buffers: playhead must stay parked at Bar 1 (tick 0)
		// and forced count-in metronome clicks must be enqueued into AudioEngine.
		const int fpp = std::max(1, static_cast<int>(ae->framesPerPeriod()));
		const int framesPerBar = static_cast<int>(std::llround(Engine::framesPerTick() * DefaultTicksPerBar));
		const int halfBarPeriods = std::max(2, (framesPerBar / 2) / fpp);

		ae->clear();
		std::vector<float> renderBuf(static_cast<size_t>(fpp) * 2, 0.0f);
		InterleavedBufferView<float> renderView(renderBuf.data(), 2, static_cast<f_cnt_t>(fpp));
		bool sawMetronomeClick = false;
		for (int i = 0; i < halfBarPeriods; ++i)
		{
			ae->renderNextBuffer(renderView);
			for (const PlayHandle* ph : ae->playHandles())
			{
				if (ph && ph->type() == PlayHandle::Type::SamplePlayHandle)
				{
					sawMetronomeClick = true;
				}
			}
		}
		QVERIFY2(sawMetronomeClick, "Expected forced audible metronome click during Bar 1 count-in with global Metronome OFF");
		QCOMPARE(song->getPlayPos(Song::PlayMode::Song).getTicks(), tick_t{0});

		// Finish remaining count-in plus a quarter bar of real playback
		const int restPeriods = (framesPerBar / fpp) + 4;
		for (int i = 0; i < restPeriods; ++i)
		{
			ae->renderNextBuffer(renderView);
		}
		QVERIFY2(song->getPlayPos(Song::PlayMode::Song).getTicks() > 0,
			"Expected Song playhead to advance past Bar 1 once count-in finishes");

		// Count-in is now complete (renderNextBuffer already drove AudioRecorder through the 1-bar pre-roll).
		// Capture a 512-frame audio block, stop recording, and confirm the clip lands right on Bar 1 (tick 0).
		QVERIFY(!rec->isInCountIn());
		std::vector<SampleFrame> signal(512, SampleFrame{0.4f, 0.4f});
		rec->captureBlock(signal.data(), 512);

		song->stop();

		// Recorded clip must land right on Bar 1 (tick 0)!
		QCOMPARE(bar1Track->numOfClips(), 1);
		auto* clip = dynamic_cast<SampleClip*>(bar1Track->getClip(0));
		QVERIFY(clip != nullptr);
		QCOMPARE(clip->startPosition().getTicks(), tick_t{0});
		QVERIFY(clip->sample().sampleSize() >= f_cnt_t{512});
		const f_cnt_t n = clip->sample().sampleSize();
		QVERIFY(std::abs(clip->sample().buffer().data()[n - 1][0] - 0.4f) < 1e-4f);

		rec->setCountInBars(0);
		rec->setLatencyCompEnabled(true);
	}

	void inputPreProcessingChainAndFlowTags()
	{
		AudioEngine* ae = Engine::audioEngine();
		AudioRecorder* rec = ae->audioRecorder();
		QVERIFY(ae && rec);

		rec->resetInputStrip();
		const sample_rate_t sr = ae->inputSampleRate();
		const f_cnt_t fpp = ae->framesPerPeriod();
		QVERIFY(sr >= 22050 && fpp >= 64);

		// 1. DC Offset Removal: constant +0.5 DC decays near 0 while 1 kHz AC passes cleanly
		rec->setDcOffsetFilterEnabled(true);
		rec->setHpfFreqHz(0);
		rec->setPhaseInvertEnabled(false);
		rec->setInputGainDb(0.0f);
		rec->setInputChannelMode(InputChannelMode::Stereo);

		std::vector<SampleFrame> dcBlock(static_cast<size_t>(fpp), SampleFrame{0.5f, 0.5f});
		for (int p = 0; p < 120; ++p)
		{
			rec->captureBlock(dcBlock.data(), fpp);
		}
		QVERIFY2(std::abs(rec->monitorBuffer()[fpp - 1][0]) < 0.05f,
			qPrintable(QStringLiteral("DC offset did not decay: %1").arg(rec->monitorBuffer()[fpp - 1][0])));

		// 1 kHz sine passes DC blocker cleanly
		std::vector<SampleFrame> sine1k(static_cast<size_t>(fpp));
		for (f_cnt_t i = 0; i < fpp; ++i)
		{
			const float s = 0.5f * std::sin(2.0f * std::numbers::pi_v<float> * 1000.0f * static_cast<float>(i) / static_cast<float>(sr));
			sine1k[static_cast<size_t>(i)] = SampleFrame{s, s};
		}
		for (int p = 0; p < 4; ++p) { rec->captureBlock(sine1k.data(), fpp); }
		float acPeak = 0.0f;
		for (f_cnt_t i = 0; i < fpp; ++i) { acPeak = std::max(acPeak, std::abs(rec->monitorBuffer()[i][0])); }
		QVERIFY2(acPeak > 0.42f, qPrintable(QStringLiteral("1 kHz AC attenuated too much by DC blocker: %1").arg(acPeak)));

		// 2. Rumble HPF at 120 Hz attenuates 20 Hz sub-rumble while passing 1 kHz cleanly
		rec->setDcOffsetFilterEnabled(false);
		rec->setHpfFreqHz(120);
		float subPeak = 0.0f;
		for (int p = 0; p < 32; ++p)
		{
			std::vector<SampleFrame> sub20(static_cast<size_t>(fpp));
			for (f_cnt_t i = 0; i < fpp; ++i)
			{
				const int idx = p * fpp + i;
				const float s = 0.5f * std::sin(2.0f * std::numbers::pi_v<float> * 20.0f * static_cast<float>(idx) / static_cast<float>(sr));
				sub20[static_cast<size_t>(i)] = SampleFrame{s, s};
			}
			rec->captureBlock(sub20.data(), fpp);
			if (p == 31)
			{
				for (f_cnt_t i = 0; i < fpp; ++i) { subPeak = std::max(subPeak, std::abs(rec->monitorBuffer()[i][0])); }
			}
		}
		QVERIFY2(subPeak < 0.06f, qPrintable(QStringLiteral("20 Hz rumble not attenuated by 120 Hz HPF: %1").arg(subPeak)));

		// 3. Phase Invert flips polarity cleanly
		rec->setHpfFreqHz(0);
		rec->setPhaseInvertEnabled(true);
		std::vector<SampleFrame> posBlock(static_cast<size_t>(fpp), SampleFrame{0.35f, -0.25f});
		rec->captureBlock(posBlock.data(), fpp);
		QVERIFY(std::abs(rec->monitorBuffer()[0][0] - (-0.35f)) < 1e-4f);
		QVERIFY(std::abs(rec->monitorBuffer()[0][1] - 0.25f) < 1e-4f);

		// 4. Direct Monitor routes pre-processed live input directly to Master output
		rec->setPhaseInvertEnabled(false);
		rec->setDirectMonitorEnabled(true);
		std::vector<SampleFrame> monBlock(static_cast<size_t>(fpp), SampleFrame{0.3f, 0.3f});
		std::vector<float> renderOut(static_cast<size_t>(fpp) * 2, 0.0f);
		InterleavedBufferView<float> outView(renderOut.data(), 2, fpp);
		float monOutPeak = 0.0f;
		for (int p = 0; p < 3; ++p)
		{
			ae->pushInputFrames(monBlock.data(), fpp);
			ae->renderNextBuffer(outView);
			for (float v : renderOut) { monOutPeak = std::max(monOutPeak, std::abs(v)); }
		}
		QVERIFY2(monOutPeak > 0.2f, qPrintable(QStringLiteral("Direct Monitor did not mix into Master: %1").arg(monOutPeak)));
		rec->setDirectMonitorEnabled(false);

		// 5. XML round-trip persistence (<audioinput>)
		rec->setInputChannelMode(InputChannelMode::MonoLeft);
		rec->setInputGainDb(4.5f);
		rec->setDcOffsetFilterEnabled(true);
		rec->setHpfFreqHz(80);
		rec->setPhaseInvertEnabled(true);
		rec->setDirectMonitorEnabled(true);
		rec->setLatencyCompEnabled(false);
		rec->setLatencyOffsetMs(-6.25f);

		QDomDocument doc(QStringLiteral("test"));
		QDomElement root = doc.createElement(QStringLiteral("root"));
		doc.appendChild(root);
		rec->saveSettings(doc, root);

		rec->resetInputStrip();
		QCOMPARE(rec->isDcOffsetFilterEnabled(), false);
		QCOMPARE(rec->hpfFreqHz(), 0);
		QCOMPARE(rec->isPhaseInvertEnabled(), false);
		QCOMPARE(rec->isDirectMonitorEnabled(), false);

		const QDomElement loaded = root.firstChildElement(QStringLiteral("audioinput"));
		QVERIFY(!loaded.isNull());
		rec->loadSettings(loaded);
		QCOMPARE(rec->inputChannelMode(), InputChannelMode::MonoLeft);
		QVERIFY(std::abs(rec->inputGainDb() - 4.5f) < 0.01f);
		QCOMPARE(rec->isDcOffsetFilterEnabled(), true);
		QCOMPARE(rec->hpfFreqHz(), 80);
		QCOMPARE(rec->isPhaseInvertEnabled(), true);
		QCOMPARE(rec->isDirectMonitorEnabled(), true);
		QCOMPARE(rec->isLatencyCompEnabled(), false);
		QVERIFY(std::abs(rec->latencyOffsetMs() - (-6.25f)) < 0.01f);

		// 6. Irregular overlapping Flow Tag Spans (8-bar Verse + overlapping 2-bar Fill stay intact)
		rec->resetInputStrip();
		rec->setRetroCaptureEnabled(true);
		const uint64_t fBase = rec->retroWritePos();
		std::vector<SampleFrame> quiet(static_cast<size_t>(fpp), SampleFrame{0.05f, 0.05f});
		for (int b = 0; b < 8; ++b)
		{
			const tick_t t0 = b * DefaultTicksPerBar;
			const tick_t t1 = (b + 1) * DefaultTicksPerBar;
			rec->setRetroClockContextRT(static_cast<double>(b * 4), t0, true);
			rec->captureBlock(quiet.data(), fpp);
			// Verse runs continuously across all 8 blocks (clipTag 10, stateId 1)
			rec->recordFlowTagSliceRT(10, 1, t0, t1);
			// Irregular overlapping 2-bar Fill runs during blocks 3..4 (clipTag 20, stateId 2)
			if (b == 3 || b == 4)
			{
				rec->recordFlowTagSliceRT(20, 2, t0, t1);
			}
		}
		const uint64_t fEnd = rec->retroWritePos();
		const auto spans = rec->snapshotFlowTagSpans(fBase, fEnd);
		QCOMPARE(spans.size(), size_t{2});
		bool foundVerse = false;
		bool foundFill = false;
		for (const auto& sp : spans)
		{
			if (sp.clipTag == 10)
			{
				foundVerse = true;
				QCOMPARE(sp.stateId, uint32_t{1});
				QCOMPARE(sp.startRetroFrame, fBase);
				QCOMPARE(sp.endRetroFrame, fEnd);
				QCOMPARE(sp.startSongTick, tick_t{0});
				QCOMPARE(sp.endSongTick, tick_t{8 * DefaultTicksPerBar});
			}
			else if (sp.clipTag == 20)
			{
				foundFill = true;
				QCOMPARE(sp.stateId, uint32_t{2});
				QCOMPARE(sp.startSongTick, tick_t{3 * DefaultTicksPerBar});
				QCOMPARE(sp.endSongTick, tick_t{5 * DefaultTicksPerBar});
			}
		}
		QVERIFY(foundVerse && foundFill);

		// 7. HPF seqlock rapid frequency switching & IIR filter state reset on disable/re-enable (no NaN/ringing pop)
		rec->resetInputStrip();
		rec->setDcOffsetFilterEnabled(true);
		rec->setHpfFreqHz(40);
		std::vector<SampleFrame> dcStep(static_cast<size_t>(fpp), SampleFrame{0.75f, 0.75f});
		std::vector<SampleFrame> zeros(static_cast<size_t>(fpp), SampleFrame{0.0f, 0.0f});
		rec->captureBlock(dcStep.data(), fpp);
		rec->setHpfFreqHz(80);
		rec->captureBlock(dcStep.data(), fpp);
		rec->setHpfFreqHz(120);
		rec->captureBlock(dcStep.data(), fpp);
		// Verify finite output after rapid transitions
		for (f_cnt_t i = 0; i < rec->monitorFrames(); ++i)
		{
			QVERIFY(std::isfinite(rec->monitorBuffer()[i][0]));
			QVERIFY(std::isfinite(rec->monitorBuffer()[i][1]));
		}
		// Disable filters for 1 block -> IIR memory must zero cleanly, so re-enabling on pure silence produces exact 0
		rec->setDcOffsetFilterEnabled(false);
		rec->setHpfFreqHz(0);
		rec->captureBlock(zeros.data(), fpp);
		rec->setDcOffsetFilterEnabled(true);
		rec->setHpfFreqHz(120);
		rec->captureBlock(zeros.data(), fpp);
		float residualPeak = 0.0f;
		for (f_cnt_t i = 0; i < rec->monitorFrames(); ++i)
		{
			residualPeak = std::max(residualPeak, std::abs(rec->monitorBuffer()[i][0]));
		}
		QVERIFY2(residualPeak < 1e-6f, qPrintable(QStringLiteral("Stale IIR memory leaked on re-enable: %1").arg(residualPeak)));

		// 8. Atomic endPos reported identically by copyRetrospectiveFrames & computeRetrospectivePeaks
		rec->resetInputStrip();
		rec->setLatencyCompEnabled(true);
		rec->setLatencyOffsetMs(10.0f);
		std::vector<SampleFrame> copied;
		uint64_t copyEndPos = 0;
		QVERIFY(rec->copyRetrospectiveFrames(copied, fpp, nullptr, &copyEndPos));
		std::vector<float> peaks;
		uint64_t peakEndPos = 0;
		QVERIFY(rec->computeRetrospectivePeaks(peaks, 32, fpp, nullptr, &peakEndPos));
		QCOMPARE(copyEndPos, peakEndPos);
		QVERIFY(copyEndPos > 0);

		// 9. Input volume fader -inf (-60 dB) and Input Mute produce exact silence
		rec->resetInputStrip();
		rec->setInputGainDb(-60.0f);
		rec->captureBlock(dcStep.data(), fpp);
		QVERIFY(rec->monitorBuffer()[0][0] == 0.0f);
		rec->setInputGainDb(0.0f);
		rec->setInputMuted(true);
		rec->captureBlock(dcStep.data(), fpp);
		QVERIFY(rec->monitorBuffer()[0][0] == 0.0f);
		rec->setInputMuted(false);

		rec->resetInputStrip();
	}

	void multiTrackCompGroupsAndTakeLanes()
	{
		QTemporaryDir tmpDir;
		QVERIFY(tmpDir.isValid());

		Song* song = Engine::getSong();
		QVERIFY(song != nullptr);

		// Helper to create a valid 2-bar WAV file
		auto makeWav = [&](const QString& name, float amp) -> QString {
			const QString path = tmpDir.filePath(name);
			const int sr = 48000;
			const int frames = sr * 2; // 2 seconds (~1 bar at 120 BPM)
			std::vector<SampleFrame> buf(static_cast<size_t>(frames), SampleFrame{amp, amp});
			auto sb = std::make_shared<SampleBuffer>(buf.data(), frames, sr);
			QFile f(path);
			if (f.open(QIODevice::WriteOnly))
			{
				// Write minimal 16-bit stereo PCM WAV
				const uint32_t dataBytes = static_cast<uint32_t>(frames * 2 * 2);
				const uint32_t riffSize = 36 + dataBytes;
				QByteArray hdr;
				hdr.append("RIFF", 4);
				hdr.append(reinterpret_cast<const char*>(&riffSize), 4);
				hdr.append("WAVEfmt ", 8);
				const uint32_t fmtSize = 16;
				const uint16_t audioFmt = 1, channels = 2, blockAlign = 4, bitsPerSample = 16;
				const uint32_t sampleRate = static_cast<uint32_t>(sr);
				const uint32_t byteRate = sampleRate * blockAlign;
				hdr.append(reinterpret_cast<const char*>(&fmtSize), 4);
				hdr.append(reinterpret_cast<const char*>(&audioFmt), 2);
				hdr.append(reinterpret_cast<const char*>(&channels), 2);
				hdr.append(reinterpret_cast<const char*>(&sampleRate), 4);
				hdr.append(reinterpret_cast<const char*>(&byteRate), 4);
				hdr.append(reinterpret_cast<const char*>(&blockAlign), 2);
				hdr.append(reinterpret_cast<const char*>(&bitsPerSample), 2);
				hdr.append("data", 4);
				hdr.append(reinterpret_cast<const char*>(&dataBytes), 4);
				f.write(hdr);
				std::vector<int16_t> pcm(static_cast<size_t>(frames * 2), static_cast<int16_t>(amp * 30000.0f));
				f.write(reinterpret_cast<const char*>(pcm.data()), static_cast<qint64>(dataBytes));
				f.close();
			}
			return path;
		};

		const QString wavA1 = makeWav("a_take1.wav", 0.2f);
		const QString wavA2 = makeWav("a_take2.wav", 0.5f);
		const QString wavB1 = makeWav("b_take1.wav", 0.3f);
		const QString wavB2 = makeWav("b_take2.wav", 0.6f);
		const QString wavC1 = makeWav("c_take1.wav", 0.4f);

		auto* trackA = dynamic_cast<SampleTrack*>(Track::create(Track::Type::Sample, song));
		auto* trackB = dynamic_cast<SampleTrack*>(Track::create(Track::Type::Sample, song));
		auto* trackC = dynamic_cast<SampleTrack*>(Track::create(Track::Type::Sample, song));
		QVERIFY(trackA && trackB && trackC);
		trackA->setName("Vocals Main");
		trackB->setName("Vocals Double");
		trackC->setName("Guitar Solo");

		// 1. Assign Track A and Track B to Comp Group 1; Track C remains ungrouped (0)
		trackA->setCompGroup(1);
		trackB->setCompGroup(1);
		QCOMPARE(trackA->compGroup(), 1);
		QCOMPARE(trackB->compGroup(), 1);
		QCOMPARE(trackC->compGroup(), 0);
		QCOMPARE(trackA->compGroupPeers().size(), size_t{2});
		QCOMPARE(trackC->compGroupPeers().size(), size_t{0});

		// 2. Add 2 takes to Track A & Track B, 1 take to Track C
		SampleClip* a1 = trackA->addTakeClip(wavA1, TimePos(0), 1);
		SampleClip* a2 = trackA->addTakeClip(wavA2, TimePos(0), 2);
		SampleClip* b1 = trackB->addTakeClip(wavB1, TimePos(0), 1);
		SampleClip* b2 = trackB->addTakeClip(wavB2, TimePos(0), 2);
		SampleClip* c1 = trackC->addTakeClip(wavC1, TimePos(0), 1);
		QVERIFY(a1 && a2 && b1 && b2 && c1);
		a1->changeLength(TimePos(DefaultTicksPerBar * 2));
		a2->changeLength(TimePos(DefaultTicksPerBar * 2));
		b1->changeLength(TimePos(DefaultTicksPerBar * 2));
		b2->changeLength(TimePos(DefaultTicksPerBar * 2));
		c1->changeLength(TimePos(DefaultTicksPerBar * 2));

		// Before Lane 0 has clips, activeAudibleTakeLane() falls back to highest take lane (2)
		QVERIFY(!trackA->hasCompLaneClips());
		QCOMPARE(trackA->activeAudibleTakeLane(), 2);

		// 3. Linked expand/collapse across Group 1 (Track C unaffected)
		trackA->setTakeLanesExpanded(true);
		QVERIFY(trackA->takeLanesExpanded());
		QVERIFY(trackB->takeLanesExpanded());
		QVERIFY(!trackC->takeLanesExpanded());

		// 4. Linked Solo across Group 1 (Track C unaffected)
		trackA->setSoloTakeLane(1);
		QCOMPARE(trackA->soloTakeLane(), 1);
		QCOMPARE(trackB->soloTakeLane(), 1);
		QCOMPARE(trackC->soloTakeLane(), -1);
		QCOMPARE(trackA->activeAudibleTakeLane(), 1);

		// 5. Phase-locked swipe comping from Take 2 on Bar 1..2 syncs Track B too
		SampleClip* compA = trackA->compRegionFromTake(2, TimePos(0), TimePos(DefaultTicksPerBar));
		QVERIFY(compA != nullptr);
		QCOMPARE(compA->takeLane(), 0);
		QVERIFY(trackA->hasCompLaneClips());
		QVERIFY(trackB->hasCompLaneClips());
		QVERIFY(!trackC->hasCompLaneClips());

		// 6. 1-click useWholeTakeLane(1) clears solo and promotes Take 1 to Lane 0 on both A & B
		SampleClip* wholeA = trackA->useWholeTakeLane(1);
		QVERIFY(wholeA != nullptr);
		QCOMPARE(trackA->soloTakeLane(), -1);
		QCOMPARE(trackB->soloTakeLane(), -1);
		QCOMPARE(trackA->activeAudibleTakeLane(), 0);
		QCOMPARE(trackB->activeAudibleTakeLane(), 0);

		// 7. XML save/load round-trip preserves comp_group
		QDomDocument doc;
		QDomElement el = doc.createElement("sampletrack");
		trackA->saveTrackSpecificSettings(doc, el, false);
		QCOMPARE(el.attribute("comp_group").toInt(), 1);
		auto* trackRestored = dynamic_cast<SampleTrack*>(Track::create(Track::Type::Sample, song));
		QVERIFY(trackRestored != nullptr);
		trackRestored->loadTrackSpecificSettings(el);
		QCOMPARE(trackRestored->compGroup(), 1);
		// Remove restored track from group before flatten test
		trackRestored->setCompGroup(0);

		// 8. Flatten Comp removes all takes (lane > 0) and collapses lanes on both A & B
		trackA->flattenComp();
		QCOMPARE(trackA->numTakeLanes(), 0);
		QCOMPARE(trackB->numTakeLanes(), 0);
		QVERIFY(trackA->hasCompLaneClips());
		QVERIFY(trackB->hasCompLaneClips());
		QVERIFY(!trackA->takeLanesExpanded());
		QVERIFY(!trackB->takeLanesExpanded());
		// Track C was ungrouped, so its Take 1 is untouched
		QCOMPARE(trackC->numTakeLanes(), 1);
	}
};

QTEST_GUILESS_MAIN(AudioRecorderTest)
#include "AudioRecorderTest.moc"
