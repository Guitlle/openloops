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
#include "InstrumentPlayHandle.h"
#include "InstrumentTrack.h"
#include "Knob.h"
#include "MidiEvent.h"
#include "Song.h"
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
	, m_controlAlive(instrument ? instrument->aliveToken() : nullptr)
{
	setAutoFillBackground(true);
	setMinimumSize(250, 220);
	setMaximumSize(QSize(10000, 10000));

	auto* root = new QVBoxLayout(this);
	root->setContentsMargins(8, 8, 8, 8);
	root->setSpacing(6);

	auto* inst = instrument->vst3Instance();
	QString title = instrument->pluginId();
	if (inst && !inst->pluginName().empty())
	{
		title = QString::fromStdString(inst->pluginName());
		if (!inst->pluginVendor().empty())
		{
			title += " — " + QString::fromStdString(inst->pluginVendor());
		}
	}

	auto* headerRow = new QHBoxLayout();
	auto* badge = new QLabel(QStringLiteral("<span style='color:#2dd4bf;font-weight:bold;'>[VST3]</span> "), this);
	headerRow->addWidget(badge);
	auto* titleLabel = new QLabel("<b>" + title + "</b>", this);
	headerRow->addWidget(titleLabel, 1);

	if (!instrument->paramBindings().empty())
	{
		m_automateBtn = new QPushButton(embed::getIconPixmap("automation"), tr("Automate"), this);
		m_automateBtn->setToolTip(tr("Open collapsible automation lane for the last-tweaked VST3 parameter"));
		connect(m_automateBtn, &QPushButton::clicked, this, &Vst3InstrumentView::automateLastTweaked);
		headerRow->addWidget(m_automateBtn);

		QPointer<Vst3InstrumentView> selfView(this);
		auto updateAutoBtn = [selfView](const QString& paramName) {
			if (!selfView || !selfView->m_automateBtn) { return; }
			if (paramName.isEmpty())
			{
				selfView->m_automateBtn->setText(tr("Automate"));
			}
			else
			{
				const QString shortName = paramName.size() > 16 ? paramName.left(15) + QStringLiteral("…") : paramName;
				selfView->m_automateBtn->setText(tr("Auto: %1").arg(shortName));
				selfView->m_automateBtn->setToolTip(
					tr("Open automation lane for \"%1\" (last tweaked)").arg(paramName));
			}
		};
		if (instrument->hasLastTweakedParam())
		{
			updateAutoBtn(instrument->lastTweakedParamName());
		}
		instrument->setLastTweakedCallback([updateAutoBtn](FloatModel*, const QString& name) {
			updateAutoBtn(name);
		});
	}

	root->addLayout(headerRow);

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
	resize(360, 260);
}

Vst3InstrumentView::~Vst3InstrumentView()
{
	if (auto* inst = activeInstrument())
	{
		inst->setLastTweakedCallback(nullptr);
	}
}

Vst3Instrument* Vst3InstrumentView::activeInstrument() const
{
	if (!m_controlAlive || !m_controlAlive->load(std::memory_order_acquire))
	{
		return nullptr;
	}
	return const_cast<Vst3Instrument*>(castModel<Vst3Instrument>());
}

void Vst3InstrumentView::automateLastTweaked()
{
	auto* instrument = activeInstrument();
	if (!instrument) { return; }
	FloatModel* target = instrument->lastTweakedModel();
	if (!target) { return; }
	AutomationClip::ensureAutomationLaneForModel(target);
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
