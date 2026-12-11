/*
 * ClapEffect.h - Native CLAP audio effect plugin for OpenLoops Studio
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

#ifndef OPENLOOPS_CLAP_EFFECT_H
#define OPENLOOPS_CLAP_EFFECT_H

#include <vector>

#include <QDialog>
#include <QPointer>

#include "ClapControlBase.h"
#include "Effect.h"
#include "EffectControlDialog.h"
#include "EffectControls.h"

class QPushButton;
class QShowEvent;

namespace lmms
{

class ClapEffect;

class ClapFxControls : public EffectControls, public ClapControlBase
{
	Q_OBJECT
public:
	ClapFxControls(ClapEffect* effect, const QString& pluginId);

	void saveSettings(QDomDocument& doc, QDomElement& parent) override;
	void loadSettings(const QDomElement& parent) override;
	QString nodeName() const override { return "clapfxcontrols"; }

	int controlCount() override { return static_cast<int>(ClapControlBase::controlCount()); }
	gui::EffectControlDialog* createView() override;

private slots:
	void onSampleRateChanged();
};

namespace gui
{

class ClapFxControlDialog : public EffectControlDialog
{
	Q_OBJECT
public:
	explicit ClapFxControlDialog(ClapFxControls* controls);
	~ClapFxControlDialog() override;

protected:
	void showEvent(QShowEvent* event) override;

private slots:
	void toggleNativeGui(bool checked);
	void automateLastTweaked();

private:
	ClapFxControls* activeControls() const;

	QPointer<ClapFxControls> m_controls;
	std::shared_ptr<const std::atomic<bool>> m_controlsAlive;
	QPushButton* m_uiBtn = nullptr;
	QPushButton* m_automateBtn = nullptr;
	QWidget* m_embedHost = nullptr;
	QWidget* m_paramsScroll = nullptr;
	QPointer<QDialog> m_guiWindow;
	bool m_autoOpenedGui = false;
};

} // namespace gui

class ClapEffect : public Effect
{
	Q_OBJECT
public:
	ClapEffect(Model* parent, const Descriptor::SubPluginFeatures::Key* key);

	ProcessStatus processImpl(SampleFrame* buf, const f_cnt_t frames) override;
	ProcessStatus processAudioBufferImpl(AudioBuffer& inOut) override;
	EffectControls* controls() override { return &m_controls; }
	f_cnt_t latencySamples() const override
	{
		const auto* inst = m_controls.clapInstance();
		return inst ? static_cast<f_cnt_t>(inst->latencySamples()) : 0;
	}

	ClapFxControls* clapControls() { return &m_controls; }
	const ClapFxControls* clapControls() const { return &m_controls; }

private:
	ProcessStatus processWithSidechain(SampleFrame* buf, const SampleFrame* sidechain, const f_cnt_t frames);

	ClapFxControls m_controls;
	std::vector<SampleFrame> m_tmpOutput;
	std::vector<SampleFrame> m_sidechainInput;
};

} // namespace lmms

#endif // OPENLOOPS_CLAP_EFFECT_H
