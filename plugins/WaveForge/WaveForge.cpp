/*
 * WaveForge.cpp - Native OpenLoops Wavetable Synthesizer Instrument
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

#include "WaveForge.h"

#include <algorithm>
#include <cmath>
#include <vector>

#include <QCoreApplication>
#include <QDir>
#include <QDomDocument>
#include <QDomElement>
#include <QFile>
#include <QFileInfo>
#include <QMutexLocker>
#include <QRandomGenerator>

#include "AudioEngine.h"
#include "AudioRecorder.h"
#include "ConfigManager.h"
#include "Engine.h"
#include "InstrumentPlayHandle.h"
#include "InstrumentTrack.h"
#include "MidiEvent.h"
#include "NotePlayHandle.h"
#include "PathUtil.h"
#include "SampleBuffer.h"
#include "Song.h"
#include "WaveForgeView.h"
#include "embed.h"
#include "plugin_export.h"

namespace lmms
{

extern "C"
{

Plugin::Descriptor PLUGIN_EXPORT waveforge_plugin_descriptor = {
	LMMS_STRINGIFY(PLUGIN_NAME),
	"WaveForge",
	QT_TRANSLATE_NOOP("PluginBrowser",
		"Dual-Oscillator Wavetable Synth with 4 Named Macros, Mono/Legato/Glide, Scala Microtuning, 3 Curved Envs, 2 Per-Voice LFOs, Mod Matrix, 10 Warp Modes, ZDF/Formant/Comb Filters, 2D Morph Pad, Wave Sequencer, Harmonic Editor & Live Audio Forge"),
	"OpenLoops Studio Contributors",
	0x0100,
	Plugin::Type::Instrument,
	new PluginPixmapLoader("logo"),
	nullptr,
	nullptr
};

} // extern "C"

namespace
{

constexpr uintptr_t kReleasedTagBit = uintptr_t{1} << 31;

uint32_t xorshift32(uint32_t& state) noexcept
{
	uint32_t x = state ? state : 0x3C6EF372u;
	x ^= x << 13;
	x ^= x >> 17;
	x ^= x << 5;
	state = x;
	return x;
}

float rand01(uint32_t& state) noexcept
{
	return static_cast<float>(xorshift32(state) & 0x00FFFFFFu) / static_cast<float>(0x01000000u);
}

float perturbFloat(FloatModel& m, float amount01, uint32_t& rng, float minClamp, float maxClamp)
{
	const float span = maxClamp - minClamp;
	const float delta = (rand01(rng) * 2.0f - 1.0f) * span * amount01;
	const float next = std::clamp(m.value() + delta, minClamp, maxClamp);
	m.setValue(next);
	return next;
}

} // namespace

const std::array<WaveForgeWavetableBank, WaveForgeInstrument::kFactoryBankCount>& WaveForgeInstrument::factoryBanks()
{
	static const auto s_banks = []() {
		std::array<WaveForgeWavetableBank, kFactoryBankCount> banks{};
		for (int i = 0; i < kFactoryBankCount; ++i)
		{
			WaveForgeTableBuilder::buildFactoryBank(i, banks[static_cast<size_t>(i)]);
		}
		return banks;
	}();
	return s_banks;
}

const std::shared_ptr<WaveForgeGranularSample>& WaveForgeInstrument::defaultGranularSample()
{
	static const auto s_defaultGran = []() {
		auto sample = std::make_shared<WaveForgeGranularSample>();
		WaveForgeTableBuilder::buildDefaultGranularSample(*sample, 44100.0);
		return sample;
	}();
	return s_defaultGran;
}

QStringList WaveForgeInstrument::factoryBankNames()
{
	return {
		tr("Basic Morph"),
		tr("Analog Warm"),
		tr("Vocal Formants"),
		tr("FM Glass"),
		tr("Acid Growl"),
		tr("Chiptune Retro")
	};
}

QStringList WaveForgeInstrument::tuningPresetNames()
{
	return {
		tr("12-TET"),
		tr("Just 5-Lim"),
		tr("Pythag"),
		tr("Meantone"),
		tr("19-EDO"),
		tr("24-EDO"),
		tr("31-EDO"),
		tr("Bohlen-P"),
		tr("Custom .scl")
	};
}

QStringList WaveForgeInstrument::bundledShapePaths()
{
	QStringList searchDirs;
	if (auto* cfg = ConfigManager::inst())
	{
		searchDirs << cfg->factorySamplesDir() + QStringLiteral("/shapes");
		searchDirs << cfg->factorySamplesDir() + QStringLiteral("/waveforms");
	}
	const QString appDir = QCoreApplication::applicationDirPath();
	searchDirs << QDir(appDir).filePath(QStringLiteral("../data/samples/shapes"));
	searchDirs << QDir(appDir).filePath(QStringLiteral("../data/samples/waveforms"));
	searchDirs << QDir::current().filePath(QStringLiteral("data/samples/shapes"));
	searchDirs << QDir::current().filePath(QStringLiteral("data/samples/waveforms"));

	QStringList result;
	QStringList seen;
	for (const QString& dirPath : searchDirs)
	{
		QDir d(dirPath);
		if (!d.exists()) { continue; }
		const QFileInfoList files = d.entryInfoList(
			{QStringLiteral("*.wav"), QStringLiteral("*.flac"), QStringLiteral("*.ogg")},
			QDir::Files | QDir::Readable,
			QDir::Name | QDir::IgnoreCase);
		for (const QFileInfo& fi : files)
		{
			const QString key = fi.fileName().toLower();
			if (seen.contains(key)) { continue; }
			seen << key;
			result << fi.absoluteFilePath();
		}
	}
	return result;
}

QList<QPair<QString, QStringList>> WaveForgeInstrument::bundledGranularCategories()
{
	QStringList roots;
	if (auto* cfg = ConfigManager::inst())
	{
		const QString fsd = cfg->factorySamplesDir();
		if (!fsd.isEmpty()) { roots << fsd; }
	}
	const QString appDir = QCoreApplication::applicationDirPath();
	roots << QDir(appDir).filePath(QStringLiteral("../data/samples"));
	roots << QDir::current().filePath(QStringLiteral("data/samples"));

	struct CatDef
	{
		const char* title;
		std::initializer_list<const char*> subdirs;
	};
	static const CatDef kCats[] = {
		{"Pads & Choirs", {"stringsnpads"}},
		{"Instruments", {"instruments"}},
		{"FX & Air", {"effects", "misc"}},
		{"Basses", {"basses", "bassloops"}},
		{"Loops & Beats", {"beats", "latin"}}
	};

	QList<QPair<QString, QStringList>> categories;
	for (const auto& cat : kCats)
	{
		QStringList paths;
		QStringList seen;
		for (const char* sub : cat.subdirs)
		{
			const QString subName = QString::fromLatin1(sub);
			for (const QString& root : roots)
			{
				QDir d(QDir(root).filePath(subName));
				if (!d.exists()) { continue; }
				const QFileInfoList files = d.entryInfoList(
					{QStringLiteral("*.ogg"), QStringLiteral("*.wav"), QStringLiteral("*.flac"), QStringLiteral("*.mp3")},
					QDir::Files | QDir::Readable,
					QDir::Name | QDir::IgnoreCase);
				for (const QFileInfo& fi : files)
				{
					const QString key = (subName + QLatin1Char('/') + fi.fileName()).toLower();
					if (seen.contains(key)) { continue; }
					seen << key;
					paths << fi.absoluteFilePath();
				}
			}
		}
		if (!paths.isEmpty())
		{
			categories.append({QString::fromUtf8(cat.title), paths});
		}
	}
	return categories;
}

WaveForgeInstrument::WaveForgeInstrument(InstrumentTrack* instrumentTrack)
	: Instrument(instrumentTrack, &waveforge_plugin_descriptor, nullptr, Flag::IsSingleStreamed)
	, m_oscAEngine(0, 0, 2, this, tr("OSC A Engine"))
	, m_oscAGranMode(0, 0, 8, this, tr("OSC A Granular Mode"))
	, m_oscASamplerMode(0, 0, 4, this, tr("OSC A Sampler Mode"))
	, m_oscABank(0, 0, kFactoryBankCount, this, tr("OSC A Bank"))
	, m_oscAPos(0.25f, 0.0f, 1.0f, 0.005f, this, tr("OSC A Position"))
	, m_oscAWarpMode(0, 0, 9, this, tr("OSC A Warp Mode"))
	, m_oscAWarpAmt(0.0f, 0.0f, 1.0f, 0.005f, this, tr("OSC A Warp"))
	, m_oscAOctave(0.0f, -2.0f, 2.0f, 1.0f, this, tr("OSC A Octave"))
	, m_oscASemi(0.0f, -12.0f, 12.0f, 1.0f, this, tr("OSC A Semitone"))
	, m_oscAUnison(1.0f, 1.0f, 8.0f, 1.0f, this, tr("OSC A Unison"))
	, m_oscADetune(0.25f, 0.0f, 1.0f, 0.005f, this, tr("OSC A Detune"))
	, m_oscASpread(0.65f, 0.0f, 1.0f, 0.005f, this, tr("OSC A Spread"))
	, m_oscABlend(0.75f, 0.0f, 1.0f, 0.005f, this, tr("OSC A Unison Blend"))
	, m_oscAPhaseRand(0.85f, 0.0f, 1.0f, 0.005f, this, tr("OSC A Phase Rand"))
	, m_oscABypassFilter(false, this, tr("OSC A Bypass Filter"))
	, m_oscALevel(0.85f, 0.0f, 2.0f, 0.005f, this, tr("OSC A Level"))
	, m_oscASampleStart(0.0f, 0.0f, 0.99f, 0.001f, this, tr("OSC A Sample Start"))
	, m_oscASampleEnd(1.0f, 0.01f, 1.0f, 0.001f, this, tr("OSC A Sample End"))
	, m_oscASampleGainDb(0.0f, -18.0f, 24.0f, 0.1f, this, tr("OSC A Sample Gain"))
	, m_oscASamplePitch(0.0f, -24.0f, 24.0f, 0.1f, this, tr("OSC A Sample Pitch"))
	, m_oscAGrainEdge(0.0f, 0.0f, 1.0f, 0.01f, this, tr("OSC A Grain Edge"))
	, m_oscASpecSnap(-1.0f, -1.0f, 1.0f, 0.01f, this, tr("OSC A Spectral Snap"))
	, m_oscASpecFormant(0.0f, -24.0f, 24.0f, 0.1f, this, tr("OSC A Spectral Formant"))
	, m_oscASpecInharm(0.0f, -1.0f, 1.0f, 0.01f, this, tr("OSC A Spectral Inharm"))
	, m_oscASpecTilt(0.0f, -1.0f, 1.0f, 0.01f, this, tr("OSC A Spectral Tilt"))
	, m_oscASpecDropout(-1.0f, -1.0f, 0.92f, 0.01f, this, tr("OSC A Spectral Dropout"))
	, m_oscASpecPartials(0, 0, 32, this, tr("OSC A Spectral Partials"))
	, m_oscASpecPhase(-1, -1, 2, this, tr("OSC A Spectral Phase Mode"))
	, m_oscASpecStereo(-1, -1, 3, this, tr("OSC A Spectral Stereo Mode"))
	, m_oscBEngine(0, 0, 2, this, tr("OSC B Engine"))
	, m_oscBGranMode(0, 0, 8, this, tr("OSC B Granular Mode"))
	, m_oscBSamplerMode(0, 0, 4, this, tr("OSC B Sampler Mode"))
	, m_oscBBank(1, 0, kFactoryBankCount, this, tr("OSC B Bank"))
	, m_oscBPos(0.45f, 0.0f, 1.0f, 0.005f, this, tr("OSC B Position"))
	, m_oscBWarpMode(0, 0, 9, this, tr("OSC B Warp Mode"))
	, m_oscBWarpAmt(0.0f, 0.0f, 1.0f, 0.005f, this, tr("OSC B Warp"))
	, m_oscBOctave(0.0f, -2.0f, 2.0f, 1.0f, this, tr("OSC B Octave"))
	, m_oscBSemi(0.0f, -12.0f, 12.0f, 1.0f, this, tr("OSC B Semitone"))
	, m_oscBUnison(1.0f, 1.0f, 8.0f, 1.0f, this, tr("OSC B Unison"))
	, m_oscBDetune(0.25f, 0.0f, 1.0f, 0.005f, this, tr("OSC B Detune"))
	, m_oscBSpread(0.65f, 0.0f, 1.0f, 0.005f, this, tr("OSC B Spread"))
	, m_oscBBlend(0.75f, 0.0f, 1.0f, 0.005f, this, tr("OSC B Unison Blend"))
	, m_oscBPhaseRand(0.85f, 0.0f, 1.0f, 0.005f, this, tr("OSC B Phase Rand"))
	, m_oscBBypassFilter(false, this, tr("OSC B Bypass Filter"))
	, m_oscBLevel(0.45f, 0.0f, 2.0f, 0.005f, this, tr("OSC B Level"))
	, m_oscBSampleStart(0.0f, 0.0f, 0.99f, 0.001f, this, tr("OSC B Sample Start"))
	, m_oscBSampleEnd(1.0f, 0.01f, 1.0f, 0.001f, this, tr("OSC B Sample End"))
	, m_oscBSampleGainDb(0.0f, -18.0f, 24.0f, 0.1f, this, tr("OSC B Sample Gain"))
	, m_oscBSamplePitch(0.0f, -24.0f, 24.0f, 0.1f, this, tr("OSC B Sample Pitch"))
	, m_oscBGrainEdge(0.0f, 0.0f, 1.0f, 0.01f, this, tr("OSC B Grain Edge"))
	, m_oscBSpecSnap(-1.0f, -1.0f, 1.0f, 0.01f, this, tr("OSC B Spectral Snap"))
	, m_oscBSpecFormant(0.0f, -24.0f, 24.0f, 0.1f, this, tr("OSC B Spectral Formant"))
	, m_oscBSpecInharm(0.0f, -1.0f, 1.0f, 0.01f, this, tr("OSC B Spectral Inharm"))
	, m_oscBSpecTilt(0.0f, -1.0f, 1.0f, 0.01f, this, tr("OSC B Spectral Tilt"))
	, m_oscBSpecDropout(-1.0f, -1.0f, 0.92f, 0.01f, this, tr("OSC B Spectral Dropout"))
	, m_oscBSpecPartials(0, 0, 32, this, tr("OSC B Spectral Partials"))
	, m_oscBSpecPhase(-1, -1, 2, this, tr("OSC B Spectral Phase Mode"))
	, m_oscBSpecStereo(-1, -1, 3, this, tr("OSC B Spectral Stereo Mode"))
	, m_subLevel(0.20f, 0.0f, 1.0f, 0.005f, this, tr("Sub Level"))
	, m_subOctave(-1, -2, -1, this, tr("Sub Octave"))
	, m_subBypassFilter(false, this, tr("Sub Direct Out"))
	, m_noiseLevel(0.0f, 0.0f, 1.0f, 0.005f, this, tr("Noise Level"))
	, m_noiseMode(0, 0, 3, this, tr("Noise Mode"))
	, m_noiseBypassFilter(false, this, tr("Noise Bypass Filter"))
	, m_morphX(0.5f, 0.0f, 1.0f, 0.005f, this, tr("Morph X"))
	, m_morphY(0.5f, 0.0f, 1.0f, 0.005f, this, tr("Morph Y"))
	, m_morphMode(0, 0, 2, this, tr("Morph Mode"))
	, m_wseqEnabled(false, this, tr("Wave Seq On"))
	, m_wseqCurveMode(false, this, tr("Wave Seq Curve Mode"))
	, m_wseqSteps(8, 2, kSeqSteps, this, tr("Wave Seq Steps"))
	, m_wseqRate(3, 0, 6, this, tr("Wave Seq Rate"))
	, m_wseqGlide(0.25f, 0.0f, 1.0f, 0.005f, this, tr("Wave Seq Glide"))
	, m_wseqTarget(0, 0, 3, this, tr("Wave Seq Target"))
	, m_filterMode(1, 0, 8, this, tr("Filter Mode"))
	, m_filterCutoff(6500.0f, 20.0f, 20000.0f, 1.0f, this, tr("Filter Cutoff"))
	, m_filterRes(0.22f, 0.0f, 0.95f, 0.005f, this, tr("Filter Resonance"))
	, m_filterDrive(0.0f, 0.0f, 18.0f, 0.1f, this, tr("Filter Drive"))
	, m_filterDriveMode(0, 0, 2, this, tr("Filter Drive Type"))
	, m_filterDrivePost(false, this, tr("Filter Drive Post"))
	, m_filterKeytrack(0.35f, 0.0f, 1.0f, 0.01f, this, tr("Filter Keytrack"))
	, m_filterEnvAmt(0.30f, -1.0f, 1.0f, 0.01f, this, tr("Filter Env Depth"))
	, m_ampAttack(0.008f, 0.001f, 4.0f, 0.001f, this, tr("Amp Attack"))
	, m_ampDecay(0.35f, 0.005f, 6.0f, 0.005f, this, tr("Amp Decay"))
	, m_ampSustain(0.78f, 0.0f, 1.0f, 0.005f, this, tr("Amp Sustain"))
	, m_ampRelease(0.28f, 0.005f, 8.0f, 0.005f, this, tr("Amp Release"))
	, m_ampCurve(0.0f, -1.0f, 1.0f, 0.01f, this, tr("Amp Curve"))
	, m_modAttack(0.005f, 0.001f, 4.0f, 0.001f, this, tr("Mod Attack"))
	, m_modDecay(0.45f, 0.005f, 6.0f, 0.005f, this, tr("Mod Decay"))
	, m_modSustain(0.25f, 0.0f, 1.0f, 0.005f, this, tr("Mod Sustain"))
	, m_modRelease(0.30f, 0.005f, 8.0f, 0.005f, this, tr("Mod Release"))
	, m_modCurve(0.0f, -1.0f, 1.0f, 0.01f, this, tr("Mod Curve"))
	, m_modToPosA(0.0f, -1.0f, 1.0f, 0.01f, this, tr("Mod Env to Pos A"))
	, m_env3Attack(0.002f, 0.001f, 4.0f, 0.001f, this, tr("Env 3 Attack"))
	, m_env3Decay(0.18f, 0.005f, 6.0f, 0.005f, this, tr("Env 3 Decay"))
	, m_env3Sustain(0.0f, 0.0f, 1.0f, 0.005f, this, tr("Env 3 Sustain"))
	, m_env3Release(0.15f, 0.005f, 8.0f, 0.005f, this, tr("Env 3 Release"))
	, m_env3Curve(0.35f, -1.0f, 1.0f, 0.01f, this, tr("Env 3 Curve"))
	, m_voiceMode(0, 0, 2, this, tr("Voice Mode"))
	, m_glideMs(0.0f, 0.0f, 1000.0f, 1.0f, this, tr("Glide Time"))
	, m_glideAlways(false, this, tr("Glide Always"))
	, m_pitchBendRange(2, 1, 24, this, tr("Pitch Bend Range"))
	, m_tuningMode(0, 0, kBuiltinTuningCount, this, tr("Microtuning Scale"))
	, m_tuningRoot(0, 0, 11, this, tr("Microtuning Root"))
	, m_masterGain(0.0f, -24.0f, 12.0f, 0.1f, this, tr("Master Gain"))
{
	m_filterCutoff.setScaleLogarithmic(true);
	m_ampAttack.setScaleLogarithmic(true);
	m_ampDecay.setScaleLogarithmic(true);
	m_ampRelease.setScaleLogarithmic(true);
	m_modAttack.setScaleLogarithmic(true);
	m_modDecay.setScaleLogarithmic(true);
	m_modRelease.setScaleLogarithmic(true);
	m_env3Attack.setScaleLogarithmic(true);
	m_env3Decay.setScaleLogarithmic(true);
	m_env3Release.setScaleLogarithmic(true);
	m_glideMs.setScaleLogarithmic(true);

	// Default harmonic editor profiles (warm saw for A, hollow odd-harmonic for B)
	for (int h = 0; h < kHarmonics; ++h)
	{
		m_harmonicsA[static_cast<size_t>(h)] = 1.0f / static_cast<float>(h + 1);
		m_harmonicsB[static_cast<size_t>(h)] = ((h % 2) == 0) ? (1.0f / static_cast<float>(h + 1)) : 0.0f;
	}

	// Portable symbolic objectNames for ModulatorRack .xpf preset binding
	m_oscAEngine.setObjectName(QStringLiteral("osc_a_engine"));
	m_oscAGranMode.setObjectName(QStringLiteral("osc_a_gran_mode"));
	m_oscASamplerMode.setObjectName(QStringLiteral("osc_a_smp_mode"));
	m_oscABank.setObjectName(QStringLiteral("osc_a_bank"));
	m_oscAPos.setObjectName(QStringLiteral("osc_a_pos"));
	m_oscAWarpMode.setObjectName(QStringLiteral("osc_a_warp_mode"));
	m_oscAWarpAmt.setObjectName(QStringLiteral("osc_a_warp"));
	m_oscAOctave.setObjectName(QStringLiteral("osc_a_oct"));
	m_oscASemi.setObjectName(QStringLiteral("osc_a_semi"));
	m_oscAUnison.setObjectName(QStringLiteral("osc_a_unison"));
	m_oscADetune.setObjectName(QStringLiteral("osc_a_detune"));
	m_oscASpread.setObjectName(QStringLiteral("osc_a_spread"));
	m_oscABlend.setObjectName(QStringLiteral("osc_a_blend"));
	m_oscAPhaseRand.setObjectName(QStringLiteral("osc_a_phase_rand"));
	m_oscABypassFilter.setObjectName(QStringLiteral("osc_a_bypass_flt"));
	m_oscALevel.setObjectName(QStringLiteral("osc_a_level"));
	m_oscASampleStart.setObjectName(QStringLiteral("osc_a_smp_start"));
	m_oscASampleEnd.setObjectName(QStringLiteral("osc_a_smp_end"));
	m_oscASampleGainDb.setObjectName(QStringLiteral("osc_a_smp_gain"));
	m_oscASamplePitch.setObjectName(QStringLiteral("osc_a_smp_pitch"));
	m_oscAGrainEdge.setObjectName(QStringLiteral("osc_a_gran_edge"));
	m_oscASpecSnap.setObjectName(QStringLiteral("osc_a_spec_snap"));
	m_oscASpecFormant.setObjectName(QStringLiteral("osc_a_spec_formant"));
	m_oscASpecInharm.setObjectName(QStringLiteral("osc_a_spec_inharm"));
	m_oscASpecTilt.setObjectName(QStringLiteral("osc_a_spec_tilt"));
	m_oscASpecDropout.setObjectName(QStringLiteral("osc_a_spec_dropout"));
	m_oscASpecPartials.setObjectName(QStringLiteral("osc_a_spec_partials"));
	m_oscASpecPhase.setObjectName(QStringLiteral("osc_a_spec_phase"));
	m_oscASpecStereo.setObjectName(QStringLiteral("osc_a_spec_stereo"));
	m_oscBEngine.setObjectName(QStringLiteral("osc_b_engine"));
	m_oscBGranMode.setObjectName(QStringLiteral("osc_b_gran_mode"));
	m_oscBSamplerMode.setObjectName(QStringLiteral("osc_b_smp_mode"));
	m_oscBBank.setObjectName(QStringLiteral("osc_b_bank"));
	m_oscBPos.setObjectName(QStringLiteral("osc_b_pos"));
	m_oscBWarpMode.setObjectName(QStringLiteral("osc_b_warp_mode"));
	m_oscBWarpAmt.setObjectName(QStringLiteral("osc_b_warp"));
	m_oscBOctave.setObjectName(QStringLiteral("osc_b_oct"));
	m_oscBSemi.setObjectName(QStringLiteral("osc_b_semi"));
	m_oscBUnison.setObjectName(QStringLiteral("osc_b_unison"));
	m_oscBDetune.setObjectName(QStringLiteral("osc_b_detune"));
	m_oscBSpread.setObjectName(QStringLiteral("osc_b_spread"));
	m_oscBBlend.setObjectName(QStringLiteral("osc_b_blend"));
	m_oscBPhaseRand.setObjectName(QStringLiteral("osc_b_phase_rand"));
	m_oscBBypassFilter.setObjectName(QStringLiteral("osc_b_bypass_flt"));
	m_oscBLevel.setObjectName(QStringLiteral("osc_b_level"));
	m_oscBSampleStart.setObjectName(QStringLiteral("osc_b_smp_start"));
	m_oscBSampleEnd.setObjectName(QStringLiteral("osc_b_smp_end"));
	m_oscBSampleGainDb.setObjectName(QStringLiteral("osc_b_smp_gain"));
	m_oscBSamplePitch.setObjectName(QStringLiteral("osc_b_smp_pitch"));
	m_oscBGrainEdge.setObjectName(QStringLiteral("osc_b_gran_edge"));
	m_oscBSpecSnap.setObjectName(QStringLiteral("osc_b_spec_snap"));
	m_oscBSpecFormant.setObjectName(QStringLiteral("osc_b_spec_formant"));
	m_oscBSpecInharm.setObjectName(QStringLiteral("osc_b_spec_inharm"));
	m_oscBSpecTilt.setObjectName(QStringLiteral("osc_b_spec_tilt"));
	m_oscBSpecDropout.setObjectName(QStringLiteral("osc_b_spec_dropout"));
	m_oscBSpecPartials.setObjectName(QStringLiteral("osc_b_spec_partials"));
	m_oscBSpecPhase.setObjectName(QStringLiteral("osc_b_spec_phase"));
	m_oscBSpecStereo.setObjectName(QStringLiteral("osc_b_spec_stereo"));

	m_subLevel.setObjectName(QStringLiteral("sub_level"));
	m_subOctave.setObjectName(QStringLiteral("sub_oct"));
	m_subBypassFilter.setObjectName(QStringLiteral("sub_bypass_flt"));
	m_noiseLevel.setObjectName(QStringLiteral("noise_level"));
	m_noiseMode.setObjectName(QStringLiteral("noise_mode"));
	m_noiseBypassFilter.setObjectName(QStringLiteral("noise_bypass_flt"));

	m_morphX.setObjectName(QStringLiteral("morph_x"));
	m_morphY.setObjectName(QStringLiteral("morph_y"));
	m_morphMode.setObjectName(QStringLiteral("morph_mode"));

	m_wseqEnabled.setObjectName(QStringLiteral("wseq_on"));
	m_wseqCurveMode.setObjectName(QStringLiteral("wseq_curve_mode"));
	m_wseqSteps.setObjectName(QStringLiteral("wseq_steps"));
	m_wseqRate.setObjectName(QStringLiteral("wseq_rate"));
	m_wseqGlide.setObjectName(QStringLiteral("wseq_glide"));
	m_wseqTarget.setObjectName(QStringLiteral("wseq_target"));

	m_filterMode.setObjectName(QStringLiteral("filter_mode"));
	m_filterCutoff.setObjectName(QStringLiteral("filter_cutoff"));
	m_filterRes.setObjectName(QStringLiteral("filter_res"));
	m_filterDrive.setObjectName(QStringLiteral("filter_drive"));
	m_filterDriveMode.setObjectName(QStringLiteral("filter_drive_mode"));
	m_filterDrivePost.setObjectName(QStringLiteral("filter_drive_post"));
	m_filterKeytrack.setObjectName(QStringLiteral("filter_keytrack"));
	m_filterEnvAmt.setObjectName(QStringLiteral("filter_env_amt"));

	m_ampAttack.setObjectName(QStringLiteral("amp_attack"));
	m_ampDecay.setObjectName(QStringLiteral("amp_decay"));
	m_ampSustain.setObjectName(QStringLiteral("amp_sustain"));
	m_ampRelease.setObjectName(QStringLiteral("amp_release"));
	m_ampCurve.setObjectName(QStringLiteral("amp_curve"));

	m_modAttack.setObjectName(QStringLiteral("mod_attack"));
	m_modDecay.setObjectName(QStringLiteral("mod_decay"));
	m_modSustain.setObjectName(QStringLiteral("mod_sustain"));
	m_modRelease.setObjectName(QStringLiteral("mod_release"));
	m_modCurve.setObjectName(QStringLiteral("mod_curve"));
	m_modToPosA.setObjectName(QStringLiteral("mod_to_pos_a"));

	m_env3Attack.setObjectName(QStringLiteral("env3_attack"));
	m_env3Decay.setObjectName(QStringLiteral("env3_decay"));
	m_env3Sustain.setObjectName(QStringLiteral("env3_sustain"));
	m_env3Release.setObjectName(QStringLiteral("env3_release"));
	m_env3Curve.setObjectName(QStringLiteral("env3_curve"));

	m_voiceMode.setObjectName(QStringLiteral("voice_mode"));
	m_glideMs.setObjectName(QStringLiteral("glide_ms"));
	m_glideAlways.setObjectName(QStringLiteral("glide_always"));
	m_pitchBendRange.setObjectName(QStringLiteral("pitch_bend_range"));
	m_tuningMode.setObjectName(QStringLiteral("tuning_mode"));
	m_tuningRoot.setObjectName(QStringLiteral("tuning_root"));
	m_masterGain.setObjectName(QStringLiteral("master_gain"));

	static constexpr float kDefaultWave[kSeqSteps] = {0.10f, 0.35f, 0.72f, 0.45f, 0.92f, 0.62f, 0.28f, 0.80f};
	static constexpr float kDefaultPitch[kSeqSteps] = {0.0f, 0.0f, 7.0f, 0.0f, 12.0f, 7.0f, 0.0f, 5.0f};
	for (int s = 0; s < kSeqSteps; ++s)
	{
		m_wseqWave[static_cast<size_t>(s)] = std::make_unique<FloatModel>(
			kDefaultWave[s], 0.0f, 1.0f, 0.01f, this, tr("Wave Seq Step %1 Pos").arg(s + 1));
		m_wseqWave[static_cast<size_t>(s)]->setObjectName(QStringLiteral("wseq_wave_%1").arg(s));

		m_wseqPitch[static_cast<size_t>(s)] = std::make_unique<FloatModel>(
			kDefaultPitch[s], -12.0f, 12.0f, 1.0f, this, tr("Wave Seq Step %1 Pitch").arg(s + 1));
		m_wseqPitch[static_cast<size_t>(s)]->setObjectName(QStringLiteral("wseq_pitch_%1").arg(s));
	}

	for (int l = 0; l < 2; ++l)
	{
		const int n = l + 1;
		m_lfoShape[static_cast<size_t>(l)] = std::make_unique<IntModel>(0, 0, 5, this, tr("LFO %1 Shape").arg(n));
		m_lfoShape[static_cast<size_t>(l)]->setObjectName(QStringLiteral("lfo%1_shape").arg(n));

		m_lfoSync[static_cast<size_t>(l)] = std::make_unique<BoolModel>(true, this, tr("LFO %1 Sync").arg(n));
		m_lfoSync[static_cast<size_t>(l)]->setObjectName(QStringLiteral("lfo%1_sync").arg(n));

		m_lfoRateHz[static_cast<size_t>(l)] = std::make_unique<FloatModel>(
			(l == 0) ? 2.5f : 0.6f, 0.05f, 30.0f, 0.05f, this, tr("LFO %1 Rate Hz").arg(n));
		m_lfoRateHz[static_cast<size_t>(l)]->setScaleLogarithmic(true);
		m_lfoRateHz[static_cast<size_t>(l)]->setObjectName(QStringLiteral("lfo%1_rate_hz").arg(n));

		m_lfoRateSync[static_cast<size_t>(l)] = std::make_unique<IntModel>(
			(l == 0) ? 4 : 1, 0, 8, this, tr("LFO %1 Rate Sync").arg(n));
		m_lfoRateSync[static_cast<size_t>(l)]->setObjectName(QStringLiteral("lfo%1_rate_sync").arg(n));

		m_lfoRetrig[static_cast<size_t>(l)] = std::make_unique<BoolModel>(
			(l == 0), this, tr("LFO %1 Retrig").arg(n));
		m_lfoRetrig[static_cast<size_t>(l)]->setObjectName(QStringLiteral("lfo%1_retrig").arg(n));
	}

	for (int m = 0; m < kModSlots; ++m)
	{
		m_modSrc[static_cast<size_t>(m)] = std::make_unique<IntModel>(0, 0, 15, this, tr("Mod %1 Source").arg(m + 1));
		m_modSrc[static_cast<size_t>(m)]->setObjectName(QStringLiteral("mod_src_%1").arg(m));

		m_modDst[static_cast<size_t>(m)] = std::make_unique<IntModel>(0, 0, 19, this, tr("Mod %1 Dest").arg(m + 1));
		m_modDst[static_cast<size_t>(m)]->setObjectName(QStringLiteral("mod_dst_%1").arg(m));

		m_modAmt[static_cast<size_t>(m)] = std::make_unique<FloatModel>(0.0f, -1.0f, 1.0f, 0.01f, this, tr("Mod %1 Amount").arg(m + 1));
		m_modAmt[static_cast<size_t>(m)]->setObjectName(QStringLiteral("mod_amt_%1").arg(m));
	}

	for (int k = 0; k < kMacroCount; ++k)
	{
		m_macroNames[static_cast<size_t>(k)] = QStringLiteral("MACRO %1").arg(k + 1);
		m_macros[static_cast<size_t>(k)] = std::make_unique<FloatModel>(
			0.0f, 0.0f, 1.0f, 0.005f, this, tr("Macro %1").arg(k + 1));
		m_macros[static_cast<size_t>(k)]->setObjectName(QStringLiteral("macro_%1").arg(k));
	}

	connect(&m_oscAEngine, &IntModel::dataChanged, this, [this]() { emit wavetableChanged(0); });
	connect(&m_oscBEngine, &IntModel::dataChanged, this, [this]() { emit wavetableChanged(1); });
	connect(&m_oscABank, &IntModel::dataChanged, this, [this]() { refreshBankPointer(0); });
	connect(&m_oscBBank, &IntModel::dataChanged, this, [this]() { refreshBankPointer(1); });
	connect(&m_tuningMode, &IntModel::dataChanged, this, [this]() { refreshTuningTable(); });
	connect(&m_tuningRoot, &IntModel::dataChanged, this, [this]() { refreshTuningTable(); });

	connect(&m_oscASampleStart, &FloatModel::dataChanged, this, [this]() {
		if (m_oscASampleStart.value() > m_oscASampleEnd.value() - 0.01f)
		{
			m_oscASampleEnd.setValue(std::clamp(m_oscASampleStart.value() + 0.01f, 0.01f, 1.0f));
		}
		emit wavetableChanged(0);
	});
	connect(&m_oscASampleEnd, &FloatModel::dataChanged, this, [this]() {
		if (m_oscASampleEnd.value() < m_oscASampleStart.value() + 0.01f)
		{
			m_oscASampleStart.setValue(std::clamp(m_oscASampleEnd.value() - 0.01f, 0.0f, 0.99f));
		}
		emit wavetableChanged(0);
	});
	connect(&m_oscASampleGainDb, &FloatModel::dataChanged, this, [this]() { emit wavetableChanged(0); });
	connect(&m_oscASamplePitch, &FloatModel::dataChanged, this, [this]() { emit wavetableChanged(0); });
	connect(&m_oscAGrainEdge, &FloatModel::dataChanged, this, [this]() { emit wavetableChanged(0); });

	connect(&m_oscBSampleStart, &FloatModel::dataChanged, this, [this]() {
		if (m_oscBSampleStart.value() > m_oscBSampleEnd.value() - 0.01f)
		{
			m_oscBSampleEnd.setValue(std::clamp(m_oscBSampleStart.value() + 0.01f, 0.01f, 1.0f));
		}
		emit wavetableChanged(1);
	});
	connect(&m_oscBSampleEnd, &FloatModel::dataChanged, this, [this]() {
		if (m_oscBSampleEnd.value() < m_oscBSampleStart.value() + 0.01f)
		{
			m_oscBSampleStart.setValue(std::clamp(m_oscBSampleEnd.value() - 0.01f, 0.0f, 0.99f));
		}
		emit wavetableChanged(1);
	});
	connect(&m_oscBSampleGainDb, &FloatModel::dataChanged, this, [this]() { emit wavetableChanged(1); });
	connect(&m_oscBSamplePitch, &FloatModel::dataChanged, this, [this]() { emit wavetableChanged(1); });
	connect(&m_oscBGrainEdge, &FloatModel::dataChanged, this, [this]() { emit wavetableChanged(1); });

	for (size_t i = 0; i < kQueueCap; ++i)
	{
		m_eventQueue[i].seq.store(i, std::memory_order_relaxed);
	}

	m_granularA = defaultGranularSample();
	m_granularB = defaultGranularSample();
	m_activeGranularA.store(m_granularA.get(), std::memory_order_release);
	m_activeGranularB.store(m_granularB.get(), std::memory_order_release);

	m_seqCurve = std::make_shared<WaveForgeSeqCurve>(WaveForgeSeqCurve::defaultCurve());
	m_activeSeqCurve.store(m_seqCurve.get(), std::memory_order_release);

	refreshBankPointer(0);
	refreshBankPointer(1);
	refreshTuningTable();

	if (instrumentTrack && Engine::audioEngine())
	{
		auto* iph = new InstrumentPlayHandle(this, instrumentTrack);
		Engine::audioEngine()->addPlayHandle(iph);
	}
}

WaveForgeInstrument::~WaveForgeInstrument()
{
	if (instrumentTrack() && Engine::audioEngine())
	{
		Engine::audioEngine()->removePlayHandlesOfTypes(
			instrumentTrack(),
			PlayHandle::Type::NotePlayHandle | PlayHandle::Type::InstrumentPlayHandle);
	}
}

FloatModel& WaveForgeInstrument::wseqWaveModel(int step)
{
	return *m_wseqWave[static_cast<size_t>(std::clamp(step, 0, kSeqSteps - 1))];
}

FloatModel& WaveForgeInstrument::wseqPitchModel(int step)
{
	return *m_wseqPitch[static_cast<size_t>(std::clamp(step, 0, kSeqSteps - 1))];
}

IntModel& WaveForgeInstrument::lfoShapeModel(int idx)
{
	return *m_lfoShape[static_cast<size_t>(std::clamp(idx, 0, 1))];
}

BoolModel& WaveForgeInstrument::lfoSyncModel(int idx)
{
	return *m_lfoSync[static_cast<size_t>(std::clamp(idx, 0, 1))];
}

FloatModel& WaveForgeInstrument::lfoRateHzModel(int idx)
{
	return *m_lfoRateHz[static_cast<size_t>(std::clamp(idx, 0, 1))];
}

IntModel& WaveForgeInstrument::lfoRateSyncModel(int idx)
{
	return *m_lfoRateSync[static_cast<size_t>(std::clamp(idx, 0, 1))];
}

BoolModel& WaveForgeInstrument::lfoRetrigModel(int idx)
{
	return *m_lfoRetrig[static_cast<size_t>(std::clamp(idx, 0, 1))];
}

IntModel& WaveForgeInstrument::modSrcModel(int slot)
{
	return *m_modSrc[static_cast<size_t>(std::clamp(slot, 0, kModSlots - 1))];
}

IntModel& WaveForgeInstrument::modDstModel(int slot)
{
	return *m_modDst[static_cast<size_t>(std::clamp(slot, 0, kModSlots - 1))];
}

FloatModel& WaveForgeInstrument::modAmtModel(int slot)
{
	return *m_modAmt[static_cast<size_t>(std::clamp(slot, 0, kModSlots - 1))];
}

FloatModel& WaveForgeInstrument::macroModel(int idx)
{
	return *m_macros[static_cast<size_t>(std::clamp(idx, 0, kMacroCount - 1))];
}

QString WaveForgeInstrument::macroName(int idx) const
{
	return m_macroNames[static_cast<size_t>(std::clamp(idx, 0, kMacroCount - 1))];
}

void WaveForgeInstrument::setMacroName(int idx, const QString& name)
{
	const int i = std::clamp(idx, 0, kMacroCount - 1);
	const QString trimmed = name.trimmed().left(12);
	m_macroNames[static_cast<size_t>(i)] = trimmed.isEmpty()
		? QStringLiteral("MACRO %1").arg(i + 1)
		: trimmed;
	m_macros[static_cast<size_t>(i)]->setDisplayName(m_macroNames[static_cast<size_t>(i)]);
	emit macroNamesChanged();
}

void WaveForgeInstrument::reclaimRetiredResources()
{
	const uint64_t curEpoch = m_rtRenderEpoch.load(std::memory_order_acquire);
	QMutexLocker lock(&m_retainMutex);
	auto prune = [curEpoch](auto& vec)
	{
		vec.erase(
			std::remove_if(vec.begin(), vec.end(),
				[curEpoch](const auto& item) { return curEpoch >= item.retireAfterEpoch; }),
			vec.end());
	};
	prune(m_retiredBanks);
	prune(m_retiredGranulars);
	prune(m_retiredTransients);
	prune(m_retiredTunings);
	prune(m_retiredSeqCurves);
}

WaveForgeSeqCurve WaveForgeInstrument::seqCurve() const
{
	if (const auto* cur = m_activeSeqCurve.load(std::memory_order_acquire))
	{
		return *cur;
	}
	return WaveForgeSeqCurve::defaultCurve();
}

void WaveForgeInstrument::setSeqCurve(const WaveForgeSeqCurve& curve)
{
	auto next = std::make_shared<WaveForgeSeqCurve>(curve);
	next->sanitize();
	const WaveForgeSeqCurve* rawPtr = next.get();
	auto oldCurve = std::move(m_seqCurve);
	m_seqCurve = std::move(next);
	m_activeSeqCurve.store(rawPtr, std::memory_order_release);
	if (oldCurve)
	{
		const uint64_t safeEpoch = m_rtRenderEpoch.load(std::memory_order_acquire) + 2u;
		QMutexLocker lock(&m_retainMutex);
		m_retiredSeqCurves.push_back(RetiredItem<WaveForgeSeqCurve>{std::move(oldCurve), safeEpoch});
	}
	reclaimRetiredResources();
	emit seqCurveChanged();
}

void WaveForgeInstrument::applySeqCurvePreset(int presetIdx)
{
	setSeqCurve(WaveForgeSeqCurve::makePreset(presetIdx));
}

void WaveForgeInstrument::convertSeqBarsToCurve()
{
	const int steps = std::clamp(m_wseqSteps.value(), 2, kSeqSteps);
	std::array<float, kSeqSteps> bars{};
	for (int s = 0; s < steps; ++s)
	{
		bars[static_cast<size_t>(s)] = m_wseqWave[static_cast<size_t>(s)]->value();
	}
	setSeqCurve(WaveForgeSeqCurve::fromBars(bars.data(), steps));
	m_wseqCurveMode.setValue(true);
}

void WaveForgeInstrument::refreshTuningTable()
{
	auto tbl = std::make_shared<WaveForgeTuningTable>();
	const int mode = std::clamp(m_tuningMode.value(), 0, kBuiltinTuningCount);
	const int root = std::clamp(m_tuningRoot.value(), 0, 11);
	if (mode == kBuiltinTuningCount && !m_customSclText.isEmpty())
	{
		std::string desc;
		if (!WaveForgeTuningBuilder::parseScl(m_customSclText.toStdString(), root, *tbl, &desc))
		{
			WaveForgeTuningBuilder::fillEqualTemperament(*tbl);
		}
	}
	else
	{
		WaveForgeTuningBuilder::buildBuiltin(mode, root, *tbl);
	}
	const WaveForgeTuningTable* rawPtr = tbl.get();
	auto oldTbl = std::move(m_currentTuning);
	m_currentTuning = std::move(tbl);
	m_activeTuning.store(rawPtr, std::memory_order_release);
	if (oldTbl)
	{
		const uint64_t safeEpoch = m_rtRenderEpoch.load(std::memory_order_acquire) + 2u;
		QMutexLocker lock(&m_retainMutex);
		m_retiredTunings.push_back(RetiredItem<WaveForgeTuningTable>{std::move(oldTbl), safeEpoch});
	}
	reclaimRetiredResources();
	emit tuningChanged();
}

bool WaveForgeInstrument::loadScalaText(const QString& sclText, const QString& label)
{
	if (sclText.trimmed().isEmpty()) { return false; }
	auto tbl = std::make_shared<WaveForgeTuningTable>();
	const int root = std::clamp(m_tuningRoot.value(), 0, 11);
	std::string desc;
	if (!WaveForgeTuningBuilder::parseScl(sclText.toStdString(), root, *tbl, &desc))
	{
		return false;
	}
	m_customSclText = sclText;
	m_customSclDesc = QString::fromStdString(desc).trimmed();
	m_customSclName = !label.trimmed().isEmpty()
		? label.trimmed()
		: (!m_customSclDesc.isEmpty() ? m_customSclDesc.left(24) : tr("Custom .scl"));

	const WaveForgeTuningTable* rawPtr = tbl.get();
	auto oldTbl = std::move(m_currentTuning);
	m_currentTuning = std::move(tbl);
	m_activeTuning.store(rawPtr, std::memory_order_release);
	if (oldTbl)
	{
		const uint64_t safeEpoch = m_rtRenderEpoch.load(std::memory_order_acquire) + 2u;
		QMutexLocker lock(&m_retainMutex);
		m_retiredTunings.push_back(RetiredItem<WaveForgeTuningTable>{std::move(oldTbl), safeEpoch});
	}
	reclaimRetiredResources();
	if (m_tuningMode.value() != kBuiltinTuningCount)
	{
		m_tuningMode.setValue(kBuiltinTuningCount);
	}
	else
	{
		emit tuningChanged();
	}
	return true;
}

bool WaveForgeInstrument::loadScalaFile(const QString& filePath)
{
	if (filePath.isEmpty()) { return false; }
	const QString absPath = PathUtil::toAbsolute(filePath);
	QFile f(absPath);
	if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) { return false; }
	const QString text = QString::fromUtf8(f.readAll());
	return loadScalaText(text, QFileInfo(absPath).completeBaseName());
}

void WaveForgeInstrument::refreshBankPointer(int oscSlot)
{
	const auto& banks = factoryBanks();
	const int idx = (oscSlot == 0) ? m_oscABank.value() : m_oscBBank.value();
	const WaveForgeWavetableBank* ptr = &banks[0];
	if (idx == kFactoryBankCount)
	{
		auto& custom = (oscSlot == 0) ? m_customBankA : m_customBankB;
		if (custom) { ptr = custom.get(); }
	}
	else
	{
		ptr = &banks[static_cast<size_t>(std::clamp(idx, 0, kFactoryBankCount - 1))];
	}
	if (oscSlot == 0) { m_activeBankA.store(ptr, std::memory_order_release); }
	else { m_activeBankB.store(ptr, std::memory_order_release); }
	emit wavetableChanged(oscSlot);
}

void WaveForgeInstrument::selectFactoryBank(int oscSlot, int bankIndex)
{
	const int clamped = std::clamp(bankIndex, 0, kFactoryBankCount - 1);
	std::shared_ptr<WaveForgeWavetableBank> oldBank;
	if (oscSlot == 0)
	{
		m_hasCustomHarmonicsA = false;
		m_customPathA.clear();
		m_customLabelA.clear();
		m_oscABank.setValue(clamped);
		refreshBankPointer(0);
		oldBank = std::move(m_customBankA);
	}
	else
	{
		m_hasCustomHarmonicsB = false;
		m_customPathB.clear();
		m_customLabelB.clear();
		m_oscBBank.setValue(clamped);
		refreshBankPointer(1);
		oldBank = std::move(m_customBankB);
	}
	if (oldBank)
	{
		const uint64_t safeEpoch = m_rtRenderEpoch.load(std::memory_order_acquire) + 2u;
		QMutexLocker lock(&m_retainMutex);
		m_retiredBanks.push_back(RetiredItem<WaveForgeWavetableBank>{std::move(oldBank), safeEpoch});
	}
	reclaimRetiredResources();
}

void WaveForgeInstrument::applyCustomBank(
	int oscSlot, std::shared_ptr<WaveForgeWavetableBank> bank, const QString& label, const QString& storedPath)
{
	if (!bank) { return; }
	const WaveForgeWavetableBank* rawPtr = bank.get();
	std::shared_ptr<WaveForgeWavetableBank> oldBank;
	if (oscSlot == 0)
	{
		oldBank = std::move(m_customBankA);
		m_customBankA = std::move(bank);
		m_customLabelA = label;
		m_customPathA = storedPath;
		m_activeBankA.store(rawPtr, std::memory_order_release);
		m_oscABank.setValue(kFactoryBankCount);
	}
	else
	{
		oldBank = std::move(m_customBankB);
		m_customBankB = std::move(bank);
		m_customLabelB = label;
		m_customPathB = storedPath;
		m_activeBankB.store(rawPtr, std::memory_order_release);
		m_oscBBank.setValue(kFactoryBankCount);
	}
	if (oldBank)
	{
		const uint64_t safeEpoch = m_rtRenderEpoch.load(std::memory_order_acquire) + 2u;
		QMutexLocker lock(&m_retainMutex);
		m_retiredBanks.push_back(RetiredItem<WaveForgeWavetableBank>{std::move(oldBank), safeEpoch});
	}
	reclaimRetiredResources();
	emit wavetableChanged(oscSlot);
}

bool WaveForgeInstrument::loadWavetableFile(int oscSlot, const QString& filePath)
{
	if (filePath.isEmpty()) { return false; }
	const QString absPath = PathUtil::toAbsolute(filePath);
	if (!QFileInfo::exists(absPath)) { return false; }

	auto decoded = SampleBuffer::fromFile(filePath);
	if (!decoded || decoded->empty()) { return false; }

	const size_t nFrames = static_cast<size_t>(decoded->size());
	std::vector<float> mono(nFrames);
	const SampleFrame* frames = decoded->data();
	for (size_t i = 0; i < nFrames; ++i)
	{
		mono[i] = 0.5f * (frames[i][0] + frames[i][1]);
	}

	auto bank = std::make_shared<WaveForgeWavetableBank>();
	const double sr = (decoded->sampleRate() > 0) ? static_cast<double>(decoded->sampleRate()) : 44100.0;
	if (!WaveForgeTableBuilder::buildBankFromAudio(mono.data(), mono.size(), sr, *bank))
	{
		return false;
	}

	if (oscSlot == 0) { m_hasCustomHarmonicsA = false; }
	else { m_hasCustomHarmonicsB = false; }

	const QString label = QFileInfo(absPath).completeBaseName();
	const QString stored = PathUtil::toShortestRelative(filePath);
	applyCustomBank(oscSlot, std::move(bank), label, stored);
	return true;
}

void WaveForgeInstrument::publishGranularSample(
	int oscSlot, std::shared_ptr<WaveForgeGranularSample> sample, const QString& label, const QString& storedPath)
{
	if (!sample) { return; }
	if (m_dsp.isPreviewPlaying() && m_dsp.previewOscSlot() == oscSlot)
	{
		m_dsp.stopPreview();
	}
	const WaveForgeGranularSample* rawPtr = sample.get();
	std::shared_ptr<WaveForgeGranularSample> oldSample;
	if (oscSlot == 0)
	{
		oldSample = std::move(m_granularA);
		m_granularA = std::move(sample);
		m_granLabelA = label;
		m_granPathA = storedPath;
		m_activeGranularA.store(rawPtr, std::memory_order_release);
		m_oscASampleStart.setValue(0.0f);
		m_oscASampleEnd.setValue(1.0f);
		m_oscASampleGainDb.setValue(0.0f);
		m_oscASamplePitch.setValue(0.0f);
	}
	else
	{
		oldSample = std::move(m_granularB);
		m_granularB = std::move(sample);
		m_granLabelB = label;
		m_granPathB = storedPath;
		m_activeGranularB.store(rawPtr, std::memory_order_release);
		m_oscBSampleStart.setValue(0.0f);
		m_oscBSampleEnd.setValue(1.0f);
		m_oscBSampleGainDb.setValue(0.0f);
		m_oscBSamplePitch.setValue(0.0f);
	}
	if (oldSample)
	{
		const uint64_t safeEpoch = m_rtRenderEpoch.load(std::memory_order_acquire) + 2u;
		QMutexLocker lock(&m_retainMutex);
		m_retiredGranulars.push_back(RetiredItem<WaveForgeGranularSample>{std::move(oldSample), safeEpoch});
	}
	reclaimRetiredResources();
	emit wavetableChanged(oscSlot);
}

bool WaveForgeInstrument::loadGranularFile(int oscSlot, const QString& filePath)
{
	if (filePath.isEmpty()) { return false; }
	QString absPath = PathUtil::toAbsolute(filePath);
	const bool isFactoryPrefix = filePath.startsWith(QStringLiteral("factorysample:"));
	if (!QFileInfo::exists(absPath) && isFactoryPrefix)
	{
		const QString rel = filePath.mid(QStringLiteral("factorysample:").size());
		QStringList candidates;
		if (auto* cfg = ConfigManager::inst())
		{
			candidates << QDir(cfg->factorySamplesDir()).filePath(rel);
		}
		candidates << QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("../data/samples/") + rel);
		candidates << QDir::current().filePath(QStringLiteral("data/samples/") + rel);
		for (const QString& cand : candidates)
		{
			if (QFileInfo::exists(cand))
			{
				absPath = QFileInfo(cand).absoluteFilePath();
				break;
			}
		}
	}
	if (!QFileInfo::exists(absPath)) { return false; }

	auto decoded = SampleBuffer::fromFile(absPath);
	if (!decoded || decoded->empty()) { return false; }

	const size_t nFrames = std::min<size_t>(static_cast<size_t>(decoded->size()),
		static_cast<size_t>(WaveForgeGranularSample::kMaxFrames));
	auto sample = std::make_shared<WaveForgeGranularSample>();
	sample->sampleRate = (decoded->sampleRate() > 0) ? static_cast<double>(decoded->sampleRate()) : 44100.0;
	sample->frames.resize(nFrames);

	const SampleFrame* src = decoded->data();
	float peak = 0.0f;
	for (size_t i = 0; i < nFrames; ++i)
	{
		const float l = std::isfinite(src[i][0]) ? src[i][0] : 0.0f;
		const float r = std::isfinite(src[i][1]) ? src[i][1] : 0.0f;
		sample->frames[i] = SampleFrame(l, r);
		peak = std::max(peak, std::max(std::abs(l), std::abs(r)));
	}
	if (peak > 1.0f)
	{
		const float inv = 0.96f / peak;
		for (auto& f : sample->frames)
		{
			f[0] *= inv;
			f[1] *= inv;
		}
		peak = 0.96f;
	}
	sample->samplerGain = (peak > 1e-4f && peak < 0.65f)
		? std::min(5.0f, 0.88f / peak)
		: 1.0f;
	const QString parentDir = QFileInfo(absPath).dir().dirName();
	const bool isUnpitchedLoopDir =
		parentDir.compare(QStringLiteral("beats"), Qt::CaseInsensitive) == 0
		|| parentDir.compare(QStringLiteral("drums"), Qt::CaseInsensitive) == 0
		|| parentDir.compare(QStringLiteral("latin"), Qt::CaseInsensitive) == 0;
	sample->rootFreqHz = isUnpitchedLoopDir
		? 261.6256f
		: WaveForgeTableBuilder::estimateGranularRootFreq(sample->frames, sample->sampleRate);
	sample->rebuildOverview();
	WaveForgeTableBuilder::buildSpectralFrames(*sample);

	const QString label = QFileInfo(absPath).completeBaseName();
	const QString stored = isFactoryPrefix ? filePath : PathUtil::toShortestRelative(filePath);
	IntModel& engModel = (oscSlot == 0) ? m_oscAEngine : m_oscBEngine;
	if (engModel.value() == static_cast<int>(WaveForgeOscEngine::Wavetable))
	{
		engModel.setValue(static_cast<int>(WaveForgeOscEngine::Granular));
	}
	publishGranularSample(oscSlot, std::move(sample), label, stored);
	return true;
}

bool WaveForgeInstrument::loadRandomGranularSample(int oscSlot)
{
	QStringList allPaths;
	const auto cats = bundledGranularCategories();
	for (const auto& pair : cats)
	{
		allPaths.append(pair.second);
	}
	if (allPaths.isEmpty()) { return false; }
	const int idx = QRandomGenerator::global()->bounded(static_cast<int>(allPaths.size()));
	return loadGranularFile(oscSlot, allPaths.at(idx));
}

void WaveForgeInstrument::resetGranularDefault(int oscSlot)
{
	publishGranularSample(oscSlot, defaultGranularSample(), QString(), QString());
}

float WaveForgeInstrument::computeSlicePeakDb(int oscSlot) const noexcept
{
	const WaveForgeGranularSample* s = activeGranular(oscSlot);
	if (!s || s->frames.empty()) { return -96.0f; }
	const size_t n = s->frames.size();
	const float s0 = std::clamp((oscSlot == 0) ? m_oscASampleStart.value() : m_oscBSampleStart.value(), 0.0f, 0.995f);
	const float e0 = std::clamp((oscSlot == 0) ? m_oscASampleEnd.value() : m_oscBSampleEnd.value(), s0 + 0.005f, 1.0f);
	const size_t i0 = std::min<size_t>(n - 1, static_cast<size_t>(s0 * static_cast<float>(n - 1)));
	const size_t i1 = std::min<size_t>(n - 1, std::max<size_t>(i0, static_cast<size_t>(e0 * static_cast<float>(n - 1))));
	float pk = 0.0f;
	for (size_t i = i0; i <= i1; ++i)
	{
		pk = std::max(pk, std::max(std::abs(s->frames[i][0]), std::abs(s->frames[i][1])));
	}
	const bool isSmp = ((oscSlot == 0) ? m_oscAEngine.value() : m_oscBEngine.value())
		== static_cast<int>(WaveForgeOscEngine::Sampler);
	if (isSmp && std::isfinite(s->samplerGain) && s->samplerGain > 0.0f)
	{
		pk *= std::clamp(s->samplerGain, 0.1f, 6.0f);
	}
	const float gainDb = (oscSlot == 0) ? m_oscASampleGainDb.value() : m_oscBSampleGainDb.value();
	if (pk <= 1e-6f) { return -96.0f; }
	return std::clamp(20.0f * std::log10(pk) + gainDb, -96.0f, 24.0f);
}

float WaveForgeInstrument::autoGainSampleSlice(int oscSlot)
{
	const WaveForgeGranularSample* s = activeGranular(oscSlot);
	if (!s || s->frames.empty()) { return 0.0f; }
	const size_t n = s->frames.size();
	const float s0 = std::clamp((oscSlot == 0) ? m_oscASampleStart.value() : m_oscBSampleStart.value(), 0.0f, 0.995f);
	const float e0 = std::clamp((oscSlot == 0) ? m_oscASampleEnd.value() : m_oscBSampleEnd.value(), s0 + 0.005f, 1.0f);
	const size_t i0 = std::min<size_t>(n - 1, static_cast<size_t>(s0 * static_cast<float>(n - 1)));
	const size_t i1 = std::min<size_t>(n - 1, std::max<size_t>(i0, static_cast<size_t>(e0 * static_cast<float>(n - 1))));
	float pk = 0.0f;
	for (size_t i = i0; i <= i1; ++i)
	{
		pk = std::max(pk, std::max(std::abs(s->frames[i][0]), std::abs(s->frames[i][1])));
	}
	const bool isSmp = ((oscSlot == 0) ? m_oscAEngine.value() : m_oscBEngine.value())
		== static_cast<int>(WaveForgeOscEngine::Sampler);
	if (isSmp && std::isfinite(s->samplerGain) && s->samplerGain > 0.0f)
	{
		pk *= std::clamp(s->samplerGain, 0.1f, 6.0f);
	}
	if (pk <= 1e-5f) { return 0.0f; }
	const float targetDb = std::clamp(20.0f * std::log10(0.89f / pk), -18.0f, 24.0f);
	const float roundedDb = std::round(targetDb * 10.0f) * 0.1f;
	if (oscSlot == 0) { m_oscASampleGainDb.setValue(roundedDb); }
	else { m_oscBSampleGainDb.setValue(roundedDb); }
	return roundedDb;
}

void WaveForgeInstrument::resetSampleTrim(int oscSlot)
{
	if (oscSlot == 0)
	{
		m_oscASampleStart.setValue(0.0f);
		m_oscASampleEnd.setValue(1.0f);
	}
	else
	{
		m_oscBSampleStart.setValue(0.0f);
		m_oscBSampleEnd.setValue(1.0f);
	}
}

void WaveForgeInstrument::toggleSamplePreview(int oscSlot, bool loop)
{
	const int slot = std::clamp(oscSlot, 0, 1);
	if (m_dsp.isPreviewPlaying() && m_dsp.previewOscSlot() == slot)
	{
		m_dsp.stopPreview();
	}
	else
	{
		m_dsp.startPreview(slot, loop);
	}
}

void WaveForgeInstrument::stopSamplePreview()
{
	m_dsp.stopPreview();
}

bool WaveForgeInstrument::loadTransientFile(const QString& filePath)
{
	if (filePath.isEmpty()) { return false; }
	const QString absPath = PathUtil::toAbsolute(filePath);
	if (!QFileInfo::exists(absPath)) { return false; }

	auto decoded = SampleBuffer::fromFile(filePath);
	if (!decoded || decoded->empty()) { return false; }

	auto sample = std::make_shared<WaveForgeTransientSample>();
	const int len = std::min<int>(WaveForgeTransientSample::kMaxSamples, static_cast<int>(decoded->size()));
	const SampleFrame* frames = decoded->data();
	float peak = 0.0f;
	for (int i = 0; i < len; ++i)
	{
		const float s = 0.5f * (frames[i][0] + frames[i][1]);
		sample->data[static_cast<size_t>(i)] = std::isfinite(s) ? s : 0.0f;
		peak = std::max(peak, std::abs(sample->data[static_cast<size_t>(i)]));
	}
	if (peak > 1e-5f)
	{
		const float inv = 1.0f / peak;
		for (int i = 0; i < len; ++i) { sample->data[static_cast<size_t>(i)] *= inv; }
	}
	sample->length = len;
	sample->sampleRate = (decoded->sampleRate() > 0) ? static_cast<double>(decoded->sampleRate()) : 44100.0;

	const WaveForgeTransientSample* rawPtr = sample.get();
	auto oldTransient = std::move(m_customTransient);
	m_customTransient = std::move(sample);
	m_transientLabel = QFileInfo(absPath).completeBaseName();
	m_transientPath = PathUtil::toShortestRelative(filePath);
	m_activeTransient.store(rawPtr, std::memory_order_release);
	if (oldTransient)
	{
		const uint64_t safeEpoch = m_rtRenderEpoch.load(std::memory_order_acquire) + 2u;
		QMutexLocker lock(&m_retainMutex);
		m_retiredTransients.push_back(RetiredItem<WaveForgeTransientSample>{std::move(oldTransient), safeEpoch});
	}
	reclaimRetiredResources();
	m_noiseMode.setValue(static_cast<int>(WaveForgeNoiseMode::Transient));
	return true;
}

bool WaveForgeInstrument::applyHarmonics(int oscSlot, const std::array<float, kHarmonics>& partials)
{
	auto bank = std::make_shared<WaveForgeWavetableBank>();
	if (!WaveForgeTableBuilder::buildBankFromHarmonics(partials.data(), kHarmonics, *bank))
	{
		return false;
	}
	if (oscSlot == 0)
	{
		m_harmonicsA = partials;
		m_hasCustomHarmonicsA = true;
	}
	else
	{
		m_harmonicsB = partials;
		m_hasCustomHarmonicsB = true;
	}
	applyCustomBank(oscSlot, std::move(bank), tr("Harmonic Sculpt"), QString());
	return true;
}

bool WaveForgeInstrument::captureFromMonoBuffer(
	int oscSlot, const float* samples, size_t count, double sampleRate, const QString& label)
{
	if (!samples || count < 16) { return false; }

	const int curEng = (oscSlot == 0) ? m_oscAEngine.value() : m_oscBEngine.value();
	const bool isSampleEng = (curEng == static_cast<int>(WaveForgeOscEngine::Granular)
		|| curEng == static_cast<int>(WaveForgeOscEngine::Sampler));
	if (isSampleEng)
	{
		const size_t nFrames = std::min<size_t>(count, static_cast<size_t>(WaveForgeGranularSample::kMaxFrames));
		auto sample = std::make_shared<WaveForgeGranularSample>();
		sample->sampleRate = (sampleRate > 1000.0 && std::isfinite(sampleRate)) ? sampleRate : 44100.0;
		sample->rootFreqHz = 261.6256f;
		sample->frames.resize(nFrames);
		float peak = 0.0f;
		for (size_t i = 0; i < nFrames; ++i)
		{
			const float s = std::isfinite(samples[i]) ? samples[i] : 0.0f;
			sample->frames[i] = SampleFrame(s, s);
			peak = std::max(peak, std::abs(s));
		}
		if (peak > 1e-5f)
		{
			const float inv = 0.90f / peak;
			for (auto& f : sample->frames)
			{
				f[0] *= inv;
				f[1] *= inv;
			}
		}
		sample->rebuildOverview();
	WaveForgeTableBuilder::buildSpectralFrames(*sample);
		publishGranularSample(oscSlot, std::move(sample), label.isEmpty() ? tr("Mic Cloud") : label, QString());
		return true;
	}

	auto bank = std::make_shared<WaveForgeWavetableBank>();
	if (!WaveForgeTableBuilder::buildBankFromAudio(samples, count, sampleRate, *bank))
	{
		return false;
	}
	if (oscSlot == 0) { m_hasCustomHarmonicsA = false; }
	else { m_hasCustomHarmonicsB = false; }
	applyCustomBank(oscSlot, std::move(bank), label.isEmpty() ? tr("Mic Capture") : label, QString());
	return true;
}

bool WaveForgeInstrument::captureFromLiveInput(int oscSlot)
{
	// Snapshot latest kMicRingSize samples from live Mixer IN ring buffer
	std::vector<float> snap(kMicRingSize);
	const size_t wIdx = m_micWrite.load(std::memory_order_acquire) % kMicRingSize;
	for (size_t i = 0; i < kMicRingSize; ++i)
	{
		snap[i] = m_micRing[(wIdx + i) % kMicRingSize];
	}
	const double sr = Engine::audioEngine()
		? static_cast<double>(Engine::audioEngine()->outputSampleRate())
		: 44100.0;
	return captureFromMonoBuffer(oscSlot, snap.data(), snap.size(), sr, tr("Live Mic Forge"));
}

void WaveForgeInstrument::smartMutate(float amount01, uint32_t seedOverride)
{
	// Save pre-mutation XML snapshot so user can revert in one click
	{
		QDomDocument snapDoc(QStringLiteral("waveforge-undo"));
		QDomElement root = snapDoc.createElement(nodeName());
		saveSettings(snapDoc, root);
		snapDoc.appendChild(root);
		m_preMutateXml = snapDoc.toString(-1);
	}

	const float amt = std::clamp(amount01, 0.1f, 1.0f);
	if (seedOverride != 0) { m_mutateRng = seedOverride; }
	uint32_t& rng = m_mutateRng;

	const bool aGran = (m_oscAEngine.value() == static_cast<int>(WaveForgeOscEngine::Granular));
	const bool bGran = (m_oscBEngine.value() == static_cast<int>(WaveForgeOscEngine::Granular));
	const bool aSmp = (m_oscAEngine.value() == static_cast<int>(WaveForgeOscEngine::Sampler));
	const bool bSmp = (m_oscBEngine.value() == static_cast<int>(WaveForgeOscEngine::Sampler));

	if (!aGran && !aSmp && rand01(rng) < amt * 0.65f)
	{
		selectFactoryBank(0, static_cast<int>(xorshift32(rng) % static_cast<uint32_t>(kFactoryBankCount)));
	}
	if (!bGran && !bSmp && rand01(rng) < amt * 0.70f)
	{
		selectFactoryBank(1, static_cast<int>(xorshift32(rng) % static_cast<uint32_t>(kFactoryBankCount)));
	}

	perturbFloat(m_oscAPos, amt, rng, 0.0f, aSmp ? 0.65f : 1.0f);
	perturbFloat(m_oscBPos, amt, rng, 0.0f, bSmp ? 0.65f : 1.0f);
	perturbFloat(m_oscAWarpAmt, amt * 0.85f, rng, (aGran || aSmp) ? 0.25f : 0.0f, aSmp ? 1.0f : (aGran ? 0.85f : 0.82f));
	perturbFloat(m_oscBWarpAmt, amt * 0.85f, rng, (bGran || bSmp) ? 0.25f : 0.0f, bSmp ? 1.0f : (bGran ? 0.85f : 0.78f));

	if (aGran)
	{
		if (rand01(rng) < amt * 0.5f) { m_oscAGranMode.setValue(static_cast<int>(xorshift32(rng) % 6u)); }
	}
	else if (aSmp)
	{
		if (rand01(rng) < amt * 0.4f) { m_oscASamplerMode.setValue(static_cast<int>(xorshift32(rng) % 4u)); }
	}
	else if (rand01(rng) < amt * 0.55f)
	{
		m_oscAWarpMode.setValue(static_cast<int>(xorshift32(rng) % 10u));
	}
	if (bGran)
	{
		if (rand01(rng) < amt * 0.5f) { m_oscBGranMode.setValue(static_cast<int>(xorshift32(rng) % 6u)); }
	}
	else if (bSmp)
	{
		if (rand01(rng) < amt * 0.4f) { m_oscBSamplerMode.setValue(static_cast<int>(xorshift32(rng) % 4u)); }
	}
	else if (rand01(rng) < amt * 0.45f)
	{
		static constexpr int kOscBWarpModes[8] = {0, 1, 2, 3, 4, 5, 8, 9};
		m_oscBWarpMode.setValue(kOscBWarpModes[xorshift32(rng) % 8u]);
	}

	// Musical unison & detune guardrails
	if (rand01(rng) < amt * 0.5f)
	{
		static constexpr int kUnisons[5] = {1, 2, 3, 5, 7};
		m_oscAUnison.setValue(kUnisons[xorshift32(rng) % 5u]);
	}
	perturbFloat(m_oscADetune, amt * 0.7f, rng, 0.08f, 0.65f);
	perturbFloat(m_oscASpread, amt * 0.6f, rng, 0.25f, 0.95f);
	perturbFloat(m_oscABlend, amt * 0.5f, rng, 0.35f, 1.0f);

	if (rand01(rng) < amt * 0.35f)
	{
		static constexpr int kOcts[3] = {-1, 0, 1};
		m_oscBOctave.setValue(kOcts[xorshift32(rng) % 3u]);
	}

	perturbFloat(m_oscALevel, amt * 0.5f, rng, 0.45f, 0.95f);
	perturbFloat(m_oscBLevel, amt * 0.6f, rng, 0.15f, 0.85f);
	perturbFloat(m_subLevel, amt * 0.5f, rng, 0.0f, 0.55f);

	perturbFloat(m_morphX, amt * 0.8f, rng, 0.12f, 0.88f);
	perturbFloat(m_morphY, amt * 0.8f, rng, 0.12f, 0.88f);

	if (rand01(rng) < amt * 0.35f)
	{
		static constexpr int kMusicalFilters[7] = {0, 1, 4, 5, 6, 7, 8}; // LP12, LP24, BP12, Notch, Formant, Comb+, Comb-
		m_filterMode.setValue(kMusicalFilters[xorshift32(rng) % 7u]);
	}
	const float cutLog = std::log2(std::clamp(m_filterCutoff.value(), 240.0f, 16000.0f));
	const float nextCut = std::clamp(std::pow(2.0f, cutLog + (rand01(rng) * 2.0f - 1.0f) * 3.0f * amt), 260.0f, 16500.0f);
	m_filterCutoff.setValue(nextCut);
	perturbFloat(m_filterRes, amt * 0.6f, rng, 0.05f, 0.72f);
	perturbFloat(m_filterDrive, amt * 0.5f, rng, 0.0f, 9.0f);
	perturbFloat(m_filterEnvAmt, amt * 0.7f, rng, -0.5f, 0.85f);

	perturbFloat(m_ampAttack, amt * 0.35f, rng, 0.002f, 0.25f);
	perturbFloat(m_ampDecay, amt * 0.45f, rng, 0.12f, 1.4f);
	perturbFloat(m_ampSustain, amt * 0.45f, rng, 0.25f, 0.92f);
	perturbFloat(m_ampRelease, amt * 0.45f, rng, 0.08f, 1.2f);
	perturbFloat(m_modDecay, amt * 0.5f, rng, 0.08f, 1.5f);
	perturbFloat(m_modToPosA, amt * 0.65f, rng, -0.6f, 0.75f);

	static constexpr float kPentatonic[6] = {0.0f, 0.0f, 3.0f, 5.0f, 7.0f, 12.0f};
	for (int s = 0; s < kSeqSteps; ++s)
	{
		perturbFloat(*m_wseqWave[static_cast<size_t>(s)], amt, rng, 0.05f, 0.95f);
		if (m_wseqEnabled.value() && rand01(rng) < amt * 0.4f)
		{
			m_wseqPitch[static_cast<size_t>(s)]->setValue(kPentatonic[xorshift32(rng) % 6u]);
		}
	}
	if (m_wseqEnabled.value() && m_wseqCurveMode.value())
	{
		WaveForgeSeqCurve mutated = seqCurve();
		for (int i = 0; i < mutated.count; ++i)
		{
			auto& pt = mutated.points[static_cast<size_t>(i)];
			pt.y = std::clamp(pt.y + (rand01(rng) * 2.0f - 1.0f) * 0.45f * amt, 0.04f, 0.96f);
			if (i < mutated.count - 1)
			{
				pt.tension = std::clamp(pt.tension + (rand01(rng) * 2.0f - 1.0f) * 0.7f * amt, -0.85f, 0.85f);
			}
		}
		setSeqCurve(mutated);
	}

	emit patchMutated();
}

bool WaveForgeInstrument::revertMutation()
{
	if (m_preMutateXml.isEmpty()) { return false; }
	QDomDocument doc;
	if (!doc.setContent(m_preMutateXml)) { return false; }
	const QDomElement root = doc.documentElement();
	if (root.isNull()) { return false; }
	loadSettings(root);
	m_preMutateXml.clear();
	emit patchMutated();
	return true;
}

void WaveForgeInstrument::pushEvent(const NoteEvent& ev) noexcept
{
	// Wait-free bounded MPSC (Vyukov ring): safe across parallel AudioEngineWorkerThreads & MIDI thread
	size_t pos = m_eventWritePos.load(std::memory_order_relaxed);
	for (;;)
	{
		auto& slot = m_eventQueue[pos & kQueueMask];
		const size_t seq = slot.seq.load(std::memory_order_acquire);
		const ptrdiff_t diff = static_cast<ptrdiff_t>(seq) - static_cast<ptrdiff_t>(pos);
		if (diff == 0)
		{
			if (m_eventWritePos.compare_exchange_weak(pos, pos + 1, std::memory_order_relaxed))
			{
				slot.ev = ev;
				slot.seq.store(pos + 1, std::memory_order_release);
				return;
			}
		}
		else if (diff < 0)
		{
			return; // Queue full; drop cleanly without blocking RT thread
		}
		else
		{
			pos = m_eventWritePos.load(std::memory_order_relaxed);
		}
	}
}

float WaveForgeInstrument::resolveNoteFrequency(NotePlayHandle* n) const noexcept
{
	if (!n) { return 220.0f; }
	float freq = n->unpitchedFrequency();
	if (freq <= 1.0f || !std::isfinite(freq))
	{
		freq = n->frequency();
	}
	if (const auto* tbl = m_activeTuning.load(std::memory_order_acquire); tbl && tbl->enabled)
	{
		const int midiKey = std::clamp(n->key(), 0, 127);
		const float etFreq = 440.0f * std::exp2(static_cast<float>(midiKey - 69) / 12.0f);
		const float detuneRatio = (etFreq > 1.0f && freq > 1.0f) ? (freq / etFreq) : 1.0f;
		freq = tbl->keyFreqHz[static_cast<size_t>(midiKey)] * detuneRatio;
	}
	return freq;
}

void WaveForgeInstrument::playNote(NotePlayHandle* n, SampleFrame*)
{
	if (!n || n->isMasterNote() || (n->hasParent() && n->isReleased()))
	{
		return;
	}

	const float noteFreq = resolveNoteFrequency(n);
	auto packPluginData = [](uint32_t tag, bool released, float freq) noexcept -> void* {
		uintptr_t bits = static_cast<uintptr_t>(tag & 0x7FFFFFFFu) | (released ? kReleasedTagBit : uintptr_t{0});
		if constexpr (sizeof(uintptr_t) >= 8)
		{
			bits |= (static_cast<uintptr_t>(std::bit_cast<uint32_t>(freq)) << 32);
		}
		return reinterpret_cast<void*>(bits);
	};

	if (!n->m_pluginData)
	{
		uint32_t tag = m_nextVoiceTag.fetch_add(1, std::memory_order_relaxed) & 0x7FFFFFFFu;
		if (tag == 0) { tag = m_nextVoiceTag.fetch_add(1, std::memory_order_relaxed) & 0x7FFFFFFFu; }
		if (tag == 0) { tag = 1; }

		const bool releasedOnFirstCall = n->isReleased()
			&& (!n->instrumentTrack() || !n->instrumentTrack()->isSustainPedalPressed());
		n->m_pluginData = packPluginData(tag, releasedOnFirstCall, noteFreq);

		const float vel = std::clamp(static_cast<float>(n->getVolume()) / 100.0f, 0.02f, 1.0f);
		const float pan = std::clamp(static_cast<float>(n->getPanning()) / 100.0f, -1.0f, 1.0f);
		const f_cnt_t onOffset = std::max<f_cnt_t>(0, n->offset());
		pushEvent(NoteEvent{EventType::NoteOn, tag, noteFreq, vel, pan, onOffset});

		if (releasedOnFirstCall)
		{
			// Ultra-short live tap (NoteOn + NoteOff within same audio buffer): trigger NoteOn,
			// then release at framesBeforeRelease (at least 1 sample after onset so attack fires).
			const f_cnt_t offOffset = std::max<f_cnt_t>(onOffset + 1, n->framesBeforeRelease());
			pushEvent(NoteEvent{EventType::NoteOff, tag, noteFreq, 0.0f, 0.0f, offOffset});
		}
		return;
	}

	const uintptr_t raw = reinterpret_cast<uintptr_t>(n->m_pluginData);
	const uint32_t tag = static_cast<uint32_t>(raw & 0x7FFFFFFFu);
	const bool alreadyReleased = (raw & kReleasedTagBit) != 0;

	if (n->isReleased() && !alreadyReleased
		&& (!n->instrumentTrack() || !n->instrumentTrack()->isSustainPedalPressed()))
	{
		n->m_pluginData = packPluginData(tag, true, noteFreq);
		const f_cnt_t offOffset = std::max<f_cnt_t>(0, n->framesBeforeRelease());
		pushEvent(NoteEvent{EventType::NoteOff, tag, noteFreq, 0.0f, 0.0f, offOffset});
	}
	else if (!alreadyReleased)
	{
		bool freqChanged = true;
		if constexpr (sizeof(uintptr_t) >= 8)
		{
			const float lastFreq = std::bit_cast<float>(static_cast<uint32_t>(raw >> 32));
			freqChanged = (std::abs(noteFreq - lastFreq) > 1e-3f);
		}
		if (freqChanged)
		{
			n->m_pluginData = packPluginData(tag, false, noteFreq);
			pushEvent(NoteEvent{EventType::Pitch, tag, noteFreq, 0.0f, 0.0f, 0});
		}
	}
}

void WaveForgeInstrument::deleteNotePluginData(NotePlayHandle* n)
{
	if (!n || !n->m_pluginData) { return; }
	const uintptr_t raw = reinterpret_cast<uintptr_t>(n->m_pluginData);
	const uint32_t tag = static_cast<uint32_t>(raw & 0x7FFFFFFFu);
	const bool alreadyReleased = (raw & kReleasedTagBit) != 0;
	if (!alreadyReleased && tag != 0)
	{
		pushEvent(NoteEvent{EventType::NoteOff, tag, 0.0f, 0.0f, 0.0f, 0});
	}
	n->m_pluginData = nullptr;
}

bool WaveForgeInstrument::handleMidiEvent(const MidiEvent& event, const TimePos&, f_cnt_t offset)
{
	const f_cnt_t safeOffset = std::max<f_cnt_t>(0, offset);
	switch (event.type())
	{
		case MidiControlChange:
		{
			const int cc = event.controllerNumber();
			if (cc == 1) // Mod Wheel
			{
				const float v = std::clamp(static_cast<float>(event.controllerValue()) / 127.0f, 0.0f, 1.0f);
				m_midiModWheel.store(v, std::memory_order_relaxed);
				return true;
			}
			if (cc == 120) // All Sound Off (Panic — immediate de-click silence)
			{
				pushEvent(NoteEvent{EventType::AllSoundOff, 0u, 0.0f, 0.0f, 0.0f, safeOffset});
				return true;
			}
			if (cc == 121) // Reset All Controllers
			{
				m_midiModWheel.store(0.0f, std::memory_order_relaxed);
				m_midiAftertouch.store(0.0f, std::memory_order_relaxed);
				return true;
			}
			if (cc == 123) // All Notes Off
			{
				pushEvent(NoteEvent{EventType::AllNotesOff, 0u, 0.0f, 0.0f, 0.0f, safeOffset});
				return true;
			}
			return true;
		}
		case MidiChannelPressure:
		{
			const float p = std::clamp(static_cast<float>(event.channelPressure()) / 127.0f, 0.0f, 1.0f);
			m_midiAftertouch.store(p, std::memory_order_relaxed);
			return true;
		}
		case MidiKeyPressure:
		{
			const float p = std::clamp(static_cast<float>(event.velocity()) / 127.0f, 0.0f, 1.0f);
			m_midiAftertouch.store(p, std::memory_order_relaxed);
			return true;
		}
		default:
			return true;
	}
}

void WaveForgeInstrument::play(SampleFrame* workingBuffer)
{
	if (!workingBuffer) { return; }
	const f_cnt_t frames = Engine::audioEngine() ? Engine::audioEngine()->framesPerPeriod() : 256;
	const double sr = Engine::audioEngine() ? static_cast<double>(Engine::audioEngine()->outputSampleRate()) : 44100.0;
	const double bpm = Engine::getSong() ? static_cast<double>(Engine::getSong()->getTempo()) : 120.0;

	// Passively top up live mic ring buffer for zero-latency "Forge Mic" capture
	if (Engine::audioEngine() && Engine::audioEngine()->audioRecorder())
	{
		AudioRecorder* rec = Engine::audioEngine()->audioRecorder();
		const SampleFrame* mon = rec->monitorBuffer();
		const f_cnt_t monFrames = rec->monitorFrames();
		if (mon && monFrames > 0)
		{
			size_t w = m_micWrite.load(std::memory_order_relaxed);
			for (f_cnt_t i = 0; i < monFrames; ++i)
			{
				m_micRing[w % kMicRingSize] = 0.5f * (mon[i][0] + mon[i][1]);
				++w;
			}
			m_micWrite.store(w, std::memory_order_release);
		}
	}

	// Sync Phase Random & Voice/Glide config before draining NoteOn events
	m_dsp.setUnisonPhaseRandom(m_oscAPhaseRand.value(), m_oscBPhaseRand.value());
	const auto voiceMode = static_cast<WaveForgeVoiceMode>(std::clamp(m_voiceMode.value(), 0, 2));
	m_dsp.setVoiceConfig(voiceMode, m_glideMs.value(), m_glideAlways.value());

	// Drain wait-free Vyukov MPSC event queue into a stack-allocated batch
	constexpr size_t kMaxBatch = 256;
	std::array<NoteEvent, kMaxBatch> batch{};
	size_t count = 0;
	{
		size_t pos = m_eventReadPos.load(std::memory_order_relaxed);
		while (count < kMaxBatch)
		{
			auto& slot = m_eventQueue[pos & kQueueMask];
			const size_t seq = slot.seq.load(std::memory_order_acquire);
			if (static_cast<ptrdiff_t>(seq) - static_cast<ptrdiff_t>(pos + 1) != 0)
			{
				break;
			}
			NoteEvent ev = slot.ev;
			ev.frameOffset = std::clamp<f_cnt_t>(ev.frameOffset, 0, std::max<f_cnt_t>(0, frames - 1));
			batch[count++] = ev;
			slot.seq.store(pos + kQueueCap, std::memory_order_release);
			++pos;
		}
		m_eventReadPos.store(pos, std::memory_order_relaxed);
	}

	// Fast zero-CPU idle path when no voices are ringing, no preview is playing, and no events arrived this period
	if (count == 0 && m_dsp.activeVoices() == 0 && !m_dsp.hasPendingOrActivePreview())
	{
		WaveForgeDsp::Params idleP;
		idleP.oscAEngine = static_cast<WaveForgeOscEngine>(std::clamp(m_oscAEngine.value(), 0, 2));
		idleP.oscBEngine = static_cast<WaveForgeOscEngine>(std::clamp(m_oscBEngine.value(), 0, 2));
		idleP.granularA = m_activeGranularA.load(std::memory_order_acquire);
		idleP.granularB = m_activeGranularB.load(std::memory_order_acquire);
		idleP.oscAPos = m_oscAPos.value();
		idleP.oscBPos = m_oscBPos.value();
		idleP.morphX = m_morphX.value();
		idleP.morphY = m_morphY.value();
		idleP.morphMode = static_cast<WaveForgeMorphMode>(std::clamp(m_morphMode.value(), 0, 2));
		idleP.wseqEnabled = m_wseqEnabled.value();
		idleP.wseqCurveMode = m_wseqCurveMode.value();
		idleP.wseqSteps = m_wseqSteps.value();
		idleP.wseqRateIdx = m_wseqRate.value();
		idleP.wseqCurve = m_activeSeqCurve.load(std::memory_order_acquire);
		idleP.filterMode = static_cast<WaveForgeFilterMode>(std::clamp(m_filterMode.value(), 0, 8));
		idleP.filterCutoffHz = m_filterCutoff.value();
		idleP.filterRes = m_filterRes.value();
		idleP.masterGainDb = m_masterGain.value();
		idleP.modWheel = m_midiModWheel.load(std::memory_order_relaxed);
		idleP.aftertouch = m_midiAftertouch.load(std::memory_order_relaxed);
		for (int k = 0; k < kMacroCount; ++k) { idleP.macros[static_cast<size_t>(k)] = m_macros[static_cast<size_t>(k)]->value(); }
		for (int l = 0; l < 2; ++l)
		{
			idleP.lfo[static_cast<size_t>(l)].sync = m_lfoSync[static_cast<size_t>(l)]->value();
			idleP.lfo[static_cast<size_t>(l)].rateHz = m_lfoRateHz[static_cast<size_t>(l)]->value();
			idleP.lfo[static_cast<size_t>(l)].rateSyncIdx = m_lfoRateSync[static_cast<size_t>(l)]->value();
		}
		m_dsp.render(workingBuffer, static_cast<int>(frames), sr, bpm, idleP);
		m_rtRenderEpoch.fetch_add(1u, std::memory_order_release);
		return;
	}

	// Stable insertion sort by sample offset (O(N) when already sorted, zero allocation)
	for (size_t i = 1; i < count; ++i)
	{
		const NoteEvent key = batch[i];
		size_t j = i;
		while (j > 0 && batch[j - 1].frameOffset > key.frameOffset)
		{
			batch[j] = batch[j - 1];
			--j;
		}
		batch[j] = key;
	}

	WaveForgeDsp::Params p;
	p.oscAEngine = static_cast<WaveForgeOscEngine>(std::clamp(m_oscAEngine.value(), 0, 2));
	p.oscAGranMode = static_cast<WaveForgeGranularMode>(std::clamp(m_oscAGranMode.value(), 0, 8));
	p.oscASamplerMode = static_cast<WaveForgeSamplerMode>(std::clamp(m_oscASamplerMode.value(), 0, 4));
	p.bankA = m_activeBankA.load(std::memory_order_acquire);
	p.granularA = m_activeGranularA.load(std::memory_order_acquire);
	p.oscAPos = m_oscAPos.value();
	p.oscAWarpMode = static_cast<WaveForgeWarpMode>(std::clamp(m_oscAWarpMode.value(), 0, 9));
	p.oscAWarpAmt = m_oscAWarpAmt.value();
	p.oscAOctave = static_cast<int>(std::lround(m_oscAOctave.value()));
	p.oscASemi = static_cast<int>(std::lround(m_oscASemi.value()));
	p.oscAUnison = static_cast<int>(std::lround(m_oscAUnison.value()));
	p.oscADetune = m_oscADetune.value();
	p.oscASpread = m_oscASpread.value();
	p.oscABlend = m_oscABlend.value();
	p.oscAPhaseRand = m_oscAPhaseRand.value();
	p.oscABypassFilter = m_oscABypassFilter.value();
	p.oscALevel = m_oscALevel.value();
	p.oscASampleStart = m_oscASampleStart.value();
	p.oscASampleEnd = m_oscASampleEnd.value();
	p.oscASampleGainDb = m_oscASampleGainDb.value();
	p.oscASamplePitch = m_oscASamplePitch.value();
	p.oscAGrainEdge = m_oscAGrainEdge.value();
	p.oscASpec.snap = m_oscASpecSnap.value();
	p.oscASpec.formant = m_oscASpecFormant.value();
	p.oscASpec.inharm = m_oscASpecInharm.value();
	p.oscASpec.tilt = m_oscASpecTilt.value();
	p.oscASpec.dropout = m_oscASpecDropout.value();
	p.oscASpec.partials = m_oscASpecPartials.value();
	p.oscASpec.phaseMode = m_oscASpecPhase.value();
	p.oscASpec.stereoMode = m_oscASpecStereo.value();

	p.oscBEngine = static_cast<WaveForgeOscEngine>(std::clamp(m_oscBEngine.value(), 0, 2));
	p.oscBGranMode = static_cast<WaveForgeGranularMode>(std::clamp(m_oscBGranMode.value(), 0, 8));
	p.oscBSamplerMode = static_cast<WaveForgeSamplerMode>(std::clamp(m_oscBSamplerMode.value(), 0, 4));
	p.bankB = m_activeBankB.load(std::memory_order_acquire);
	p.granularB = m_activeGranularB.load(std::memory_order_acquire);
	p.oscBPos = m_oscBPos.value();
	p.oscBWarpMode = static_cast<WaveForgeWarpMode>(std::clamp(m_oscBWarpMode.value(), 0, 9));
	p.oscBWarpAmt = m_oscBWarpAmt.value();
	p.oscBOctave = static_cast<int>(std::lround(m_oscBOctave.value()));
	p.oscBSemi = static_cast<int>(std::lround(m_oscBSemi.value()));
	p.oscBUnison = static_cast<int>(std::lround(m_oscBUnison.value()));
	p.oscBDetune = m_oscBDetune.value();
	p.oscBSpread = m_oscBSpread.value();
	p.oscBBlend = m_oscBBlend.value();
	p.oscBPhaseRand = m_oscBPhaseRand.value();
	p.oscBBypassFilter = m_oscBBypassFilter.value();
	p.oscBLevel = m_oscBLevel.value();
	p.oscBSampleStart = m_oscBSampleStart.value();
	p.oscBSampleEnd = m_oscBSampleEnd.value();
	p.oscBSampleGainDb = m_oscBSampleGainDb.value();
	p.oscBSamplePitch = m_oscBSamplePitch.value();
	p.oscBGrainEdge = m_oscBGrainEdge.value();
	p.oscBSpec.snap = m_oscBSpecSnap.value();
	p.oscBSpec.formant = m_oscBSpecFormant.value();
	p.oscBSpec.inharm = m_oscBSpecInharm.value();
	p.oscBSpec.tilt = m_oscBSpecTilt.value();
	p.oscBSpec.dropout = m_oscBSpecDropout.value();
	p.oscBSpec.partials = m_oscBSpecPartials.value();
	p.oscBSpec.phaseMode = m_oscBSpecPhase.value();
	p.oscBSpec.stereoMode = m_oscBSpecStereo.value();

	p.subLevel = m_subLevel.value();
	p.subOctave = m_subOctave.value();
	p.subBypassFilter = m_subBypassFilter.value();
	p.noiseLevel = m_noiseLevel.value();
	p.noiseMode = static_cast<WaveForgeNoiseMode>(std::clamp(m_noiseMode.value(), 0, 3));
	p.noiseBypassFilter = m_noiseBypassFilter.value();
	p.transientSample = m_activeTransient.load(std::memory_order_acquire);

	p.morphX = m_morphX.value();
	p.morphY = m_morphY.value();
	p.morphMode = static_cast<WaveForgeMorphMode>(std::clamp(m_morphMode.value(), 0, 2));

	p.wseqEnabled = m_wseqEnabled.value();
	p.wseqCurveMode = m_wseqCurveMode.value();
	p.wseqSteps = m_wseqSteps.value();
	p.wseqRateIdx = m_wseqRate.value();
	p.wseqGlide = m_wseqGlide.value();
	p.wseqTarget = static_cast<WaveForgeSeqTarget>(std::clamp(m_wseqTarget.value(), 0, 3));
	p.wseqCurve = m_activeSeqCurve.load(std::memory_order_acquire);
	for (int s = 0; s < kSeqSteps; ++s)
	{
		p.wseqWave[static_cast<size_t>(s)] = m_wseqWave[static_cast<size_t>(s)]->value();
		p.wseqPitch[static_cast<size_t>(s)] = m_wseqPitch[static_cast<size_t>(s)]->value();
	}

	p.filterMode = static_cast<WaveForgeFilterMode>(std::clamp(m_filterMode.value(), 0, 8));
	p.filterCutoffHz = m_filterCutoff.value();
	p.filterRes = m_filterRes.value();
	p.filterDriveDb = m_filterDrive.value();
	p.filterDriveMode = static_cast<WaveForgeDriveMode>(std::clamp(m_filterDriveMode.value(), 0, 2));
	p.filterDrivePost = m_filterDrivePost.value();
	p.filterKeytrack = m_filterKeytrack.value();
	p.filterEnvAmt = m_filterEnvAmt.value();

	p.ampAttackSec = m_ampAttack.value();
	p.ampDecaySec = m_ampDecay.value();
	p.ampSustain = m_ampSustain.value();
	p.ampReleaseSec = m_ampRelease.value();
	p.ampCurve = m_ampCurve.value();

	p.modAttackSec = m_modAttack.value();
	p.modDecaySec = m_modDecay.value();
	p.modSustain = m_modSustain.value();
	p.modReleaseSec = m_modRelease.value();
	p.modCurve = m_modCurve.value();
	p.modToPosA = m_modToPosA.value();

	p.env3AttackSec = m_env3Attack.value();
	p.env3DecaySec = m_env3Decay.value();
	p.env3Sustain = m_env3Sustain.value();
	p.env3ReleaseSec = m_env3Release.value();
	p.env3Curve = m_env3Curve.value();

	for (int l = 0; l < 2; ++l)
	{
		auto& lp = p.lfo[static_cast<size_t>(l)];
		lp.shape = static_cast<WaveForgeLfoShape>(std::clamp(m_lfoShape[static_cast<size_t>(l)]->value(), 0, 5));
		lp.sync = m_lfoSync[static_cast<size_t>(l)]->value();
		lp.rateHz = m_lfoRateHz[static_cast<size_t>(l)]->value();
		lp.rateSyncIdx = m_lfoRateSync[static_cast<size_t>(l)]->value();
		lp.retrigger = m_lfoRetrig[static_cast<size_t>(l)]->value();
	}

	for (int m = 0; m < kModSlots; ++m)
	{
		auto& slot = p.modMatrix[static_cast<size_t>(m)];
		slot.source = static_cast<WaveForgeModSource>(std::clamp(m_modSrc[static_cast<size_t>(m)]->value(), 0, 15));
		slot.dest = static_cast<WaveForgeModDest>(std::clamp(m_modDst[static_cast<size_t>(m)]->value(), 0, 19));
		slot.amount = m_modAmt[static_cast<size_t>(m)]->value();
	}

	for (int k = 0; k < kMacroCount; ++k)
	{
		p.macros[static_cast<size_t>(k)] = m_macros[static_cast<size_t>(k)]->value();
	}
	p.voiceMode = voiceMode;
	p.glideMs = m_glideMs.value();
	p.glideAlways = m_glideAlways.value();

	p.modWheel = m_midiModWheel.load(std::memory_order_relaxed);
	p.aftertouch = m_midiAftertouch.load(std::memory_order_relaxed);
	p.masterGainDb = m_masterGain.value();
	if (instrumentTrack())
	{
		if (auto* pm = instrumentTrack()->pitchModel())
		{
			const float maxCents = std::max(1.0f, pm->maxValue());
			const float normBend = std::clamp(pm->value() / maxCents, -1.0f, 1.0f);
			p.pitchBendSemis = normBend * static_cast<float>(std::clamp(m_pitchBendRange.value(), 1, 24));
		}
	}

	auto dispatchEvent = [&](const NoteEvent& ev) noexcept {
		switch (ev.type)
		{
			case EventType::NoteOn:
				m_dsp.noteOn(ev.tag, ev.freqHz, ev.velocity, ev.pan);
				break;
			case EventType::NoteOff:
				m_dsp.noteOff(ev.tag);
				break;
			case EventType::Pitch:
				m_dsp.setVoiceFrequency(ev.tag, ev.freqHz);
				break;
			case EventType::AllNotesOff:
				m_dsp.allNotesOff();
				break;
			case EventType::AllSoundOff:
				m_dsp.allSoundOff();
				break;
		}
	};

	// Sample-accurate sub-block rendering so live MIDI notes, taps, and chords land on exact frames
	f_cnt_t cursor = 0;
	size_t evIdx = 0;
	while (evIdx < count)
	{
		const f_cnt_t targetOffset = batch[evIdx].frameOffset;
		if (targetOffset > cursor)
		{
			m_dsp.render(workingBuffer + cursor, static_cast<int>(targetOffset - cursor), sr, bpm, p);
			cursor = targetOffset;
		}
		while (evIdx < count && batch[evIdx].frameOffset <= cursor)
		{
			dispatchEvent(batch[evIdx++]);
		}
	}
	if (cursor < frames)
	{
		m_dsp.render(workingBuffer + cursor, static_cast<int>(frames - cursor), sr, bpm, p);
	}

	m_rtRenderEpoch.fetch_add(1u, std::memory_order_release);
}

static QString encodeHarmonicsCsv(const std::array<float, WaveForgeInstrument::kHarmonics>& h)
{
	QStringList parts;
	parts.reserve(WaveForgeInstrument::kHarmonics);
	for (float v : h)
	{
		parts << QString::number(std::clamp(v, 0.0f, 1.0f), 'f', 3);
	}
	return parts.join(QLatin1Char(','));
}

static bool decodeHarmonicsCsv(const QString& csv, std::array<float, WaveForgeInstrument::kHarmonics>& out)
{
	if (csv.isEmpty()) { return false; }
	const QStringList parts = csv.split(QLatin1Char(','));
	if (parts.isEmpty()) { return false; }
	out.fill(0.0f);
	const int n = std::min<int>(static_cast<int>(parts.size()), WaveForgeInstrument::kHarmonics);
	bool any = false;
	for (int i = 0; i < n; ++i)
	{
		bool ok = false;
		const float v = parts[i].toFloat(&ok);
		if (ok && std::isfinite(v))
		{
			out[static_cast<size_t>(i)] = std::clamp(v, 0.0f, 1.0f);
			if (v > 0.001f) { any = true; }
		}
	}
	return any;
}

static QString encodeSeqCurve(const WaveForgeSeqCurve& c)
{
	QStringList items;
	const int n = std::clamp(c.count, 2, WaveForgeSeqCurve::kMaxPoints);
	items.reserve(n);
	for (int i = 0; i < n; ++i)
	{
		const auto& pt = c.points[static_cast<size_t>(i)];
		items << QStringLiteral("%1,%2,%3")
			.arg(std::clamp(pt.x, 0.0f, 1.0f), 0, 'f', 4)
			.arg(std::clamp(pt.y, 0.0f, 1.0f), 0, 'f', 4)
			.arg(std::clamp(pt.tension, -0.98f, 0.98f), 0, 'f', 4);
	}
	return items.join(QLatin1Char(';'));
}

static bool decodeSeqCurve(const QString& text, WaveForgeSeqCurve& out)
{
	if (text.trimmed().isEmpty()) { return false; }
	const QStringList segs = text.split(QLatin1Char(';'), Qt::SkipEmptyParts);
	if (segs.size() < 2) { return false; }
	WaveForgeSeqCurve parsed;
	parsed.count = 0;
	for (const QString& seg : segs)
	{
		if (parsed.count >= WaveForgeSeqCurve::kMaxPoints) { break; }
		const QStringList nums = seg.split(QLatin1Char(','));
		if (nums.size() < 2) { continue; }
		bool okX = false;
		bool okY = false;
		const float x = nums[0].toFloat(&okX);
		const float y = nums[1].toFloat(&okY);
		if (!okX || !okY || !std::isfinite(x) || !std::isfinite(y)) { continue; }
		float t = 0.0f;
		if (nums.size() >= 3)
		{
			bool okT = false;
			const float tv = nums[2].toFloat(&okT);
			if (okT && std::isfinite(tv)) { t = tv; }
		}
		parsed.points[static_cast<size_t>(parsed.count++)] = {x, y, t};
	}
	if (parsed.count < 2) { return false; }
	parsed.sanitize();
	out = parsed;
	return true;
}

void WaveForgeInstrument::saveSettings(QDomDocument& doc, QDomElement& el)
{
	m_oscAEngine.saveSettings(doc, el, "osc_a_engine");
	m_oscAGranMode.saveSettings(doc, el, "osc_a_gran_mode");
	m_oscASamplerMode.saveSettings(doc, el, "osc_a_smp_mode");
	m_oscABank.saveSettings(doc, el, "osc_a_bank");
	m_oscAPos.saveSettings(doc, el, "osc_a_pos");
	m_oscAWarpMode.saveSettings(doc, el, "osc_a_warp_mode");
	m_oscAWarpAmt.saveSettings(doc, el, "osc_a_warp");
	m_oscAOctave.saveSettings(doc, el, "osc_a_oct");
	m_oscASemi.saveSettings(doc, el, "osc_a_semi");
	m_oscAUnison.saveSettings(doc, el, "osc_a_unison");
	m_oscADetune.saveSettings(doc, el, "osc_a_detune");
	m_oscASpread.saveSettings(doc, el, "osc_a_spread");
	m_oscABlend.saveSettings(doc, el, "osc_a_blend");
	m_oscAPhaseRand.saveSettings(doc, el, "osc_a_phase_rand");
	m_oscABypassFilter.saveSettings(doc, el, "osc_a_bypass_flt");
	m_oscALevel.saveSettings(doc, el, "osc_a_level");
	m_oscASampleStart.saveSettings(doc, el, "osc_a_smp_start");
	m_oscASampleEnd.saveSettings(doc, el, "osc_a_smp_end");
	m_oscASampleGainDb.saveSettings(doc, el, "osc_a_smp_gain");
	m_oscASamplePitch.saveSettings(doc, el, "osc_a_smp_pitch");
	m_oscAGrainEdge.saveSettings(doc, el, "osc_a_gran_edge");
	m_oscASpecSnap.saveSettings(doc, el, "osc_a_spec_snap");
	m_oscASpecFormant.saveSettings(doc, el, "osc_a_spec_formant");
	m_oscASpecInharm.saveSettings(doc, el, "osc_a_spec_inharm");
	m_oscASpecTilt.saveSettings(doc, el, "osc_a_spec_tilt");
	m_oscASpecDropout.saveSettings(doc, el, "osc_a_spec_dropout");
	m_oscASpecPartials.saveSettings(doc, el, "osc_a_spec_partials");
	m_oscASpecPhase.saveSettings(doc, el, "osc_a_spec_phase");
	m_oscASpecStereo.saveSettings(doc, el, "osc_a_spec_stereo");

	m_oscBEngine.saveSettings(doc, el, "osc_b_engine");
	m_oscBGranMode.saveSettings(doc, el, "osc_b_gran_mode");
	m_oscBSamplerMode.saveSettings(doc, el, "osc_b_smp_mode");
	m_oscBBank.saveSettings(doc, el, "osc_b_bank");
	m_oscBPos.saveSettings(doc, el, "osc_b_pos");
	m_oscBWarpMode.saveSettings(doc, el, "osc_b_warp_mode");
	m_oscBWarpAmt.saveSettings(doc, el, "osc_b_warp");
	m_oscBOctave.saveSettings(doc, el, "osc_b_oct");
	m_oscBSemi.saveSettings(doc, el, "osc_b_semi");
	m_oscBUnison.saveSettings(doc, el, "osc_b_unison");
	m_oscBDetune.saveSettings(doc, el, "osc_b_detune");
	m_oscBSpread.saveSettings(doc, el, "osc_b_spread");
	m_oscBBlend.saveSettings(doc, el, "osc_b_blend");
	m_oscBPhaseRand.saveSettings(doc, el, "osc_b_phase_rand");
	m_oscBBypassFilter.saveSettings(doc, el, "osc_b_bypass_flt");
	m_oscBLevel.saveSettings(doc, el, "osc_b_level");
	m_oscBSampleStart.saveSettings(doc, el, "osc_b_smp_start");
	m_oscBSampleEnd.saveSettings(doc, el, "osc_b_smp_end");
	m_oscBSampleGainDb.saveSettings(doc, el, "osc_b_smp_gain");
	m_oscBSamplePitch.saveSettings(doc, el, "osc_b_smp_pitch");
	m_oscBGrainEdge.saveSettings(doc, el, "osc_b_gran_edge");
	m_oscBSpecSnap.saveSettings(doc, el, "osc_b_spec_snap");
	m_oscBSpecFormant.saveSettings(doc, el, "osc_b_spec_formant");
	m_oscBSpecInharm.saveSettings(doc, el, "osc_b_spec_inharm");
	m_oscBSpecTilt.saveSettings(doc, el, "osc_b_spec_tilt");
	m_oscBSpecDropout.saveSettings(doc, el, "osc_b_spec_dropout");
	m_oscBSpecPartials.saveSettings(doc, el, "osc_b_spec_partials");
	m_oscBSpecPhase.saveSettings(doc, el, "osc_b_spec_phase");
	m_oscBSpecStereo.saveSettings(doc, el, "osc_b_spec_stereo");

	m_subLevel.saveSettings(doc, el, "sub_level");
	m_subOctave.saveSettings(doc, el, "sub_oct");
	m_subBypassFilter.saveSettings(doc, el, "sub_bypass_flt");
	m_noiseLevel.saveSettings(doc, el, "noise_level");
	m_noiseMode.saveSettings(doc, el, "noise_mode");
	m_noiseBypassFilter.saveSettings(doc, el, "noise_bypass_flt");

	m_morphX.saveSettings(doc, el, "morph_x");
	m_morphY.saveSettings(doc, el, "morph_y");
	m_morphMode.saveSettings(doc, el, "morph_mode");

	m_wseqEnabled.saveSettings(doc, el, "wseq_on");
	m_wseqCurveMode.saveSettings(doc, el, "wseq_curve_mode");
	m_wseqSteps.saveSettings(doc, el, "wseq_steps");
	m_wseqRate.saveSettings(doc, el, "wseq_rate");
	m_wseqGlide.saveSettings(doc, el, "wseq_glide");
	m_wseqTarget.saveSettings(doc, el, "wseq_target");
	for (int s = 0; s < kSeqSteps; ++s)
	{
		m_wseqWave[static_cast<size_t>(s)]->saveSettings(doc, el, QStringLiteral("wseq_wave_%1").arg(s));
		m_wseqPitch[static_cast<size_t>(s)]->saveSettings(doc, el, QStringLiteral("wseq_pitch_%1").arg(s));
	}
	el.setAttribute(QStringLiteral("wseq_curve_pts"), encodeSeqCurve(seqCurve()));

	m_filterMode.saveSettings(doc, el, "filter_mode");
	m_filterCutoff.saveSettings(doc, el, "filter_cutoff");
	m_filterRes.saveSettings(doc, el, "filter_res");
	m_filterDrive.saveSettings(doc, el, "filter_drive");
	m_filterDriveMode.saveSettings(doc, el, "filter_drive_mode");
	m_filterDrivePost.saveSettings(doc, el, "filter_drive_post");
	m_filterKeytrack.saveSettings(doc, el, "filter_keytrack");
	m_filterEnvAmt.saveSettings(doc, el, "filter_env_amt");

	m_ampAttack.saveSettings(doc, el, "amp_attack");
	m_ampDecay.saveSettings(doc, el, "amp_decay");
	m_ampSustain.saveSettings(doc, el, "amp_sustain");
	m_ampRelease.saveSettings(doc, el, "amp_release");
	m_ampCurve.saveSettings(doc, el, "amp_curve");

	m_modAttack.saveSettings(doc, el, "mod_attack");
	m_modDecay.saveSettings(doc, el, "mod_decay");
	m_modSustain.saveSettings(doc, el, "mod_sustain");
	m_modRelease.saveSettings(doc, el, "mod_release");
	m_modCurve.saveSettings(doc, el, "mod_curve");
	m_modToPosA.saveSettings(doc, el, "mod_to_pos_a");

	m_env3Attack.saveSettings(doc, el, "env3_attack");
	m_env3Decay.saveSettings(doc, el, "env3_decay");
	m_env3Sustain.saveSettings(doc, el, "env3_sustain");
	m_env3Release.saveSettings(doc, el, "env3_release");
	m_env3Curve.saveSettings(doc, el, "env3_curve");

	for (int l = 0; l < 2; ++l)
	{
		const int n = l + 1;
		m_lfoShape[static_cast<size_t>(l)]->saveSettings(doc, el, QStringLiteral("lfo%1_shape").arg(n));
		m_lfoSync[static_cast<size_t>(l)]->saveSettings(doc, el, QStringLiteral("lfo%1_sync").arg(n));
		m_lfoRateHz[static_cast<size_t>(l)]->saveSettings(doc, el, QStringLiteral("lfo%1_rate_hz").arg(n));
		m_lfoRateSync[static_cast<size_t>(l)]->saveSettings(doc, el, QStringLiteral("lfo%1_rate_sync").arg(n));
		m_lfoRetrig[static_cast<size_t>(l)]->saveSettings(doc, el, QStringLiteral("lfo%1_retrig").arg(n));
	}

	for (int m = 0; m < kModSlots; ++m)
	{
		m_modSrc[static_cast<size_t>(m)]->saveSettings(doc, el, QStringLiteral("mod_src_%1").arg(m));
		m_modDst[static_cast<size_t>(m)]->saveSettings(doc, el, QStringLiteral("mod_dst_%1").arg(m));
		m_modAmt[static_cast<size_t>(m)]->saveSettings(doc, el, QStringLiteral("mod_amt_%1").arg(m));
	}

	for (int k = 0; k < kMacroCount; ++k)
	{
		m_macros[static_cast<size_t>(k)]->saveSettings(doc, el, QStringLiteral("macro_%1").arg(k));
		el.setAttribute(QStringLiteral("macro_name_%1").arg(k), m_macroNames[static_cast<size_t>(k)]);
	}
	m_voiceMode.saveSettings(doc, el, "voice_mode");
	m_glideMs.saveSettings(doc, el, "glide_ms");
	m_glideAlways.saveSettings(doc, el, "glide_always");
	m_pitchBendRange.saveSettings(doc, el, "pitch_bend_range");
	m_tuningMode.saveSettings(doc, el, "tuning_mode");
	m_tuningRoot.saveSettings(doc, el, "tuning_root");

	m_masterGain.saveSettings(doc, el, "master_gain");

	if (!m_customPathA.isEmpty()) { el.setAttribute(QStringLiteral("custom_path_a"), m_customPathA); }
	if (!m_customPathB.isEmpty()) { el.setAttribute(QStringLiteral("custom_path_b"), m_customPathB); }
	if (!m_granPathA.isEmpty()) { el.setAttribute(QStringLiteral("granular_path_a"), m_granPathA); }
	if (!m_granPathB.isEmpty()) { el.setAttribute(QStringLiteral("granular_path_b"), m_granPathB); }
	if (!m_transientPath.isEmpty()) { el.setAttribute(QStringLiteral("custom_transient_path"), m_transientPath); }
	if (m_hasCustomHarmonicsA) { el.setAttribute(QStringLiteral("custom_harmonics_a"), encodeHarmonicsCsv(m_harmonicsA)); }
	if (m_hasCustomHarmonicsB) { el.setAttribute(QStringLiteral("custom_harmonics_b"), encodeHarmonicsCsv(m_harmonicsB)); }
	if (!m_customSclText.isEmpty())
	{
		el.setAttribute(QStringLiteral("custom_scl_text"), m_customSclText);
		if (!m_customSclName.isEmpty()) { el.setAttribute(QStringLiteral("custom_scl_name"), m_customSclName); }
	}
}

void WaveForgeInstrument::loadSettings(const QDomElement& el)
{
	auto loadOpt = [&el](auto& model, const QString& attr, auto defVal) {
		if (el.hasAttribute(attr) || !el.firstChildElement(attr).isNull())
		{
			model.loadSettings(el, attr);
		}
		else
		{
			model.setValue(defVal);
		}
	};

	loadOpt(m_oscAGranMode, QStringLiteral("osc_a_gran_mode"), 0);
	loadOpt(m_oscASamplerMode, QStringLiteral("osc_a_smp_mode"), 0);
	m_oscABank.loadSettings(el, "osc_a_bank");
	m_oscAPos.loadSettings(el, "osc_a_pos");
	m_oscAWarpMode.loadSettings(el, "osc_a_warp_mode");
	m_oscAWarpAmt.loadSettings(el, "osc_a_warp");
	m_oscAOctave.loadSettings(el, "osc_a_oct");
	m_oscASemi.loadSettings(el, "osc_a_semi");
	m_oscAUnison.loadSettings(el, "osc_a_unison");
	m_oscADetune.loadSettings(el, "osc_a_detune");
	m_oscASpread.loadSettings(el, "osc_a_spread");
	loadOpt(m_oscABlend, QStringLiteral("osc_a_blend"), 0.75f);
	loadOpt(m_oscAPhaseRand, QStringLiteral("osc_a_phase_rand"), 0.85f);
	loadOpt(m_oscABypassFilter, QStringLiteral("osc_a_bypass_flt"), false);
	m_oscALevel.loadSettings(el, "osc_a_level");

	loadOpt(m_oscBGranMode, QStringLiteral("osc_b_gran_mode"), 0);
	loadOpt(m_oscBSamplerMode, QStringLiteral("osc_b_smp_mode"), 0);
	m_oscBBank.loadSettings(el, "osc_b_bank");
	m_oscBPos.loadSettings(el, "osc_b_pos");
	m_oscBWarpMode.loadSettings(el, "osc_b_warp_mode");
	m_oscBWarpAmt.loadSettings(el, "osc_b_warp");
	m_oscBOctave.loadSettings(el, "osc_b_oct");
	m_oscBSemi.loadSettings(el, "osc_b_semi");
	m_oscBUnison.loadSettings(el, "osc_b_unison");
	m_oscBDetune.loadSettings(el, "osc_b_detune");
	m_oscBSpread.loadSettings(el, "osc_b_spread");
	loadOpt(m_oscBBlend, QStringLiteral("osc_b_blend"), 0.75f);
	loadOpt(m_oscBPhaseRand, QStringLiteral("osc_b_phase_rand"), 0.85f);
	loadOpt(m_oscBBypassFilter, QStringLiteral("osc_b_bypass_flt"), false);
	m_oscBLevel.loadSettings(el, "osc_b_level");

	m_subLevel.loadSettings(el, "sub_level");
	m_subOctave.loadSettings(el, "sub_oct");
	loadOpt(m_subBypassFilter, QStringLiteral("sub_bypass_flt"), false);
	m_noiseLevel.loadSettings(el, "noise_level");
	loadOpt(m_noiseMode, QStringLiteral("noise_mode"), 0);
	loadOpt(m_noiseBypassFilter, QStringLiteral("noise_bypass_flt"), false);

	m_morphX.loadSettings(el, "morph_x");
	m_morphY.loadSettings(el, "morph_y");
	m_morphMode.loadSettings(el, "morph_mode");

	m_wseqEnabled.loadSettings(el, "wseq_on");
	loadOpt(m_wseqCurveMode, QStringLiteral("wseq_curve_mode"), false);
	m_wseqSteps.loadSettings(el, "wseq_steps");
	m_wseqRate.loadSettings(el, "wseq_rate");
	m_wseqGlide.loadSettings(el, "wseq_glide");
	m_wseqTarget.loadSettings(el, "wseq_target");
	for (int s = 0; s < kSeqSteps; ++s)
	{
		m_wseqWave[static_cast<size_t>(s)]->loadSettings(el, QStringLiteral("wseq_wave_%1").arg(s));
		m_wseqPitch[static_cast<size_t>(s)]->loadSettings(el, QStringLiteral("wseq_pitch_%1").arg(s));
	}
	WaveForgeSeqCurve loadedCurve;
	if (decodeSeqCurve(el.attribute(QStringLiteral("wseq_curve_pts")), loadedCurve))
	{
		setSeqCurve(loadedCurve);
	}
	else
	{
		setSeqCurve(WaveForgeSeqCurve::defaultCurve());
	}

	m_filterMode.loadSettings(el, "filter_mode");
	m_filterCutoff.loadSettings(el, "filter_cutoff");
	m_filterRes.loadSettings(el, "filter_res");
	m_filterDrive.loadSettings(el, "filter_drive");
	loadOpt(m_filterDriveMode, QStringLiteral("filter_drive_mode"), 0);
	loadOpt(m_filterDrivePost, QStringLiteral("filter_drive_post"), false);
	m_filterKeytrack.loadSettings(el, "filter_keytrack");
	m_filterEnvAmt.loadSettings(el, "filter_env_amt");

	m_ampAttack.loadSettings(el, "amp_attack");
	m_ampDecay.loadSettings(el, "amp_decay");
	m_ampSustain.loadSettings(el, "amp_sustain");
	m_ampRelease.loadSettings(el, "amp_release");
	loadOpt(m_ampCurve, QStringLiteral("amp_curve"), 0.0f);

	m_modAttack.loadSettings(el, "mod_attack");
	m_modDecay.loadSettings(el, "mod_decay");
	m_modSustain.loadSettings(el, "mod_sustain");
	m_modRelease.loadSettings(el, "mod_release");
	loadOpt(m_modCurve, QStringLiteral("mod_curve"), 0.0f);
	m_modToPosA.loadSettings(el, "mod_to_pos_a");

	loadOpt(m_env3Attack, QStringLiteral("env3_attack"), 0.002f);
	loadOpt(m_env3Decay, QStringLiteral("env3_decay"), 0.18f);
	loadOpt(m_env3Sustain, QStringLiteral("env3_sustain"), 0.0f);
	loadOpt(m_env3Release, QStringLiteral("env3_release"), 0.15f);
	loadOpt(m_env3Curve, QStringLiteral("env3_curve"), 0.35f);

	for (int l = 0; l < 2; ++l)
	{
		const int n = l + 1;
		loadOpt(*m_lfoShape[static_cast<size_t>(l)], QStringLiteral("lfo%1_shape").arg(n), 0);
		loadOpt(*m_lfoSync[static_cast<size_t>(l)], QStringLiteral("lfo%1_sync").arg(n), true);
		loadOpt(*m_lfoRateHz[static_cast<size_t>(l)], QStringLiteral("lfo%1_rate_hz").arg(n), (l == 0) ? 2.5f : 0.6f);
		loadOpt(*m_lfoRateSync[static_cast<size_t>(l)], QStringLiteral("lfo%1_rate_sync").arg(n), (l == 0) ? 4 : 1);
		loadOpt(*m_lfoRetrig[static_cast<size_t>(l)], QStringLiteral("lfo%1_retrig").arg(n), (l == 0));
	}

	for (int m = 0; m < kModSlots; ++m)
	{
		loadOpt(*m_modSrc[static_cast<size_t>(m)], QStringLiteral("mod_src_%1").arg(m), 0);
		loadOpt(*m_modDst[static_cast<size_t>(m)], QStringLiteral("mod_dst_%1").arg(m), 0);
		loadOpt(*m_modAmt[static_cast<size_t>(m)], QStringLiteral("mod_amt_%1").arg(m), 0.0f);
	}

	for (int k = 0; k < kMacroCount; ++k)
	{
		loadOpt(*m_macros[static_cast<size_t>(k)], QStringLiteral("macro_%1").arg(k), 0.0f);
		const QString nm = el.attribute(QStringLiteral("macro_name_%1").arg(k)).trimmed().left(12);
		m_macroNames[static_cast<size_t>(k)] = nm.isEmpty() ? QStringLiteral("MACRO %1").arg(k + 1) : nm;
		m_macros[static_cast<size_t>(k)]->setDisplayName(m_macroNames[static_cast<size_t>(k)]);
	}
	emit macroNamesChanged();

	loadOpt(m_voiceMode, QStringLiteral("voice_mode"), 0);
	loadOpt(m_glideMs, QStringLiteral("glide_ms"), 0.0f);
	loadOpt(m_glideAlways, QStringLiteral("glide_always"), false);
	loadOpt(m_pitchBendRange, QStringLiteral("pitch_bend_range"), 2);
	loadOpt(m_tuningRoot, QStringLiteral("tuning_root"), 0);

	m_customSclText = el.attribute(QStringLiteral("custom_scl_text"));
	m_customSclName = el.attribute(QStringLiteral("custom_scl_name"));
	m_customSclDesc.clear();
	loadOpt(m_tuningMode, QStringLiteral("tuning_mode"), 0);
	if (!m_customSclText.isEmpty() && m_tuningMode.value() == kBuiltinTuningCount)
	{
		loadScalaText(m_customSclText, m_customSclName);
	}
	else
	{
		refreshTuningTable();
	}

	m_masterGain.loadSettings(el, "master_gain");

	m_hasCustomHarmonicsA = false;
	m_hasCustomHarmonicsB = false;
	m_customPathA.clear();
	m_customPathB.clear();
	m_customLabelA.clear();
	m_customLabelB.clear();
	const QString harmA = el.attribute(QStringLiteral("custom_harmonics_a"));
	const QString customA = el.attribute(QStringLiteral("custom_path_a"));
	std::array<float, kHarmonics> parsedH{};
	if (decodeHarmonicsCsv(harmA, parsedH)) { applyHarmonics(0, parsedH); }
	else if (!customA.isEmpty() && loadWavetableFile(0, customA)) {}
	else { refreshBankPointer(0); }

	const QString harmB = el.attribute(QStringLiteral("custom_harmonics_b"));
	const QString customB = el.attribute(QStringLiteral("custom_path_b"));
	if (decodeHarmonicsCsv(harmB, parsedH)) { applyHarmonics(1, parsedH); }
	else if (!customB.isEmpty() && loadWavetableFile(1, customB)) {}
	else { refreshBankPointer(1); }

	const QString transPath = el.attribute(QStringLiteral("custom_transient_path"));
	if (!transPath.isEmpty() && loadTransientFile(transPath)) {}
	else
	{
		m_transientPath.clear();
		m_transientLabel.clear();
		m_activeTransient.store(nullptr, std::memory_order_release);
	}

	const QString granPathA = el.attribute(QStringLiteral("granular_path_a"));
	if (!granPathA.isEmpty() && loadGranularFile(0, granPathA)) {}
	else { resetGranularDefault(0); }

	const QString granPathB = el.attribute(QStringLiteral("granular_path_b"));
	if (!granPathB.isEmpty() && loadGranularFile(1, granPathB)) {}
	else { resetGranularDefault(1); }

	// Load sample slice trim, sample gain & engine modes AFTER loadGranularFile() so saved values override fresh-load defaults
	m_dsp.stopPreview();
	m_oscASampleEnd.setValue(1.0f);
	loadOpt(m_oscASampleStart, QStringLiteral("osc_a_smp_start"), 0.0f);
	loadOpt(m_oscASampleEnd, QStringLiteral("osc_a_smp_end"), 1.0f);
	loadOpt(m_oscASampleGainDb, QStringLiteral("osc_a_smp_gain"), 0.0f);
	loadOpt(m_oscASamplePitch, QStringLiteral("osc_a_smp_pitch"), 0.0f);
	loadOpt(m_oscAGrainEdge, QStringLiteral("osc_a_gran_edge"), 0.0f);
	loadOpt(m_oscASpecSnap, QStringLiteral("osc_a_spec_snap"), -1.0f);
	loadOpt(m_oscASpecFormant, QStringLiteral("osc_a_spec_formant"), 0.0f);
	loadOpt(m_oscASpecInharm, QStringLiteral("osc_a_spec_inharm"), 0.0f);
	loadOpt(m_oscASpecTilt, QStringLiteral("osc_a_spec_tilt"), 0.0f);
	loadOpt(m_oscASpecDropout, QStringLiteral("osc_a_spec_dropout"), -1.0f);
	loadOpt(m_oscASpecPartials, QStringLiteral("osc_a_spec_partials"), 0);
	loadOpt(m_oscASpecPhase, QStringLiteral("osc_a_spec_phase"), -1);
	loadOpt(m_oscASpecStereo, QStringLiteral("osc_a_spec_stereo"), -1);

	m_oscBSampleEnd.setValue(1.0f);
	loadOpt(m_oscBSampleStart, QStringLiteral("osc_b_smp_start"), 0.0f);
	loadOpt(m_oscBSampleEnd, QStringLiteral("osc_b_smp_end"), 1.0f);
	loadOpt(m_oscBSampleGainDb, QStringLiteral("osc_b_smp_gain"), 0.0f);
	loadOpt(m_oscBSamplePitch, QStringLiteral("osc_b_smp_pitch"), 0.0f);
	loadOpt(m_oscBGrainEdge, QStringLiteral("osc_b_gran_edge"), 0.0f);
	loadOpt(m_oscBSpecSnap, QStringLiteral("osc_b_spec_snap"), -1.0f);
	loadOpt(m_oscBSpecFormant, QStringLiteral("osc_b_spec_formant"), 0.0f);
	loadOpt(m_oscBSpecInharm, QStringLiteral("osc_b_spec_inharm"), 0.0f);
	loadOpt(m_oscBSpecTilt, QStringLiteral("osc_b_spec_tilt"), 0.0f);
	loadOpt(m_oscBSpecDropout, QStringLiteral("osc_b_spec_dropout"), -1.0f);
	loadOpt(m_oscBSpecPartials, QStringLiteral("osc_b_spec_partials"), 0);
	loadOpt(m_oscBSpecPhase, QStringLiteral("osc_b_spec_phase"), -1);
	loadOpt(m_oscBSpecStereo, QStringLiteral("osc_b_spec_stereo"), -1);

	loadOpt(m_oscAEngine, QStringLiteral("osc_a_engine"), 0);
	loadOpt(m_oscBEngine, QStringLiteral("osc_b_engine"), 0);
	emit wavetableChanged(0);
	emit wavetableChanged(1);
}

void WaveForgeInstrument::loadFile(const QString& file)
{
	if (QFileInfo(file).suffix().compare(QStringLiteral("scl"), Qt::CaseInsensitive) == 0)
	{
		loadScalaFile(file);
		return;
	}
	if (m_oscAEngine.value() != static_cast<int>(WaveForgeOscEngine::Wavetable))
	{
		loadGranularFile(0, file);
		return;
	}
	loadWavetableFile(0, file);
}

gui::PluginView* WaveForgeInstrument::instantiateView(QWidget* parent)
{
	return new gui::WaveForgeView(this, parent);
}

extern "C"
{

PLUGIN_EXPORT Plugin* lmms_plugin_main(Model* parent, void*)
{
	return new WaveForgeInstrument(static_cast<InstrumentTrack*>(parent));
}

} // extern "C"

} // namespace lmms
