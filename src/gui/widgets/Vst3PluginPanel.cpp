/*
 * Vst3PluginPanel.cpp - Shared VST3 plugin panel: header, presets, native editor embed, knob grid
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

#include "Vst3PluginPanel.h"

#include <algorithm>

#include <QGridLayout>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QTimer>
#include <QVBoxLayout>

#include "AutomationClip.h"
#include "Knob.h"
#include "Vst3ControlBase.h"
#include "Vst3PluginInstance.h"
#include "Vst3PresetBar.h"
#include "embed.h"

namespace lmms::gui
{

Vst3PluginPanel::Vst3PluginPanel(Vst3ControlBase* controlBase, QWidget* parent)
	: QWidget(parent)
	, m_controlBase(controlBase)
	, m_controlAlive(controlBase ? controlBase->aliveToken() : nullptr)
	, m_ownerModel(controlBase ? controlBase->ownerModel() : nullptr)
{
	if (m_ownerModel)
	{
		connect(m_ownerModel, &QObject::destroyed, this, [this]() {
			m_controlBase = nullptr;
			m_boundInstance = nullptr;
		}, Qt::DirectConnection);
	}

	m_root = new QVBoxLayout(this);
	m_root->setContentsMargins(8, 8, 8, 8);
	m_root->setSpacing(6);

	if (auto* cb = activeControlBase())
	{
		QPointer<Vst3PluginPanel> self(this);
		cb->setInstanceReloadedCallback([self]() {
			if (self) { self->rebuild(); }
		});
	}

	rebuild();
}

Vst3PluginPanel::~Vst3PluginPanel()
{
	detachFromInstance();
	if (auto* cb = activeControlBase())
	{
		cb->setLastTweakedCallback(nullptr);
		cb->setInstanceReloadedCallback(nullptr);
	}
	m_controlBase = nullptr;
}

Vst3ControlBase* Vst3PluginPanel::activeControlBase() const
{
	if (!m_controlBase || !m_controlAlive || !m_controlAlive->load(std::memory_order_acquire))
	{
		return nullptr;
	}
	return m_controlBase;
}

Vst3PluginInstance* Vst3PluginPanel::activeInstance() const
{
	auto* cb = activeControlBase();
	return cb ? cb->vst3Instance() : nullptr;
}

void Vst3PluginPanel::detachFromInstance()
{
	if (auto* inst = activeInstance(); inst && inst == m_boundInstance)
	{
		inst->setGuiClosedCallback(nullptr);
		inst->setGuiResizeCallback(nullptr);
		inst->closeGui();
	}
	m_boundInstance = nullptr;
}

void Vst3PluginPanel::rebuild()
{
	detachFromInstance();

	if (auto* cb = activeControlBase())
	{
		cb->setLastTweakedCallback(nullptr);
	}

	if (m_content)
	{
		m_root->removeWidget(m_content);
		delete m_content;
		m_content = nullptr;
	}
	m_uiBtn = nullptr;
	m_automateBtn = nullptr;
	m_presetBar = nullptr;
	m_embedHost = nullptr;
	m_paramsScroll = nullptr;
	m_knobCount = 0;

	++m_rebuildCount;

	auto* content = new QWidget(this);
	m_content = content;
	auto* layout = new QVBoxLayout(content);
	layout->setContentsMargins(0, 0, 0, 0);
	layout->setSpacing(6);

	auto* cb = activeControlBase();
	auto* inst = cb ? cb->vst3Instance() : nullptr;
	m_boundInstance = inst;

	QString title = cb ? cb->pluginId() : tr("VST3");
	if (inst && !inst->pluginName().empty())
	{
		title = QString::fromStdString(inst->pluginName());
		if (!inst->pluginVendor().empty())
		{
			title += QStringLiteral(" — ") + QString::fromStdString(inst->pluginVendor());
		}
	}

	auto* headerRow = new QHBoxLayout();
	headerRow->setSpacing(6);
	headerRow->addWidget(new QLabel(QStringLiteral("<span style='color:#2dd4bf;font-weight:bold;'>[VST3]</span> "), content));
	headerRow->addWidget(new QLabel(QStringLiteral("<b>") + title.toHtmlEscaped() + QStringLiteral("</b>"), content), 1);

	if (cb && !cb->paramBindings().empty())
	{
		m_automateBtn = new QPushButton(embed::getIconPixmap("automation"), tr("Automate"), content);
		m_automateBtn->setToolTip(tr("Open collapsible automation lane for the last-tweaked VST3 parameter"));
		connect(m_automateBtn, &QPushButton::clicked, this, &Vst3PluginPanel::automateLastTweaked);
		headerRow->addWidget(m_automateBtn);

		QPointer<Vst3PluginPanel> self(this);
		auto updateAutoBtn = [self](const QString& paramName) {
			if (!self || !self->m_automateBtn) { return; }
			if (paramName.isEmpty())
			{
				self->m_automateBtn->setText(tr("Automate"));
			}
			else
			{
				const QString shortName = paramName.size() > 16
					? paramName.left(15) + QStringLiteral("…")
					: paramName;
				self->m_automateBtn->setText(tr("Auto: %1").arg(shortName));
				self->m_automateBtn->setToolTip(
					tr("Open automation lane for \"%1\" (last tweaked)").arg(paramName));
			}
		};
		if (cb->hasLastTweakedParam())
		{
			updateAutoBtn(cb->lastTweakedParamName());
		}
		cb->setLastTweakedCallback([updateAutoBtn](FloatModel*, const QString& name) {
			updateAutoBtn(name);
		});
	}

	if (inst && inst->isValid() && inst->hasGui())
	{
		m_uiBtn = new QPushButton(tr("Show UI"), content);
		m_uiBtn->setCheckable(true);
		m_uiBtn->setToolTip(tr("Toggle the plugin's native VST3 editor window"));
		connect(m_uiBtn, &QPushButton::toggled, this, &Vst3PluginPanel::toggleNativeGui);
		headerRow->addWidget(m_uiBtn);

		QPointer<Vst3PluginPanel> self(this);
		inst->setGuiClosedCallback([self]() {
			if (self) { self->onGuiClosed(); }
		});
		inst->setGuiResizeCallback([self](uint32_t w, uint32_t h) {
			if (self) { self->onGuiResized(w, h); }
		});
	}

	layout->addLayout(headerRow);

	// Factory programs + .vstpreset selector bar
	if (cb && inst && inst->isValid())
	{
		m_presetBar = new Vst3PresetBar(cb, content);
		layout->addWidget(m_presetBar);
	}

	// Inline native X11 editor container (hidden when showing fallback knob grid)
	if (inst && inst->isValid() && inst->hasGui() && inst->isEmbeddedGuiSupported())
	{
		m_embedHost = new QWidget(content);
		m_embedHost->setAttribute(Qt::WA_NativeWindow, true);
		m_embedHost->hide();
		layout->addWidget(m_embedHost, 0, Qt::AlignCenter);
	}

	// Fallback / automatable parameter knob grid
	auto* scroll = new QScrollArea(content);
	scroll->setWidgetResizable(true);
	auto* gridHost = new QWidget(scroll);
	auto* grid = new QGridLayout(gridHost);
	grid->setSpacing(6);

	if (cb)
	{
		const auto& params = cb->paramBindings();
		const int cols = 4;
		const size_t maxDisplayed = std::min<size_t>(params.size(), 64);
		for (size_t i = 0; i < maxDisplayed; ++i)
		{
			auto* knob = new Knob(KnobType::Bright26, gridHost);
			knob->setModel(params[i].model.get());
			knob->setLabel(QString::fromStdString(params[i].info.name));
			knob->setHintText(QString::fromStdString(params[i].info.name) + QStringLiteral(":"), QString());
			grid->addWidget(knob, static_cast<int>(i / cols), static_cast<int>(i % cols));
		}
		m_knobCount = static_cast<int>(maxDisplayed);
	}

	scroll->setWidget(gridHost);
	m_paramsScroll = scroll;
	layout->addWidget(scroll, 1);

	m_root->addWidget(content, 1);
	emit preferredSizeChanged();
}

void Vst3PluginPanel::showEvent(QShowEvent* event)
{
	QWidget::showEvent(event);
	if (!m_autoOpenEnabled || m_autoOpenedGui || !m_uiBtn) { return; }
	if (QGuiApplication::platformName().contains(QStringLiteral("offscreen"), Qt::CaseInsensitive))
	{
		return;
	}
	m_autoOpenedGui = true;
	QPointer<Vst3PluginPanel> self(this);
	QTimer::singleShot(0, this, [self]() {
		if (self && self->m_uiBtn && !self->m_uiBtn->isChecked())
		{
			self->m_uiBtn->setChecked(true);
		}
	});
}

void Vst3PluginPanel::updateUiButton(bool open)
{
	if (!m_uiBtn) { return; }
	QSignalBlocker blocker(m_uiBtn);
	m_uiBtn->setChecked(open);
	m_uiBtn->setText(open ? tr("Hide UI") : tr("Show UI"));
}

void Vst3PluginPanel::onGuiClosed()
{
	updateUiButton(false);
	if (m_embedHost) { m_embedHost->hide(); }
	if (m_paramsScroll) { m_paramsScroll->show(); }
	adjustSize();
	emit preferredSizeChanged();
}

void Vst3PluginPanel::onGuiResized(uint32_t w, uint32_t h)
{
	if (m_embedHost && m_embedHost->isVisible())
	{
		m_embedHost->setFixedSize(static_cast<int>(w), static_cast<int>(h));
		adjustSize();
		emit preferredSizeChanged();
	}
}

bool Vst3PluginPanel::setNativeGuiVisible(bool visible)
{
	if (m_uiBtn)
	{
		if (m_uiBtn->isChecked() != visible)
		{
			m_uiBtn->setChecked(visible);
		}
		else
		{
			toggleNativeGui(visible);
		}
		return isNativeGuiVisible();
	}
	toggleNativeGui(visible);
	return isNativeGuiVisible();
}

bool Vst3PluginPanel::isNativeGuiVisible() const
{
	auto* inst = activeInstance();
	return inst && inst->isGuiOpen();
}

void Vst3PluginPanel::toggleNativeGui(bool checked)
{
	auto* inst = activeInstance();
	if (!inst)
	{
		updateUiButton(false);
		return;
	}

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
				uint32_t w = 0, h = 0;
				if (inst->getGuiSize(w, h) && w > 0 && h > 0)
				{
					m_embedHost->setFixedSize(static_cast<int>(w), static_cast<int>(h));
				}
				adjustSize();
				emit preferredSizeChanged();
			}
			else
			{
				m_embedHost->hide();
				if (m_paramsScroll) { m_paramsScroll->show(); }
			}
		}
		else
		{
			// Wayland / floating path: Vst3PluginInstance owns a safe XWayland or Qt top-level window
			opened = inst->openGui(nullptr);
		}
		updateUiButton(opened);
	}
	else
	{
		inst->closeGui();
		if (m_embedHost) { m_embedHost->hide(); }
		if (m_paramsScroll) { m_paramsScroll->show(); }
		updateUiButton(false);
		adjustSize();
		emit preferredSizeChanged();
	}
}

void Vst3PluginPanel::automateLastTweaked()
{
	auto* cb = activeControlBase();
	if (!cb) { return; }
	FloatModel* target = cb->lastTweakedModel();
	if (!target) { return; }
	AutomationClip::ensureAutomationLaneForModel(target);
}

} // namespace lmms::gui
