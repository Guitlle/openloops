/*
 * Vst3Instrument.cpp - Native Linux VST3 instrument plugin for OpenLoops Studio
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

#include "Vst3Instrument.h"

#include <algorithm>

#include <QVBoxLayout>

#include "AudioEngine.h"
#include "Engine.h"
#include "InstrumentPlayHandle.h"
#include "InstrumentTrack.h"
#include "MidiEvent.h"
#include "Song.h"
#include "Vst3PluginPanel.h"
#include "Vst3SubPluginFeatures.h"
#include "embed.h"
#include "plugin_export.h"

namespace lmms
{

extern "C"
{

Plugin::Descriptor PLUGIN_EXPORT vst3instrument_plugin_descriptor = {
	LMMS_STRINGIFY(PLUGIN_NAME),
	"VST3",
	QT_TRANSLATE_NOOP("PluginBrowser",
		"Native Linux VST3 instrument host for OpenLoops Studio."),
	"OpenLoops Studio Contributors",
	0x0100,
	Plugin::Type::Instrument,
	new PluginPixmapLoader("logo"),
	nullptr,
	new Vst3SubPluginFeatures(Plugin::Type::Instrument)
};

} // extern "C"

Vst3Instrument::Vst3Instrument(
	InstrumentTrack* instrumentTrackArg,
	Descriptor::SubPluginFeatures::Key* key)
	: Instrument(instrumentTrackArg, &vst3instrument_plugin_descriptor, key,
		Flag::IsSingleStreamed | Flag::IsMidiBased)
	, Vst3ControlBase(this, key ? key->attributes["id"] : QString())
{
	connect(Engine::audioEngine(), &AudioEngine::sampleRateChanged,
		this, &Vst3Instrument::onSampleRateChanged);

	auto* iph = new InstrumentPlayHandle(this, instrumentTrackArg);
	Engine::audioEngine()->addPlayHandle(iph);
}

Vst3Instrument::~Vst3Instrument()
{
	Engine::audioEngine()->removePlayHandlesOfTypes(instrumentTrack(),
		PlayHandle::Type::NotePlayHandle | PlayHandle::Type::InstrumentPlayHandle);
}

void Vst3Instrument::onSampleRateChanged()
{
	auto* ae = Engine::audioEngine();
	if (!ae) { return; }
	reconfigureAudio(static_cast<double>(ae->outputSampleRate()),
		static_cast<uint32_t>(ae->framesPerPeriod()));
}

void Vst3Instrument::saveSettings(QDomDocument& doc, QDomElement& that)
{
	saveVst3Settings(doc, that);
}

void Vst3Instrument::loadSettings(const QDomElement& that)
{
	loadVst3Settings(that);
}

bool Vst3Instrument::handleMidiEvent(const MidiEvent& event, const TimePos&, f_cnt_t offset)
{
	auto rtLock = tryLockAudio();
	if (!rtLock.owns_lock()) { return false; }
	auto* inst = vst3Instance();
	if (!inst || !inst->isValid()) { return false; }

	const int32_t sampleOffset = offset > 0 ? static_cast<int32_t>(offset) : 0;
	const int16_t channel = static_cast<int16_t>(event.channel());

	switch (event.type())
	{
	case MidiNoteOn:
	{
		const float vel = static_cast<float>(event.velocity()) / 127.0f;
		if (vel <= 0.0f)
		{
			inst->pushNoteOff(channel, event.key(), 0.0f, -1, sampleOffset);
		}
		else
		{
			inst->pushNoteOn(channel, event.key(), vel, -1, sampleOffset);
		}
		return true;
	}
	case MidiNoteOff:
	{
		const float vel = static_cast<float>(event.velocity()) / 127.0f;
		inst->pushNoteOff(channel, event.key(), vel, -1, sampleOffset);
		return true;
	}
	case MidiKeyPressure:
	{
		const float pressure = std::clamp(static_cast<float>(event.velocity()) / 127.0f, 0.0f, 1.0f);
		inst->pushPolyPressure(channel, event.key(), pressure, -1, sampleOffset);
		return true;
	}
	case MidiControlChange:
	{
		const double norm = std::clamp(static_cast<double>(event.controllerValue()) / 127.0, 0.0, 1.0);
		inst->pushMidiCc(channel, static_cast<int16_t>(event.controllerNumber() & 0x7F), norm, sampleOffset);
		return true;
	}
	case MidiChannelPressure:
	{
		const double norm = std::clamp(static_cast<double>(event.param(0)) / 127.0, 0.0, 1.0);
		inst->pushChannelPressure(channel, norm, sampleOffset);
		return true;
	}
	case MidiPitchBend:
	{
		const double norm = std::clamp(static_cast<double>(event.pitchBend()) / 16383.0, 0.0, 1.0);
		inst->pushPitchBend(channel, norm, sampleOffset);
		return true;
	}
	default:
		return false;
	}
}

void Vst3Instrument::play(SampleFrame* buf)
{
	const f_cnt_t fpp = Engine::audioEngine()->framesPerPeriod();
	auto rtLock = tryLockAudio();
	auto* inst = rtLock.owns_lock() ? vst3Instance() : nullptr;
	if (!inst || !inst->isValid())
	{
		for (f_cnt_t i = 0; i < fpp; ++i)
		{
			buf[i][0] = 0.0f;
			buf[i][1] = 0.0f;
		}
		return;
	}

	syncModelsToVst3(fpp);
	inst->process(nullptr, buf, static_cast<uint32_t>(fpp), currentTransport());
}

gui::PluginView* Vst3Instrument::instantiateView(QWidget* parent)
{
	return new gui::Vst3InstrumentView(this, parent);
}

namespace gui
{

Vst3InstrumentView::Vst3InstrumentView(Vst3Instrument* instrument, QWidget* parent)
	: InstrumentView(instrument, parent)
{
	setAutoFillBackground(true);
	setMinimumSize(250, 220);
	setMaximumSize(QSize(10000, 10000));

	auto* root = new QVBoxLayout(this);
	root->setContentsMargins(0, 0, 0, 0);
	root->setSpacing(0);

	m_panel = new Vst3PluginPanel(instrument, this);
	connect(m_panel, &Vst3PluginPanel::preferredSizeChanged, this, [this]() {
		adjustSize();
	});
	root->addWidget(m_panel, 1);
	resize(380, 280);
}

} // namespace gui

extern "C"
{

PLUGIN_EXPORT Plugin* lmms_plugin_main(Model* parent, void* data)
{
	using KeyType = Plugin::Descriptor::SubPluginFeatures::Key;
	return new Vst3Instrument(
		static_cast<InstrumentTrack*>(parent),
		static_cast<KeyType*>(data));
}

} // extern "C"

} // namespace lmms
