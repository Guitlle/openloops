/*
 * ContentManagerDialog.cpp - In-app SoundFont, CLAP plugin & content installer UI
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

#include "ContentManagerDialog.h"

#include <QCoreApplication>
#include <QDesktopServices>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QMessageBox>
#include <QMenu>
#include <QPushButton>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>

#include "ClapManager.h"
#include "Engine.h"
#include "Vst3Manager.h"

namespace lmms::gui
{

ContentManagerDialog::ContentManagerDialog(QWidget* parent)
	: QDialog(parent)
{
	setWindowTitle(tr("OpenLoops Content & Plugin Manager"));
	resize(840, 500);

	auto* root = new QVBoxLayout(this);

	auto* topBar = new QHBoxLayout();
	m_categoryFilter = new QComboBox(this);
	m_categoryFilter->addItem(tr("All Categories"), "");
	m_categoryFilter->addItem(tr("SFZ Instruments & Drums"), "sfz_pack");
	m_categoryFilter->addItem(tr("SoundFonts"), "soundfont");
	m_categoryFilter->addItem(tr("CLAP Plugins"), "clap_plugin");
	m_categoryFilter->addItem(tr("VST3 Plugins"), "vst3_plugin");
	m_categoryFilter->addItem(tr("Sample Packs"), "sample_pack");
	topBar->addWidget(m_categoryFilter);

	m_searchBox = new QLineEdit(this);
	m_searchBox->setPlaceholderText(tr("Filter SFZ drum kits, pianos, SoundFonts, CLAP/VST3..."));
	topBar->addWidget(m_searchBox, 1);

	auto importFiles = [this](const QStringList& files) {
		if (files.isEmpty()) { return; }

		QStringList summary;
		QStringList errors;
		for (const QString& f : files)
		{
			m_statusLabel->setText(tr("Importing %1...").arg(QFileInfo(f).fileName()));
			QCoreApplication::processEvents();
			const auto res = m_manager.importLocalPackage(f);
			if (res.ok)
			{
				for (const QString& c : res.installedClapFiles)
				{
					summary.append(tr("CLAP: %1").arg(QFileInfo(c).fileName()));
				}
				for (const QString& v : res.installedVst3Bundles)
				{
					summary.append(tr("VST3: %1").arg(QFileInfo(v).fileName()));
				}
				for (const QString& sf : res.installedSoundfonts)
				{
					summary.append(tr("SoundFont: %1").arg(QFileInfo(sf).fileName()));
				}
				for (const QString& sfz : res.installedSfzPacks)
				{
					summary.append(tr("SFZ Pack: %1").arg(QFileInfo(sfz).fileName()));
				}
				for (const QString& d : res.installedDataDirs)
				{
					if (!res.installedSfzPacks.contains(d))
					{
						summary.append(tr("Data: %1").arg(d));
					}
				}
			}
			else
			{
				errors.append(res.error);
			}
		}

		if (!summary.isEmpty())
		{
			m_statusLabel->setText(tr("Imported %1 item(s).").arg(summary.size()));
			QMessageBox::information(this, tr("Import Complete"),
				tr("Imported into OpenLoops Studio:\n\n• %1\n\nNewly added CLAP/VST3 plugins appear in the Instrument Plugins sidebar & Mixer → Add Effect; SFZ kits appear inside MultiSampler.")
					.arg(summary.join(QStringLiteral("\n• "))));
		}
		if (!errors.isEmpty())
		{
			m_statusLabel->setText(errors.first());
			QMessageBox::warning(this, tr("Import Warning"), errors.join(QStringLiteral("\n")));
		}
		populateTable();
	};

	auto* importBtn = new QToolButton(this);
	importBtn->setText(tr("Import Package..."));
	importBtn->setPopupMode(QToolButton::MenuButtonPopup);
	importBtn->setToolTip(tr("Extract and install CLAP/VST3 plugins, SFZ instrument/drum packs, or SoundFonts from a local .deb, .zip, .tar.*, .7z, .clap, .vst3, .sf2, or .sf3 file"));
	auto pickFiles = [this, importFiles]() {
		importFiles(QFileDialog::getOpenFileNames(
			this,
			tr("Import Plugin Package, SFZ Pack, or SoundFont"),
			QDir::homePath() + QStringLiteral("/Downloads"),
			tr("Packages & SoundFonts (*.deb *.zip *.tar.gz *.tgz *.tar.xz *.tar.zst *.7z *.clap *.vst3 *.sf2 *.sf3);;All Files (*)")));
	};
	connect(importBtn, &QToolButton::clicked, this, pickFiles);
	auto* importMenu = new QMenu(importBtn);
	importMenu->addAction(tr("Import package / plugin file..."), this, pickFiles);
	importMenu->addAction(tr("Import VST3 bundle or SFZ folder..."), this, [this, importFiles]() {
		const QString dir = QFileDialog::getExistingDirectory(this, tr("Select a .vst3 Bundle or SFZ Pack Folder"),
			QDir::homePath() + QStringLiteral("/Downloads"));
		if (!dir.isEmpty()) { importFiles({dir}); }
	});
	importBtn->setMenu(importMenu);
	topBar->addWidget(importBtn);

	auto* rescanBtn = new QPushButton(tr("Rescan Plugins"), this);
	rescanBtn->setToolTip(tr("Rescan CLAP (~/.clap, /usr/lib/clap) and VST3 (~/.vst3, /usr/lib/vst3) folders plus OpenLoops plugin folders"));
	connect(rescanBtn, &QPushButton::clicked, this, [this]() {
		int clapCount = 0;
		int vst3Count = 0;
		if (auto* clapMgr = Engine::getClapManager())
		{
			clapMgr->addSearchPath(m_manager.clapDir());
			clapMgr->scanPlugins();
			clapCount = static_cast<int>(clapMgr->plugins().size());
		}
		if (auto* vst3Mgr = Engine::getVst3Manager())
		{
			vst3Mgr->addSearchPath(m_manager.vst3Dir());
			vst3Mgr->scanPlugins();
			vst3Count = static_cast<int>(vst3Mgr->plugins().size());
		}
		m_statusLabel->setText(tr("Plugin scan complete: %1 CLAP, %2 VST3 plugin(s) discovered.")
			.arg(clapCount).arg(vst3Count));
	});
	topBar->addWidget(rescanBtn);
	root->addLayout(topBar);

	m_table = new QTableWidget(this);
	m_table->setColumnCount(5);
	m_table->setHorizontalHeaderLabels({
		tr("Name"), tr("Category"), tr("License"), tr("Size"), tr("Action")
	});
	m_table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
	m_table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
	m_table->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
	m_table->horizontalHeader()->setSectionResizeMode(3, QHeaderView::ResizeToContents);
	m_table->horizontalHeader()->setSectionResizeMode(4, QHeaderView::ResizeToContents);
	m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
	m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
	m_table->verticalHeader()->setVisible(false);
	root->addWidget(m_table, 1);

	m_progressBar = new QProgressBar(this);
	m_progressBar->setVisible(false);
	root->addWidget(m_progressBar);

	auto* bottomBar = new QHBoxLayout();
	m_statusLabel = new QLabel(tr("Install directory: %1").arg(m_manager.baseDir()), this);
	bottomBar->addWidget(m_statusLabel, 1);
	auto* closeBtn = new QPushButton(tr("Close"), this);
	connect(closeBtn, &QPushButton::clicked, this, &QDialog::accept);
	bottomBar->addWidget(closeBtn);
	root->addLayout(bottomBar);

	connect(m_categoryFilter, QOverload<int>::of(&QComboBox::currentIndexChanged),
		this, &ContentManagerDialog::populateTable);
	connect(m_searchBox, &QLineEdit::textChanged,
		this, &ContentManagerDialog::populateTable);

	connect(&m_manager, &ContentManager::catalogLoaded, this, &ContentManagerDialog::populateTable);
	connect(&m_manager, &ContentManager::downloadProgress, this, &ContentManagerDialog::onDownloadProgress);
	connect(&m_manager, &ContentManager::installFinished, this, &ContentManagerDialog::onInstallFinished);
	connect(&m_manager, &ContentManager::installFailed, this, &ContentManagerDialog::onInstallFailed);
	connect(&m_manager, &ContentManager::itemUninstalled, this, &ContentManagerDialog::populateTable);

	loadDefaultCatalog();
}

void ContentManagerDialog::selectCategory(const QString& categoryId)
{
	if (!m_categoryFilter) { return; }
	const int idx = m_categoryFilter->findData(categoryId);
	if (idx >= 0)
	{
		m_categoryFilter->setCurrentIndex(idx);
	}
}

void ContentManagerDialog::loadDefaultCatalog()
{
	const QString appDir = QCoreApplication::applicationDirPath();
	const QStringList candidates = {
		appDir + "/../data/content/catalog.json",
		appDir + "/../share/lmms/content/catalog.json",
		appDir + "/data/content/catalog.json",
		m_manager.baseDir() + "/catalog.json"
	};
	for (const QString& path : candidates)
	{
		if (QFileInfo::exists(path))
		{
			m_manager.loadCatalogFromFile(path);
			return;
		}
	}
	m_statusLabel->setText(tr("Starter catalog not found."));
}

void ContentManagerDialog::populateTable()
{
	const QString cat = m_categoryFilter->currentData().toString();
	const QString query = m_searchBox->text().trimmed().toLower();

	auto friendlyCategory = [](const QString& c) -> QString {
		if (c == QStringLiteral("sfz_pack")) { return tr("SFZ Pack"); }
		if (c == QStringLiteral("soundfont")) { return tr("SoundFont"); }
		if (c == QStringLiteral("clap_plugin")) { return tr("CLAP"); }
		if (c == QStringLiteral("vst3_plugin")) { return tr("VST3"); }
		if (c == QStringLiteral("sample_pack")) { return tr("Sample Pack"); }
		return c;
	};

	m_table->setRowCount(0);
	for (const ContentItem& item : m_manager.items())
	{
		if (!cat.isEmpty() && item.category != cat) { continue; }
		if (!query.isEmpty()
			&& !item.name.toLower().contains(query)
			&& !item.description.toLower().contains(query))
		{
			continue;
		}

		const int row = m_table->rowCount();
		m_table->insertRow(row);

		auto* nameCell = new QTableWidgetItem(item.name);
		nameCell->setToolTip(item.description);
		m_table->setItem(row, 0, nameCell);
		m_table->setItem(row, 1, new QTableWidgetItem(friendlyCategory(item.category)));
		m_table->setItem(row, 2, new QTableWidgetItem(item.license));
		m_table->setItem(row, 3, new QTableWidgetItem(QString::number(item.sizeMb, 'f', 1) + " MB"));

		const bool installed = m_manager.isInstalled(item.id);
		auto* btn = new QPushButton(this);
		if (installed)
		{
			btn->setText(tr("Uninstall"));
			connect(btn, &QPushButton::clicked, this, [this, id = item.id]() {
				m_manager.uninstallItem(id);
			});
		}
		else if (item.hasDirectDownload())
		{
			btn->setText(tr("Install"));
			connect(btn, &QPushButton::clicked, this, [this, id = item.id, name = item.name]() {
				m_statusLabel->setText(tr("Downloading %1...").arg(name));
				m_progressBar->setVisible(true);
				m_progressBar->setRange(0, 0);
				m_manager.installItem(id);
			});
		}
		else
		{
			btn->setText(tr("Get Online"));
			connect(btn, &QPushButton::clicked, this, [url = item.homepage]() {
				QDesktopServices::openUrl(QUrl(url));
			});
		}
		m_table->setCellWidget(row, 4, btn);
	}
}

void ContentManagerDialog::onDownloadProgress(const QString&, qint64 received, qint64 total)
{
	m_progressBar->setVisible(true);
	if (total > 0)
	{
		m_progressBar->setRange(0, 100);
		m_progressBar->setValue(static_cast<int>((received * 100) / total));
	}
}

void ContentManagerDialog::onInstallFinished(const QString& itemId, const QString& path)
{
	m_progressBar->setVisible(false);
	m_statusLabel->setText(tr("Installed %1 to %2").arg(itemId, path));
	populateTable();
}

void ContentManagerDialog::onInstallFailed(const QString& itemId, const QString& error)
{
	m_progressBar->setVisible(false);
	m_statusLabel->setText(tr("Failed to install %1: %2").arg(itemId, error));
}

} // namespace lmms::gui
