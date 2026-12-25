/*
 * UiAnimationClock.h - Shared 30 Hz visibility-aware UI animation & telemetry clock
 *
 * Copyright (c) 2026 OpenLoops Studio Contributors
 *
 * Replaces dozens of per-widget/per-plugin independent QTimers with a single shared
 * 30 Hz coarse timer that:
 *  - Skips hidden widgets (`onlyWhenVisible = true`) in O(1).
 *  - Automatically sleeps at 0 Hz when no subscribed widget is visible.
 *  - Automatically wakes on `QEvent::Show` when any subscribed widget appears.
 *  - Auto-unsubscribes when a widget is destroyed.
 */

#ifndef OPENLOOPS_UI_ANIMATION_CLOCK_H
#define OPENLOOPS_UI_ANIMATION_CLOCK_H

#include <QObject>
#include <QPointer>
#include <QTimer>
#include <QWidget>

#include <cstdint>
#include <functional>
#include <vector>

#include "lmms_export.h"

namespace lmms::gui
{

class LMMS_EXPORT UiAnimationClock : public QObject
{
	Q_OBJECT
public:
	static constexpr int kFrameIntervalMs = 33; // ~30.3 Hz

	static UiAnimationClock* instance();

	/**
	 * Subscribe `widget` to the shared 30 Hz UI animation clock.
	 * If `widget` was already subscribed, its callback/divider/visibility settings are replaced.
	 *
	 * @param widget          Target QWidget whose lifetime & visibility govern callbacks
	 * @param callback        Invoked on the GUI thread with monotonic tick counter
	 * @param divider         Tick divider (1 = ~30 Hz, 2 = ~15 Hz, 3 = ~10 Hz)
	 * @param onlyWhenVisible When true (default), callback is skipped while `!widget->isVisible()`
	 */
	void subscribe(
		QWidget* widget,
		std::function<void(uint64_t tick)> callback,
		int divider = 1,
		bool onlyWhenVisible = true);

	//! Explicitly unsubscribe `widget` (also happens automatically on `~QWidget`).
	void unsubscribe(const QWidget* widget);

	bool isRunning() const noexcept { return m_timer.isActive(); }
	uint64_t tickCount() const noexcept { return m_tickCount; }
	size_t subscriberCount() const noexcept;
	size_t activeVisibleSubscriberCount() const noexcept;

protected:
	bool eventFilter(QObject* watched, QEvent* event) override;

private slots:
	void onTick();

private:
	explicit UiAnimationClock(QObject* parent = nullptr);
	~UiAnimationClock() override;

	struct Subscriber
	{
		QPointer<QWidget> widget;
		std::function<void(uint64_t)> callback;
		int divider = 1;
		bool onlyWhenVisible = true;
	};

	void compactDeadSubscribers();
	void ensureTimerRunningIfNeeded();

	QTimer m_timer;
	uint64_t m_tickCount = 0;
	std::vector<Subscriber> m_subscribers;
	bool m_inTick = false;
};

} // namespace lmms::gui

#endif // OPENLOOPS_UI_ANIMATION_CLOCK_H
