/*
 * StereoStageControls.cpp - Automatable models & presets for Stereo Stage plugin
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

#include "StereoStageControls.h"

#include <QDomElement>

#include "StereoStageEffect.h"
#include "StereoStageView.h"

namespace lmms
{

StereoStageControls::StereoStageControls(StereoStageEffect* effect)
	: EffectControls(effect)
	, m_effect(effect)
	, m_stereoizerMode(0, 0, 3, this, tr("Stereoizer Mode"))
	, m_stereoizerAmount(0.0f, 0.0f, 100.0f, 1.0f, this, tr("Stereoizer Amount"))
	, m_stereoizerTone(50.0f, 0.0f, 100.0f, 1.0f, this, tr("Stereoizer Tone"))
	, m_xover1(140.0f, 40.0f, 400.0f, 1.0f, this, tr("Sub Crossover"))
	, m_xover2(1200.0f, 400.0f, 3500.0f, 10.0f, this, tr("Mid Crossover"))
	, m_xover3(6000.0f, 2500.0f, 12000.0f, 50.0f, this, tr("Air Crossover"))
	, m_bandWidth0(100.0f, 0.0f, 200.0f, 1.0f, this, tr("Sub Width"))
	, m_bandWidth1(100.0f, 0.0f, 200.0f, 1.0f, this, tr("Low-Mid Width"))
	, m_bandWidth2(100.0f, 0.0f, 200.0f, 1.0f, this, tr("High-Mid Width"))
	, m_bandWidth3(100.0f, 0.0f, 200.0f, 1.0f, this, tr("Air Width"))
	, m_bandPan0(0.0f, -100.0f, 100.0f, 1.0f, this, tr("Sub Pan"))
	, m_bandPan1(0.0f, -100.0f, 100.0f, 1.0f, this, tr("Low-Mid Pan"))
	, m_bandPan2(0.0f, -100.0f, 100.0f, 1.0f, this, tr("High-Mid Pan"))
	, m_bandPan3(0.0f, -100.0f, 100.0f, 1.0f, this, tr("Air Pan"))
	, m_bandSolo0(false, this, tr("Sub Solo"))
	, m_bandSolo1(false, this, tr("Low-Mid Solo"))
	, m_bandSolo2(false, this, tr("High-Mid Solo"))
	, m_bandSolo3(false, this, tr("Air Solo"))
	, m_stageX(0.0f, -100.0f, 100.0f, 1.0f, this, tr("Stage Pan"))
	, m_stageDepth(0.0f, 0.0f, 100.0f, 1.0f, this, tr("Stage Depth"))
	, m_outputGain(0.0f, -24.0f, 12.0f, 0.1f, this, tr("Output Gain"))
	, m_listenMode(0, 0, 3, this, tr("Listen Mode"))
{
	m_bandWidth0.setCenterValue(100.0f);
	m_bandWidth1.setCenterValue(100.0f);
	m_bandWidth2.setCenterValue(100.0f);
	m_bandWidth3.setCenterValue(100.0f);

	m_bandPan0.setCenterValue(0.0f);
	m_bandPan1.setCenterValue(0.0f);
	m_bandPan2.setCenterValue(0.0f);
	m_bandPan3.setCenterValue(0.0f);

	m_stageX.setCenterValue(0.0f);
	m_outputGain.setCenterValue(0.0f);
}

FloatModel& StereoStageControls::bandWidthModel(int band)
{
	switch (band)
	{
	case 0: return m_bandWidth0;
	case 1: return m_bandWidth1;
	case 2: return m_bandWidth2;
	default: return m_bandWidth3;
	}
}

FloatModel& StereoStageControls::bandPanModel(int band)
{
	switch (band)
	{
	case 0: return m_bandPan0;
	case 1: return m_bandPan1;
	case 2: return m_bandPan2;
	default: return m_bandPan3;
	}
}

BoolModel& StereoStageControls::bandSoloModel(int band)
{
	switch (band)
	{
	case 0: return m_bandSolo0;
	case 1: return m_bandSolo1;
	case 2: return m_bandSolo2;
	default: return m_bandSolo3;
	}
}

QStringList StereoStageControls::presetNames()
{
	return {
		QStringLiteral("Default (Transparent)"),
		QStringLiteral("Mastering Polish"),
		QStringLiteral("Wide Modern Master"),
		QStringLiteral("Mono Synth → Super-Wide"),
		QStringLiteral("Vocal MicroShift Studio"),
		QStringLiteral("Guitar Double-Tracker"),
		QStringLiteral("Drum Bus Punchy Wide"),
		QStringLiteral("Binaural Stage Left"),
		QStringLiteral("Deep Acoustic Room"),
		QStringLiteral("Club Sub-Safe Imager")
	};
}

void StereoStageControls::applyPreset(int index)
{
	struct PresetValues
	{
		int mode = 0;
		float amount = 0.0f;
		float tone = 50.0f;
		float x1 = 140.0f;
		float x2 = 1200.0f;
		float x3 = 6000.0f;
		float w0 = 100.0f, w1 = 100.0f, w2 = 100.0f, w3 = 100.0f;
		float p0 = 0.0f, p1 = 0.0f, p2 = 0.0f, p3 = 0.0f;
		float stageX = 0.0f;
		float stageDepth = 0.0f;
		float outGain = 0.0f;
		int listen = 0;
	};

	PresetValues v{};
	switch (index)
	{
	case 0: // Default (Transparent)
		break;
	case 1: // Mastering Polish
		v.x1 = 130.0f; v.x2 = 1100.0f; v.x3 = 5800.0f;
		v.w0 = 0.0f; v.w1 = 94.0f; v.w2 = 112.0f; v.w3 = 132.0f;
		break;
	case 2: // Wide Modern Master
		v.mode = static_cast<int>(StereoizerMode::Spectral);
		v.amount = 22.0f; v.tone = 45.0f;
		v.x1 = 140.0f; v.x2 = 1250.0f; v.x3 = 6200.0f;
		v.w0 = 0.0f; v.w1 = 90.0f; v.w2 = 125.0f; v.w3 = 152.0f;
		break;
	case 3: // Mono Synth -> Super-Wide (100% mono-compatible)
		v.mode = static_cast<int>(StereoizerMode::Spectral);
		v.amount = 80.0f; v.tone = 62.0f;
		v.x1 = 150.0f;
		v.w0 = 0.0f; v.w1 = 110.0f; v.w2 = 130.0f; v.w3 = 145.0f;
		break;
	case 4: // Vocal MicroShift Studio
		v.mode = static_cast<int>(StereoizerMode::MicroPitch);
		v.amount = 42.0f; v.tone = 42.0f;
		v.x1 = 180.0f; v.x2 = 1500.0f; v.x3 = 6500.0f;
		v.w0 = 0.0f; v.w1 = 78.0f; v.w2 = 120.0f; v.w3 = 142.0f;
		break;
	case 5: // Guitar Double-Tracker
		v.mode = static_cast<int>(StereoizerMode::MicroPitch);
		v.amount = 64.0f; v.tone = 68.0f;
		v.x1 = 160.0f;
		v.w0 = 25.0f; v.w1 = 118.0f; v.w2 = 138.0f; v.w3 = 125.0f;
		break;
	case 6: // Drum Bus Punchy Wide
		v.mode = static_cast<int>(StereoizerMode::Sustain);
		v.amount = 58.0f; v.tone = 72.0f;
		v.x1 = 135.0f; v.x2 = 1100.0f; v.x3 = 5500.0f;
		v.w0 = 0.0f; v.w1 = 85.0f; v.w2 = 122.0f; v.w3 = 145.0f;
		break;
	case 7: // Binaural Stage Left
		v.stageX = -56.0f; v.stageDepth = 34.0f;
		v.w0 = 65.0f;
		break;
	case 8: // Deep Acoustic Room
		v.mode = static_cast<int>(StereoizerMode::Sustain);
		v.amount = 32.0f; v.tone = 50.0f;
		v.stageX = 0.0f; v.stageDepth = 76.0f;
		v.w0 = 40.0f; v.w3 = 128.0f;
		break;
	case 9: // Club Sub-Safe Imager
		v.x1 = 185.0f; v.x2 = 1300.0f; v.x3 = 6400.0f;
		v.w0 = 0.0f; v.w1 = 78.0f; v.w2 = 112.0f; v.w3 = 130.0f;
		break;
	default:
		break;
	}

	m_stereoizerMode.setValue(v.mode);
	m_stereoizerAmount.setValue(v.amount);
	m_stereoizerTone.setValue(v.tone);
	m_xover1.setValue(v.x1);
	m_xover2.setValue(v.x2);
	m_xover3.setValue(v.x3);
	m_bandWidth0.setValue(v.w0);
	m_bandWidth1.setValue(v.w1);
	m_bandWidth2.setValue(v.w2);
	m_bandWidth3.setValue(v.w3);
	m_bandPan0.setValue(v.p0);
	m_bandPan1.setValue(v.p1);
	m_bandPan2.setValue(v.p2);
	m_bandPan3.setValue(v.p3);
	m_bandSolo0.setValue(false);
	m_bandSolo1.setValue(false);
	m_bandSolo2.setValue(false);
	m_bandSolo3.setValue(false);
	m_stageX.setValue(v.stageX);
	m_stageDepth.setValue(v.stageDepth);
	m_outputGain.setValue(v.outGain);
	m_listenMode.setValue(v.listen);
}

void StereoStageControls::saveSettings(QDomDocument& doc, QDomElement& parent)
{
	m_stereoizerMode.saveSettings(doc, parent, "stereoizer_mode");
	m_stereoizerAmount.saveSettings(doc, parent, "stereoizer_amount");
	m_stereoizerTone.saveSettings(doc, parent, "stereoizer_tone");

	m_xover1.saveSettings(doc, parent, "xover1");
	m_xover2.saveSettings(doc, parent, "xover2");
	m_xover3.saveSettings(doc, parent, "xover3");

	m_bandWidth0.saveSettings(doc, parent, "width0");
	m_bandWidth1.saveSettings(doc, parent, "width1");
	m_bandWidth2.saveSettings(doc, parent, "width2");
	m_bandWidth3.saveSettings(doc, parent, "width3");

	m_bandPan0.saveSettings(doc, parent, "pan0");
	m_bandPan1.saveSettings(doc, parent, "pan1");
	m_bandPan2.saveSettings(doc, parent, "pan2");
	m_bandPan3.saveSettings(doc, parent, "pan3");

	m_bandSolo0.saveSettings(doc, parent, "solo0");
	m_bandSolo1.saveSettings(doc, parent, "solo1");
	m_bandSolo2.saveSettings(doc, parent, "solo2");
	m_bandSolo3.saveSettings(doc, parent, "solo3");

	m_stageX.saveSettings(doc, parent, "stage_x");
	m_stageDepth.saveSettings(doc, parent, "stage_depth");

	m_outputGain.saveSettings(doc, parent, "output_gain");
	m_listenMode.saveSettings(doc, parent, "listen_mode");
}

void StereoStageControls::loadSettings(const QDomElement& parent)
{
	m_stereoizerMode.loadSettings(parent, "stereoizer_mode");
	m_stereoizerAmount.loadSettings(parent, "stereoizer_amount");
	m_stereoizerTone.loadSettings(parent, "stereoizer_tone");

	m_xover1.loadSettings(parent, "xover1");
	m_xover2.loadSettings(parent, "xover2");
	m_xover3.loadSettings(parent, "xover3");

	m_bandWidth0.loadSettings(parent, "width0");
	m_bandWidth1.loadSettings(parent, "width1");
	m_bandWidth2.loadSettings(parent, "width2");
	m_bandWidth3.loadSettings(parent, "width3");

	m_bandPan0.loadSettings(parent, "pan0");
	m_bandPan1.loadSettings(parent, "pan1");
	m_bandPan2.loadSettings(parent, "pan2");
	m_bandPan3.loadSettings(parent, "pan3");

	m_bandSolo0.loadSettings(parent, "solo0");
	m_bandSolo1.loadSettings(parent, "solo1");
	m_bandSolo2.loadSettings(parent, "solo2");
	m_bandSolo3.loadSettings(parent, "solo3");

	m_stageX.loadSettings(parent, "stage_x");
	m_stageDepth.loadSettings(parent, "stage_depth");

	m_outputGain.loadSettings(parent, "output_gain");
	m_listenMode.loadSettings(parent, "listen_mode");
}

gui::EffectControlDialog* StereoStageControls::createView()
{
	return new gui::StereoStageView(this);
}

} // namespace lmms
