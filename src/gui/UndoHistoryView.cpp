/*
 * UndoHistoryView.cpp - Dockable 100-step Global Undo/Redo History panel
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

#include "UndoHistoryView.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTimer>
#include <QVBoxLayout>

#include "Engine.h"
#include "ProjectJournal.h"

namespace lmms::gui
{

UndoHistoryView::UndoHistoryView(ProjectJournal* journal, QWidget* parent)
	: QWidget(parent)
{
	setObjectName(QStringLiteral("UndoHistoryView"));
	setWindowTitle(tr("Undo History"));
	setMinimumSize(240, 200);

	setStyleSheet(QStringLiteral(
		"#UndoHistoryView { background: #14181F; color: #E2E8F0; }"
		"#UndoHistoryView QPushButton {"
		"  background: #1E2532; color: #E2E8F0; border: 1px solid #2E3A4E;"
		"  border-radius: 4px; padding: 3px 8px; font-size: 11px; font-weight: 600;"
		"}"
		"#UndoHistoryView QPushButton:hover { background: #283347; border-color: #38BDF8; }"
		"#UndoHistoryView QPushButton:disabled { color: #5A677A; background: #171C26; border-color: #222B3A; }"
		"#UndoHistoryView QListWidget {"
		"  background: #10141B; border: 1px solid #253042; border-radius: 4px; outline: none;"
		"  font-size: 11px;"
		"}"
		"#UndoHistoryView QListWidget::item { padding: 4px 8px; border-bottom: 1px solid #19202C; }"
		"#UndoHistoryView QListWidget::item:hover { background: #1B2536; }"
		"#UndoHistoryView QListWidget::item:selected { background: #16334D; color: #F8FAFC; }"
	));

	auto* root = new QVBoxLayout(this);
	root->setContentsMargins(6, 6, 6, 6);
	root->setSpacing(6);

	auto* header = new QHBoxLayout();
	header->setContentsMargins(0, 0, 0, 0);
	header->setSpacing(4);

	m_undoBtn = new QPushButton(tr("↩ Undo"), this);
	m_undoBtn->setToolTip(tr("Undo last action (Ctrl+Z)"));
	connect(m_undoBtn, &QPushButton::clicked, this, [this]() {
		if (m_journal) { m_journal->undo(); }
	});

	m_redoBtn = new QPushButton(tr("↪ Redo"), this);
	m_redoBtn->setToolTip(tr("Redo last undone action (Ctrl+Shift+Z)"));
	connect(m_redoBtn, &QPushButton::clicked, this, [this]() {
		if (m_journal) { m_journal->redo(); }
	});

	m_countLabel = new QLabel(this);
	m_countLabel->setStyleSheet(QStringLiteral("color: #94A3B8; font-size: 10px; font-weight: 600;"));

	m_clearBtn = new QPushButton(tr("Clear"), this);
	m_clearBtn->setToolTip(tr("Clear undo/redo history"));
	connect(m_clearBtn, &QPushButton::clicked, this, [this]() {
		if (m_journal) { m_journal->clearJournal(); }
	});

	header->addWidget(m_undoBtn);
	header->addWidget(m_redoBtn);
	header->addStretch();
	header->addWidget(m_countLabel);
	header->addWidget(m_clearBtn);
	root->addLayout(header);

	m_list = new QListWidget(this);
	m_list->setSelectionMode(QAbstractItemView::SingleSelection);
	connect(m_list, &QListWidget::currentRowChanged, this, [this](int row) {
		if (m_rebuilding || !m_journal || row < 0) { return; }
		if (row != m_journal->currentIndex())
		{
			m_journal->jumpTo(row);
		}
	}, Qt::QueuedConnection);
	root->addWidget(m_list, 1);

	auto* hint = new QLabel(tr("Click any step to jump directly to that state (up to %1 steps).")
		.arg(ProjectJournal::MAX_UNDO_STATES), this);
	hint->setStyleSheet(QStringLiteral("color: #64748B; font-size: 10px;"));
	hint->setWordWrap(true);
	root->addWidget(hint);

	setJournal(journal ? journal : Engine::projectJournal());
}

void UndoHistoryView::setJournal(ProjectJournal* journal)
{
	if (m_journal)
	{
		disconnect(m_journal, nullptr, this, nullptr);
	}
	m_journal = journal;
	if (m_journal)
	{
		connect(m_journal, &ProjectJournal::historyChanged, this, &UndoHistoryView::scheduleRefresh);
		connect(m_journal, &QObject::destroyed, this, &UndoHistoryView::refresh);
	}
	refresh();
}

void UndoHistoryView::scheduleRefresh()
{
	if (m_refreshPending) { return; }
	m_refreshPending = true;
	QTimer::singleShot(0, this, &UndoHistoryView::refresh);
}

int UndoHistoryView::rowCount() const
{
	if (m_refreshPending)
	{
		return (m_journal ? m_journal->count() : 0) + 1;
	}
	return m_list ? m_list->count() : 0;
}

void UndoHistoryView::refresh()
{
	m_refreshPending = false;
	if (!m_list) { return; }

	m_rebuilding = true;
	const QSignalBlocker listBlocker(m_list);
	m_list->clear();

	const int total = m_journal ? m_journal->count() : 0;
	const int cur = m_journal ? m_journal->currentIndex() : 0;

	if (m_undoBtn)
	{
		const bool canU = m_journal && m_journal->canUndo();
		m_undoBtn->setEnabled(canU);
		m_undoBtn->setToolTip(canU
			? tr("Undo: %1 (Ctrl+Z)").arg(m_journal->undoText())
			: tr("Nothing to undo"));
	}
	if (m_redoBtn)
	{
		const bool canR = m_journal && m_journal->canRedo();
		m_redoBtn->setEnabled(canR);
		m_redoBtn->setToolTip(canR
			? tr("Redo: %1 (Ctrl+Shift+Z)").arg(m_journal->redoText())
			: tr("Nothing to redo"));
	}
	if (m_clearBtn)
	{
		m_clearBtn->setEnabled(total > 0);
	}
	if (m_countLabel)
	{
		m_countLabel->setText(QStringLiteral("%1 / %2").arg(cur).arg(total));
	}

	// Row 0: Baseline initial state
	auto* baseItem = new QListWidgetItem(
		cur == 0 ? tr("▶  Initial State") : tr("●  Initial State"), m_list);
	QFont baseFont = baseItem->font();
	baseFont.setBold(cur == 0);
	baseItem->setFont(baseFont);
	baseItem->setForeground(cur == 0 ? QColor(QStringLiteral("#38BDF8")) : QColor(QStringLiteral("#94A3B8")));

	// Rows 1..total: Recorded actions
	for (int i = 0; i < total; ++i)
	{
		const UndoHistoryEntryInfo info = m_journal->entryInfo(i);
		const int stepNum = i + 1;
		const bool isCurrent = (stepNum == cur);
		const bool isFuture = (stepNum > cur);

		const QString marker = isCurrent ? QStringLiteral("▶") : (isFuture ? QStringLiteral("○") : QStringLiteral("✓"));
		const QString timeStr = info.timestamp.isValid() ? info.timestamp.toString(QStringLiteral("HH:mm:ss")) : QString();
		const QString catTag = info.category.isEmpty() ? QString() : QStringLiteral("[%1] ").arg(info.category);
		const QString text = QStringLiteral("%1  #%2  %3%4   %5")
			.arg(marker)
			.arg(stepNum)
			.arg(catTag)
			.arg(info.label)
			.arg(timeStr);

		auto* item = new QListWidgetItem(text, m_list);
		QFont f = item->font();
		f.setBold(isCurrent);
		f.setItalic(isFuture);
		item->setFont(f);

		if (isCurrent)
		{
			item->setForeground(QColor(QStringLiteral("#38BDF8")));
		}
		else if (isFuture)
		{
			item->setForeground(QColor(QStringLiteral("#64748B")));
		}
		else
		{
			item->setForeground(QColor(QStringLiteral("#E2E8F0")));
		}
	}

	if (cur >= 0 && cur < m_list->count())
	{
		m_list->setCurrentRow(cur);
		m_list->scrollToItem(m_list->item(cur));
	}

	m_rebuilding = false;
}

} // namespace lmms::gui
