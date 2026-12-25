/*
 * InteractionModeManager.h - Central coordinator for exclusive interactive / learn modes
 *
 * Copyright (c) 2026 OpenLoops Studio
 *
 * Prevents "ghost mode" bugs by construction:
 *  - Only one exclusive interactive mode (Modulator Mapping, LoopDeck MIDI Learn,
 *    Tonnetz Live Audition, PianoRoll Step Recording) can be active at a time.
 *  - Automatically cancels stale modes on project clear/load, preset/instrument reload,
 *    track deletion, clip deletion, or global Escape.
 */

#ifndef OPENLOOPS_INTERACTION_MODE_MANAGER_H
#define OPENLOOPS_INTERACTION_MODE_MANAGER_H

#include <QObject>
#include <QPointer>
#include <QString>

#include <functional>

#include "lmms_export.h"

namespace lmms
{

class Clip;
class Track;

enum class InteractionMode : int
{
	None = 0,
	ModulatorMapping = 1,
	LoopDeckMidiLearn = 2,
	TonnetzLive = 3,
	StepRecording = 4
};

class LMMS_EXPORT InteractionModeManager : public QObject
{
	Q_OBJECT
public:
	static InteractionModeManager* instance();

	InteractionMode activeMode() const noexcept { return m_activeMode; }
	bool hasActiveMode() const noexcept { return m_activeMode != InteractionMode::None; }
	QString activeDescription() const { return m_description; }
	QObject* activeOwner() const { return m_owner.data(); }
	Track* activeTrack() const;
	Clip* activeClip() const;

	/**
	 * Enter an exclusive interactive mode, automatically cancelling any previously
	 * active mode from another subsystem first.
	 *
	 * @param mode        The mode being entered (must not be None)
	 * @param owner       QObject owning the mode (auto-cancels if owner is destroyed)
	 * @param description Human-readable status banner label
	 * @param cancelFn    Callback invoked when the manager needs to exit this mode
	 * @param assocTrack  Optional associated Track (auto-cancels if track is deleted or reloaded)
	 * @param assocClip   Optional associated Clip (auto-cancels if clip is deleted)
	 */
	void enterMode(
		InteractionMode mode,
		QObject* owner,
		const QString& description,
		std::function<void()> cancelFn,
		Track* assocTrack = nullptr,
		Clip* assocClip = nullptr);

	//! Notify the manager that `owner` (or `mode`) exited on its own so state clears without re-invoking `cancelFn`.
	void leaveMode(InteractionMode mode, const QObject* owner = nullptr);

	//! Cancel the active mode (if any), invoking its registered cancel callback once. Returns true if a mode was cancelled.
	bool cancelActiveMode();

	//! Lifecycle hooks called by Song / Track / InstrumentTrack / Clip teardown & preset reload paths.
	void notifyProjectReset();
	void notifyTrackInvalidated(const Track* track);
	void notifyTrackPresetReloading(const Track* track);
	void notifyClipInvalidated(const Clip* clip);

signals:
	void modeChanged(int newMode, const QString& description);

private:
	explicit InteractionModeManager(QObject* parent = nullptr);
	~InteractionModeManager() override;

	void clearStateAndEmit();

	InteractionMode m_activeMode = InteractionMode::None;
	QPointer<QObject> m_owner;
	QPointer<QObject> m_trackObj;
	QPointer<QObject> m_clipObj;
	QString m_description;
	std::function<void()> m_cancelFn;
	bool m_cancelling = false;

	QMetaObject::Connection m_ownerDestroyedConn;
	QMetaObject::Connection m_trackDestroyedConn;
	QMetaObject::Connection m_clipDestroyedConn;
};

} // namespace lmms

#endif // OPENLOOPS_INTERACTION_MODE_MANAGER_H
