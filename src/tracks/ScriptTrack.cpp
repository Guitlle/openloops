/*
 * ScriptTrack.cpp - Song Editor Python Trigger Track & ScriptClip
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

#include "ScriptTrack.h"

#include <algorithm>
#include <QColor>
#include <QDateTime>
#include <QDomDocument>
#include <QDomElement>
#include <QTimer>

#include "Engine.h"
#include "ProjectJournal.h"
#include "ProjectScriptStore.h"
#include "ScriptRunner.h"
#include "ScriptTrackView.h"
#include "Song.h"
#include "TrackContainer.h"

namespace lmms
{

// ============================================================================
// ScriptClip
// ============================================================================

ScriptClip::ScriptClip(ScriptTrack* track)
	: Clip(track)
	, m_scriptTrack(track)
{
	changeLength(TimePos(1, 0));
	setAutoResize(false);
}

ScriptClip::ScriptClip(const ScriptClip& other)
	: Clip(other)
	, m_scriptTrack(other.m_scriptTrack)
	, m_scriptId(other.m_scriptId)
	, m_scriptName(other.m_scriptName)
	, m_inlineCode(other.m_inlineCode)
	, m_repeatEveryBars(other.m_repeatEveryBars)
	, m_lookaheadBeat(other.m_lookaheadBeat)
{
}

void ScriptClip::setScriptId(const QString& id, bool recordUndo)
{
	if (m_scriptId == id) { return; }
	if (recordUndo) { addJournalCheckPoint(tr("Edit Python Trigger"), QStringLiteral("Script")); }
	m_scriptId = id;
	emit triggerStateChanged();
	emit dataChanged();
}

void ScriptClip::setScriptName(const QString& name, bool recordUndo)
{
	if (m_scriptName == name) { return; }
	if (recordUndo) { addJournalCheckPoint(tr("Edit Python Trigger"), QStringLiteral("Script")); }
	m_scriptName = name;
	emit triggerStateChanged();
	emit dataChanged();
}

void ScriptClip::setInlineCode(const QString& code, bool recordUndo)
{
	if (m_inlineCode == code) { return; }
	if (recordUndo) { addJournalCheckPoint(tr("Edit Python Trigger"), QStringLiteral("Script")); }
	m_inlineCode = code;
	emit triggerStateChanged();
	emit dataChanged();
}

void ScriptClip::setRepeatEveryBars(int bars, bool recordUndo)
{
	const int clamped = std::clamp(bars, 0, 64);
	if (m_repeatEveryBars == clamped) { return; }
	if (recordUndo) { addJournalCheckPoint(tr("Edit Python Trigger"), QStringLiteral("Script")); }
	m_repeatEveryBars = clamped;
	emit triggerStateChanged();
	emit dataChanged();
}

void ScriptClip::setLookaheadBeat(bool enabled, bool recordUndo)
{
	if (m_lookaheadBeat == enabled) { return; }
	if (recordUndo) { addJournalCheckPoint(tr("Edit Python Trigger"), QStringLiteral("Script")); }
	m_lookaheadBeat = enabled;
	emit triggerStateChanged();
	emit dataChanged();
}

void ScriptClip::configure(
	const QString& label,
	const QString& scriptId,
	const QString& scriptName,
	const QString& inlineCode,
	int repeatEveryBars,
	bool lookaheadBeat,
	bool recordUndo)
{
	if (recordUndo)
	{
		addJournalCheckPoint(tr("Edit Python Trigger"), QStringLiteral("Script"));
	}
	setName(label);
	m_scriptId = scriptId;
	m_scriptName = scriptName;
	m_inlineCode = inlineCode;
	m_repeatEveryBars = std::clamp(repeatEveryBars, 0, 64);
	m_lookaheadBeat = lookaheadBeat;
	emit triggerStateChanged();
	emit dataChanged();
}

QString ScriptClip::displayLabel() const
{
	if (!name().trimmed().isEmpty())
	{
		return name().trimmed();
	}
	if (auto* song = Engine::getSong(); song && song->scriptStore())
	{
		if (!m_scriptId.isEmpty())
		{
			if (const auto* s = song->scriptStore()->findById(m_scriptId))
			{
				return s->name;
			}
		}
		if (!m_scriptName.isEmpty())
		{
			if (const auto* s = song->scriptStore()->findByName(m_scriptName))
			{
				return s->name;
			}
		}
	}
	if (!m_scriptName.trimmed().isEmpty())
	{
		return m_scriptName.trimmed();
	}
	if (!m_inlineCode.trimmed().isEmpty())
	{
		const QStringList lines = m_inlineCode.split(QLatin1Char('\n'));
		for (const QString& raw : lines)
		{
			const QString t = raw.trimmed();
			if (!t.isEmpty() && !t.startsWith(QLatin1Char('#'))
				&& !t.startsWith(QLatin1String("from ")) && !t.startsWith(QLatin1String("import "))
				&& !t.startsWith(QLatin1String("with Studio")))
			{
				return t.size() > 36 ? (t.left(35) + QStringLiteral("…")) : t;
			}
		}
		return QStringLiteral("Inline Python");
	}
	return tr("Python Trigger");
}

QString ScriptClip::resolveCode(QString* outName, QString* outScriptId) const
{
	if (auto* song = Engine::getSong(); song && song->scriptStore())
	{
		const ProjectScript* found = nullptr;
		if (!m_scriptId.isEmpty())
		{
			found = song->scriptStore()->findById(m_scriptId);
		}
		if (!found && !m_scriptName.isEmpty())
		{
			found = song->scriptStore()->findByName(m_scriptName);
		}
		if (found)
		{
			if (outName) { *outName = found->name; }
			if (outScriptId) { *outScriptId = found->id; }
			return found->code;
		}
	}
	if (outName) { *outName = displayLabel(); }
	if (outScriptId) { *outScriptId = QString(); }
	return m_inlineCode;
}

bool ScriptClip::executeNow()
{
	return m_scriptTrack ? m_scriptTrack->executeClip(this) : false;
}

void ScriptClip::markFired(qint64 nowMs)
{
	m_lastFiredMs = nowMs;
	m_lastRunErrored = false;
	m_lastErrorText.clear();
	emit triggerStateChanged();
}

void ScriptClip::markRunResult(bool ok, const QString& errorText)
{
	m_lastRunErrored = !ok;
	m_lastErrorText = ok ? QString() : errorText;
	emit triggerStateChanged();
}

void ScriptClip::saveSettings(QDomDocument& doc, QDomElement& elem)
{
	elem.setAttribute(QStringLiteral("pos"), startPosition().getTicks());
	elem.setAttribute(QStringLiteral("len"), length().getTicks());
	elem.setAttribute(QStringLiteral("name"), name());
	elem.setAttribute(QStringLiteral("muted"), isMuted() ? 1 : 0);
	if (color().has_value())
	{
		elem.setAttribute(QStringLiteral("color"), color()->name());
	}
	if (!m_scriptId.isEmpty())
	{
		elem.setAttribute(QStringLiteral("script_id"), m_scriptId);
	}
	if (!m_scriptName.isEmpty())
	{
		elem.setAttribute(QStringLiteral("script_name"), m_scriptName);
	}
	elem.setAttribute(QStringLiteral("repeat_bars"), m_repeatEveryBars);
	elem.setAttribute(QStringLiteral("lookahead"), m_lookaheadBeat ? 1 : 0);
	if (!m_inlineCode.isEmpty())
	{
		QDomElement codeEl = doc.createElement(QStringLiteral("code"));
		codeEl.appendChild(doc.createTextNode(m_inlineCode));
		elem.appendChild(codeEl);
	}
}

void ScriptClip::loadSettings(const QDomElement& elem)
{
	if (elem.hasAttribute(QStringLiteral("pos")))
	{
		movePosition(TimePos(elem.attribute(QStringLiteral("pos")).toInt()));
	}
	const int len = elem.attribute(QStringLiteral("len"), QString::number(DefaultTicksPerBar)).toInt();
	changeLength(TimePos(std::max<int>(DefaultTicksPerBar / 4, len)));
	setName(elem.attribute(QStringLiteral("name")));
	if (elem.hasAttribute(QStringLiteral("color")))
	{
		setColor(QColor(elem.attribute(QStringLiteral("color"))));
	}
	if ((elem.attribute(QStringLiteral("muted"), QStringLiteral("0")).toInt() != 0) != isMuted())
	{
		toggleMute();
	}
	m_scriptId = elem.attribute(QStringLiteral("script_id"));
	m_scriptName = elem.attribute(QStringLiteral("script_name"));
	m_repeatEveryBars = std::clamp(elem.attribute(QStringLiteral("repeat_bars"), QStringLiteral("0")).toInt(), 0, 64);
	m_lookaheadBeat = elem.attribute(QStringLiteral("lookahead"), QStringLiteral("1")).toInt() != 0;
	m_inlineCode.clear();
	const QDomElement codeEl = elem.firstChildElement(QStringLiteral("code"));
	if (!codeEl.isNull())
	{
		m_inlineCode = codeEl.text();
	}
	// Security: any project loaded from disk that contains a ScriptClip trigger must pass the
	// trust gate even if the project has no <scripts> section (prevents untrusted auto-exec on Play).
	if (auto* song = Engine::getSong(); song && song->isLoadingProject())
	{
		if (auto* store = song->scriptStore(); store
			&& (!m_inlineCode.isEmpty() || !m_scriptId.isEmpty() || !m_scriptName.isEmpty()))
		{
			store->setTrusted(false);
		}
	}
	emit triggerStateChanged();
	emit dataChanged();
}

gui::ClipView* ScriptClip::createView(gui::TrackView* tv)
{
	return new gui::ScriptClipView(this, tv);
}

// ============================================================================
// ScriptTrack
// ============================================================================

ScriptTrack::ScriptTrack(TrackContainer* tc)
	: Track(Type::Script, tc)
{
	setName(tr("Python Triggers"));
	setColor(QColor(0x38, 0xBD, 0xF8));

	if (auto* song = Engine::getSong())
	{
		m_runner = new ScriptRunner(song->scriptStore(), this);
		connect(m_runner, &ScriptRunner::outputReceived, this, [this](const QString& text, bool isError) {
			if (isError)
			{
				m_runningErrorBuf += text;
			}
		});
		connect(m_runner, &ScriptRunner::finished, this, [this](const QString&, const QString&, int exitCode, bool crashed) {
			const bool ok = (!crashed && exitCode == 0);
			QPointer<ScriptClip> doneClip = m_runningClip;
			const QString errMsg = m_runningErrorBuf.trimmed();
			m_runningClip = nullptr;
			m_runningErrorBuf.clear();
			if (doneClip)
			{
				doneClip->markRunResult(ok, errMsg);
			}
			emit triggerFinished(doneClip.data(), ok, ok ? QStringLiteral("OK") : errMsg);
			pumpExecutionQueue();
		});
		connect(song, &Song::playbackStateChanged, this, [this, song]() {
			if (!song->isPlaying())
			{
				resetTriggerCursor();
			}
		});
	}

	m_drainTimer = new QTimer(this);
	m_drainTimer->setInterval(20);
	connect(m_drainTimer, &QTimer::timeout, this, &ScriptTrack::drainPendingTriggers);
	m_drainTimer->start();
}

ScriptTrack::~ScriptTrack()
{
	if (m_drainTimer) { m_drainTimer->stop(); }
	if (m_runner && m_runner->isRunning()) { m_runner->stop(); }
}

void ScriptTrack::resetTriggerCursor() noexcept
{
	m_rtLastTick.store(-1, std::memory_order_release);
}

void ScriptTrack::enqueueClipRt(ScriptClip* clip) noexcept
{
	const uint32_t w = m_rtWriteIdx.load(std::memory_order_relaxed);
	const uint32_t nextW = (w + 1u) % static_cast<uint32_t>(kRingSize);
	if (nextW == m_rtReadIdx.load(std::memory_order_acquire))
	{
		return; // Ring full — drop gracefully without blocking RT thread
	}
	m_rtRing[w] = clip;
	m_rtWriteIdx.store(nextW, std::memory_order_release);
}

bool ScriptTrack::play(const TimePos& start, const f_cnt_t /*frames*/,
	const f_cnt_t /*frameBase*/, int clipNum)
{
	if (isMuted() || clipNum >= 0)
	{
		return false;
	}
	auto* song = Engine::getSong();
	if (!song || !song->isPlaying())
	{
		return false;
	}

	const tick_t nowTick = start.getTicks();
	if (m_rtLastTick.load(std::memory_order_acquire) == nowTick)
	{
		return false;
	}

	const tick_t barTicks = std::max<tick_t>(1, TimePos::ticksPerBar());
	const tick_t lookaheadTicks = std::max<tick_t>(1, barTicks / 4);
	bool triggeredAny = false;

	for (Clip* baseClip : getClips())
	{
		if (!baseClip) { continue; }
		auto* sc = static_cast<ScriptClip*>(baseClip);
		if (sc->isMuted()) { continue; }

		const tick_t clipStart = sc->startPosition().getTicks();
		const tick_t clipEnd = std::max<tick_t>(clipStart + 1, sc->endPosition().getTicks());
		const tick_t lead = sc->lookaheadBeat() ? std::min<tick_t>(lookaheadTicks, clipStart) : 0;

		bool match = false;
		if (nowTick == clipStart - lead)
		{
			match = true;
		}
		else if (sc->repeatEveryBars() > 0)
		{
			const tick_t period = static_cast<tick_t>(sc->repeatEveryBars()) * barTicks;
			const tick_t evalTick = nowTick + (sc->lookaheadBeat() ? lookaheadTicks : 0);
			if (evalTick > clipStart && evalTick < clipEnd)
			{
				const tick_t rel = evalTick - clipStart;
				if ((rel % period) == 0)
				{
					match = true;
				}
			}
		}

		if (match)
		{
			enqueueClipRt(sc);
			triggeredAny = true;
		}
	}

	if (triggeredAny)
	{
		m_rtLastTick.store(nowTick, std::memory_order_release);
	}
	return triggeredAny;
}

int ScriptTrack::drainPendingTriggers()
{
	int count = 0;
	uint32_t r = m_rtReadIdx.load(std::memory_order_relaxed);
	const uint32_t w = m_rtWriteIdx.load(std::memory_order_acquire);
	while (r != w)
	{
		ScriptClip* rawClip = m_rtRing[r];
		r = (r + 1u) % static_cast<uint32_t>(kRingSize);
		m_rtReadIdx.store(r, std::memory_order_release);

		// Verify clip still belongs to this track
		bool valid = false;
		for (Clip* c : getClips())
		{
			if (c == rawClip)
			{
				valid = true;
				break;
			}
		}
		if (valid && rawClip)
		{
			if (executeClip(rawClip))
			{
				++count;
			}
		}
	}
	return count;
}

bool ScriptTrack::executeClip(ScriptClip* clip)
{
	if (!clip) { return false; }
	auto* song = Engine::getSong();
	if (!song || !song->scriptStore()) { return false; }

	// Enforce Project Trust Gate — never auto-run untrusted scripts
	if (!song->scriptStore()->isTrusted())
	{
		clip->markRunResult(false, tr("Project scripts are not trusted yet — click 'Trust Project Scripts' in Scripts panel."));
		emit triggerFinished(clip, false, clip->lastErrorText());
		return false;
	}

	QString resolvedName;
	QString resolvedId;
	const QString code = clip->resolveCode(&resolvedName, &resolvedId);
	if (code.trimmed().isEmpty())
	{
		clip->markRunResult(false, tr("Trigger has no linked script or inline Python code."));
		emit triggerFinished(clip, false, clip->lastErrorText());
		return false;
	}

	clip->markFired(QDateTime::currentMSecsSinceEpoch());
	++m_totalDispatched;
	emit triggerDispatched(clip, resolvedName);

	m_pendingQueue.emplace_back(clip);
	pumpExecutionQueue();
	return true;
}

void ScriptTrack::pumpExecutionQueue()
{
	if (!m_runner || m_runner->isRunning())
	{
		return;
	}
	while (!m_pendingQueue.empty())
	{
		QPointer<ScriptClip> nextClip = m_pendingQueue.front();
		m_pendingQueue.pop_front();
		if (!nextClip) { continue; }

		QString resolvedName;
		QString resolvedId;
		const QString code = nextClip->resolveCode(&resolvedName, &resolvedId);
		if (code.trimmed().isEmpty()) { continue; }

		m_runningClip = nextClip;
		m_runningErrorBuf.clear();
		if (!m_runner->runCode(resolvedName, code, 10000, resolvedId))
		{
			m_runningClip = nullptr;
			nextClip->markRunResult(false, tr("Failed to launch Python runner."));
			emit triggerFinished(nextClip.data(), false, nextClip->lastErrorText());
			continue;
		}
		return;
	}
}

gui::TrackView* ScriptTrack::createView(gui::TrackContainerView* tcv)
{
	return new gui::ScriptTrackView(this, tcv);
}

Clip* ScriptTrack::createClip(const TimePos& pos)
{
	auto* clip = new ScriptClip(this);
	clip->movePosition(pos);
	clip->changeLength(TimePos(1, 0));
	// Smart default: if ProjectScriptStore has any script, pre-link the first one so clicking creates a useful trigger!
	if (auto* song = Engine::getSong(); song && song->scriptStore() && !song->scriptStore()->scripts().empty())
	{
		const auto& first = song->scriptStore()->scripts().front();
		clip->setScriptId(first.id, false);
		clip->setScriptName(first.name, false);
	}
	return clip;
}

ScriptClip* ScriptTrack::triggerAtBar(int bar) const
{
	const TimePos targetPos(std::max(0, bar), 0);
	for (Clip* c : getClips())
	{
		if (c && c->startPosition() == targetPos)
		{
			if (auto* sc = dynamic_cast<ScriptClip*>(c))
			{
				return sc;
			}
		}
	}
	return nullptr;
}

ScriptClip* ScriptTrack::addTriggerClip(
	int bar,
	int bars,
	const QString& scriptIdOrName,
	const QString& inlineCode,
	const QString& label,
	int repeatEveryBars,
	bool lookaheadBeat,
	bool recordUndo)
{
	const int safeBar = std::max(0, bar);
	const int safeBars = std::max(1, bars);

	if (recordUndo)
	{
		addJournalCheckPoint(tr("Place Python Trigger"), QStringLiteral("Script"));
	}

	ScriptClip* clip = triggerAtBar(safeBar);
	if (!clip)
	{
		clip = new ScriptClip(this);
		clip->movePosition(TimePos(safeBar, 0));
	}
	clip->changeLength(TimePos(safeBars, 0));

	QString resolvedId;
	QString resolvedName = scriptIdOrName;
	if (!scriptIdOrName.isEmpty())
	{
		if (auto* song = Engine::getSong(); song && song->scriptStore())
		{
			if (const auto* s = song->scriptStore()->findById(scriptIdOrName))
			{
				resolvedId = s->id;
				resolvedName = s->name;
			}
			else if (const auto* s2 = song->scriptStore()->findByName(scriptIdOrName))
			{
				resolvedId = s2->id;
				resolvedName = s2->name;
			}
		}
	}

	clip->configure(label, resolvedId, resolvedName, inlineCode, repeatEveryBars, lookaheadBeat, false);
	return clip;
}

void ScriptTrack::saveTrackSpecificSettings(QDomDocument& /*doc*/, QDomElement& /*parent*/, bool /*presetMode*/)
{
}

void ScriptTrack::loadTrackSpecificSettings(const QDomElement& /*element*/)
{
}

} // namespace lmms
