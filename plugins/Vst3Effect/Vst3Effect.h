/*
 * Vst3Effect.h - Native Linux VST3 audio effect plugin for OpenLoops Studio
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

#ifndef OPENLOOPS_VST3_EFFECT_H
#define OPENLOOPS_VST3_EFFECT_H

#include <vector>

#include <QPointer>

#include "Effect.h"
#include "EffectControlDialog.h"
#include "EffectControls.h"
#include "Vst3ControlBase.h"

class QPushButton;

namespace lmms
{

class Vst3Effect;

class Vst3FxControls : public EffectControls, public Vst3ControlBase
{
	Q_OBJECT
public:
	Vst3FxControls(Vst3Effect* effect, const QString& pluginId);

	void saveSettings(QDomDocument& doc, QDomElement& parent) override;
	void loadSettings(const QDomElement& parent) override;
	QString nodeName() const override { return "vst3fxcontrols"; }

	int controlCount() override { return static_cast<int>(Vst3ControlBase::controlCount()); }
	gui::EffectControlDialog* createView() override;

private slots:
	void onSampleRateChanged();
};

namespace gui
{

class Vst3FxControlDialog : public EffectControlDialog
{
	Q_OBJECT
public:
	explicit Vst3FxControlDialog(Vst3FxControls* controls);
	~Vst3FxControlDialog() override;

private slots:
	void automateLastTweaked();

private:
	Vst3FxControls* activeControls() const;

	QPointer<Vst3FxControls> m_controls;
	std::shared_ptr<const std::atomic<bool>> m_controlsAlive;
	QPushButton* m_automateBtn = nullptr;
};

} // namespace gui

class Vst3Effect : public Effect
{
	Q_OBJECT
public:
	Vst3Effect(Model* parent, const Descriptor::SubPluginFeatures::Key* key);

	ProcessStatus processImpl(SampleFrame* buf, const f_cnt_t frames) override;
	EffectControls* controls() override { return &m_controls; }
	f_cnt_t latencySamples() const override
	{
		const auto* inst = m_controls.vst3Instance();
		return inst ? static_cast<f_cnt_t>(inst->latencySamples()) : 0;
	}

	Vst3FxControls* vst3Controls() { return &m_controls; }
	const Vst3FxControls* vst3Controls() const { return &m_controls; }

private:
	Vst3FxControls m_controls;
	std::vector<SampleFrame> m_tmpOutput;
};

} // namespace lmms

#endif // OPENLOOPS_VST3_EFFECT_H
