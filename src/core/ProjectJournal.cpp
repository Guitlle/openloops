/*
 * ProjectJournal.cpp - Global 100-step hybrid Undo/Redo engine (labeled XML
 *                      checkpoints + reversible structural commands + macros)
 *
 * Copyright (c) 2006-2014 Tobias Doerffel <tobydox/at/users.sourceforge.net>
 * Copyright (c) 2026 OpenLoops Studio Contributors
 *
 * This file is part of OpenLoops Studio (forked from LMMS).
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 */

#include "ProjectJournal.h"

#include <algorithm>
#include <cstdlib>

#include <QDomElement>

#include "AutomatableModel.h"
#include "AutomationClip.h"
#include "Engine.h"
#include "JournallingObject.h"
#include "MidiClip.h"
#include "ModulatorRack.h"
#include "SampleClip.h"
#include "Song.h"
#include "Track.h"
#include "lmms_math.h"

namespace lmms
{

//! Avoid clashes between loaded IDs (have the bit cleared)
//! and newly created IDs (have the bit set)
static const int EO_ID_MSB = 1 << 23;

const int ProjectJournal::MAX_UNDO_STATES = 100;

ProjectJournal::ProjectJournal(QObject* parent)
	: QObject(parent)
	, m_joIDs()
	, m_journalling(false)
{
}

void ProjectJournal::inferLabelAndCategory(JournallingObject* jo, QString& outLabel, QString& outCategory)
{
	if (!jo)
	{
		if (outLabel.isEmpty()) { outLabel = tr("Edit"); }
		if (outCategory.isEmpty()) { outCategory = QStringLiteral("Edit"); }
		return;
	}

	if (auto* mc = dynamic_cast<MidiClip*>(jo))
	{
		const QString tname = mc->getTrack() ? mc->getTrack()->name() : QString();
		if (outLabel.isEmpty())
		{
			outLabel = tname.isEmpty() ? tr("Edit Notes") : tr("Edit Notes — %1").arg(tname);
		}
		if (outCategory.isEmpty()) { outCategory = QStringLiteral("Notes"); }
		return;
	}

	if (auto* ac = dynamic_cast<AutomationClip*>(jo))
	{
		const QString aname = ac->name();
		if (outLabel.isEmpty())
		{
			outLabel = aname.isEmpty() ? tr("Edit Automation") : tr("Edit Automation — %1").arg(aname);
		}
		if (outCategory.isEmpty()) { outCategory = QStringLiteral("Automation"); }
		return;
	}

	if (auto* sc = dynamic_cast<SampleClip*>(jo))
	{
		const QString tname = sc->getTrack() ? sc->getTrack()->name() : QString();
		if (outLabel.isEmpty())
		{
			outLabel = tname.isEmpty() ? tr("Edit Audio Clip") : tr("Edit Audio Clip — %1").arg(tname);
		}
		if (outCategory.isEmpty()) { outCategory = QStringLiteral("Clip"); }
		return;
	}

	if (auto* m = dynamic_cast<AutomatableModel*>(jo))
	{
		const QString pname = m->displayName().trimmed();
		QString parentName;
		if (auto* parentModel = m->parentModel())
		{
			parentName = parentModel->displayName().trimmed();
		}
		if (outLabel.isEmpty())
		{
			if (!parentName.isEmpty() && !pname.isEmpty() && parentName != pname)
			{
				outLabel = QStringLiteral("%1: %2").arg(parentName, pname);
			}
			else
			{
				outLabel = pname.isEmpty() ? tr("Adjust Parameter") : pname;
			}
		}
		if (outCategory.isEmpty()) { outCategory = QStringLiteral("Param"); }
		return;
	}

	if (auto* trk = dynamic_cast<Track*>(jo))
	{
		const QString tname = trk->name();
		if (outLabel.isEmpty())
		{
			outLabel = tname.isEmpty() ? tr("Edit Track") : tr("Edit Track — %1").arg(tname);
		}
		if (outCategory.isEmpty()) { outCategory = QStringLiteral("Track"); }
		return;
	}

	if (outLabel.isEmpty())
	{
		const QString node = jo->nodeName();
		outLabel = node.isEmpty() ? tr("Edit") : tr("Edit %1").arg(node);
	}
	if (outCategory.isEmpty())
	{
		outCategory = QStringLiteral("Edit");
	}
}

void ProjectJournal::commitEntry(HistoryEntry&& entry)
{
	if (entry.steps.empty()) { return; }

	// Discard any undone future branch when a new action is recorded
	if (m_cursor < static_cast<int>(m_entries.size()))
	{
		m_entries.erase(m_entries.begin() + m_cursor, m_entries.end());
	}

	m_entries.push_back(std::move(entry));
	if (static_cast<int>(m_entries.size()) > MAX_UNDO_STATES)
	{
		const int overflow = static_cast<int>(m_entries.size()) - MAX_UNDO_STATES;
		m_entries.erase(m_entries.begin(), m_entries.begin() + overflow);
	}
	m_cursor = static_cast<int>(m_entries.size());
	emit historyChanged();
}

bool ProjectJournal::applyEntryUndo(size_t entryIdx)
{
	if (entryIdx >= m_entries.size()) { return false; }
	bool appliedAny = false;
	const int stepCount = static_cast<int>(m_entries[entryIdx].steps.size());
	for (int i = stepCount - 1; i >= 0; --i)
	{
		if (entryIdx >= m_entries.size() || static_cast<size_t>(i) >= m_entries[entryIdx].steps.size())
		{
			break;
		}
		HistoryStep& step = m_entries[entryIdx].steps[static_cast<size_t>(i)];
		if (step.kind == HistoryStep::Kind::JournalCheckpoint)
		{
			JournallingObject* jo = m_joIDs.value(step.joID, nullptr);
			if (!jo) { continue; }

			DataFile curState(DataFile::Type::JournalData);
			jo->saveState(curState, curState.content());
			step.afterState = curState;
			step.hasAfterState = true;

			DataFile beforeCopy = step.beforeState;
			jo->restoreState(beforeCopy.content().firstChildElement());
			AutomationClip::resolveAllIDs();
			if (auto* router = ModulationRouter::instance())
			{
				router->resolveAllTargets();
			}
			appliedAny = true;
		}
		else if (step.kind == HistoryStep::Kind::Command)
		{
			if (auto fn = step.undoFn)
			{
				fn();
				appliedAny = true;
			}
		}
	}
	return appliedAny;
}

bool ProjectJournal::applyEntryRedo(size_t entryIdx)
{
	if (entryIdx >= m_entries.size()) { return false; }
	bool appliedAny = false;
	const size_t stepCount = m_entries[entryIdx].steps.size();
	for (size_t i = 0; i < stepCount; ++i)
	{
		if (entryIdx >= m_entries.size() || i >= m_entries[entryIdx].steps.size())
		{
			break;
		}
		HistoryStep& step = m_entries[entryIdx].steps[i];
		if (step.kind == HistoryStep::Kind::JournalCheckpoint)
		{
			JournallingObject* jo = m_joIDs.value(step.joID, nullptr);
			if (!jo || !step.hasAfterState) { continue; }

			DataFile curState(DataFile::Type::JournalData);
			jo->saveState(curState, curState.content());
			step.beforeState = curState;

			DataFile afterCopy = step.afterState;
			jo->restoreState(afterCopy.content().firstChildElement());
			AutomationClip::resolveAllIDs();
			if (auto* router = ModulationRouter::instance())
			{
				router->resolveAllTargets();
			}
			appliedAny = true;
		}
		else if (step.kind == HistoryStep::Kind::Command)
		{
			if (auto fn = step.redoFn)
			{
				fn();
				appliedAny = true;
			}
		}
	}
	return appliedAny;
}

void ProjectJournal::undo()
{
	if (m_cursor <= 0 || m_applyingHistory || m_macroDepth > 0) { return; }

	const bool prevJournalling = m_journalling;
	m_applyingHistory = true;
	m_journalling = false;

	bool appliedAny = false;
	while (m_cursor > 0 && !appliedAny && !m_clearDeferred)
	{
		--m_cursor;
		appliedAny = applyEntryUndo(static_cast<size_t>(m_cursor));
	}

	m_journalling = prevJournalling;
	m_applyingHistory = false;

	if (m_clearDeferred)
	{
		m_clearDeferred = false;
		clearJournal();
		return;
	}

	if (appliedAny && Engine::getSong())
	{
		Engine::getSong()->setModified();
	}
	emit historyChanged();
}

void ProjectJournal::redo()
{
	if (m_cursor >= static_cast<int>(m_entries.size()) || m_applyingHistory || m_macroDepth > 0) { return; }

	const bool prevJournalling = m_journalling;
	m_applyingHistory = true;
	m_journalling = false;

	bool appliedAny = false;
	while (m_cursor < static_cast<int>(m_entries.size()) && !appliedAny && !m_clearDeferred)
	{
		const size_t idx = static_cast<size_t>(m_cursor);
		++m_cursor;
		appliedAny = applyEntryRedo(idx);
	}

	m_journalling = prevJournalling;
	m_applyingHistory = false;

	if (m_clearDeferred)
	{
		m_clearDeferred = false;
		clearJournal();
		return;
	}

	if (appliedAny && Engine::getSong())
	{
		Engine::getSong()->setModified();
	}
	emit historyChanged();
}

void ProjectJournal::jumpTo(int targetIndex)
{
	if (m_applyingHistory || m_macroDepth > 0) { return; }
	const int clamped = std::clamp(targetIndex, 0, count());
	if (clamped == m_cursor) { return; }

	const bool prevJournalling = m_journalling;
	m_applyingHistory = true;
	m_journalling = false;

	bool appliedAny = false;
	while (m_cursor > clamped && !m_clearDeferred)
	{
		--m_cursor;
		appliedAny |= applyEntryUndo(static_cast<size_t>(m_cursor));
	}
	while (m_cursor < clamped && !m_clearDeferred)
	{
		const size_t idx = static_cast<size_t>(m_cursor);
		++m_cursor;
		appliedAny |= applyEntryRedo(idx);
	}

	m_journalling = prevJournalling;
	m_applyingHistory = false;

	if (m_clearDeferred)
	{
		m_clearDeferred = false;
		clearJournal();
		return;
	}

	if (appliedAny && Engine::getSong())
	{
		Engine::getSong()->setModified();
	}
	emit historyChanged();
}

bool ProjectJournal::canUndo() const
{
	return m_cursor > 0;
}

bool ProjectJournal::canRedo() const
{
	return m_cursor < static_cast<int>(m_entries.size());
}

QString ProjectJournal::undoText() const
{
	if (m_cursor <= 0 || m_cursor > static_cast<int>(m_entries.size()))
	{
		return QString();
	}
	return m_entries[static_cast<size_t>(m_cursor - 1)].label;
}

QString ProjectJournal::redoText() const
{
	if (m_cursor < 0 || m_cursor >= static_cast<int>(m_entries.size()))
	{
		return QString();
	}
	return m_entries[static_cast<size_t>(m_cursor)].label;
}

UndoHistoryEntryInfo ProjectJournal::entryInfo(int index) const
{
	if (index < 0 || index >= static_cast<int>(m_entries.size()))
	{
		return {};
	}
	const auto& e = m_entries[static_cast<size_t>(index)];
	return UndoHistoryEntryInfo{e.label, e.category, e.timestamp};
}

void ProjectJournal::addJournalCheckPoint(
	JournallingObject* jo, const QString& label, const QString& category)
{
	if (!isJournalling() || m_applyingHistory || !jo)
	{
		return;
	}

	DataFile dataFile(DataFile::Type::JournalData);
	jo->saveState(dataFile, dataFile.content());

	HistoryStep step;
	step.kind = HistoryStep::Kind::JournalCheckpoint;
	step.joID = jo->id();
	step.beforeState = dataFile;

	if (m_macroDepth > 0)
	{
		m_activeMacro.steps.push_back(std::move(step));
		return;
	}

	HistoryEntry entry;
	entry.label = label;
	entry.category = category;
	inferLabelAndCategory(jo, entry.label, entry.category);
	entry.timestamp = QTime::currentTime();
	entry.steps.push_back(std::move(step));
	commitEntry(std::move(entry));
}

void ProjectJournal::pushCommand(
	const QString& label,
	std::function<void()> undoFn,
	std::function<void()> redoFn,
	const QString& category)
{
	if (!isJournalling() || m_applyingHistory)
	{
		return;
	}

	HistoryStep step;
	step.kind = HistoryStep::Kind::Command;
	step.undoFn = std::move(undoFn);
	step.redoFn = std::move(redoFn);

	if (m_macroDepth > 0)
	{
		m_activeMacro.steps.push_back(std::move(step));
		return;
	}

	HistoryEntry entry;
	entry.label = label.isEmpty() ? tr("Edit") : label;
	entry.category = category.isEmpty() ? QStringLiteral("Edit") : category;
	entry.timestamp = QTime::currentTime();
	entry.steps.push_back(std::move(step));
	commitEntry(std::move(entry));
}

void ProjectJournal::beginMacro(const QString& label, const QString& category)
{
	if (m_applyingHistory) { return; }
	if (m_macroDepth == 0)
	{
		m_activeMacro = HistoryEntry{};
		m_activeMacro.label = label.isEmpty() ? tr("Edit") : label;
		m_activeMacro.category = category.isEmpty() ? QStringLiteral("Edit") : category;
		m_activeMacro.timestamp = QTime::currentTime();
	}
	++m_macroDepth;
}

void ProjectJournal::endMacro()
{
	if (m_applyingHistory || m_macroDepth <= 0) { return; }
	--m_macroDepth;
	if (m_macroDepth == 0)
	{
		if (!m_activeMacro.steps.empty())
		{
			commitEntry(std::move(m_activeMacro));
		}
		m_activeMacro = HistoryEntry{};
	}
}

jo_id_t ProjectJournal::allocID(JournallingObject* obj)
{
	jo_id_t id = generateId();
	m_unregisteredIds.erase(id);
	m_joIDs[id] = obj;
	return id;
}

jo_id_t ProjectJournal::generateId()
{
	jo_id_t id;
	for (jo_id_t tid = fastRand();
		m_joIDs.contains(id = tid % EO_ID_MSB | EO_ID_MSB) || m_unregisteredIds.contains(id);
		tid++) {}
	m_unregisteredIds.insert(id);
	return id;
}

void ProjectJournal::reallocID(const jo_id_t _id, JournallingObject* _obj)
{
	m_unregisteredIds.erase(_id);
	m_joIDs[_id] = _obj;
}

jo_id_t ProjectJournal::idToSave(jo_id_t id)
{
	return id & ~EO_ID_MSB;
}

jo_id_t ProjectJournal::idFromSave(jo_id_t id)
{
	return id | EO_ID_MSB;
}

void ProjectJournal::clearJournal()
{
	if (m_applyingHistory)
	{
		m_clearDeferred = true;
		return;
	}
	m_clearDeferred = false;
	m_entries.clear();
	m_cursor = 0;
	m_macroDepth = 0;
	m_activeMacro = HistoryEntry{};
	m_unregisteredIds.clear();

	for (JoIdMap::Iterator it = m_joIDs.begin(); it != m_joIDs.end(); )
	{
		if (it.value() == nullptr)
		{
			it = m_joIDs.erase(it);
		}
		else
		{
			++it;
		}
	}
	emit historyChanged();
}

void ProjectJournal::stopAllJournalling()
{
	for (JoIdMap::Iterator it = m_joIDs.begin(); it != m_joIDs.end(); ++it)
	{
		if (it.value() != nullptr)
		{
			it.value()->setJournalling(false);
		}
	}
	setJournalling(false);
}

} // namespace lmms
