/*
 * StereoStageControls.h - Automatable models & presets for Stereo Stage plugin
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

#ifndef OPENLOOPS_STEREO_STAGE_CONTROLS_H
#define OPENLOOPS_STEREO_STAGE_CONTROLS_H

#include <QStringList>

#include "AutomatableModel.h"
#include "EffectControls.h"
#include "StereoStageDsp.h"

namespace lmms
{

class StereoStageEffect;

class StereoStageControls : public EffectControls
{
	Q_OBJECT
public:
	explicit StereoStageControls(StereoStageEffect* effect);
	~StereoStageControls() override = default;

	void saveSettings(QDomDocument& doc, QDomElement& parent) override;
	void loadSettings(const QDomElement& parent) override;

	QString nodeName() const override { return QStringLiteral("stereostagecontrols"); }
	int controlCount() override { return 22; }

	gui::EffectControlDialog* createView() override;

	static QStringList presetNames();
	void applyPreset(int index);

	IntModel& stereoizerModeModel() { return m_stereoizerMode; }
	FloatModel& stereoizerAmountModel() { return m_stereoizerAmount; }
	FloatModel& stereoizerToneModel() { return m_stereoizerTone; }

	FloatModel& xover1Model() { return m_xover1; }
	FloatModel& xover2Model() { return m_xover2; }
	FloatModel& xover3Model() { return m_xover3; }

	FloatModel& bandWidthModel(int band);
	FloatModel& bandPanModel(int band);
	BoolModel& bandSoloModel(int band);

	FloatModel& stageXModel() { return m_stageX; }
	FloatModel& stageDepthModel() { return m_stageDepth; }

	FloatModel& outputGainModel() { return m_outputGain; }
	IntModel& listenModeModel() { return m_listenMode; }

	StereoStageEffect* effect() const { return m_effect; }

private:
	StereoStageEffect* m_effect = nullptr;

	IntModel m_stereoizerMode;
	FloatModel m_stereoizerAmount;
	FloatModel m_stereoizerTone;

	FloatModel m_xover1;
	FloatModel m_xover2;
	FloatModel m_xover3;

	FloatModel m_bandWidth0;
	FloatModel m_bandWidth1;
	FloatModel m_bandWidth2;
	FloatModel m_bandWidth3;

	FloatModel m_bandPan0;
	FloatModel m_bandPan1;
	FloatModel m_bandPan2;
	FloatModel m_bandPan3;

	BoolModel m_bandSolo0;
	BoolModel m_bandSolo1;
	BoolModel m_bandSolo2;
	BoolModel m_bandSolo3;

	FloatModel m_stageX;
	FloatModel m_stageDepth;

	FloatModel m_outputGain;
	IntModel m_listenMode;
};

} // namespace lmms

#endif // OPENLOOPS_STEREO_STAGE_CONTROLS_H
