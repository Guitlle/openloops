/*
 * ClapInstrument.cpp - Native CLAP instrument plugin for OpenLoops Studio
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

#include "ClapInstrument.h"

#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QVBoxLayout>

#include "AudioEngine.h"
#include "ClapSubPluginFeatures.h"
#include "Engine.h"
#include "InstrumentPlayHandle.h"
#include "InstrumentTrack.h"
#include "Knob.h"
#include "MidiEvent.h"
#include "embed.h"
#include "plugin_export.h"

namespace lmms
{

extern "C"
{

Plugin::Descriptor PLUGIN_EXPORT clapinstrument_plugin_descriptor = {
	LMMS_STRINGIFY(PLUGIN_NAME),
	"CLAP",
	QT_TRANSLATE_NOOP("PluginBrowser",
		"Native CLAP instrument host for OpenLoops Studio."),
	"OpenLoops Studio Contributors",
	0x0100,
	Plugin::Type::Instrument,
	new PluginPixmapLoader("logo"),
	nullptr,
	new ClapSubPluginFeatures(Plugin::Type::Instrument)
};

} // extern "C"

ClapInstrument::ClapInstrument(
	InstrumentTrack* instrumentTrackArg,
	Descriptor::SubPluginFeatures::Key* key)
	: Instrument(instrumentTrackArg, &clapinstrument_plugin_descriptor, key,
		Flag::IsSingleStreamed | Flag::IsMidiBased)
	, ClapControlBase(this, key ? key->attributes["id"] : QString())
{
	connect(Engine::audioEngine(), &AudioEngine::sampleRateChanged,
		this, &ClapInstrument::onSampleRateChanged);

	auto* iph = new InstrumentPlayHandle(this, instrumentTrackArg);
	Engine::audioEngine()->addPlayHandle(iph);
}

ClapInstrument::~ClapInstrument()
{
	Engine::audioEngine()->removePlayHandlesOfTypes(instrumentTrack(),
		PlayHandle::Type::NotePlayHandle | PlayHandle::Type::InstrumentPlayHandle);
}

void ClapInstrument::onSampleRateChanged()
{
	auto* ae = Engine::audioEngine();
	if (!ae) { return; }
	reload(static_cast<double>(ae->outputSampleRate()),
		static_cast<uint32_t>(ae->framesPerPeriod()));
}

void ClapInstrument::saveSettings(QDomDocument& doc, QDomElement& that)
{
	saveClapSettings(doc, that);
}

void ClapInstrument::loadSettings(const QDomElement& that)
{
	loadClapSettings(that);
}

bool ClapInstrument::handleMidiEvent(const MidiEvent& event, const TimePos&, f_cnt_t offset)
{
	auto* inst = clapInstance();
	if (!inst || !inst->isValid()) { return false; }

	const uint32_t sampleOffset = offset > 0 ? static_cast<uint32_t>(offset) : 0u;
	const int16_t channel = static_cast<int16_t>(event.channel());

	switch (event.type())
	{
	case MidiNoteOn:
	{
		const double vel = static_cast<double>(event.velocity()) / 127.0;
		if (vel <= 0.0)
		{
			inst->pushNoteOff(channel, event.key(), 0.0, -1, sampleOffset);
		}
		else
		{
			inst->pushNoteOn(channel, event.key(), vel, -1, sampleOffset);
		}
		return true;
	}
	case MidiNoteOff:
	{
		const double vel = static_cast<double>(event.velocity()) / 127.0;
		inst->pushNoteOff(channel, event.key(), vel, -1, sampleOffset);
		return true;
	}
	case MidiKeyPressure:
	{
		const double pressure = std::clamp(static_cast<double>(event.velocity()) / 127.0, 0.0, 1.0);
		inst->pushNoteExpression(channel, event.key(), CLAP_NOTE_EXPRESSION_PRESSURE, pressure, -1, sampleOffset);
		return true;
	}
	case MidiControlChange:
	{
		const uint8_t status = static_cast<uint8_t>(0xB0 | (channel & 0x0F));
		inst->pushMidi(status,
			static_cast<uint8_t>(event.controllerNumber() & 0x7F),
			static_cast<uint8_t>(event.controllerValue() & 0x7F),
			sampleOffset);
		return true;
	}
	case MidiProgramChange:
	{
		const uint8_t status = static_cast<uint8_t>(0xC0 | (channel & 0x0F));
		inst->pushMidi(status, static_cast<uint8_t>(event.param(0) & 0x7F), 0, sampleOffset);
		return true;
	}
	case MidiChannelPressure:
	{
		const uint8_t status = static_cast<uint8_t>(0xD0 | (channel & 0x0F));
		inst->pushMidi(status, static_cast<uint8_t>(event.param(0) & 0x7F), 0, sampleOffset);
		return true;
	}
	case MidiPitchBend:
	{
		const uint8_t status = static_cast<uint8_t>(0xE0 | (channel & 0x0F));
		const int pb = std::clamp(static_cast<int>(event.pitchBend()), 0, 16383);
		inst->pushMidi(status,
			static_cast<uint8_t>(pb & 0x7F),
			static_cast<uint8_t>((pb >> 7) & 0x7F),
			sampleOffset);
		return true;
	}
	case MidiMetaEvent:
	{
		if (event.metaEvent() == MidiNotePanning)
		{
			// Map LMMS panning [-100..+100] -> CLAP pan [0.0..1.0] (0.5 = center)
			const double panNorm = std::clamp(
				(static_cast<double>(event.panning()) - static_cast<double>(PanningLeft))
					/ static_cast<double>(PanningRight - PanningLeft),
				0.0, 1.0);
			inst->pushNoteExpression(channel, event.key(), CLAP_NOTE_EXPRESSION_PAN, panNorm, -1, sampleOffset);
			return true;
		}
		return false;
	}
	default:
		return false;
	}
}

void ClapInstrument::play(SampleFrame* buf)
{
	const f_cnt_t fpp = Engine::audioEngine()->framesPerPeriod();
	auto* inst = clapInstance();
	if (!inst || !inst->isValid())
	{
		for (f_cnt_t i = 0; i < fpp; ++i)
		{
			buf[i][0] = 0.0f;
			buf[i][1] = 0.0f;
		}
		return;
	}

	syncModelsToClap(fpp);
	inst->process(nullptr, buf, static_cast<uint32_t>(fpp), currentTransport());
}

gui::PluginView* ClapInstrument::instantiateView(QWidget* parent)
{
	return new gui::ClapInstrumentView(this, parent);
}

namespace gui
{

ClapInstrumentView::ClapInstrumentView(ClapInstrument* instrument, QWidget* parent)
	: InstrumentView(instrument, parent)
{
	setAutoFillBackground(true);

	auto* root = new QVBoxLayout(this);
	root->setContentsMargins(8, 8, 8, 8);
	root->setSpacing(6);

	auto* inst = instrument->clapInstance();
	QString title = instrument->pluginId();
	if (inst && inst->descriptor() && inst->descriptor()->name)
	{
		title = QString::fromUtf8(inst->descriptor()->name);
		if (inst->descriptor()->vendor && inst->descriptor()->vendor[0] != '\0')
		{
			title += " — " + QString::fromUtf8(inst->descriptor()->vendor);
		}
	}

	auto* headerRow = new QHBoxLayout();
	auto* titleLabel = new QLabel("<b>" + title + "</b>", this);
	headerRow->addWidget(titleLabel, 1);

	if (inst && inst->hasGui())
	{
		auto* uiBtn = new QPushButton(tr("Show UI"), this);
		uiBtn->setCheckable(true);
		connect(uiBtn, &QPushButton::toggled, this, &ClapInstrumentView::toggleNativeGui);
		headerRow->addWidget(uiBtn);
	}
	root->addLayout(headerRow);

	// Automatable parameter knob grid (works for both headless and GUI plugins)
	auto* scroll = new QScrollArea(this);
	scroll->setWidgetResizable(true);
	auto* gridHost = new QWidget(scroll);
	auto* grid = new QGridLayout(gridHost);
	grid->setSpacing(6);

	const auto& params = instrument->paramBindings();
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
}

ClapInstrumentView::~ClapInstrumentView()
{
	if (auto* instrument = castModel<ClapInstrument>())
	{
		if (auto* inst = instrument->clapInstance())
		{
			inst->closeGui();
		}
	}
	if (m_guiWindow)
	{
		m_guiWindow->close();
		delete m_guiWindow;
	}
}

void ClapInstrumentView::toggleNativeGui(bool checked)
{
	auto* instrument = castModel<ClapInstrument>();
	if (!instrument) { return; }
	auto* inst = instrument->clapInstance();
	if (!inst) { return; }

	if (checked)
	{
		if (!m_guiWindow)
		{
			m_guiWindow = new QDialog(this);
			m_guiWindow->setAttribute(Qt::WA_NativeWindow, true);
			if (inst->descriptor() && inst->descriptor()->name)
			{
				m_guiWindow->setWindowTitle(QString::fromUtf8(inst->descriptor()->name));
			}
		}
		m_guiWindow->show();
		if (!inst->openGui(m_guiWindow))
		{
			m_guiWindow->hide();
		}
	}
	else
	{
		inst->closeGui();
		if (m_guiWindow) { m_guiWindow->hide(); }
	}
}

} // namespace gui

extern "C"
{

PLUGIN_EXPORT Plugin* lmms_plugin_main(Model* parent, void* data)
{
	using KeyType = Plugin::Descriptor::SubPluginFeatures::Key;
	return new ClapInstrument(
		static_cast<InstrumentTrack*>(parent),
		static_cast<KeyType*>(data));
}

} // extern "C"

} // namespace lmms
