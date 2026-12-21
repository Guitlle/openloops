/*
 * ScriptTrack.h - Song Editor Python Trigger Track & ScriptClip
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

#ifndef OPENLOOPS_SCRIPT_TRACK_H
#define OPENLOOPS_SCRIPT_TRACK_H

#include <array>
#include <atomic>
#include <cstdint>
#include <deque>

#include <QPointer>
#include <QString>

#include "Clip.h"
#include "Track.h"

class QTimer;

namespace lmms
{

class ScriptRunner;
class ScriptTrack;
class TrackContainer;

namespace gui
{
class ScriptClipView;
class ScriptTrackView;
} // namespace gui

/**
 * A timeline trigger block on a ScriptTrack.
 *
 * - Clicking an empty bar on a ScriptTrack places a 1-bar ScriptClip.
 * - Can reference a saved ProjectScript (by ID or name) OR hold inline Python code.
 * - `repeatEveryBars == 0`: fires once on clip entry.
 * - `repeatEveryBars > 0`: fires on entry and every N bars while inside [start, end).
 * - `lookaheadBeat == true`: fires 1 beat early so Python completes before the downbeat
 *   and bar-quantized `queue=True` / `queue_pattern` mutations land sample-accurately.
 */
class LMMS_EXPORT ScriptClip : public Clip
{
	Q_OBJECT
public:
	explicit ScriptClip(ScriptTrack* track);
	~ScriptClip() override = default;

	ScriptTrack* scriptTrack() const { return m_scriptTrack; }

	QString scriptId() const { return m_scriptId; }
	void setScriptId(const QString& id, bool recordUndo = true);

	QString scriptName() const { return m_scriptName; }
	void setScriptName(const QString& name, bool recordUndo = true);

	QString inlineCode() const { return m_inlineCode; }
	void setInlineCode(const QString& code, bool recordUndo = true);

	int repeatEveryBars() const noexcept { return m_repeatEveryBars; }
	void setRepeatEveryBars(int bars, bool recordUndo = true);

	bool lookaheadBeat() const noexcept { return m_lookaheadBeat; }
	void setLookaheadBeat(bool enabled, bool recordUndo = true);

	//! Configure all trigger fields atomically with a single optional undo checkpoint.
	void configure(
		const QString& label,
		const QString& scriptId,
		const QString& scriptName,
		const QString& inlineCode,
		int repeatEveryBars,
		bool lookaheadBeat,
		bool recordUndo = true);

	//! Human-readable label shown on the timeline clip.
	QString displayLabel() const;

	//! Resolves the Python code to run (from ProjectScriptStore or inline code).
	QString resolveCode(QString* outName = nullptr, QString* outScriptId = nullptr) const;

	//! Executes this trigger clip immediately via its track's ScriptRunner.
	bool executeNow();

	// Visual feedback state (GUI thread)
	qint64 lastFiredMs() const noexcept { return m_lastFiredMs; }
	bool lastRunErrored() const noexcept { return m_lastRunErrored; }
	QString lastErrorText() const { return m_lastErrorText; }
	void markFired(qint64 nowMs);
	void markRunResult(bool ok, const QString& errorText = {});

	void saveSettings(QDomDocument& doc, QDomElement& elem) override;
	void loadSettings(const QDomElement& elem) override;
	QString nodeName() const override { return QStringLiteral("scriptclip"); }

	gui::ClipView* createView(gui::TrackView* tv) override;
	ScriptClip* clone() override { return new ScriptClip(*this); }

signals:
	void triggerStateChanged();

protected:
	ScriptClip(const ScriptClip& other);

private:
	ScriptTrack* m_scriptTrack = nullptr;
	QString m_scriptId;
	QString m_scriptName;
	QString m_inlineCode;
	int m_repeatEveryBars = 0;
	bool m_lookaheadBeat = true;

	qint64 m_lastFiredMs = 0;
	bool m_lastRunErrored = false;
	QString m_lastErrorText;
};

/**
 * Song Editor Python Trigger Track.
 *
 * Audio-thread `play()` detects clip-entry and recurring bar crossings with zero
 * allocations or locks and pushes clip pointers into a fixed-size SPSC ring buffer.
 * A GUI-thread timer drains the ring and executes triggers via ScriptRunner
 * (honoring ProjectScriptStore's trust gate and 1-step Undo macros).
 */
class LMMS_EXPORT ScriptTrack : public Track
{
	Q_OBJECT
public:
	explicit ScriptTrack(TrackContainer* tc);
	~ScriptTrack() override;

	bool play(const TimePos& start, const f_cnt_t frames,
		const f_cnt_t frameBase, int clipNum = -1) override;

	gui::TrackView* createView(gui::TrackContainerView* tcv) override;
	Clip* createClip(const TimePos& pos) override;

	void saveTrackSpecificSettings(QDomDocument& doc, QDomElement& parent, bool presetMode) override;
	void loadTrackSpecificSettings(const QDomElement& element) override;

	//! Convenience helper for UI & RPC: create or update a ScriptClip at `bar`.
	ScriptClip* addTriggerClip(
		int bar,
		int bars = 1,
		const QString& scriptIdOrName = {},
		const QString& inlineCode = {},
		const QString& label = {},
		int repeatEveryBars = 0,
		bool lookaheadBeat = true,
		bool recordUndo = true);

	//! Find an existing ScriptClip starting at `bar` (or nullptr).
	ScriptClip* triggerAtBar(int bar) const;

	//! Execute a specific ScriptClip immediately on the GUI thread.
	bool executeClip(ScriptClip* clip);

	//! Drain any RT-queued triggers (called automatically by 20ms GUI timer, or directly in tests).
	int drainPendingTriggers();

	//! Total number of times triggers have been dispatched (useful for tests/telemetry).
	int totalDispatchedCount() const noexcept { return m_totalDispatched; }

	//! Reset RT dedup tracking (e.g. on Stop/Seek).
	void resetTriggerCursor() noexcept;

	ScriptRunner* runner() const { return m_runner; }

signals:
	void triggerDispatched(ScriptClip* clip, const QString& label);
	void triggerFinished(ScriptClip* clip, bool ok, const QString& message);

protected:
	QString nodeName() const override { return QStringLiteral("scripttrack"); }

private:
	static constexpr size_t kRingSize = 32;
	void enqueueClipRt(ScriptClip* clip) noexcept;
	void pumpExecutionQueue();

	std::array<ScriptClip*, kRingSize> m_rtRing{};
	std::atomic<uint32_t> m_rtWriteIdx{0};
	std::atomic<uint32_t> m_rtReadIdx{0};

	// Lock-free deduplication state shared with GUI resetTriggerCursor()
	std::atomic<tick_t> m_rtLastTick{-1};

	// GUI-thread runner & sequential queue
	ScriptRunner* m_runner = nullptr;
	QTimer* m_drainTimer = nullptr;
	std::deque<QPointer<ScriptClip>> m_pendingQueue;
	QPointer<ScriptClip> m_runningClip;
	QString m_runningErrorBuf;
	int m_totalDispatched = 0;

	friend class gui::ScriptTrackView;
};

} // namespace lmms

#endif // OPENLOOPS_SCRIPT_TRACK_H
