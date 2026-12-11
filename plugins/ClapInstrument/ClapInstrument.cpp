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
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QTimer>
#include <QVBoxLayout>

#include "AudioEngine.h"
#include "AutomationClip.h"
#include "ClapPresetBar.h"
#include "ClapSubPluginFeatures.h"
#include "Engine.h"
#include "InstrumentPlayHandle.h"
#include "InstrumentTrack.h"
#include "Knob.h"
#include "MidiEvent.h"
#include "Song.h"
#include "TextFloat.h"
#include "TimeLineWidget.h"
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
	reconfigureAudio(static_cast<double>(ae->outputSampleRate()),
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
	auto rtLock = tryLockAudio();
	if (!rtLock.owns_lock()) { return false; }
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
		if (event.metaEvent() == MidiNoteTuning)
		{
			const double semitones = static_cast<double>(event.tuningCents()) / 100.0;
			inst->pushNoteExpression(channel, event.key(), CLAP_NOTE_EXPRESSION_TUNING, semitones, -1, sampleOffset);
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
	auto rtLock = tryLockAudio();
	auto* inst = rtLock.owns_lock() ? clapInstance() : nullptr;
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
	, m_controlAlive(instrument ? instrument->aliveToken() : nullptr)
{
	setAutoFillBackground(true);
	setMinimumSize(250, 220);
	setMaximumSize(QSize(10000, 10000));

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

	if (!instrument->paramBindings().empty())
	{
		m_automateBtn = new QPushButton(embed::getIconPixmap("automation"), tr("Automate"), this);
		m_automateBtn->setToolTip(tr("Create an automation clip for the last-tweaked parameter in this CLAP plugin"));
		connect(m_automateBtn, &QPushButton::clicked, this, &ClapInstrumentView::automateLastTweaked);
		headerRow->addWidget(m_automateBtn);

		QPointer<ClapInstrumentView> selfView(this);
		auto updateAutoBtn = [selfView](const QString& paramName) {
			if (!selfView || !selfView->m_automateBtn) { return; }
			if (paramName.isEmpty())
			{
				selfView->m_automateBtn->setText(tr("Automate"));
				selfView->m_automateBtn->setToolTip(tr("Create an automation clip for the last-tweaked parameter"));
			}
			else
			{
				const QString shortName = paramName.size() > 16 ? paramName.left(15) + QStringLiteral("…") : paramName;
				selfView->m_automateBtn->setText(tr("Auto: %1").arg(shortName));
				selfView->m_automateBtn->setToolTip(tr("Create an automation clip for \"%1\" (last tweaked)").arg(paramName));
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

	if (inst && inst->hasGui())
	{
		m_uiBtn = new QPushButton(tr("Show UI"), this);
		m_uiBtn->setCheckable(true);
		connect(m_uiBtn, &QPushButton::toggled, this, &ClapInstrumentView::toggleNativeGui);
		headerRow->addWidget(m_uiBtn);

		QPointer<ClapInstrumentView> selfView(this);
		inst->setGuiClosedCallback([selfView]() {
			if (!selfView) { return; }
			if (selfView->m_uiBtn)
			{
				QSignalBlocker blocker(selfView->m_uiBtn);
				selfView->m_uiBtn->setChecked(false);
				selfView->m_uiBtn->setText(tr("Show UI"));
			}
			if (selfView->m_embedHost) { selfView->m_embedHost->hide(); }
			if (selfView->m_paramsScroll) { selfView->m_paramsScroll->show(); }
		});
		inst->setGuiResizeCallback([selfView](uint32_t w, uint32_t h) {
			if (!selfView) { return; }
			if (selfView->m_embedHost && selfView->m_embedHost->isVisible())
			{
				selfView->m_embedHost->setFixedSize(static_cast<int>(w), static_cast<int>(h));
				selfView->adjustSize();
			}
			else if (selfView->m_guiWindow && selfView->m_guiWindow->isVisible())
			{
				selfView->m_guiWindow->resize(static_cast<int>(w), static_cast<int>(h));
			}
		});
	}
	root->addLayout(headerRow);

	// Native CLAP preset discovery/load + universal OpenLoops user preset selector
	if (inst && inst->isValid())
	{
		root->addWidget(new ClapPresetBar(instrument, this));
	}

	// Optional inline native UI container (used on X11/XCB, Windows, macOS)
	if (inst && inst->isEmbeddedGuiSupported())
	{
		m_embedHost = new QWidget(this);
		m_embedHost->setAttribute(Qt::WA_NativeWindow, true);
		m_embedHost->hide();
		root->addWidget(m_embedHost, 0, Qt::AlignCenter);
	}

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
	m_paramsScroll = scroll;
	root->addWidget(scroll, 1);
}

ClapInstrument* ClapInstrumentView::activeInstrument() const
{
	if (!m_controlAlive || !m_controlAlive->load(std::memory_order_acquire))
	{
		return nullptr;
	}
	return const_cast<ClapInstrumentView*>(this)->castModel<ClapInstrument>();
}

ClapInstrumentView::~ClapInstrumentView()
{
	if (auto* instrument = activeInstrument())
	{
		instrument->setLastTweakedCallback(nullptr);
		if (auto* inst = instrument->clapInstance())
		{
			inst->setGuiClosedCallback(nullptr);
			inst->setGuiResizeCallback(nullptr);
			inst->closeGui();
		}
	}
	if (m_guiWindow)
	{
		m_guiWindow->close();
		delete m_guiWindow;
	}
}

void ClapInstrumentView::automateLastTweaked()
{
	auto* instrument = activeInstrument();
	auto* song = Engine::getSong();
	if (!instrument || !song) { return; }

	FloatModel* target = instrument->lastTweakedModel();
	if (!target) { return; }

	TimePos startPos(0);
	TimePos clipLen(4, 0);
	if (const auto& timeline = song->getTimeline(Song::PlayMode::Song); timeline.loopEnabled())
	{
		const TimePos loopStart = timeline.loopBegin();
		const TimePos loopEnd = timeline.loopEnd();
		if (loopEnd > loopStart)
		{
			startPos = loopStart;
			clipLen = std::max(TimePos(1, 0), TimePos(loopEnd - loopStart));
		}
	}

	if (auto* clip = AutomationClip::createAutomationClipForModel(target, startPos, clipLen))
	{
		TextFloat::displayMessage(
			tr("Automation Clip Created"),
			tr("Automating \"%1\" in Song Editor").arg(clip->name()),
			embed::getIconPixmap("automation"), 2600);
	}
}

void ClapInstrumentView::showEvent(QShowEvent* event)
{
	InstrumentView::showEvent(event);
	if (m_autoOpenedGui || !m_uiBtn) { return; }
	if (QGuiApplication::platformName().contains(QStringLiteral("offscreen"), Qt::CaseInsensitive))
	{
		return;
	}
	m_autoOpenedGui = true;
	QTimer::singleShot(0, this, [this]() {
		if (m_uiBtn && !m_uiBtn->isChecked())
		{
			m_uiBtn->setChecked(true);
		}
	});
}

void ClapInstrumentView::toggleNativeGui(bool checked)
{
	auto* instrument = activeInstrument();
	if (!instrument) { return; }
	auto* inst = instrument->clapInstance();
	if (!inst) { return; }

	if (checked)
	{
		bool opened = false;
		if (m_embedHost && inst->isEmbeddedGuiSupported())
		{
			if (m_paramsScroll) { m_paramsScroll->hide(); }
			m_embedHost->show();
			opened = inst->openGui(m_embedHost);
			if (opened)
			{
				adjustSize();
			}
			else
			{
				m_embedHost->hide();
				if (m_paramsScroll) { m_paramsScroll->show(); }
			}
		}
		else
		{
			// Wayland / floating path: ClapPluginInstance hosts a real XWayland window safely
			opened = inst->openGui(nullptr);
		}

		if (m_uiBtn)
		{
			QSignalBlocker blocker(m_uiBtn);
			m_uiBtn->setChecked(opened);
			m_uiBtn->setText(opened ? tr("Hide UI") : tr("Show UI"));
		}
	}
	else
	{
		inst->closeGui();
		if (m_embedHost) { m_embedHost->hide(); }
		if (m_paramsScroll) { m_paramsScroll->show(); }
		if (m_guiWindow) { m_guiWindow->hide(); }
		if (m_uiBtn) { m_uiBtn->setText(tr("Show UI")); }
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
