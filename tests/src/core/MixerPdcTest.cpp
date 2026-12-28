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
#include <cstdlib>
#include <new>
#include <vector>

#include <QCoreApplication>
#include <QDir>
#include <QDomDocument>
#include <QtTest>

#include "AudioBuffer.h"
#include "AudioBusHandle.h"
#include "AudioEngine.h"
#include "ClapManager.h"
#include "ClapPluginInstance.h"
#include "DelayLine.h"
#include "Effect.h"
#include "EffectChain.h"
#include "EffectControls.h"
#include "Engine.h"
#include "Instrument.h"
#include "InstrumentTrack.h"
#include "Mixer.h"
#include "PlayHandle.h"
#include "PluginFactory.h"
#include "Song.h"

namespace
{
thread_local bool g_trackRtAllocs = false;
thread_local size_t g_rtAllocCount = 0;

struct RtAllocGuard
{
	RtAllocGuard()
	{
		g_rtAllocCount = 0;
		g_trackRtAllocs = true;
	}
	~RtAllocGuard()
	{
		g_trackRtAllocs = false;
	}
	size_t count() const { return g_rtAllocCount; }
};
} // namespace

void* operator new(std::size_t size)
{
	if (g_trackRtAllocs) { ++g_rtAllocCount; }
	if (void* p = std::malloc(size == 0 ? 1 : size)) { return p; }
	throw std::bad_alloc();
}

void operator delete(void* ptr) noexcept
{
	std::free(ptr);
}

void operator delete(void* ptr, std::size_t) noexcept
{
	std::free(ptr);
}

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

	void testFullGraphInstrumentAndTrackFxPdc()
	{
		Mixer* mixer = Engine::mixer();
		AudioEngine* ae = Engine::audioEngine();
		mixer->clear();

		// 1. Real ClapInstrument (64-sample latency) + Track FX (32-sample latency) = 96 samples on track bus
		auto* song = Engine::getSong();
		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		QVERIFY(track != nullptr);

		Plugin::Descriptor::SubPluginFeatures::Key synthKey(nullptr, QStringLiteral("OpenLoops Test Sine Synth"));
		synthKey.attributes[QStringLiteral("id")] = QStringLiteral("org.openloops.test.sine_synth");
		Instrument* inst = track->loadInstrument(QStringLiteral("clapinstrument"), &synthKey);
		QVERIFY(inst != nullptr);
		QCOMPARE(inst->latencySamples(), f_cnt_t{64});

		track->audioBusHandle()->effects()->appendEffect(new LatencyTestEffect(track->audioBusHandle()->effects(), 32));
		QCOMPARE(track->audioBusHandle()->latencySamples(), f_cnt_t{96});

		// Parallel 0-latency AudioBusHandle also routing to Master (channel 0)
		AudioBusHandle parallelBus(QStringLiteral("ParallelZeroLatBus"), false);
		parallelBus.setNextMixerChannel(0);

		mixer->recalculateLatencyCompensation();
		QCOMPARE(mixer->totalLatencySamples(), f_cnt_t{96});
		QCOMPARE(track->audioBusHandle()->pdcDelaySamples(), f_cnt_t{0});
		QCOMPARE(parallelBus.pdcDelaySamples(), f_cnt_t{96});

		// Clean up track before impulse alignment sub-test
		delete track;
		mixer->recalculateLatencyCompensation();
		QCOMPARE(mixer->totalLatencySamples(), f_cnt_t{0});

		// 2. End-to-end sample-exact impulse alignment across two AudioBusHandles via AudioEngine::renderNextPeriod()
		class ImpulsePlayHandle : public PlayHandle
		{
		public:
			explicit ImpulsePlayHandle(AudioBusHandle* bus)
				: PlayHandle(PlayHandle::Type::SamplePlayHandle)
			{
				setAudioBusHandle(bus);
				setUsesBuffer(true);
			}
			void play(SampleFrame* buf) override
			{
				const f_cnt_t fpp = Engine::audioEngine()->framesPerPeriod();
				for (f_cnt_t i = 0; i < fpp; ++i) { buf[i] = SampleFrame{0.0f, 0.0f}; }
				if (!m_fired)
				{
					buf[0] = SampleFrame{1.0f, 1.0f};
					m_fired = true;
				}
			}
			bool isFinished() const override { return m_fired; }
			bool isFromTrack(const Track*) const override { return false; }
		private:
			bool m_fired = false;
		};

		AudioBusHandle delayedBus(QStringLiteral("DelayedTrackBus"), true);
		delayedBus.setNextMixerChannel(0);
		delayedBus.effects()->appendEffect(new LatencyTestEffect(delayedBus.effects(), 48));

		// Note: parallelBus is still alive and routed to channel 0 with 0 latency
		mixer->recalculateLatencyCompensation();
		QCOMPARE(delayedBus.latencySamples(), f_cnt_t{48});
		QCOMPARE(delayedBus.pdcDelaySamples(), f_cnt_t{0});
		QCOMPARE(parallelBus.pdcDelaySamples(), f_cnt_t{48});

		QVERIFY(ae->addPlayHandle(new ImpulsePlayHandle(&delayedBus)));
		QVERIFY(ae->addPlayHandle(new ImpulsePlayHandle(&parallelBus)));

		// Hold change mutex so background AudioDummy thread doesn't consume periods concurrently.
		// AudioEngine double-buffers output (renderNextPeriod returns previous period's buffer),
		// so render 3 periods and collect periods 1 and 2 (corresponding to render cycles 0 and 1).
		std::vector<SampleFrame> rendered;
		{
			auto lockGuard = ae->requestChangesGuard();
			ae->renderNextPeriod(); // cycle 0 written to writeBuf; returns prior silent readBuf
			for (int c = 0; c < 2; ++c)
			{
				auto span = ae->renderNextPeriod();
				rendered.insert(rendered.end(), span.begin(), span.end());
			}
		}
		ae->reclaimRetiredPlayHandles();

		// Both AudioBusHandles must align at sample 48 and sum coherently to 2.0f
		for (size_t i = 0; i < rendered.size(); ++i)
		{
			const float expected = (i == 48) ? 2.0f : 0.0f;
			QVERIFY2(std::abs(rendered[i][0] - expected) < 1e-5f,
				qPrintable(QString("Full-graph bus PDC mismatch at sample %1: got %2 expected %3")
					.arg(i).arg(rendered[i][0]).arg(expected)));
		}

		mixer->clear();
	}

	void testSidechainRoutingAndPdcAlignment()
	{
		Mixer* mixer = Engine::mixer();
		mixer->clear();

		const f_cnt_t fpp = Engine::audioEngine()->framesPerPeriod();
		const int kickIdx = mixer->createChannel();
		const int bassIdx = mixer->createChannel();
		MixerChannel* kick = mixer->mixerChannel(kickIdx);
		MixerChannel* bass = mixer->mixerChannel(bassIdx);

		// Kick (40-sample latency) sends sidechain-only to Bass (no send to Master -> zero audio bleed)
		mixer->deleteChannelSend(kickIdx, 0);
		MixerRoute* scRoute = mixer->createChannelSend(kickIdx, bassIdx, 1.0f, /*isSidechain=*/true);
		QVERIFY(scRoute != nullptr);
		QVERIFY(scRoute->isSidechain());

		kick->m_fxChain.appendEffect(new LatencyTestEffect(&kick->m_fxChain, 40));

		// Bass runs real 2-input-bus CLAP Sidechain Ducker (org.openloops.test.sidechain_ducker)
		EffectKey scKey(nullptr, QStringLiteral("OpenLoops Test Sidechain Ducker"));
		scKey.attributes[QStringLiteral("id")] = QStringLiteral("org.openloops.test.sidechain_ducker");
		Effect* ducker = Effect::instantiate(QStringLiteral("clapeffect"), &bass->m_fxChain, &scKey);
		QVERIFY2(ducker != nullptr && ducker->isOkay(), "Failed to instantiate CLAP sidechain ducker");
		bass->m_fxChain.appendEffect(ducker);

		mixer->recalculateLatencyCompensation();
		QCOMPARE(kick->outputLatencySamples(), f_cnt_t{40});
		QCOMPARE(bass->inputArrivalLatencySamples(), f_cnt_t{40});
		QCOMPARE(bass->directPdcDelaySamples(), f_cnt_t{40});
		QCOMPARE(scRoute->pdcDelaySamples(), f_cnt_t{0});
		QCOMPARE(mixer->totalLatencySamples(), f_cnt_t{40});

		// Feed constant 1.0f into Bass and a single 1.0f Kick impulse at t = 0
		AudioBuffer constOne(fpp);
		constOne.allocateInterleavedBuffer();
		std::fill(constOne.buffer(0).begin(), constOne.buffer(0).end(), 1.0f);
		std::fill(constOne.buffer(1).begin(), constOne.buffer(1).end(), 1.0f);
		toInterleaved(constOne.groupBuffers(0), constOne.interleavedBuffer());
		constOne.updateAllSilenceFlags();

		std::vector<SampleFrame> rendered;
		{
			auto lockGuard = Engine::audioEngine()->requestChangesGuard();
			for (int period = 0; period < 2; ++period)
			{
				mixer->prepareMasterMix();
				if (period == 0)
				{
					auto kickImpulse = makeImpulseBuffer(fpp, 0, 1.0f, 1.0f);
					mixer->mixToChannel(kickImpulse, kickIdx);
				}
				mixer->mixToChannel(constOne, bassIdx);

				std::vector<SampleFrame> out(static_cast<size_t>(fpp), SampleFrame{0.0f, 0.0f});
				mixer->masterMix(out.data());
				rendered.insert(rendered.end(), out.begin(), out.end());
			}
		}

		// Samples 0..39: Bass delayed by 40 samples (PDC) -> 0.0f
		// Sample 40: Kick's 40-sample-delayed impulse arrives via sidechain -> ducks Bass to 0.0f!
		// Samples 41..: Unducked Bass -> 1.0f!
		for (size_t i = 0; i < rendered.size(); ++i)
		{
			const float expected = (i <= 40) ? 0.0f : 1.0f;
			QVERIFY2(std::abs(rendered[i][0] - expected) < 1e-5f,
				qPrintable(QString("Sidechain PDC mismatch at sample %1: got %2 expected %3")
					.arg(i).arg(rendered[i][0]).arg(expected)));
		}

		// Verify XML save/load round-trip preserves sidechain="1"
		QDomDocument doc;
		QDomElement root = doc.createElement("mixer");
		doc.appendChild(root);
		mixer->saveSettings(doc, root);

		mixer->clear();
		mixer->loadSettings(root);
		QCOMPARE(mixer->numChannels(), mix_ch_t{3});
		MixerRoute* reloadedSc = findRoute(mixer->mixerChannel(1), mixer->mixerChannel(2));
		QVERIFY(reloadedSc != nullptr);
		QVERIFY(reloadedSc->isSidechain());

		mixer->clear();
	}

	void testZeroHeapAllocationsOnSteadyStateRtPath()
	{
		Mixer* mixer = Engine::mixer();
		mixer->clear();

		const f_cnt_t fpp = Engine::audioEngine()->framesPerPeriod();
		const int ch1Idx = mixer->createChannel();
		const int ch2Idx = mixer->createChannel();
		mixer->mixerChannel(ch1Idx)->m_fxChain.appendEffect(
			new LatencyTestEffect(&mixer->mixerChannel(ch1Idx)->m_fxChain, 32));

		// Also create and activate a real CLAP plugin instance
		auto clapFx = Engine::getClapManager()->createInstance("org.openloops.test.gain_fx");
		QVERIFY(clapFx != nullptr);
		QVERIFY(clapFx->activate(48000.0, 1, static_cast<uint32_t>(fpp)));
		QVERIFY(clapFx->startProcessing());
		const auto params = clapFx->queryParams();
		QCOMPARE(params.size(), size_t{1});

		DelayLine dl;
		dl.setDelay(64);
		std::vector<SampleFrame> inBuf(static_cast<size_t>(fpp), SampleFrame{0.25f, -0.25f});
		std::vector<SampleFrame> outBuf(static_cast<size_t>(fpp), SampleFrame{0.0f, 0.0f});

		// Pause background AudioDummy and warm up steady-state buffers before measuring RT allocations
		{
			auto lockGuard = Engine::audioEngine()->requestChangesGuard();
			mixer->prepareMasterMix();
			mixer->masterMix(outBuf.data());
			clapFx->process(inBuf.data(), outBuf.data(), static_cast<uint32_t>(fpp));
			dl.process(inBuf.data(), outBuf.data(), fpp);

			// Now assert ZERO heap allocations on steady-state RT hot paths
			RtAllocGuard guard;
			for (int iter = 0; iter < 4; ++iter)
			{
				// 1. Lock-free CLAP event push + sort + process
				clapFx->setParamValue(params[0].id, 1.5, 4);
				clapFx->setParamValue(params[0].id, 1.25, 0);
				clapFx->pushNoteOn(0, 60, 0.8, -1, 2);
				clapFx->process(inBuf.data(), outBuf.data(), static_cast<uint32_t>(fpp));

				// 2. PDC DelayLine processing
				dl.process(inBuf.data(), outBuf.data(), fpp);

				// 3. Full-graph Mixer PDC recalculation + prepareMasterMix
				mixer->prepareMasterMix();
			}
			QCOMPARE(guard.count(), size_t{0});
		}

		(void)ch2Idx;
		mixer->clear();
	}

	void testPreFaderCueBusExternalOutputAndXmlRoundTrip()
	{
		Mixer* mixer = Engine::mixer();
		auto* ae = Engine::audioEngine();
		mixer->clear();

		const f_cnt_t fpp = ae->framesPerPeriod();
		const int deckIdx = mixer->createChannel();
		const int cueIdx = mixer->createChannel();
		MixerChannel* deck = mixer->mixerChannel(deckIdx);
		MixerChannel* cue = mixer->mixerChannel(cueIdx);
		deck->m_name = QStringLiteral("Deck A");
		cue->m_name = QStringLiteral("Cue");

		// Cue bus does NOT feed Master; it outputs directly to hardware Out 3-4 (pair 1) + JACK port
		mixer->deleteChannelSend(cueIdx, 0);
		cue->setExternalOutputPair(1);
		cue->setExportJackPort(true);

		// Deck A sends post-fader to Master (0) AND pre-fader to Cue
		mixer->createChannelSend(deckIdx, 0, 1.0f, false, false);
		MixerRoute* pfRoute = mixer->createChannelSend(deckIdx, cueIdx, 0.75f, false, /*isPreFader=*/true);
		QVERIFY(pfRoute != nullptr);
		QVERIFY(pfRoute->isPreFader());

		// Pull Deck A fader to 0.0 AND mute Deck A -> Master MUST be silent, Cue (Out 3-4 & JACK) MUST get 0.75f!
		deck->m_volumeModel.setValue(0.0f);
		deck->m_muteModel.setValue(true);

		SampleFrame* aux1Write = ae->auxOutputWriteBuffer(1);
		QVERIFY(aux1Write != nullptr);
		std::fill_n(aux1Write, static_cast<size_t>(fpp), SampleFrame{0.0f, 0.0f});

		std::vector<SampleFrame> masterOut(static_cast<size_t>(fpp), SampleFrame{0.0f, 0.0f});
		{
			auto lockGuard = ae->requestChangesGuard();
			mixer->prepareMasterMix();
			auto imp = makeImpulseBuffer(fpp, 4, 1.0f, 0.5f);
			mixer->mixToChannel(imp, deckIdx);
			mixer->masterMix(masterOut.data());
		}

		// Master (Out 1-2) must remain silent
		for (f_cnt_t f = 0; f < fpp; ++f)
		{
			QVERIFY2(std::abs(masterOut[static_cast<size_t>(f)][0]) < 1e-6f, "Master should be silent when Deck A is muted");
		}
		// Cue (Out 3-4) must receive pre-fader impulse scaled by 0.75f
		QVERIFY2(std::abs(aux1Write[4][0] - 0.75f) < 1e-5f,
			qPrintable(QString("Expected Cue Out 3-4 L=0.75, got %1").arg(aux1Write[4][0])));
		QVERIFY2(std::abs(aux1Write[4][1] - 0.375f) < 1e-5f,
			qPrintable(QString("Expected Cue Out 3-4 R=0.375, got %1").arg(aux1Write[4][1])));

		// JACK exported bus buffer must also contain the exact rendered Cue signal after swap
		mixer->swapBusOutputBuffers();
		const auto& jackRead = cue->exportedBusReadBuffer();
		QVERIFY(static_cast<f_cnt_t>(jackRead.size()) >= fpp);
		QVERIFY2(std::abs(jackRead[4][0] - 0.75f) < 1e-5f,
			qPrintable(QString("Expected JACK Cue L=0.75, got %1").arg(jackRead[4][0])));

		// Verify XML save/load round-trip preserves pre_fader, ext_out_pair, and jack_port
		QDomDocument doc;
		QDomElement root = doc.createElement(QStringLiteral("mixer"));
		doc.appendChild(root);
		mixer->saveSettings(doc, root);

		mixer->clear();
		mixer->loadSettings(root);

		QVERIFY(mixer->numChannels() > cueIdx);
		QCOMPARE(mixer->mixerChannel(cueIdx)->externalOutputPair(), 1);
		QCOMPARE(mixer->mixerChannel(cueIdx)->exportJackPort(), true);
		MixerRoute* reloadedRoute = mixer->channelSendRoute(deckIdx, cueIdx);
		QVERIFY(reloadedRoute != nullptr);
		QVERIFY(reloadedRoute->isPreFader());
		QVERIFY(std::abs(reloadedRoute->amount()->value() - 0.75f) < 1e-4f);

		// Verify Pre-FX tap (bypasses 20-sample latency FX on Deck A), per-send mono/pan, and per-send mute
		MixerChannel* deck2 = mixer->mixerChannel(deckIdx);
		deck2->m_fxChain.appendEffect(new LatencyTestEffect(&deck2->m_fxChain, 20));
		reloadedRoute->setTapPoint(MixerRoute::TapPoint::PreFx);
		reloadedRoute->amount()->setInitValue(1.0f);
		reloadedRoute->setMono(true);
		reloadedRoute->setPan(100.0f); // hard right -> L=0, R=mono(1.0, 0.0)=0.5
		reloadedRoute->setMuted(false);

		std::fill_n(aux1Write, static_cast<size_t>(fpp), SampleFrame{0.0f, 0.0f});
		{
			auto lockGuard = ae->requestChangesGuard();
			mixer->prepareMasterMix();
			auto imp = makeImpulseBuffer(fpp, 4, 1.0f, 0.0f);
			mixer->mixToChannel(imp, deckIdx);
			mixer->masterMix(masterOut.data());
		}
		// Pre-FX tap arrives at sample 4 (NOT delayed by the 20-sample FX), mono-summed to 0.5 and panned hard right
		QVERIFY2(std::abs(aux1Write[4][0]) < 1e-5f,
			qPrintable(QString("Expected Pre-FX hard-right L=0, got %1").arg(aux1Write[4][0])));
		QVERIFY2(std::abs(aux1Write[4][1] - 0.5f) < 1e-5f,
			qPrintable(QString("Expected Pre-FX mono+hard-right R=0.5, got %1").arg(aux1Write[4][1])));

		// Muting the individual send silences Cue while preserving level
		reloadedRoute->setMuted(true);
		std::fill_n(aux1Write, static_cast<size_t>(fpp), SampleFrame{0.0f, 0.0f});
		{
			auto lockGuard = ae->requestChangesGuard();
			mixer->prepareMasterMix();
			auto imp = makeImpulseBuffer(fpp, 4, 1.0f, 1.0f);
			mixer->mixToChannel(imp, deckIdx);
			mixer->masterMix(masterOut.data());
		}
		QVERIFY(std::abs(aux1Write[4][0]) < 1e-6f && std::abs(aux1Write[4][1]) < 1e-6f);

		// XML round-trip of Pre-FX + muted + pan + mono
		QDomDocument doc2;
		QDomElement root2 = doc2.createElement(QStringLiteral("mixer"));
		doc2.appendChild(root2);
		mixer->saveSettings(doc2, root2);
		mixer->clear();
		mixer->loadSettings(root2);

		MixerRoute* r2 = mixer->channelSendRoute(deckIdx, cueIdx);
		QVERIFY(r2 != nullptr);
		QVERIFY(r2->isPreFx());
		QVERIFY(r2->isMuted());
		QVERIFY(r2->isMono());
		QVERIFY(std::abs(r2->pan() - 100.0f) < 1e-3f);

		mixer->clear();
	}
};

QTEST_GUILESS_MAIN(MixerPdcTest)
#include "MixerPdcTest.moc"
