/*
 * MixerPdcTest.cpp - End-to-end verification of Automatic DAG PDC, CLAP latency,
 *                    and RT-safe PlayHandle retirement in OpenLoops Studio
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
#include <cmath>
#include <vector>

#include <QCoreApplication>
#include <QDir>
#include <QtTest>

#include "AudioBuffer.h"
#include "AudioBusHandle.h"
#include "AudioEngine.h"
#include "ClapManager.h"
#include "DelayLine.h"
#include "Effect.h"
#include "EffectChain.h"
#include "EffectControls.h"
#include "Engine.h"
#include "Mixer.h"
#include "PlayHandle.h"
#include "PluginFactory.h"

using namespace lmms;

namespace
{

class DummyTestEffectControls : public EffectControls
{
public:
	explicit DummyTestEffectControls(Effect* eff) : EffectControls(eff) {}
	int controlCount() override { return 0; }
	gui::EffectControlDialog* createView() override { return nullptr; }
	void saveSettings(QDomDocument&, QDomElement&) override {}
	void loadSettings(const QDomElement&) override {}
	QString nodeName() const override { return QStringLiteral("dummytestfxcontrols"); }
};

//! Deterministic test effect that introduces an exact N-sample DSP delay and reports it via latencySamples().
class LatencyTestEffect : public Effect
{
public:
	LatencyTestEffect(Model* parent, f_cnt_t latencySamples)
		: Effect(&s_desc, parent, nullptr)
		, m_controls(this)
		, m_latency(latencySamples)
	{
		m_delay.setDelay(latencySamples);
	}

	ProcessStatus processImpl(SampleFrame* buf, const f_cnt_t frames) override
	{
		m_delay.process(buf, buf, frames);
		return m_delay.hasBufferedSignal() ? ProcessStatus::Continue : ProcessStatus::ContinueIfNotQuiet;
	}

	EffectControls* controls() override { return &m_controls; }
	f_cnt_t latencySamples() const override { return m_latency; }

private:
	static inline Plugin::Descriptor s_desc{
		"latency_test_fx",
		"Latency Test FX",
		"Test latency-introducing effect",
		"OpenLoops Test",
		0x0100,
		Plugin::Type::Effect,
		nullptr,
		nullptr,
		nullptr
	};

	DummyTestEffectControls m_controls;
	f_cnt_t m_latency = 0;
	DelayLine m_delay;
};

//! Custom non-NotePlayHandle PlayHandle that finishes after one play() call and counts destructor invocations.
class CountingPlayHandle : public PlayHandle
{
public:
	CountingPlayHandle(AudioBusHandle* bus, std::atomic<int>& destroyedCounter)
		: PlayHandle(PlayHandle::Type::SamplePlayHandle)
		, m_destroyedCounter(destroyedCounter)
	{
		setAudioBusHandle(bus);
		setUsesBuffer(false);
	}

	~CountingPlayHandle() override
	{
		m_destroyedCounter.fetch_add(1, std::memory_order_acq_rel);
	}

	void play(SampleFrame* /*buffer*/) override
	{
		m_finished.store(true, std::memory_order_release);
	}

	bool isFinished() const override
	{
		return m_finished.load(std::memory_order_acquire);
	}

	bool isFromTrack(const Track* /*track*/) const override
	{
		return false;
	}

private:
	std::atomic<bool> m_finished{false};
	std::atomic<int>& m_destroyedCounter;
};

AudioBuffer makeImpulseBuffer(f_cnt_t frames, f_cnt_t impulseIndex, float leftVal, float rightVal)
{
	AudioBuffer buf(frames);
	buf.allocateInterleavedBuffer();
	buf.silenceAllChannels();
	if (impulseIndex >= 0 && impulseIndex < frames)
	{
		buf.buffer(0)[impulseIndex] = leftVal;
		buf.buffer(1)[impulseIndex] = rightVal;
		toInterleaved(buf.groupBuffers(0), buf.interleavedBuffer());
		buf.updateAllSilenceFlags();
	}
	return buf;
}

MixerRoute* findRoute(MixerChannel* from, MixerChannel* to)
{
	for (MixerRoute* r : from->m_sends)
	{
		if (r->receiver() == to) { return r; }
	}
	return nullptr;
}

} // namespace

class MixerPdcTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		qputenv("OPENLOOPS_DISABLE_RPC", "1");
		QDir::addSearchPath("plugins", QCoreApplication::applicationDirPath() + "/../plugins");
		Engine::init(true);

		const QString clapDir = QCoreApplication::applicationDirPath() + "/clap_test_plugins";
		Engine::getClapManager()->scanDirectory(clapDir);
		getPluginFactory()->discoverPlugins();
	}

	void cleanupTestCase()
	{
		Engine::destroy();
	}

	void testDelayLineSampleExact()
	{
		constexpr f_cnt_t period = 128;

		// Case 1: zero delay (pass-through, in-place)
		{
			DelayLine dl;
			dl.setDelay(0);
			QCOMPARE(dl.delaySamples(), f_cnt_t{0});
			QVERIFY(!dl.hasBufferedSignal());

			std::vector<SampleFrame> buf(period, SampleFrame{0.0f, 0.0f});
			buf[5] = SampleFrame{0.75f, -0.25f};
			dl.process(buf.data(), buf.data(), period);
			QCOMPARE(buf[5][0], 0.75f);
			QCOMPARE(buf[5][1], -0.25f);
			QVERIFY(!dl.hasBufferedSignal());
		}

		// Case 2: sub-period delay (32 samples, in-place)
		{
			DelayLine dl;
			dl.setDelay(32);
			std::vector<SampleFrame> buf(period, SampleFrame{0.0f, 0.0f});
			buf[10] = SampleFrame{1.0f, 0.5f};
			dl.process(buf.data(), buf.data(), period);
			for (f_cnt_t i = 0; i < period; ++i)
			{
				const float expectedL = (i == 42) ? 1.0f : 0.0f;
				const float expectedR = (i == 42) ? 0.5f : 0.0f;
				QCOMPARE(buf[i][0], expectedL);
				QCOMPARE(buf[i][1], expectedR);
			}
			QVERIFY(!dl.hasBufferedSignal());
		}

		// Case 3: multi-period delay (300 samples across 128-frame periods)
		{
			DelayLine dl;
			dl.setDelay(300);
			std::vector<SampleFrame> allOut;
			for (int p = 0; p < 4; ++p)
			{
				std::vector<SampleFrame> buf(period, SampleFrame{0.0f, 0.0f});
				if (p == 0) { buf[7] = SampleFrame{0.9f, -0.4f}; }
				dl.process(buf.data(), buf.data(), period);
				allOut.insert(allOut.end(), buf.begin(), buf.end());
				if (p < 2)
				{
					QVERIFY(dl.hasBufferedSignal());
				}
			}
			QVERIFY(!dl.hasBufferedSignal());
			for (size_t i = 0; i < allOut.size(); ++i)
			{
				const float expectedL = (i == 307) ? 0.9f : 0.0f;
				const float expectedR = (i == 307) ? -0.4f : 0.0f;
				QCOMPARE(allOut[i][0], expectedL);
				QCOMPARE(allOut[i][1], expectedR);
			}
		}
	}

	void testParallelBusPdcAlignment()
	{
		Mixer* mixer = Engine::mixer();
		mixer->clear();

		const f_cnt_t fpp = Engine::audioEngine()->framesPerPeriod();
		const int ch1Idx = mixer->createChannel();
		const int ch2Idx = mixer->createChannel();
		MixerChannel* master = mixer->mixerChannel(0);
		MixerChannel* ch1 = mixer->mixerChannel(ch1Idx);
		MixerChannel* ch2 = mixer->mixerChannel(ch2Idx);

		// Channel 1 gets a 64-sample latency effect; Channel 2 has 0 latency
		ch1->m_fxChain.appendEffect(new LatencyTestEffect(&ch1->m_fxChain, 64));

		mixer->recalculateLatencyCompensation();
		QCOMPARE(ch1->outputLatencySamples(), f_cnt_t{64});
		QCOMPARE(ch2->outputLatencySamples(), f_cnt_t{0});
		QCOMPARE(mixer->totalLatencySamples(), f_cnt_t{64});
		QCOMPARE(master->directPdcDelaySamples(), f_cnt_t{64});

		MixerRoute* r1 = findRoute(ch1, master);
		MixerRoute* r2 = findRoute(ch2, master);
		QVERIFY(r1 != nullptr);
		QVERIFY(r2 != nullptr);
		QCOMPARE(r1->pdcDelaySamples(), f_cnt_t{0});
		QCOMPARE(r2->pdcDelaySamples(), f_cnt_t{64});

		// Feed identical impulses at sample 0 into both channels and render 2 periods
		std::vector<SampleFrame> rendered;
		for (int period = 0; period < 2; ++period)
		{
			mixer->prepareMasterMix();
			if (period == 0)
			{
				auto imp1 = makeImpulseBuffer(fpp, 0, 1.0f, 0.5f);
				auto imp2 = makeImpulseBuffer(fpp, 0, 1.0f, 0.5f);
				mixer->mixToChannel(imp1, ch1Idx);
				mixer->mixToChannel(imp2, ch2Idx);
			}
			std::vector<SampleFrame> out(static_cast<size_t>(fpp), SampleFrame{0.0f, 0.0f});
			mixer->masterMix(out.data());
			rendered.insert(rendered.end(), out.begin(), out.end());
		}

		// Both impulses must arrive at sample 64 and sum coherently to [2.0, 1.0]
		for (size_t i = 0; i < rendered.size(); ++i)
		{
			const float expectedL = (i == 64) ? 2.0f : 0.0f;
			const float expectedR = (i == 64) ? 1.0f : 0.0f;
			QVERIFY2(std::abs(rendered[i][0] - expectedL) < 1e-5f,
				qPrintable(QString("L mismatch at sample %1: got %2 expected %3").arg(i).arg(rendered[i][0]).arg(expectedL)));
			QVERIFY2(std::abs(rendered[i][1] - expectedR) < 1e-5f,
				qPrintable(QString("R mismatch at sample %1: got %2 expected %3").arg(i).arg(rendered[i][1]).arg(expectedR)));
		}

		mixer->clear();
	}

	void testDiamondDagAndDirectMasterPdc()
	{
		Mixer* mixer = Engine::mixer();
		mixer->clear();

		const f_cnt_t fpp = Engine::audioEngine()->framesPerPeriod();
		const int ch1Idx = mixer->createChannel();
		const int ch2Idx = mixer->createChannel();
		const int ch3Idx = mixer->createChannel();
		MixerChannel* master = mixer->mixerChannel(0);
		MixerChannel* ch1 = mixer->mixerChannel(ch1Idx);
		MixerChannel* ch2 = mixer->mixerChannel(ch2Idx);
		MixerChannel* ch3 = mixer->mixerChannel(ch3Idx);

		// Build diamond DAG: ch1 -> ch2 (40 samples) -> Master, ch1 -> ch3 (10 samples) -> Master
		mixer->deleteChannelSend(ch1Idx, 0);
		mixer->createChannelSend(ch1Idx, ch2Idx, 1.0f);
		mixer->createChannelSend(ch1Idx, ch3Idx, 1.0f);

		auto* fx2 = new LatencyTestEffect(&ch2->m_fxChain, 40);
		auto* fx3 = new LatencyTestEffect(&ch3->m_fxChain, 10);
		ch2->m_fxChain.appendEffect(fx2);
		ch3->m_fxChain.appendEffect(fx3);

		mixer->recalculateLatencyCompensation();
		QCOMPARE(ch1->outputLatencySamples(), f_cnt_t{0});
		QCOMPARE(ch2->outputLatencySamples(), f_cnt_t{40});
		QCOMPARE(ch3->outputLatencySamples(), f_cnt_t{10});
		QCOMPARE(mixer->totalLatencySamples(), f_cnt_t{40});
		QCOMPARE(master->directPdcDelaySamples(), f_cnt_t{40});
		QCOMPARE(findRoute(ch2, master)->pdcDelaySamples(), f_cnt_t{0});
		QCOMPARE(findRoute(ch3, master)->pdcDelaySamples(), f_cnt_t{30});

		// Feed impulse at sample 0 into ch1 AND directly into Master (3 total paths to Master)
		std::vector<SampleFrame> rendered;
		for (int period = 0; period < 2; ++period)
		{
			mixer->prepareMasterMix();
			if (period == 0)
			{
				auto impBus = makeImpulseBuffer(fpp, 0, 1.0f, 1.0f);
				auto impDirect = makeImpulseBuffer(fpp, 0, 1.0f, 1.0f);
				mixer->mixToChannel(impBus, ch1Idx);
				mixer->mixToChannel(impDirect, 0);
			}
			std::vector<SampleFrame> out(static_cast<size_t>(fpp), SampleFrame{0.0f, 0.0f});
			mixer->masterMix(out.data());
			rendered.insert(rendered.end(), out.begin(), out.end());
		}

		// All 3 paths must align at sample 40 with exact amplitude 3.0
		for (size_t i = 0; i < rendered.size(); ++i)
		{
			const float expected = (i == 40) ? 3.0f : 0.0f;
			QVERIFY2(std::abs(rendered[i][0] - expected) < 1e-5f,
				qPrintable(QString("Diamond DAG L mismatch at sample %1: got %2 expected %3").arg(i).arg(rendered[i][0]).arg(expected)));
			QVERIFY2(std::abs(rendered[i][1] - expected) < 1e-5f,
				qPrintable(QString("Diamond DAG R mismatch at sample %1: got %2 expected %3").arg(i).arg(rendered[i][1]).arg(expected)));
		}

		// Dynamic recalculation when ch2's effect chain is bypassed
		ch2->m_fxChain.setEnabled(false);
		mixer->recalculateLatencyCompensation();
		QCOMPARE(ch2->outputLatencySamples(), f_cnt_t{0});
		QCOMPARE(mixer->totalLatencySamples(), f_cnt_t{10});
		QCOMPARE(findRoute(ch2, master)->pdcDelaySamples(), f_cnt_t{10});
		QCOMPARE(findRoute(ch3, master)->pdcDelaySamples(), f_cnt_t{0});
		QCOMPARE(master->directPdcDelaySamples(), f_cnt_t{10});

		mixer->clear();
	}

	void testClapEffectLatencyIntegration()
	{
		Mixer* mixer = Engine::mixer();
		mixer->clear();

		const int ch1Idx = mixer->createChannel();
		MixerChannel* ch1 = mixer->mixerChannel(ch1Idx);

		EffectKey key(nullptr, QStringLiteral("OpenLoops Test Gain"));
		key.attributes[QStringLiteral("id")] = QStringLiteral("org.openloops.test.gain_fx");

		Effect* clapFx = Effect::instantiate(QStringLiteral("clapeffect"), &ch1->m_fxChain, &key);
		QVERIFY2(clapFx != nullptr, "Failed to instantiate clapeffect plugin");
		QVERIFY2(clapFx->isOkay(), "ClapEffect failed to initialize org.openloops.test.gain_fx");
		QCOMPARE(clapFx->latencySamples(), f_cnt_t{32});

		ch1->m_fxChain.appendEffect(clapFx);
		mixer->recalculateLatencyCompensation();

		QCOMPARE(ch1->m_fxChain.latencySamples(), f_cnt_t{32});
		QCOMPARE(ch1->outputLatencySamples(), f_cnt_t{32});
		QCOMPARE(mixer->totalLatencySamples(), f_cnt_t{32});
		QCOMPARE(mixer->mixerChannel(0)->directPdcDelaySamples(), f_cnt_t{32});

		mixer->clear();
	}

	void testRtSafePlayHandleRetirement()
	{
		AudioEngine* ae = Engine::audioEngine();
		AudioBusHandle testBus(QStringLiteral("RtRetireTestBus"), false);
		std::atomic<int> destroyedCount{0};

		auto* handle = new CountingPlayHandle(&testBus, destroyedCount);
		QVERIFY(ae->addPlayHandle(handle));

		// Render one period (runs renderStageNoteSetup -> Instruments -> Effects -> Mix with s_renderingThread == true).
		// CountingPlayHandle marks itself finished in play(), so renderStageEffects() retires it without calling delete.
		ae->renderNextPeriod();

		QCOMPARE(destroyedCount.load(std::memory_order_acquire), 0);

		// Now reclaim on the non-RT thread: destructor must run exactly once
		ae->reclaimRetiredPlayHandles();
		QCOMPARE(destroyedCount.load(std::memory_order_acquire), 1);

		// Calling reclaim again is a safe no-op
		ae->reclaimRetiredPlayHandles();
		QCOMPARE(destroyedCount.load(std::memory_order_acquire), 1);
	}
};

QTEST_GUILESS_MAIN(MixerPdcTest)
#include "MixerPdcTest.moc"
