/*
 * UiAnimationClock.cpp - Shared 30 Hz visibility-aware UI animation & telemetry clock
 *
 * Copyright (c) 2026 OpenLoops Studio Contributors
 */

#include "UiAnimationClock.h"

#include <QCoreApplication>
#include <QEvent>

#include <algorithm>
#include <atomic>

namespace lmms::gui
{

namespace
{
std::atomic<bool> s_clockDestroyed{false};
}

UiAnimationClock* UiAnimationClock::instance()
{
	if (s_clockDestroyed.load(std::memory_order_acquire))
	{
		return nullptr;
	}
	static UiAnimationClock s_instance;
	return &s_instance;
}

UiAnimationClock::UiAnimationClock(QObject* parent)
	: QObject(parent)
{
	m_timer.setTimerType(Qt::CoarseTimer);
	m_timer.setInterval(kFrameIntervalMs);
	connect(&m_timer, &QTimer::timeout, this, &UiAnimationClock::onTick);

	if (auto* app = QCoreApplication::instance())
	{
		connect(app, &QCoreApplication::aboutToQuit, this, [this]() {
			m_timer.stop();
			m_subscribers.clear();
		});
	}
}

UiAnimationClock::~UiAnimationClock()
{
	s_clockDestroyed.store(true, std::memory_order_release);
	m_timer.stop();
	m_subscribers.clear();
}

void UiAnimationClock::subscribe(
	QWidget* widget,
	std::function<void(uint64_t tick)> callback,
	int divider,
	bool onlyWhenVisible)
{
	if (!widget || !callback) { return; }
	const int clampedDiv = std::max(1, divider);

	for (auto& sub : m_subscribers)
	{
		if (sub.widget.data() == widget)
		{
			sub.callback = std::move(callback);
			sub.divider = clampedDiv;
			sub.onlyWhenVisible = onlyWhenVisible;
			ensureTimerRunningIfNeeded();
			return;
		}
	}

	widget->installEventFilter(this);
	connect(widget, &QObject::destroyed, this, [this]() {
		if (!m_inTick)
		{
			compactDeadSubscribers();
			ensureTimerRunningIfNeeded();
		}
	});

	Subscriber sub;
	sub.widget = widget;
	sub.callback = std::move(callback);
	sub.divider = clampedDiv;
	sub.onlyWhenVisible = onlyWhenVisible;
	m_subscribers.push_back(std::move(sub));

	ensureTimerRunningIfNeeded();
}

void UiAnimationClock::unsubscribe(const QWidget* widget)
{
	if (!widget) { return; }
	for (auto& sub : m_subscribers)
	{
		if (sub.widget.data() == widget)
		{
			if (QWidget* w = sub.widget.data())
			{
				w->removeEventFilter(this);
			}
			sub.widget.clear();
			sub.callback = nullptr;
		}
	}
	if (!m_inTick)
	{
		compactDeadSubscribers();
		ensureTimerRunningIfNeeded();
	}
}

size_t UiAnimationClock::subscriberCount() const noexcept
{
	size_t count = 0;
	for (const auto& sub : m_subscribers)
	{
		if (!sub.widget.isNull() && sub.callback)
		{
			++count;
		}
	}
	return count;
}

size_t UiAnimationClock::activeVisibleSubscriberCount() const noexcept
{
	size_t count = 0;
	for (const auto& sub : m_subscribers)
	{
		QWidget* w = sub.widget.data();
		if (w && sub.callback && (!sub.onlyWhenVisible || w->isVisible()))
		{
			++count;
		}
	}
	return count;
}

bool UiAnimationClock::eventFilter(QObject* watched, QEvent* event)
{
	if (event && event->type() == QEvent::Show)
	{
		if (!m_timer.isActive())
		{
			ensureTimerRunningIfNeeded();
		}
	}
	return QObject::eventFilter(watched, event);
}

void UiAnimationClock::compactDeadSubscribers()
{
	m_subscribers.erase(
		std::remove_if(m_subscribers.begin(), m_subscribers.end(),
			[](const Subscriber& s) { return s.widget.isNull() || !s.callback; }),
		m_subscribers.end());
}

void UiAnimationClock::ensureTimerRunningIfNeeded()
{
	const bool needed = (activeVisibleSubscriberCount() > 0);
	if (needed && !m_timer.isActive())
	{
		m_timer.start();
	}
	else if (!needed && m_timer.isActive() && !m_inTick)
	{
		m_timer.stop();
	}
}

void UiAnimationClock::onTick()
{
	const uint64_t tick = ++m_tickCount;
	m_inTick = true;
	bool anyActive = false;

	// Index-based loop so callbacks that subscribe new widgets cannot invalidate iterators
	const size_t initialCount = m_subscribers.size();
	for (size_t i = 0; i < initialCount && i < m_subscribers.size(); ++i)
	{
		QWidget* w = m_subscribers[i].widget.data();
		if (!w || !m_subscribers[i].callback) { continue; }
		if (m_subscribers[i].onlyWhenVisible && !w->isVisible()) { continue; }

		anyActive = true;
		const int div = std::max(1, m_subscribers[i].divider);
		if ((tick % static_cast<uint64_t>(div)) == 0)
		{
			auto cb = m_subscribers[i].callback;
			cb(tick);
		}
	}

	m_inTick = false;
	compactDeadSubscribers();

	// Re-check in case a callback showed a new subscriber; otherwise auto-sleep at 0 Hz!
	if (!anyActive && activeVisibleSubscriberCount() == 0)
	{
		m_timer.stop();
	}
}

} // namespace lmms::gui
