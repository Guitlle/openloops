/*
 * Vst3Effect.cpp - Native Linux VST3 audio effect plugin for OpenLoops Studio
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

#include "Vst3Effect.h"

#include <algorithm>

#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QVBoxLayout>

#include "AudioEngine.h"
#include "AutomationClip.h"
#include "Engine.h"
#include "Knob.h"
#include "Song.h"
#include "Vst3SubPluginFeatures.h"
#include "embed.h"
#include "plugin_export.h"

namespace lmms
{

extern "C"
{

Plugin::Descriptor PLUGIN_EXPORT vst3effect_plugin_descriptor = {
	LMMS_STRINGIFY(PLUGIN_NAME),
	"VST3",
	QT_TRANSLATE_NOOP("PluginBrowser",
		"Native Linux VST3 audio effect host for OpenLoops Studio."),
	"OpenLoops Studio Contributors",
	0x0100,
	Plugin::Type::Effect,
	new PluginPixmapLoader("logo"),
	nullptr,
	new Vst3SubPluginFeatures(Plugin::Type::Effect)
};

} // extern "C"

Vst3FxControls::Vst3FxControls(Vst3Effect* effect, const QString& pluginId)
	: EffectControls(effect)
	, Vst3ControlBase(this, pluginId)
{
	connect(Engine::audioEngine(), &AudioEngine::sampleRateChanged,
		this, &Vst3FxControls::onSampleRateChanged);
}

void Vst3FxControls::onSampleRateChanged()
{
	auto* ae = Engine::audioEngine();
	if (!ae) { return; }
	reconfigureAudio(static_cast<double>(ae->outputSampleRate()),
		static_cast<uint32_t>(ae->framesPerPeriod()));
}

void Vst3FxControls::saveSettings(QDomDocument& doc, QDomElement& parent)
{
	saveVst3Settings(doc, parent);
}

void Vst3FxControls::loadSettings(const QDomElement& parent)
{
	loadVst3Settings(parent);
}

gui::EffectControlDialog* Vst3FxControls::createView()
{
	return new gui::Vst3FxControlDialog(this);
}

namespace gui
{

Vst3FxControlDialog::Vst3FxControlDialog(Vst3FxControls* controls)
	: EffectControlDialog(controls)
	, m_controls(controls)
	, m_controlsAlive(controls ? controls->aliveToken() : nullptr)
{
	auto* root = new QVBoxLayout(this);
	root->setContentsMargins(8, 8, 8, 8);
	root->setSpacing(6);

	auto* inst = controls->vst3Instance();
	QString title = controls->pluginId();
	if (inst && !inst->pluginName().empty())
	{
		title = QString::fromStdString(inst->pluginName());
	}

	auto* headerRow = new QHBoxLayout();
	headerRow->addWidget(new QLabel(QStringLiteral("<span style='color:#2dd4bf;font-weight:bold;'>[VST3]</span> "), this));
	headerRow->addWidget(new QLabel("<b>" + title + "</b>", this), 1);

	if (!controls->paramBindings().empty())
	{
		m_automateBtn = new QPushButton(embed::getIconPixmap("automation"), tr("Automate"), this);
		m_automateBtn->setToolTip(tr("Open collapsible automation lane for the last-tweaked VST3 effect parameter"));
		connect(m_automateBtn, &QPushButton::clicked, this, &Vst3FxControlDialog::automateLastTweaked);
		headerRow->addWidget(m_automateBtn);

		QPointer<Vst3FxControlDialog> selfDlg(this);
		auto updateAutoBtn = [selfDlg](const QString& paramName) {
			if (!selfDlg || !selfDlg->m_automateBtn) { return; }
			if (paramName.isEmpty())
			{
				selfDlg->m_automateBtn->setText(tr("Automate"));
			}
			else
			{
				const QString shortName = paramName.size() > 16 ? paramName.left(15) + QStringLiteral("…") : paramName;
				selfDlg->m_automateBtn->setText(tr("Auto: %1").arg(shortName));
				selfDlg->m_automateBtn->setToolTip(
					tr("Open automation lane for \"%1\" (last tweaked)").arg(paramName));
			}
		};
		if (controls->hasLastTweakedParam())
		{
			updateAutoBtn(controls->lastTweakedParamName());
		}
		controls->setLastTweakedCallback([updateAutoBtn](FloatModel*, const QString& name) {
			updateAutoBtn(name);
		});
	}

	root->addLayout(headerRow);

	auto* scroll = new QScrollArea(this);
	scroll->setWidgetResizable(true);
	auto* gridHost = new QWidget(scroll);
	auto* grid = new QGridLayout(gridHost);
	grid->setSpacing(6);

	const auto& params = controls->paramBindings();
	const int cols = 4;
	const size_t maxDisplayed = std::min<size_t>(params.size(), 64);
	for (size_t i = 0; i < maxDisplayed; ++i)
	{
		auto* knob = new Knob(KnobType::Bright26, gridHost);
		knob->setModel(params[i].model.get());
		knob->setLabel(QString::fromStdString(params[i].info.name));
		knob->setHintText(QString::fromStdString(params[i].info.name) + ":", "");
		grid->addWidget(knob, static_cast<int>(i / cols), static_cast<int>(i % cols));
	}

	scroll->setWidget(gridHost);
	root->addWidget(scroll, 1);
	resize(360, 220);
}

Vst3FxControls* Vst3FxControlDialog::activeControls() const
{
	if (!m_controls || !m_controlsAlive || !m_controlsAlive->load(std::memory_order_acquire))
	{
		return nullptr;
	}
	return m_controls.data();
}

Vst3FxControlDialog::~Vst3FxControlDialog()
{
	if (auto* controls = activeControls())
	{
		controls->setLastTweakedCallback(nullptr);
	}
}

void Vst3FxControlDialog::automateLastTweaked()
{
	auto* controls = activeControls();
	if (!controls) { return; }
	FloatModel* target = controls->lastTweakedModel();
	if (!target) { return; }
	AutomationClip::ensureAutomationLaneForModel(target);
}

} // namespace gui

Vst3Effect::Vst3Effect(Model* parent, const Descriptor::SubPluginFeatures::Key* key)
	: Effect(&vst3effect_plugin_descriptor, parent, key)
	, m_controls(this, key ? key->attributes["id"] : QString())
	, m_tmpOutput(std::max<size_t>(Engine::audioEngine()->framesPerPeriod(), 4096u))
{
	const auto* inst = m_controls.vst3Instance();
	setOkay(inst != nullptr && inst->isValid());
}

Effect::ProcessStatus Vst3Effect::processImpl(SampleFrame* buf, const f_cnt_t frames)
{
	auto rtLock = m_controls.tryLockAudio();
	if (!rtLock.owns_lock()) { return ProcessStatus::ContinueIfNotQuiet; }

	auto* inst = m_controls.vst3Instance();
	if (!inst || !inst->isValid()) { return ProcessStatus::ContinueIfNotQuiet; }

	if (static_cast<size_t>(frames) > m_tmpOutput.size())
	{
		return ProcessStatus::ContinueIfNotQuiet;
	}

	m_controls.syncModelsToVst3(frames);
	inst->process(buf, m_tmpOutput.data(), static_cast<uint32_t>(frames),
		m_controls.currentTransport());

	const bool corrupt = wetLevel() < 0;
	const float d = corrupt ? 1.0f : dryLevel();
	const float w = corrupt ? 0.0f : wetLevel();
	for (f_cnt_t f = 0; f < frames; ++f)
	{
		buf[f][0] = d * buf[f][0] + w * m_tmpOutput[f][0];
		buf[f][1] = d * buf[f][1] + w * m_tmpOutput[f][1];
	}

	return ProcessStatus::ContinueIfNotQuiet;
}

extern "C"
{

PLUGIN_EXPORT Plugin* lmms_plugin_main(Model* parent, void* data)
{
	using KeyType = Plugin::Descriptor::SubPluginFeatures::Key;
	return new Vst3Effect(parent, static_cast<const KeyType*>(data));
}

} // extern "C"

} // namespace lmms
