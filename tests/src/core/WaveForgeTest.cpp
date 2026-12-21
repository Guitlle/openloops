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
#include <QComboBox>
#include <QCoreApplication>
#include <QDir>
#include <QDomDocument>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMouseEvent>
#include <QPushButton>
#include <QTemporaryDir>
#include <QTest>

#include <sndfile.h>

#include <cmath>
#include <cstdint>
#include <memory>
#include <numbers>
#include <vector>

#include "AudioBuffer.h"
#include "AudioEngine.h"
#include "ConfigManager.h"
#include "Effect.h"
#include "EffectChain.h"
#include "EffectControls.h"
#include "Engine.h"
#include "Instrument.h"
#include "InstrumentTrack.h"
#include "MidiEvent.h"
#include "MidiFx.h"
#include "ModulatorRack.h"
#include "NotePlayHandle.h"
#include "PathUtil.h"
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
		// Verify discovery of all 66 curated WaveForge .xpf factory presets (42 WT + 8 Granular + 4 Rudess + 6 Aphex + 6 Linear Sampler)
		const auto presets = InstrumentTrack::findPresetsForInstrument(QStringLiteral("waveforge"));
		QVERIFY2(presets.size() >= 66,
			qPrintable(QStringLiteral("Expected >= 66 WaveForge .xpf presets, found %1").arg(presets.size())));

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

	void dualEngineGranularSynthDspAndPersistence()
	{
		// 1. Default granular pad builder check
		auto defaultSample = std::make_unique<WaveForgeGranularSample>();
		WaveForgeTableBuilder::buildDefaultGranularSample(*defaultSample, 44100.0);
		QVERIFY(defaultSample->frames.size() >= 44100);
		QCOMPARE(defaultSample->sampleRate, 44100.0);
		bool hasNonZeroOverview = false;
		for (float p : defaultSample->peakOverview)
		{
			QVERIFY(std::isfinite(p));
			if (p > 0.05f) { hasNonZeroOverview = true; }
		}
		QVERIFY(hasNonZeroOverview);

		// Helper for spectral brightness (mean |dx/dn|)
		auto meanSlope = [](const std::vector<SampleFrame>& buf, int start) {
			double sum = 0.0;
			int count = 0;
			for (size_t i = static_cast<size_t>(std::max(1, start)); i < buf.size(); ++i)
			{
				sum += std::abs(static_cast<double>(buf[i][0]) - static_cast<double>(buf[i - 1][0]));
				++count;
			}
			return count > 0 ? sum / static_cast<double>(count) : 0.0;
		};

		// 2. All 6 granular modes produce finite, audible output & publish active grain vis data
		auto bankA = std::make_unique<WaveForgeWavetableBank>();
		auto bankB = std::make_unique<WaveForgeWavetableBank>();
		WaveForgeTableBuilder::buildFactoryBank(0, *bankA);
		WaveForgeTableBuilder::buildFactoryBank(1, *bankB);

		for (int m = 0; m < 6; ++m)
		{
			WaveForgeDsp dsp;
			WaveForgeDsp::Params p;
			p.bankA = bankA.get();
			p.bankB = bankB.get();
			p.granularA = defaultSample.get();
			p.granularB = defaultSample.get();
			p.oscAEngine = WaveForgeOscEngine::Granular;
			p.oscAGranMode = static_cast<WaveForgeGranularMode>(m);
			p.oscAPos = 0.45f;
			p.oscAWarpAmt = 0.45f;
			p.oscAUnison = 5;
			p.oscADetune = 0.25f;
			p.oscALevel = 0.85f;
			p.oscBLevel = 0.0f;
			p.filterCutoffHz = 12000.0f;
			p.ampAttackSec = 0.002f;
			p.ampSustain = 1.0f;

			dsp.noteOn(10 + m, 261.6256f, 0.9f, 0.0f);
			std::vector<SampleFrame> out(4096);
			dsp.render(out.data(), static_cast<int>(out.size()), 44100.0, 120.0, p);

			float maxPeak = 0.0f;
			for (const auto& fr : out)
			{
				QVERIFY(std::isfinite(fr[0]) && std::isfinite(fr[1]));
				maxPeak = std::max(maxPeak, std::max(std::abs(fr[0]), std::abs(fr[1])));
			}
			const double rms = rmsOf(out, 256);
			QVERIFY2(rms > 0.01, qPrintable(QStringLiteral("Granular mode %1 produced too-quiet RMS %2").arg(m).arg(rms)));
			QVERIFY2(maxPeak < 8.0f, qPrintable(QStringLiteral("Granular mode %1 peaked too high: %2").arg(m).arg(maxPeak)));

			bool sawActiveGrain = false;
			for (int g = 0; g < WaveForgeDsp::kVisGrains; ++g)
			{
				if (dsp.visGrainEnv(0, g) > 0.0f) { sawActiveGrain = true; break; }
			}
			QVERIFY2(sawActiveGrain, qPrintable(QStringLiteral("Granular mode %1 did not publish active grain telemetry").arg(m)));
		}

		// 3. Hybrid WT (OSC A with FM B->A) + GRN (OSC B) proves granular OSC B feeds bMono
		{
			auto renderHybrid = [&](WaveForgeWarpMode warpA) {
				WaveForgeDsp dsp;
				WaveForgeDsp::Params p;
				p.bankA = bankA.get();
				p.bankB = bankB.get();
				p.granularB = defaultSample.get();
				p.oscAEngine = WaveForgeOscEngine::Wavetable;
				p.oscBEngine = WaveForgeOscEngine::Granular;
				p.oscBGranMode = WaveForgeGranularMode::Smooth;
				p.oscAWarpMode = warpA;
				p.oscAWarpAmt = 0.85f;
				p.oscALevel = 0.8f;
				p.oscBLevel = 0.7f;
				p.oscBWarpAmt = 0.45f;
				p.oscBUnison = 4;
				p.oscBPos = 0.4f;
				p.filterCutoffHz = 16000.0f;
				p.ampAttackSec = 0.002f;
				p.ampSustain = 1.0f;
				dsp.noteOn(1, 220.0f, 0.9f, 0.0f);
				std::vector<SampleFrame> out(4096);
				dsp.render(out.data(), static_cast<int>(out.size()), 44100.0, 120.0, p);
				return out;
			};

			const auto outNone = renderHybrid(WaveForgeWarpMode::Off);
			const auto outFm = renderHybrid(WaveForgeWarpMode::FmBtoA);
			double diffSum = 0.0;
			for (size_t i = 512; i < outNone.size(); ++i)
			{
				const double d = static_cast<double>(outFm[i][0]) - static_cast<double>(outNone[i][0]);
				diffSum += d * d;
			}
			const double diffRms = std::sqrt(diffSum / static_cast<double>(outNone.size() - 512));
			QVERIFY2(diffRms > 0.02, qPrintable(QStringLiteral("Granular OSC B did not modulate OSC A FM (diffRms=%1)").arg(diffRms)));
		}

		// 4. Dual GRN + GRN at 44100 Hz and 192000 Hz stability
		for (double sr : {44100.0, 192000.0})
		{
			WaveForgeDsp dsp;
			WaveForgeDsp::Params p;
			p.bankA = bankA.get();
			p.bankB = bankB.get();
			p.granularA = defaultSample.get();
			p.granularB = defaultSample.get();
			p.oscAEngine = WaveForgeOscEngine::Granular;
			p.oscBEngine = WaveForgeOscEngine::Granular;
			p.oscAGranMode = WaveForgeGranularMode::Shimmer;
			p.oscBGranMode = WaveForgeGranularMode::SubCloud;
			p.oscAWarpAmt = 0.5f;
			p.oscBWarpAmt = 0.6f;
			p.oscAUnison = 6;
			p.oscBUnison = 6;
			p.oscADetune = 0.4f;
			p.oscBDetune = 0.35f;
			p.oscALevel = 0.7f;
			p.oscBLevel = 0.7f;
			p.filterCutoffHz = 14000.0f;
			dsp.noteOn(1, 220.0f, 0.9f, -0.25f);
			dsp.noteOn(2, 329.63f, 0.85f, 0.25f);
			std::vector<SampleFrame> out(4096);
			dsp.render(out.data(), static_cast<int>(out.size()), sr, 120.0, p);
			float peak = 0.0f;
			for (const auto& fr : out)
			{
				QVERIFY(std::isfinite(fr[0]) && std::isfinite(fr[1]));
				peak = std::max(peak, std::max(std::abs(fr[0]), std::abs(fr[1])));
			}
			QVERIFY(rmsOf(out, 256) > 0.01);
			QVERIFY(peak < 8.0f);
		}

		// 5. Position scrubbing spectral contrast on 2-zone sample (110 Hz vs 2200 Hz)
		{
			auto twoZone = std::make_unique<WaveForgeGranularSample>();
			twoZone->sampleRate = 44100.0;
			twoZone->rootFreqHz = 261.6256f;
			const int totalFrames = 44100;
			twoZone->frames.resize(static_cast<size_t>(totalFrames));
			for (int i = 0; i < totalFrames; ++i)
			{
				const double t = static_cast<double>(i) / 44100.0;
				const double freq = (i < totalFrames / 2) ? 110.0 : 2200.0;
				const float s = static_cast<float>(0.8 * std::sin(2.0 * std::numbers::pi * freq * t));
				twoZone->frames[static_cast<size_t>(i)] = {s, s};
			}
			twoZone->rebuildOverview();

			auto renderAtPos = [&](float pos) {
				WaveForgeDsp dsp;
				WaveForgeDsp::Params p;
				p.bankA = bankA.get();
				p.bankB = bankB.get();
				p.granularA = twoZone.get();
				p.oscAEngine = WaveForgeOscEngine::Granular;
				p.oscAGranMode = WaveForgeGranularMode::Smooth;
				p.oscAPos = pos;
				p.oscAWarpAmt = 0.4f;
				p.oscAUnison = 3;
				p.oscADetune = 0.0f; // zero spray
				p.oscALevel = 0.9f;
				p.oscBLevel = 0.0f;
				p.filterCutoffHz = 18000.0f;
				p.ampAttackSec = 0.002f;
				p.ampSustain = 1.0f;
				dsp.noteOn(1, 261.6256f, 0.9f, 0.0f);
				std::vector<SampleFrame> out(4096);
				dsp.render(out.data(), static_cast<int>(out.size()), 44100.0, 120.0, p);
				return out;
			};

			const double lowSlope = meanSlope(renderAtPos(0.15f), 256);
			const double highSlope = meanSlope(renderAtPos(0.85f), 256);
			QVERIFY2(highSlope > 4.0 * lowSlope,
				qPrintable(QStringLiteral("Expected >4x spectral contrast (low=%1, high=%2)").arg(lowSlope).arg(highSlope)));
		}

		// 6. loadGranularFile() + XML persistence + osc_a_engine=0 preserved even with granular_path_a
		QTemporaryDir tmpDir;
		QVERIFY(tmpDir.isValid());
		const QString wavPath = tmpDir.filePath(QStringLiteral("ambient_cloud.wav"));
		{
			constexpr uint32_t sampleRate = 44100;
			constexpr uint16_t channels = 2;
			constexpr uint16_t bitsPerSample = 16;
			constexpr uint32_t numFrames = 22050;
			const uint32_t dataBytes = numFrames * channels * (bitsPerSample / 8);
			const uint32_t riffSize = 36 + dataBytes;
			const uint32_t byteRate = sampleRate * channels * (bitsPerSample / 8);
			const uint16_t blockAlign = channels * (bitsPerSample / 8);

			QFile f(wavPath);
			QVERIFY(f.open(QIODevice::WriteOnly));
			auto writeU32 = [&](uint32_t v) {
				const char b[4] = {static_cast<char>(v & 0xFFu), static_cast<char>((v >> 8) & 0xFFu),
					static_cast<char>((v >> 16) & 0xFFu), static_cast<char>((v >> 24) & 0xFFu)};
				f.write(b, 4);
			};
			auto writeU16 = [&](uint16_t v) {
				const char b[2] = {static_cast<char>(v & 0xFFu), static_cast<char>((v >> 8) & 0xFFu)};
				f.write(b, 2);
			};
			f.write("RIFF", 4); writeU32(riffSize); f.write("WAVE", 4);
			f.write("fmt ", 4); writeU32(16); writeU16(1); writeU16(channels);
			writeU32(sampleRate); writeU32(byteRate); writeU16(blockAlign); writeU16(bitsPerSample);
			f.write("data", 4); writeU32(dataBytes);
			for (uint32_t i = 0; i < numFrames; ++i)
			{
				const double t = static_cast<double>(i) / static_cast<double>(sampleRate);
				const double env = 0.5 - 0.5 * std::cos(2.0 * std::numbers::pi * static_cast<double>(i) / numFrames);
				const double sL = env * (0.55 * std::sin(2.0 * std::numbers::pi * 220.0 * t)
					+ 0.30 * std::sin(2.0 * std::numbers::pi * 329.63 * t));
				const double sR = env * (0.55 * std::sin(2.0 * std::numbers::pi * 220.5 * t)
					+ 0.30 * std::sin(2.0 * std::numbers::pi * 440.0 * t));
				writeU16(static_cast<uint16_t>(static_cast<int16_t>(std::clamp(sL, -1.0, 1.0) * 32767.0)));
				writeU16(static_cast<uint16_t>(static_cast<int16_t>(std::clamp(sR, -1.0, 1.0) * 32767.0)));
			}
		}

		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
		QVERIFY(track != nullptr);
		Instrument* inst = track->loadInstrument(QStringLiteral("waveforge"));
		QVERIFY(inst != nullptr);

		auto saveXml = [](Instrument* i) {
			QDomDocument d(QStringLiteral("wf-gran"));
			QDomElement parent = d.createElement(QStringLiteral("instrument"));
			return i->saveState(d, parent);
		};
		auto readAttr = [](const QDomElement& el, const QString& name) -> QString {
			if (el.hasAttribute(name)) { return el.attribute(name); }
			const QDomElement ch = el.firstChildElement(name);
			return (!ch.isNull() && ch.hasAttribute(QStringLiteral("value")))
				? ch.attribute(QStringLiteral("value"))
				: QString();
		};

		bool loadOk = false;
		QVERIFY(QMetaObject::invokeMethod(inst, "loadGranularFile",
			Q_RETURN_ARG(bool, loadOk), Q_ARG(int, 0), Q_ARG(QString, wavPath)));
		QVERIFY(loadOk);

		const QDomElement savedEl = saveXml(inst);
		QCOMPARE(readAttr(savedEl, QStringLiteral("osc_a_engine")), QStringLiteral("1"));
		const QString savedGranPathA = savedEl.attribute(QStringLiteral("granular_path_a"));
		QCOMPARE(PathUtil::toAbsolute(savedGranPathA), QFileInfo(wavPath).absoluteFilePath());

		auto* track2 = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
		QVERIFY(track2 != nullptr);
		Instrument* inst2 = track2->loadInstrument(QStringLiteral("waveforge"));
		QVERIFY(inst2 != nullptr);
		inst2->restoreState(savedEl);
		const QDomElement reloadedEl = saveXml(inst2);
		QCOMPARE(readAttr(reloadedEl, QStringLiteral("osc_a_engine")), QStringLiteral("1"));
		QCOMPARE(reloadedEl.attribute(QStringLiteral("granular_path_a")), savedGranPathA);

		// Verify saved osc_a_engine="0" is NEVER overridden even when granular_path_a is present
		QDomDocument dWt(QStringLiteral("wf-gran-wt"));
		QDomElement pWt = dWt.createElement(QStringLiteral("instrument"));
		QDomElement wtEl = inst2->saveState(dWt, pWt);
		wtEl.setAttribute(QStringLiteral("osc_a_engine"), QStringLiteral("0"));
		QDomElement childEng = wtEl.firstChildElement(QStringLiteral("osc_a_engine"));
		if (!childEng.isNull()) { childEng.setAttribute(QStringLiteral("value"), QStringLiteral("0")); }
		inst2->restoreState(wtEl);
		const QDomElement wtReloaded = saveXml(inst2);
		QCOMPARE(readAttr(wtReloaded, QStringLiteral("osc_a_engine")), QStringLiteral("0"));
		QCOMPARE(wtReloaded.attribute(QStringLiteral("granular_path_a")), savedGranPathA);

		// 7. Interactive Qt 6 GUI verification & screenshot capture
		auto* trackGui = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
		QVERIFY(trackGui != nullptr);
		Instrument* instGui = trackGui->loadInstrument(QStringLiteral("waveforge"));
		QVERIFY(instGui != nullptr);
		{
			std::unique_ptr<gui::PluginView> view(instGui->createView(nullptr));
			QVERIFY(view != nullptr);
			view->show();
			QApplication::processEvents();

			QList<QPushButton*> engBtns;
			for (auto* btn : view->findChildren<QPushButton*>())
			{
				if (btn->isCheckable() && btn->text() == QStringLiteral("WT"))
				{
					engBtns.append(btn);
				}
			}
			QCOMPARE(engBtns.size(), 2);
			std::sort(engBtns.begin(), engBtns.end(), [&](QPushButton* a, QPushButton* b) {
				return a->mapTo(view.get(), QPoint(0, 0)).x() < b->mapTo(view.get(), QPoint(0, 0)).x();
			});
			QPushButton* engABtn = engBtns[0];
			QPushButton* engBBtn = engBtns[1];

			QList<QWidget*> waterfalls;
			for (auto* w : view->findChildren<QWidget*>())
			{
				if (w->metaObject()->className() == QByteArray("lmms::gui::WaveForgeWaterfallWidget"))
				{
					waterfalls.append(w);
				}
			}
			QCOMPARE(waterfalls.size(), 2);
			std::sort(waterfalls.begin(), waterfalls.end(), [&](QWidget* a, QWidget* b) {
				return a->mapTo(view.get(), QPoint(0, 0)).x() < b->mapTo(view.get(), QPoint(0, 0)).x();
			});
			QWidget* wfA = waterfalls[0];
			QWidget* wfB = waterfalls[1];

			auto hasAccessibleKnob = [&](const QString& label) {
				for (auto* w : view->findChildren<QWidget*>())
				{
					if (w->accessibleName() == label) { return true; }
				}
				return false;
			};

			// Switch OSC B -> GRN (Hybrid WT + GRN)
			engBBtn->click();
			QApplication::processEvents();
			QVERIFY(engBBtn->isChecked());
			QCOMPARE(engBBtn->text(), QStringLiteral("GRN"));
			QVERIFY(hasAccessibleKnob(QStringLiteral("SIZE")));
			QVERIFY(hasAccessibleKnob(QStringLiteral("DENS")));
			QVERIFY(hasAccessibleKnob(QStringLiteral("SPRAY")));

			// Play a chord so live grain clouds populate the visualizer
			const f_cnt_t fpp = Engine::audioEngine()->framesPerPeriod();
			std::vector<SampleFrame> outBuf(static_cast<size_t>(fpp));
			Note n1(TimePos(192), TimePos(0), 60, DefaultVolume, DefaultPanning);
			Note n2(TimePos(192), TimePos(0), 64, DefaultVolume, DefaultPanning);
			Note n3(TimePos(192), TimePos(0), 67, DefaultVolume, DefaultPanning);
			auto* h1 = NotePlayHandleManager::acquire(trackGui, 0, fpp * 40, n1);
			auto* h2 = NotePlayHandleManager::acquire(trackGui, 0, fpp * 40, n2);
			auto* h3 = NotePlayHandleManager::acquire(trackGui, 0, fpp * 40, n3);
			instGui->playNote(h1, outBuf.data());
			instGui->playNote(h2, outBuf.data());
			instGui->playNote(h3, outBuf.data());
			for (int b = 0; b < 12; ++b) { instGui->play(outBuf.data()); }
			wfB->update();
			QApplication::processEvents();

			const QString shotDir = qEnvironmentVariable("OPENLOOPS_WF_SCREENSHOT_DIR");
			if (!shotDir.isEmpty())
			{
				QDir().mkpath(shotDir);
				view->grab().save(shotDir + QStringLiteral("/waveforge_granular_wt_grn.png"));
			}

			// Switch OSC A -> GRN (Dual GRN + GRN) and load our temp WAV into OSC A
			engABtn->click();
			QApplication::processEvents();
			QVERIFY(engABtn->isChecked());
			QCOMPARE(engABtn->text(), QStringLiteral("GRN"));
			QVERIFY(hasAccessibleKnob(QStringLiteral("JIT")));

			bool guiLoadOk = false;
			QVERIFY(QMetaObject::invokeMethod(instGui, "loadGranularFile",
				Q_RETURN_ARG(bool, guiLoadOk), Q_ARG(int, 0), Q_ARG(QString, wavPath)));
			QVERIFY(guiLoadOk);
			QApplication::processEvents();

			// Horizontal drag across OSC A granular waveform to scrub osc_a_pos
			const QPointF pStart(wfA->width() * 0.20, wfA->height() * 0.50);
			const QPointF pEnd(wfA->width() * 0.75, wfA->height() * 0.50);
			QMouseEvent pressEv(QEvent::MouseButtonPress, pStart, wfA->mapToGlobal(pStart.toPoint()),
				Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
			QMouseEvent moveEv(QEvent::MouseMove, pEnd, wfA->mapToGlobal(pEnd.toPoint()),
				Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
			QMouseEvent relEv(QEvent::MouseButtonRelease, pEnd, wfA->mapToGlobal(pEnd.toPoint()),
				Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
			QCoreApplication::sendEvent(wfA, &pressEv);
			QCoreApplication::sendEvent(wfA, &moveEv);
			QCoreApplication::sendEvent(wfA, &relEv);
			QApplication::processEvents();

			const double scrubbedPos = readAttr(saveXml(instGui), QStringLiteral("osc_a_pos")).toDouble();
			QVERIFY2(scrubbedPos > 0.60,
				qPrintable(QStringLiteral("Expected horizontal scrub to move osc_a_pos > 0.60, got %1").arg(scrubbedPos)));

			for (int b = 0; b < 10; ++b) { instGui->play(outBuf.data()); }
			wfA->update();
			wfB->update();
			QApplication::processEvents();

			if (!shotDir.isEmpty())
			{
				view->grab().save(shotDir + QStringLiteral("/waveforge_granular_dual.png"));
			}

			instGui->deleteNotePluginData(h1); NotePlayHandleManager::release(h1);
			instGui->deleteNotePluginData(h2); NotePlayHandleManager::release(h2);
			instGui->deleteNotePluginData(h3); NotePlayHandleManager::release(h3);
			view.reset();
		}

		delete trackGui;
		delete track2;
		delete track;
	}

	void granularFactorySamplesPitchAndPresetAudioPreviews()
	{
		// 1. Offline YIN root pitch estimation accuracy + noise fallback
		{
			auto makeHarmonic = [](double freqHz, double sr, int len) {
				std::vector<SampleFrame> fr(static_cast<size_t>(len));
				for (int i = 0; i < len; ++i)
				{
					const double t = static_cast<double>(i) / sr;
					const float s = static_cast<float>(
						0.55 * std::sin(2.0 * std::numbers::pi * freqHz * t)
						+ 0.25 * std::sin(2.0 * std::numbers::pi * 2.0 * freqHz * t)
						+ 0.12 * std::sin(2.0 * std::numbers::pi * 3.0 * freqHz * t));
					fr[static_cast<size_t>(i)] = {s, s};
				}
				return fr;
			};

			const float est440 = WaveForgeTableBuilder::estimateGranularRootFreq(makeHarmonic(440.0, 44100.0, 8192), 44100.0);
			QVERIFY2(std::abs(est440 - 440.0f) < 440.0f * 0.03f,
				qPrintable(QStringLiteral("Expected ~440 Hz, got %1 Hz").arg(est440)));

			const float estC3 = WaveForgeTableBuilder::estimateGranularRootFreq(makeHarmonic(130.8128, 44100.0, 16384), 44100.0);
			QVERIFY2(std::abs(estC3 - 130.8128f) < 130.8128f * 0.03f,
				qPrintable(QStringLiteral("Expected ~130.81 Hz, got %1 Hz").arg(estC3)));

			std::vector<SampleFrame> noise(8192);
			uint32_t rng = 0x12345678u;
			for (auto& fr : noise)
			{
				rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
				const float v = (static_cast<float>(rng & 0xFFFFu) / 32768.0f - 1.0f) * 0.6f;
				fr = {v, v};
			}
			const float estNoise = WaveForgeTableBuilder::estimateGranularRootFreq(noise, 44100.0);
			QVERIFY2(std::abs(estNoise - 261.6256f) < 0.01f,
				qPrintable(QStringLiteral("Expected C4 fallback on white noise, got %1 Hz").arg(estNoise)));
		}

		// 2. Verify all 8 factory granular presets (43..50) load cleanly and render rich musical preview phrases
		struct NoteEventDef
		{
			double startSec;
			double durSec;
			int midiKey;
			int vol; // 0..200 (100 = DefaultVolume)
		};
		struct PresetPreviewDef
		{
			const char* matchName;
			const char* slug;
			const char* title;
			const char* engineBadge;
			const char* samplesLabel;
			const char* vibe;
			const char* macros[4];
			std::vector<NoteEventDef> notes;
		};

		const std::vector<PresetPreviewDef> defs = {
			{
				"43 Celestial Bell Shimmer", "43_celestial_bell_shimmer", "43 Celestial Bell Shimmer",
				"WT + GRN (Shimmer)", "Analog WT · bell_choir01",
				"Warm analog bed haloed by floating +12 st choir bell grains (Sigur Rós / Pigments shimmer).",
				{"SHIMMER", "CLOUD", "BLOOM", "SPRAY"},
				{
					{0.05, 2.55, 60, 95}, {0.08, 2.52, 64, 90}, {0.11, 2.49, 67, 88}, {0.14, 2.46, 71, 86}, {0.18, 2.42, 74, 84},
					{2.65, 2.45, 57, 96}, {2.68, 2.42, 64, 90}, {2.71, 2.39, 67, 88}, {2.74, 2.36, 71, 86}, {2.78, 2.32, 72, 84}
				}
			},
			{
				"44 Frozen Cello Cathedral", "44_frozen_cello_cathedral", "44 Frozen Cello Cathedral",
				"GRN (Freeze) + GRN (SubCloud)", "cello01 · church_organ01",
				"Breathless bowed cello frozen mid-stroke over a cavernous -12 st pipe organ sub-cloud.",
				{"BOW POS", "ORGAN SUB", "DARKNESS", "SPRAY"},
				{
					{0.05, 2.60, 50, 102}, {0.10, 2.55, 57, 94}, {0.20, 2.45, 65, 88},
					{2.70, 2.45, 46, 102}, {2.75, 2.40, 53, 94}, {2.82, 2.33, 62, 88}, {3.15, 2.00, 69, 82}
				}
			},
			{
				"45 Breathed Acoustic Strings", "45_breathed_acoustic_strings", "45 Breathed Acoustic Strings",
				"GRN (Smooth) + GRN (Air)", "violin_fingered01 · breath01",
				"Fragile lo-fi chamber strings wrapped in an intimate human-breath halo (LABS / Bon Iver feel).",
				{"AIR", "WARBLE", "FRAGILE", "SWELL"},
				{
					{0.05, 1.75, 53, 96}, {0.08, 1.72, 60, 90}, {0.11, 1.69, 64, 88}, {0.14, 1.66, 69, 84},
					{1.85, 1.70, 52, 96}, {1.88, 1.67, 59, 90}, {1.91, 1.64, 62, 88}, {1.94, 1.61, 67, 84},
					{3.60, 1.55, 57, 98}, {3.63, 1.52, 60, 92}, {3.66, 1.49, 64, 88}, {3.69, 1.46, 71, 84}
				}
			},
			{
				"46 Wind Chime Glass Cloud", "46_wind_chime_glass_cloud", "46 Wind Chime Glass Cloud",
				"WT (FM/Bell) + GRN (Chaos)", "FM/Bell WT · wind_chimes01",
				"Crystalline mallet pluck attack blooming into a scattered stereo rainstorm of wind chimes.",
				{"RAIN", "SCATTER", "SPARKLE", "GLOW"},
				{
					{0.05, 2.2, 67, 96}, {0.32, 2.0, 69, 92}, {0.58, 2.0, 74, 92}, {0.86, 2.0, 76, 90}, {1.18, 2.1, 83, 86},
					{2.45, 2.4, 64, 94}, {2.72, 2.2, 71, 90}, {3.00, 2.1, 74, 88}, {3.32, 1.9, 79, 86}
				}
			},
			{
				"47 Reverse Guitar Tape Clouds", "47_reverse_guitar_tape_clouds", "47 Reverse Guitar Tape Clouds",
				"GRN (Reverse) + GRN (Smooth)", "steel_guitar01 · e_piano_accord01",
				"Backwards-swelling guitar clouds floating over warm electric piano chords (Mood / NightSky pedal vibe).",
				{"REV SWELL", "DRIFT", "TAPE", "WASH"},
				{
					{0.05, 2.55, 51, 96}, {0.14, 2.46, 58, 92}, {0.23, 2.37, 62, 88}, {0.32, 2.28, 67, 86},
					{2.65, 2.45, 48, 98}, {2.74, 2.36, 55, 92}, {2.83, 2.27, 58, 88}, {2.92, 2.18, 62, 86}
				}
			},
			{
				"48 Granular FM Neuro Monster", "48_granular_fm_neuro_monster", "48 Granular FM Neuro Monster",
				"WT (FM B→A) + GRN (SubCloud)", "Digital WT · horror_bass01",
				"Tearing mono-legato DnB/Psy bass where a granular cloud FM-modulates the wavetable carrier + clean sub.",
				{"FM TEAR", "SCRUB", "GRIT", "WOBBLE"},
				{
					{0.05, 1.05, 41, 112}, {0.95, 0.75, 44, 112}, {1.62, 0.85, 48, 112},
					{2.48, 1.00, 41, 114}, {3.42, 0.72, 39, 112}, {4.08, 1.10, 36, 114}
				}
			},
			{
				"49 Glitch Break Scrubber", "49_glitch_break_scrubber", "49 Glitch Break Scrubber",
				"GRN (Smooth) + GRN (Reverse)", "jungle01 · metalish_dong01",
				"Tempo-synced Wave Seq Curve scrubbing pitched slices of a classic jungle breakbeat + reverse metal.",
				{"SLICE", "OFFSET", "CHAOS", "FILTER"},
				{
					{0.05, 1.25, 60, 108}, {1.35, 1.25, 63, 108}, {2.65, 1.25, 67, 108}, {3.95, 1.20, 65, 108}
				}
			},
			{
				"50 Dusty Baroque Glitch Harp", "50_dusty_baroque_glitch_harp", "50 Dusty Baroque Glitch Harp",
				"GRN (Smooth) + GRN (Shimmer)", "harpsichord01 · flute01",
				"Crisp harpsichord plucks fracturing into granular echoes under an airy +12 st flute shimmer halo.",
				{"FRACTURE", "FLUTE", "COMB", "SPACE"},
				{
					{0.05, 1.1, 57, 102}, {0.32, 1.0, 64, 96}, {0.60, 1.0, 69, 98}, {0.88, 1.0, 72, 96},
					{1.30, 0.9, 71, 96}, {1.58, 0.9, 68, 94}, {1.88, 1.0, 64, 94},
					{2.45, 2.5, 57, 100}, {2.52, 2.43, 60, 96}, {2.59, 2.36, 64, 94}, {2.66, 2.29, 69, 92}
				}
			}
		};

		const auto allPresets = InstrumentTrack::findPresetsForInstrument(QStringLiteral("waveforge"));
		auto findPresetPath = [&](const char* substr) -> QString {
			const QString key = QString::fromUtf8(substr);
			for (const auto& pair : allPresets)
			{
				if (pair.first.contains(key, Qt::CaseInsensitive)) { return pair.second; }
			}
			return QString();
		};

		const double sr = static_cast<double>(Engine::audioEngine()->outputSampleRate());
		const f_cnt_t fpp = Engine::audioEngine()->framesPerPeriod();
		const double durationSec = 5.5;
		const int totalBlocks = std::max(1, static_cast<int>(std::ceil(durationSec * sr / static_cast<double>(fpp))));
		const QString previewDir = qEnvironmentVariable("OPENLOOPS_WF_AUDIO_PREVIEW_DIR");
		if (!previewDir.isEmpty())
		{
			QDir().mkpath(previewDir);
		}
		QJsonArray manifest;

		for (const auto& def : defs)
		{
			const QString path = findPresetPath(def.matchName);
			QVERIFY2(!path.isEmpty(), qPrintable(QStringLiteral("Missing granular preset: %1").arg(def.matchName)));

			auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
			QVERIFY(track != nullptr);
			QVERIFY2(track->loadPresetFile(path, true), qPrintable(QStringLiteral("Failed to load %1").arg(path)));
			Instrument* inst = track->instrument();
			QVERIFY(inst != nullptr);

			QDomDocument d(QStringLiteral("wf-gran-check"));
			QDomElement parent = d.createElement(QStringLiteral("instrument"));
			const QDomElement savedEl = inst->saveState(d, parent);
			auto readAttr = [](const QDomElement& el, const QString& name) -> QString {
				if (el.hasAttribute(name)) { return el.attribute(name); }
				const QDomElement ch = el.firstChildElement(name);
				return (!ch.isNull() && ch.hasAttribute(QStringLiteral("value"))) ? ch.attribute(QStringLiteral("value")) : QString();
			};
			const bool hasGranA = (readAttr(savedEl, QStringLiteral("osc_a_engine")) == QStringLiteral("1"))
				&& !savedEl.attribute(QStringLiteral("granular_path_a")).isEmpty();
			const bool hasGranB = (readAttr(savedEl, QStringLiteral("osc_b_engine")) == QStringLiteral("1"))
				&& !savedEl.attribute(QStringLiteral("granular_path_b")).isEmpty();
			QVERIFY2(hasGranA || hasGranB,
				qPrintable(QStringLiteral("Preset '%1' has no active granular factory sample").arg(def.title)));

			struct ActiveHandle
			{
				NotePlayHandle* h = nullptr;
				int offBlock = 0;
			};
			std::vector<ActiveHandle> active;
			std::vector<SampleFrame> blockBuf(static_cast<size_t>(fpp));
			std::vector<SampleFrame> rendered;
			rendered.reserve(static_cast<size_t>(totalBlocks * fpp));

			AudioBuffer ab(fpp, 2);
			ab.allocateInterleavedBuffer();
			EffectChain* fx = track->audioBusHandle()->effects();

			{
				// Pause AudioDummy background thread so it cannot race on inst->play() or fx->processAudioBuffer()
				struct ModelChangeGuard
				{
					ModelChangeGuard() { Engine::audioEngine()->requestChangeInModel(); }
					~ModelChangeGuard() { Engine::audioEngine()->doneChangeInModel(); }
				} guard;

				for (int blk = 0; blk < totalBlocks; ++blk)
				{
					const double tStart = static_cast<double>(blk * fpp) / sr;
					const double tEnd = static_cast<double>((blk + 1) * fpp) / sr;

					for (const auto& ne : def.notes)
					{
						if (ne.startSec >= tStart && ne.startSec < tEnd)
						{
							Note n(TimePos(192), TimePos(0), ne.midiKey, ne.vol, DefaultPanning);
							const int durFrames = std::max<int>(fpp, static_cast<int>(ne.durSec * sr));
							auto* nph = NotePlayHandleManager::acquire(track, 0, durFrames, n);
							inst->playNote(nph, blockBuf.data());
							active.push_back({nph, blk + std::max(1, static_cast<int>(ne.durSec * sr / static_cast<double>(fpp)))});
						}
					}

					for (auto it = active.begin(); it != active.end();)
					{
						if (blk >= it->offBlock)
						{
							inst->deleteNotePluginData(it->h);
							NotePlayHandleManager::release(it->h);
							it = active.erase(it);
						}
						else
						{
							++it;
						}
					}

					std::fill(blockBuf.begin(), blockBuf.end(), SampleFrame{0.0f, 0.0f});
					inst->play(blockBuf.data());

					if (fx && fx->isEnabled() && !fx->effects().empty())
					{
						auto sf = ab.interleavedBuffer().asSampleFrames();
						for (f_cnt_t i = 0; i < fpp; ++i)
						{
							sf[i] = blockBuf[static_cast<size_t>(i)];
						}
						toPlanar(ab.interleavedBuffer(), ab.groupBuffers(0));
						ab.updateAllSilenceFlags();
						fx->processAudioBuffer(ab);
						const auto grp = ab.groupBuffers(0);
						for (f_cnt_t i = 0; i < fpp; ++i)
						{
							blockBuf[static_cast<size_t>(i)] = SampleFrame{grp.buffer(0)[i], grp.buffer(1)[i]};
						}
					}

					for (const auto& fr : blockBuf)
					{
						QVERIFY(std::isfinite(fr[0]) && std::isfinite(fr[1]));
						rendered.push_back(fr);
					}
				}

				for (auto& ah : active)
				{
					inst->deleteNotePluginData(ah.h);
					NotePlayHandleManager::release(ah.h);
				}
				active.clear();
			}

			const double rawRms = rmsOf(rendered, 0);
			QVERIFY2(rawRms > 0.015,
				qPrintable(QStringLiteral("Preset '%1' rendered too quietly (RMS=%2)").arg(def.title).arg(rawRms)));

			// Regression check: smooth ambient presets must have zero block-boundary step clicks
			const QString slugStr = QString::fromUtf8(def.slug);
			if (slugStr.startsWith(QStringLiteral("43_")) || slugStr.startsWith(QStringLiteral("44_"))
				|| slugStr.startsWith(QStringLiteral("45_")) || slugStr.startsWith(QStringLiteral("47_")))
			{
				float prePeak = 0.0f;
				for (const auto& fr : rendered)
				{
					prePeak = std::max(prePeak, std::max(std::abs(fr[0]), std::abs(fr[1])));
				}
				const float jumpThresh = (prePeak > 1e-5f) ? (0.18f * (prePeak / 0.80f)) : 0.18f;
				const size_t startIdx = static_cast<size_t>(sr * 0.01);
				int blockBoundaryJumps = 0;
				int interiorJumps = 0;
				int boundarySamples = 0;
				int interiorSamples = 0;
				for (size_t i = std::max<size_t>(1, startIdx); i < rendered.size(); ++i)
				{
					const float dL = std::abs(rendered[i][0] - rendered[i - 1][0]);
					const float dR = std::abs(rendered[i][1] - rendered[i - 1][1]);
					const bool jumped = (dL > jumpThresh || dR > jumpThresh);
					if ((i % static_cast<size_t>(fpp)) == 0)
					{
						++boundarySamples;
						if (jumped) { ++blockBoundaryJumps; }
					}
					else
					{
						++interiorSamples;
						if (jumped) { ++interiorJumps; }
					}
				}
				if (slugStr.startsWith(QStringLiteral("45_")))
				{
					// Unfiltered breath01.ogg naturally has high-frequency air transients throughout;
					// verify block boundaries have no excess click rate vs interior samples.
					const double bRate = static_cast<double>(blockBoundaryJumps) / std::max(1, boundarySamples);
					const double iRate = static_cast<double>(interiorJumps) / std::max(1, interiorSamples);
					QVERIFY2(blockBoundaryJumps == 0 || bRate <= iRate * 3.0 + 0.002,
						qPrintable(QStringLiteral("Preset '%1' showed block-boundary spike (%2/%3 vs interior %4/%5)")
							.arg(def.title).arg(blockBoundaryJumps).arg(boundarySamples).arg(interiorJumps).arg(interiorSamples)));
				}
				else
				{
					QVERIFY2(blockBoundaryJumps == 0,
						qPrintable(QStringLiteral("Preset '%1' had %2 block-boundary clicks (>0.18 normalized)")
							.arg(def.title).arg(blockBoundaryJumps)));
				}
			}

			if (!previewDir.isEmpty())
			{
				// Smooth 250 ms cosine fade-out + normalize peak to -2.0 dBFS (0.80f) for MP3 inter-sample headroom
				const size_t nFrames = rendered.size();
				const size_t fadeLen = std::min<size_t>(nFrames, static_cast<size_t>(sr * 0.25));
				for (size_t i = 0; i < fadeLen; ++i)
				{
					const float g = static_cast<float>(0.5 * (1.0 + std::cos(std::numbers::pi * static_cast<double>(i) / static_cast<double>(fadeLen))));
					rendered[nFrames - fadeLen + i][0] *= g;
					rendered[nFrames - fadeLen + i][1] *= g;
				}
				float peak = 0.0f;
				for (const auto& fr : rendered)
				{
					peak = std::max(peak, std::max(std::abs(fr[0]), std::abs(fr[1])));
				}
				if (peak > 1e-5f)
				{
					const float norm = 0.80f / peak;
					for (auto& fr : rendered)
					{
						fr[0] *= norm;
						fr[1] *= norm;
					}
				}

				const double normRms = rmsOf(rendered, 0);
				const double rmsDb = (normRms > 1e-6) ? 20.0 * std::log10(normRms) : -60.0;

				// Compute 96-bin peak waveform overview
				QJsonArray peaks;
				constexpr int kBins = 96;
				const size_t binSize = std::max<size_t>(1, nFrames / kBins);
				for (int b = 0; b < kBins; ++b)
				{
					const size_t s0 = static_cast<size_t>(b) * binSize;
					const size_t s1 = std::min<size_t>(nFrames, s0 + binSize);
					float bp = 0.0f;
					for (size_t i = s0; i < s1; ++i)
					{
						bp = std::max(bp, std::max(std::abs(rendered[i][0]), std::abs(rendered[i][1])));
					}
					peaks.append(std::round(bp * 1000.0) / 1000.0);
				}

				std::vector<float> interleaved(nFrames * 2);
				for (size_t i = 0; i < nFrames; ++i)
				{
					interleaved[i * 2] = rendered[i][0];
					interleaved[i * 2 + 1] = rendered[i][1];
				}

				// Encode MP3 via libsndfile (fallback to OGG/Vorbis if needed)
				QString ext = QStringLiteral(".mp3");
				QString mime = QStringLiteral("audio/mpeg");
				QString outPath = previewDir + QLatin1Char('/') + QString::fromUtf8(def.slug) + ext;

				SF_INFO info{};
				info.samplerate = static_cast<int>(std::lround(sr));
				info.channels = 2;
				info.format = SF_FORMAT_MPEG | SF_FORMAT_MPEG_LAYER_III;
				SNDFILE* sf = sf_open(outPath.toUtf8().constData(), SFM_WRITE, &info);
				if (sf)
				{
					double quality = 0.6;
					sf_command(sf, SFC_SET_COMPRESSION_LEVEL, &quality, sizeof(quality));
				}
				else
				{
					ext = QStringLiteral(".ogg");
					mime = QStringLiteral("audio/ogg");
					outPath = previewDir + QLatin1Char('/') + QString::fromUtf8(def.slug) + ext;
					info = {};
					info.samplerate = static_cast<int>(std::lround(sr));
					info.channels = 2;
					info.format = SF_FORMAT_OGG | SF_FORMAT_VORBIS;
					sf = sf_open(outPath.toUtf8().constData(), SFM_WRITE, &info);
				}
				QVERIFY2(sf != nullptr, qPrintable(QStringLiteral("Failed to encode preview: %1").arg(outPath)));
				const sf_count_t written = sf_writef_float(sf, interleaved.data(), static_cast<sf_count_t>(nFrames));
				sf_close(sf);
				QCOMPARE(written, static_cast<sf_count_t>(nFrames));

				QJsonArray macroArr;
				for (int m = 0; m < 4; ++m) { macroArr.append(QString::fromUtf8(def.macros[m])); }
				QJsonObject obj;
				obj[QStringLiteral("slug")] = QString::fromUtf8(def.slug);
				obj[QStringLiteral("title")] = QString::fromUtf8(def.title);
				obj[QStringLiteral("file")] = QString::fromUtf8(def.slug) + ext;
				obj[QStringLiteral("mime")] = mime;
				obj[QStringLiteral("engine")] = QString::fromUtf8(def.engineBadge);
				obj[QStringLiteral("samples")] = QString::fromUtf8(def.samplesLabel);
				obj[QStringLiteral("vibe")] = QString::fromUtf8(def.vibe);
				obj[QStringLiteral("macros")] = macroArr;
				obj[QStringLiteral("duration")] = std::round((static_cast<double>(nFrames) / sr) * 100.0) / 100.0;
				obj[QStringLiteral("rmsDb")] = std::round(rmsDb * 10.0) / 10.0;
				obj[QStringLiteral("peaks")] = peaks;
				manifest.append(obj);
			}

			delete track;
		}

		if (!previewDir.isEmpty())
		{
			QFile mf(previewDir + QStringLiteral("/previews.json"));
			QVERIFY(mf.open(QIODevice::WriteOnly | QIODevice::Truncate));
			mf.write(QJsonDocument(manifest).toJson(QJsonDocument::Indented));
		}
	}

	void rudessHighGainLeadsModWheelVibratoAndPreviews()
	{
		// 1. Unit test MW×LFO1 and AT×LFO1 vibrato depth gating
		{
			auto bankA = std::make_unique<WaveForgeWavetableBank>();
			auto bankB = std::make_unique<WaveForgeWavetableBank>();
			WaveForgeTableBuilder::buildFactoryBank(0, *bankA);
			WaveForgeTableBuilder::buildFactoryBank(1, *bankB);

			auto renderWith = [&](WaveForgeModSource src, float mw, float at) {
				WaveForgeDsp dsp;
				WaveForgeDsp::Params p;
				p.bankA = bankA.get();
				p.bankB = bankB.get();
				p.oscAPos = 0.25f;
				p.oscALevel = 0.9f;
				p.oscBLevel = 0.0f;
				p.oscAPhaseRand = 0.0f;
				p.filterCutoffHz = 12000.0f;
				p.ampAttackSec = 0.002f;
				p.ampSustain = 1.0f;
				p.lfo[0] = {WaveForgeLfoShape::Sine, false, 6.0f, 4, true};
				p.modMatrix[0] = {src, WaveForgeModDest::PitchAll, 0.08f};
				p.modWheel = mw;
				p.aftertouch = at;
				dsp.setUnisonPhaseRandom(0.0f, 0.0f);
				dsp.noteOn(1, 440.0f, 0.95f, 0.0f);
				std::vector<SampleFrame> out(8192);
				dsp.render(out.data(), static_cast<int>(out.size()), 44100.0, 120.0, p);
				return out;
			};

			auto diffRms = [](const std::vector<SampleFrame>& a, const std::vector<SampleFrame>& b) {
				double sum = 0.0;
				for (size_t i = 256; i < a.size(); ++i)
				{
					const double d = static_cast<double>(a[i][0]) - static_cast<double>(b[i][0]);
					sum += d * d;
				}
				return std::sqrt(sum / static_cast<double>(a.size() - 256));
			};

			const auto dryRef = renderWith(WaveForgeModSource::None, 0.0f, 0.0f);
			const auto mwOff = renderWith(WaveForgeModSource::ModWheelLfo1, 0.0f, 0.0f);
			const auto mwOn = renderWith(WaveForgeModSource::ModWheelLfo1, 1.0f, 0.0f);
			const auto atOff = renderWith(WaveForgeModSource::AftertouchLfo1, 0.0f, 0.0f);
			const auto atOn = renderWith(WaveForgeModSource::AftertouchLfo1, 0.0f, 1.0f);

			QVERIFY2(diffRms(dryRef, mwOff) < 1e-4, "MW×LFO1 leaked pitch modulation when MW=0");
			QVERIFY2(diffRms(dryRef, atOff) < 1e-4, "AT×LFO1 leaked pitch modulation when AT=0");
			QVERIFY2(diffRms(dryRef, mwOn) > 0.05, "MW×LFO1 did not modulate pitch when MW=1");
			QVERIFY2(diffRms(dryRef, atOn) > 0.05, "AT×LFO1 did not modulate pitch when AT=1");
		}

		// 2. Load all 4 Rudess high-gain solo presets, verify FX chains, and render musical previews
		struct NoteEventDef { double startSec; double durSec; int midiKey; int vol; };
		struct CcEventDef { double timeSec; int cc; int val; };
		struct PresetPreviewDef
		{
			const char* matchName;
			const char* slug;
			const char* title;
			const char* engineBadge;
			const char* samplesLabel;
			const char* vibe;
			const char* macros[4];
			int expectedFxCount;
			std::vector<NoteEventDef> notes;
			std::vector<CcEventDef> ccs;
		};

		const std::vector<PresetPreviewDef> defs = {
			{
				"51 Rudess Liquid Tension Lead", "51_rudess_liquid_tension_lead", "51 Rudess Liquid Tension Lead",
				"WT (Sync) + +7st Fifth", "Analog WT · Digital +7st · Cab EQ",
				"Singing mono-legato prog lead with +7 st harmonic feedback, 4×12 cab EQ, stereo delay, and CC1 vibrato swell.",
				{"SCREAM", "FIFTH FB", "GAIN", "VIBRATO"},
				4,
				{
					// Fast D-minor / Dorian shred run into singing vibrato climax!
					{0.05, 0.24, 62, 108}, {0.26, 0.20, 65, 106}, {0.42, 0.20, 69, 108}, {0.58, 0.20, 72, 108},
					{0.74, 0.20, 74, 110}, {0.90, 0.18, 72, 106}, {1.04, 0.18, 69, 106}, {1.18, 0.20, 70, 108},
					{1.34, 0.22, 69, 108}, {1.52, 0.95, 74, 114}, // singing sustained D5 with MW vibrato!
					{2.55, 0.18, 76, 110}, {2.70, 0.18, 77, 112}, {2.84, 0.18, 76, 108}, {2.98, 0.18, 74, 110},
					{3.12, 0.20, 72, 108}, {3.28, 0.22, 69, 110}, {3.48, 1.55, 74, 116}
				},
				{
					{0.0, 1, 0}, {1.58, 1, 35}, {1.80, 1, 85}, {2.10, 1, 115}, {2.48, 1, 15},
					{3.60, 1, 45}, {3.90, 1, 95}, {4.30, 1, 120}
				}
			},
			{
				"52 Snarling Shred Guitar-Synth", "52_snarling_shred_guitar_synth", "52 Snarling Shred Guitar-Synth",
				"WT (FM B→A) + GRN Guitar", "Digital WT · steel_guitar_heavy_distorted01",
				"Hybrid FM guitar-synth layered with distorted steel guitar grains, Mackity saturation, and Mesa-style cab EQ.",
				{"SHRED FM", "STR GRIT", "AMP GAIN", "PRESENCE"},
				4,
				{
					// Aggressive E-minor prog riff & soaring bend-style lead line
					{0.05, 0.30, 52, 114}, {0.32, 0.22, 55, 110}, {0.50, 0.22, 59, 112}, {0.68, 0.26, 64, 116},
					{0.94, 0.20, 62, 108}, {1.12, 0.20, 59, 108}, {1.28, 0.20, 62, 112}, {1.46, 0.85, 64, 116},
					{2.38, 0.16, 67, 112}, {2.52, 0.16, 69, 112}, {2.66, 0.16, 71, 114}, {2.80, 0.16, 74, 114},
					{2.94, 0.18, 71, 110}, {3.10, 0.20, 74, 114}, {3.28, 1.65, 76, 118}
				},
				{
					{0.0, 1, 0}, {1.52, 1, 50}, {1.85, 1, 105}, {2.30, 1, 20},
					{3.40, 1, 60}, {3.85, 1, 115}
				}
			},
			{
				"53 Continuum Wah Solo Lead", "53_continuum_wah_solo_lead", "53 Continuum Wah Solo Lead",
				"WT (Formant) + AutoFilter Wah", "Formant WT · +12st Octave · Wah",
				"Expressive gliding Octavarium/Continuum lead with Formant filter, AutoFilter envelope wah, and creamy Tube drive.",
				{"WAH", "SING", "OCTAVE", "DRIVE"},
				5,
				{
					// Sweeping legato glide phrase highlighting 72ms portamento + AutoFilter wah
					{0.05, 0.65, 60, 110}, {0.62, 0.55, 67, 112}, {1.10, 0.45, 72, 114}, {1.48, 0.90, 71, 114},
					{2.32, 0.50, 67, 110}, {2.76, 0.50, 64, 110}, {3.20, 0.45, 69, 112}, {3.58, 1.45, 72, 116}
				},
				{
					{0.0, 1, 10}, {0.75, 1, 70}, {1.55, 1, 115}, {2.25, 1, 30},
					{3.65, 1, 80}, {4.10, 1, 122}
				}
			},
			{
				"54 Monster Prog B3 Shred Organ", "54_monster_prog_b3_shred_organ", "54 Monster Prog B3 Shred Organ",
				"WT (Custom B3 Drawbars) + Rotary", "888868468 Harmonics · Key Click · Leslie",
				"Overdriven Dream Theater B3 prog organ with custom drawbar partials, key click, fast Leslie rotary, and horn cab EQ.",
				{"OVERDRIVE", "SCREAM", "CLICK", "TONE"},
				4,
				{
					// Punchy prog organ power-chord riff + soaring double-stop solo
					{0.05, 0.36, 55, 114}, {0.05, 0.36, 62, 108},
					{0.44, 0.34, 58, 114}, {0.44, 0.34, 65, 108},
					{0.82, 0.34, 60, 116}, {0.82, 0.34, 67, 110},
					{1.20, 0.22, 62, 114}, {1.40, 0.22, 65, 114}, {1.58, 0.22, 67, 116}, {1.76, 0.24, 69, 116},
					{2.02, 0.65, 70, 116}, {2.02, 0.65, 74, 110},
					{2.74, 0.22, 67, 114}, {2.94, 0.22, 70, 116}, {3.14, 0.24, 72, 116},
					{3.40, 1.55, 67, 114}, {3.40, 1.55, 74, 112}, {3.40, 1.55, 79, 108}
				},
				{
					{0.0, 1, 20}, {1.90, 1, 90}, {3.45, 1, 120}
				}
			}
		};

		const auto allPresets = InstrumentTrack::findPresetsForInstrument(QStringLiteral("waveforge"));
		auto findPresetPath = [&](const char* substr) -> QString {
			const QString key = QString::fromUtf8(substr);
			for (const auto& pair : allPresets)
			{
				if (pair.first.contains(key, Qt::CaseInsensitive)) { return pair.second; }
			}
			return QString();
		};

		const double sr = static_cast<double>(Engine::audioEngine()->outputSampleRate());
		const f_cnt_t fpp = Engine::audioEngine()->framesPerPeriod();
		const double durationSec = 5.4;
		const int totalBlocks = std::max(1, static_cast<int>(std::ceil(durationSec * sr / static_cast<double>(fpp))));
		const QString previewDir = qEnvironmentVariable("OPENLOOPS_WF_RUDESS_PREVIEW_DIR");
		if (!previewDir.isEmpty())
		{
			QDir().mkpath(previewDir);
		}
		QJsonArray manifest;

		for (const auto& def : defs)
		{
			const QString path = findPresetPath(def.matchName);
			QVERIFY2(!path.isEmpty(), qPrintable(QStringLiteral("Missing Rudess preset: %1").arg(def.matchName)));

			auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
			QVERIFY(track != nullptr);
			QVERIFY2(track->loadPresetFile(path, true), qPrintable(QStringLiteral("Failed to load %1").arg(path)));
			Instrument* inst = track->instrument();
			QVERIFY(inst != nullptr);

			EffectChain* fx = track->audioBusHandle()->effects();
			QVERIFY(fx != nullptr);
			QCOMPARE(static_cast<int>(fx->effects().size()), def.expectedFxCount);

			struct ActiveHandle { NotePlayHandle* h = nullptr; int offBlock = 0; };
			std::vector<ActiveHandle> active;
			std::vector<SampleFrame> blockBuf(static_cast<size_t>(fpp));
			std::vector<SampleFrame> rendered;
			rendered.reserve(static_cast<size_t>(totalBlocks * fpp));

			AudioBuffer ab(fpp, 2);
			ab.allocateInterleavedBuffer();

			{
				struct ModelChangeGuard
				{
					ModelChangeGuard() { Engine::audioEngine()->requestChangeInModel(); }
					~ModelChangeGuard() { Engine::audioEngine()->doneChangeInModel(); }
				} guard;

				for (int blk = 0; blk < totalBlocks; ++blk)
				{
					const double tStart = static_cast<double>(blk * fpp) / sr;
					const double tEnd = static_cast<double>((blk + 1) * fpp) / sr;

					for (const auto& ce : def.ccs)
					{
						if (ce.timeSec >= tStart && ce.timeSec < tEnd)
						{
							inst->handleMidiEvent(MidiEvent(MidiControlChange, 0, ce.cc, ce.val));
						}
					}

					for (const auto& ne : def.notes)
					{
						if (ne.startSec >= tStart && ne.startSec < tEnd)
						{
							Note n(TimePos(192), TimePos(0), ne.midiKey, ne.vol, DefaultPanning);
							const int durFrames = std::max<int>(fpp, static_cast<int>(ne.durSec * sr));
							auto* nph = NotePlayHandleManager::acquire(track, 0, durFrames, n);
							inst->playNote(nph, blockBuf.data());
							active.push_back({nph, blk + std::max(1, static_cast<int>(ne.durSec * sr / static_cast<double>(fpp)))});
						}
					}

					for (auto it = active.begin(); it != active.end();)
					{
						if (blk >= it->offBlock)
						{
							inst->deleteNotePluginData(it->h);
							NotePlayHandleManager::release(it->h);
							it = active.erase(it);
						}
						else { ++it; }
					}

					std::fill(blockBuf.begin(), blockBuf.end(), SampleFrame{0.0f, 0.0f});
					inst->play(blockBuf.data());

					if (fx->isEnabled() && !fx->effects().empty())
					{
						auto sf = ab.interleavedBuffer().asSampleFrames();
						for (f_cnt_t i = 0; i < fpp; ++i) { sf[i] = blockBuf[static_cast<size_t>(i)]; }
						toPlanar(ab.interleavedBuffer(), ab.groupBuffers(0));
						ab.updateAllSilenceFlags();
						fx->processAudioBuffer(ab);
						const auto grp = ab.groupBuffers(0);
						for (f_cnt_t i = 0; i < fpp; ++i)
						{
							blockBuf[static_cast<size_t>(i)] = SampleFrame{grp.buffer(0)[i], grp.buffer(1)[i]};
						}
					}

					for (const auto& fr : blockBuf)
					{
						QVERIFY(std::isfinite(fr[0]) && std::isfinite(fr[1]));
						rendered.push_back(fr);
					}
				}

				for (auto& ah : active)
				{
					inst->deleteNotePluginData(ah.h);
					NotePlayHandleManager::release(ah.h);
				}
				active.clear();
			}

			const double rawRms = rmsOf(rendered, 0);
			QVERIFY2(rawRms > 0.02,
				qPrintable(QStringLiteral("Preset '%1' rendered too quietly (RMS=%2)").arg(def.title).arg(rawRms)));

			if (!previewDir.isEmpty())
			{
				const size_t nFrames = rendered.size();
				const size_t fadeLen = std::min<size_t>(nFrames, static_cast<size_t>(sr * 0.25));
				for (size_t i = 0; i < fadeLen; ++i)
				{
					const float g = static_cast<float>(0.5 * (1.0 + std::cos(std::numbers::pi * static_cast<double>(i) / static_cast<double>(fadeLen))));
					rendered[nFrames - fadeLen + i][0] *= g;
					rendered[nFrames - fadeLen + i][1] *= g;
				}
				float peak = 0.0f;
				for (const auto& fr : rendered) { peak = std::max(peak, std::max(std::abs(fr[0]), std::abs(fr[1]))); }
				if (peak > 1e-5f)
				{
					const float norm = 0.80f / peak;
					for (auto& fr : rendered) { fr[0] *= norm; fr[1] *= norm; }
				}

				const double normRms = rmsOf(rendered, 0);
				const double rmsDb = (normRms > 1e-6) ? 20.0 * std::log10(normRms) : -60.0;

				QJsonArray peaks;
				constexpr int kBins = 96;
				const size_t binSize = std::max<size_t>(1, nFrames / kBins);
				for (int b = 0; b < kBins; ++b)
				{
					const size_t s0 = static_cast<size_t>(b) * binSize;
					const size_t s1 = std::min<size_t>(nFrames, s0 + binSize);
					float bp = 0.0f;
					for (size_t i = s0; i < s1; ++i) { bp = std::max(bp, std::max(std::abs(rendered[i][0]), std::abs(rendered[i][1]))); }
					peaks.append(std::round(bp * 1000.0) / 1000.0);
				}

				std::vector<float> interleaved(nFrames * 2);
				for (size_t i = 0; i < nFrames; ++i)
				{
					interleaved[i * 2] = rendered[i][0];
					interleaved[i * 2 + 1] = rendered[i][1];
				}

				QString ext = QStringLiteral(".mp3");
				QString mime = QStringLiteral("audio/mpeg");
				QString outPath = previewDir + QLatin1Char('/') + QString::fromUtf8(def.slug) + ext;

				SF_INFO info{};
				info.samplerate = static_cast<int>(std::lround(sr));
				info.channels = 2;
				info.format = SF_FORMAT_MPEG | SF_FORMAT_MPEG_LAYER_III;
				SNDFILE* sf = sf_open(outPath.toUtf8().constData(), SFM_WRITE, &info);
				if (sf)
				{
					double quality = 0.6;
					sf_command(sf, SFC_SET_COMPRESSION_LEVEL, &quality, sizeof(quality));
				}
				else
				{
					ext = QStringLiteral(".ogg");
					mime = QStringLiteral("audio/ogg");
					outPath = previewDir + QLatin1Char('/') + QString::fromUtf8(def.slug) + ext;
					info = {};
					info.samplerate = static_cast<int>(std::lround(sr));
					info.channels = 2;
					info.format = SF_FORMAT_OGG | SF_FORMAT_VORBIS;
					sf = sf_open(outPath.toUtf8().constData(), SFM_WRITE, &info);
				}
				QVERIFY2(sf != nullptr, qPrintable(QStringLiteral("Failed to encode preview: %1").arg(outPath)));
				const sf_count_t written = sf_writef_float(sf, interleaved.data(), static_cast<sf_count_t>(nFrames));
				sf_close(sf);
				QCOMPARE(written, static_cast<sf_count_t>(nFrames));

				QJsonArray macroArr;
				for (int m = 0; m < 4; ++m) { macroArr.append(QString::fromUtf8(def.macros[m])); }
				QJsonObject obj;
				obj[QStringLiteral("slug")] = QString::fromUtf8(def.slug);
				obj[QStringLiteral("title")] = QString::fromUtf8(def.title);
				obj[QStringLiteral("file")] = QString::fromUtf8(def.slug) + ext;
				obj[QStringLiteral("mime")] = mime;
				obj[QStringLiteral("engine")] = QString::fromUtf8(def.engineBadge);
				obj[QStringLiteral("samples")] = QString::fromUtf8(def.samplesLabel);
				obj[QStringLiteral("vibe")] = QString::fromUtf8(def.vibe);
				obj[QStringLiteral("macros")] = macroArr;
				obj[QStringLiteral("duration")] = std::round((static_cast<double>(nFrames) / sr) * 100.0) / 100.0;
				obj[QStringLiteral("rmsDb")] = std::round(rmsDb * 10.0) / 10.0;
				obj[QStringLiteral("peaks")] = peaks;
				manifest.append(obj);
			}

			delete track;
		}

		if (!previewDir.isEmpty())
		{
			QFile mf(previewDir + QStringLiteral("/previews.json"));
			QVERIFY(mf.open(QIODevice::WriteOnly | QIODevice::Truncate));
			mf.write(QJsonDocument(manifest).toJson(QJsonDocument::Indented));
		}
	}

	void aphexTwinPresetsMicrotuningAndAudioPreviews()
	{
		struct NoteEventDef { double startSec; double durSec; int midiKey; int vol; };
		struct CcEventDef { double timeSec; int cc; int val; };
		struct PresetPreviewDef
		{
			const char* matchName;
			const char* slug;
			const char* title;
			const char* engineBadge;
			const char* samplesLabel;
			const char* vibe;
			const char* macros[4];
			int expectedFxCount;
			bool expectMicrotuning;
			std::vector<NoteEventDef> notes;
			std::vector<CcEventDef> ccs;
		};

		const std::vector<PresetPreviewDef> defs = {
			{
				"55 SAW II Tape Cathedral Pad", "55_saw_ii_tape_cathedral_pad", "55 SAW II Tape Cathedral Pad",
				"WT (Analog + Formant)", "LoFiColor Tape · ReverbSC Galactic",
				"Slow, breathing cassette-tape pad with gentle wow/flutter pitch drift and hiss (Rhubarb / Stone in Focus vibe).",
				{"TAPE WOW", "DUST", "WARMTH", "DRIFT"},
				2, false,
				{
					{0.05, 2.65, 48, 92}, {0.10, 2.60, 55, 86}, {0.16, 2.54, 57, 84}, {0.22, 2.48, 62, 82},
					{2.75, 2.45, 53, 92}, {2.80, 2.40, 60, 86}, {2.86, 2.34, 62, 84}, {2.92, 2.28, 67, 82}
				},
				{}
			},
			{
				"56 Alberto Balsalm Comb Pluck", "56_alberto_balsalm_comb_pluck", "56 Alberto Balsalm Comb Pluck",
				"WT + Comb+ Filter", "Transient Exciter · Comb+ · LoFiColor",
				"Hollow, rubbery woody-metallic comb-filter plucks with playful syncopation (I Care Because You Do).",
				{"HOLLOW", "WOOD/MTL", "CLICK", "ROOM"},
				3, false,
				{
					{0.05, 0.28, 55, 108}, {0.36, 0.26, 62, 98}, {0.66, 0.24, 67, 104}, {0.98, 0.30, 65, 100},
					{1.34, 0.26, 62, 98}, {1.64, 0.28, 55, 110}, {1.98, 0.26, 60, 102}, {2.28, 0.26, 62, 100},
					{2.62, 0.30, 53, 108}, {2.96, 0.26, 60, 100}, {3.26, 0.26, 65, 106}, {3.58, 0.28, 64, 100},
					{3.92, 0.26, 60, 100}, {4.22, 0.32, 62, 108}, {4.58, 0.55, 55, 112}
				},
				{}
			},
			{
				"57 Drukqs Prepared Felt Piano", "57_drukqs_prepared_felt_piano", "57 Drukqs Prepared Felt Piano",
				"WT (Bell) + GRN Piano", "piano01.ogg · Hammer Click · LoFiColor",
				"Fragile felt piano with velocity-mapped mechanical hammer clicks and warm room air (Avril 14th feel).",
				{"FELT", "DETUNE", "HAMMER", "ROOM"},
				2, false,
				{
					{0.05, 1.35, 53, 94}, {0.38, 0.95, 60, 86}, {0.72, 1.15, 68, 92}, {1.05, 0.70, 65, 76},
					{1.42, 1.35, 51, 96}, {1.76, 0.95, 58, 86}, {2.10, 1.15, 67, 94}, {2.44, 0.72, 63, 78},
					{2.82, 1.25, 49, 98}, {3.14, 0.95, 56, 86}, {3.48, 0.90, 63, 88}, {3.80, 0.85, 65, 92},
					{4.12, 1.15, 56, 94}, {4.18, 1.09, 60, 88}, {4.24, 1.03, 63, 86}, {4.30, 0.97, 68, 92}
				},
				{}
			},
			{
				"58 Windowlicker Rubber Acid", "58_windowlicker_rubber_acid", "58 Windowlicker Rubber Acid",
				"WT (PWM + Fold) Legato", "Env3 Pitch Chirp · LP24 · SoftClipper",
				"Squelchy rubber acid bassline with elastic 55 ms slides, high resonance, and snappy pitch-env zaps.",
				{"SQUELCH", "RUBBER", "ACID FOLD", "RES"},
				2, false,
				{
					{0.05, 0.28, 41, 114}, {0.30, 0.24, 53, 116}, {0.56, 0.26, 41, 110}, {0.84, 0.30, 44, 114},
					{1.12, 0.28, 48, 112}, {1.42, 0.26, 46, 116}, {1.68, 0.24, 58, 116}, {1.96, 0.34, 41, 114},
					{2.36, 0.26, 41, 114}, {2.62, 0.24, 44, 112}, {2.86, 0.24, 56, 116}, {3.12, 0.28, 48, 114},
					{3.40, 0.28, 51, 116}, {3.68, 0.26, 48, 114}, {3.94, 0.28, 44, 112}, {4.22, 0.90, 41, 118}
				},
				{
					{0.0, 1, 18}, {0.90, 1, 65}, {1.68, 1, 108}, {2.36, 1, 30}, {3.40, 1, 95}, {4.20, 1, 122}
				}
			},
			{
				"59 Flim Nostalgic Toy-Box FM", "59_flim_nostalgic_toy_box_fm", "59 Flim Nostalgic Toy-Box FM",
				"WT (FM B→A) Bell Keys", "FM/Bell · LFO Pitch Flutter · Chorus",
				"Sweet, bittersweet toy-box FM electric piano keys with delicate pitch instability and stereo echo.",
				{"BELL FM", "WARBLE", "BRIGHT", "ECHO"},
				3, false,
				{
					{0.05, 1.35, 62, 92}, {0.08, 1.32, 66, 86}, {0.11, 1.29, 73, 88}, {0.46, 0.95, 76, 94},
					{0.84, 0.72, 74, 88}, {1.16, 0.72, 73, 86}, {1.48, 1.20, 69, 92},
					{1.90, 1.35, 59, 94}, {1.93, 1.32, 62, 86}, {1.96, 1.29, 69, 88}, {2.32, 0.95, 73, 94},
					{2.70, 0.72, 71, 88}, {3.04, 0.72, 69, 86}, {3.40, 1.65, 66, 94},
					{3.44, 1.61, 69, 88}, {3.48, 1.57, 73, 88}, {3.52, 1.53, 76, 90}
				},
				{}
			},
			{
				"60 Syro Microtonal FM Poly", "60_syro_microtonal_fm_poly", "60 Syro Microtonal FM Poly",
				"WT (FM + Quant) · Scala .scl", "Syro 12-Stretch .scl · LoFiColor",
				"Crisp alien FM poly-synth tuned to an embedded stretched microtonal Scala scale (Syro / Collapse EP).",
				{"FM BITE", "QUANT", "FILTER", "CRUSH"},
				3, true,
				{
					{0.05, 0.55, 60, 102}, {0.05, 0.55, 63, 96}, {0.05, 0.55, 67, 96}, {0.05, 0.55, 70, 94},
					{0.72, 0.45, 62, 104}, {0.72, 0.45, 65, 96}, {0.72, 0.45, 69, 96}, {0.72, 0.45, 72, 94},
					{1.32, 0.65, 64, 104}, {1.32, 0.65, 67, 96}, {1.32, 0.65, 71, 98}, {1.32, 0.65, 74, 96},
					{2.10, 0.45, 60, 102}, {2.42, 0.35, 67, 102}, {2.70, 0.35, 70, 104}, {2.98, 0.35, 75, 106},
					{3.36, 0.55, 58, 104}, {3.36, 0.55, 62, 98}, {3.36, 0.55, 65, 98}, {3.36, 0.55, 72, 96},
					{4.06, 1.05, 60, 106}, {4.06, 1.05, 64, 98}, {4.06, 1.05, 67, 98}, {4.06, 1.05, 71, 96}
				},
				{}
			}
		};

		const auto allPresets = InstrumentTrack::findPresetsForInstrument(QStringLiteral("waveforge"));
		auto findPresetPath = [&](const char* substr) -> QString {
			const QString key = QString::fromUtf8(substr);
			for (const auto& pair : allPresets)
			{
				if (pair.first.contains(key, Qt::CaseInsensitive)) { return pair.second; }
			}
			return QString();
		};

		const double sr = static_cast<double>(Engine::audioEngine()->outputSampleRate());
		const f_cnt_t fpp = Engine::audioEngine()->framesPerPeriod();
		const double durationSec = 5.4;
		const int totalBlocks = std::max(1, static_cast<int>(std::ceil(durationSec * sr / static_cast<double>(fpp))));
		const QString previewDir = qEnvironmentVariable("OPENLOOPS_WF_APHEX_PREVIEW_DIR");
		if (!previewDir.isEmpty())
		{
			QDir().mkpath(previewDir);
		}
		QJsonArray manifest;

		for (const auto& def : defs)
		{
			const QString path = findPresetPath(def.matchName);
			QVERIFY2(!path.isEmpty(), qPrintable(QStringLiteral("Missing Aphex preset: %1").arg(def.matchName)));

			auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
			QVERIFY(track != nullptr);
			QVERIFY2(track->loadPresetFile(path, true), qPrintable(QStringLiteral("Failed to load %1").arg(path)));
			Instrument* inst = track->instrument();
			QVERIFY(inst != nullptr);

			if (def.expectMicrotuning)
			{
				QDomDocument d(QStringLiteral("wf-syro-scl"));
				QDomElement parent = d.createElement(QStringLiteral("instrument"));
				const QDomElement el = inst->saveState(d, parent);
				auto readAttr = [](const QDomElement& e, const QString& name) -> QString {
					if (e.hasAttribute(name)) { return e.attribute(name); }
					const QDomElement ch = e.firstChildElement(name);
					return (!ch.isNull() && ch.hasAttribute(QStringLiteral("value"))) ? ch.attribute(QStringLiteral("value")) : QString();
				};
				QCOMPARE(readAttr(el, QStringLiteral("tuning_mode")), QStringLiteral("8"));
				QVERIFY2(!el.attribute(QStringLiteral("custom_scl_text")).isEmpty(),
					"60 Syro Microtonal FM Poly missing embedded custom_scl_text!");
			}

			EffectChain* fx = track->audioBusHandle()->effects();
			QVERIFY(fx != nullptr);
			QCOMPARE(static_cast<int>(fx->effects().size()), def.expectedFxCount);

			struct ActiveHandle { NotePlayHandle* h = nullptr; int offBlock = 0; };
			std::vector<ActiveHandle> active;
			std::vector<SampleFrame> blockBuf(static_cast<size_t>(fpp));
			std::vector<SampleFrame> rendered;
			rendered.reserve(static_cast<size_t>(totalBlocks * fpp));

			AudioBuffer ab(fpp, 2);
			ab.allocateInterleavedBuffer();

			{
				struct ModelChangeGuard
				{
					ModelChangeGuard() { Engine::audioEngine()->requestChangeInModel(); }
					~ModelChangeGuard() { Engine::audioEngine()->doneChangeInModel(); }
				} guard;

				for (int blk = 0; blk < totalBlocks; ++blk)
				{
					const double tStart = static_cast<double>(blk * fpp) / sr;
					const double tEnd = static_cast<double>((blk + 1) * fpp) / sr;

					for (const auto& ce : def.ccs)
					{
						if (ce.timeSec >= tStart && ce.timeSec < tEnd)
						{
							inst->handleMidiEvent(MidiEvent(MidiControlChange, 0, ce.cc, ce.val));
						}
					}
					for (const auto& ne : def.notes)
					{
						if (ne.startSec >= tStart && ne.startSec < tEnd)
						{
							Note n(TimePos(192), TimePos(0), ne.midiKey, ne.vol, DefaultPanning);
							const int durFrames = std::max<int>(fpp, static_cast<int>(ne.durSec * sr));
							auto* nph = NotePlayHandleManager::acquire(track, 0, durFrames, n);
							inst->playNote(nph, blockBuf.data());
							active.push_back({nph, blk + std::max(1, static_cast<int>(ne.durSec * sr / static_cast<double>(fpp)))});
						}
					}
					for (auto it = active.begin(); it != active.end();)
					{
						if (blk >= it->offBlock)
						{
							inst->deleteNotePluginData(it->h);
							NotePlayHandleManager::release(it->h);
							it = active.erase(it);
						}
						else { ++it; }
					}

					std::fill(blockBuf.begin(), blockBuf.end(), SampleFrame{0.0f, 0.0f});
					inst->play(blockBuf.data());

					if (fx->isEnabled() && !fx->effects().empty())
					{
						auto sf = ab.interleavedBuffer().asSampleFrames();
						for (f_cnt_t i = 0; i < fpp; ++i) { sf[i] = blockBuf[static_cast<size_t>(i)]; }
						toPlanar(ab.interleavedBuffer(), ab.groupBuffers(0));
						ab.updateAllSilenceFlags();
						fx->processAudioBuffer(ab);
						const auto grp = ab.groupBuffers(0);
						for (f_cnt_t i = 0; i < fpp; ++i)
						{
							blockBuf[static_cast<size_t>(i)] = SampleFrame{grp.buffer(0)[i], grp.buffer(1)[i]};
						}
					}

					for (const auto& fr : blockBuf)
					{
						QVERIFY(std::isfinite(fr[0]) && std::isfinite(fr[1]));
						rendered.push_back(fr);
					}
				}

				for (auto& ah : active)
				{
					inst->deleteNotePluginData(ah.h);
					NotePlayHandleManager::release(ah.h);
				}
				active.clear();
			}

			const double rawRms = rmsOf(rendered, 0);
			QVERIFY2(rawRms > 0.015,
				qPrintable(QStringLiteral("Preset '%1' rendered too quietly (RMS=%2)").arg(def.title).arg(rawRms)));

			if (!previewDir.isEmpty())
			{
				const size_t nFrames = rendered.size();
				const size_t fadeLen = std::min<size_t>(nFrames, static_cast<size_t>(sr * 0.25));
				for (size_t i = 0; i < fadeLen; ++i)
				{
					const float g = static_cast<float>(0.5 * (1.0 + std::cos(std::numbers::pi * static_cast<double>(i) / static_cast<double>(fadeLen))));
					rendered[nFrames - fadeLen + i][0] *= g;
					rendered[nFrames - fadeLen + i][1] *= g;
				}
				float peak = 0.0f;
				for (const auto& fr : rendered) { peak = std::max(peak, std::max(std::abs(fr[0]), std::abs(fr[1]))); }
				if (peak > 1e-5f)
				{
					const float norm = 0.80f / peak;
					for (auto& fr : rendered) { fr[0] *= norm; fr[1] *= norm; }
				}

				const double normRms = rmsOf(rendered, 0);
				const double rmsDb = (normRms > 1e-6) ? 20.0 * std::log10(normRms) : -60.0;

				QJsonArray peaks;
				constexpr int kBins = 96;
				const size_t binSize = std::max<size_t>(1, nFrames / kBins);
				for (int b = 0; b < kBins; ++b)
				{
					const size_t s0 = static_cast<size_t>(b) * binSize;
					const size_t s1 = std::min<size_t>(nFrames, s0 + binSize);
					float bp = 0.0f;
					for (size_t i = s0; i < s1; ++i) { bp = std::max(bp, std::max(std::abs(rendered[i][0]), std::abs(rendered[i][1]))); }
					peaks.append(std::round(bp * 1000.0) / 1000.0);
				}

				std::vector<float> interleaved(nFrames * 2);
				for (size_t i = 0; i < nFrames; ++i)
				{
					interleaved[i * 2] = rendered[i][0];
					interleaved[i * 2 + 1] = rendered[i][1];
				}

				QString ext = QStringLiteral(".mp3");
				QString mime = QStringLiteral("audio/mpeg");
				QString outPath = previewDir + QLatin1Char('/') + QString::fromUtf8(def.slug) + ext;

				SF_INFO info{};
				info.samplerate = static_cast<int>(std::lround(sr));
				info.channels = 2;
				info.format = SF_FORMAT_MPEG | SF_FORMAT_MPEG_LAYER_III;
				SNDFILE* sf = sf_open(outPath.toUtf8().constData(), SFM_WRITE, &info);
				if (sf)
				{
					double quality = 0.6;
					sf_command(sf, SFC_SET_COMPRESSION_LEVEL, &quality, sizeof(quality));
				}
				else
				{
					ext = QStringLiteral(".ogg");
					mime = QStringLiteral("audio/ogg");
					outPath = previewDir + QLatin1Char('/') + QString::fromUtf8(def.slug) + ext;
					info = {};
					info.samplerate = static_cast<int>(std::lround(sr));
					info.channels = 2;
					info.format = SF_FORMAT_OGG | SF_FORMAT_VORBIS;
					sf = sf_open(outPath.toUtf8().constData(), SFM_WRITE, &info);
				}
				QVERIFY2(sf != nullptr, qPrintable(QStringLiteral("Failed to encode preview: %1").arg(outPath)));
				const sf_count_t written = sf_writef_float(sf, interleaved.data(), static_cast<sf_count_t>(nFrames));
				sf_close(sf);
				QCOMPARE(written, static_cast<sf_count_t>(nFrames));

				QJsonArray macroArr;
				for (int m = 0; m < 4; ++m) { macroArr.append(QString::fromUtf8(def.macros[m])); }
				QJsonObject obj;
				obj[QStringLiteral("slug")] = QString::fromUtf8(def.slug);
				obj[QStringLiteral("title")] = QString::fromUtf8(def.title);
				obj[QStringLiteral("file")] = QString::fromUtf8(def.slug) + ext;
				obj[QStringLiteral("mime")] = mime;
				obj[QStringLiteral("engine")] = QString::fromUtf8(def.engineBadge);
				obj[QStringLiteral("samples")] = QString::fromUtf8(def.samplesLabel);
				obj[QStringLiteral("vibe")] = QString::fromUtf8(def.vibe);
				obj[QStringLiteral("macros")] = macroArr;
				obj[QStringLiteral("duration")] = std::round((static_cast<double>(nFrames) / sr) * 100.0) / 100.0;
				obj[QStringLiteral("rmsDb")] = std::round(rmsDb * 10.0) / 10.0;
				obj[QStringLiteral("peaks")] = peaks;
				manifest.append(obj);
			}

			delete track;
		}

		if (!previewDir.isEmpty())
		{
			QFile mf(previewDir + QStringLiteral("/previews.json"));
			QVERIFY(mf.open(QIODevice::WriteOnly | QIODevice::Truncate));
			mf.write(QJsonDocument(manifest).toJson(QJsonDocument::Indented));
		}
	}

	void linearSamplerModesPosDynamicsAndPreviews()
	{
		constexpr double sr = 44100.0;
		auto meanSlope = [](const std::vector<SampleFrame>& buf, size_t startIdx) -> double {
			if (buf.size() <= startIdx + 1) { return 0.0; }
			double sum = 0.0;
			for (size_t i = startIdx + 1; i < buf.size(); ++i)
			{
				sum += std::abs(static_cast<double>(buf[i][0]) - static_cast<double>(buf[i - 1][0]));
			}
			return sum / static_cast<double>(buf.size() - startIdx - 1);
		};
		auto bankA = std::make_unique<WaveForgeWavetableBank>();
		auto bankB = std::make_unique<WaveForgeWavetableBank>();
		WaveForgeTableBuilder::buildFactoryBank(0, *bankA);
		WaveForgeTableBuilder::buildFactoryBank(1, *bankB);

		// Build a 0.20 s (8820-frame) asymmetric decaying pluck sample for deterministic OneShot / Loop / PingPong / Reverse / Scrub checks
		auto pluckSample = std::make_unique<WaveForgeGranularSample>();
		pluckSample->sampleRate = sr;
		pluckSample->rootFreqHz = 261.6256f;
		constexpr int kPluckLen = 8820;
		pluckSample->frames.resize(static_cast<size_t>(kPluckLen));
		for (int i = 0; i < kPluckLen; ++i)
		{
			const double u = static_cast<double>(i) / static_cast<double>(kPluckLen - 1);
			const double t = static_cast<double>(i) / sr;
			const double env = std::pow(1.0 - u * 0.85, 2.0);
			const float sL = static_cast<float>(0.85 * env * std::sin(2.0 * std::numbers::pi * 261.6256 * t));
			const float sR = static_cast<float>(0.85 * env * std::sin(2.0 * std::numbers::pi * 261.6256 * t + 0.2));
			pluckSample->frames[static_cast<size_t>(i)] = SampleFrame(sL, sR);
		}
		pluckSample->rebuildOverview();

		auto makeBaseSmpParams = [&](WaveForgeSamplerMode mode) {
			WaveForgeDsp::Params p{};
			p.bankA = bankA.get();
			p.bankB = bankB.get();
			p.granularA = pluckSample.get();
			p.oscAEngine = WaveForgeOscEngine::Sampler;
			p.oscASamplerMode = mode;
			p.oscAPos = 0.0f;
			p.oscAWarpAmt = 1.0f; // 100% LEN
			p.oscAUnison = 1;
			p.oscADetune = 0.25f; // XFADE
			p.oscAPhaseRand = 0.35f; // TAPE
			p.oscALevel = 0.95f;
			p.oscBLevel = 0.0f;
			p.subLevel = 0.0f;
			p.filterCutoffHz = 18500.0f;
			p.filterRes = 0.05f;
			p.ampAttackSec = 0.001f;
			p.ampSustain = 1.0f;
			return p;
		};

		// 1. OneShot: plays cleanly during [0 .. kPluckLen) and stops cleanly afterward
		{
			WaveForgeDsp dsp;
			auto p = makeBaseSmpParams(WaveForgeSamplerMode::OneShot);
			dsp.noteOn(1u, 261.6256f, 0.95f, 0.0f);
			std::vector<SampleFrame> out(kPluckLen + 4096);
			dsp.render(out.data(), static_cast<int>(out.size()), sr, 120.0, p);
			std::vector<SampleFrame> head(out.begin() + 128, out.begin() + 4096);
			std::vector<SampleFrame> tail(out.begin() + kPluckLen + 512, out.end());
			QVERIFY2(rmsOf(head, 0) > 0.08, "Expected strong OneShot sampler output during sample body");
			QVERIFY2(rmsOf(tail, 0) < 1e-4, "Expected OneShot sampler to stop cleanly after sample end");
			QCOMPARE(dsp.visSamplerPos(0), -1.0f);
		}

		// 2. Loop & PingPong: both sustain continuously well past 3x sample length with zero seam clicks
		for (auto loopMode : {WaveForgeSamplerMode::Loop, WaveForgeSamplerMode::PingPong})
		{
			WaveForgeDsp dsp;
			auto p = makeBaseSmpParams(loopMode);
			dsp.noteOn(2u, 261.6256f, 0.95f, 0.0f);
			std::vector<SampleFrame> out(kPluckLen * 3);
			dsp.render(out.data(), static_cast<int>(out.size()), sr, 120.0, p);
			std::vector<SampleFrame> thirdPass(out.begin() + kPluckLen * 2, out.end());
			QVERIFY2(rmsOf(thirdPass, 0) > 0.03,
				"Expected Loop/PingPong sampler to sustain continuously past 3x sample length");
			float maxStep = 0.0f;
			for (size_t i = 256; i < out.size(); ++i)
			{
				maxStep = std::max(maxStep, std::abs(out[i][0] - out[i - 1][0]));
			}
			QVERIFY2(maxStep < 0.25f,
				qPrintable(QStringLiteral("Unexpected click/step in Loop/PingPong mode: maxStep=%1").arg(maxStep)));
			QVERIFY(dsp.visSamplerPos(0) >= 0.0f && dsp.visSamplerPos(0) <= 1.0f);
		}

		// 3. Reverse: starts in quiet decaying tail and swells backwards to loud pluck attack near endIdx->startIdx
		{
			WaveForgeDsp dsp;
			auto p = makeBaseSmpParams(WaveForgeSamplerMode::Reverse);
			dsp.noteOn(3u, 261.6256f, 0.95f, 0.0f);
			std::vector<SampleFrame> out(kPluckLen);
			dsp.render(out.data(), static_cast<int>(out.size()), sr, 120.0, p);
			std::vector<SampleFrame> early(out.begin() + 256, out.begin() + 2200);
			std::vector<SampleFrame> late(out.begin() + kPluckLen - 2400, out.begin() + kPluckLen - 400);
			QVERIFY2(rmsOf(late, 0) > rmsOf(early, 0) * 2.5,
				qPrintable(QStringLiteral("Expected Reverse mode to swell toward pluck attack: early=%1 late=%2")
					.arg(rmsOf(early, 0)).arg(rmsOf(late, 0))));
		}

		// 4. Scrub: moving POS produces clean audio, holding POS stationary decays smoothly to zero DC
		{
			WaveForgeDsp dsp;
			auto p = makeBaseSmpParams(WaveForgeSamplerMode::Scrub);
			p.oscAPhaseRand = 0.35f; // moderate platter inertia
			dsp.noteOn(4u, 261.6256f, 0.95f, 0.0f);
			std::vector<SampleFrame> moving;
			moving.reserve(64 * 64);
			std::vector<SampleFrame> blk(64);
			for (int b = 0; b < 64; ++b)
			{
				p.oscAPos = static_cast<float>(b) / 64.0f;
				dsp.render(blk.data(), 64, sr, 120.0, p);
				moving.insert(moving.end(), blk.begin(), blk.end());
			}
			QVERIFY2(rmsOf(moving, 256) > 0.02, "Expected active audio output while scrubbing POS");

			// Hold POS fixed at 1.0 until platter glides to standstill -> magnetic head gate zeroes DC
			for (int b = 0; b < 160; ++b)
			{
				dsp.render(blk.data(), 64, sr, 120.0, p);
			}
			QVERIFY2(rmsOf(blk, 0) < 1e-4,
				qPrintable(QStringLiteral("Expected zero DC output when Scrub platter comes to standstill, got RMS=%1")
					.arg(rmsOf(blk, 0))));
		}

		// 5. Dynamic Velocity -> OscAPos contrast on 2-zone sample (110 Hz first half vs 2200 Hz second half)
		{
			auto twoZone = std::make_unique<WaveForgeGranularSample>();
			twoZone->sampleRate = sr;
			twoZone->rootFreqHz = 261.6256f;
			twoZone->frames.resize(44100);
			for (int i = 0; i < 44100; ++i)
			{
				const double t = static_cast<double>(i) / sr;
				const double hz = (i < 22050) ? 110.0 : 2200.0;
				const float s = static_cast<float>(0.85 * std::sin(2.0 * std::numbers::pi * hz * t));
				twoZone->frames[static_cast<size_t>(i)] = SampleFrame(s, s);
			}
			twoZone->rebuildOverview();

			auto renderVel = [&](float vel) {
				WaveForgeDsp dsp;
				auto p = makeBaseSmpParams(WaveForgeSamplerMode::OneShot);
				p.granularA = twoZone.get();
				p.oscAPos = 0.05f;
				p.oscAWarpAmt = 0.35f;
				p.modMatrix[0] = {WaveForgeModSource::Velocity, WaveForgeModDest::OscAPos, 0.75f};
				dsp.noteOn(5u, 261.6256f, vel, 0.0f);
				std::vector<SampleFrame> out(4096);
				dsp.render(out.data(), 4096, sr, 120.0, p);
				return out;
			};
			const double softSlope = meanSlope(renderVel(0.10f), 256);
			const double hardSlope = meanSlope(renderVel(0.95f), 256);
			QVERIFY2(hardSlope > softSlope * 4.5,
				qPrintable(QStringLiteral("Expected >4.5x Velocity->POS spectral contrast (soft=%1 hard=%2)")
					.arg(softSlope).arg(hardSlope)));
		}

		// 6. Hybrid WT OSC A (FM B->A) modulated by clean SMP OneShot on OSC B
		{
			auto renderFm = [&](float fmAmt) {
				WaveForgeDsp dsp;
				WaveForgeDsp::Params p{};
				p.bankA = bankA.get();
				p.bankB = bankB.get();
				p.granularB = pluckSample.get();
				p.oscAEngine = WaveForgeOscEngine::Wavetable;
				p.oscAPos = 0.0f; // pure fundamental sine in bank 0 frame 0
				p.oscAWarpMode = WaveForgeWarpMode::FmBtoA;
				p.oscAWarpAmt = fmAmt;
				p.oscALevel = 0.9f;
				p.oscBEngine = WaveForgeOscEngine::Sampler;
				p.oscBSamplerMode = WaveForgeSamplerMode::OneShot;
				p.oscBPos = 0.0f;
				p.oscBWarpAmt = 1.0f;
				p.oscBOctave = 2;   // 4:1 FM modulator ratio for rich sideband slope
				p.oscBLevel = 0.0f; // pure FM modulator (0% direct B mix!)
				p.subLevel = 0.0f;
				p.filterCutoffHz = 18500.0f;
				p.ampAttackSec = 0.001f;
				p.ampSustain = 1.0f;
				dsp.noteOn(6u, 110.0f, 0.95f, 0.0f);
				std::vector<SampleFrame> out(2048);
				dsp.render(out.data(), 2048, sr, 120.0, p);
				return out;
			};
			const double drySlope = meanSlope(renderFm(0.0f), 128);
			const double fmSlope = meanSlope(renderFm(0.85f), 128);
			QVERIFY2(fmSlope > drySlope * 2.2,
				qPrintable(QStringLiteral("Expected SMP OSC B -> WT OSC A FM enrichment >2.2x (dry=%1 fm=%2)")
					.arg(drySlope).arg(fmSlope)));
		}

		// 7. XML Persistence + Qt 6 3-Engine GUI (WT -> GRN -> SMP -> WT) + UI Screenshot
		{
			auto* trackGui = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
			QVERIFY(trackGui != nullptr);
			Instrument* instGui = trackGui->loadInstrument(QStringLiteral("waveforge"));
			QVERIFY(instGui != nullptr);

			auto saveXml = [](Instrument* i) {
				QDomDocument d(QStringLiteral("wf-smp"));
				QDomElement parent = d.createElement(QStringLiteral("instrument"));
				return i->saveState(d, parent);
			};
			auto readAttr = [](const QDomElement& el, const QString& name) -> QString {
				if (el.hasAttribute(name)) { return el.attribute(name); }
				const QDomElement ch = el.firstChildElement(name);
				return (!ch.isNull() && ch.hasAttribute(QStringLiteral("value")))
					? ch.attribute(QStringLiteral("value"))
					: QString();
			};

			{
				std::unique_ptr<gui::PluginView> view(instGui->createView(nullptr));
				QVERIFY(view != nullptr);
				view->show();
				QApplication::processEvents();

				QList<QPushButton*> engBtns;
				for (auto* btn : view->findChildren<QPushButton*>())
				{
					if (btn->isCheckable() && btn->text() == QStringLiteral("WT"))
					{
						engBtns.append(btn);
					}
				}
				QCOMPARE(engBtns.size(), 2);
				std::sort(engBtns.begin(), engBtns.end(), [&](QPushButton* a, QPushButton* b) {
					return a->mapTo(view.get(), QPoint(0, 0)).x() < b->mapTo(view.get(), QPoint(0, 0)).x();
				});
				QPushButton* engABtn = engBtns[0];
				QPushButton* engBBtn = engBtns[1];

				auto hasAccessibleKnob = [&](const QString& label) {
					for (auto* w : view->findChildren<QWidget*>())
					{
						if (w->accessibleName() == label) { return true; }
					}
					return false;
				};

				// Click OSC A twice: WT (0) -> GRN (1) -> SMP (2)
				engABtn->click();
				QApplication::processEvents();
				QCOMPARE(engABtn->text(), QStringLiteral("GRN"));

				engABtn->click();
				QApplication::processEvents();
				QVERIFY(engABtn->isChecked());
				QCOMPARE(engABtn->text(), QStringLiteral("SMP"));
				QVERIFY(hasAccessibleKnob(QStringLiteral("LEN")));
				QVERIFY(hasAccessibleKnob(QStringLiteral("XFADE")));
				QVERIFY(hasAccessibleKnob(QStringLiteral("TAPE")));

				// Verify loading a sample while already in SMP (2) keeps osc_a_engine == 2!
				bool loadOk = false;
				QVERIFY(QMetaObject::invokeMethod(instGui, "loadGranularFile",
					Q_RETURN_ARG(bool, loadOk), Q_ARG(int, 0),
					Q_ARG(QString, QStringLiteral("factorysample:beats/jungle01 - 168 BPM.ogg"))));
				QVERIFY(loadOk);
				QApplication::processEvents();
				QCOMPARE(readAttr(saveXml(instGui), QStringLiteral("osc_a_engine")), QStringLiteral("2"));

				// Switch OSC B to GRN (1) so screenshot shows SMP (amber) + GRN (emerald) side-by-side!
				engBBtn->click();
				QApplication::processEvents();
				QCOMPARE(engBBtn->text(), QStringLiteral("GRN"));
				QVERIFY(QMetaObject::invokeMethod(instGui, "loadGranularFile",
					Q_RETURN_ARG(bool, loadOk), Q_ARG(int, 1),
					Q_ARG(QString, QStringLiteral("factorysample:instruments/cello01.ogg"))));

				// Select Loop mode on OSC A so crossfade shading + active window + live playhead cursor render!
				for (auto* cb : view->findChildren<QComboBox*>())
				{
					if (cb->isVisible() && cb->count() == 5 && cb->itemText(0) == QStringLiteral("1-Shot"))
					{
						cb->setCurrentIndex(1); // Loop
						break;
					}
				}
				QApplication::processEvents();

				const f_cnt_t fpp = Engine::audioEngine()->framesPerPeriod();
				std::vector<SampleFrame> outBuf(static_cast<size_t>(fpp));
				Note n1(TimePos(192), TimePos(0), 60, DefaultVolume, DefaultPanning);
				auto* h1 = NotePlayHandleManager::acquire(trackGui, 0, fpp * 40, n1);
				instGui->playNote(h1, outBuf.data());
				for (int b = 0; b < 14; ++b) { instGui->play(outBuf.data()); }
				for (auto* w : view->findChildren<QWidget*>())
				{
					if (w->metaObject()->className() == QByteArray("lmms::gui::WaveForgeWaterfallWidget"))
					{
						w->update();
					}
				}
				QApplication::processEvents();

				const QString shotDir = qEnvironmentVariable("OPENLOOPS_WF_SCREENSHOT_DIR");
				if (!shotDir.isEmpty())
				{
					QDir().mkpath(shotDir);
					view->grab().save(shotDir + QStringLiteral("/waveforge_sampler_ui.png"));
				}

				instGui->deleteNotePluginData(h1);
				NotePlayHandleManager::release(h1);

				// XML round-trip preserves osc_a_engine="2" and osc_a_smp_mode="1"
				const QDomElement savedEl = saveXml(instGui);
				QCOMPARE(readAttr(savedEl, QStringLiteral("osc_a_engine")), QStringLiteral("2"));
				QCOMPARE(readAttr(savedEl, QStringLiteral("osc_a_smp_mode")), QStringLiteral("1"));

				auto* trackReload = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
				Instrument* instReload = trackReload->loadInstrument(QStringLiteral("waveforge"));
				instReload->restoreState(savedEl);
				const QDomElement reloadedEl = saveXml(instReload);
				QCOMPARE(readAttr(reloadedEl, QStringLiteral("osc_a_engine")), QStringLiteral("2"));
				QCOMPARE(readAttr(reloadedEl, QStringLiteral("osc_a_smp_mode")), QStringLiteral("1"));
				delete trackReload;

				// 3rd click on OSC A cycles SMP (2) -> WT (0)
				engABtn->click();
				QApplication::processEvents();
				QVERIFY(!engABtn->isChecked());
				QCOMPARE(engABtn->text(), QStringLiteral("WT"));
			}
			delete trackGui;
		}

		// 8. Render & verify all 6 new Linear Sampler factory presets (61-66) + export -2 dBFS MP3 previews
		struct NoteEv { double startSec; double durSec; int midiKey; volume_t vol; };
		struct CcEv { double timeSec; int cc; int val; };
		struct SmpPreviewDef
		{
			const char* matchName;
			const char* slug;
			const char* title;
			const char* engineBadge;
			const char* samplesLabel;
			const char* vibe;
			const char* macros[4];
			int expectedFxCount;
			int tempoBpm;
			std::vector<NoteEv> notes;
			std::vector<CcEv> ccs;
		};

		const std::vector<SmpPreviewDef> defs = {
			{
				"61 Vinyl Break Scrub", "61_vinyl_break_scrub_tape_stop", "61 Vinyl Break Scrub & Tape-Stop",
				"SMP (Scrub) + Wave Seq Curve", "jungle01 - 168 BPM.ogg · Platter Inertia · LoFiColor",
				"True 1.0x jungle breakbeat driven by a Wave Seq curve into a DJ pullback scratch, vinyl tape-stop, and spinback.",
				{"SCRATCH", "SPIN", "LPF", "SUB"},
				2, 168,
				{
					{0.04, 5.20, 60, 108}
				},
				{}
			},
			{
				"62 Expressive Velocity Cello", "62_expressive_velocity_cello_synth", "62 Expressive Velocity Cello & Synth",
				"SMP (Ping-Pong) + WT Analog", "cello01.ogg · Velocity → POS · ReverbSC",
				"Soft notes enter smoothly mid-bow while accented notes catch the crisp rosin bow attack at 0% with ModWheel vibrato.",
				{"BOW POS", "ROSIN", "ENSEMBLE", "WARMTH"},
				1, 112,
				{
					{0.05, 1.05, 50, 42}, {1.15, 0.95, 53, 118}, {2.15, 0.95, 57, 44},
					{3.15, 0.85, 55, 116}, {4.05, 1.25, 50, 112}
				},
				{
					{0.0, 1, 20}, {0.45, 1, 88}, {1.10, 1, 25}, {1.50, 1, 96},
					{3.10, 1, 30}, {3.45, 1, 104}, {4.35, 1, 112}
				}
			},
			{
				"63 Latin Guitar Chop Slicer", "63_latin_guitar_chop_slicer", "63 Latin Guitar Chop Slicer",
				"SMP (1-Shot) + 8-Step Seq → POS", "latin_guitar01 - 126 BPM.ogg · Delay · ReverbSC",
				"8-step Wave Sequencer jumps cleanly between acoustic nylon guitar chord transients with zero graininess.",
				{"CHOP OFS", "TIGHTEN", "BRIGHT", "BODY"},
				2, 126,
				{
					{0.05, 0.42, 60, 104}, {0.52, 0.42, 60, 96}, {1.00, 0.42, 60, 108}, {1.48, 0.42, 60, 94},
					{1.95, 0.42, 60, 110}, {2.43, 0.42, 60, 98}, {2.90, 0.42, 60, 106}, {3.38, 0.42, 60, 96},
					{3.86, 0.42, 65, 110}, {4.33, 0.85, 60, 112}
				},
				{}
			},
			{
				"64 D-50 Flute & Glass Hybrid", "64_d50_flute_glass_hybrid", "64 D-50 Flute & Glass Hybrid",
				"SMP (Ping-Pong) + WT FM Glass", "flute01.ogg · Velocity → Chiff · Shimmer",
				"Roland D-50 LA-style hybrid fusing real breathy concert flute chiff and sustain with sparkling FM Glass.",
				{"BREATH", "GLASS", "AIR", "CHORUS"},
				2, 116,
				{
					{0.05, 0.85, 60, 114}, {0.95, 0.75, 67, 52}, {1.75, 0.85, 69, 112}, {2.65, 0.85, 64, 50},
					{3.58, 1.55, 60, 106}, {3.62, 1.51, 64, 92}, {3.66, 1.47, 67, 94}, {3.70, 1.43, 72, 98}
				},
				{
					{0.0, 1, 28}, {1.95, 1, 86}, {3.85, 1, 96}
				}
			},
			{
				"65 Tape-Reversed Steel Guitar", "65_tape_reversed_steel_guitar", "65 Tape-Reversed Steel Guitar",
				"Dual SMP (Reverse + Ping-Pong)", "steel_guitar01.ogg + e_piano_accord01.ogg",
				"Every note swells backwards through steel guitar strings right into the sharp reversed pick pluck over warm E-Piano.",
				{"SWELL LEN", "TAPE TONE", "FLUTTER", "SPACE"},
				2, 110,
				{
					{0.05, 1.55, 60, 96}, {0.09, 1.51, 64, 90}, {0.13, 1.47, 67, 92},
					{1.85, 1.55, 57, 104}, {1.89, 1.51, 64, 92}, {1.93, 1.47, 69, 96},
					{3.65, 1.65, 53, 102}, {3.69, 1.61, 60, 94}, {3.73, 1.57, 65, 96}
				},
				{}
			},
			{
				"66 Metallic Gong FM Bass", "66_metallic_gong_fm_bass", "66 Metallic Gong FM Bass",
				"WT (FM B→A) × SMP Modulator", "dong01.ogg → Osc A FM · Sub Direct Out",
				"Acoustic bronze gong sample FM-modulates a phase-locked sub-carrier; hard hits strike 0% metal, soft hits purr.",
				{"GONG FM", "STRIKE POS", "GROWL", "SUB"},
				2, 140,
				{
					{0.05, 0.72, 36, 120}, {0.86, 0.42, 36, 48}, {1.34, 0.42, 39, 116}, {1.82, 0.68, 38, 52},
					{2.60, 0.72, 36, 122}, {3.42, 0.40, 43, 114}, {3.88, 0.40, 41, 50}, {4.34, 0.92, 36, 122}
				},
				{
					{0.0, 1, 15}, {1.82, 1, 88}, {2.60, 1, 20}, {4.34, 1, 96}
				}
			}
		};

		const auto allPresets = InstrumentTrack::findPresetsForInstrument(QStringLiteral("waveforge"));
		auto findPresetPath = [&](const char* substr) -> QString {
			const QString key = QString::fromUtf8(substr);
			for (const auto& pair : allPresets)
			{
				if (pair.first.contains(key, Qt::CaseInsensitive)) { return pair.second; }
			}
			return QString();
		};

		const double outSr = static_cast<double>(Engine::audioEngine()->outputSampleRate());
		const f_cnt_t fpp = Engine::audioEngine()->framesPerPeriod();
		const double durationSec = 5.5;
		const int totalBlocks = std::max(1, static_cast<int>(std::ceil(durationSec * outSr / static_cast<double>(fpp))));
		const QString previewDir = qEnvironmentVariable("OPENLOOPS_WF_SAMPLER_PREVIEW_DIR");
		if (!previewDir.isEmpty())
		{
			QDir().mkpath(previewDir);
		}
		QJsonArray manifest;
		const int savedTempo = Engine::getSong()->tempoModel().value();

		for (const auto& def : defs)
		{
			const QString path = findPresetPath(def.matchName);
			QVERIFY2(!path.isEmpty(), qPrintable(QStringLiteral("Missing Sampler preset: %1").arg(def.matchName)));

			Engine::getSong()->tempoModel().setValue(def.tempoBpm);

			auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
			QVERIFY(track != nullptr);
			QVERIFY2(track->loadPresetFile(path, true), qPrintable(QStringLiteral("Failed to load %1").arg(path)));
			Instrument* inst = track->instrument();
			QVERIFY(inst != nullptr);

			EffectChain* fx = track->audioBusHandle()->effects();
			QVERIFY(fx != nullptr);
			QCOMPARE(static_cast<int>(fx->effects().size()), def.expectedFxCount);

			struct ActiveHandle { NotePlayHandle* h = nullptr; int offBlock = 0; };
			std::vector<ActiveHandle> active;
			std::vector<SampleFrame> blockBuf(static_cast<size_t>(fpp));
			std::vector<SampleFrame> rendered;
			rendered.reserve(static_cast<size_t>(totalBlocks * fpp));

			AudioBuffer ab(fpp, 2);
			ab.allocateInterleavedBuffer();

			{
				struct ModelChangeGuard
				{
					ModelChangeGuard() { Engine::audioEngine()->requestChangeInModel(); }
					~ModelChangeGuard() { Engine::audioEngine()->doneChangeInModel(); }
				} guard;

				for (int blk = 0; blk < totalBlocks; ++blk)
				{
					const double tStart = static_cast<double>(blk * fpp) / outSr;
					const double tEnd = static_cast<double>((blk + 1) * fpp) / outSr;

					for (const auto& ce : def.ccs)
					{
						if (ce.timeSec >= tStart && ce.timeSec < tEnd)
						{
							inst->handleMidiEvent(MidiEvent(MidiControlChange, 0, ce.cc, ce.val));
						}
					}
					for (const auto& ne : def.notes)
					{
						if (ne.startSec >= tStart && ne.startSec < tEnd)
						{
							Note n(TimePos(192), TimePos(0), ne.midiKey, ne.vol, DefaultPanning);
							const int durFrames = std::max<int>(fpp, static_cast<int>(ne.durSec * outSr));
							auto* nph = NotePlayHandleManager::acquire(track, 0, durFrames, n);
							inst->playNote(nph, blockBuf.data());
							active.push_back({nph, blk + std::max(1, static_cast<int>(ne.durSec * outSr / static_cast<double>(fpp)))});
						}
					}
					for (auto it = active.begin(); it != active.end();)
					{
						if (blk >= it->offBlock)
						{
							inst->deleteNotePluginData(it->h);
							NotePlayHandleManager::release(it->h);
							it = active.erase(it);
						}
						else { ++it; }
					}

					std::fill(blockBuf.begin(), blockBuf.end(), SampleFrame{0.0f, 0.0f});
					inst->play(blockBuf.data());

					if (fx->isEnabled() && !fx->effects().empty())
					{
						auto sf = ab.interleavedBuffer().asSampleFrames();
						for (f_cnt_t i = 0; i < fpp; ++i) { sf[i] = blockBuf[static_cast<size_t>(i)]; }
						toPlanar(ab.interleavedBuffer(), ab.groupBuffers(0));
						ab.updateAllSilenceFlags();
						fx->processAudioBuffer(ab);
						const auto grp = ab.groupBuffers(0);
						for (f_cnt_t i = 0; i < fpp; ++i)
						{
							blockBuf[static_cast<size_t>(i)] = SampleFrame{grp.buffer(0)[i], grp.buffer(1)[i]};
						}
					}

					for (const auto& fr : blockBuf)
					{
						QVERIFY(std::isfinite(fr[0]) && std::isfinite(fr[1]));
						rendered.push_back(fr);
					}
				}

				for (auto& ah : active)
				{
					inst->deleteNotePluginData(ah.h);
					NotePlayHandleManager::release(ah.h);
				}
				active.clear();
			}

			const double rawRms = rmsOf(rendered, 0);
			QVERIFY2(rawRms > 0.015,
				qPrintable(QStringLiteral("Sampler preset '%1' rendered too quietly (RMS=%2)").arg(def.title).arg(rawRms)));

			if (!previewDir.isEmpty())
			{
				const size_t nFrames = rendered.size();
				const size_t fadeLen = std::min<size_t>(nFrames, static_cast<size_t>(outSr * 0.25));
				for (size_t i = 0; i < fadeLen; ++i)
				{
					const float g = static_cast<float>(0.5 * (1.0 + std::cos(std::numbers::pi * static_cast<double>(i) / static_cast<double>(fadeLen))));
					rendered[nFrames - fadeLen + i][0] *= g;
					rendered[nFrames - fadeLen + i][1] *= g;
				}
				float peak = 0.0f;
				for (const auto& fr : rendered) { peak = std::max(peak, std::max(std::abs(fr[0]), std::abs(fr[1]))); }
				if (peak > 1e-5f)
				{
					const float norm = 0.80f / peak;
					for (auto& fr : rendered) { fr[0] *= norm; fr[1] *= norm; }
				}

				const double normRms = rmsOf(rendered, 0);
				const double rmsDb = (normRms > 1e-6) ? 20.0 * std::log10(normRms) : -60.0;

				QJsonArray peaks;
				constexpr int kBins = 96;
				const size_t binSize = std::max<size_t>(1, nFrames / kBins);
				for (int b = 0; b < kBins; ++b)
				{
					const size_t s0 = static_cast<size_t>(b) * binSize;
					const size_t s1 = std::min<size_t>(nFrames, s0 + binSize);
					float bp = 0.0f;
					for (size_t i = s0; i < s1; ++i) { bp = std::max(bp, std::max(std::abs(rendered[i][0]), std::abs(rendered[i][1]))); }
					peaks.append(std::round(bp * 1000.0) / 1000.0);
				}

				std::vector<float> interleaved(nFrames * 2);
				for (size_t i = 0; i < nFrames; ++i)
				{
					interleaved[i * 2] = rendered[i][0];
					interleaved[i * 2 + 1] = rendered[i][1];
				}

				QString ext = QStringLiteral(".mp3");
				QString mime = QStringLiteral("audio/mpeg");
				QString outPath = previewDir + QLatin1Char('/') + QString::fromUtf8(def.slug) + ext;

				SF_INFO info{};
				info.samplerate = static_cast<int>(std::lround(outSr));
				info.channels = 2;
				info.format = SF_FORMAT_MPEG | SF_FORMAT_MPEG_LAYER_III;
				SNDFILE* sf = sf_open(outPath.toUtf8().constData(), SFM_WRITE, &info);
				if (sf)
				{
					double quality = 0.6;
					sf_command(sf, SFC_SET_COMPRESSION_LEVEL, &quality, sizeof(quality));
				}
				else
				{
					ext = QStringLiteral(".ogg");
					mime = QStringLiteral("audio/ogg");
					outPath = previewDir + QLatin1Char('/') + QString::fromUtf8(def.slug) + ext;
					info = {};
					info.samplerate = static_cast<int>(std::lround(outSr));
					info.channels = 2;
					info.format = SF_FORMAT_OGG | SF_FORMAT_VORBIS;
					sf = sf_open(outPath.toUtf8().constData(), SFM_WRITE, &info);
				}
				QVERIFY2(sf != nullptr, qPrintable(QStringLiteral("Failed to encode preview: %1").arg(outPath)));
				const sf_count_t written = sf_writef_float(sf, interleaved.data(), static_cast<sf_count_t>(nFrames));
				sf_close(sf);
				QCOMPARE(written, static_cast<sf_count_t>(nFrames));

				QJsonArray macroArr;
				for (int m = 0; m < 4; ++m) { macroArr.append(QString::fromUtf8(def.macros[m])); }
				QJsonObject obj;
				obj[QStringLiteral("slug")] = QString::fromUtf8(def.slug);
				obj[QStringLiteral("title")] = QString::fromUtf8(def.title);
				obj[QStringLiteral("file")] = QString::fromUtf8(def.slug) + ext;
				obj[QStringLiteral("mime")] = mime;
				obj[QStringLiteral("engine")] = QString::fromUtf8(def.engineBadge);
				obj[QStringLiteral("samples")] = QString::fromUtf8(def.samplesLabel);
				obj[QStringLiteral("vibe")] = QString::fromUtf8(def.vibe);
				obj[QStringLiteral("macros")] = macroArr;
				obj[QStringLiteral("duration")] = std::round((static_cast<double>(nFrames) / outSr) * 100.0) / 100.0;
				obj[QStringLiteral("rmsDb")] = std::round(rmsDb * 10.0) / 10.0;
				obj[QStringLiteral("peaks")] = peaks;
				manifest.append(obj);
			}

			delete track;
		}
		Engine::getSong()->tempoModel().setValue(savedTempo);

		if (!previewDir.isEmpty())
		{
			QFile mf(previewDir + QStringLiteral("/previews.json"));
			QVERIFY(mf.open(QIODevice::WriteOnly | QIODevice::Truncate));
			mf.write(QJsonDocument(manifest).toJson(QJsonDocument::Indented));
		}
	}

	void sampleSliceTrimGainPreviewAndZoomUi()
	{
		auto bufFinite = [](const std::vector<SampleFrame>& b) {
			for (const auto& f : b)
			{
				if (!std::isfinite(f[0]) || !std::isfinite(f[1])) { return false; }
			}
			return true;
		};
		auto bufPeak = [](const std::vector<SampleFrame>& b) {
			float pk = 0.0f;
			for (const auto& f : b)
			{
				pk = std::max(pk, std::max(std::abs(f[0]), std::abs(f[1])));
			}
			return pk;
		};
		auto bufRms = [](const std::vector<SampleFrame>& b) {
			if (b.empty()) { return 0.0f; }
			double acc = 0.0;
			for (const auto& f : b)
			{
				acc += 0.5 * (static_cast<double>(f[0]) * f[0] + static_cast<double>(f[1]) * f[1]);
			}
			return static_cast<float>(std::sqrt(acc / static_cast<double>(b.size())));
		};
		auto saveXml = [](Instrument* inst) {
			QDomDocument doc;
			QDomElement parent = doc.createElement(QStringLiteral("root"));
			doc.appendChild(parent);
			return inst->saveState(doc, parent);
		};
		auto readAttr = [](const QDomElement& el, const QString& key) {
			if (el.hasAttribute(key)) { return el.attribute(key); }
			const QDomElement child = el.firstChildElement(key);
			return child.isNull() ? QString() : child.attribute(QStringLiteral("value"));
		};

		// Build a 1.0s synthetic stereo sample:
		// [0.00 .. 0.48] = pure silence (0.0f)
		// [0.52 .. 1.00] = quiet 0.08f (-21.9 dBFS) 261.63 Hz harmonic tone
		WaveForgeGranularSample splitSample;
		splitSample.sampleRate = 44100.0;
		splitSample.rootFreqHz = 261.6256f;
		splitSample.samplerGain = 1.0f;
		const size_t totalFrames = 44100;
		splitSample.frames.assign(totalFrames, SampleFrame(0.0f, 0.0f));
		for (size_t i = static_cast<size_t>(totalFrames * 0.52); i < totalFrames; ++i)
		{
			const double t = static_cast<double>(i) / 44100.0;
			const float s = static_cast<float>(
				0.062 * std::sin(2.0 * std::numbers::pi * 261.6256 * t)
				+ 0.018 * std::sin(2.0 * std::numbers::pi * 523.2512 * t));
			splitSample.frames[i] = SampleFrame(s, s * 0.95f);
		}
		splitSample.rebuildOverview();

		// 1. Granular slice isolation: even with 100% SPRAY, trimming to [0.05 .. 0.42] stays 100% inside the silent half!
		{
			WaveForgeDsp dsp;
			WaveForgeDsp::Params p;
			p.oscAEngine = WaveForgeOscEngine::Granular;
			p.oscAGranMode = WaveForgeGranularMode::Smooth;
			p.granularA = &splitSample;
			p.oscAPos = 0.85f;
			p.oscAWarpAmt = 0.40f;
			p.oscAUnison = 6;
			p.oscADetune = 1.0f; // Max 100% spray!
			p.oscALevel = 1.0f;
			p.oscBLevel = 0.0f;
			p.subLevel = 0.0f;
			p.noiseLevel = 0.0f;
			p.oscABypassFilter = true;
			p.oscASampleStart = 0.05f;
			p.oscASampleEnd = 0.42f;
			p.oscASampleGainDb = 0.0f;

			dsp.noteOn(101u, 261.6256f, 1.0f, 0.0f);
			std::vector<SampleFrame> buf(8192);
			dsp.render(buf.data(), static_cast<int>(buf.size()), 44100.0, 120.0, p);
			QVERIFY(bufFinite(buf));
			QVERIFY2(bufPeak(buf) < 1e-5f, "Granular grains leaked outside trimmed [0.05..0.42] slice!");
		}

		// 2. Granular slice on quiet tone [0.58 .. 0.95] + +18 dB Sample Gain & 1.5x Osc Level boost
		{
			auto runGran = [&](float sampleGainDb, float oscLevel) -> float {
				WaveForgeDsp dsp;
				WaveForgeDsp::Params p;
				p.oscAEngine = WaveForgeOscEngine::Granular;
				p.oscAGranMode = WaveForgeGranularMode::Smooth;
				p.granularA = &splitSample;
				p.oscAPos = 0.50f;
				p.oscAWarpAmt = 0.45f;
				p.oscAUnison = 6;
				p.oscADetune = 0.35f;
				p.oscALevel = oscLevel;
				p.oscBLevel = 0.0f;
				p.subLevel = 0.0f;
				p.noiseLevel = 0.0f;
				p.oscABypassFilter = true;
				p.oscASampleStart = 0.58f;
				p.oscASampleEnd = 0.95f;
				p.oscASampleGainDb = sampleGainDb;
				p.ampAttackSec = 0.002f;
				p.ampSustain = 1.0f;

				dsp.noteOn(102u, 261.6256f, 1.0f, 0.0f);
				std::vector<SampleFrame> buf(8192);
				dsp.render(buf.data(), static_cast<int>(buf.size()), 44100.0, 120.0, p);
				if (!bufFinite(buf)) { return -1.0f; }
				return bufRms(buf);
			};
			const float quietGranRms = runGran(0.0f, 1.0f);
			const float boostedGranRms = runGran(18.0f, 1.5f);
			QVERIFY(quietGranRms > 0.001f);
			QVERIFY2(boostedGranRms > quietGranRms * 8.0f,
				qPrintable(QStringLiteral("Expected >8x boost, got %1 vs %2").arg(boostedGranRms).arg(quietGranRms)));
		}

		// 3. Sampler (SMP) slice isolation across Loop, PingPong, OneShot, and Scrub
		for (auto sMode : {WaveForgeSamplerMode::OneShot, WaveForgeSamplerMode::Loop, WaveForgeSamplerMode::PingPong, WaveForgeSamplerMode::Scrub})
		{
			WaveForgeDsp dspSilent;
			WaveForgeDsp::Params p;
			p.oscAEngine = WaveForgeOscEngine::Sampler;
			p.oscASamplerMode = sMode;
			p.granularA = &splitSample;
			p.oscAPos = (sMode == WaveForgeSamplerMode::Scrub) ? 0.1f : 0.0f;
			p.oscAWarpAmt = 1.0f;
			p.oscALevel = 1.0f;
			p.oscBLevel = 0.0f;
			p.subLevel = 0.0f;
			p.noiseLevel = 0.0f;
			p.oscABypassFilter = true;
			p.oscASampleStart = 0.04f;
			p.oscASampleEnd = 0.44f;

			dspSilent.noteOn(201u, 392.0f, 1.0f, 0.0f);
			std::vector<SampleFrame> buf(4096);
			if (sMode == WaveForgeSamplerMode::Scrub)
			{
				dspSilent.render(buf.data(), 2048, 44100.0, 120.0, p);
				p.oscAPos = 0.9f;
				dspSilent.render(buf.data() + 2048, 2048, 44100.0, 120.0, p);
			}
			else
			{
				dspSilent.render(buf.data(), static_cast<int>(buf.size()), 44100.0, 120.0, p);
			}
			QVERIFY(bufFinite(buf));
			QVERIFY2(bufPeak(buf) < 1e-5f, "Sampler mode leaked outside trimmed [0.04..0.44] slice!");

			// Now trim to the sounding half [0.58 .. 0.95] with +16 dB gain
			WaveForgeDsp dspTone;
			p.oscASampleStart = 0.58f;
			p.oscASampleEnd = 0.95f;
			p.oscASampleGainDb = 16.0f;
			p.oscAPos = 0.1f;
			dspTone.noteOn(202u, 261.6256f, 1.0f, 0.0f);
			if (sMode == WaveForgeSamplerMode::Scrub)
			{
				dspTone.render(buf.data(), 2048, 44100.0, 120.0, p);
				p.oscAPos = 0.85f;
				dspTone.render(buf.data() + 2048, 2048, 44100.0, 120.0, p);
			}
			else
			{
				dspTone.render(buf.data(), static_cast<int>(buf.size()), 44100.0, 120.0, p);
			}
			QVERIFY(bufFinite(buf));
			QVERIFY(bufRms(buf) > 0.015f);
		}

		// 4. Lock-free RT Slice Preview (with 0 active MIDI voices!)
		{
			WaveForgeDsp dsp;
			WaveForgeDsp::Params p;
			p.oscAEngine = WaveForgeOscEngine::Granular;
			p.granularA = &splitSample;
			p.oscASampleStart = 0.60f;
			p.oscASampleEnd = 0.72f; // 0.12s = 5292 frames
			p.oscASampleGainDb = 18.0f;

			dsp.startPreview(0, false);
			QVERIFY(dsp.hasPendingOrActivePreview());

			std::vector<SampleFrame> block1(2048);
			dsp.render(block1.data(), 2048, 44100.0, 120.0, p);
			QVERIFY(bufFinite(block1));
			QVERIFY(bufRms(block1) > 0.015f);
			QVERIFY(dsp.isPreviewPlaying());
			QVERIFY(dsp.visPreviewPos() >= 0.60f && dsp.visPreviewPos() <= 0.73f);

			// Render past end of 0.12s slice and verify one-shot preview stops automatically
			std::vector<SampleFrame> block2(6000);
			dsp.render(block2.data(), 6000, 44100.0, 120.0, p);
			QVERIFY(bufFinite(block2));
			QVERIFY(!dsp.isPreviewPlaying());
			QVERIFY(dsp.visPreviewPos() < 0.0f);
		}

		// 5. Plugin models, autoGainSampleSlice, XML round-trip, and Zoomable SAMPLE UI tab
		{
			auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
			QVERIFY(track != nullptr);
			Instrument* inst = track->loadInstrument(QStringLiteral("waveforge"));
			QVERIFY(inst != nullptr);

			auto* lvlA = inst->findChild<FloatModel*>(QStringLiteral("osc_a_level"));
			auto* lvlB = inst->findChild<FloatModel*>(QStringLiteral("osc_b_level"));
			auto* startA = inst->findChild<FloatModel*>(QStringLiteral("osc_a_smp_start"));
			auto* endA = inst->findChild<FloatModel*>(QStringLiteral("osc_a_smp_end"));
			auto* gainA = inst->findChild<FloatModel*>(QStringLiteral("osc_a_smp_gain"));
			auto* startB = inst->findChild<FloatModel*>(QStringLiteral("osc_b_smp_start"));
			auto* endB = inst->findChild<FloatModel*>(QStringLiteral("osc_b_smp_end"));
			auto* gainB = inst->findChild<FloatModel*>(QStringLiteral("osc_b_smp_gain"));
			auto* engA = inst->findChild<IntModel*>(QStringLiteral("osc_a_engine"));
			auto* engB = inst->findChild<IntModel*>(QStringLiteral("osc_b_engine"));
			QVERIFY(lvlA && lvlB && startA && endA && gainA && startB && endB && gainB && engA && engB);
			QCOMPARE(lvlA->maxValue(), 2.0f);
			QCOMPARE(lvlB->maxValue(), 2.0f);

			bool loadOk = false;
			QVERIFY(QMetaObject::invokeMethod(inst, "loadGranularFile",
				Q_RETURN_ARG(bool, loadOk), Q_ARG(int, 0),
				Q_ARG(QString, QStringLiteral("factorysample:instruments/cello01.ogg"))));
			QVERIFY(loadOk);
			engA->setValue(static_cast<int>(WaveForgeOscEngine::Granular));

			QVERIFY(QMetaObject::invokeMethod(inst, "loadGranularFile",
				Q_RETURN_ARG(bool, loadOk), Q_ARG(int, 1),
				Q_ARG(QString, QStringLiteral("factorysample:beats/jungle01 - 168 BPM.ogg"))));
			QVERIFY(loadOk);
			engB->setValue(static_cast<int>(WaveForgeOscEngine::Sampler));

			startA->setValue(0.18f);
			endA->setValue(0.66f);
			float autoDb = 0.0f;
			QVERIFY(QMetaObject::invokeMethod(inst, "autoGainSampleSlice",
				Q_RETURN_ARG(float, autoDb), Q_ARG(int, 0)));
			QVERIFY(autoDb > 2.0f && autoDb <= 24.0f);
			QVERIFY(std::abs(gainA->value() - autoDb) < 0.15f);

			startB->setValue(0.25f);
			endB->setValue(0.82f);
			gainB->setValue(6.5f);

			const QDomElement savedEl = saveXml(inst);
			QVERIFY(std::abs(readAttr(savedEl, QStringLiteral("osc_a_smp_start")).toFloat() - 0.18f) < 1e-3f);
			QVERIFY(std::abs(readAttr(savedEl, QStringLiteral("osc_a_smp_end")).toFloat() - 0.66f) < 1e-3f);
			QVERIFY(std::abs(readAttr(savedEl, QStringLiteral("osc_b_smp_gain")).toFloat() - 6.5f) < 1e-2f);

			// Reset and reload into a fresh track to verify persistence after loadGranularFile()
			auto* track2 = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
			Instrument* inst2 = track2->loadInstrument(QStringLiteral("waveforge"));
			QVERIFY(inst2 != nullptr);
			inst2->restoreState(savedEl);
			QVERIFY(std::abs(inst2->findChild<FloatModel*>(QStringLiteral("osc_a_smp_start"))->value() - 0.18f) < 1e-3f);
			QVERIFY(std::abs(inst2->findChild<FloatModel*>(QStringLiteral("osc_a_smp_end"))->value() - 0.66f) < 1e-3f);
			QVERIFY(std::abs(inst2->findChild<FloatModel*>(QStringLiteral("osc_a_smp_gain"))->value() - autoDb) < 0.15f);
			QVERIFY(std::abs(inst2->findChild<FloatModel*>(QStringLiteral("osc_b_smp_start"))->value() - 0.25f) < 1e-3f);
			QVERIFY(std::abs(inst2->findChild<FloatModel*>(QStringLiteral("osc_b_smp_end"))->value() - 0.82f) < 1e-3f);
			QVERIFY(std::abs(inst2->findChild<FloatModel*>(QStringLiteral("osc_b_smp_gain"))->value() - 6.5f) < 0.15f);
			delete track2;

			// Instantiate GUI, click SAMPLE tab & Fit button, trigger live grains + preview cursor, and grab screenshot
			std::unique_ptr<gui::PluginView> view(inst->createView(nullptr));
			QVERIFY(view != nullptr);
			view->resize(view->sizeHint());
			view->show();
			QApplication::processEvents();

			QPushButton* sampleTabBtn = nullptr;
			for (auto* btn : view->findChildren<QPushButton*>())
			{
				if (btn->text() == QStringLiteral("SAMPLE"))
				{
					sampleTabBtn = btn;
					break;
				}
			}
			QVERIFY2(sampleTabBtn != nullptr, "SAMPLE tab button not found in WaveForgeView!");
			sampleTabBtn->click();
			QApplication::processEvents();
			QVERIFY(sampleTabBtn->isChecked());

			QPushButton* fitBtn = nullptr;
			for (auto* btn : view->findChildren<QPushButton*>())
			{
				if (btn->isVisible() && btn->text() == QStringLiteral("Fit"))
				{
					fitBtn = btn;
					break;
				}
			}
			QVERIFY2(fitBtn != nullptr, "Fit zoom button not found on SAMPLE tab!");
			fitBtn->click();
			QApplication::processEvents();

			// Render a live note + slice preview so grain dots & preview playhead are visible in the zoomed view
			const f_cnt_t fpp = Engine::audioEngine()->framesPerPeriod();
			std::vector<SampleFrame> outBuf(static_cast<size_t>(fpp));
			Note n1(TimePos(192), TimePos(0), 60, DefaultVolume, DefaultPanning);
			auto* h1 = NotePlayHandleManager::acquire(track, 0, fpp * 40, n1);
			inst->playNote(h1, outBuf.data());
			QVERIFY(QMetaObject::invokeMethod(inst, "toggleSamplePreview", Q_ARG(int, 0), Q_ARG(bool, true)));
			for (int b = 0; b < 12; ++b) { inst->play(outBuf.data()); }
			for (auto* w : view->findChildren<QWidget*>()) { w->update(); }
			QApplication::processEvents();

			const QString shotPath = qEnvironmentVariable("WAVEFORGE_SAMPLE_UI_SCREENSHOT");
			if (!shotPath.isEmpty())
			{
				const QPixmap pix = view->grab();
				QVERIFY(!pix.isNull());
				QVERIFY(pix.save(shotPath));
			}

			QVERIFY(QMetaObject::invokeMethod(inst, "stopSamplePreview"));
			inst->deleteNotePluginData(h1);
			NotePlayHandleManager::release(h1);

			view.reset();
			delete track;
		}
	}

	void samplePitchVoicePreviewAndXmlPersistence()
	{
		// 1. DSP voice & RT preview pitch shift (+12 st doubles playback frequency / speed)
		WaveForgeWavetableBank bankA{};
		WaveForgeTableBuilder::buildFactoryBank(0, bankA);

		WaveForgeGranularSample smp{};
		smp.sampleRate = 48000.0;
		smp.rootFreqHz = 261.6256f;
		smp.frames.resize(48000);
		for (size_t i = 0; i < smp.frames.size(); ++i)
		{
			const float v = std::sin(2.0f * std::numbers::pi_v<float> * 261.6256f * static_cast<float>(i) / 48000.0f);
			smp.frames[i] = SampleFrame{v, v};
		}

		auto countZeroCrossings = [](const std::vector<SampleFrame>& buf) -> int {
			int zc = 0;
			for (size_t i = 1; i < buf.size(); ++i)
			{
				if (buf[i - 1][0] <= 0.0f && buf[i][0] > 0.0f) { ++zc; }
			}
			return zc;
		};

		auto renderSmp = [&](float pitchSemi) -> int {
			WaveForgeDsp dsp;
			WaveForgeDsp::Params p{};
			p.bankA = &bankA;
			p.bankB = &bankA;
			p.granularA = &smp;
			p.oscAEngine = WaveForgeOscEngine::Sampler;
			p.oscASamplerMode = WaveForgeSamplerMode::Loop;
			p.oscALevel = 1.0f;
			p.oscBLevel = 0.0f;
			p.subLevel = 0.0f;
			p.filterCutoffHz = 18000.0f;
			p.ampAttackSec = 0.001f;
			p.ampSustain = 1.0f;
			p.oscASamplePitch = pitchSemi;
			dsp.noteOn(1u, 261.6256f, 1.0f, 0.0f);
			std::vector<SampleFrame> buf(4800);
			dsp.render(buf.data(), static_cast<int>(buf.size()), 48000.0, 120.0, p);
			return countZeroCrossings(buf);
		};

		const int zc0 = renderSmp(0.0f);
		const int zcUp12 = renderSmp(12.0f);
		const int zcDown12 = renderSmp(-12.0f);
		QVERIFY2(zc0 >= 20 && zcUp12 > zc0 * 1.8 && zcDown12 < zc0 * 0.6,
			qPrintable(QStringLiteral("Sample pitch failed to shift voice freq: 0st=%1, +12st=%2, -12st=%3")
				.arg(zc0).arg(zcUp12).arg(zcDown12)));

		// 2. RT preview playback speed doubles at +12 st
		auto renderPreviewZc = [&](float pitchSemi) -> int {
			WaveForgeDsp dsp;
			WaveForgeDsp::Params p{};
			p.bankA = &bankA;
			p.bankB = &bankA;
			p.granularA = &smp;
			p.oscAEngine = WaveForgeOscEngine::Sampler;
			p.oscALevel = 1.0f;
			p.oscASamplePitch = pitchSemi;
			dsp.startPreview(0, true);
			std::vector<SampleFrame> buf(4800);
			dsp.render(buf.data(), static_cast<int>(buf.size()), 48000.0, 120.0, p);
			return countZeroCrossings(buf);
		};
		const int pzc0 = renderPreviewZc(0.0f);
		const int pzcUp12 = renderPreviewZc(12.0f);
		QVERIFY2(pzc0 >= 20 && pzcUp12 > pzc0 * 1.8,
			qPrintable(QStringLiteral("Sample pitch failed to shift RT preview: 0st=%1, +12st=%2")
				.arg(pzc0).arg(pzcUp12)));

		// 3. Granular Grain Edge (Tukey flat-top 1.0 preserves significantly more RMS than soft Hann 0.0)
		auto renderGranRms = [&](float edge01) -> double {
			WaveForgeDsp dsp;
			WaveForgeDsp::Params p{};
			p.bankA = &bankA;
			p.bankB = &bankA;
			p.granularA = &smp;
			p.oscAEngine = WaveForgeOscEngine::Granular;
			p.oscAGranMode = WaveForgeGranularMode::Smooth;
			p.oscAUnison = 2; // low density so individual grain windows don't blur together
			p.oscAWarpAmt = 0.4f;
			p.oscALevel = 1.0f;
			p.oscBLevel = 0.0f;
			p.subLevel = 0.0f;
			p.filterCutoffHz = 18000.0f;
			p.ampAttackSec = 0.001f;
			p.ampSustain = 1.0f;
			p.oscAGrainEdge = edge01;
			dsp.noteOn(1u, 261.6256f, 1.0f, 0.0f);
			std::vector<SampleFrame> buf(9600);
			dsp.render(buf.data(), static_cast<int>(buf.size()), 48000.0, 120.0, p);
			double sq = 0.0;
			for (const auto& f : buf)
			{
				if (!std::isfinite(f[0]) || !std::isfinite(f[1])) { return -1.0; }
				sq += static_cast<double>(f[0]) * f[0];
			}
			return std::sqrt(sq / static_cast<double>(buf.size()));
		};
		const double rmsSoft = renderGranRms(0.0f);
		const double rmsHard = renderGranRms(1.0f);
		QVERIFY2(rmsSoft > 0.01 && rmsHard > rmsSoft * 1.35,
			qPrintable(QStringLiteral("Hard Tukey grain edge should preserve >1.35x RMS vs Hann: soft=%1 hard=%2")
				.arg(rmsSoft).arg(rmsHard)));

		// 4. XML save/load persistence for osc_a_smp_pitch, osc_b_smp_pitch, osc_a_gran_edge, osc_b_gran_edge
		auto* track = static_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
		QVERIFY(track != nullptr);
		Instrument* inst = track->loadInstrument(QStringLiteral("waveforge"));
		QVERIFY(inst != nullptr);

		auto* pitchA = inst->findChild<FloatModel*>(QStringLiteral("osc_a_smp_pitch"));
		auto* pitchB = inst->findChild<FloatModel*>(QStringLiteral("osc_b_smp_pitch"));
		auto* edgeA = inst->findChild<FloatModel*>(QStringLiteral("osc_a_gran_edge"));
		auto* edgeB = inst->findChild<FloatModel*>(QStringLiteral("osc_b_gran_edge"));
		QVERIFY(pitchA != nullptr && pitchB != nullptr && edgeA != nullptr && edgeB != nullptr);
		pitchA->setValue(-7.5f);
		pitchB->setValue(4.2f);
		edgeA->setValue(0.85f);
		edgeB->setValue(0.42f);

		QDomDocument doc;
		QDomElement parent = doc.createElement(QStringLiteral("instrument"));
		doc.appendChild(parent);
		const QDomElement savedEl = inst->saveState(doc, parent);

		pitchA->setValue(0.0f);
		pitchB->setValue(0.0f);
		edgeA->setValue(0.0f);
		edgeB->setValue(0.0f);
		inst->restoreState(savedEl);

		QVERIFY(std::abs(pitchA->value() - (-7.5f)) < 0.05f);
		QVERIFY(std::abs(pitchB->value() - 4.2f) < 0.05f);
		QVERIFY(std::abs(edgeA->value() - 0.85f) < 0.02f);
		QVERIFY(std::abs(edgeB->value() - 0.42f) < 0.02f);

		delete track;
	}

	void filterKeytrackAndPitchedNoiseVerification()
	{
		WaveForgeWavetableBank bankA{};
		WaveForgeTableBuilder::buildFactoryBank(0, bankA);

		constexpr double kSr = 48000.0;
		constexpr int kTotalFrames = 24000; // 0.5s
		constexpr int kSkipFrames = 2400;   // skip initial transient
		constexpr float kC4Hz = 261.6256f;
		constexpr float kC5Hz = 523.2511f;

		auto makeNoiseParams = [&](WaveForgeFilterMode mode, float res, float keytrack) {
			WaveForgeDsp::Params p{};
			p.bankA = &bankA;
			p.bankB = &bankA;
			p.oscALevel = 0.0f;
			p.oscBLevel = 0.0f;
			p.subLevel = 0.0f;
			p.noiseLevel = 0.85f;
			p.noiseMode = WaveForgeNoiseMode::White;
			p.noiseBypassFilter = false;
			p.filterMode = mode;
			p.filterCutoffHz = kC4Hz;
			p.filterRes = res;
			p.filterKeytrack = keytrack;
			p.filterEnvAmt = 0.0f;
			p.ampAttackSec = 0.001f;
			p.ampSustain = 1.0f;
			return p;
		};

		auto renderNoise = [&](const WaveForgeDsp::Params& p, float noteHz,
		                       double& outPeak, bool& outAllFinite) {
			WaveForgeDsp dsp;
			dsp.noteOn(1u, noteHz, 1.0f, 0.0f);
			std::vector<SampleFrame> buf(kTotalFrames);
			dsp.render(buf.data(), kTotalFrames, kSr, 120.0, p);
			outPeak = 0.0;
			outAllFinite = true;
			for (const auto& f : buf)
			{
				if (!std::isfinite(f[0]) || !std::isfinite(f[1]))
				{
					outAllFinite = false;
					break;
				}
				outPeak = std::max(outPeak, static_cast<double>(std::max(std::abs(f[0]), std::abs(f[1]))));
			}
			return buf;
		};

		auto dftMagAtHz = [&](const std::vector<SampleFrame>& buf, double targetHz) -> double {
			const double omega = 2.0 * std::numbers::pi_v<double> * targetHz / kSr;
			double re = 0.0;
			double im = 0.0;
			const int n = static_cast<int>(buf.size()) - kSkipFrames;
			for (int i = 0; i < n; ++i)
			{
				const double s = static_cast<double>(buf[kSkipFrames + i][0]);
				const double ph = omega * static_cast<double>(i);
				re += s * std::cos(ph);
				im += s * std::sin(ph);
			}
			return std::hypot(re, im) / static_cast<double>(n);
		};

		// 1. BP 12 with high RES + KEYTRK = 1.0 shifts spectral peak from C4 to C5,
		//    while KEYTRK = 0.0 keeps the spectral peak fixed at CUTOFF (C4).
		double peak = 0.0;
		bool finite = false;

		const auto bpKey1 = makeNoiseParams(WaveForgeFilterMode::Bp12, 0.92f, 1.0f);
		const auto bufBpC4 = renderNoise(bpKey1, kC4Hz, peak, finite);
		QVERIFY(finite && peak > 0.01 && peak < 2.0);
		const auto bufBpC5 = renderNoise(bpKey1, kC5Hz, peak, finite);
		QVERIFY(finite && peak > 0.01 && peak < 2.0);

		const double bpC4AtC4 = dftMagAtHz(bufBpC4, kC4Hz);
		const double bpC4AtC5 = dftMagAtHz(bufBpC4, kC5Hz);
		const double bpC5AtC4 = dftMagAtHz(bufBpC5, kC4Hz);
		const double bpC5AtC5 = dftMagAtHz(bufBpC5, kC5Hz);
		QVERIFY2(bpC4AtC4 > bpC4AtC5 * 3.0,
			qPrintable(QStringLiteral("BP12 KEYTRK=1 on C4 should peak at C4: C4=%1, C5=%2")
				.arg(bpC4AtC4).arg(bpC4AtC5)));
		QVERIFY2(bpC5AtC5 > bpC5AtC4 * 3.0,
			qPrintable(QStringLiteral("BP12 KEYTRK=1 on C5 should peak at C5: C4=%1, C5=%2")
				.arg(bpC5AtC4).arg(bpC5AtC5)));

		const auto bpKey0 = makeNoiseParams(WaveForgeFilterMode::Bp12, 0.92f, 0.0f);
		const auto bufBpNoKtC4 = renderNoise(bpKey0, kC4Hz, peak, finite);
		QVERIFY(finite);
		const auto bufBpNoKtC5 = renderNoise(bpKey0, kC5Hz, peak, finite);
		QVERIFY(finite);
		const double bpNoKtC4AtC4 = dftMagAtHz(bufBpNoKtC4, kC4Hz);
		const double bpNoKtC4AtC5 = dftMagAtHz(bufBpNoKtC4, kC5Hz);
		const double bpNoKtC5AtC4 = dftMagAtHz(bufBpNoKtC5, kC4Hz);
		const double bpNoKtC5AtC5 = dftMagAtHz(bufBpNoKtC5, kC5Hz);
		QVERIFY2(bpNoKtC4AtC4 > bpNoKtC4AtC5 * 3.0 && bpNoKtC5AtC4 > bpNoKtC5AtC5 * 3.0,
			qPrintable(QStringLiteral("BP12 KEYTRK=0 should stay peaked at C4 across notes: C4(%1 vs %2), C5(%3 vs %4)")
				.arg(bpNoKtC4AtC4).arg(bpNoKtC4AtC5).arg(bpNoKtC5AtC4).arg(bpNoKtC5AtC5)));

		// 2. Comb- resonates in unison with CUTOFF (not 1 octave flat) and tracks C4 -> C5 with KEYTRK = 1.0
		const auto combNeg = makeNoiseParams(WaveForgeFilterMode::CombNeg, 0.90f, 1.0f);
		const auto bufCombC4 = renderNoise(combNeg, kC4Hz, peak, finite);
		QVERIFY(finite && peak > 0.01 && peak < 2.0);
		const auto bufCombC5 = renderNoise(combNeg, kC5Hz, peak, finite);
		QVERIFY(finite && peak > 0.01 && peak < 2.0);

		const double combC4AtFund = dftMagAtHz(bufCombC4, kC4Hz);
		const double combC4AtSubOct = dftMagAtHz(bufCombC4, kC4Hz * 0.5);
		QVERIFY2(combC4AtFund > combC4AtSubOct * 3.0,
			qPrintable(QStringLiteral("Comb- on C4 should resonate at 261.6 Hz, not 1 octave flat: f0=%1, f0/2=%2")
				.arg(combC4AtFund).arg(combC4AtSubOct)));

		const double combC5AtFund = dftMagAtHz(bufCombC5, kC5Hz);
		const double combC5AtSubOct = dftMagAtHz(bufCombC5, kC5Hz * 0.5);
		QVERIFY2(combC5AtFund > combC5AtSubOct * 3.0,
			qPrintable(QStringLiteral("Comb- on C5 should resonate at 523.3 Hz, not 1 octave flat: f0=%1, f0/2=%2")
				.arg(combC5AtFund).arg(combC5AtSubOct)));

		// 3. Max knob RES (0.95) stability check for both BP 12 and Comb-
		renderNoise(makeNoiseParams(WaveForgeFilterMode::Bp12, 0.95f, 1.0f), kC5Hz, peak, finite);
		QVERIFY2(finite && peak < 2.0,
			qPrintable(QStringLiteral("BP12 unstable at RES=0.95: finite=%1 peak=%2").arg(finite).arg(peak)));

		renderNoise(makeNoiseParams(WaveForgeFilterMode::CombNeg, 0.95f, 1.0f), kC5Hz, peak, finite);
		QVERIFY2(finite && peak < 2.0,
			qPrintable(QStringLiteral("Comb- unstable at RES=0.95: finite=%1 peak=%2").arg(finite).arg(peak)));
	}
};

QTEST_MAIN(WaveForgeTest)
#include "WaveForgeTest.moc"
