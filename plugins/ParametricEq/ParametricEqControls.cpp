/*
 * ParametricEqControls.cpp - Automatable models for the 8-band Visual Parametric EQ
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
	{true,  EqBandType::LowShelf,  80.0f,    0.0f, 0.707f, 0},
	{true,  EqBandType::Bell,      220.0f,   0.0f, 1.0f,   0},
	{true,  EqBandType::Bell,      650.0f,   0.0f, 1.0f,   0},
	{true,  EqBandType::Bell,      1600.0f,  0.0f, 1.0f,   0},
	{true,  EqBandType::Bell,      4200.0f,  0.0f, 1.0f,   0},
	{true,  EqBandType::HighShelf, 10000.0f, 0.0f, 0.707f, 0},
	{false, EqBandType::LowPass,   18000.0f, 0.0f, 0.707f, 0},
}};

} // namespace

ParametricEqControls::ParametricEqControls(ParametricEqEffect* effect)
	: EffectControls(effect)
	, m_effect(effect)
	, m_outputGain(0.0f, -24.0f, 24.0f, 0.1f, this, tr("Output Gain"))
	, m_showPreSpectrum(true, this, tr("Pre Spectrum"))
	, m_showPostSpectrum(true, this, tr("Post Spectrum"))
{
	for (int i = 0; i < kNumBands; ++i)
	{
		const auto& def = kDefaults[static_cast<size_t>(i)];
		auto& b = m_bands[static_cast<size_t>(i)];
		const int num = i + 1;

		b.enabled = std::make_unique<BoolModel>(def.enabled, this, tr("Band %1 Active").arg(num));
		b.type = std::make_unique<IntModel>(static_cast<int>(def.type), 0, 6, this, tr("Band %1 Type").arg(num));
		b.freq = std::make_unique<FloatModel>(def.freq, 20.0f, 20000.0f, 0.1f, this, tr("Band %1 Freq").arg(num));
		b.freq->setScaleLogarithmic(true);
		b.gain = std::make_unique<FloatModel>(def.gain, -24.0f, 24.0f, 0.05f, this, tr("Band %1 Gain").arg(num));
		b.q = std::make_unique<FloatModel>(def.q, 0.1f, 18.0f, 0.01f, this, tr("Band %1 Q").arg(num));
		b.q->setScaleLogarithmic(true);
		b.slope = std::make_unique<IntModel>(def.slope, 0, 1, this, tr("Band %1 Slope").arg(num));

		connect(b.enabled.get(), &Model::dataChanged, this, &ParametricEqControls::parametersChanged);
		connect(b.type.get(), &Model::dataChanged, this, &ParametricEqControls::parametersChanged);
		connect(b.freq.get(), &Model::dataChanged, this, &ParametricEqControls::parametersChanged);
		connect(b.gain.get(), &Model::dataChanged, this, &ParametricEqControls::parametersChanged);
		connect(b.q.get(), &Model::dataChanged, this, &ParametricEqControls::parametersChanged);
		connect(b.slope.get(), &Model::dataChanged, this, &ParametricEqControls::parametersChanged);
	}

	connect(&m_outputGain, &Model::dataChanged, this, &ParametricEqControls::parametersChanged);
	connect(&m_showPreSpectrum, &Model::dataChanged, this, &ParametricEqControls::parametersChanged);
	connect(&m_showPostSpectrum, &Model::dataChanged, this, &ParametricEqControls::parametersChanged);
}

void ParametricEqControls::saveSettings(QDomDocument& doc, QDomElement& parent)
{
	m_outputGain.saveSettings(doc, parent, QStringLiteral("outgain"));
	m_showPreSpectrum.saveSettings(doc, parent, QStringLiteral("showpre"));
	m_showPostSpectrum.saveSettings(doc, parent, QStringLiteral("showpost"));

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
	}
}

void ParametricEqControls::loadSettings(const QDomElement& parent)
{
	m_outputGain.loadSettings(parent, QStringLiteral("outgain"));
	m_showPreSpectrum.loadSettings(parent, QStringLiteral("showpre"));
	m_showPostSpectrum.loadSettings(parent, QStringLiteral("showpost"));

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
	}
	emit parametersChanged();
}

double ParametricEqControls::bandMagnitudeDb(int index, double freqHz, double sampleRate) const
{
	if (index < 0 || index >= kNumBands) { return 0.0; }
	const auto& b = m_bands[static_cast<size_t>(index)];
	if (!b.enabled->value()) { return 0.0; }

	const auto type = static_cast<EqBandType>(std::clamp(b.type->value(), 0, 6));
	const int stages = (b.slope->value() > 0) ? 2 : 1;
	const double gain = (stages == 2 && eqBandUsesGain(type))
		? static_cast<double>(b.gain->value()) * 0.5
		: static_cast<double>(b.gain->value());
	const auto coeffs = computeBiquadCoeffs(
		type, sampleRate, static_cast<double>(b.freq->value()), gain, static_cast<double>(b.q->value()));
	return biquadMagnitudeDb(coeffs, freqHz, sampleRate, stages);
}

double ParametricEqControls::totalMagnitudeDb(double freqHz, double sampleRate) const
{
	double sumDb = static_cast<double>(m_outputGain.value());
	for (int i = 0; i < kNumBands; ++i)
	{
		sumDb += bandMagnitudeDb(i, freqHz, sampleRate);
	}
	return sumDb;
}

} // namespace lmms
