/*
 * UndoHistoryView.h - Dockable 100-step Global Undo/Redo History panel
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

#ifndef OPENLOOPS_GUI_UNDO_HISTORY_VIEW_H
#define OPENLOOPS_GUI_UNDO_HISTORY_VIEW_H

#include <QPointer>
#include <QWidget>

#include "lmms_export.h"

class QLabel;
class QListWidget;
class QPushButton;

namespace lmms
{

class ProjectJournal;

namespace gui
{

class LMMS_EXPORT UndoHistoryView : public QWidget
{
	Q_OBJECT
public:
	explicit UndoHistoryView(ProjectJournal* journal = nullptr, QWidget* parent = nullptr);
	~UndoHistoryView() override = default;

	void setJournal(ProjectJournal* journal);
	int rowCount() const;

public slots:
	void refresh();

private:
	void scheduleRefresh();

	QPointer<ProjectJournal> m_journal;
	bool m_rebuilding = false;
	bool m_refreshPending = false;

	QLabel* m_countLabel = nullptr;
	QPushButton* m_undoBtn = nullptr;
	QPushButton* m_redoBtn = nullptr;
	QPushButton* m_clearBtn = nullptr;
	QListWidget* m_list = nullptr;
};

} // namespace gui

} // namespace lmms

#endif // OPENLOOPS_GUI_UNDO_HISTORY_VIEW_H
