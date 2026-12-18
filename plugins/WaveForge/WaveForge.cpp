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
#include <QFileInfo>
#include <QMutexLocker>

#include "AudioEngine.h"
#include "AudioRecorder.h"
#include "ConfigManager.h"
#include "Engine.h"
#include "InstrumentPlayHandle.h"
#include "InstrumentTrack.h"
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
		"Dual-Oscillator Wavetable Synth with 2D Morph Pad, 8-Step Wave Sequencer, 8 Warp Modes, ZDF/Formant Filter, Smart Mutate, and Live Audio-to-Wavetable Forge"),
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

WaveForgeInstrument::WaveForgeInstrument(InstrumentTrack* instrumentTrack)
	: Instrument(instrumentTrack, &waveforge_plugin_descriptor, nullptr, Flag::IsSingleStreamed)
	, m_oscABank(0, 0, kFactoryBankCount, this, tr("OSC A Bank"))
	, m_oscAPos(0.25f, 0.0f, 1.0f, 0.005f, this, tr("OSC A Position"))
	, m_oscAWarpMode(0, 0, 7, this, tr("OSC A Warp Mode"))
	, m_oscAWarpAmt(0.0f, 0.0f, 1.0f, 0.005f, this, tr("OSC A Warp"))
	, m_oscAOctave(0.0f, -2.0f, 2.0f, 1.0f, this, tr("OSC A Octave"))
	, m_oscASemi(0.0f, -12.0f, 12.0f, 1.0f, this, tr("OSC A Semitone"))
	, m_oscAUnison(1.0f, 1.0f, 7.0f, 1.0f, this, tr("OSC A Unison"))
	, m_oscADetune(0.25f, 0.0f, 1.0f, 0.005f, this, tr("OSC A Detune"))
	, m_oscASpread(0.65f, 0.0f, 1.0f, 0.005f, this, tr("OSC A Spread"))
	, m_oscALevel(0.85f, 0.0f, 1.0f, 0.005f, this, tr("OSC A Level"))
	, m_oscBBank(1, 0, kFactoryBankCount, this, tr("OSC B Bank"))
	, m_oscBPos(0.45f, 0.0f, 1.0f, 0.005f, this, tr("OSC B Position"))
	, m_oscBWarpMode(0, 0, 5, this, tr("OSC B Warp Mode"))
	, m_oscBWarpAmt(0.0f, 0.0f, 1.0f, 0.005f, this, tr("OSC B Warp"))
	, m_oscBOctave(0.0f, -2.0f, 2.0f, 1.0f, this, tr("OSC B Octave"))
	, m_oscBSemi(0.0f, -12.0f, 12.0f, 1.0f, this, tr("OSC B Semitone"))
	, m_oscBUnison(1.0f, 1.0f, 7.0f, 1.0f, this, tr("OSC B Unison"))
	, m_oscBDetune(0.25f, 0.0f, 1.0f, 0.005f, this, tr("OSC B Detune"))
	, m_oscBSpread(0.65f, 0.0f, 1.0f, 0.005f, this, tr("OSC B Spread"))
	, m_oscBLevel(0.45f, 0.0f, 1.0f, 0.005f, this, tr("OSC B Level"))
	, m_subLevel(0.20f, 0.0f, 1.0f, 0.005f, this, tr("Sub Level"))
	, m_subOctave(-1, -2, -1, this, tr("Sub Octave"))
	, m_noiseLevel(0.0f, 0.0f, 1.0f, 0.005f, this, tr("Noise Level"))
	, m_morphX(0.5f, 0.0f, 1.0f, 0.005f, this, tr("Morph X"))
	, m_morphY(0.5f, 0.0f, 1.0f, 0.005f, this, tr("Morph Y"))
	, m_morphMode(0, 0, 2, this, tr("Morph Mode"))
	, m_wseqEnabled(false, this, tr("Wave Seq On"))
	, m_wseqSteps(8, 2, kSeqSteps, this, tr("Wave Seq Steps"))
	, m_wseqRate(3, 0, 6, this, tr("Wave Seq Rate"))
	, m_wseqGlide(0.25f, 0.0f, 1.0f, 0.005f, this, tr("Wave Seq Glide"))
	, m_wseqTarget(0, 0, 3, this, tr("Wave Seq Target"))
	, m_filterMode(1, 0, 6, this, tr("Filter Mode"))
	, m_filterCutoff(6500.0f, 20.0f, 20000.0f, 1.0f, this, tr("Filter Cutoff"))
	, m_filterRes(0.22f, 0.0f, 0.95f, 0.005f, this, tr("Filter Resonance"))
	, m_filterDrive(0.0f, 0.0f, 18.0f, 0.1f, this, tr("Filter Drive"))
	, m_filterKeytrack(0.35f, 0.0f, 1.0f, 0.01f, this, tr("Filter Keytrack"))
	, m_filterEnvAmt(0.30f, -1.0f, 1.0f, 0.01f, this, tr("Filter Env Depth"))
	, m_ampAttack(0.008f, 0.001f, 4.0f, 0.001f, this, tr("Amp Attack"))
	, m_ampDecay(0.35f, 0.005f, 6.0f, 0.005f, this, tr("Amp Decay"))
	, m_ampSustain(0.78f, 0.0f, 1.0f, 0.005f, this, tr("Amp Sustain"))
	, m_ampRelease(0.28f, 0.005f, 8.0f, 0.005f, this, tr("Amp Release"))
	, m_modAttack(0.005f, 0.001f, 4.0f, 0.001f, this, tr("Mod Attack"))
	, m_modDecay(0.45f, 0.005f, 6.0f, 0.005f, this, tr("Mod Decay"))
	, m_modSustain(0.25f, 0.0f, 1.0f, 0.005f, this, tr("Mod Sustain"))
	, m_modRelease(0.30f, 0.005f, 8.0f, 0.005f, this, tr("Mod Release"))
	, m_modToPosA(0.0f, -1.0f, 1.0f, 0.01f, this, tr("Mod Env to Pos A"))
	, m_masterGain(0.0f, -24.0f, 12.0f, 0.1f, this, tr("Master Gain"))
{
	m_filterCutoff.setScaleLogarithmic(true);
	m_ampAttack.setScaleLogarithmic(true);
	m_ampDecay.setScaleLogarithmic(true);
	m_ampRelease.setScaleLogarithmic(true);
	m_modAttack.setScaleLogarithmic(true);
	m_modDecay.setScaleLogarithmic(true);
	m_modRelease.setScaleLogarithmic(true);

	// Portable symbolic objectNames for ModulatorRack .xpf preset binding
	m_oscABank.setObjectName(QStringLiteral("osc_a_bank"));
	m_oscAPos.setObjectName(QStringLiteral("osc_a_pos"));
	m_oscAWarpMode.setObjectName(QStringLiteral("osc_a_warp_mode"));
	m_oscAWarpAmt.setObjectName(QStringLiteral("osc_a_warp"));
	m_oscAOctave.setObjectName(QStringLiteral("osc_a_oct"));
	m_oscASemi.setObjectName(QStringLiteral("osc_a_semi"));
	m_oscAUnison.setObjectName(QStringLiteral("osc_a_unison"));
	m_oscADetune.setObjectName(QStringLiteral("osc_a_detune"));
	m_oscASpread.setObjectName(QStringLiteral("osc_a_spread"));
	m_oscALevel.setObjectName(QStringLiteral("osc_a_level"));

	m_oscBBank.setObjectName(QStringLiteral("osc_b_bank"));
	m_oscBPos.setObjectName(QStringLiteral("osc_b_pos"));
	m_oscBWarpMode.setObjectName(QStringLiteral("osc_b_warp_mode"));
	m_oscBWarpAmt.setObjectName(QStringLiteral("osc_b_warp"));
	m_oscBOctave.setObjectName(QStringLiteral("osc_b_oct"));
	m_oscBSemi.setObjectName(QStringLiteral("osc_b_semi"));
	m_oscBUnison.setObjectName(QStringLiteral("osc_b_unison"));
	m_oscBDetune.setObjectName(QStringLiteral("osc_b_detune"));
	m_oscBSpread.setObjectName(QStringLiteral("osc_b_spread"));
	m_oscBLevel.setObjectName(QStringLiteral("osc_b_level"));

	m_subLevel.setObjectName(QStringLiteral("sub_level"));
	m_subOctave.setObjectName(QStringLiteral("sub_oct"));
	m_noiseLevel.setObjectName(QStringLiteral("noise_level"));

	m_morphX.setObjectName(QStringLiteral("morph_x"));
	m_morphY.setObjectName(QStringLiteral("morph_y"));
	m_morphMode.setObjectName(QStringLiteral("morph_mode"));

	m_wseqEnabled.setObjectName(QStringLiteral("wseq_on"));
	m_wseqSteps.setObjectName(QStringLiteral("wseq_steps"));
	m_wseqRate.setObjectName(QStringLiteral("wseq_rate"));
	m_wseqGlide.setObjectName(QStringLiteral("wseq_glide"));
	m_wseqTarget.setObjectName(QStringLiteral("wseq_target"));

	m_filterMode.setObjectName(QStringLiteral("filter_mode"));
	m_filterCutoff.setObjectName(QStringLiteral("filter_cutoff"));
	m_filterRes.setObjectName(QStringLiteral("filter_res"));
	m_filterDrive.setObjectName(QStringLiteral("filter_drive"));
	m_filterKeytrack.setObjectName(QStringLiteral("filter_keytrack"));
	m_filterEnvAmt.setObjectName(QStringLiteral("filter_env_amt"));

	m_ampAttack.setObjectName(QStringLiteral("amp_attack"));
	m_ampDecay.setObjectName(QStringLiteral("amp_decay"));
	m_ampSustain.setObjectName(QStringLiteral("amp_sustain"));
	m_ampRelease.setObjectName(QStringLiteral("amp_release"));

	m_modAttack.setObjectName(QStringLiteral("mod_attack"));
	m_modDecay.setObjectName(QStringLiteral("mod_decay"));
	m_modSustain.setObjectName(QStringLiteral("mod_sustain"));
	m_modRelease.setObjectName(QStringLiteral("mod_release"));
	m_modToPosA.setObjectName(QStringLiteral("mod_to_pos_a"));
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

	connect(&m_oscABank, &IntModel::dataChanged, this, [this]() { refreshBankPointer(0); });
	connect(&m_oscBBank, &IntModel::dataChanged, this, [this]() { refreshBankPointer(1); });

	refreshBankPointer(0);
	refreshBankPointer(1);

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
	if (oscSlot == 0) { m_oscABank.setValue(clamped); }
	else { m_oscBBank.setValue(clamped); }
	refreshBankPointer(oscSlot);
}

void WaveForgeInstrument::applyCustomBank(
	int oscSlot, std::shared_ptr<WaveForgeWavetableBank> bank, const QString& label, const QString& storedPath)
{
	if (!bank) { return; }
	const WaveForgeWavetableBank* rawPtr = bank.get();
	{
		QMutexLocker lock(&m_retainMutex);
		m_retainedBanks.push_back(bank);
	}
	if (oscSlot == 0)
	{
		m_customBankA = std::move(bank);
		m_customLabelA = label;
		m_customPathA = storedPath;
		m_activeBankA.store(rawPtr, std::memory_order_release);
		m_oscABank.setValue(kFactoryBankCount);
	}
	else
	{
		m_customBankB = std::move(bank);
		m_customLabelB = label;
		m_customPathB = storedPath;
		m_activeBankB.store(rawPtr, std::memory_order_release);
		m_oscBBank.setValue(kFactoryBankCount);
	}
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

	const QString label = QFileInfo(absPath).completeBaseName();
	const QString stored = PathUtil::toShortestRelative(filePath);
	applyCustomBank(oscSlot, std::move(bank), label, stored);
	return true;
}

bool WaveForgeInstrument::captureFromMonoBuffer(
	int oscSlot, const float* samples, size_t count, double sampleRate, const QString& label)
{
	if (!samples || count < 16) { return false; }
	auto bank = std::make_shared<WaveForgeWavetableBank>();
	if (!WaveForgeTableBuilder::buildBankFromAudio(samples, count, sampleRate, *bank))
	{
		return false;
	}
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

	// Occasionally swap wavetable banks on medium/wild mutations
	if (rand01(rng) < amt * 0.65f)
	{
		selectFactoryBank(0, static_cast<int>(xorshift32(rng) % static_cast<uint32_t>(kFactoryBankCount)));
	}
	if (rand01(rng) < amt * 0.70f)
	{
		selectFactoryBank(1, static_cast<int>(xorshift32(rng) % static_cast<uint32_t>(kFactoryBankCount)));
	}

	perturbFloat(m_oscAPos, amt, rng, 0.0f, 1.0f);
	perturbFloat(m_oscBPos, amt, rng, 0.0f, 1.0f);
	perturbFloat(m_oscAWarpAmt, amt * 0.85f, rng, 0.0f, 0.82f);
	perturbFloat(m_oscBWarpAmt, amt * 0.85f, rng, 0.0f, 0.78f);

	if (rand01(rng) < amt * 0.55f)
	{
		m_oscAWarpMode.setValue(static_cast<int>(xorshift32(rng) % 8u));
	}
	if (rand01(rng) < amt * 0.45f)
	{
		m_oscBWarpMode.setValue(static_cast<int>(xorshift32(rng) % 6u));
	}

	// Musical unison & detune guardrails
	if (rand01(rng) < amt * 0.5f)
	{
		static constexpr int kUnisons[4] = {1, 2, 3, 5};
		m_oscAUnison.setValue(kUnisons[xorshift32(rng) % 4u]);
	}
	perturbFloat(m_oscADetune, amt * 0.7f, rng, 0.08f, 0.65f);
	perturbFloat(m_oscASpread, amt * 0.6f, rng, 0.25f, 0.95f);

	// Keep harmonic octave intervals musical (-1, 0, +1)
	if (rand01(rng) < amt * 0.35f)
	{
		static constexpr int kOcts[3] = {-1, 0, 1};
		m_oscBOctave.setValue(kOcts[xorshift32(rng) % 3u]);
	}

	// Ensure at least one main oscillator stays clearly audible (musical guardrail)
	perturbFloat(m_oscALevel, amt * 0.5f, rng, 0.45f, 0.95f);
	perturbFloat(m_oscBLevel, amt * 0.6f, rng, 0.15f, 0.85f);
	perturbFloat(m_subLevel, amt * 0.5f, rng, 0.0f, 0.55f);

	// 2D Morph Pad X/Y
	perturbFloat(m_morphX, amt * 0.8f, rng, 0.12f, 0.88f);
	perturbFloat(m_morphY, amt * 0.8f, rng, 0.12f, 0.88f);

	// Filter within musical playable bounds (cutoff >= 240 Hz on LP so never silent)
	if (rand01(rng) < amt * 0.35f)
	{
		static constexpr int kMusicalFilters[5] = {0, 1, 4, 5, 6}; // LP12, LP24, BP12, Notch, Formant
		m_filterMode.setValue(kMusicalFilters[xorshift32(rng) % 5u]);
	}
	const float cutLog = std::log2(std::clamp(m_filterCutoff.value(), 240.0f, 16000.0f));
	const float nextCut = std::clamp(std::pow(2.0f, cutLog + (rand01(rng) * 2.0f - 1.0f) * 3.0f * amt), 260.0f, 16500.0f);
	m_filterCutoff.setValue(nextCut);
	perturbFloat(m_filterRes, amt * 0.6f, rng, 0.05f, 0.72f);
	perturbFloat(m_filterDrive, amt * 0.5f, rng, 0.0f, 9.0f);
	perturbFloat(m_filterEnvAmt, amt * 0.7f, rng, -0.5f, 0.85f);

	// Safe playable Amp & Mod envelopes
	perturbFloat(m_ampAttack, amt * 0.35f, rng, 0.002f, 0.25f);
	perturbFloat(m_ampDecay, amt * 0.45f, rng, 0.12f, 1.4f);
	perturbFloat(m_ampSustain, amt * 0.45f, rng, 0.25f, 0.92f);
	perturbFloat(m_ampRelease, amt * 0.45f, rng, 0.08f, 1.2f);
	perturbFloat(m_modDecay, amt * 0.5f, rng, 0.08f, 1.5f);
	perturbFloat(m_modToPosA, amt * 0.65f, rng, -0.6f, 0.75f);

	// Mutate Wave Sequencer steps (pentatonic intervals if pitch changes)
	static constexpr float kPentatonic[6] = {0.0f, 0.0f, 3.0f, 5.0f, 7.0f, 12.0f};
	for (int s = 0; s < kSeqSteps; ++s)
	{
		perturbFloat(*m_wseqWave[static_cast<size_t>(s)], amt, rng, 0.05f, 0.95f);
		if (m_wseqEnabled.value() && rand01(rng) < amt * 0.4f)
		{
			m_wseqPitch[static_cast<size_t>(s)]->setValue(kPentatonic[xorshift32(rng) % 6u]);
		}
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
	const size_t head = m_eventHead.load(std::memory_order_relaxed);
	const size_t next = (head + 1) & kQueueMask;
	if (next == m_eventTail.load(std::memory_order_acquire))
	{
		return; // Queue full; drop cleanly without blocking
	}
	m_eventQueue[head] = ev;
	m_eventHead.store(next, std::memory_order_release);
}

void WaveForgeInstrument::playNote(NotePlayHandle* n, SampleFrame*)
{
	if (!n || n->isMasterNote() || (n->hasParent() && n->isReleased()))
	{
		return;
	}

	if (!n->m_pluginData)
	{
		uint32_t tag = m_nextVoiceTag.fetch_add(1, std::memory_order_relaxed) & 0x7FFFFFFFu;
		if (tag == 0) { tag = m_nextVoiceTag.fetch_add(1, std::memory_order_relaxed) & 0x7FFFFFFFu; }
		if (tag == 0) { tag = 1; }
		n->m_pluginData = reinterpret_cast<void*>(static_cast<uintptr_t>(tag));

		const float vel = std::clamp(static_cast<float>(n->getVolume()) / 100.0f, 0.02f, 1.0f);
		const float pan = std::clamp(static_cast<float>(n->getPanning()) / 100.0f, -1.0f, 1.0f);
		pushEvent(NoteEvent{EventType::NoteOn, tag, n->frequency(), vel, pan});
		return;
	}

	const uintptr_t raw = reinterpret_cast<uintptr_t>(n->m_pluginData);
	const uint32_t tag = static_cast<uint32_t>(raw & 0x7FFFFFFFu);
	const bool alreadyReleased = (raw & kReleasedTagBit) != 0;

	if (n->isReleased() && !alreadyReleased
		&& (!n->instrumentTrack() || !n->instrumentTrack()->isSustainPedalPressed()))
	{
		n->m_pluginData = reinterpret_cast<void*>(raw | kReleasedTagBit);
		pushEvent(NoteEvent{EventType::NoteOff, tag, n->frequency(), 0.0f, 0.0f});
	}
	else if (!alreadyReleased)
	{
		pushEvent(NoteEvent{EventType::Pitch, tag, n->frequency(), 0.0f, 0.0f});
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
		pushEvent(NoteEvent{EventType::NoteOff, tag, 0.0f, 0.0f, 0.0f});
	}
	n->m_pluginData = nullptr;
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

	// Drain lock-free note events
	size_t tail = m_eventTail.load(std::memory_order_relaxed);
	const size_t head = m_eventHead.load(std::memory_order_acquire);
	while (tail != head)
	{
		const NoteEvent& ev = m_eventQueue[tail];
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
		}
		tail = (tail + 1) & kQueueMask;
	}
	m_eventTail.store(tail, std::memory_order_release);

	WaveForgeDsp::Params p;
	p.bankA = m_activeBankA.load(std::memory_order_acquire);
	p.oscAPos = m_oscAPos.value();
	p.oscAWarpMode = static_cast<WaveForgeWarpMode>(std::clamp(m_oscAWarpMode.value(), 0, 7));
	p.oscAWarpAmt = m_oscAWarpAmt.value();
	p.oscAOctave = static_cast<int>(std::lround(m_oscAOctave.value()));
	p.oscASemi = static_cast<int>(std::lround(m_oscASemi.value()));
	p.oscAUnison = static_cast<int>(std::lround(m_oscAUnison.value()));
	p.oscADetune = m_oscADetune.value();
	p.oscASpread = m_oscASpread.value();
	p.oscALevel = m_oscALevel.value();

	p.bankB = m_activeBankB.load(std::memory_order_acquire);
	p.oscBPos = m_oscBPos.value();
	p.oscBWarpMode = static_cast<WaveForgeWarpMode>(std::clamp(m_oscBWarpMode.value(), 0, 5));
	p.oscBWarpAmt = m_oscBWarpAmt.value();
	p.oscBOctave = static_cast<int>(std::lround(m_oscBOctave.value()));
	p.oscBSemi = static_cast<int>(std::lround(m_oscBSemi.value()));
	p.oscBUnison = static_cast<int>(std::lround(m_oscBUnison.value()));
	p.oscBDetune = m_oscBDetune.value();
	p.oscBSpread = m_oscBSpread.value();
	p.oscBLevel = m_oscBLevel.value();

	p.subLevel = m_subLevel.value();
	p.subOctave = m_subOctave.value();
	p.noiseLevel = m_noiseLevel.value();

	p.morphX = m_morphX.value();
	p.morphY = m_morphY.value();
	p.morphMode = static_cast<WaveForgeMorphMode>(std::clamp(m_morphMode.value(), 0, 2));

	p.wseqEnabled = m_wseqEnabled.value();
	p.wseqSteps = m_wseqSteps.value();
	p.wseqRateIdx = m_wseqRate.value();
	p.wseqGlide = m_wseqGlide.value();
	p.wseqTarget = static_cast<WaveForgeSeqTarget>(std::clamp(m_wseqTarget.value(), 0, 3));
	for (int s = 0; s < kSeqSteps; ++s)
	{
		p.wseqWave[static_cast<size_t>(s)] = m_wseqWave[static_cast<size_t>(s)]->value();
		p.wseqPitch[static_cast<size_t>(s)] = m_wseqPitch[static_cast<size_t>(s)]->value();
	}

	p.filterMode = static_cast<WaveForgeFilterMode>(std::clamp(m_filterMode.value(), 0, 6));
	p.filterCutoffHz = m_filterCutoff.value();
	p.filterRes = m_filterRes.value();
	p.filterDriveDb = m_filterDrive.value();
	p.filterKeytrack = m_filterKeytrack.value();
	p.filterEnvAmt = m_filterEnvAmt.value();

	p.ampAttackSec = m_ampAttack.value();
	p.ampDecaySec = m_ampDecay.value();
	p.ampSustain = m_ampSustain.value();
	p.ampReleaseSec = m_ampRelease.value();

	p.modAttackSec = m_modAttack.value();
	p.modDecaySec = m_modDecay.value();
	p.modSustain = m_modSustain.value();
	p.modReleaseSec = m_modRelease.value();
	p.modToPosA = m_modToPosA.value();

	p.masterGainDb = m_masterGain.value();
	if (instrumentTrack())
	{
		p.pitchBendSemis = instrumentTrack()->pitchModel()->value() * 0.01f;
	}

	m_dsp.render(workingBuffer, static_cast<int>(frames), sr, bpm, p);
}

void WaveForgeInstrument::saveSettings(QDomDocument& doc, QDomElement& el)
{
	m_oscABank.saveSettings(doc, el, "osc_a_bank");
	m_oscAPos.saveSettings(doc, el, "osc_a_pos");
	m_oscAWarpMode.saveSettings(doc, el, "osc_a_warp_mode");
	m_oscAWarpAmt.saveSettings(doc, el, "osc_a_warp");
	m_oscAOctave.saveSettings(doc, el, "osc_a_oct");
	m_oscASemi.saveSettings(doc, el, "osc_a_semi");
	m_oscAUnison.saveSettings(doc, el, "osc_a_unison");
	m_oscADetune.saveSettings(doc, el, "osc_a_detune");
	m_oscASpread.saveSettings(doc, el, "osc_a_spread");
	m_oscALevel.saveSettings(doc, el, "osc_a_level");

	m_oscBBank.saveSettings(doc, el, "osc_b_bank");
	m_oscBPos.saveSettings(doc, el, "osc_b_pos");
	m_oscBWarpMode.saveSettings(doc, el, "osc_b_warp_mode");
	m_oscBWarpAmt.saveSettings(doc, el, "osc_b_warp");
	m_oscBOctave.saveSettings(doc, el, "osc_b_oct");
	m_oscBSemi.saveSettings(doc, el, "osc_b_semi");
	m_oscBUnison.saveSettings(doc, el, "osc_b_unison");
	m_oscBDetune.saveSettings(doc, el, "osc_b_detune");
	m_oscBSpread.saveSettings(doc, el, "osc_b_spread");
	m_oscBLevel.saveSettings(doc, el, "osc_b_level");

	m_subLevel.saveSettings(doc, el, "sub_level");
	m_subOctave.saveSettings(doc, el, "sub_oct");
	m_noiseLevel.saveSettings(doc, el, "noise_level");

	m_morphX.saveSettings(doc, el, "morph_x");
	m_morphY.saveSettings(doc, el, "morph_y");
	m_morphMode.saveSettings(doc, el, "morph_mode");

	m_wseqEnabled.saveSettings(doc, el, "wseq_on");
	m_wseqSteps.saveSettings(doc, el, "wseq_steps");
	m_wseqRate.saveSettings(doc, el, "wseq_rate");
	m_wseqGlide.saveSettings(doc, el, "wseq_glide");
	m_wseqTarget.saveSettings(doc, el, "wseq_target");
	for (int s = 0; s < kSeqSteps; ++s)
	{
		m_wseqWave[static_cast<size_t>(s)]->saveSettings(doc, el, QStringLiteral("wseq_wave_%1").arg(s));
		m_wseqPitch[static_cast<size_t>(s)]->saveSettings(doc, el, QStringLiteral("wseq_pitch_%1").arg(s));
	}

	m_filterMode.saveSettings(doc, el, "filter_mode");
	m_filterCutoff.saveSettings(doc, el, "filter_cutoff");
	m_filterRes.saveSettings(doc, el, "filter_res");
	m_filterDrive.saveSettings(doc, el, "filter_drive");
	m_filterKeytrack.saveSettings(doc, el, "filter_keytrack");
	m_filterEnvAmt.saveSettings(doc, el, "filter_env_amt");

	m_ampAttack.saveSettings(doc, el, "amp_attack");
	m_ampDecay.saveSettings(doc, el, "amp_decay");
	m_ampSustain.saveSettings(doc, el, "amp_sustain");
	m_ampRelease.saveSettings(doc, el, "amp_release");

	m_modAttack.saveSettings(doc, el, "mod_attack");
	m_modDecay.saveSettings(doc, el, "mod_decay");
	m_modSustain.saveSettings(doc, el, "mod_sustain");
	m_modRelease.saveSettings(doc, el, "mod_release");
	m_modToPosA.saveSettings(doc, el, "mod_to_pos_a");
	m_masterGain.saveSettings(doc, el, "master_gain");

	if (!m_customPathA.isEmpty()) { el.setAttribute(QStringLiteral("custom_path_a"), m_customPathA); }
	if (!m_customPathB.isEmpty()) { el.setAttribute(QStringLiteral("custom_path_b"), m_customPathB); }
}

void WaveForgeInstrument::loadSettings(const QDomElement& el)
{
	m_oscABank.loadSettings(el, "osc_a_bank");
	m_oscAPos.loadSettings(el, "osc_a_pos");
	m_oscAWarpMode.loadSettings(el, "osc_a_warp_mode");
	m_oscAWarpAmt.loadSettings(el, "osc_a_warp");
	m_oscAOctave.loadSettings(el, "osc_a_oct");
	m_oscASemi.loadSettings(el, "osc_a_semi");
	m_oscAUnison.loadSettings(el, "osc_a_unison");
	m_oscADetune.loadSettings(el, "osc_a_detune");
	m_oscASpread.loadSettings(el, "osc_a_spread");
	m_oscALevel.loadSettings(el, "osc_a_level");

	m_oscBBank.loadSettings(el, "osc_b_bank");
	m_oscBPos.loadSettings(el, "osc_b_pos");
	m_oscBWarpMode.loadSettings(el, "osc_b_warp_mode");
	m_oscBWarpAmt.loadSettings(el, "osc_b_warp");
	m_oscBOctave.loadSettings(el, "osc_b_oct");
	m_oscBSemi.loadSettings(el, "osc_b_semi");
	m_oscBUnison.loadSettings(el, "osc_b_unison");
	m_oscBDetune.loadSettings(el, "osc_b_detune");
	m_oscBSpread.loadSettings(el, "osc_b_spread");
	m_oscBLevel.loadSettings(el, "osc_b_level");

	m_subLevel.loadSettings(el, "sub_level");
	m_subOctave.loadSettings(el, "sub_oct");
	m_noiseLevel.loadSettings(el, "noise_level");

	m_morphX.loadSettings(el, "morph_x");
	m_morphY.loadSettings(el, "morph_y");
	m_morphMode.loadSettings(el, "morph_mode");

	m_wseqEnabled.loadSettings(el, "wseq_on");
	m_wseqSteps.loadSettings(el, "wseq_steps");
	m_wseqRate.loadSettings(el, "wseq_rate");
	m_wseqGlide.loadSettings(el, "wseq_glide");
	m_wseqTarget.loadSettings(el, "wseq_target");
	for (int s = 0; s < kSeqSteps; ++s)
	{
		m_wseqWave[static_cast<size_t>(s)]->loadSettings(el, QStringLiteral("wseq_wave_%1").arg(s));
		m_wseqPitch[static_cast<size_t>(s)]->loadSettings(el, QStringLiteral("wseq_pitch_%1").arg(s));
	}

	m_filterMode.loadSettings(el, "filter_mode");
	m_filterCutoff.loadSettings(el, "filter_cutoff");
	m_filterRes.loadSettings(el, "filter_res");
	m_filterDrive.loadSettings(el, "filter_drive");
	m_filterKeytrack.loadSettings(el, "filter_keytrack");
	m_filterEnvAmt.loadSettings(el, "filter_env_amt");

	m_ampAttack.loadSettings(el, "amp_attack");
	m_ampDecay.loadSettings(el, "amp_decay");
	m_ampSustain.loadSettings(el, "amp_sustain");
	m_ampRelease.loadSettings(el, "amp_release");

	m_modAttack.loadSettings(el, "mod_attack");
	m_modDecay.loadSettings(el, "mod_decay");
	m_modSustain.loadSettings(el, "mod_sustain");
	m_modRelease.loadSettings(el, "mod_release");
	m_modToPosA.loadSettings(el, "mod_to_pos_a");
	m_masterGain.loadSettings(el, "master_gain");

	const QString customA = el.attribute(QStringLiteral("custom_path_a"));
	if (!customA.isEmpty()) { loadWavetableFile(0, customA); }
	else { refreshBankPointer(0); }

	const QString customB = el.attribute(QStringLiteral("custom_path_b"));
	if (!customB.isEmpty()) { loadWavetableFile(1, customB); }
	else { refreshBankPointer(1); }
}

void WaveForgeInstrument::loadFile(const QString& file)
{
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
