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

#include <QCoreApplication>
#include <QDir>
#include <QDomDocument>
#include <QFileInfo>
#include <QTest>

#include <cmath>
#include <memory>
#include <numbers>
#include <vector>

#include "AudioEngine.h"
#include "ConfigManager.h"
#include "Effect.h"
#include "EffectChain.h"
#include "Engine.h"
#include "Instrument.h"
#include "InstrumentTrack.h"
#include "MidiFx.h"
#include "ModulatorRack.h"
#include "PluginFactory.h"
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

	void factoryXpfPresetsLoadWaveForgeModulatorsMidiFxAndAudioFx()
	{
		// Verify discovery of all 12 curated WaveForge .xpf factory presets
		const auto presets = InstrumentTrack::findPresetsForInstrument(QStringLiteral("waveforge"));
		QVERIFY2(presets.size() >= 12,
			qPrintable(QStringLiteral("Expected >= 12 WaveForge .xpf presets, found %1").arg(presets.size())));

		auto findPresetPath = [&](const QString& substr) -> QString {
			for (const auto& pair : presets)
			{
				if (pair.first.contains(substr, Qt::CaseInsensitive)) { return pair.second; }
			}
			return QString();
		};

		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
		QVERIFY(track != nullptr);

		// 1. Neon Vector Pad -> WaveForge + 2 resolved ModulatorRack LFOs (morph_x, morph_y) + 2 FX (Chorus, ReverbSC)
		const QString padPath = findPresetPath(QStringLiteral("Neon Vector Pad"));
		QVERIFY2(!padPath.isEmpty(), "Missing 02 Neon Vector Pad.xpf");
		QVERIFY(track->loadPresetFile(padPath, true));
		QVERIFY(track->instrument() != nullptr);
		QCOMPARE(QString::fromUtf8(track->instrument()->descriptor()->name), QStringLiteral("waveforge"));

		const auto& mods = track->modulatorRack()->modulators();
		const auto& routes = track->modulatorRack()->routes();
		QCOMPARE(static_cast<int>(mods.size()), 2);
		QCOMPARE(static_cast<int>(routes.size()), 2);
		for (const auto& r : routes)
		{
			QVERIFY2(r.target != nullptr,
				qPrintable(QStringLiteral("Modulator route '%1' failed to bind on preset load!").arg(r.savedTargetParam)));
		}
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
		const QString beforePosA = readXmlParam(preEl, QStringLiteral("osc_a_pos"));
		const QString beforeCutoff = readXmlParam(preEl, QStringLiteral("filter_cutoff"));

		QVERIFY(QMetaObject::invokeMethod(track->instrument(), "smartMutate",
			Q_ARG(float, 0.65f), Q_ARG(uint32_t, 424242u)));
		const QDomElement mutEl = saveWaveForgeXml();
		const QString mutPosA = readXmlParam(mutEl, QStringLiteral("osc_a_pos"));
		const QString mutCutoff = readXmlParam(mutEl, QStringLiteral("filter_cutoff"));
		const QString mutOscALvl = readXmlParam(mutEl, QStringLiteral("osc_a_level"));
		QVERIFY(mutPosA != beforePosA || mutCutoff != beforeCutoff);
		// Musical guardrail: filter cutoff remains >= 240 Hz and osc A level >= 0.45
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
		QVERIFY(track->modulatorRack()->isEmpty()); // Old modulators cleanly cleared!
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

		delete track;
	}
};

QTEST_GUILESS_MAIN(WaveForgeTest)
#include "WaveForgeTest.moc"
