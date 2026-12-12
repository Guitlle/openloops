/*
 * ParametricEqControls.h - Automatable models for the 8-band Dynamic Visual Parametric EQ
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
	std::unique_ptr<IntModel> type;         // EqBandType (0..7)
	std::unique_ptr<FloatModel> freq;       // 20..20000 Hz
	std::unique_ptr<FloatModel> gain;       // -24..+24 dB
	std::unique_ptr<FloatModel> q;          // 0.1..18.0
	std::unique_ptr<IntModel> slope;        // 0 = 12, 1 = 24, 2 = 36, 3 = 48 dB/oct
	std::unique_ptr<IntModel> stereoMode;   // EqStereoMode (0..4: Stereo/Mid/Side/Left/Right)
	std::unique_ptr<FloatModel> dynRange;   // -18..+18 dB (0 = static)
	std::unique_ptr<FloatModel> dynThreshold; // -60..0 dB
	std::unique_ptr<IntModel> dynSpeed;     // EqDynamicSpeed (0 = Fast, 1 = Med, 2 = Slow)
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
	int controlCount() override { return kNumBands * 10 + 7; }

	gui::EffectControlDialog* createView() override;

	ParametricEqBandModels& band(int index) { return m_bands[static_cast<size_t>(index)]; }
	const ParametricEqBandModels& band(int index) const { return m_bands[static_cast<size_t>(index)]; }

	FloatModel& outputGainModel() { return m_outputGain; }
	BoolModel& showPreSpectrumModel() { return m_showPreSpectrum; }
	BoolModel& showPostSpectrumModel() { return m_showPostSpectrum; }
	FloatModel& globalScaleModel() { return m_globalScale; }
	BoolModel& autoGainModel() { return m_autoGain; }
	BoolModel& spectrumTiltModel() { return m_spectrumTilt; }
	BoolModel& noteSnapModel() { return m_noteSnap; }

	void resetAllBands();

	ParametricEqEffect* effect() const { return m_effect; }

	//! Effective scaled static gain (plus optional live dynamic excursion) for a band.
	double scaledBandGainDb(int index, double extraDynDb = 0.0) const;

	//! Estimate inverse broadband loudness compensation (dB) across perceptual anchors for Auto-Gain.
	double autoGainCompensationDb(double sampleRate) const;

	//! Compute exact single-band magnitude (dB) at freqHz for current model state (+ optional dynamic dB).
	double bandMagnitudeDb(int index, double freqHz, double sampleRate, double extraDynDb = 0.0) const;

	//! Compute exact composite magnitude (dB) across enabled bands + output/auto gain.
	double totalMagnitudeDb(double freqHz, double sampleRate, bool includeDynamic = false, bool sideOnly = false) const;

	//! True if any enabled band is currently routed to Side.
	bool hasActiveSideBand() const;

signals:
	void parametersChanged();

private:
	ParametricEqEffect* m_effect = nullptr;
	std::array<ParametricEqBandModels, kNumBands> m_bands;
	FloatModel m_outputGain;
	BoolModel m_showPreSpectrum;
	BoolModel m_showPostSpectrum;
	FloatModel m_globalScale;
	BoolModel m_autoGain;
	BoolModel m_spectrumTilt;
	BoolModel m_noteSnap;
};

} // namespace lmms

#endif // OPENLOOPS_PARAMETRIC_EQ_CONTROLS_H
