/*
 * WaveForgeTest.cpp - Unit & integration tests for WaveForge wavetable synth,
 *                     2D Morph Pad, 8-Step Wave Sequencer, Smart Mutate,
 *                     Audio-to-Wavetable Forge, and full .xpf Modulator/MIDI FX/FX presets.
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

#include <QApplication>
#include <QCoreApplication>
#include <QDir>
#include <QDomDocument>
#include <QFileInfo>
#include <QMouseEvent>
#include <QPushButton>
#include <QTest>

#include <cmath>
#include <memory>
#include <numbers>
#include <vector>

#include "AudioEngine.h"
#include "ConfigManager.h"
#include "Effect.h"
#include "EffectChain.h"
#include "EffectControls.h"
#include "Engine.h"
#include "Instrument.h"
#include "InstrumentTrack.h"
#include "MidiFx.h"
#include "ModulatorRack.h"
#include "PluginFactory.h"
#include "PluginView.h"
#include "Song.h"
#include "Track.h"
#include "plugins/WaveForge/WaveForgeDsp.h"

using namespace lmms;

namespace
{

double rmsOf(const std::vector<SampleFrame>& buf, int start = 0)
{
	double sum = 0.0;
	const int n = std::max(1, static_cast<int>(buf.size()) - start);
	for (size_t i = static_cast<size_t>(start); i < buf.size(); ++i)
	{
		sum += 0.5 * (static_cast<double>(buf[i][0]) * buf[i][0] + static_cast<double>(buf[i][1]) * buf[i][1]);
	}
	return std::sqrt(sum / static_cast<double>(n));
}

} // namespace

class WaveForgeTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		qputenv("OPENLOOPS_DISABLE_RPC", "1");
		QDir::addSearchPath(QStringLiteral("plugins"), QCoreApplication::applicationDirPath() + QStringLiteral("/../plugins"));
		ConfigManager::inst()->setValue("app", "configured", "1");
		ConfigManager::inst()->setValue("audioengine", "audiodev", "Dummy (no sound output)");
		ConfigManager::inst()->setValue("mixer", "audiodev", "Dummy (no sound output)");
		ConfigManager::inst()->setValue("mixer", "mididev", "Dummy (no MIDI support)");
		Engine::init(true);
		getPluginFactory()->discoverPlugins();
	}

	void cleanupTestCase()
	{
		if (auto* song = Engine::getSong())
		{
			song->clearProject();
		}
		Engine::destroy();
	}

	void factoryBanksWarpModesFilterAndUnison()
	{
		constexpr double sr = 48000.0;
		constexpr int frames = 1024;
		std::array<WaveForgeWavetableBank, WaveForgeTableBuilder::kFactoryBankCount> banks{};
		for (int i = 0; i < WaveForgeTableBuilder::kFactoryBankCount; ++i)
		{
			WaveForgeTableBuilder::buildFactoryBank(i, banks[static_cast<size_t>(i)]);
			// Verify normalized finite frames & wrap guard sample
			for (int f = 0; f < WaveForgeWavetableBank::kNumFrames; ++f)
			{
				for (int m = 0; m < WaveForgeWavetableBank::kNumMips; ++m)
				{
					const auto& tbl = banks[static_cast<size_t>(i)].mips[static_cast<size_t>(f)][static_cast<size_t>(m)];
					QCOMPARE(tbl[WaveForgeWavetableBank::kTableSize], tbl[0]);
					QVERIFY(std::isfinite(tbl[0]) && std::isfinite(tbl[256]));
				}
			}
		}

		// Sweep all 8 warp modes and all 7 filter modes with stereo unison
		for (int wm = 0; wm < 8; ++wm)
		{
			WaveForgeDsp dsp;
			WaveForgeDsp::Params p;
			p.bankA = &banks[static_cast<size_t>(wm % 6)];
			p.bankB = &banks[static_cast<size_t>((wm + 1) % 6)];
			p.oscAPos = 0.45f;
			p.oscBPos = 0.65f;
			p.oscAWarpMode = static_cast<WaveForgeWarpMode>(wm);
			p.oscAWarpAmt = 0.55f;
			p.oscAUnison = 5;
			p.oscADetune = 0.35f;
			p.oscASpread = 0.85f;
			p.filterMode = static_cast<WaveForgeFilterMode>(wm % 7);
			p.filterCutoffHz = (p.filterMode == WaveForgeFilterMode::Hp12 || p.filterMode == WaveForgeFilterMode::Hp24)
				? 160.0f
				: 2400.0f;
			p.filterRes = 0.35f;
			p.filterDriveDb = 4.0f;

			dsp.noteOn(1, 220.0f, 0.9f, 0.0f);
			std::vector<SampleFrame> out(frames);
			dsp.render(out.data(), frames, sr, 120.0, p);
			QCOMPARE(dsp.activeVoices(), 1);
			double stereoDiff = 0.0;
			for (const auto& f : out)
			{
				QVERIFY(std::isfinite(f[0]) && std::isfinite(f[1]));
				stereoDiff += std::abs(f[0] - f[1]);
			}
			QVERIFY2(rmsOf(out, 64) > 0.02, qPrintable(QStringLiteral("Warp mode %1 silent").arg(wm)));
			QVERIFY2(stereoDiff > 0.1, qPrintable(QStringLiteral("Unison stereo spread collapsed in mode %1").arg(wm)));
		}
	}

	void morphPadAndWaveSequencerDynamics()
	{
		constexpr double sr = 48000.0;
		WaveForgeWavetableBank bankA{};
		WaveForgeWavetableBank bankB{};
		WaveForgeTableBuilder::buildFactoryBank(0, bankA);
		WaveForgeTableBuilder::buildFactoryBank(4, bankB);

		// 1. 2D Morph Pad (Warp x Filter mode): Y=0.05 (open) vs Y=0.95 (dark)
		auto renderMorphY = [&](float my) {
			WaveForgeDsp dsp;
			WaveForgeDsp::Params p;
			p.bankA = &bankA;
			p.bankB = &bankB;
			p.oscAPos = 0.5f;
			p.morphMode = WaveForgeMorphMode::WarpXFilter;
			p.morphX = 0.65f;
			p.morphY = my;
			p.filterMode = WaveForgeFilterMode::Lp24;
			p.filterCutoffHz = 1200.0f;
			p.filterEnvAmt = 0.0f;
			dsp.noteOn(1, 220.0f, 0.9f, 0.0f);
			std::vector<SampleFrame> buf(2048);
			dsp.render(buf.data(), 2048, sr, 120.0, p);
			return buf;
		};
		const auto brightBuf = renderMorphY(0.05f);
		const auto darkBuf = renderMorphY(0.95f);
		double diffEnergy = 0.0;
		for (size_t i = 256; i < brightBuf.size(); ++i)
		{
			diffEnergy += std::abs(brightBuf[i][0] - darkBuf[i][0]);
		}
		QVERIFY2(diffEnergy > 15.0, qPrintable(QStringLiteral("2D Morph Pad had negligible timbre impact: %1").arg(diffEnergy)));

		// 2. Tempo-Synced 8-Step Wave Sequencer advances across steps cleanly
		WaveForgeDsp seqDsp;
		WaveForgeDsp::Params sp;
		sp.bankA = &bankA;
		sp.bankB = &bankB;
		sp.wseqEnabled = true;
		sp.wseqSteps = 8;
		sp.wseqRateIdx = 5; // 1/16 @ 120 BPM = 8 steps/sec -> 6000 samples/step @ 48 kHz
		sp.wseqGlide = 0.25f;
		sp.wseqTarget = WaveForgeSeqTarget::OscABPos;
		seqDsp.noteOn(1, 220.0f, 0.9f, 0.0f);
		std::vector<SampleFrame> blk(1500);
		int maxStepSeen = 0;
		for (int b = 0; b < 16; ++b)
		{
			seqDsp.render(blk.data(), static_cast<int>(blk.size()), sr, 120.0, sp);
			maxStepSeen = std::max(maxStepSeen, seqDsp.activeSeqStep());
		}
		QVERIFY2(maxStepSeen >= 3, qPrintable(QStringLiteral("Wave Sequencer did not advance steps: max=%1").arg(maxStepSeen)));
	}

	void audioToWavetableForgeAndMultiCycleCapture()
	{
		// Single-cycle waveform extraction
		std::vector<float> singleCycle(256);
		for (size_t i = 0; i < singleCycle.size(); ++i)
		{
			const float t = static_cast<float>(i) / static_cast<float>(singleCycle.size());
			singleCycle[i] = 0.7f * std::sin(2.0f * std::numbers::pi_v<float> * t)
				+ 0.3f * std::sin(6.0f * std::numbers::pi_v<float> * t);
		}
		WaveForgeWavetableBank singleBank{};
		QVERIFY(WaveForgeTableBuilder::buildBankFromAudio(singleCycle.data(), singleCycle.size(), 48000.0, singleBank));

		// Multi-cycle synthetic live vocal/synth capture (16384 samples @ 220 Hz)
		constexpr double sr = 48000.0;
		std::vector<float> liveMic(16384);
		for (size_t i = 0; i < liveMic.size(); ++i)
		{
			const float ph = 2.0f * std::numbers::pi_v<float> * 220.0f * static_cast<float>(i) / static_cast<float>(sr);
			const float morph = static_cast<float>(i) / static_cast<float>(liveMic.size());
			liveMic[i] = 0.6f * std::sin(ph) + (0.2f + 0.35f * morph) * std::sin(ph * 3.0f);
		}
		WaveForgeWavetableBank micBank{};
		QVERIFY(WaveForgeTableBuilder::buildBankFromAudio(liveMic.data(), liveMic.size(), sr, micBank));

		WaveForgeDsp dsp;
		WaveForgeDsp::Params p;
		p.bankA = &micBank;
		p.bankB = &singleBank;
		p.oscAPos = 0.6f;
		p.oscALevel = 0.9f;
		p.oscBLevel = 0.4f;
		dsp.noteOn(1, 220.0f, 0.9f, 0.0f);
		std::vector<SampleFrame> out(1024);
		dsp.render(out.data(), 1024, sr, 120.0, p);
		QVERIFY(rmsOf(out, 64) > 0.03);
	}

	void v2PerVoiceModMatrixCombFilterBypassAndHarmonicBuilder()
	{
		constexpr double sr = 48000.0;
		WaveForgeWavetableBank bankA{};
		WaveForgeWavetableBank bankB{};
		WaveForgeTableBuilder::buildFactoryBank(0, bankA);
		WaveForgeTableBuilder::buildFactoryBank(4, bankB);

		// 1. All 10 warp modes (including Asym & Quantize) + Comb+/Comb- + Tube/Fold Pre/Post Drive + 8-voice unison
		for (int wm : {8, 9})
		{
			for (int fm : {7, 8})
			{
				WaveForgeDsp dsp;
				WaveForgeDsp::Params p;
				p.bankA = &bankA;
				p.bankB = &bankB;
				p.oscAWarpMode = static_cast<WaveForgeWarpMode>(wm);
				p.oscAWarpAmt = 0.6f;
				p.oscAUnison = 8;
				p.oscADetune = 0.3f;
				p.oscABlend = 0.8f;
				p.oscAPhaseRand = 0.5f;
				p.filterMode = static_cast<WaveForgeFilterMode>(fm);
				p.filterCutoffHz = 220.0f;
				p.filterRes = 0.78f;
				p.filterDriveDb = 9.0f;
				p.filterDriveMode = (fm == 7) ? WaveForgeDriveMode::Tube : WaveForgeDriveMode::Fold;
				p.filterDrivePost = (wm == 9);
				dsp.noteOn(1, 220.0f, 0.9f, 0.0f);
				std::vector<SampleFrame> out(2048);
				dsp.render(out.data(), 2048, sr, 128.0, p);
				for (const auto& f : out)
				{
					QVERIFY(std::isfinite(f[0]) && std::isfinite(f[1]));
				}
				QVERIFY2(rmsOf(out, 128) > 0.02,
					qPrintable(QStringLiteral("Comb/Warp v2 silent: wm=%1 fm=%2").arg(wm).arg(fm)));
			}
		}

		// 2. Phase Random = 0% produces identical phase-locked bass attacks across separate notes
		{
			auto renderPhaseLocked = [&]() {
				WaveForgeDsp dsp;
				dsp.setUnisonPhaseRandom(0.0f, 0.0f);
				WaveForgeDsp::Params p;
				p.bankA = &bankA;
				p.oscAUnison = 4;
				p.oscADetune = 0.25f;
				p.oscAPhaseRand = 0.0f;
				p.oscBLevel = 0.0f;
				p.subLevel = 0.0f;
				dsp.noteOn(1, 110.0f, 0.9f, 0.0f);
				std::vector<SampleFrame> out(512);
				dsp.render(out.data(), 512, sr, 140.0, p);
				return out;
			};
			const auto a = renderPhaseLocked();
			const auto b = renderPhaseLocked();
			double maxDelta = 0.0;
			for (size_t i = 0; i < a.size(); ++i)
			{
				maxDelta = std::max(maxDelta, static_cast<double>(std::abs(a[i][0] - b[i][0])));
			}
			QVERIFY2(maxDelta < 1e-6, qPrintable(QStringLiteral("Phase Random=0 not deterministic: %1").arg(maxDelta)));
		}

		// 3. Sub Direct Out (subBypassFilter) bypasses heavily closed LP24 filter
		{
			auto renderSub = [&](bool bypass) {
				WaveForgeDsp dsp;
				WaveForgeDsp::Params p;
				p.bankA = &bankA;
				p.oscALevel = 0.0f;
				p.oscBLevel = 0.0f;
				p.subLevel = 0.9f;
				p.subOctave = -1;
				p.subBypassFilter = bypass;
				p.filterMode = WaveForgeFilterMode::Lp24;
				p.filterCutoffHz = 30.0f;
				p.filterKeytrack = 0.0f;
				p.filterEnvAmt = 0.0f;
				dsp.noteOn(1, 220.0f, 1.0f, 0.0f);
				std::vector<SampleFrame> out(2048);
				dsp.render(out.data(), 2048, sr, 120.0, p);
				return rmsOf(out, 256);
			};
			const double filteredRms = renderSub(false);
			const double directRms = renderSub(true);
			QVERIFY2(directRms > filteredRms * 5.0 && directRms > 0.15,
				qPrintable(QStringLiteral("Sub Direct Out failed: direct=%1 vs filtered=%2").arg(directRms).arg(filteredRms)));
		}

		// 4. Per-Voice Mod Matrix (Velocity -> Cutoff, LFO1 -> Cutoff, ENV3 -> PitchAll) + Noise/Transient modes
		{
			auto renderWithVel = [&](float vel) {
				WaveForgeDsp dsp;
				WaveForgeDsp::Params p;
				p.bankA = &bankA;
				p.oscAPos = 0.5f;
				p.oscBLevel = 0.0f;
				p.subLevel = 0.0f;
				p.filterMode = WaveForgeFilterMode::Lp24;
				p.filterCutoffHz = 180.0f;
				p.filterEnvAmt = 0.0f;
				p.modMatrix[0] = {WaveForgeModSource::Velocity, WaveForgeModDest::FilterCutoff, 0.85f};
				p.modMatrix[1] = {WaveForgeModSource::Lfo1, WaveForgeModDest::OscAPos, 0.35f};
				p.modMatrix[2] = {WaveForgeModSource::Env3, WaveForgeModDest::PitchAll, 0.5f};
				p.lfo[0].shape = WaveForgeLfoShape::SampleHold;
				p.lfo[0].sync = true;
				p.lfo[0].rateSyncIdx = 6;
				dsp.noteOn(1, 220.0f, vel, 0.0f);
				std::vector<SampleFrame> out(2048);
				dsp.render(out.data(), 2048, sr, 140.0, p);
				return out;
			};
			const auto soft = renderWithVel(0.25f);
			const auto hard = renderWithVel(1.0f);
			// Measure high-frequency energy via first-difference RMS (normalized by overall RMS)
			auto brightness = [](const std::vector<SampleFrame>& buf) {
				double diffSq = 0.0, sigSq = 1e-12;
				for (size_t i = 256; i < buf.size(); ++i)
				{
					const double d = buf[i][0] - buf[i - 1][0];
					diffSq += d * d;
					sigSq += static_cast<double>(buf[i][0]) * buf[i][0];
				}
				return std::sqrt(diffSq / sigSq);
			};
			QVERIFY2(brightness(hard) > brightness(soft) * 1.4,
				qPrintable(QStringLiteral("Vel->Cutoff Mod Matrix failed: hard=%1 soft=%2").arg(brightness(hard)).arg(brightness(soft))));

			// Noise modes: Colored, White, Pink, Transient
			for (int nm = 0; nm <= 3; ++nm)
			{
				WaveForgeDsp dsp;
				WaveForgeDsp::Params p;
				p.bankA = &bankA;
				p.oscALevel = 0.0f;
				p.oscBLevel = 0.0f;
				p.subLevel = 0.0f;
				p.noiseLevel = 0.85f;
				p.noiseMode = static_cast<WaveForgeNoiseMode>(nm);
				p.noiseBypassFilter = true;
				dsp.noteOn(1, 220.0f, 1.0f, 0.0f);
				std::vector<SampleFrame> out(1024);
				dsp.render(out.data(), 1024, sr, 120.0, p);
				QVERIFY2(rmsOf(out, 16) > 0.01, qPrintable(QStringLiteral("Noise mode %1 silent").arg(nm)));
			}
		}

		// 5. 32-Partial Additive Harmonic Builder
		{
			std::array<float, WaveForgeDsp::kHarmonicCount> partials{};
			partials[0] = 1.0f;
			partials[2] = 0.6f;
			partials[4] = 0.35f;
			partials[7] = 0.25f;
			WaveForgeWavetableBank harmBank{};
			QVERIFY(WaveForgeTableBuilder::buildBankFromHarmonics(partials.data(), static_cast<int>(partials.size()), harmBank));
			WaveForgeDsp dsp;
			WaveForgeDsp::Params p;
			p.bankA = &harmBank;
			p.oscAPos = 0.5f;
			p.oscALevel = 0.9f;
			p.oscBLevel = 0.0f;
			p.subLevel = 0.0f;
			dsp.noteOn(1, 220.0f, 0.9f, 0.0f);
			std::vector<SampleFrame> out(1024);
			dsp.render(out.data(), 1024, sr, 120.0, p);
			QVERIFY(rmsOf(out, 64) > 0.05);
		}
	}

	void v21MacrosMonoLegatoGlideAndScalaMicrotuning()
	{
		constexpr double sr = 48000.0;
		WaveForgeWavetableBank bankA{};
		WaveForgeTableBuilder::buildFactoryBank(0, bankA);

		// 1. Named Macros (Macro1..4) modulate filter cutoff smoothly
		{
			auto renderWithMacro = [&](float mVal) {
				WaveForgeDsp dsp;
				WaveForgeDsp::Params p;
				p.bankA = &bankA;
				p.oscAPos = 0.5f;
				p.oscBLevel = 0.0f;
				p.subLevel = 0.0f;
				p.filterMode = WaveForgeFilterMode::Lp24;
				p.filterCutoffHz = 220.0f;
				p.filterEnvAmt = 0.0f;
				p.modMatrix[0] = {WaveForgeModSource::Macro1, WaveForgeModDest::FilterCutoff, 0.9f};
				p.macros[0] = mVal;
				dsp.noteOn(1, 220.0f, 0.9f, 0.0f);
				std::vector<SampleFrame> out(2048);
				dsp.render(out.data(), 2048, sr, 120.0, p);
				return out;
			};
			auto brightness = [](const std::vector<SampleFrame>& buf) {
				double diffSq = 0.0, sigSq = 1e-12;
				for (size_t i = 512; i < buf.size(); ++i)
				{
					const double d = buf[i][0] - buf[i - 1][0];
					diffSq += d * d;
					sigSq += static_cast<double>(buf[i][0]) * buf[i][0];
				}
				return std::sqrt(diffSq / sigSq);
			};
			const auto closed = renderWithMacro(0.0f);
			const auto opened = renderWithMacro(1.0f);
			QVERIFY2(brightness(opened) > brightness(closed) * 1.6,
				qPrintable(QStringLiteral("Macro1->Cutoff modulation too weak: open=%1 closed=%2")
					.arg(brightness(opened)).arg(brightness(closed))));
		}

		// 2. Mono/Legato mode, exponential Glide & last-note-priority trill return
		{
			WaveForgeDsp dsp;
			dsp.setVoiceConfig(WaveForgeVoiceMode::Legato, 120.0f, false);
			WaveForgeDsp::Params p;
			p.bankA = &bankA;
			p.voiceMode = WaveForgeVoiceMode::Legato;
			p.glideMs = 120.0f;
			p.glideAlways = false;
			p.ampAttackSec = 0.005f;
			p.ampSustain = 0.9f;
			p.ampReleaseSec = 0.05f;

			// Trigger A3 (220 Hz)
			dsp.noteOn(10, 220.0f, 0.9f, 0.0f);
			std::vector<SampleFrame> blk(512);
			dsp.render(blk.data(), 512, sr, 120.0, p);
			QCOMPARE(dsp.activeVoices(), 1);
			QVERIFY(std::abs(dsp.voiceFrequency(0) - 220.0f) < 0.5f);

			// Overlap A4 (440 Hz) in Legato: single voice glides smoothly midway through 120 ms
			dsp.noteOn(11, 440.0f, 0.9f, 0.0f);
			dsp.render(blk.data(), 512, sr, 120.0, p); // ~10.6 ms into 120 ms glide
			QCOMPARE(dsp.activeVoices(), 1);
			const float midHz = dsp.voiceFrequency(0);
			QVERIFY2(midHz > 245.0f && midHz < 405.0f,
				qPrintable(QStringLiteral("Expected smooth legato glide midway, got %1 Hz").arg(midHz)));

			// Render further until settled near 440 Hz
			for (int b = 0; b < 24; ++b) { dsp.render(blk.data(), 512, sr, 120.0, p); }
			QVERIFY2(std::abs(dsp.voiceFrequency(0) - 440.0f) < 2.0f,
				qPrintable(QStringLiteral("Legato glide did not settle at 440 Hz: %1").arg(dsp.voiceFrequency(0))));

			// Release upper note while lower note (tag 10) is still held -> glides back to 220 Hz!
			dsp.noteOff(11);
			for (int b = 0; b < 24; ++b) { dsp.render(blk.data(), 512, sr, 120.0, p); }
			QCOMPARE(dsp.activeVoices(), 1);
			QVERIFY2(std::abs(dsp.voiceFrequency(0) - 220.0f) < 2.0f,
				qPrintable(QStringLiteral("Last-note priority did not return to 220 Hz: %1").arg(dsp.voiceFrequency(0))));

			// Release final note -> voice finishes cleanly
			dsp.noteOff(10);
			for (int b = 0; b < 12; ++b) { dsp.render(blk.data(), 512, sr, 120.0, p); }
			QCOMPARE(dsp.activeVoices(), 0);
		}

		// 3. Built-in Microtuning (5-Limit Just Intonation) + Scala (.scl) Parser
		{
			WaveForgeTuningTable justTbl{};
			WaveForgeTuningBuilder::buildBuiltin(1, 0, justTbl); // 5-Limit Just, Root C
			QVERIFY(justTbl.enabled);
			const float c4 = justTbl.keyFreqHz[60];
			const float e4 = justTbl.keyFreqHz[64];
			const float g4 = justTbl.keyFreqHz[67];
			const float c5 = justTbl.keyFreqHz[72];
			QVERIFY(std::abs(c4 - 261.6256f) < 0.05f);
			QVERIFY(std::abs((e4 / c4) - (5.0f / 4.0f)) < 1e-4f);
			QVERIFY(std::abs((g4 / c4) - (3.0f / 2.0f)) < 1e-4f);
			QVERIFY(std::abs((c5 / c4) - 2.0f) < 1e-4f);

			// Parse an authentic Scala .scl file mixing comments, ratios, and cents
			const std::string scl =
				"! test_just_pentatonic.scl\n"
				"Pure 5-note Just Pentatonic\n"
				" 5\n"
				"!\n"
				" 9/8\n"
				" 386.313714\n"
				" 3/2\n"
				" 5/3\n"
				" 2/1\n";
			WaveForgeTuningTable sclTbl{};
			std::string desc;
			QVERIFY(WaveForgeTuningBuilder::parseScl(scl, 0, sclTbl, &desc));
			QCOMPARE(QString::fromStdString(desc), QStringLiteral("Pure 5-note Just Pentatonic"));
			QVERIFY(sclTbl.enabled);
			// 5-note scale repeats every 5 MIDI keys: key 65 == 2 * key 60
			QVERIFY(std::abs((sclTbl.keyFreqHz[65] / sclTbl.keyFreqHz[60]) - 2.0f) < 1e-4f);
			QVERIFY(std::abs((sclTbl.keyFreqHz[62] / sclTbl.keyFreqHz[60]) - 1.25f) < 1e-3f);

			// Malformed .scl fails gracefully
			WaveForgeTuningTable badTbl{};
			QVERIFY(!WaveForgeTuningBuilder::parseScl("bad scale\n0\n", 0, badTbl));
		}
	}

	void factoryXpfPresetsLoadWaveForgeModulatorsMidiFxAndAudioFx()
	{
		// Verify discovery of all 42 curated WaveForge .xpf factory presets
		const auto presets = InstrumentTrack::findPresetsForInstrument(QStringLiteral("waveforge"));
		QVERIFY2(presets.size() >= 42,
			qPrintable(QStringLiteral("Expected >= 42 WaveForge .xpf presets, found %1").arg(presets.size())));

		auto findPresetPath = [&](const QString& substr) -> QString {
			for (const auto& pair : presets)
			{
				if (pair.first.contains(substr, Qt::CaseInsensitive)) { return pair.second; }
			}
			return QString();
		};

		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
		QVERIFY(track != nullptr);

		// Verify EVERY discovered factory preset loads cleanly with all ModulatorRack routes bound
		for (const auto& pair : presets)
		{
			QVERIFY2(track->loadPresetFile(pair.second, true),
				qPrintable(QStringLiteral("Failed to load preset: %1").arg(pair.first)));
			QVERIFY(track->instrument() != nullptr);
			QCOMPARE(QString::fromUtf8(track->instrument()->descriptor()->name), QStringLiteral("waveforge"));
			for (const auto& r : track->modulatorRack()->routes())
			{
				QVERIFY2(r.target != nullptr,
					qPrintable(QStringLiteral("Preset '%1': modulator route '%2' failed to bind!")
						.arg(pair.first, r.savedTargetParam)));
			}
			for (Effect* fx : track->audioBusHandle()->effects()->effects())
			{
				if (fx && QString::fromUtf8(fx->descriptor()->name) == QStringLiteral("delay") && fx->controls())
				{
					QDomDocument d("delay-check");
					QDomElement parent = d.createElement("fx");
					const QDomElement el = fx->controls()->saveState(d, parent);
					const float lfoAmtSec = el.attribute(QStringLiteral("LfoAmount")).toFloat();
					QVERIFY2(lfoAmtSec <= 0.005f,
						qPrintable(QStringLiteral("Preset '%1' has excessive Delay LfoAmount=%2 s (causes dissonant pitch slides)")
							.arg(pair.first).arg(lfoAmtSec)));
				}
			}
		}

		// 1. Neon Vector Pad -> WaveForge + 2 resolved ModulatorRack LFOs (morph_x, morph_y) + 2 FX (Chorus, ReverbSC)
		const QString padPath = findPresetPath(QStringLiteral("Neon Vector Pad"));
		QVERIFY2(!padPath.isEmpty(), "Missing 02 Neon Vector Pad.xpf");
		QVERIFY(track->loadPresetFile(padPath, true));
		QCOMPARE(static_cast<int>(track->modulatorRack()->modulators().size()), 2);
		QCOMPARE(static_cast<int>(track->modulatorRack()->routes().size()), 2);
		QCOMPARE(static_cast<int>(track->audioBusHandle()->effects()->effects().size()), 2);

		// Verify Smart Mutate + Revert via Q_INVOKABLE on loaded WaveForge instrument
		auto saveWaveForgeXml = [&]() {
			QDomDocument d("wf");
			QDomElement parent = d.createElement("instrument");
			return track->instrument()->saveState(d, parent);
		};
		auto readXmlParam = [](const QDomElement& el, const QString& name) -> QString {
			if (el.hasAttribute(name)) { return el.attribute(name); }
			const QDomElement child = el.firstChildElement(name);
			if (!child.isNull() && child.hasAttribute(QStringLiteral("value")))
			{
				return child.attribute(QStringLiteral("value"));
			}
			return QString();
		};
		const QDomElement preEl = saveWaveForgeXml();
		QVERIFY(!readXmlParam(preEl, QStringLiteral("morph_x")).isEmpty());
		QVERIFY(!readXmlParam(preEl, QStringLiteral("wseq_wave_0")).isEmpty());
		QVERIFY(!readXmlParam(preEl, QStringLiteral("mod_src_0")).isEmpty());
		const QString beforePosA = readXmlParam(preEl, QStringLiteral("osc_a_pos"));
		const QString beforeCutoff = readXmlParam(preEl, QStringLiteral("filter_cutoff"));

		QVERIFY(QMetaObject::invokeMethod(track->instrument(), "smartMutate",
			Q_ARG(float, 0.65f), Q_ARG(uint32_t, 424242u)));
		const QDomElement mutEl = saveWaveForgeXml();
		const QString mutPosA = readXmlParam(mutEl, QStringLiteral("osc_a_pos"));
		const QString mutCutoff = readXmlParam(mutEl, QStringLiteral("filter_cutoff"));
		const QString mutOscALvl = readXmlParam(mutEl, QStringLiteral("osc_a_level"));
		QVERIFY(mutPosA != beforePosA || mutCutoff != beforeCutoff);
		QVERIFY(mutCutoff.toFloat() >= 240.0f);
		QVERIFY(mutOscALvl.toFloat() >= 0.45f);

		bool reverted = false;
		QVERIFY(QMetaObject::invokeMethod(track->instrument(), "revertMutation", Q_RETURN_ARG(bool, reverted)));
		QVERIFY(reverted);
		const QDomElement revEl = saveWaveForgeXml();
		QCOMPARE(readXmlParam(revEl, QStringLiteral("osc_a_pos")), beforePosA);
		QCOMPARE(readXmlParam(revEl, QStringLiteral("filter_cutoff")), beforeCutoff);

		// Verify loading a bundled OpenLoops waveform shape into OSC A
		const QString moogPath = QDir::current().filePath(QStringLiteral("data/samples/shapes/moog.wav"));
		if (QFileInfo::exists(moogPath))
		{
			bool loadedShape = false;
			QVERIFY(QMetaObject::invokeMethod(track->instrument(), "loadWavetableFile",
				Q_RETURN_ARG(bool, loadedShape), Q_ARG(int, 0), Q_ARG(QString, moogPath)));
			QVERIFY(loadedShape);
		}

		// 2. Cyber Wave Arp -> WaveForge + MidiFx Arpeggiator + Wave Sequencer ON + Delay FX
		const QString arpPath = findPresetPath(QStringLiteral("Cyber Wave Arp"));
		QVERIFY2(!arpPath.isEmpty(), "Missing 03 Cyber Wave Arp.xpf");
		QVERIFY(track->loadPresetFile(arpPath, true));
		QVERIFY(track->modulatorRack()->isEmpty());
		QCOMPARE(static_cast<int>(track->midiFxChain()->devices().size()), 1);
		QCOMPARE(track->midiFxChain()->devices()[0].type, MidiFxType::Arpeggiator);
		QCOMPARE(static_cast<int>(track->audioBusHandle()->effects()->effects().size()), 1);

		// 3. Talking Robot Synth -> WaveForge pre-chained into Vocoder FX!
		const QString roboPath = findPresetPath(QStringLiteral("Talking Robot Synth"));
		QVERIFY2(!roboPath.isEmpty(), "Missing 11 Talking Robot Synth.xpf");
		QVERIFY(track->loadPresetFile(roboPath, true));
		QVERIFY(track->midiFxChain()->devices().empty());
		QCOMPARE(static_cast<int>(track->audioBusHandle()->effects()->effects().size()), 1);
		QCOMPARE(QString::fromUtf8(track->audioBusHandle()->effects()->effects()[0]->descriptor()->name),
			QStringLiteral("vocoder"));

		// 4. Verify contemporary DnB / Psytrance / Dubstep v2 presets exist & load their v2 features
		const QString riddimPath = findPresetPath(QStringLiteral("Riddim Metallic Comb Bass"));
		QVERIFY2(!riddimPath.isEmpty(), "Missing 21 Riddim Metallic Comb Bass.xpf");
		QVERIFY(track->loadPresetFile(riddimPath, true));
		const QDomElement ridEl = saveWaveForgeXml();
		QCOMPARE(readXmlParam(ridEl, QStringLiteral("filter_mode")), QStringLiteral("7"));     // Comb+
		QCOMPARE(readXmlParam(ridEl, QStringLiteral("sub_bypass_flt")), QStringLiteral("1"));  // Sub Direct Out
		QCOMPARE(readXmlParam(ridEl, QStringLiteral("filter_drive_mode")), QStringLiteral("2"));// Fold Drive
		QCOMPARE(readXmlParam(ridEl, QStringLiteral("filter_drive_post")), QStringLiteral("1"));// Post-Filter

		// 5. Verify Cory Henry B3 Organ custom drawbar harmonic table & Jacob Collier Djesse 32-band Vocoder chain
		const QString b3Path = findPresetPath(QStringLiteral("Jazz B3 888 Perc Organ"));
		QVERIFY2(!b3Path.isEmpty(), "Missing 37 Jazz B3 888 Perc Organ.xpf");
		QVERIFY(track->loadPresetFile(b3Path, true));
		const QDomElement b3El = saveWaveForgeXml();
		QVERIFY2(!readXmlParam(b3El, QStringLiteral("custom_harmonics_a")).isEmpty(),
			"Expected custom B3 drawbar harmonic partials on OSC A");
		QCOMPARE(readXmlParam(b3El, QStringLiteral("macro_name_0")), QStringLiteral("DRAWBARS"));

		const QString lingusPath = findPresetPath(QStringLiteral("Lingus Fusion Solo Lead"));
		QVERIFY2(!lingusPath.isEmpty(), "Missing 39 Lingus Fusion Solo Lead.xpf");
		QVERIFY(track->loadPresetFile(lingusPath, true));
		const QDomElement linEl = saveWaveForgeXml();
		QCOMPARE(readXmlParam(linEl, QStringLiteral("voice_mode")), QStringLiteral("2")); // Legato
		QCOMPARE(readXmlParam(linEl, QStringLiteral("macro_name_0")), QStringLiteral("BITE"));

		const QString djessePath = findPresetPath(QStringLiteral("Djesse 32-Band Vocal Harmonizer"));
		QVERIFY2(!djessePath.isEmpty(), "Missing 40 Djesse 32-Band Vocal Harmonizer.xpf");
		QVERIFY(track->loadPresetFile(djessePath, true));
		QCOMPARE(static_cast<int>(track->audioBusHandle()->effects()->effects().size()), 2);
		QCOMPARE(QString::fromUtf8(track->audioBusHandle()->effects()->effects()[0]->descriptor()->name),
			QStringLiteral("vocoder"));
		QCOMPARE(QString::fromUtf8(track->audioBusHandle()->effects()->effects()[1]->descriptor()->name),
			QStringLiteral("reverbsc"));

		const QString justChoirPath = findPresetPath(QStringLiteral("Djesse Pure Just Choir"));
		QVERIFY2(!justChoirPath.isEmpty(), "Missing 42 Djesse Pure Just Choir.xpf");
		QVERIFY(track->loadPresetFile(justChoirPath, true));
		const QDomElement justEl = saveWaveForgeXml();
		QCOMPARE(readXmlParam(justEl, QStringLiteral("tuning_mode")), QStringLiteral("1")); // 5-Limit Just

		// Verify custom Scala .scl text loading & XML persistence via Q_INVOKABLE
		bool loadedScl = false;
		const QString customScl = QStringLiteral("! 7-EDO test\n7-EDO Test\n7\n171.428\n342.857\n514.286\n685.714\n857.143\n1028.571\n1200.0\n");
		QVERIFY(QMetaObject::invokeMethod(track->instrument(), "loadScalaText",
			Q_RETURN_ARG(bool, loadedScl), Q_ARG(QString, customScl), Q_ARG(QString, QStringLiteral("7-EDO"))));
		QVERIFY(loadedScl);
		const QDomElement sclEl = saveWaveForgeXml();
		QCOMPARE(readXmlParam(sclEl, QStringLiteral("tuning_mode")), QStringLiteral("8"));
		QCOMPARE(readXmlParam(sclEl, QStringLiteral("custom_scl_name")), QStringLiteral("7-EDO"));
		QVERIFY(readXmlParam(sclEl, QStringLiteral("custom_scl_text")).contains(QStringLiteral("171.428")));

		// Verify desiredReleaseTimeMs() honors amp release for short live taps & selectFactoryBank clears custom WAV path
		QVERIFY2(track->instrument()->desiredReleaseTimeMs() >= 10.0f,
			"WaveForgeInstrument must override desiredReleaseTimeMs() so short live taps aren't cut off");
		if (QFileInfo::exists(moogPath))
		{
			bool loadedShape = false;
			QVERIFY(QMetaObject::invokeMethod(track->instrument(), "loadWavetableFile",
				Q_RETURN_ARG(bool, loadedShape), Q_ARG(int, 0), Q_ARG(QString, moogPath)));
			QVERIFY(loadedShape);
			QVERIFY(!readXmlParam(saveWaveForgeXml(), QStringLiteral("custom_path_a")).isEmpty());
			QVERIFY(QMetaObject::invokeMethod(track->instrument(), "selectFactoryBank",
				Q_ARG(int, 0), Q_ARG(int, 0)));
			QVERIFY2(readXmlParam(saveWaveForgeXml(), QStringLiteral("custom_path_a")).isEmpty(),
				"selectFactoryBank() must clear stale custom_path_a path");
		}

		delete track;
	}

	void liveUsageHardeningAnd192kHz()
	{
		WaveForgeWavetableBank bankA{};
		WaveForgeTableBuilder::buildFactoryBank(0, bankA);

		// 1. Mono mode: releasing a non-top held key must NOT retrigger or drop the active top note
		{
			WaveForgeDsp dsp;
			WaveForgeDsp::Params p{};
			p.bankA = &bankA;
			p.bankB = &bankA;
			p.oscALevel = 0.8f;
			p.oscBLevel = 0.0f;
			p.ampAttackSec = 0.05f;
			p.ampDecaySec = 0.05f;
			p.ampSustain = 1.0f;
			p.ampReleaseSec = 0.2f;
			p.voiceMode = WaveForgeVoiceMode::Mono;
			p.glideMs = 0.0f;

			constexpr double sr = 48000.0;
			std::vector<SampleFrame> buf(256);
			dsp.setVoiceConfig(WaveForgeVoiceMode::Mono, 0.0f, false);
			dsp.noteOn(1u, 261.63f, 0.9f, 0.0f); // C4
			for (int b = 0; b < 12; ++b) { dsp.render(buf.data(), 256, sr, 120.0, p); }
			dsp.noteOn(2u, 329.63f, 0.9f, 0.0f); // E4 (top)
			for (int b = 0; b < 12; ++b) { dsp.render(buf.data(), 256, sr, 120.0, p); }

			// Measure steady-state RMS before releasing bottom key C4
			double rmsBefore = 0.0;
			for (const auto& f : buf) { rmsBefore += static_cast<double>(f[0]) * f[0]; }
			rmsBefore = std::sqrt(rmsBefore / static_cast<double>(buf.size()));

			// Release bottom key C4 while E4 is still held: E4 must continue seamlessly without env dip!
			dsp.noteOff(1u);
			dsp.render(buf.data(), 256, sr, 120.0, p);
			QCOMPARE(dsp.activeVoices(), 1);
			double rmsAfter = 0.0;
			for (const auto& f : buf) { rmsAfter += static_cast<double>(f[0]) * f[0]; }
			rmsAfter = std::sqrt(rmsAfter / static_cast<double>(buf.size()));
			QVERIFY2(rmsAfter > rmsBefore * 0.7,
				qPrintable(QStringLiteral("Releasing non-top key dipped/retriggered Mono voice: before=%1 after=%2")
					.arg(rmsBefore).arg(rmsAfter)));
		}

		// 2. CC120 All Sound Off: fast de-click kill finishes within ~4 ms even with 5s amp release
		{
			WaveForgeDsp dsp;
			WaveForgeDsp::Params p{};
			p.bankA = &bankA;
			p.bankB = &bankA;
			p.oscALevel = 0.8f;
			p.ampAttackSec = 0.002f;
			p.ampSustain = 1.0f;
			p.ampReleaseSec = 5.0f;

			constexpr double sr = 48000.0;
			std::vector<SampleFrame> buf(256);
			dsp.noteOn(10u, 220.0f, 1.0f, 0.0f);
			dsp.render(buf.data(), 256, sr, 120.0, p);
			QCOMPARE(dsp.activeVoices(), 1);

			dsp.allSoundOff();
			dsp.render(buf.data(), 256, sr, 120.0, p);
			for (const auto& f : buf) { QVERIFY(std::isfinite(f[0]) && std::isfinite(f[1])); }
			QCOMPARE(dsp.activeVoices(), 0);
		}

		// 3. 192 kHz Comb filter at low bass frequency (55 Hz A1 -> delay ~3490 samples > old 2048 cap!)
		{
			WaveForgeDsp dsp;
			WaveForgeDsp::Params p{};
			p.bankA = &bankA;
			p.bankB = &bankA;
			p.oscALevel = 0.8f;
			p.filterMode = WaveForgeFilterMode::CombPos;
			p.filterCutoffHz = 55.0f;
			p.filterRes = 0.78f;

			constexpr double sr = 192000.0;
			std::vector<SampleFrame> buf(2048);
			dsp.noteOn(20u, 55.0f, 0.9f, 0.0f);
			float peak = 0.0f;
			for (int b = 0; b < 6; ++b)
			{
				dsp.render(buf.data(), 2048, sr, 120.0, p);
				for (const auto& f : buf)
				{
					QVERIFY(std::isfinite(f[0]) && std::isfinite(f[1]));
					peak = std::max(peak, std::max(std::abs(f[0]), std::abs(f[1])));
				}
			}
			QVERIFY2(peak > 0.05f && peak < 4.0f,
				qPrintable(QStringLiteral("192 kHz CombPos 55 Hz peak out of range: %1").arg(peak)));
		}
	}

	void waveSeqBreakpointCurveDspAndPersistence()
	{
		// 1. Breakpoint curve evaluation: linear, convex/concave tension, sanitization, vertical drop (zero NaN)
		{
			WaveForgeSeqCurve lin;
			lin.count = 3;
			lin.points[0] = {0.0f, 0.0f, 0.0f};
			lin.points[1] = {0.5f, 1.0f, 0.0f};
			lin.points[2] = {1.0f, 0.0f, 0.0f};
			lin.sanitize();
			QVERIFY(std::abs(lin.evaluate(0.0f) - 0.0f) < 1e-4f);
			QVERIFY(std::abs(lin.evaluate(0.25f) - 0.5f) < 1e-4f);
			QVERIFY(std::abs(lin.evaluate(0.5f) - 1.0f) < 1e-4f);
			QVERIFY(std::abs(lin.evaluate(0.75f) - 0.5f) < 1e-4f);

			WaveForgeSeqCurve convex = lin;
			convex.points[0].tension = 0.65f;
			WaveForgeSeqCurve concave = lin;
			concave.points[0].tension = -0.65f;
			QVERIFY(convex.evaluate(0.25f) > 0.65f);
			QVERIFY(concave.evaluate(0.25f) < 0.35f);

			// Crisp vertical drop (coincident X) + unsorted points sanitization
			WaveForgeSeqCurve step;
			step.count = 4;
			step.points[0] = {0.5f, 0.0f, 0.0f};
			step.points[1] = {0.0f, 1.0f, 0.0f};
			step.points[2] = {1.0f, 0.0f, 0.0f};
			step.points[3] = {0.5f, 1.0f, 0.0f};
			step.sanitize();
			for (int i = 0; i <= 100; ++i)
			{
				const float v = step.evaluate(static_cast<float>(i) * 0.01f);
				QVERIFY(std::isfinite(v) && v >= 0.0f && v <= 1.0f);
			}

			// All 6 factory curve presets evaluate cleanly in [0, 1]
			for (int pr = 0; pr < WaveForgeSeqCurve::kPresetCount; ++pr)
			{
				const WaveForgeSeqCurve pc = WaveForgeSeqCurve::makePreset(pr);
				QVERIFY(pc.count >= 2 && pc.count <= WaveForgeSeqCurve::kMaxPoints);
				for (int i = 0; i <= 50; ++i)
				{
					const float v = pc.evaluate(static_cast<float>(i) / 50.0f);
					QVERIFY(std::isfinite(v) && v >= 0.0f && v <= 1.0f);
				}
			}

			// Convert Bars -> Curve preserves exact step heights and wraps seamlessly
			const float bars[4] = {0.1f, 0.85f, 0.3f, 0.95f};
			const WaveForgeSeqCurve fromB = WaveForgeSeqCurve::fromBars(bars, 4);
			QCOMPARE(fromB.count, 5);
			QVERIFY(std::abs(fromB.evaluate(0.0f) - 0.1f) < 1e-4f);
			QVERIFY(std::abs(fromB.evaluate(0.25f) - 0.85f) < 1e-4f);
			QVERIFY(std::abs(fromB.evaluate(0.50f) - 0.3f) < 1e-4f);
			QVERIFY(std::abs(fromB.evaluate(0.75f) - 0.95f) < 1e-4f);
			QVERIFY(std::abs(fromB.evaluate(1.0f) - 0.1f) < 1e-4f);
		}

		// 2. DSP modulation in Curve mode: low curve vs high curve targeting FilterCutoff produces distinct brightness
		{
			WaveForgeWavetableBank bankA{};
			WaveForgeTableBuilder::buildFactoryBank(0, bankA);
			constexpr double sr = 48000.0;

			auto renderWithFlatCurve = [&](float level, float& outPhaseNorm) {
				WaveForgeSeqCurve flat;
				flat.count = 2;
				flat.points[0] = {0.0f, level, 0.0f};
				flat.points[1] = {1.0f, level, 0.0f};
				flat.sanitize();

				WaveForgeDsp dsp;
				WaveForgeDsp::Params p{};
				p.bankA = &bankA;
				p.bankB = &bankA;
				p.oscAPos = 0.90f;
				p.oscALevel = 0.9f;
				p.oscBLevel = 0.0f;
				p.subLevel = 0.0f;
				p.filterMode = WaveForgeFilterMode::Lp24;
				p.filterCutoffHz = 450.0f;
				p.filterKeytrack = 0.0f;
				p.filterEnvAmt = 0.0f;
				p.ampAttackSec = 0.001f;
				p.wseqEnabled = true;
				p.wseqCurveMode = true;
				p.wseqSteps = 4;
				p.wseqRateIdx = 5; // 1/16
				p.wseqGlide = 0.0f;
				p.wseqTarget = WaveForgeSeqTarget::FilterCutoff;
				p.wseqCurve = &flat;

				dsp.noteOn(1u, 110.0f, 0.9f, 0.0f);
				std::vector<SampleFrame> out(2048);
				dsp.render(out.data(), 2048, sr, 120.0, p);
				outPhaseNorm = dsp.activeSeqPhaseNorm();
				return out;
			};

			float phaseLow = 0.0f;
			float phaseHigh = 0.0f;
			const auto lowBuf = renderWithFlatCurve(0.05f, phaseLow);
			const auto highBuf = renderWithFlatCurve(0.95f, phaseHigh);
			QVERIFY2(phaseHigh > 0.02f && phaseHigh < 1.0f,
				qPrintable(QStringLiteral("Expected activeSeqPhaseNorm to advance smoothly, got %1").arg(phaseHigh)));

			auto brightness = [](const std::vector<SampleFrame>& buf) {
				double e = 0.0;
				for (size_t i = 257; i < buf.size(); ++i) { e += std::abs(buf[i][0] - buf[i - 1][0]); }
				return e;
			};
			QVERIFY2(brightness(highBuf) > brightness(lowBuf) * 2.5,
				qPrintable(QStringLiteral("Curve mode did not modulate FilterCutoff: high=%1 low=%2")
					.arg(brightness(highBuf)).arg(brightness(lowBuf))));

			// Also verify OscAPos tracks exact evaluated breakpoint curve value
			WaveForgeSeqCurve ramp = WaveForgeSeqCurve::makePreset(5); // Triangle (0->1->0)
			WaveForgeDsp posDsp;
			WaveForgeDsp::Params pp{};
			pp.bankA = &bankA;
			pp.bankB = &bankA;
			pp.wseqEnabled = true;
			pp.wseqCurveMode = true;
			pp.wseqSteps = 4;
			pp.wseqRateIdx = 5;
			pp.wseqGlide = 0.0f;
			pp.wseqTarget = WaveForgeSeqTarget::OscAPos;
			pp.wseqCurve = &ramp;
			posDsp.noteOn(2u, 220.0f, 0.9f, 0.0f);
			std::vector<SampleFrame> pOut(1024);
			posDsp.render(pOut.data(), 1024, sr, 120.0, pp);
			const float expectedPos = ramp.evaluate(posDsp.activeSeqPhaseNorm());
			QVERIFY2(std::abs(posDsp.livePosA() - expectedPos) < 0.02f,
				qPrintable(QStringLiteral("livePosA=%1 did not match curve.evaluate(phase)=%2")
					.arg(posDsp.livePosA()).arg(expectedPos)));
		}

		// 3. WaveForgeInstrument XML persistence round-trip & Q_INVOKABLE presets/conversion
		{
			auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
			QVERIFY(track != nullptr);
			Instrument* inst = track->loadInstrument(QStringLiteral("waveforge"));
			QVERIFY(inst != nullptr);

			auto saveXml = [&]() {
				QDomDocument d(QStringLiteral("wf-curve"));
				QDomElement parent = d.createElement(QStringLiteral("instrument"));
				return inst->saveState(d, parent);
			};
			auto readAttr = [](const QDomElement& el, const QString& name) -> QString {
				if (el.hasAttribute(name)) { return el.attribute(name); }
				const QDomElement ch = el.firstChildElement(name);
				return (!ch.isNull() && ch.hasAttribute(QStringLiteral("value")))
					? ch.attribute(QStringLiteral("value"))
					: QString();
			};

			// Default is Bars mode (wseq_curve_mode = 0)
			QCOMPARE(readAttr(saveXml(), QStringLiteral("wseq_curve_mode")), QStringLiteral("0"));

			// Convert Bars -> Curve switches to Curve mode and persists 9 points (8 steps + wrap)
			QVERIFY(QMetaObject::invokeMethod(inst, "convertSeqBarsToCurve"));
			const QDomElement convertedEl = saveXml();
			QCOMPARE(readAttr(convertedEl, QStringLiteral("wseq_curve_mode")), QStringLiteral("1"));
			const QString convertedPts = convertedEl.attribute(QStringLiteral("wseq_curve_pts"));
			QCOMPARE(convertedPts.split(QLatin1Char(';'), Qt::SkipEmptyParts).size(), 9);

			// Apply preset 4 (Bounce / Rhythm -> 6 points) and round-trip through saveState / loadState
			QVERIFY(QMetaObject::invokeMethod(inst, "applySeqCurvePreset", Q_ARG(int, 4)));
			const QDomElement savedEl = saveXml();
			const QString bouncePts = savedEl.attribute(QStringLiteral("wseq_curve_pts"));
			QCOMPARE(bouncePts.split(QLatin1Char(';'), Qt::SkipEmptyParts).size(), 6);

			// Load into a fresh instrument instance and verify exact restoration
			auto* track2 = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
			QVERIFY(track2 != nullptr);
			Instrument* inst2 = track2->loadInstrument(QStringLiteral("waveforge"));
			QVERIFY(inst2 != nullptr);
			inst2->restoreState(savedEl);

			QDomDocument d2(QStringLiteral("wf-curve-2"));
			QDomElement p2 = d2.createElement(QStringLiteral("instrument"));
			const QDomElement reloadedEl = inst2->saveState(d2, p2);
			QCOMPARE(readAttr(reloadedEl, QStringLiteral("wseq_curve_mode")), QStringLiteral("1"));
			QCOMPARE(reloadedEl.attribute(QStringLiteral("wseq_curve_pts")), bouncePts);

			// 4. Interactive Qt 6 GUI verification (Bars/Curve toggle, add/delete point, live playhead & screenshot)
			{
				std::unique_ptr<gui::PluginView> view(inst2->createView(nullptr));
				QVERIFY(view != nullptr);
				view->show();
				QApplication::processEvents();

				QPushButton* onBtn = nullptr;
				QPushButton* barsBtn = nullptr;
				QPushButton* curveBtn = nullptr;
				for (auto* btn : view->findChildren<QPushButton*>())
				{
					if (btn->text() == QStringLiteral("ON") && btn->isCheckable()) { onBtn = btn; }
					else if (btn->text() == QStringLiteral("Bars")) { barsBtn = btn; }
					else if (btn->text() == QStringLiteral("Curve")) { curveBtn = btn; }
				}
				QVERIFY2(onBtn && barsBtn && curveBtn, "Expected ON, Bars, and Curve buttons in WaveForgeView");
				QVERIFY(curveBtn->isChecked());
				QVERIFY(!barsBtn->isChecked());

				QWidget* seqWidget = nullptr;
				for (auto* w : view->findChildren<QWidget*>())
				{
					if (w->metaObject()->className() == QByteArray("lmms::gui::WaveForgeWaveSeqWidget"))
					{
						seqWidget = w;
						break;
					}
				}
				QVERIFY2(seqWidget != nullptr, "WaveForgeWaveSeqWidget not found in WaveForgeView");

				// Switch to Swell preset (4 points), then double-click empty canvas at x=0.50, y=0.55 to insert a 5th node
				QVERIFY(QMetaObject::invokeMethod(inst2, "applySeqCurvePreset", Q_ARG(int, 0)));
				QApplication::processEvents();
				auto countPts = [&]() {
					QDomDocument dd(QStringLiteral("c"));
					QDomElement pp = dd.createElement(QStringLiteral("i"));
					return inst2->saveState(dd, pp)
						.attribute(QStringLiteral("wseq_curve_pts"))
						.split(QLatin1Char(';'), Qt::SkipEmptyParts)
						.size();
				};
				QCOMPARE(countPts(), 4);

				const QPointF addPt(seqWidget->width() * 0.50, seqWidget->height() * 0.45);
				QMouseEvent dblEv(QEvent::MouseButtonDblClick, addPt, seqWidget->mapToGlobal(addPt.toPoint()),
					Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
				QCoreApplication::sendEvent(seqWidget, &dblEv);
				QMouseEvent relEv(QEvent::MouseButtonRelease, addPt, seqWidget->mapToGlobal(addPt.toPoint()),
					Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
				QCoreApplication::sendEvent(seqWidget, &relEv);
				QApplication::processEvents();
				QCOMPARE(countPts(), 5);

				// Right-click that newly added interior node to delete it -> back to 4 points
				QMouseEvent rmEv(QEvent::MouseButtonPress, addPt, seqWidget->mapToGlobal(addPt.toPoint()),
					Qt::RightButton, Qt::RightButton, Qt::NoModifier);
				QCoreApplication::sendEvent(seqWidget, &rmEv);
				QApplication::processEvents();
				QCOMPARE(countPts(), 4);

				// Turn Wave Seq ON, advance a few audio blocks so playhead rides along curve, capture optional previews
				onBtn->setChecked(true);
				QApplication::processEvents();
				const f_cnt_t fpp = Engine::audioEngine()->framesPerPeriod();
				std::vector<SampleFrame> outBuf(static_cast<size_t>(fpp));
				for (int b = 0; b < 60; ++b) { inst2->play(outBuf.data()); }
				seqWidget->update();
				QApplication::processEvents();

				const QString shotDir = qEnvironmentVariable("OPENLOOPS_WF_SCREENSHOT_DIR");
				if (!shotDir.isEmpty())
				{
					QDir().mkpath(shotDir);
					view->grab().save(shotDir + QStringLiteral("/waveforge_seq_curve_preview.png"));
					seqWidget->grab().save(shotDir + QStringLiteral("/waveforge_seq_curve_closeup.png"));

					// Also capture Bars mode to confirm zero regressions
					barsBtn->click();
					QApplication::processEvents();
					view->grab().save(shotDir + QStringLiteral("/waveforge_seq_bars_preview.png"));
				}

				view.reset();
			}

			delete track2;
			delete track;
		}
	}
};

QTEST_MAIN(WaveForgeTest)
#include "WaveForgeTest.moc"
