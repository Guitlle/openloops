/*
 * LoopStateClip.cpp - Song Editor clip referencing a live Loop Deck State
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

#include "LoopStateClip.h"

#include <QDomElement>
#include <atomic>

#include "AudioEngine.h"
#include "Engine.h"
#include "LoopDeck.h"
#include "LoopStateClipView.h"

namespace lmms
{

namespace
{
std::atomic<uint32_t> s_nextLoopStateClipTag{1};
} // namespace

LoopStateClip::LoopStateClip(Track* track)
	: Clip(track)
	, m_clipTag(s_nextLoopStateClipTag.fetch_add(1, std::memory_order_relaxed))
{
	saveJournallingState(false);
	changeLength(TimePos(4, 0));
	setAutoResize(false);
	restoreJournallingState();
}

LoopStateClip::LoopStateClip(const LoopStateClip& other)
	: Clip(other)
	, m_stateId(other.m_stateId.load(std::memory_order_relaxed))
	, m_stateName(other.m_stateName)
	, m_clipTag(s_nextLoopStateClipTag.fetch_add(1, std::memory_order_relaxed))
{
}

QColor LoopStateClip::defaultColorForState(uint32_t stateId)
{
	static const QColor kPalette[] = {
		QColor(QStringLiteral("#0F766E")), // Teal (Intro)
		QColor(QStringLiteral("#059669")), // Emerald (Verse)
		QColor(QStringLiteral("#2563EB")), // Cobalt (Chorus)
		QColor(QStringLiteral("#7C3AED")), // Violet (Bridge)
		QColor(QStringLiteral("#D97706")), // Amber (Breakdown)
		QColor(QStringLiteral("#DB2777")), // Rose (Outro)
	};
	const size_t idx = (stateId > 0 ? static_cast<size_t>(stateId - 1) : 0u) % std::size(kPalette);
	return kPalette[idx];
}

void LoopStateClip::setState(uint32_t stateId, const QString& stateName)
{
	m_stateId.store(stateId, std::memory_order_relaxed);
	if (!stateName.isEmpty())
	{
		m_stateName = stateName;
	}
	else if (auto* ae = Engine::audioEngine(); ae && ae->loopDeck())
	{
		for (const auto& st : ae->loopDeck()->states())
		{
			if (st.id == stateId)
			{
				m_stateName = st.name;
				break;
			}
		}
	}
	setName(m_stateName.isEmpty() ? tr("Loop State") : m_stateName);
	if (!color().has_value())
	{
		setColor(defaultColorForState(stateId));
	}
	emit dataChanged();
}

uint32_t LoopStateClip::resolvedStateId() const
{
	const uint32_t sid = m_stateId.load(std::memory_order_relaxed);
	auto* ae = Engine::audioEngine();
	auto* deck = ae ? ae->loopDeck() : nullptr;
	if (!deck) { return sid; }

	const auto stList = deck->states();
	for (const auto& st : stList)
	{
		if (st.id == sid) { return sid; }
	}
	if (!m_stateName.isEmpty())
	{
		const uint32_t byName = deck->findStateIdByName(m_stateName);
		if (byName != 0) { return byName; }
	}
	return sid;
}

void LoopStateClip::saveSettings(QDomDocument& /*doc*/, QDomElement& element)
{
	element.setAttribute(QStringLiteral("name"), name());
	element.setAttribute(QStringLiteral("stateid"), static_cast<qulonglong>(m_stateId.load(std::memory_order_relaxed)));
	element.setAttribute(QStringLiteral("statename"), m_stateName);
	if (element.parentNode().nodeName() == QLatin1String("clipboard"))
	{
		element.setAttribute(QStringLiteral("pos"), -1);
	}
	else
	{
		element.setAttribute(QStringLiteral("pos"), startPosition());
	}
	element.setAttribute(QStringLiteral("len"), length());
	element.setAttribute(QStringLiteral("off"), startTimeOffset());
	element.setAttribute(QStringLiteral("muted"), isMuted() ? 1 : 0);
	element.setAttribute(QStringLiteral("autoresize"), getAutoResize() ? 1 : 0);
	if (const auto& c = color())
	{
		element.setAttribute(QStringLiteral("color"), c->name());
	}
}

void LoopStateClip::loadSettings(const QDomElement& element)
{
	const uint32_t sid = static_cast<uint32_t>(element.attribute(QStringLiteral("stateid"), QStringLiteral("0")).toULongLong());
	m_stateId.store(sid, std::memory_order_relaxed);
	m_stateName = element.attribute(QStringLiteral("statename"), element.attribute(QStringLiteral("name")));
	setName(element.attribute(QStringLiteral("name"), m_stateName));
	if (element.attribute(QStringLiteral("pos")).toInt() >= 0)
	{
		movePosition(element.attribute(QStringLiteral("pos")).toInt());
	}
	const int len = element.attribute(QStringLiteral("len"), QString::number(TimePos(4, 0).getTicks())).toInt();
	changeLength(std::max<int>(TimePos::ticksPerBar() / 4, len));
	setAutoResize(element.attribute(QStringLiteral("autoresize"), QStringLiteral("0")).toInt() != 0);
	setStartTimeOffset(element.attribute(QStringLiteral("off"), QStringLiteral("0")).toInt());
	if ((element.attribute(QStringLiteral("muted"), QStringLiteral("0")).toInt() != 0) != isMuted())
	{
		toggleMute();
	}
	if (element.hasAttribute(QStringLiteral("color")))
	{
		setColor(QColor{element.attribute(QStringLiteral("color"))});
	}
	else if (sid != 0)
	{
		setColor(defaultColorForState(sid));
	}
	emit dataChanged();
}

gui::ClipView* LoopStateClip::createView(gui::TrackView* tv)
{
	return new gui::LoopStateClipView(this, tv);
}

} // namespace lmms
