/*
 * VocoderControls.cpp - Automatable models and presets for Vocoder plugin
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

#include "VocoderControls.h"

#include <algorithm>
#include <cmath>

#include <QDomElement>
#include <QSignalBlocker>

#include "VocoderEffect.h"
#include "VocoderView.h"

namespace lmms
{

VocoderControls::VocoderControls(VocoderEffect* effect)
	: EffectControls(effect)
	, m_effect(effect)
	, m_routingMode(0, 0, 3, this, tr("Routing Source"))
	, m_bandCountIdx(1, 0, 3, this, tr("Band Count"))
	, m_freeze(false, this, tr("Spectral Freeze"))
	, m_formant(0.0f, -12.0f, 12.0f, 0.25f, this, tr("Formant Shift"))
	, m_bandwidth(1.0f, 0.5f, 4.0f, 0.05f, this, tr("Bandwidth Q"))
	, m_attack(4.0f, 1.0f, 80.0f, 0.5f, this, tr("Attack"))
	, m_release(38.0f, 5.0f, 500.0f, 1.0f, this, tr("Release"))
	, m_sibilance(35.0f, 0.0f, 100.0f, 1.0f, this, tr("Sibilance"))
	, m_spread(35.0f, 0.0f, 100.0f, 1.0f, this, tr("Stereo Spread"))
	, m_drive(2.0f, 0.0f, 18.0f, 0.2f, this, tr("Drive"))
	, m_outputGain(0.0f, -12.0f, 12.0f, 0.2f, this, tr("Output Gain"))
	, m_carrierWave(0, 0, 3, this, tr("Carrier Wave"))
	, m_pitchMode(0, 0, 1, this, tr("Pitch Mode"))
	, m_rootKey(0, 0, 11, this, tr("Root Key"))
	, m_chordType(2, 0, 8, this, tr("Chord Type"))
	, m_scaleType(1, 0, 4, this, tr("Scale Type"))
	, m_carrierDetune(35.0f, 0.0f, 100.0f, 1.0f, this, tr("Carrier Detune"))
{
	m_formant.setCenterValue(0.0f);
	m_attack.setScaleLogarithmic(true);
	m_release.setScaleLogarithmic(true);
	m_outputGain.setCenterValue(0.0f);

	for (int b = 0; b < VocoderDsp::kMaxBands; ++b)
	{
		m_bandEqDb[static_cast<size_t>(b)] = std::make_unique<FloatModel>(
			0.0f, -24.0f, 12.0f, 0.5f, this, tr("Band %1 EQ").arg(b + 1));
		m_bandEqDb[static_cast<size_t>(b)]->setCenterValue(0.0f);
		connect(m_bandEqDb[static_cast<size_t>(b)].get(), &Model::dataChanged,
			this, &VocoderControls::parametersChanged);
	}

	connect(&m_routingMode, &Model::dataChanged, this, &VocoderControls::parametersChanged);
	connect(&m_bandCountIdx, &Model::dataChanged, this, &VocoderControls::parametersChanged);
	connect(&m_freeze, &Model::dataChanged, this, &VocoderControls::parametersChanged);
	connect(&m_carrierWave, &Model::dataChanged, this, &VocoderControls::parametersChanged);
	connect(&m_pitchMode, &Model::dataChanged, this, &VocoderControls::parametersChanged);
	connect(&m_rootKey, &Model::dataChanged, this, &VocoderControls::parametersChanged);
	connect(&m_chordType, &Model::dataChanged, this, &VocoderControls::parametersChanged);
	connect(&m_scaleType, &Model::dataChanged, this, &VocoderControls::parametersChanged);
}

int VocoderControls::bandCount() const
{
	static constexpr int kCounts[4] = {8, 16, 24, 32};
	return kCounts[std::clamp(m_bandCountIdx.value(), 0, 3)];
}

float VocoderControls::bandEqDb(int band) const
{
	const int idx = std::clamp(band, 0, VocoderDsp::kMaxBands - 1);
	return m_bandEqDb[static_cast<size_t>(idx)]->value();
}

float VocoderControls::activeBandEqDb(int activeBand) const
{
	const int numBands = bandCount();
	if (numBands <= 0) { return 0.0f; }
	const int b = std::clamp(activeBand, 0, numBands - 1);
	const int s0 = (b * VocoderDsp::kMaxBands) / numBands;
	const int s1 = std::min(VocoderDsp::kMaxBands, std::max(s0 + 1, ((b + 1) * VocoderDsp::kMaxBands) / numBands));
	float sum = 0.0f;
	int count = 0;
	for (int k = s0; k < s1; ++k)
	{
		sum += std::clamp(m_bandEqDb[static_cast<size_t>(k)]->value(), -24.0f, 12.0f);
		++count;
	}
	return (count > 0) ? (sum / static_cast<float>(count)) : 0.0f;
}

FloatModel& VocoderControls::bandEqModel(int band)
{
	const int idx = std::clamp(band, 0, VocoderDsp::kMaxBands - 1);
	return *m_bandEqDb[static_cast<size_t>(idx)];
}

const FloatModel& VocoderControls::bandEqModel(int band) const
{
	const int idx = std::clamp(band, 0, VocoderDsp::kMaxBands - 1);
	return *m_bandEqDb[static_cast<size_t>(idx)];
}

void VocoderControls::setBandEqFlat()
{
	for (auto& m : m_bandEqDb)
	{
		QSignalBlocker b(m.get());
		m->setValue(0.0f);
	}
	emit parametersChanged();
}

void VocoderControls::setBandEqVocalClarity()
{
	for (int b = 0; b < VocoderDsp::kMaxBands; ++b)
	{
		const float norm = static_cast<float>(b) / static_cast<float>(VocoderDsp::kMaxBands - 1);
		// Slight mud dip around 0.2, crisp presence boost around 0.65..0.85
		float db = 0.0f;
		db -= 3.5f * std::exp(-std::pow((norm - 0.18f) / 0.12f, 2.0f));
		db += 5.5f * std::exp(-std::pow((norm - 0.72f) / 0.18f, 2.0f));
		QSignalBlocker blk(m_bandEqDb[static_cast<size_t>(b)].get());
		m_bandEqDb[static_cast<size_t>(b)]->setValue(std::clamp(db, -24.0f, 12.0f));
	}
	emit parametersChanged();
}

void VocoderControls::setBandEqBrightTilt()
{
	for (int b = 0; b < VocoderDsp::kMaxBands; ++b)
	{
		const float norm = static_cast<float>(b) / static_cast<float>(VocoderDsp::kMaxBands - 1);
		const float db = (norm - 0.5f) * 10.0f;
		QSignalBlocker blk(m_bandEqDb[static_cast<size_t>(b)].get());
		m_bandEqDb[static_cast<size_t>(b)]->setValue(std::clamp(db, -24.0f, 12.0f));
	}
	emit parametersChanged();
}

void VocoderControls::setBandEqSmile()
{
	for (int b = 0; b < VocoderDsp::kMaxBands; ++b)
	{
		const float norm = static_cast<float>(b) / static_cast<float>(VocoderDsp::kMaxBands - 1);
		const float db = 5.0f * std::cos(norm * 6.2831853f) - 1.0f;
		QSignalBlocker blk(m_bandEqDb[static_cast<size_t>(b)].get());
		m_bandEqDb[static_cast<size_t>(b)]->setValue(std::clamp(db, -24.0f, 12.0f));
	}
	emit parametersChanged();
}

void VocoderControls::applyPreset(int presetIndex)
{
	QSignalBlocker selfBlk(this);
	switch (presetIndex)
	{
		case 0: // Classic Robot (16-Band)
			m_bandCountIdx.setValue(1);
			m_formant.setValue(0.0f);
			m_bandwidth.setValue(1.05f);
			m_attack.setValue(3.5f);
			m_release.setValue(32.0f);
			m_sibilance.setValue(32.0f);
			m_spread.setValue(20.0f);
			m_drive.setValue(3.0f);
			m_outputGain.setValue(0.0f);
			m_carrierWave.setValue(static_cast<int>(VocoderCarrierWave::Pulse));
			m_chordType.setValue(static_cast<int>(VocoderChordType::OctaveFifth));
			setBandEqVocalClarity();
			break;
		case 1: // Daft Punk SuperSaw
			m_bandCountIdx.setValue(1);
			m_formant.setValue(1.0f);
			m_bandwidth.setValue(0.95f);
			m_attack.setValue(3.0f);
			m_release.setValue(35.0f);
			m_sibilance.setValue(42.0f);
			m_spread.setValue(55.0f);
			m_drive.setValue(4.5f);
			m_outputGain.setValue(0.0f);
			m_carrierWave.setValue(static_cast<int>(VocoderCarrierWave::SuperSaw));
			m_chordType.setValue(static_cast<int>(VocoderChordType::Maj7));
			m_carrierDetune.setValue(42.0f);
			setBandEqBrightTilt();
			break;
		case 2: // Lush Stereo Choir (32-Band)
			m_bandCountIdx.setValue(3);
			m_formant.setValue(0.0f);
			m_bandwidth.setValue(1.15f);
			m_attack.setValue(12.0f);
			m_release.setValue(120.0f);
			m_sibilance.setValue(25.0f);
			m_spread.setValue(85.0f);
			m_drive.setValue(1.5f);
			m_outputGain.setValue(0.5f);
			m_carrierWave.setValue(static_cast<int>(VocoderCarrierWave::ChordPad));
			m_chordType.setValue(static_cast<int>(VocoderChordType::Minor));
			m_carrierDetune.setValue(50.0f);
			setBandEqFlat();
			break;
		case 3: // Deep Monster Formant
			m_bandCountIdx.setValue(2);
			m_formant.setValue(-5.5f);
			m_bandwidth.setValue(1.1f);
			m_attack.setValue(6.0f);
			m_release.setValue(65.0f);
			m_sibilance.setValue(18.0f);
			m_spread.setValue(30.0f);
			m_drive.setValue(6.5f);
			m_outputGain.setValue(0.5f);
			m_carrierWave.setValue(static_cast<int>(VocoderCarrierWave::ChordPad));
			m_chordType.setValue(static_cast<int>(VocoderChordType::Unison));
			setBandEqSmile();
			break;
		case 4: // Crisp Whisper
			m_bandCountIdx.setValue(2);
			m_formant.setValue(2.5f);
			m_bandwidth.setValue(0.90f);
			m_attack.setValue(2.5f);
			m_release.setValue(28.0f);
			m_sibilance.setValue(65.0f);
			m_spread.setValue(60.0f);
			m_drive.setValue(1.0f);
			m_outputGain.setValue(0.5f);
			m_carrierWave.setValue(static_cast<int>(VocoderCarrierWave::WhisperNoise));
			setBandEqBrightTilt();
			break;
		case 5: // 8-Bit Retro Talkbox (8-Band)
			m_bandCountIdx.setValue(0);
			m_formant.setValue(0.0f);
			m_bandwidth.setValue(1.45f);
			m_attack.setValue(2.0f);
			m_release.setValue(25.0f);
			m_sibilance.setValue(24.0f);
			m_spread.setValue(10.0f);
			m_drive.setValue(6.0f);
			m_outputGain.setValue(0.0f);
			m_carrierWave.setValue(static_cast<int>(VocoderCarrierWave::Pulse));
			m_chordType.setValue(static_cast<int>(VocoderChordType::Unison));
			setBandEqFlat();
			break;
		case 6: // Auto-Harmony Vocals (Internal Carrier)
			m_routingMode.setValue(static_cast<int>(VocoderRoutingMode::InternalCarrier));
			m_bandCountIdx.setValue(2);
			m_formant.setValue(0.0f);
			m_bandwidth.setValue(1.0f);
			m_attack.setValue(4.0f);
			m_release.setValue(45.0f);
			m_sibilance.setValue(40.0f);
			m_spread.setValue(65.0f);
			m_drive.setValue(2.5f);
			m_outputGain.setValue(0.0f);
			m_carrierWave.setValue(static_cast<int>(VocoderCarrierWave::SuperSaw));
			m_pitchMode.setValue(static_cast<int>(VocoderPitchMode::AutoTrack));
			m_chordType.setValue(static_cast<int>(VocoderChordType::Major));
			m_scaleType.setValue(1);
			m_carrierDetune.setValue(40.0f);
			setBandEqVocalClarity();
			break;
		case 7: // Djesse Jazz Maj9 Choir (32-Band Lush Auto-Harmony)
			m_routingMode.setValue(static_cast<int>(VocoderRoutingMode::InternalCarrier));
			m_bandCountIdx.setValue(3); // 32-Band HQ
			m_formant.setValue(0.0f);
			m_bandwidth.setValue(1.05f);
			m_attack.setValue(7.0f);
			m_release.setValue(65.0f);
			m_sibilance.setValue(45.0f);
			m_spread.setValue(80.0f);
			m_drive.setValue(1.0f);
			m_outputGain.setValue(0.5f);
			m_carrierWave.setValue(static_cast<int>(VocoderCarrierWave::ChordPad));
			m_pitchMode.setValue(static_cast<int>(VocoderPitchMode::AutoTrack));
			m_chordType.setValue(static_cast<int>(VocoderChordType::Maj9));
			m_scaleType.setValue(1);
			m_carrierDetune.setValue(38.0f);
			setBandEqVocalClarity();
			break;
		default:
			break;
	}
	selfBlk.unblock();
	emit parametersChanged();
}

void VocoderControls::saveSettings(QDomDocument& doc, QDomElement& parent)
{
	m_routingMode.saveSettings(doc, parent, "routing_mode");
	m_bandCountIdx.saveSettings(doc, parent, "band_count_idx");
	m_freeze.saveSettings(doc, parent, "freeze");
	m_formant.saveSettings(doc, parent, "formant");
	m_bandwidth.saveSettings(doc, parent, "bandwidth");
	m_attack.saveSettings(doc, parent, "attack");
	m_release.saveSettings(doc, parent, "release");
	m_sibilance.saveSettings(doc, parent, "sibilance");
	m_spread.saveSettings(doc, parent, "spread");
	m_drive.saveSettings(doc, parent, "drive");
	m_outputGain.saveSettings(doc, parent, "output_gain");

	m_carrierWave.saveSettings(doc, parent, "carrier_wave");
	m_pitchMode.saveSettings(doc, parent, "pitch_mode");
	m_rootKey.saveSettings(doc, parent, "root_key");
	m_chordType.saveSettings(doc, parent, "chord_type");
	m_scaleType.saveSettings(doc, parent, "scale_type");
	m_carrierDetune.saveSettings(doc, parent, "carrier_detune");

	for (int b = 0; b < VocoderDsp::kMaxBands; ++b)
	{
		m_bandEqDb[static_cast<size_t>(b)]->saveSettings(doc, parent, QStringLiteral("band_eq_%1").arg(b));
	}
}

void VocoderControls::loadSettings(const QDomElement& parent)
{
	QSignalBlocker selfBlk(this);
	m_routingMode.loadSettings(parent, "routing_mode");
	m_bandCountIdx.loadSettings(parent, "band_count_idx");
	m_freeze.loadSettings(parent, "freeze");
	m_formant.loadSettings(parent, "formant");
	m_bandwidth.loadSettings(parent, "bandwidth");
	m_attack.loadSettings(parent, "attack");
	m_release.loadSettings(parent, "release");
	m_sibilance.loadSettings(parent, "sibilance");
	m_spread.loadSettings(parent, "spread");
	m_drive.loadSettings(parent, "drive");
	m_outputGain.loadSettings(parent, "output_gain");

	m_carrierWave.loadSettings(parent, "carrier_wave");
	m_pitchMode.loadSettings(parent, "pitch_mode");
	m_rootKey.loadSettings(parent, "root_key");
	m_chordType.loadSettings(parent, "chord_type");
	m_scaleType.loadSettings(parent, "scale_type");
	m_carrierDetune.loadSettings(parent, "carrier_detune");

	for (int b = 0; b < VocoderDsp::kMaxBands; ++b)
	{
		m_bandEqDb[static_cast<size_t>(b)]->loadSettings(parent, QStringLiteral("band_eq_%1").arg(b));
	}
	selfBlk.unblock();
	emit parametersChanged();
}

gui::EffectControlDialog* VocoderControls::createView()
{
	return new gui::VocoderView(this);
}

} // namespace lmms
