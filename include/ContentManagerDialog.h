/*
 * ContentManagerDialog.h - In-app SoundFont, CLAP plugin & content installer UI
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

#ifndef OPENLOOPS_CONTENT_MANAGER_DIALOG_H
#define OPENLOOPS_CONTENT_MANAGER_DIALOG_H

#include <QComboBox>
#include <QDialog>
#include <QLabel>
#include <QLineEdit>
#include <QProgressBar>
#include <QTableWidget>

#include "ContentManager.h"

namespace lmms::gui
{

class LMMS_EXPORT ContentManagerDialog : public QDialog
{
	Q_OBJECT
public:
	explicit ContentManagerDialog(QWidget* parent = nullptr);
	void selectCategory(const QString& categoryId);

private slots:
	void populateTable();
	void onDownloadProgress(const QString& itemId, qint64 received, qint64 total);
	void onInstallFinished(const QString& itemId, const QString& path);
	void onInstallFailed(const QString& itemId, const QString& error);

private:
	void loadDefaultCatalog();

	ContentManager m_manager;
	QComboBox* m_categoryFilter = nullptr;
	QLineEdit* m_searchBox = nullptr;
	QTableWidget* m_table = nullptr;
	QProgressBar* m_progressBar = nullptr;
	QLabel* m_statusLabel = nullptr;
};

} // namespace lmms::gui

#endif // OPENLOOPS_CONTENT_MANAGER_DIALOG_H
