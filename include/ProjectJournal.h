/*
 * ProjectJournal.h - Global 100-step hybrid Undo/Redo engine (labeled XML
 *                    checkpoints + reversible structural commands + macros)
 *
 * Copyright (c) 2006-2010 Tobias Doerffel <tobydox/at/users.sourceforge.net>
 * Copyright (c) 2026 OpenLoops Studio Contributors
 *
 * This file is part of OpenLoops Studio (forked from LMMS).
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 */

#ifndef LMMS_PROJECT_JOURNAL_H
#define LMMS_PROJECT_JOURNAL_H

#include <functional>
#include <set>
#include <vector>

#include <QHash>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QTime>

#include "DataFile.h"
#include "LmmsTypes.h"
#include "lmms_export.h"

namespace lmms
{

class JournallingObject;

struct LMMS_EXPORT UndoHistoryEntryInfo
{
	QString label;
	QString category;
	QTime timestamp;
};

class LMMS_EXPORT ProjectJournal : public QObject
{
	Q_OBJECT
public:
	static const int MAX_UNDO_STATES;

	explicit ProjectJournal(QObject* parent = nullptr);
	~ProjectJournal() override = default;

	//! RAII helper to group multiple checkpoints and/or commands into one atomic undo step
	class ScopedMacro
	{
	public:
		ScopedMacro(ProjectJournal* journal, const QString& label, const QString& category = QStringLiteral("Edit"))
			: m_journal(journal)
		{
			if (m_journal && !m_journal->isApplyingHistory())
			{
				m_journal->beginMacro(label, category);
				m_active = true;
			}
		}
		~ScopedMacro()
		{
			if (m_active && m_journal)
			{
				m_journal->endMacro();
			}
		}
		ScopedMacro(const ScopedMacro&) = delete;
		ScopedMacro& operator=(const ScopedMacro&) = delete;

	private:
		QPointer<ProjectJournal> m_journal;
		bool m_active = false;
	};

	void undo();
	void redo();
	void jumpTo(int targetIndex);

	bool canUndo() const;
	bool canRedo() const;

	//! Total number of recorded actions in the timeline (0..MAX_UNDO_STATES)
	int count() const { return static_cast<int>(m_entries.size()); }
	//! Current cursor position: 0 = initial state, count() = latest state
	int currentIndex() const { return m_cursor; }

	QString undoText() const;
	QString redoText() const;
	UndoHistoryEntryInfo entryInfo(int index) const;

	void addJournalCheckPoint(
		JournallingObject* jo,
		const QString& label = QString(),
		const QString& category = QString());

	void pushCommand(
		const QString& label,
		std::function<void()> undoFn,
		std::function<void()> redoFn,
		const QString& category = QStringLiteral("Edit"));

	void beginMacro(const QString& label, const QString& category = QStringLiteral("Edit"));
	void endMacro();
	bool isApplyingHistory() const { return m_applyingHistory; }

	bool isJournalling() const
	{
		return m_journalling;
	}

	void setJournalling(const bool _on)
	{
		m_journalling = _on;
	}

	// alloc new ID and register object _obj to it
	jo_id_t allocID(JournallingObject* _obj);

	// Create a new id without registering any object
	jo_id_t generateId();

	// if there's already something known about ID _id, but it is currently
	// unused (e.g. after journalling object was deleted), register object
	// _obj to this id
	void reallocID(const jo_id_t _id, JournallingObject* _obj);

	// make ID _id unused, but keep all global journalling information
	void freeID(const jo_id_t _id)
	{
		reallocID(_id, nullptr);
	}

	//! hack, not used when saving a file
	static jo_id_t idToSave(jo_id_t id);
	//! hack, not used when loading a savefile
	static jo_id_t idFromSave(jo_id_t id);

	void clearJournal();
	void stopAllJournalling();
	JournallingObject* journallingObject(const jo_id_t _id)
	{
		if (m_joIDs.contains(_id))
		{
			return m_joIDs[_id];
		}
		return nullptr;
	}

signals:
	void historyChanged();

private:
	using JoIdMap = QHash<jo_id_t, JournallingObject*>;

	struct HistoryStep
	{
		enum class Kind
		{
			JournalCheckpoint,
			Command
		};

		Kind kind = Kind::JournalCheckpoint;
		jo_id_t joID = 0;
		DataFile beforeState{DataFile::Type::JournalData};
		DataFile afterState{DataFile::Type::JournalData};
		bool hasAfterState = false;

		std::function<void()> undoFn;
		std::function<void()> redoFn;
	};

	struct HistoryEntry
	{
		QString label;
		QString category;
		QTime timestamp;
		std::vector<HistoryStep> steps;
	};

	bool applyEntryUndo(size_t entryIdx);
	bool applyEntryRedo(size_t entryIdx);
	void commitEntry(HistoryEntry&& entry);
	static void inferLabelAndCategory(JournallingObject* jo, QString& outLabel, QString& outCategory);

	JoIdMap m_joIDs;
	std::set<jo_id_t> m_unregisteredIds;

	std::vector<HistoryEntry> m_entries;
	int m_cursor = 0;

	int m_macroDepth = 0;
	HistoryEntry m_activeMacro;

	bool m_journalling = false;
	bool m_applyingHistory = false;
	bool m_clearDeferred = false;
};

} // namespace lmms

#endif // LMMS_PROJECT_JOURNAL_H
