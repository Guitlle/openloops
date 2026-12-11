/*
 * ClapEffect.cpp - Native CLAP audio effect plugin for OpenLoops Studio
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

#include "ClapEffect.h"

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

#include "AudioBuffer.h"
#include "AudioEngine.h"
#include "AutomationClip.h"
#include "ClapPresetBar.h"
#include "ClapSubPluginFeatures.h"
#include "Engine.h"
#include "Knob.h"
#include "Song.h"
#include "TextFloat.h"
#include "TimeLineWidget.h"
#include "embed.h"
#include "plugin_export.h"

namespace lmms
{

extern "C"
{

Plugin::Descriptor PLUGIN_EXPORT clapeffect_plugin_descriptor = {
	LMMS_STRINGIFY(PLUGIN_NAME),
	"CLAP",
	QT_TRANSLATE_NOOP("PluginBrowser",
		"Native CLAP audio effect host for OpenLoops Studio."),
	"OpenLoops Studio Contributors",
	0x0100,
	Plugin::Type::Effect,
	new PluginPixmapLoader("logo"),
	nullptr,
	new ClapSubPluginFeatures(Plugin::Type::Effect)
};

} // extern "C"

ClapFxControls::ClapFxControls(ClapEffect* effect, const QString& pluginId)
	: EffectControls(effect)
	, ClapControlBase(this, pluginId)
{
	connect(Engine::audioEngine(), &AudioEngine::sampleRateChanged,
		this, &ClapFxControls::onSampleRateChanged);
}

void ClapFxControls::onSampleRateChanged()
{
	auto* ae = Engine::audioEngine();
	if (!ae) { return; }
	reconfigureAudio(static_cast<double>(ae->outputSampleRate()),
		static_cast<uint32_t>(ae->framesPerPeriod()));
}

void ClapFxControls::saveSettings(QDomDocument& doc, QDomElement& parent)
{
	saveClapSettings(doc, parent);
}

void ClapFxControls::loadSettings(const QDomElement& parent)
{
	loadClapSettings(parent);
}

gui::EffectControlDialog* ClapFxControls::createView()
{
	return new gui::ClapFxControlDialog(this);
}

namespace gui
{

ClapFxControlDialog::ClapFxControlDialog(ClapFxControls* controls)
	: EffectControlDialog(controls)
	, m_controls(controls)
	, m_controlsAlive(controls ? controls->aliveToken() : nullptr)
{
	auto* root = new QVBoxLayout(this);
	root->setContentsMargins(8, 8, 8, 8);
	root->setSpacing(6);

	auto* inst = controls->clapInstance();
	QString title = controls->pluginId();
	if (inst && inst->descriptor() && inst->descriptor()->name)
	{
		title = QString::fromUtf8(inst->descriptor()->name);
	}

	auto* headerRow = new QHBoxLayout();
	headerRow->addWidget(new QLabel("<b>" + title + "</b>", this), 1);

	if (!controls->paramBindings().empty())
	{
		m_automateBtn = new QPushButton(embed::getIconPixmap("automation"), tr("Automate"), this);
		m_automateBtn->setToolTip(tr("Create an automation clip for the last-tweaked parameter in this CLAP effect"));
		connect(m_automateBtn, &QPushButton::clicked, this, &ClapFxControlDialog::automateLastTweaked);
		headerRow->addWidget(m_automateBtn);

		QPointer<ClapFxControlDialog> selfDlg(this);
		auto updateAutoBtn = [selfDlg](const QString& paramName) {
			if (!selfDlg || !selfDlg->m_automateBtn) { return; }
			if (paramName.isEmpty())
			{
				selfDlg->m_automateBtn->setText(tr("Automate"));
				selfDlg->m_automateBtn->setToolTip(tr("Create an automation clip for the last-tweaked parameter"));
			}
			else
			{
				const QString shortName = paramName.size() > 16 ? paramName.left(15) + QStringLiteral("…") : paramName;
				selfDlg->m_automateBtn->setText(tr("Auto: %1").arg(shortName));
				selfDlg->m_automateBtn->setToolTip(tr("Create an automation clip for \"%1\" (last tweaked)").arg(paramName));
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

	if (inst && inst->hasGui())
	{
		m_uiBtn = new QPushButton(tr("Show UI"), this);
		m_uiBtn->setCheckable(true);
		connect(m_uiBtn, &QPushButton::toggled, this, &ClapFxControlDialog::toggleNativeGui);
		headerRow->addWidget(m_uiBtn);

		QPointer<ClapFxControlDialog> selfDlg(this);
		inst->setGuiClosedCallback([selfDlg]() {
			if (!selfDlg) { return; }
			if (selfDlg->m_uiBtn)
			{
				QSignalBlocker blocker(selfDlg->m_uiBtn);
				selfDlg->m_uiBtn->setChecked(false);
				selfDlg->m_uiBtn->setText(tr("Show UI"));
			}
			if (selfDlg->m_embedHost) { selfDlg->m_embedHost->hide(); }
			if (selfDlg->m_paramsScroll) { selfDlg->m_paramsScroll->show(); }
		});
		inst->setGuiResizeCallback([selfDlg](uint32_t w, uint32_t h) {
			if (!selfDlg) { return; }
			if (selfDlg->m_embedHost && selfDlg->m_embedHost->isVisible())
			{
				selfDlg->m_embedHost->setFixedSize(static_cast<int>(w), static_cast<int>(h));
				selfDlg->adjustSize();
			}
			else if (selfDlg->m_guiWindow && selfDlg->m_guiWindow->isVisible())
			{
				selfDlg->m_guiWindow->resize(static_cast<int>(w), static_cast<int>(h));
			}
		});
	}
	root->addLayout(headerRow);

	if (inst && inst->isValid())
	{
		root->addWidget(new ClapPresetBar(controls, this));
	}

	if (inst && inst->isEmbeddedGuiSupported())
	{
		m_embedHost = new QWidget(this);
		m_embedHost->setAttribute(Qt::WA_NativeWindow, true);
		m_embedHost->hide();
		root->addWidget(m_embedHost, 0, Qt::AlignCenter);
	}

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
	m_paramsScroll = scroll;
	root->addWidget(scroll, 1);
	resize(360, 220);
}

ClapFxControls* ClapFxControlDialog::activeControls() const
{
	if (!m_controls || !m_controlsAlive || !m_controlsAlive->load(std::memory_order_acquire))
	{
		return nullptr;
	}
	return m_controls.data();
}

ClapFxControlDialog::~ClapFxControlDialog()
{
	if (auto* controls = activeControls())
	{
		controls->setLastTweakedCallback(nullptr);
		if (auto* inst = controls->clapInstance())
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

void ClapFxControlDialog::automateLastTweaked()
{
	auto* controls = activeControls();
	auto* song = Engine::getSong();
	if (!controls || !song) { return; }

	FloatModel* target = controls->lastTweakedModel();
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

void ClapFxControlDialog::showEvent(QShowEvent* event)
{
	EffectControlDialog::showEvent(event);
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

void ClapFxControlDialog::toggleNativeGui(bool checked)
{
	auto* controls = activeControls();
	if (!controls) { return; }
	auto* inst = controls->clapInstance();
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

ClapEffect::ClapEffect(Model* parent, const Descriptor::SubPluginFeatures::Key* key)
	: Effect(&clapeffect_plugin_descriptor, parent, key)
	, m_controls(this, key ? key->attributes["id"] : QString())
	, m_tmpOutput(std::max<size_t>(Engine::audioEngine()->framesPerPeriod(), 4096u))
	, m_sidechainInput(std::max<size_t>(Engine::audioEngine()->framesPerPeriod(), 4096u))
{
	const auto* inst = m_controls.clapInstance();
	setOkay(inst != nullptr && inst->isValid());
}

Effect::ProcessStatus ClapEffect::processAudioBufferImpl(AudioBuffer& inOut)
{
	const f_cnt_t frames = inOut.frames();
	auto* mainBuf = inOut.interleavedBuffer().asSampleFrames().data();

	auto rtLock = m_controls.tryLockAudio();
	if (!rtLock.owns_lock()) { return ProcessStatus::ContinueIfNotQuiet; }

	const auto* inst = m_controls.clapInstance();
	if (inst && inst->hasSidechainInput() && inOut.groupCount() > 1)
	{
		const auto scGroup = inOut.groupBuffers(1);
		if (scGroup.channels() >= 2 && static_cast<size_t>(frames) <= m_sidechainInput.size())
		{
			const float* scL = scGroup.buffer(0).data();
			const float* scR = scGroup.buffer(1).data();
			for (f_cnt_t f = 0; f < frames; ++f)
			{
				m_sidechainInput[f][0] = scL[f];
				m_sidechainInput[f][1] = scR[f];
			}
			rtLock.unlock();
			return processWithSidechain(mainBuf, m_sidechainInput.data(), frames);
		}
	}

	rtLock.unlock();
	return processWithSidechain(mainBuf, nullptr, frames);
}

Effect::ProcessStatus ClapEffect::processImpl(SampleFrame* buf, const f_cnt_t frames)
{
	return processWithSidechain(buf, nullptr, frames);
}

Effect::ProcessStatus ClapEffect::processWithSidechain(
	SampleFrame* buf, const SampleFrame* sidechain, const f_cnt_t frames)
{
	auto rtLock = m_controls.tryLockAudio();
	if (!rtLock.owns_lock()) { return ProcessStatus::ContinueIfNotQuiet; }

	auto* inst = m_controls.clapInstance();
	if (!inst || !inst->isValid()) { return ProcessStatus::ContinueIfNotQuiet; }

	if (static_cast<size_t>(frames) > m_tmpOutput.size())
	{
		return ProcessStatus::ContinueIfNotQuiet;
	}

	m_controls.syncModelsToClap(frames);
	inst->process(buf, m_tmpOutput.data(), static_cast<uint32_t>(frames),
		m_controls.currentTransport(), sidechain);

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
	return new ClapEffect(parent, static_cast<const KeyType*>(data));
}

} // extern "C"

} // namespace lmms
