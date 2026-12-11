/*
 * LoopStateClipView.cpp - Visual Song Editor block for a live-linked Loop Deck State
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
	}
	setStyle(QApplication::style());
	setToolTip(tr("Live-linked Loop Deck State block — double-click to edit in Loop Deck, right-click to switch state or unpack to tracks"));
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
		// Mute the virtual state block so the unpacked standard tracks don't double-play.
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

	if (auto* ae = Engine::audioEngine(); ae && ae->loopDeck())
	{
		const auto stList = ae->loopDeck()->states();
		if (!stList.empty())
		{
			auto* switchMenu = new QMenu(tr("Switch Linked State"), cm);
			const uint32_t curSid = m_loopStateClip->resolvedStateId();
			for (const auto& st : stList)
			{
				const uint32_t stId = st.id;
				const QString stName = st.name;
				auto* stAct = switchMenu->addAction(stName, this, [this, stId, stName]() {
					if (!m_loopStateClip) { return; }
					m_loopStateClip->addJournalCheckPoint();
					m_loopStateClip->setColor(LoopStateClip::defaultColorForState(stId));
					m_loopStateClip->setState(stId, stName);
					setNeedsUpdate(true);
					update();
				});
				stAct->setCheckable(true);
				stAct->setChecked(stId == curSid);
			}
			cm->insertMenu(firstAction, switchMenu);
		}
	}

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

	QColor accent = m_loopStateClip && m_loopStateClip->color().has_value()
		? *m_loopStateClip->color()
		: LoopStateClip::defaultColorForState(summary.stateId);
	if (!summary.found)
	{
		accent = QColor(QStringLiteral("#B45309"));
	}
	if (muted)
	{
		accent = QColor(QStringLiteral("#475569"));
	}

	// Base slate body
	const QColor bodyBg = muted ? QColor(QStringLiteral("#131722")) : QColor(QStringLiteral("#161D2C"));
	p.fillRect(rect(), bodyBg);

	// Header strip
	const int headerH = std::min(14, std::max(10, h / 2));
	QLinearGradient hdrGrad(0, 0, 0, headerH);
	hdrGrad.setColorAt(0.0, accent.lighter(115));
	hdrGrad.setColorAt(1.0, accent.darker(115));
	p.fillRect(QRect(0, 0, w, headerH), hdrGrad);

	// Header text: ⟲ StateName + bar badge
	QFont f = font();
	f.setPixelSize(10);
	f.setBold(true);
	p.setFont(f);

	const tick_t tpb = std::max<tick_t>(1, TimePos::ticksPerBar());
	const double clipBars = m_loopStateClip
		? static_cast<double>(m_loopStateClip->length().getTicks()) / static_cast<double>(tpb)
		: 4.0;
	const QString barTxt = (std::abs(clipBars - std::round(clipBars)) < 0.05)
		? QStringLiteral("%1b").arg(static_cast<int>(std::llround(clipBars)))
		: QStringLiteral("%1b").arg(clipBars, 0, 'f', 1);

	const QString title = summary.found
		? QStringLiteral("⟲ %1%2").arg(summary.name, muted ? QStringLiteral(" (Muted)") : QString())
		: QStringLiteral("⚠ %1").arg(summary.name.isEmpty() ? tr("Missing State") : summary.name);

	const QFontMetrics fm(f);
	const int barTxtW = fm.horizontalAdvance(barTxt) + 8;
	p.setPen(muted ? QColor(QStringLiteral("#CBD5E1")) : QColor(QStringLiteral("#F8FAFC")));
	if (w > barTxtW + 24)
	{
		const QString elided = fm.elidedText(title, Qt::ElideRight, w - barTxtW - 8);
		p.drawText(QRect(5, 0, w - barTxtW - 6, headerH), Qt::AlignVCenter | Qt::AlignLeft, elided);
		p.setPen(QColor(248, 250, 252, 200));
		p.drawText(QRect(w - barTxtW - 2, 0, barTxtW, headerH), Qt::AlignVCenter | Qt::AlignRight, barTxt);
	}
	else
	{
		const QString elided = fm.elidedText(title, Qt::ElideRight, std::max(4, w - 6));
		p.drawText(QRect(4, 0, std::max(4, w - 6), headerH), Qt::AlignVCenter | Qt::AlignLeft, elided);
	}

	// Active-loop lane preview bars inside clip body
	const int bodyY = headerH + 2;
	const int bodyH = std::max(0, h - bodyY - 2);
	if (bodyH >= 4 && !summary.activeLanes.empty())
	{
		const int laneCount = static_cast<int>(std::min<size_t>(summary.activeLanes.size(), 4));
		const int gap = 1;
		const int laneH = std::max(2, (bodyH - gap * (laneCount - 1)) / laneCount);
		const int beatsPerBar = (Engine::audioEngine() && Engine::audioEngine()->loopDeck())
			? Engine::audioEngine()->loopDeck()->beatsPerBar()
			: 4;
		const double clipBeats = std::max(0.25, clipBars * static_cast<double>(beatsPerBar));

		for (int i = 0; i < laneCount; ++i)
		{
			const auto& lane = summary.activeLanes[static_cast<size_t>(i)];
			const int y = bodyY + i * (laneH + gap);
			QColor laneCol = (lane.kind == LoopKind::Audio)
				? QColor(QStringLiteral("#10B981"))
				: QColor(QStringLiteral("#A78BFA"));
			if (muted)
			{
				laneCol = QColor(QStringLiteral("#475569"));
			}
			else
			{
				laneCol.setAlpha(185);
			}
			p.fillRect(QRect(3, y, std::max(2, w - 6), laneH), laneCol);

			// Cycle repeat boundary notches inside the lane (honoring left-trim/knife-split startTimeOffset)
			const double loopBeats = std::max(0.25, lane.lengthBeats);
			if (loopBeats < clipBeats && w > 24)
			{
				const double offTicks = m_loopStateClip
					? static_cast<double>(-m_loopStateClip->startTimeOffset().getTicks())
					: 0.0;
				const double offBeats = (offTicks / static_cast<double>(tpb)) * static_cast<double>(beatsPerBar);
				const double rem = std::fmod(std::fmod(offBeats, loopBeats) + loopBeats, loopBeats);
				const double firstTickBeat = (rem > 1e-4) ? (loopBeats - rem) : loopBeats;
				p.setPen(QColor(15, 23, 42, 180));
				for (double b = firstTickBeat; b < clipBeats - 0.01; b += loopBeats)
				{
					const int tx = 3 + static_cast<int>(std::llround((b / clipBeats) * static_cast<double>(w - 6)));
					p.drawLine(tx, y, tx, y + laneH);
				}
			}
		}
	}
	else if (bodyH >= 8 && !summary.found)
	{
		QFont smallF = font();
		smallF.setPixelSize(9);
		p.setFont(smallF);
		p.setPen(QColor(QStringLiteral("#FBBF24")));
		p.drawText(QRect(5, bodyY, std::max(4, w - 10), bodyH), Qt::AlignVCenter | Qt::AlignLeft, tr("Unlinked"));
	}

	// Subtle bar grid ticks across clip body
	if (clipBars > 1.01 && w > 28)
	{
		p.setPen(QColor(255, 255, 255, 32));
		for (int b = 1; b < static_cast<int>(std::ceil(clipBars)); ++b)
		{
			const int bx = static_cast<int>(std::llround((static_cast<double>(b) / clipBars) * static_cast<double>(w)));
			p.drawLine(bx, headerH, bx, h - 1);
		}
	}

	// Crisp border (bright cyan when selected)
	p.setPen(QPen(selected ? QColor(QStringLiteral("#38BDF8")) : accent.lighter(125), selected ? 2 : 1));
	p.setBrush(Qt::NoBrush);
	p.drawRect(QRect(0, 0, w - 1, h - 1));

	painter.drawPixmap(0, 0, m_paintPixmap);
	paintHoverHandles(painter);
}

} // namespace lmms::gui
