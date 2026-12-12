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

#include <QVBoxLayout>

#include "AudioEngine.h"
#include "Engine.h"
#include "Song.h"
#include "Vst3PluginPanel.h"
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
{
	auto* root = new QVBoxLayout(this);
	root->setContentsMargins(0, 0, 0, 0);
	root->setSpacing(0);

	m_panel = new Vst3PluginPanel(controls, this);
	connect(m_panel, &Vst3PluginPanel::preferredSizeChanged, this, [this]() {
		adjustSize();
	});
	root->addWidget(m_panel, 1);
	resize(380, 260);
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
