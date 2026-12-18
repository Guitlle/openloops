/*
 * VocoderControls.h - Automatable models and presets for Vocoder plugin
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

#ifndef OPENLOOPS_VOCODER_CONTROLS_H
#define OPENLOOPS_VOCODER_CONTROLS_H

#include <array>
#include <memory>

#include "AutomatableModel.h"
#include "EffectControls.h"
#include "VocoderDsp.h"

namespace lmms
{

class VocoderEffect;

class VocoderControls : public EffectControls
{
	Q_OBJECT
public:
	explicit VocoderControls(VocoderEffect* effect);
	~VocoderControls() override = default;

	void saveSettings(QDomDocument& doc, QDomElement& parent) override;
	void loadSettings(const QDomElement& parent) override;

	QString nodeName() const override { return QStringLiteral("vocodercontrols"); }
	int controlCount() override { return 17 + VocoderDsp::kMaxBands; }

	gui::EffectControlDialog* createView() override;

	int bandCount() const;
	float bandEqDb(int band) const;
	float activeBandEqDb(int activeBand) const;

	IntModel& routingModeModel() { return m_routingMode; }
	IntModel& bandCountIdxModel() { return m_bandCountIdx; }
	BoolModel& freezeModel() { return m_freeze; }
	FloatModel& formantModel() { return m_formant; }
	FloatModel& bandwidthModel() { return m_bandwidth; }
	FloatModel& attackModel() { return m_attack; }
	FloatModel& releaseModel() { return m_release; }
	FloatModel& sibilanceModel() { return m_sibilance; }
	FloatModel& spreadModel() { return m_spread; }
	FloatModel& driveModel() { return m_drive; }
	FloatModel& outputGainModel() { return m_outputGain; }

	IntModel& carrierWaveModel() { return m_carrierWave; }
	IntModel& pitchModeModel() { return m_pitchMode; }
	IntModel& rootKeyModel() { return m_rootKey; }
	IntModel& chordTypeModel() { return m_chordType; }
	IntModel& scaleTypeModel() { return m_scaleType; }
	FloatModel& carrierDetuneModel() { return m_carrierDetune; }

	FloatModel& bandEqModel(int band);
	const FloatModel& bandEqModel(int band) const;

	void applyPreset(int presetIndex);
	void setBandEqFlat();
	void setBandEqVocalClarity();
	void setBandEqBrightTilt();
	void setBandEqSmile();

	VocoderEffect* effect() const { return m_effect; }

signals:
	void parametersChanged();

private:
	VocoderEffect* m_effect = nullptr;
	IntModel m_routingMode;
	IntModel m_bandCountIdx;
	BoolModel m_freeze;
	FloatModel m_formant;
	FloatModel m_bandwidth;
	FloatModel m_attack;
	FloatModel m_release;
	FloatModel m_sibilance;
	FloatModel m_spread;
	FloatModel m_drive;
	FloatModel m_outputGain;

	IntModel m_carrierWave;
	IntModel m_pitchMode;
	IntModel m_rootKey;
	IntModel m_chordType;
	IntModel m_scaleType;
	FloatModel m_carrierDetune;

	std::array<std::unique_ptr<FloatModel>, VocoderDsp::kMaxBands> m_bandEqDb;
};

} // namespace lmms

#endif // OPENLOOPS_VOCODER_CONTROLS_H
