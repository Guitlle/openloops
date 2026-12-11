/*
 * LoopStateClipView.cpp - Clean Pattern-style Song Editor block for a Loop Deck State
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

#include "LoopStateClipView.h"

#include <QApplication>
#include <QFontMetrics>
#include <QMenu>
#include <QPainter>
#include <algorithm>
#include <cmath>

#include "AudioEngine.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "LoopDeck.h"
#include "LoopStateClip.h"
#include "MainWindow.h"
#include "Song.h"
#include "TrackContainerView.h"
#include "TrackView.h"
#include "embed.h"

namespace lmms::gui
{

LoopStateClipView::LoopStateClipView(Clip* clip, TrackView* tv)
	: ClipView(clip, tv)
	, m_loopStateClip(dynamic_cast<LoopStateClip*>(clip))
{
	if (auto* ae = Engine::audioEngine(); ae && ae->loopDeck())
	{
		auto* deck = ae->loopDeck();
		connect(deck, &LoopDeckEngine::statesChanged, this, &LoopStateClipView::onLoopDeckChanged);
		connect(deck, &LoopDeckEngine::deckChanged, this, &LoopStateClipView::onLoopDeckChanged);
	}
	if (clip)
	{
		connect(clip, &Clip::dataChanged, this, &LoopStateClipView::onLoopDeckChanged);
		if (Track* tr = clip->getTrack())
		{
			connect(tr, &Track::colorChanged, this, &LoopStateClipView::onLoopDeckChanged);
		}
	}
	setStyle(QApplication::style());
	setToolTip(tr("Virtual Pattern linked to Loop Deck State — double-click to edit in Loop Deck, right-click to unpack to editable tracks"));
}

void LoopStateClipView::onLoopDeckChanged()
{
	setNeedsUpdate(true);
	update();
}

void LoopStateClipView::mouseDoubleClickEvent(QMouseEvent* /*me*/)
{
	if (m_trackView && m_trackView->trackContainerView() && m_trackView->trackContainerView()->knifeMode())
	{
		return;
	}
	openStateInLoopDeck();
}

void LoopStateClipView::openStateInLoopDeck()
{
	if (!m_loopStateClip) { return; }
	if (auto* ae = Engine::audioEngine(); ae && ae->loopDeck())
	{
		const uint32_t sid = m_loopStateClip->resolvedStateId();
		if (sid != 0)
		{
			ae->loopDeck()->recallState(sid);
		}
	}
	if (getGUI() && getGUI()->mainWindow())
	{
		getGUI()->mainWindow()->showLoopDeckWin();
	}
}

void LoopStateClipView::unpackToEditableTracks()
{
	if (!m_loopStateClip) { return; }
	auto* ae = Engine::audioEngine();
	auto* deck = ae ? ae->loopDeck() : nullptr;
	if (!deck) { return; }

	const uint32_t sid = m_loopStateClip->resolvedStateId();
	const tick_t tpb = std::max<tick_t>(1, TimePos::ticksPerBar());
	const int bars = std::max(1, static_cast<int>(std::lround(
		static_cast<double>(m_loopStateClip->length().getTicks()) / static_cast<double>(tpb))));

	const LoopExportResult res = deck->stampStateToSong(sid, m_loopStateClip->startPosition(), bars);
	if (res.ok && !m_loopStateClip->isMuted())
	{
		// Mute the virtual pattern block so the unpacked standard tracks don't double-play.
		m_loopStateClip->addJournalCheckPoint();
		m_loopStateClip->toggleMute();
		setNeedsUpdate(true);
		update();
	}
}

void LoopStateClipView::constructContextMenu(QMenu* cm)
{
	if (!cm || !m_loopStateClip) { return; }

	QAction* firstAction = cm->actions().isEmpty() ? nullptr : cm->actions().first();

	auto* editAct = new QAction(embed::getIconPixmap("loop_point"), tr("Edit State in Loop Deck"), cm);
	connect(editAct, &QAction::triggered, this, &LoopStateClipView::openStateInLoopDeck);
	cm->insertAction(firstAction, editAct);

	auto* unpackAct = new QAction(embed::getIconPixmap("sample_track"), tr("Unpack to Editable Tracks (Sample / MIDI Clips)"), cm);
	connect(unpackAct, &QAction::triggered, this, &LoopStateClipView::unpackToEditableTracks);
	cm->insertAction(firstAction, unpackAct);

	cm->insertSeparator(firstAction);
}

void LoopStateClipView::paintEvent(QPaintEvent* /*pe*/)
{
	QPainter painter(this);

	if (!needsUpdate() && !m_paintPixmap.isNull() && m_paintPixmap.size() == size())
	{
		painter.drawPixmap(0, 0, m_paintPixmap);
		paintHoverHandles(painter);
		return;
	}

	setNeedsUpdate(false);
	if (m_paintPixmap.isNull() || m_paintPixmap.size() != size())
	{
		m_paintPixmap = QPixmap(size());
	}

	QPainter p(&m_paintPixmap);
	p.setRenderHint(QPainter::Antialiasing, true);

	const int w = width();
	const int h = height();
	const bool muted = m_loopStateClip && (m_loopStateClip->isMuted() || m_loopStateClip->getTrack()->isMuted());
	const bool selected = isSelected();

	LoopStateSummary summary;
	if (m_loopStateClip)
	{
		if (auto* ae = Engine::audioEngine(); ae && ae->loopDeck())
		{
			summary = ae->loopDeck()->describeStateForClip(
				m_loopStateClip->resolvedStateId(),
				m_loopStateClip->stateName());
		}
		else
		{
			summary.stateId = m_loopStateClip->stateId();
			summary.name = m_loopStateClip->stateName();
		}
	}

	QColor baseColor;
	if (m_loopStateClip && m_loopStateClip->color().has_value())
	{
		baseColor = *m_loopStateClip->color();
	}
	else if (m_loopStateClip && m_loopStateClip->getTrack() && m_loopStateClip->getTrack()->color().has_value())
	{
		baseColor = *m_loopStateClip->getTrack()->color();
	}
	else
	{
		baseColor = LoopStateClip::defaultColorForState(summary.stateId);
	}
	if (!summary.found)
	{
		baseColor = QColor(QStringLiteral("#92400E"));
	}
	if (muted)
	{
		baseColor = QColor(QStringLiteral("#334155"));
	}

	// Clean native Pattern-block gradient fill matching OpenLoops clip weight
	QLinearGradient grad(0, 0, 0, h);
	grad.setColorAt(0.0, baseColor.lighter(115));
	grad.setColorAt(1.0, baseColor.darker(135));
	p.fillRect(rect(), grad);

	const tick_t tpb = std::max<tick_t>(1, TimePos::ticksPerBar());
	const double clipBars = m_loopStateClip
		? static_cast<double>(m_loopStateClip->length().getTicks()) / static_cast<double>(tpb)
		: 4.0;

	// Subtle bar divider ticks across the block (honoring startTimeOffset)
	if (clipBars > 1.01 && w > 28)
	{
		const double offBars = m_loopStateClip
			? static_cast<double>(-m_loopStateClip->startTimeOffset().getTicks()) / static_cast<double>(tpb)
			: 0.0;
		const double rem = std::fmod(std::fmod(offBars, 1.0) + 1.0, 1.0);
		const double firstBar = (rem > 1e-4) ? (1.0 - rem) : 1.0;
		p.setPen(QColor(255, 255, 255, 42));
		for (double b = firstBar; b < clipBars - 0.01; b += 1.0)
		{
			const int bx = static_cast<int>(std::llround((b / clipBars) * static_cast<double>(w)));
			p.drawLine(bx, 1, bx, h - 4);
		}
	}

	// Sleek 3px bottom accent strip showing active audio/MIDI loops cleanly (no squished mini-stripes)
	if (!muted && summary.found && !summary.activeLanes.empty() && h >= 16)
	{
		const int n = static_cast<int>(summary.activeLanes.size());
		const int stripW = std::max(2, w - 4);
		for (int i = 0; i < n; ++i)
		{
			const int x0 = 2 + (i * stripW) / n;
			const int x1 = 2 + ((i + 1) * stripW) / n;
			const QColor segCol = (summary.activeLanes[static_cast<size_t>(i)].kind == LoopKind::Audio)
				? QColor(QStringLiteral("#34D399"))
				: QColor(QStringLiteral("#C4B5FD"));
			p.fillRect(QRect(x0, h - 4, std::max(1, x1 - x0 - (i + 1 < n ? 1 : 0)), 2), segCol);
		}
	}

	// Clean readable single-line Pattern label + compact summary badge
	QFont f = font();
	f.setPixelSize(11);
	f.setBold(true);
	p.setFont(f);

	const QString barTxt = (std::abs(clipBars - std::round(clipBars)) < 0.05)
		? QStringLiteral("%1b").arg(static_cast<int>(std::llround(clipBars)))
		: QStringLiteral("%1b").arg(clipBars, 0, 'f', 1);

	const int activeCount = static_cast<int>(summary.activeLanes.size());
	const QString rightBadge = (!summary.found)
		? tr("Unlinked")
		: (muted
			? tr("Muted")
			: (w >= 130 && activeCount > 0
				? QStringLiteral("%1L · %2").arg(activeCount).arg(barTxt)
				: barTxt));

	const QString title = summary.found
		? QStringLiteral("⟲ %1").arg(summary.name)
		: QStringLiteral("⚠ %1").arg(summary.name.isEmpty() ? tr("Missing") : summary.name);

	const QFontMetrics fm(f);
	const int badgeW = fm.horizontalAdvance(rightBadge) + 10;
	const int textH = std::max(12, h - 4);

	p.setPen(muted ? QColor(QStringLiteral("#CBD5E1")) : QColor(QStringLiteral("#F8FAFC")));
	if (w > badgeW + 28)
	{
		const QString elided = fm.elidedText(title, Qt::ElideRight, w - badgeW - 10);
		p.drawText(QRect(7, 1, w - badgeW - 8, textH), Qt::AlignVCenter | Qt::AlignLeft, elided);

		QFont bf = font();
		bf.setPixelSize(10);
		bf.setBold(false);
		p.setFont(bf);
		p.setPen(QColor(248, 250, 252, 200));
		p.drawText(QRect(w - badgeW - 4, 1, badgeW, textH), Qt::AlignVCenter | Qt::AlignRight, rightBadge);
	}
	else
	{
		const QString elided = fm.elidedText(title, Qt::ElideRight, std::max(4, w - 8));
		p.drawText(QRect(5, 1, std::max(4, w - 8), textH), Qt::AlignVCenter | Qt::AlignLeft, elided);
	}

	// Crisp border (bright cyan when selected)
	p.setPen(QPen(selected ? QColor(QStringLiteral("#38BDF8")) : baseColor.lighter(135), selected ? 2 : 1));
	p.setBrush(Qt::NoBrush);
	p.drawRect(QRect(0, 0, w - 1, h - 1));

	painter.drawPixmap(0, 0, m_paintPixmap);
	paintHoverHandles(painter);
}

} // namespace lmms::gui
