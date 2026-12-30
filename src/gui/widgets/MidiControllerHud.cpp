/*
 * MidiControllerHud.cpp - Collapsible right-side Tabbed MIDI Controller HUD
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

#include "MidiControllerHud.h"

#include "Instrument.h"
#include "InstrumentTrack.h"
#include "MidiPort.h"
#include "MidiRouter.h"

#include <QComboBox>
#include <QDateTime>
#include <QFrame>
#include <QHBoxLayout>
#include <QHideEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QTabBar>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace lmms::gui
{

// ── Touch/mouse-draggable 2x4 Live Control Grid ──────────────────────────────

class MidiControlGridWidget : public QWidget
{
	Q_OBJECT
public:
	explicit MidiControlGridWidget(QWidget* parent = nullptr)
		: QWidget(parent)
	{
		setMinimumHeight(238);
		setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
		setMouseTracking(false);
		setCursor(Qt::PointingHandCursor);
	}

	void setSnapshots(const QVector<MidiControlSnapshot>& snaps)
	{
		m_snaps = snaps;
		update();
	}

signals:
	void controlDragged(int cc, float norm);

protected:
	QRect cellRect(int index) const
	{
		constexpr int kCols = 2;
		constexpr int kRows = 4;
		constexpr int kGap = 6;
		const int cellW = std::max(80, (width() - kGap * (kCols - 1)) / kCols);
		const int cellH = std::max(48, (height() - kGap * (kRows - 1)) / kRows);
		const int row = index / kCols;
		const int col = index % kCols;
		return QRect(col * (cellW + kGap), row * (cellH + kGap), cellW, cellH);
	}

	void handlePointerAt(const QPoint& pos, bool isPress)
	{
		if (isPress)
		{
			m_dragIndex = -1;
			for (int i = 0; i < m_snaps.size() && i < 8; ++i)
			{
				if (m_snaps[i].bound && cellRect(i).contains(pos))
				{
					m_dragIndex = i;
					break;
				}
			}
		}
		if (m_dragIndex < 0 || m_dragIndex >= m_snaps.size())
		{
			return;
		}
		const QRect r = cellRect(m_dragIndex);
		const int barX0 = r.left() + 8;
		const int barW = std::max(16, r.width() - 16);
		const float norm = std::clamp(
			static_cast<float>(pos.x() - barX0) / static_cast<float>(barW),
			0.0f, 1.0f);
		emit controlDragged(m_snaps[m_dragIndex].cc, norm);
	}

	void mousePressEvent(QMouseEvent* event) override
	{
		if (event->button() == Qt::LeftButton)
		{
			handlePointerAt(event->pos(), true);
			event->accept();
			return;
		}
		QWidget::mousePressEvent(event);
	}

	void mouseMoveEvent(QMouseEvent* event) override
	{
		if ((event->buttons() & Qt::LeftButton) && m_dragIndex >= 0)
		{
			handlePointerAt(event->pos(), false);
			event->accept();
			return;
		}
		QWidget::mouseMoveEvent(event);
	}

	void mouseReleaseEvent(QMouseEvent* event) override
	{
		m_dragIndex = -1;
		QWidget::mouseReleaseEvent(event);
	}

	void paintEvent(QPaintEvent*) override
	{
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing, true);

		const int n = std::min(8, static_cast<int>(m_snaps.size()));
		if (n <= 0)
		{
			p.setPen(QColor(0x64, 0x74, 0x8B));
			p.drawText(rect(), Qt::AlignCenter, QObject::tr("No active instrument track"));
			return;
		}

		QFont ccFont = font();
		ccFont.setPixelSize(9);
		ccFont.setBold(true);

		QFont lblFont = font();
		lblFont.setPixelSize(10);
		lblFont.setBold(true);

		for (int i = 0; i < n; ++i)
		{
			const auto& s = m_snaps[i];
			const QRect r = cellRect(i);

			const QColor bg = s.bound ? QColor(0x0F, 0x17, 0x2A) : QColor(0x0C, 0x11, 0x1E);
			const QColor border = s.hasPickupGhost
				? QColor(0xF5, 0x9E, 0x0B)
				: (s.bound ? QColor(0x1E, 0x29, 0x3B) : QColor(0x16, 0x1E, 0x2E));

			p.setPen(QPen(border, 1.0));
			p.setBrush(bg);
			p.drawRoundedRect(r.adjusted(0, 0, -1, -1), 5, 5);

			// Top row: CC number + percentage
			p.setFont(ccFont);
			p.setPen(s.bound ? QColor(0x38, 0xBD, 0xF8) : QColor(0x47, 0x55, 0x69));
			p.drawText(QRect(r.left() + 8, r.top() + 5, 44, 13),
				Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("CC %1").arg(s.cc));

			if (s.bound)
			{
				p.setPen(QColor(0x94, 0xA3, 0xB8));
				p.drawText(QRect(r.right() - 38, r.top() + 5, 30, 13),
					Qt::AlignRight | Qt::AlignVCenter,
					QStringLiteral("%1%").arg(qRound(s.valueNorm * 100.0f)));
			}

			// Middle row: parameter name
			p.setFont(lblFont);
			p.setPen(s.bound ? QColor(0xF1, 0xF5, 0xF9) : QColor(0x47, 0x55, 0x69));
			const QFontMetrics fm(lblFont);
			const QString elided = fm.elidedText(s.label, Qt::ElideRight, r.width() - 16);
			p.drawText(QRect(r.left() + 8, r.top() + 19, r.width() - 16, 16),
				Qt::AlignLeft | Qt::AlignVCenter, elided);

			// Bottom row: horizontal value bar + optional amber Pickup ghost marker
			const QRect barRect(r.left() + 8, r.bottom() - 13, r.width() - 16, 6);
			p.setPen(Qt::NoPen);
			p.setBrush(QColor(0x08, 0x0C, 0x16));
			p.drawRoundedRect(barRect, 3, 3);

			if (s.bound && s.valueNorm > 0.001f)
			{
				const int fillW = std::max(4, static_cast<int>(std::round(barRect.width() * s.valueNorm)));
				p.setBrush(QColor(0x38, 0xBD, 0xF8));
				p.drawRoundedRect(QRect(barRect.left(), barRect.top(), fillW, barRect.height()), 3, 3);
			}

			if (s.hasPickupGhost)
			{
				const int gx = barRect.left() + static_cast<int>(std::round(barRect.width() * s.pickupGhostNorm));
				p.setBrush(QColor(0xF5, 0x9E, 0x0B));
				p.drawRoundedRect(QRect(gx - 2, barRect.top() - 3, 4, barRect.height() + 6), 1, 1);
			}
		}
	}

private:
	QVector<MidiControlSnapshot> m_snaps;
	int m_dragIndex = -1;
};

// ── Compact 4x2 DrumRack / Pad Activity Readout ──────────────────────────────

class MidiPadActivityWidget : public QWidget
{
public:
	explicit MidiPadActivityWidget(QWidget* parent = nullptr)
		: QWidget(parent)
	{
		setFixedHeight(86);
		setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
	}

	void setActivePadNote(int note, bool fresh)
	{
		m_activePad = fresh ? (note >= 36 && note < 44 ? note - 36 : -1) : -1;
		update();
	}

protected:
	void paintEvent(QPaintEvent*) override
	{
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing, true);

		QFont hdrFont = font();
		hdrFont.setPixelSize(9);
		hdrFont.setBold(true);
		p.setFont(hdrFont);
		p.setPen(QColor(0x64, 0x74, 0x8B));
		p.drawText(QRect(0, 0, width(), 14), Qt::AlignLeft | Qt::AlignVCenter,
			QObject::tr("PAD ACTIVITY (CH 10)"));

		static const char* kLabels[8] = {"KICK", "SNARE", "CLAP", "CHH", "OHH", "TOM", "RIM", "PERC"};
		constexpr int kCols = 4;
		constexpr int kGap = 5;
		const int pw = std::max(40, (width() - kGap * (kCols - 1)) / kCols);
		const int ph = 30;
		const int topY = 18;

		for (int i = 0; i < 8; ++i)
		{
			const int r = i / kCols;
			const int c = i % kCols;
			const QRect box(c * (pw + kGap), topY + r * (ph + kGap), pw, ph);
			const bool lit = (i == m_activePad);

			p.setBrush(lit ? QColor(0x58, 0x1C, 0x87) : QColor(0x0F, 0x17, 0x2A));
			p.setPen(QPen(lit ? QColor(0xC0, 0x84, 0xFC) : QColor(0x1E, 0x29, 0x3B), 1.0));
			p.drawRoundedRect(box.adjusted(0, 0, -1, -1), 4, 4);

			p.setPen(lit ? QColor(0xFA, 0xF5, 0xFF) : QColor(0x64, 0x74, 0x8B));
			p.drawText(box, Qt::AlignCenter, QLatin1String(kLabels[i]));
		}
	}

private:
	int m_activePad = -1;
};

// ── Docked Right-Side Tabbed MidiControllerHud ───────────────────────────────

MidiControllerHud::MidiControllerHud(QWidget* parent)
	: QFrame(parent)
{
	setObjectName(QStringLiteral("midiHudPanel"));
	setFixedWidth(276);
	setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);

	setStyleSheet(QStringLiteral(
		"QFrame#midiHudPanel { background: #0B1020; border-left: 1px solid #1E293B; color: #E2E8F0; }"
		"QLabel { color: #E2E8F0; background: transparent; }"
		"QPushButton { background: #0F172A; color: #CBD5E1; border: 1px solid #334155;"
		"  border-radius: 4px; padding: 2px 7px; font-size: 10px; font-weight: 600; }"
		"QPushButton:hover { background: #1E293B; border-color: #38BDF8; color: #F8FAFC; }"
		"QPushButton:checked { background: #0C4A6E; border-color: #38BDF8; color: #F0F9FF; }"
		"QComboBox { background: #0F172A; color: #E2E8F0; border: 1px solid #334155;"
		"  border-radius: 4px; padding: 2px 6px; font-size: 10px; }"
		"QComboBox:hover { border-color: #38BDF8; }"
		"QComboBox::drop-down { border: none; width: 16px; }"
		"QTabBar { background: transparent; }"
		"QTabBar::tab { background: #0F172A; color: #94A3B8; border: 1px solid #1E293B;"
		"  border-radius: 5px; padding: 4px 8px; margin-right: 4px; font-size: 10px; font-weight: 700; }"
		"QTabBar::tab:selected { background: #121E36; color: #F1F5F9; border: 1px solid #38BDF8; }"
		"QTabBar::tab:hover:!selected { background: #162238; color: #CBD5E1; }"
	));

	auto* root = new QVBoxLayout(this);
	root->setContentsMargins(10, 8, 10, 8);
	root->setSpacing(8);

	// ── 1. Dock Header ───────────────────────────────────────────────────────
	auto* headerRow = new QHBoxLayout();
	headerRow->setSpacing(5);

	auto* titleLbl = new QLabel(tr("MIDI HUD"), this);
	titleLbl->setStyleSheet(QStringLiteral("font-size: 10px; font-weight: 700; color: #94A3B8; letter-spacing: 0.5px;"));
	headerRow->addWidget(titleLbl);
	headerRow->addStretch(1);

	m_pickupBtn = new QPushButton(tr("Pickup"), this);
	m_pickupBtn->setCheckable(true);
	m_pickupBtn->setFixedHeight(22);
	m_pickupBtn->setToolTip(tr("Knob Pickup Mode (Soft Takeover) — prevents parameter jumps when switching tracks"));
	connect(m_pickupBtn, &QPushButton::toggled, this, [](bool on) {
		if (auto* r = MidiRouter::instance()) { r->setPickupModeEnabled(on); }
	});
	headerRow->addWidget(m_pickupBtn);

	m_clockOutBtn = new QPushButton(tr("Clk"), this);
	m_clockOutBtn->setCheckable(true);
	m_clockOutBtn->setFixedHeight(22);
	m_clockOutBtn->setToolTip(tr("Send 24 PPQN MIDI Clock + Start/Stop to external hardware"));
	connect(m_clockOutBtn, &QPushButton::toggled, this, [](bool on) {
		if (auto* r = MidiRouter::instance()) { r->setMidiClockOutEnabled(on); }
	});
	headerRow->addWidget(m_clockOutBtn);

	m_collapseBtn = new QPushButton(QStringLiteral("›"), this);
	m_collapseBtn->setFixedSize(22, 22);
	m_collapseBtn->setToolTip(tr("Collapse MIDI HUD side panel (Ctrl+Shift+M)"));
	connect(m_collapseBtn, &QPushButton::clicked, this, [this]() { setExpanded(false); });
	headerRow->addWidget(m_collapseBtn);

	root->addLayout(headerRow);

	// ── 2. Device Tabs (one tab per connected MIDI controller) ───────────────
	m_deviceTabs = new QTabBar(this);
	m_deviceTabs->setExpanding(true);
	m_deviceTabs->setUsesScrollButtons(true);
	m_deviceTabs->setElideMode(Qt::ElideRight);
	m_deviceTabs->setDrawBase(false);
	connect(m_deviceTabs, &QTabBar::currentChanged, this, [this](int) {
		syncControlsForCurrentTab();
	});
	root->addWidget(m_deviceTabs);

	// ── 3. Telemetry + Routing + Channel Pin Row ─────────────────────────────
	auto* metaRow = new QHBoxLayout();
	metaRow->setSpacing(5);

	m_activityBadge = new QLabel(tr("Idle"), this);
	m_activityBadge->setAlignment(Qt::AlignCenter);
	m_activityBadge->setFixedHeight(22);
	m_activityBadge->setMinimumWidth(72);
	m_activityBadge->setStyleSheet(QStringLiteral(
		"background: #0F172A; color: #64748B; border: 1px solid #1E293B;"
		"border-radius: 4px; padding: 0 6px; font-family: monospace; font-size: 10px; font-weight: 700;"));
	metaRow->addWidget(m_activityBadge);

	m_routingCombo = new QComboBox(this);
	m_routingCombo->setFixedHeight(22);
	m_routingCombo->addItem(tr("Auto"), static_cast<int>(MidiDeviceTargetMode::Auto));
	m_routingCombo->addItem(tr("Focus"), static_cast<int>(MidiDeviceTargetMode::FollowFocus));
	m_routingCombo->addItem(tr("Drums"), static_cast<int>(MidiDeviceTargetMode::DrumRack));
	m_routingCombo->setToolTip(tr("Device routing mode (Auto / Follow Focus / Pin to DrumRack)"));
	connect(m_routingCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx) {
		const QString key = selectedDeviceKey();
		if (key.isEmpty() || idx < 0) { return; }
		if (auto* r = MidiRouter::instance())
		{
			r->setDeviceTargetMode(key, static_cast<MidiDeviceTargetMode>(m_routingCombo->itemData(idx).toInt()));
			refreshNow();
		}
	});
	metaRow->addWidget(m_routingCombo, 1);

	m_channelPinCombo = new QComboBox(this);
	m_channelPinCombo->setFixedHeight(22);
	m_channelPinCombo->addItem(tr("Ch: All"), 0);
	for (int ch = 1; ch <= 16; ++ch)
	{
		m_channelPinCombo->addItem(tr("Ch: %1").arg(ch), ch);
	}
	m_channelPinCombo->setToolTip(tr("Pin this track to a dedicated MIDI channel (Rule 1), or All to follow focus (Rule 2)"));
	connect(m_channelPinCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx) {
		if (idx < 0) { return; }
		if (auto* trk = resolveDisplayTrack())
		{
			if (auto* mp = trk->midiPort())
			{
				mp->setInputChannel(m_channelPinCombo->itemData(idx).toInt());
			}
		}
	});
	metaRow->addWidget(m_channelPinCombo, 1);

	root->addLayout(metaRow);

	// ── 4. Focused Track Card (◀ [Song/Pattern] Name ▶) ─────────────────────
	m_trackCard = new QFrame(this);
	m_trackCard->setObjectName(QStringLiteral("midiHudTrackCard"));
	m_trackCard->setFixedHeight(48);
	m_trackCard->setStyleSheet(QStringLiteral(
		"QFrame#midiHudTrackCard { background: #0F172A; border: 1px solid #1E293B; border-radius: 6px; }"));

	auto* cardRow = new QHBoxLayout(m_trackCard);
	cardRow->setContentsMargins(0, 4, 8, 4);
	cardRow->setSpacing(6);

	m_focusStripe = new QWidget(m_trackCard);
	m_focusStripe->setFixedWidth(3);
	m_focusStripe->setStyleSheet(QStringLiteral("background: #10B981; border-radius: 1px;"));
	cardRow->addWidget(m_focusStripe);

	m_trackPrevBtn = new QPushButton(QStringLiteral("◀"), m_trackCard);
	m_trackPrevBtn->setFixedSize(24, 26);
	m_trackPrevBtn->setToolTip(tr("Previous Instrument Track (Song -> Pattern) [CC 14 / 110]"));
	connect(m_trackPrevBtn, &QPushButton::clicked, this, [this]() {
		if (auto* r = MidiRouter::instance())
		{
			r->stepFocusedTrack(-1);
			refreshNow();
		}
	});
	cardRow->addWidget(m_trackPrevBtn);

	auto* trackTextCol = new QVBoxLayout();
	trackTextCol->setContentsMargins(0, 0, 0, 0);
	trackTextCol->setSpacing(2);

	m_containerBadge = new QLabel(tr("Song"), m_trackCard);
	m_containerBadge->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
	m_containerBadge->setStyleSheet(QStringLiteral(
		"background: #172554; color: #93C5FD; border: 1px solid #1D4ED8;"
		"border-radius: 3px; padding: 0 5px; font-size: 9px; font-weight: 700;"));
	trackTextCol->addWidget(m_containerBadge);

	m_trackLabel = new QLabel(tr("No track"), m_trackCard);
	m_trackLabel->setStyleSheet(QStringLiteral("font-size: 12px; font-weight: 700; color: #F8FAFC;"));
	trackTextCol->addWidget(m_trackLabel);

	cardRow->addLayout(trackTextCol, 1);

	m_trackNextBtn = new QPushButton(QStringLiteral("▶"), m_trackCard);
	m_trackNextBtn->setFixedSize(24, 26);
	m_trackNextBtn->setToolTip(tr("Next Instrument Track (Song -> Pattern) [CC 15 / 111]"));
	connect(m_trackNextBtn, &QPushButton::clicked, this, [this]() {
		if (auto* r = MidiRouter::instance())
		{
			r->stepFocusedTrack(+1);
			refreshNow();
		}
	});
	cardRow->addWidget(m_trackNextBtn);

	root->addWidget(m_trackCard);

	// ── 5. Preset Switcher Section (auto-hidden when empty) ──────────────────
	m_presetSection = new QWidget(this);
	auto* presetCol = new QVBoxLayout(m_presetSection);
	presetCol->setContentsMargins(0, 0, 0, 0);
	presetCol->setSpacing(4);

	m_presetHeaderLabel = new QLabel(tr("PRESET (PGM)"), m_presetSection);
	m_presetHeaderLabel->setStyleSheet(QStringLiteral("font-size: 9px; font-weight: 700; color: #64748B;"));
	presetCol->addWidget(m_presetHeaderLabel);

	auto* presetRow = new QHBoxLayout();
	presetRow->setContentsMargins(0, 0, 0, 0);
	presetRow->setSpacing(4);

	m_presetPrevBtn = new QPushButton(QStringLiteral("−"), m_presetSection);
	m_presetPrevBtn->setFixedSize(24, 24);
	m_presetPrevBtn->setToolTip(tr("Previous Preset (MIDI PGM −)"));
	connect(m_presetPrevBtn, &QPushButton::clicked, this, [this]() {
		if (auto* r = MidiRouter::instance())
		{
			if (auto* trk = resolveDisplayTrack())
			{
				r->stepPreset(trk, -1);
				refreshNow();
			}
		}
	});
	presetRow->addWidget(m_presetPrevBtn);

	m_presetCombo = new QComboBox(m_presetSection);
	m_presetCombo->setFixedHeight(24);
	m_presetCombo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
	m_presetCombo->setMinimumContentsLength(12);
	connect(m_presetCombo, QOverload<int>::of(&QComboBox::activated), this, [this](int idx) {
		if (idx < 0) { return; }
		if (auto* r = MidiRouter::instance())
		{
			if (auto* trk = resolveDisplayTrack())
			{
				r->loadPresetByProgram(trk, idx);
				refreshNow();
			}
		}
	});
	presetRow->addWidget(m_presetCombo, 1);

	m_presetNextBtn = new QPushButton(QStringLiteral("+"), m_presetSection);
	m_presetNextBtn->setFixedSize(24, 24);
	m_presetNextBtn->setToolTip(tr("Next Preset (MIDI PGM +)"));
	connect(m_presetNextBtn, &QPushButton::clicked, this, [this]() {
		if (auto* r = MidiRouter::instance())
		{
			if (auto* trk = resolveDisplayTrack())
			{
				r->stepPreset(trk, +1);
				refreshNow();
			}
		}
	});
	presetRow->addWidget(m_presetNextBtn);

	presetCol->addLayout(presetRow);
	root->addWidget(m_presetSection);

	// ── 6. 2x4 Touch-Draggable Live Controls Grid ────────────────────────────
	auto* ctrlHdr = new QLabel(tr("LIVE CONTROLS (DRAG OR TURN KNOBS)"), this);
	ctrlHdr->setStyleSheet(QStringLiteral("font-size: 9px; font-weight: 700; color: #64748B;"));
	root->addWidget(ctrlHdr);

	m_controlGrid = new MidiControlGridWidget(this);
	connect(m_controlGrid, &MidiControlGridWidget::controlDragged, this, [this](int cc, float norm) {
		if (auto* r = MidiRouter::instance())
		{
			if (auto* trk = resolveDisplayTrack())
			{
				if (r->setStandardControlValueNorm(trk, cc, norm))
				{
					m_controlGrid->setSnapshots(r->standardControlSnapshots(trk));
				}
			}
		}
	});
	root->addWidget(m_controlGrid);

	// ── 7. Contextual Pickup Hint Banner / Compact Pad Activity ──────────────
	m_pickupHintBox = new QFrame(this);
	m_pickupHintBox->setObjectName(QStringLiteral("midiHudPickupHint"));
	m_pickupHintBox->setStyleSheet(QStringLiteral(
		"QFrame#midiHudPickupHint { background: #18140E; border: 1px solid #784A0F; border-radius: 5px; }"));
	auto* hintLay = new QVBoxLayout(m_pickupHintBox);
	hintLay->setContentsMargins(8, 5, 8, 5);
	hintLay->setSpacing(1);
	m_pickupHintTitle = new QLabel(this);
	m_pickupHintTitle->setStyleSheet(QStringLiteral("font-size: 9px; font-weight: 700; color: #FBBF24;"));
	auto* hintSub = new QLabel(tr("Turn knob past amber bar to catch"), m_pickupHintBox);
	hintSub->setStyleSheet(QStringLiteral("font-size: 9px; color: #B4966E;"));
	hintLay->addWidget(m_pickupHintTitle);
	hintLay->addWidget(hintSub);
	m_pickupHintBox->setVisible(false);
	root->addWidget(m_pickupHintBox);

	m_padActivity = new MidiPadActivityWidget(this);
	m_padActivity->setVisible(false);
	root->addWidget(m_padActivity);

	root->addStretch(1);

	// ── 8. Footer (MIDI Panic + MIDI Settings…) ──────────────────────────────
	auto* footerLine = new QFrame(this);
	footerLine->setFrameShape(QFrame::HLine);
	footerLine->setStyleSheet(QStringLiteral("background: #1E293B; max-height: 1px; border: none;"));
	root->addWidget(footerLine);

	auto* footerRow = new QHBoxLayout();
	footerRow->setSpacing(6);

	m_panicBtn = new QPushButton(tr("MIDI Panic"), this);
	m_panicBtn->setFixedHeight(26);
	m_panicBtn->setStyleSheet(QStringLiteral(
		"QPushButton { background: #2D1018; color: #FCA5A5; border: 1px solid #991B1B; border-radius: 4px; font-size: 10px; font-weight: 700; }"
		"QPushButton:hover { background: #451522; border-color: #EF4444; color: #FEE2E2; }"));
	connect(m_panicBtn, &QPushButton::clicked, this, []() {
		if (auto* r = MidiRouter::instance()) { r->panicAllNotes(); }
	});
	footerRow->addWidget(m_panicBtn);

	m_settingsBtn = new QPushButton(tr("MIDI Settings…"), this);
	m_settingsBtn->setFixedHeight(26);
	connect(m_settingsBtn, &QPushButton::clicked, this, &MidiControllerHud::midiSettingsRequested);
	footerRow->addWidget(m_settingsBtn, 1);

	root->addLayout(footerRow);

	// ── Live signals & visibility-aware 15 Hz timer ──────────────────────────
	if (auto* r = MidiRouter::instance())
	{
		connect(r, &MidiRouter::focusedTrackChanged, this, [this](InstrumentTrack*) {
			if (isVisible()) { refreshNow(); }
		});
		connect(r, &MidiRouter::presetChanged, this, [this](InstrumentTrack*, const QString&, int, int) {
			if (isVisible()) { refreshNow(); }
		});
		connect(r, &MidiRouter::devicesChanged, this, [this]() {
			if (isVisible()) { refreshNow(); }
		});
		connect(r, &MidiRouter::settingsChanged, this, [this]() {
			if (isVisible()) { refreshNow(); }
		});
	}

	m_refreshTimer = new QTimer(this);
	m_refreshTimer->setInterval(66); // ~15 Hz only while expanded/visible
	connect(m_refreshTimer, &QTimer::timeout, this, &MidiControllerHud::refreshNow);

	// Start collapsed (0 px) until toggled open via MIDI pill, Mixer bar, or Ctrl+Shift+M
	setVisible(false);
}

void MidiControllerHud::setExpanded(bool expanded)
{
	if (m_expanded == expanded) { return; }
	m_expanded = expanded;
	setVisible(m_expanded);
	if (m_expanded)
	{
		refreshNow();
	}
	emit expandedChanged(m_expanded);
}

void MidiControllerHud::toggleExpanded()
{
	setExpanded(!m_expanded);
}

int MidiControllerHud::deviceTabCount() const
{
	return m_deviceTabs ? m_deviceTabs->count() : 0;
}

void MidiControllerHud::selectDeviceTab(int index)
{
	if (m_deviceTabs && index >= 0 && index < m_deviceTabs->count())
	{
		m_deviceTabs->setCurrentIndex(index);
		syncControlsForCurrentTab();
	}
}

QString MidiControllerHud::selectedDeviceKey() const
{
	const int idx = m_deviceTabs ? m_deviceTabs->currentIndex() : -1;
	if (idx >= 0 && idx < m_tabEntries.size())
	{
		return m_tabEntries[idx].key;
	}
	return {};
}

void MidiControllerHud::showEvent(QShowEvent* event)
{
	QFrame::showEvent(event);
	const bool wasExpanded = m_expanded;
	m_expanded = true;
	refreshNow();
	if (m_refreshTimer && !m_refreshTimer->isActive())
	{
		m_refreshTimer->start();
	}
	if (!wasExpanded)
	{
		emit expandedChanged(true);
	}
}

void MidiControllerHud::hideEvent(QHideEvent* event)
{
	if (m_refreshTimer && m_refreshTimer->isActive())
	{
		m_refreshTimer->stop();
	}
	QFrame::hideEvent(event);
}

void MidiControllerHud::rebuildDeviceTabs()
{
	auto* router = MidiRouter::instance();
	QVector<DeviceTabEntry> next;
	if (router)
	{
		const auto devs = router->devices();
		for (const auto& d : devs)
		{
			if (!d.isInternal && d.connected)
			{
				DeviceTabEntry e;
				e.key = d.key;
				e.label = d.displayName.trimmed();
				if (e.label.length() > 16)
				{
					e.label = e.label.left(15) + QStringLiteral("…");
				}
				e.isHardware = true;
				e.isLikelyPad = d.isLikelyPad;
				next.push_back(e);
			}
		}
	}
	if (next.isEmpty())
	{
		DeviceTabEntry fallback;
		fallback.key = QString();
		fallback.label = tr("Focused Track");
		fallback.isHardware = false;
		fallback.isLikelyPad = false;
		next.push_back(fallback);
	}

	bool same = (next.size() == m_tabEntries.size());
	for (int i = 0; same && i < next.size(); ++i)
	{
		if (next[i].key != m_tabEntries[i].key || next[i].label != m_tabEntries[i].label)
		{
			same = false;
		}
	}
	if (same) { return; }

	const QString prevKey = selectedDeviceKey();
	m_tabEntries = next;

	const QSignalBlocker block(m_deviceTabs);
	while (m_deviceTabs->count() > 0)
	{
		m_deviceTabs->removeTab(0);
	}
	int restoreIdx = 0;
	for (int i = 0; i < m_tabEntries.size(); ++i)
	{
		const QString prefix = m_tabEntries[i].isHardware ? QStringLiteral("● ") : QString();
		m_deviceTabs->addTab(prefix + m_tabEntries[i].label);
		if (!prevKey.isEmpty() && m_tabEntries[i].key == prevKey)
		{
			restoreIdx = i;
		}
	}
	m_deviceTabs->setCurrentIndex(restoreIdx);
}

bool MidiControllerHud::isCurrentTabPinnedToDrumRack() const
{
	auto* router = MidiRouter::instance();
	if (!router) { return false; }

	const int idx = m_deviceTabs ? m_deviceTabs->currentIndex() : -1;
	if (idx >= 0 && idx < m_tabEntries.size() && m_tabEntries[idx].isHardware)
	{
		const auto mode = router->deviceTargetMode(m_tabEntries[idx].key);
		if (mode == MidiDeviceTargetMode::DrumRack
			|| (mode == MidiDeviceTargetMode::Auto && m_tabEntries[idx].isLikelyPad))
		{
			return router->findDrumRackTrack() != nullptr;
		}
	}
	return false;
}

InstrumentTrack* MidiControllerHud::resolveDisplayTrack() const
{
	auto* router = MidiRouter::instance();
	if (!router) { return nullptr; }

	if (isCurrentTabPinnedToDrumRack())
	{
		if (auto* dr = router->findDrumRackTrack())
		{
			return dr;
		}
	}

	InstrumentTrack* trk = router->focusedTrack();
	if (!trk)
	{
		trk = router->ensureFallbackFocusedTrack();
	}
	return trk;
}

void MidiControllerHud::rebuildPresetCombo(InstrumentTrack* track)
{
	const QSignalBlocker block(m_presetCombo);
	m_presetCombo->clear();

	auto* router = MidiRouter::instance();
	if (!router || !track)
	{
		m_presetSection->setVisible(false);
		return;
	}

	const auto presets = router->availablePresetsForTrack(track);
	if (presets.isEmpty())
	{
		m_presetSection->setVisible(false);
		return;
	}

	m_presetSection->setVisible(true);
	for (const auto& p : presets)
	{
		m_presetCombo->addItem(p.name);
	}
	const int curIdx = router->currentPresetIndex(track);
	if (curIdx >= 0 && curIdx < presets.size())
	{
		m_presetCombo->setCurrentIndex(curIdx);
		m_presetHeaderLabel->setText(tr("PRESET (PGM %1 / %2)")
			.arg(curIdx + 1, 2, 10, QLatin1Char('0'))
			.arg(presets.size(), 2, 10, QLatin1Char('0')));
	}
	else
	{
		m_presetHeaderLabel->setText(tr("PRESET (%1 .xpf)").arg(presets.size()));
	}
}

void MidiControllerHud::syncControlsForCurrentTab()
{
	auto* router = MidiRouter::instance();
	if (!router) { return; }

	// Sync device routing combo
	const int tabIdx = m_deviceTabs ? m_deviceTabs->currentIndex() : -1;
	const bool hasHw = (tabIdx >= 0 && tabIdx < m_tabEntries.size() && m_tabEntries[tabIdx].isHardware);
	{
		const QSignalBlocker b(m_routingCombo);
		m_routingCombo->setEnabled(hasHw);
		if (hasHw)
		{
			const auto mode = router->deviceTargetMode(m_tabEntries[tabIdx].key);
			const int ci = m_routingCombo->findData(static_cast<int>(mode));
			if (ci >= 0) { m_routingCombo->setCurrentIndex(ci); }
		}
		else
		{
			m_routingCombo->setCurrentIndex(0);
		}
	}

	const bool pinnedToDrums = isCurrentTabPinnedToDrumRack();
	m_trackPrevBtn->setEnabled(!pinnedToDrums);
	m_trackNextBtn->setEnabled(!pinnedToDrums);
	m_trackPrevBtn->setToolTip(pinnedToDrums
		? tr("Pinned to DrumRack — switch Routing to Focus to step tracks")
		: tr("Previous Instrument Track (Song -> Pattern) [CC 14 / 110]"));
	m_trackNextBtn->setToolTip(pinnedToDrums
		? tr("Pinned to DrumRack — switch Routing to Focus to step tracks")
		: tr("Next Instrument Track (Song -> Pattern) [CC 15 / 111]"));

	InstrumentTrack* trk = resolveDisplayTrack();
	const QString pluginId = (trk && trk->instrument() && trk->instrument()->descriptor())
		? QString::fromLatin1(trk->instrument()->descriptor()->name)
		: QString();
	if (trk != m_lastTrack || pluginId != m_lastPluginId)
	{
		m_lastTrack = trk;
		m_lastPluginId = pluginId;
		rebuildPresetCombo(trk);
	}
	else if (trk && m_presetSection->isVisible())
	{
		const int curIdx = router->currentPresetIndex(trk);
		if (curIdx >= 0 && curIdx < m_presetCombo->count() && m_presetCombo->currentIndex() != curIdx)
		{
			const QSignalBlocker b(m_presetCombo);
			m_presetCombo->setCurrentIndex(curIdx);
			m_presetHeaderLabel->setText(tr("PRESET (PGM %1 / %2)")
				.arg(curIdx + 1, 2, 10, QLatin1Char('0'))
				.arg(m_presetCombo->count(), 2, 10, QLatin1Char('0')));
		}
	}

	// Sync channel pin combo
	{
		const QSignalBlocker b(m_channelPinCombo);
		if (trk && trk->midiPort())
		{
			m_channelPinCombo->setEnabled(true);
			const int ch = trk->midiPort()->inputChannel();
			const int ci = m_channelPinCombo->findData(ch);
			if (ci >= 0) { m_channelPinCombo->setCurrentIndex(ci); }
		}
		else
		{
			m_channelPinCombo->setEnabled(false);
			m_channelPinCombo->setCurrentIndex(0);
		}
	}

	// Sync track card + 2x4 grid + contextual Pickup / Pad readout
	if (trk)
	{
		const QString container = router->trackContainerLabel(trk);
		const bool isPattern = (container == QStringLiteral("Pattern"));
		m_containerBadge->setText(container);
		m_containerBadge->setStyleSheet(isPattern
			? QStringLiteral("background: #3B0764; color: #E9D5FF; border: 1px solid #9333EA; border-radius: 3px; padding: 0 5px; font-size: 9px; font-weight: 700;")
			: QStringLiteral("background: #172554; color: #93C5FD; border: 1px solid #1D4ED8; border-radius: 3px; padding: 0 5px; font-size: 9px; font-weight: 700;"));
		m_focusStripe->setStyleSheet(isPattern
			? QStringLiteral("background: #A855F7; border-radius: 1px;")
			: QStringLiteral("background: #10B981; border-radius: 1px;"));
		m_trackLabel->setText(trk->name());

		const auto snaps = router->standardControlSnapshots(trk);
		m_controlGrid->setSnapshots(snaps);

		QStringList pickupCcs;
		for (const auto& s : snaps)
		{
			if (s.hasPickupGhost)
			{
				pickupCcs << QStringLiteral("CC %1").arg(s.cc);
			}
		}
		const bool isPadView = (hasHw && m_tabEntries[tabIdx].isLikelyPad)
			|| (trk->instrument() && trk->instrument()->descriptor()
				&& QString::fromLatin1(trk->instrument()->descriptor()->name) == QStringLiteral("drumrack"));

		if (!pickupCcs.isEmpty())
		{
			m_pickupHintTitle->setText(tr("● Pickup Active (%1)").arg(pickupCcs.join(QStringLiteral(", "))));
			m_pickupHintBox->setVisible(true);
			m_padActivity->setVisible(false);
		}
		else if (isPadView)
		{
			m_pickupHintBox->setVisible(false);
			m_padActivity->setVisible(true);
		}
		else
		{
			m_pickupHintBox->setVisible(false);
			m_padActivity->setVisible(false);
		}
	}
	else
	{
		m_containerBadge->setText(QStringLiteral("—"));
		m_trackLabel->setText(QObject::tr("No instrument track"));
		m_controlGrid->setSnapshots({});
		m_pickupHintBox->setVisible(false);
		m_padActivity->setVisible(false);
	}
}

void MidiControllerHud::refreshNow()
{
	auto* router = MidiRouter::instance();
	if (!router) { return; }

	{
		const QSignalBlocker b1(m_pickupBtn);
		m_pickupBtn->setChecked(router->isPickupModeEnabled());
		const QSignalBlocker b2(m_clockOutBtn);
		m_clockOutBtn->setChecked(router->isMidiClockOutEnabled());
	}

	rebuildDeviceTabs();

	const auto act = router->activitySnapshot();
	const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
	const bool fresh = (act.sequence > 0 && (nowMs - act.timestampMs) <= 1500);
	if (fresh)
	{
		m_activityBadge->setText(QStringLiteral("● ") + MidiRouter::formatMidiEventBadge(act));
		const bool isPadCh = (act.channel == 9);
		m_activityBadge->setStyleSheet(isPadCh
			? QStringLiteral("background: #1E1033; color: #D8B4FE; border: 1px solid #9333EA; border-radius: 4px; padding: 0 6px; font-family: monospace; font-size: 10px; font-weight: 700;")
			: QStringLiteral("background: #0F2922; color: #34D399; border: 1px solid #10B981; border-radius: 4px; padding: 0 6px; font-family: monospace; font-size: 10px; font-weight: 700;"));
		if (act.type == MidiNoteOn && act.data2 > 0)
		{
			m_padActivity->setActivePadNote(act.data1, true);
		}
	}
	else
	{
		m_activityBadge->setText(tr("Idle"));
		m_activityBadge->setStyleSheet(QStringLiteral(
			"background: #0F172A; color: #64748B; border: 1px solid #1E293B;"
			"border-radius: 4px; padding: 0 6px; font-family: monospace; font-size: 10px; font-weight: 700;"));
		m_padActivity->setActivePadNote(-1, false);
	}

	syncControlsForCurrentTab();
}

} // namespace lmms::gui

#include "MidiControllerHud.moc"
