/*
 * ParametricEqControls.cpp - Automatable models for the 8-band Dynamic Visual Parametric EQ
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

#include "ParametricEqControls.h"

#include <QDomElement>

#include "ParametricEqEffect.h"
#include "ParametricEqView.h"

namespace lmms
{

namespace
{

struct BandDefault
{
	bool enabled;
	EqBandType type;
	float freq;
	float gain;
	float q;
	int slope;
};

constexpr std::array<BandDefault, ParametricEqControls::kNumBands> kDefaults = {{
	{false, EqBandType::HighPass,  30.0f,    0.0f, 0.707f, 0},
	{false, EqBandType::LowShelf,  80.0f,    0.0f, 0.707f, 0},
	{false, EqBandType::Bell,      220.0f,   0.0f, 1.0f,   0},
	{false, EqBandType::Bell,      650.0f,   0.0f, 1.0f,   0},
	{false, EqBandType::Bell,      1600.0f,  0.0f, 1.0f,   0},
	{false, EqBandType::Bell,      4200.0f,  0.0f, 1.0f,   0},
	{false, EqBandType::HighShelf, 10000.0f, 0.0f, 0.707f, 0},
	{false, EqBandType::LowPass,   18000.0f, 0.0f, 0.707f, 0},
}};

} // namespace

ParametricEqControls::ParametricEqControls(ParametricEqEffect* effect)
	: EffectControls(effect)
	, m_effect(effect)
	, m_outputGain(0.0f, -24.0f, 24.0f, 0.1f, this, tr("Output Gain"))
	, m_showPreSpectrum(true, this, tr("Pre Spectrum"))
	, m_showPostSpectrum(true, this, tr("Post Spectrum"))
	, m_globalScale(100.0f, -100.0f, 200.0f, 1.0f, this, tr("EQ Scale"))
	, m_autoGain(false, this, tr("Auto Gain"))
	, m_spectrumTilt(true, this, tr("Spectrum Tilt"))
	, m_noteSnap(false, this, tr("Note Snap"))
{
	for (int i = 0; i < kNumBands; ++i)
	{
		const auto& def = kDefaults[static_cast<size_t>(i)];
		auto& b = m_bands[static_cast<size_t>(i)];
		const int num = i + 1;

		b.enabled = std::make_unique<BoolModel>(def.enabled, this, tr("Band %1 Active").arg(num));
		b.type = std::make_unique<IntModel>(static_cast<int>(def.type), 0, kEqBandTypeCount - 1, this, tr("Band %1 Type").arg(num));
		b.freq = std::make_unique<FloatModel>(def.freq, 20.0f, 20000.0f, 0.1f, this, tr("Band %1 Freq").arg(num));
		b.freq->setScaleLogarithmic(true);
		b.gain = std::make_unique<FloatModel>(def.gain, -24.0f, 24.0f, 0.05f, this, tr("Band %1 Gain").arg(num));
		b.q = std::make_unique<FloatModel>(def.q, 0.1f, 18.0f, 0.01f, this, tr("Band %1 Q").arg(num));
		b.q->setScaleLogarithmic(true);
		b.slope = std::make_unique<IntModel>(def.slope, 0, 3, this, tr("Band %1 Slope").arg(num));
		b.stereoMode = std::make_unique<IntModel>(0, 0, kEqStereoModeCount - 1, this, tr("Band %1 Mode").arg(num));
		b.dynRange = std::make_unique<FloatModel>(0.0f, -18.0f, 18.0f, 0.1f, this, tr("Band %1 Dyn Range").arg(num));
		b.dynThreshold = std::make_unique<FloatModel>(-18.0f, -60.0f, 0.0f, 0.5f, this, tr("Band %1 Dyn Thresh").arg(num));
		b.dynSpeed = std::make_unique<IntModel>(static_cast<int>(EqDynamicSpeed::Medium), 0, 2, this, tr("Band %1 Dyn Speed").arg(num));

		connect(b.enabled.get(), &Model::dataChanged, this, &ParametricEqControls::parametersChanged);
		connect(b.type.get(), &Model::dataChanged, this, &ParametricEqControls::parametersChanged);
		connect(b.freq.get(), &Model::dataChanged, this, &ParametricEqControls::parametersChanged);
		connect(b.gain.get(), &Model::dataChanged, this, &ParametricEqControls::parametersChanged);
		connect(b.q.get(), &Model::dataChanged, this, &ParametricEqControls::parametersChanged);
		connect(b.slope.get(), &Model::dataChanged, this, &ParametricEqControls::parametersChanged);
		connect(b.stereoMode.get(), &Model::dataChanged, this, &ParametricEqControls::parametersChanged);
		connect(b.dynRange.get(), &Model::dataChanged, this, &ParametricEqControls::parametersChanged);
		connect(b.dynThreshold.get(), &Model::dataChanged, this, &ParametricEqControls::parametersChanged);
		connect(b.dynSpeed.get(), &Model::dataChanged, this, &ParametricEqControls::parametersChanged);
	}

	connect(&m_outputGain, &Model::dataChanged, this, &ParametricEqControls::parametersChanged);
	connect(&m_showPreSpectrum, &Model::dataChanged, this, &ParametricEqControls::parametersChanged);
	connect(&m_showPostSpectrum, &Model::dataChanged, this, &ParametricEqControls::parametersChanged);
	connect(&m_globalScale, &Model::dataChanged, this, &ParametricEqControls::parametersChanged);
	connect(&m_autoGain, &Model::dataChanged, this, &ParametricEqControls::parametersChanged);
	connect(&m_spectrumTilt, &Model::dataChanged, this, &ParametricEqControls::parametersChanged);
	connect(&m_noteSnap, &Model::dataChanged, this, &ParametricEqControls::parametersChanged);
}

void ParametricEqControls::saveSettings(QDomDocument& doc, QDomElement& parent)
{
	m_outputGain.saveSettings(doc, parent, QStringLiteral("outgain"));
	m_showPreSpectrum.saveSettings(doc, parent, QStringLiteral("showpre"));
	m_showPostSpectrum.saveSettings(doc, parent, QStringLiteral("showpost"));
	m_globalScale.saveSettings(doc, parent, QStringLiteral("scale"));
	m_autoGain.saveSettings(doc, parent, QStringLiteral("autogain"));
	m_spectrumTilt.saveSettings(doc, parent, QStringLiteral("spectilt"));
	m_noteSnap.saveSettings(doc, parent, QStringLiteral("notesnap"));

	for (int i = 0; i < kNumBands; ++i)
	{
		const auto& b = m_bands[static_cast<size_t>(i)];
		const QString pfx = QStringLiteral("b%1_").arg(i);
		b.enabled->saveSettings(doc, parent, pfx + QStringLiteral("on"));
		b.type->saveSettings(doc, parent, pfx + QStringLiteral("type"));
		b.freq->saveSettings(doc, parent, pfx + QStringLiteral("freq"));
		b.gain->saveSettings(doc, parent, pfx + QStringLiteral("gain"));
		b.q->saveSettings(doc, parent, pfx + QStringLiteral("q"));
		b.slope->saveSettings(doc, parent, pfx + QStringLiteral("slope"));
		b.stereoMode->saveSettings(doc, parent, pfx + QStringLiteral("stereo"));
		b.dynRange->saveSettings(doc, parent, pfx + QStringLiteral("dynrange"));
		b.dynThreshold->saveSettings(doc, parent, pfx + QStringLiteral("dynthresh"));
		b.dynSpeed->saveSettings(doc, parent, pfx + QStringLiteral("dynspeed"));
	}
}

void ParametricEqControls::loadSettings(const QDomElement& parent)
{
	m_outputGain.loadSettings(parent, QStringLiteral("outgain"));
	m_showPreSpectrum.loadSettings(parent, QStringLiteral("showpre"));
	m_showPostSpectrum.loadSettings(parent, QStringLiteral("showpost"));
	if (parent.hasAttribute(QStringLiteral("scale")))
	{
		m_globalScale.loadSettings(parent, QStringLiteral("scale"));
	}
	else
	{
		m_globalScale.setValue(100.0f);
	}
	if (parent.hasAttribute(QStringLiteral("autogain")))
	{
		m_autoGain.loadSettings(parent, QStringLiteral("autogain"));
	}
	else
	{
		m_autoGain.setValue(false);
	}
	if (parent.hasAttribute(QStringLiteral("spectilt")))
	{
		m_spectrumTilt.loadSettings(parent, QStringLiteral("spectilt"));
	}
	else
	{
		m_spectrumTilt.setValue(true);
	}
	if (parent.hasAttribute(QStringLiteral("notesnap")))
	{
		m_noteSnap.loadSettings(parent, QStringLiteral("notesnap"));
	}
	else
	{
		m_noteSnap.setValue(false);
	}

	for (int i = 0; i < kNumBands; ++i)
	{
		auto& b = m_bands[static_cast<size_t>(i)];
		const QString pfx = QStringLiteral("b%1_").arg(i);
		b.enabled->loadSettings(parent, pfx + QStringLiteral("on"));
		b.type->loadSettings(parent, pfx + QStringLiteral("type"));
		b.freq->loadSettings(parent, pfx + QStringLiteral("freq"));
		b.gain->loadSettings(parent, pfx + QStringLiteral("gain"));
		b.q->loadSettings(parent, pfx + QStringLiteral("q"));
		b.slope->loadSettings(parent, pfx + QStringLiteral("slope"));

		if (parent.hasAttribute(pfx + QStringLiteral("stereo")))
		{
			b.stereoMode->loadSettings(parent, pfx + QStringLiteral("stereo"));
		}
		else
		{
			b.stereoMode->setValue(0);
		}
		if (parent.hasAttribute(pfx + QStringLiteral("dynrange")))
		{
			b.dynRange->loadSettings(parent, pfx + QStringLiteral("dynrange"));
		}
		else
		{
			b.dynRange->setValue(0.0f);
		}
		if (parent.hasAttribute(pfx + QStringLiteral("dynthresh")))
		{
			b.dynThreshold->loadSettings(parent, pfx + QStringLiteral("dynthresh"));
		}
		else
		{
			b.dynThreshold->setValue(-18.0f);
		}
		if (parent.hasAttribute(pfx + QStringLiteral("dynspeed")))
		{
			b.dynSpeed->loadSettings(parent, pfx + QStringLiteral("dynspeed"));
		}
		else
		{
			b.dynSpeed->setValue(static_cast<int>(EqDynamicSpeed::Medium));
		}
	}
	emit parametersChanged();
}

gui::EffectControlDialog* ParametricEqControls::createView()
{
	return new gui::ParametricEqView(this);
}

void ParametricEqControls::resetAllBands()
{
	m_outputGain.setValue(0.0f);
	m_globalScale.setValue(100.0f);
	m_autoGain.setValue(false);
	if (m_effect)
	{
		m_effect->setSoloBand(-1);
	}
	for (int i = 0; i < kNumBands; ++i)
	{
		const auto& def = kDefaults[static_cast<size_t>(i)];
		auto& b = m_bands[static_cast<size_t>(i)];
		b.enabled->setValue(def.enabled);
		b.type->setValue(static_cast<int>(def.type));
		b.freq->setValue(def.freq);
		b.gain->setValue(def.gain);
		b.q->setValue(def.q);
		b.slope->setValue(def.slope);
		b.stereoMode->setValue(0);
		b.dynRange->setValue(0.0f);
		b.dynThreshold->setValue(-18.0f);
		b.dynSpeed->setValue(static_cast<int>(EqDynamicSpeed::Medium));
	}
	emit parametersChanged();
}

double ParametricEqControls::scaledBandGainDb(int index, double extraDynDb) const
{
	if (index < 0 || index >= kNumBands) { return 0.0; }
	const double scale = static_cast<double>(m_globalScale.value()) * 0.01;
	const double raw = static_cast<double>(m_bands[static_cast<size_t>(index)].gain->value()) * scale;
	return std::clamp(raw + extraDynDb, -24.0, 24.0);
}

double ParametricEqControls::bandMagnitudeDb(int index, double freqHz, double sampleRate, double extraDynDb) const
{
	if (index < 0 || index >= kNumBands) { return 0.0; }
	const auto& b = m_bands[static_cast<size_t>(index)];
	if (!b.enabled->value()) { return 0.0; }

	const auto type = static_cast<EqBandType>(std::clamp(b.type->value(), 0, kEqBandTypeCount - 1));
	const int stages = slopeIndexToStages(b.slope->value());
	const double gain = eqBandUsesGain(type) ? scaledBandGainDb(index, extraDynDb) : 0.0;
	const BandStageSet set = computeBandStages(
		type, sampleRate, static_cast<double>(b.freq->value()), gain, static_cast<double>(b.q->value()), stages);
	return bandStagesMagnitudeDb(set, freqHz, sampleRate);
}

double ParametricEqControls::autoGainCompensationDb(double sampleRate) const
{
	if (!m_autoGain.value()) { return 0.0; }

	// Sample 12 log-spaced perceptual anchor frequencies across the audible broadband spectrum
	static constexpr std::array<double, 12> kAnchors = {
		60.0, 100.0, 160.0, 250.0, 400.0, 630.0, 1000.0, 1600.0, 2500.0, 4000.0, 6300.0, 10000.0
	};

	double totalSumDb = 0.0;
	for (int i = 0; i < kNumBands; ++i)
	{
		const auto& b = m_bands[static_cast<size_t>(i)];
		if (!b.enabled->value()) { continue; }
		const auto type = static_cast<EqBandType>(std::clamp(b.type->value(), 0, kEqBandTypeCount - 1));
		if (!eqBandUsesGain(type)) { continue; } // Do not inflate output when high-passing rumble or low-passing hiss
		const auto mode = static_cast<EqStereoMode>(std::clamp(b.stereoMode->value(), 0, kEqStereoModeCount - 1));
		if (mode == EqStereoMode::Side) { continue; }
		const double modeWeight = (mode == EqStereoMode::Left || mode == EqStereoMode::Right) ? 0.5 : 1.0;

		const double gain = scaledBandGainDb(i, 0.0);
		if (std::abs(gain) < 1e-4) { continue; }
		const int stages = slopeIndexToStages(b.slope->value());
		const BandStageSet set = computeBandStages(
			type, sampleRate, static_cast<double>(b.freq->value()), gain, static_cast<double>(b.q->value()), stages);
		for (double f : kAnchors)
		{
			totalSumDb += bandStagesMagnitudeDb(set, f, sampleRate) * modeWeight;
		}
	}

	const double avgDb = totalSumDb / static_cast<double>(kAnchors.size());
	return std::clamp(-avgDb, -18.0, 18.0);
}

double ParametricEqControls::totalMagnitudeDb(double freqHz, double sampleRate, bool includeDynamic, bool sideOnly) const
{
	double sumDb = static_cast<double>(m_outputGain.value()) + autoGainCompensationDb(sampleRate);
	for (int i = 0; i < kNumBands; ++i)
	{
		const auto& b = m_bands[static_cast<size_t>(i)];
		if (!b.enabled->value()) { continue; }
		const auto mode = static_cast<EqStereoMode>(std::clamp(b.stereoMode->value(), 0, kEqStereoModeCount - 1));
		if (sideOnly)
		{
			if (mode != EqStereoMode::Stereo && mode != EqStereoMode::Side) { continue; }
		}
		else
		{
			if (mode == EqStereoMode::Side) { continue; }
		}
		const double dynDb = (includeDynamic && m_effect)
			? static_cast<double>(m_effect->bandLiveDynamicGainDb(i))
			: 0.0;
		sumDb += bandMagnitudeDb(i, freqHz, sampleRate, dynDb);
	}
	return sumDb;
}

bool ParametricEqControls::hasActiveSideBand() const
{
	for (int i = 0; i < kNumBands; ++i)
	{
		const auto& b = m_bands[static_cast<size_t>(i)];
		if (b.enabled->value() && b.stereoMode->value() == static_cast<int>(EqStereoMode::Side))
		{
			return true;
		}
	}
	return false;
}

} // namespace lmms
