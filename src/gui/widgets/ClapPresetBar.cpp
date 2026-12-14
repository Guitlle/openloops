/*
 * ClapPresetBar.cpp - Searchable CLAP preset selector bar (native CLAP + user state presets)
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

#include "ClapPresetBar.h"

#include <QComboBox>
#include <QDialog>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPointer>
#include <QPushButton>
#include <QSet>
#include <QVBoxLayout>

#include "ClapControlBase.h"
#include "Engine.h"

namespace lmms::gui
{

ClapPresetBar::ClapPresetBar(ClapControlBase* controlBase, QWidget* parent)
	: QWidget(parent)
	, m_controlBase(controlBase)
	, m_controlAlive(controlBase ? controlBase->aliveToken() : nullptr)
	, m_ownerModel(controlBase ? controlBase->ownerModel() : nullptr)
{
	if (m_ownerModel)
	{
		connect(m_ownerModel, &QObject::destroyed, this, [this]() {
			m_controlBase = nullptr;
		}, Qt::DirectConnection);
	}

	auto* row = new QHBoxLayout(this);
	row->setContentsMargins(0, 0, 0, 0);
	row->setSpacing(4);

	m_prevBtn = new QPushButton(QStringLiteral("◀"), this);
	m_prevBtn->setFixedWidth(26);
	m_prevBtn->setToolTip(tr("Previous preset"));
	connect(m_prevBtn, &QPushButton::clicked, this, &ClapPresetBar::stepPrevious);
	row->addWidget(m_prevBtn);

	m_presetBtn = new QPushButton(tr("Presets ▾"), this);
	m_presetBtn->setToolTip(tr("Browse and search CLAP factory & user presets"));
	m_presetBtn->setStyleSheet(QStringLiteral("QPushButton { text-align: left; padding: 3px 8px; }"));
	connect(m_presetBtn, &QPushButton::clicked, this, &ClapPresetBar::openPresetBrowser);
	row->addWidget(m_presetBtn, 1);

	m_nextBtn = new QPushButton(QStringLiteral("▶"), this);
	m_nextBtn->setFixedWidth(26);
	m_nextBtn->setToolTip(tr("Next preset"));
	connect(m_nextBtn, &QPushButton::clicked, this, &ClapPresetBar::stepNext);
	row->addWidget(m_nextBtn);

	m_saveBtn = new QPushButton(tr("Save"), this);
	m_saveBtn->setToolTip(tr("Save current CLAP plugin state as a user preset"));
	auto* cb = activeControlBase();
	const bool canSave = cb && cb->clapInstance()
		&& cb->clapInstance()->supportsState();
	m_saveBtn->setEnabled(canSave);
	connect(m_saveBtn, &QPushButton::clicked, this, &ClapPresetBar::savePresetPrompt);
	row->addWidget(m_saveBtn);

	if (cb)
	{
		// If ClapManager already indexed this plugin (or it uses fast local presets like OB-Xf/Dexed),
		// adopt the preset list right away so the count badge is immediately visible.
		const QString pid = cb->pluginId();
		const bool fastLocal = pid.contains(QLatin1String("ob-xf"), Qt::CaseInsensitive)
			|| pid.contains(QLatin1String("dexed"), Qt::CaseInsensitive);
		if (auto* mgr = Engine::getClapManager();
			(mgr && mgr->hasCachedPresets(pid.toStdString())) || fastLocal)
		{
			ensurePresetsLoaded(false);
		}

		QPointer<ClapPresetBar> self(this);
		cb->setPresetChangedCallback([self](const QString& name) {
			if (!self) { return; }
			self->syncIndexFromName(name);
			self->updateButtonLabel();
		});
	}

	updateButtonLabel();
}

ClapPresetBar::~ClapPresetBar()
{
	if (auto* cb = activeControlBase())
	{
		cb->setPresetChangedCallback(nullptr);
	}
	m_controlBase = nullptr;
}

ClapControlBase* ClapPresetBar::activeControlBase() const
{
	if (!m_controlBase || !m_controlAlive || !m_controlAlive->load(std::memory_order_acquire))
	{
		return nullptr;
	}
	return m_controlBase;
}

void ClapPresetBar::refreshPresets(bool forceRescan)
{
	auto* cb = activeControlBase();
	if (!cb) { return; }
	m_presets = cb->availablePresets(forceRescan);
	m_presetsLoaded = true;
	syncIndexFromName(cb->currentPresetName());
	updateButtonLabel();
}

void ClapPresetBar::ensurePresetsLoaded(bool forceRescan)
{
	auto* cb = activeControlBase();
	if (!cb) { return; }
	if (m_presetsLoaded && !forceRescan) { return; }

	m_presets = cb->availablePresets(forceRescan);
	m_presetsLoaded = true;
	syncIndexFromName(cb->currentPresetName());
}

void ClapPresetBar::syncIndexFromName(const QString& presetName)
{
	m_currentIndex = -1;
	if (presetName.isEmpty() || m_presets.empty()) { return; }

	const QString needle = presetName.toLower();
	for (size_t i = 0; i < m_presets.size(); ++i)
	{
		if (QString::fromStdString(m_presets[i].name).toLower() == needle)
		{
			m_currentIndex = static_cast<int>(i);
			return;
		}
	}
}

void ClapPresetBar::updateButtonLabel()
{
	if (!m_presetBtn) { return; }

	QString label;
	auto* cb = activeControlBase();
	if (cb && !cb->currentPresetName().isEmpty())
	{
		label = cb->currentPresetName();
		if (m_presetsLoaded && m_currentIndex >= 0 && m_currentIndex < static_cast<int>(m_presets.size()))
		{
			const QString cat = QString::fromStdString(m_presets[m_currentIndex].category);
			if (!cat.isEmpty())
			{
				label = QStringLiteral("[%1] %2").arg(cat, label);
			}
		}
	}
	else if (m_presetsLoaded)
	{
		if (m_presets.empty())
		{
			label = tr("Use Show UI or Save");
			m_presetBtn->setToolTip(tr("This plugin does not expose CLAP preset discovery. "
				"Open Show UI to browse factory banks, or click Save to store .clapstate presets here."));
		}
		else
		{
			label = tr("Select Preset (%1)").arg(m_presets.size());
			m_presetBtn->setToolTip(tr("Browse and search CLAP factory & user presets"));
		}
	}
	else
	{
		label = tr("Presets");
	}

	if (label.size() > 42)
	{
		label = label.left(41) + QStringLiteral("…");
	}
	m_presetBtn->setText(label + QStringLiteral(" ▾"));
}

bool ClapPresetBar::selectPresetByIndex(int index)
{
	auto* cb = activeControlBase();
	if (!cb) { return false; }
	ensurePresetsLoaded(false);
	if (index < 0 || index >= static_cast<int>(m_presets.size())) { return false; }

	const bool ok = cb->loadPreset(m_presets[static_cast<size_t>(index)]);
	if (ok)
	{
		m_currentIndex = index;
		updateButtonLabel();
	}
	return ok;
}

void ClapPresetBar::stepPrevious()
{
	ensurePresetsLoaded(false);
	if (m_presets.empty())
	{
		updateButtonLabel();
		return;
	}
	const int count = static_cast<int>(m_presets.size());
	const int nextIdx = (m_currentIndex <= 0) ? (count - 1) : (m_currentIndex - 1);
	selectPresetByIndex(nextIdx);
}

void ClapPresetBar::stepNext()
{
	ensurePresetsLoaded(false);
	if (m_presets.empty())
	{
		updateButtonLabel();
		return;
	}
	const int count = static_cast<int>(m_presets.size());
	const int nextIdx = (m_currentIndex < 0 || m_currentIndex + 1 >= count) ? 0 : (m_currentIndex + 1);
	selectPresetByIndex(nextIdx);
}

void ClapPresetBar::openPresetBrowser()
{
	if (!activeControlBase()) { return; }
	ensurePresetsLoaded(false);
	updateButtonLabel();

	QDialog dlg(this);
	dlg.setWindowTitle(tr("CLAP Preset Browser"));
	dlg.resize(520, 440);

	auto* root = new QVBoxLayout(&dlg);
	root->setContentsMargins(10, 10, 10, 10);
	root->setSpacing(6);

	auto* filterRow = new QHBoxLayout();
	auto* categoryCombo = new QComboBox(&dlg);
	categoryCombo->setMinimumWidth(160);
	filterRow->addWidget(categoryCombo);

	auto* searchEdit = new QLineEdit(&dlg);
	searchEdit->setPlaceholderText(tr("Search presets by name, category, or author..."));
	searchEdit->setClearButtonEnabled(true);
	filterRow->addWidget(searchEdit, 1);

	auto* rescanBtn = new QPushButton(tr("Rescan"), &dlg);
	rescanBtn->setToolTip(tr("Rescan factory and user presets for this CLAP plugin"));
	filterRow->addWidget(rescanBtn);
	root->addLayout(filterRow);

	auto* listWidget = new QListWidget(&dlg);
	listWidget->setUniformItemSizes(true);
	root->addWidget(listWidget, 1);

	auto* footerRow = new QHBoxLayout();
	auto* countLabel = new QLabel(&dlg);
	footerRow->addWidget(countLabel, 1);
	auto* loadBtn = new QPushButton(tr("Load"), &dlg);
	loadBtn->setDefault(true);
	auto* closeBtn = new QPushButton(tr("Close"), &dlg);
	footerRow->addWidget(loadBtn);
	footerRow->addWidget(closeBtn);
	root->addLayout(footerRow);

	auto populateCategories = [&]() {
		const QString prevCat = categoryCombo->currentData().toString();
		categoryCombo->blockSignals(true);
		categoryCombo->clear();
		categoryCombo->addItem(tr("All Categories (%1)").arg(m_presets.size()), QString());

		QStringList cats;
		QSet<QString> seen;
		for (const auto& p : m_presets)
		{
			const QString c = QString::fromStdString(p.category);
			if (!c.isEmpty() && !seen.contains(c))
			{
				seen.insert(c);
				cats.append(c);
			}
		}
		cats.sort(Qt::CaseInsensitive);
		for (const QString& c : cats)
		{
			categoryCombo->addItem(c, c);
		}
		const int prevIdx = categoryCombo->findData(prevCat);
		categoryCombo->setCurrentIndex(prevIdx >= 0 ? prevIdx : 0);
		categoryCombo->blockSignals(false);
	};

	auto populateList = [&]() {
		const QString catFilter = categoryCombo->currentData().toString();
		const QString query = searchEdit->text().trimmed().toLower();

		listWidget->setUpdatesEnabled(false);
		listWidget->clear();

		int shown = 0;
		for (size_t i = 0; i < m_presets.size(); ++i)
		{
			const auto& p = m_presets[i];
			const QString cat = QString::fromStdString(p.category);
			if (!catFilter.isEmpty() && cat != catFilter) { continue; }

			const QString name = QString::fromStdString(p.name);
			const QString creator = QString::fromStdString(p.creator);
			if (!query.isEmpty()
				&& !name.toLower().contains(query)
				&& !cat.toLower().contains(query)
				&& !creator.toLower().contains(query))
			{
				continue;
			}

			QString display = cat.isEmpty() ? name : QStringLiteral("[%1]  %2").arg(cat, name);
			if (!creator.isEmpty())
			{
				display += QStringLiteral("  —  %1").arg(creator);
			}
			auto* item = new QListWidgetItem(display, listWidget);
			item->setData(Qt::UserRole, static_cast<int>(i));
			if (static_cast<int>(i) == m_currentIndex)
			{
				listWidget->setCurrentItem(item);
			}
			++shown;
		}

		listWidget->setUpdatesEnabled(true);
		countLabel->setText(tr("Showing %1 of %2 preset(s)").arg(shown).arg(m_presets.size()));
	};

	auto loadSelected = [&](bool closeAfter) {
		auto* cur = listWidget->currentItem();
		if (!cur) { return; }
		const int idx = cur->data(Qt::UserRole).toInt();
		if (selectPresetByIndex(idx) && closeAfter)
		{
			dlg.accept();
		}
	};

	populateCategories();
	populateList();
	searchEdit->setFocus();

	connect(categoryCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), &dlg, [&](int) {
		populateList();
	});
	connect(searchEdit, &QLineEdit::textChanged, &dlg, [&](const QString&) {
		populateList();
	});
	connect(rescanBtn, &QPushButton::clicked, &dlg, [&]() {
		ensurePresetsLoaded(true);
		populateCategories();
		populateList();
		updateButtonLabel();
	});
	connect(listWidget, &QListWidget::itemClicked, &dlg, [&](QListWidgetItem*) {
		loadSelected(false);
	});
	connect(listWidget, &QListWidget::itemDoubleClicked, &dlg, [&](QListWidgetItem*) {
		loadSelected(true);
	});
	connect(loadBtn, &QPushButton::clicked, &dlg, [&]() {
		loadSelected(true);
	});
	connect(closeBtn, &QPushButton::clicked, &dlg, &QDialog::reject);

	dlg.exec();
}

void ClapPresetBar::savePresetPrompt()
{
	auto* cb = activeControlBase();
	if (!cb) { return; }
	const QString defaultName = cb->currentPresetName().isEmpty()
		? tr("My Preset")
		: cb->currentPresetName();

	QPointer<ClapPresetBar> self(this);
	bool ok = false;
	const QString name = QInputDialog::getText(
		this,
		tr("Save CLAP User Preset"),
		tr("Preset name:"),
		QLineEdit::Normal,
		defaultName,
		&ok);
	if (!self || !ok || name.trimmed().isEmpty()) { return; }

	cb = activeControlBase();
	if (!cb) { return; }

	if (cb->saveUserPreset(name.trimmed()))
	{
		ensurePresetsLoaded(false);
		// User presets are scanned fresh by availablePresets() without invalidating factory cache
		m_presets = cb->availablePresets(false);
		m_presetsLoaded = true;
		syncIndexFromName(cb->currentPresetName());
		updateButtonLabel();
	}
}

} // namespace lmms::gui
