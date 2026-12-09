/*
 * CommandPalette.h - Quick fuzzy command & plugin launcher (Ctrl+K)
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

#ifndef LMMS_GUI_COMMAND_PALETTE_H
#define LMMS_GUI_COMMAND_PALETTE_H

#include "lmms_export.h"

#include <QDialog>
#include <QString>
#include <functional>
#include <vector>

class QLabel;
class QLineEdit;
class QListWidget;

namespace lmms::gui
{

struct LMMS_EXPORT CommandPaletteItem
{
	QString id;
	QString title;
	QString subtitle;
	QString category; // e.g. "INSTRUMENT", "FX -> MIXER", "CLAP", "LAYOUT", "TOOL", "VIEW", "SESSION"
	QString shortcut;
	std::function<void()> action;
};

class LMMS_EXPORT CommandPalette : public QDialog
{
	Q_OBJECT
public:
	explicit CommandPalette(QWidget* parent = nullptr);
	~CommandPalette() override = default;

	//! Pure fuzzy subsequence/prefix match score (-1 if no match, higher is better).
	static int fuzzyMatchScore(const QString& query, const QString& text);

	//! Populate items from the live OpenLoops plugin registry, CLAP manager, and workspace actions.
	void rebuildDefaultItems();

	//! Replace items directly (useful for testing or custom command sets).
	void setItems(std::vector<CommandPaletteItem> items);

	//! Filter visible items for the given query string.
	void applyFilter(const QString& query);

	int visibleItemCount() const;
	QString visibleItemTitle(int row) const;
	bool executeRow(int row);

	void openCentered();

protected:
	bool eventFilter(QObject* watched, QEvent* event) override;

private slots:
	void onQueryChanged(const QString& text);
	void onItemActivated();

private:
	void executeSelected();
	static QColor categoryColor(const QString& category);

	QLineEdit* m_searchEdit = nullptr;
	QListWidget* m_listWidget = nullptr;
	QLabel* m_statusLabel = nullptr;

	std::vector<CommandPaletteItem> m_allItems;
	std::vector<size_t> m_filteredIndices;
};

} // namespace lmms::gui

#endif // LMMS_GUI_COMMAND_PALETTE_H
