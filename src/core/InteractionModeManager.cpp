/*
 * InteractionModeManager.cpp - Central coordinator for exclusive interactive / learn modes
 *
 * Copyright (c) 2026 OpenLoops Studio
 */

#include "InteractionModeManager.h"

#include <atomic>

#include "Clip.h"
#include "Engine.h"
#include "Song.h"
#include "Track.h"

namespace lmms
{

namespace
{
std::atomic<bool> s_managerDestroyed{false};
}

InteractionModeManager* InteractionModeManager::instance()
{
	if (s_managerDestroyed.load(std::memory_order_acquire))
	{
		return nullptr;
	}
	static InteractionModeManager s_instance;
	return &s_instance;
}

InteractionModeManager::InteractionModeManager(QObject* parent)
	: QObject(parent)
{
}

InteractionModeManager::~InteractionModeManager()
{
	s_managerDestroyed.store(true, std::memory_order_release);
	QObject::disconnect(m_ownerDestroyedConn);
	QObject::disconnect(m_trackDestroyedConn);
	QObject::disconnect(m_clipDestroyedConn);
	m_cancelFn = nullptr;
}

Track* InteractionModeManager::activeTrack() const
{
	return qobject_cast<Track*>(m_trackObj.data());
}

Clip* InteractionModeManager::activeClip() const
{
	return qobject_cast<Clip*>(m_clipObj.data());
}

void InteractionModeManager::clearStateAndEmit()
{
	const bool wasActive = (m_activeMode != InteractionMode::None);
	QObject::disconnect(m_ownerDestroyedConn);
	QObject::disconnect(m_trackDestroyedConn);
	QObject::disconnect(m_clipDestroyedConn);
	m_activeMode = InteractionMode::None;
	m_owner.clear();
	m_trackObj.clear();
	m_clipObj.clear();
	m_description.clear();
	m_cancelFn = nullptr;
	if (wasActive && !s_managerDestroyed.load(std::memory_order_acquire))
	{
		emit modeChanged(static_cast<int>(InteractionMode::None), QString());
	}
}

void InteractionModeManager::enterMode(
	InteractionMode mode,
	QObject* owner,
	const QString& description,
	std::function<void()> cancelFn,
	Track* assocTrack,
	Clip* assocClip)
{
	if (mode == InteractionMode::None)
	{
		cancelActiveMode();
		return;
	}

	// If a different mode or different owner is active, cleanly cancel it first
	if (m_activeMode != InteractionMode::None
		&& (m_activeMode != mode || m_owner.data() != owner))
	{
		cancelActiveMode();
	}

	QObject::disconnect(m_ownerDestroyedConn);
	QObject::disconnect(m_trackDestroyedConn);
	QObject::disconnect(m_clipDestroyedConn);

	m_activeMode = mode;
	m_owner = owner;
	m_trackObj = assocTrack;
	m_clipObj = assocClip;
	m_description = description;
	m_cancelFn = std::move(cancelFn);

	if (owner)
	{
		m_ownerDestroyedConn = connect(owner, &QObject::destroyed, this, [this]() {
			if (!m_cancelling) { clearStateAndEmit(); }
		});
	}
	if (assocTrack)
	{
		m_trackDestroyedConn = connect(assocTrack, &QObject::destroyed, this, [this]() {
			cancelActiveMode();
		});
	}
	if (assocClip)
	{
		m_clipDestroyedConn = connect(assocClip, &QObject::destroyed, this, [this]() {
			cancelActiveMode();
		});
	}

	emit modeChanged(static_cast<int>(m_activeMode), m_description);
}

void InteractionModeManager::leaveMode(InteractionMode mode, const QObject* owner)
{
	if (m_cancelling || m_activeMode != mode) { return; }
	if (owner != nullptr && m_owner.data() != owner) { return; }
	clearStateAndEmit();
}

bool InteractionModeManager::cancelActiveMode()
{
	if (m_cancelling || m_activeMode == InteractionMode::None)
	{
		return false;
	}

	m_cancelling = true;
	auto fn = std::move(m_cancelFn);
	clearStateAndEmit();
	if (fn)
	{
		fn();
	}
	m_cancelling = false;
	return true;
}

void InteractionModeManager::notifyProjectReset()
{
	cancelActiveMode();
	if (auto* song = Engine::getSong())
	{
		song->finishAutomationRecordingSession();
	}
}

void InteractionModeManager::notifyTrackInvalidated(const Track* track)
{
	if (!track) { return; }
	if (m_activeMode != InteractionMode::None && m_trackObj.data() == track)
	{
		cancelActiveMode();
	}
}

void InteractionModeManager::notifyTrackPresetReloading(const Track* track)
{
	if (!track) { return; }
	// If Modulator Mapping or Tonnetz Live is bound to this track (or any preset is changing while mapping),
	// cancel before the old modulators/models are torn down so mouse cursor/mapping state never ghosts!
	if (m_activeMode == InteractionMode::ModulatorMapping
		|| (m_activeMode != InteractionMode::None && m_trackObj.data() == track))
	{
		cancelActiveMode();
	}
	if (auto* song = Engine::getSong())
	{
		song->finishAutomationRecordingSession();
	}
}

void InteractionModeManager::notifyClipInvalidated(const Clip* clip)
{
	if (!clip) { return; }
	if (m_activeMode != InteractionMode::None && m_clipObj.data() == clip)
	{
		cancelActiveMode();
	}
}

} // namespace lmms
