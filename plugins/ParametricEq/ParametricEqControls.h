/*
 * ParametricEqControls.h - Automatable models for the 8-band Visual Parametric EQ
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

#ifndef OPENLOOPS_PARAMETRIC_EQ_CONTROLS_H
#define OPENLOOPS_PARAMETRIC_EQ_CONTROLS_H

#include <array>
#include <memory>

#include "AutomatableModel.h"
#include "EffectControls.h"
#include "ParametricEqBiquad.h"

namespace lmms
{

class ParametricEqEffect;

struct ParametricEqBandModels
{
	std::unique_ptr<BoolModel> enabled;
	std::unique_ptr<IntModel> type;   // EqBandType (0..6)
	std::unique_ptr<FloatModel> freq; // 20..20000 Hz
	std::unique_ptr<FloatModel> gain; // -24..+24 dB
	std::unique_ptr<FloatModel> q;    // 0.1..18.0
	std::unique_ptr<IntModel> slope;  // 0 = 12 dB/oct, 1 = 24 dB/oct
};

class ParametricEqControls : public EffectControls
{
	Q_OBJECT
public:
	static constexpr int kNumBands = 8;

	explicit ParametricEqControls(ParametricEqEffect* effect);
	~ParametricEqControls() override = default;

	void saveSettings(QDomDocument& doc, QDomElement& parent) override;
	void loadSettings(const QDomElement& parent) override;

	QString nodeName() const override { return QStringLiteral("parametriceqcontrols"); }
	int controlCount() override { return kNumBands * 6 + 3; }

	gui::EffectControlDialog* createView() override;

	ParametricEqBandModels& band(int index) { return m_bands[static_cast<size_t>(index)]; }
	const ParametricEqBandModels& band(int index) const { return m_bands[static_cast<size_t>(index)]; }

	FloatModel& outputGainModel() { return m_outputGain; }
	BoolModel& showPreSpectrumModel() { return m_showPreSpectrum; }
	BoolModel& showPostSpectrumModel() { return m_showPostSpectrum; }

	void resetAllBands();

	ParametricEqEffect* effect() const { return m_effect; }

	//! Compute exact single-band magnitude (dB) at freqHz for current model state.
	double bandMagnitudeDb(int index, double freqHz, double sampleRate) const;
	//! Compute exact composite magnitude (dB) across all enabled bands + output gain.
	double totalMagnitudeDb(double freqHz, double sampleRate) const;

signals:
	void parametersChanged();

private:
	ParametricEqEffect* m_effect = nullptr;
	std::array<ParametricEqBandModels, kNumBands> m_bands;
	FloatModel m_outputGain;
	BoolModel m_showPreSpectrum;
	BoolModel m_showPostSpectrum;
};

} // namespace lmms

#endif // OPENLOOPS_PARAMETRIC_EQ_CONTROLS_H
