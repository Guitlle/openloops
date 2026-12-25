/*
 * TonnetzDialog.cpp - Interactive Visual Tonnetz Explorer, Live Ambient Player & </> Composer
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

#include "TonnetzDialog.h"

#include <algorithm>
#include <cmath>
#include <deque>
#include <map>

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHideEvent>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QShowEvent>
#include <QSlider>
#include <QSpinBox>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include "Engine.h"
#include "InstrumentTrack.h"
#include "InteractionModeManager.h"
#include "MidiClip.h"
#include "MidiEvent.h"
#include "MidiFx.h"
#include "PatternStore.h"
#include "PatternTrack.h"
#include "Song.h"
#include "StudioHelp.h"
#include "TimePos.h"
#include "Track.h"

namespace lmms::gui
{

namespace
{

const char* pitchClassName(int pc)
{
	static constexpr const char* kNames[12] = {
		"C", "Db", "D", "Eb", "E", "F", "Gb", "G", "Ab", "A", "Bb", "B"
	};
	return kNames[((pc % 12) + 12) % 12];
}

int nearestMidiForPc(int targetPc, int refMidi)
{
	int best = refMidi;
	int bestDist = 999;
	const int baseOct = std::max(0, (refMidi / 12) - 1);
	for (int o = baseOct; o <= baseOct + 2; ++o)
	{
		const int cand = o * 12 + targetPc;
		if (cand < 12 || cand > 115) { continue; }
		const int d = std::abs(cand - refMidi);
		if (d < bestDist)
		{
			bestDist = d;
			best = cand;
		}
	}
	return best;
}

bool pointInTriangle(const QPointF& p, const QPointF& a, const QPointF& b, const QPointF& c)
{
	auto sign = [](const QPointF& p1, const QPointF& p2, const QPointF& p3) {
		return (p1.x() - p3.x()) * (p2.y() - p3.y()) - (p2.x() - p3.x()) * (p1.y() - p3.y());
	};
	const qreal d1 = sign(p, a, b);
	const qreal d2 = sign(p, b, c);
	const qreal d3 = sign(p, c, a);
	const bool hasNeg = (d1 < 0) || (d2 < 0) || (d3 < 0);
	const bool hasPos = (d1 > 0) || (d2 > 0) || (d3 > 0);
	return !(hasNeg && hasPos);
}

void applyOpPc(QChar op, int& rootPc, bool& isMinor)
{
	switch (op.unicode())
	{
		case 'P': isMinor = !isMinor; break;
		case 'R': rootPc = (rootPc + (isMinor ? 3 : 9)) % 12; isMinor = !isMinor; break;
		case 'L': rootPc = (rootPc + (isMinor ? 8 : 4)) % 12; isMinor = !isMinor; break;
		default: break;
	}
}

} // namespace

// ============================================================================
// TonnetzLatticeWidget
// ============================================================================

TonnetzLatticeWidget::TonnetzLatticeWidget(QWidget* parent)
	: QWidget(parent)
{
	setMinimumSize(560, 310);
	setMouseTracking(true);
	setCursor(Qt::PointingHandCursor);
}

int TonnetzLatticeWidget::pitchClassAt(int col, int row)
{
	return (((col * 7 + row * 4) % 12) + 12) % 12;
}

int TonnetzLatticeWidget::rootPitchClass(const TonnetzTriad& t)
{
	// Upward triangle (c,r): { (c,r), (c+1,r), (c,r+1) } = Major triad rooted at (c,r)
	// Downward triangle (c,r): { (c,r+1), (c+1,r), (c+1,r+1) } = Minor triad rooted at (c,r+1)
	return t.isMinor ? pitchClassAt(t.col, t.row + 1) : pitchClassAt(t.col, t.row);
}

QString TonnetzLatticeWidget::chordLabel(const TonnetzTriad& t)
{
	const QString r = QLatin1String(pitchClassName(rootPitchClass(t)));
	return t.isMinor ? (r + QLatin1Char('m')) : r;
}

std::array<TonnetzTriad, 3> TonnetzLatticeWidget::adjacentTriads(const TonnetzTriad& t)
{
	if (!t.isMinor)
	{
		// Upward Major (c, r):
		// P -> Downward Minor (c, r-1)
		// L -> Downward Minor (c, r)
		// R -> Downward Minor (c-1, r)
		return {{
			{ t.col,     t.row - 1, true }, // P
			{ t.col,     t.row,     true }, // L
			{ t.col - 1, t.row,     true }  // R
		}};
	}
	// Downward Minor (c, r):
	// P -> Upward Major (c, r+1)
	// L -> Upward Major (c, r)
	// R -> Upward Major (c+1, r)
	return {{
		{ t.col,     t.row + 1, false }, // P
		{ t.col,     t.row,     false }, // L
		{ t.col + 1, t.row,     false }  // R
	}};
}

QString TonnetzLatticeWidget::shortestOpBetween(const TonnetzTriad& from, const TonnetzTriad& to)
{
	const int srcR = rootPitchClass(from);
	const bool srcM = from.isMinor;
	const int dstR = rootPitchClass(to);
	const bool dstM = to.isMinor;

	if (srcR == dstR && srcM == dstM) { return QStringLiteral("."); }

	// BFS over the 24-triad Neo-Riemannian group using P, L, R (guaranteed <= 4 ops!)
	struct State { int r; bool m; QString path; };
	auto keyOf = [](int r, bool m) { return r * 2 + (m ? 1 : 0); };

	std::array<bool, 24> visited{};
	std::deque<State> q;
	visited[static_cast<size_t>(keyOf(srcR, srcM))] = true;
	q.push_back({srcR, srcM, QString()});

	static constexpr QChar kOps[3] = { QLatin1Char('L'), QLatin1Char('R'), QLatin1Char('P') };
	while (!q.empty())
	{
		const State cur = q.front();
		q.pop_front();
		for (const QChar op : kOps)
		{
			int nr = cur.r;
			bool nm = cur.m;
			applyOpPc(op, nr, nm);
			const QString np = cur.path + op;
			if (nr == dstR && nm == dstM)
			{
				// Pretty shortcuts for famous 3-op moves
				if (np == QLatin1String("RLP") || np == QLatin1String("PLR")) { return QStringLiteral("N"); }
				if (np == QLatin1String("LPR") || np == QLatin1String("RPL")) { return QStringLiteral("S"); }
				if (np == QLatin1String("LPL") || np == QLatin1String("PLP")) { return QStringLiteral("X"); }
				return np;
			}
			const int k = keyOf(nr, nm);
			if (!visited[static_cast<size_t>(k)] && np.size() < 4)
			{
				visited[static_cast<size_t>(k)] = true;
				q.push_back({nr, nm, np});
			}
		}
	}
	return QStringLiteral("H");
}

void TonnetzLatticeWidget::setActiveTriad(const TonnetzTriad& t, bool active)
{
	m_activeTriad = t;
	m_hasActive = active;
	update();
}

void TonnetzLatticeWidget::setWalkPath(const std::vector<TonnetzStep>& path)
{
	m_path = path;
	update();
}

QPointF TonnetzLatticeWidget::latticePoint(int col, int row) const
{
	const qreal marginX = 36.0;
	const qreal marginY = 30.0;
	const qreal availW = std::max<qreal>(120.0, width() - 2.0 * marginX);
	const qreal availH = std::max<qreal>(100.0, height() - 2.0 * marginY);

	const qreal numCols = static_cast<qreal>(kColMax - kColMin) + 0.5 * static_cast<qreal>(kRowMax - kRowMin);
	const qreal numRows = static_cast<qreal>(kRowMax - kRowMin);
	const qreal stepX = std::min(availW / numCols, (availH / numRows) / 0.8660254);
	const qreal stepY = stepX * 0.8660254;

	const qreal cx = width() * 0.5;
	const qreal cy = height() * 0.5;

	// Skewed equilateral grid: +col moves right, +row moves up-right
	const qreal x = cx + (static_cast<qreal>(col) + 0.5 * static_cast<qreal>(row)) * stepX;
	const qreal y = cy - static_cast<qreal>(row) * stepY;
	return QPointF(x, y);
}

std::array<QPointF, 3> TonnetzLatticeWidget::triangleVertices(const TonnetzTriad& t) const
{
	if (!t.isMinor)
	{
		return {{
			latticePoint(t.col, t.row),
			latticePoint(t.col + 1, t.row),
			latticePoint(t.col, t.row + 1)
		}};
	}
	return {{
		latticePoint(t.col, t.row + 1),
		latticePoint(t.col + 1, t.row),
		latticePoint(t.col + 1, t.row + 1)
	}};
}

QPointF TonnetzLatticeWidget::triangleCenter(const TonnetzTriad& t) const
{
	const auto v = triangleVertices(t);
	return QPointF((v[0].x() + v[1].x() + v[2].x()) / 3.0, (v[0].y() + v[1].y() + v[2].y()) / 3.0);
}

bool TonnetzLatticeWidget::hitTest(const QPointF& pos, TonnetzTriad& outTriad) const
{
	for (int r = kRowMin; r < kRowMax; ++r)
	{
		for (int c = kColMin; c < kColMax; ++c)
		{
			for (int minor = 0; minor < 2; ++minor)
			{
				const TonnetzTriad cand{c, r, minor == 1};
				const auto v = triangleVertices(cand);
				if (pointInTriangle(pos, v[0], v[1], v[2]))
				{
					outTriad = cand;
					return true;
				}
			}
		}
	}
	return false;
}

void TonnetzLatticeWidget::paintEvent(QPaintEvent*)
{
	QPainter p(this);
	p.setRenderHint(QPainter::Antialiasing, true);

	// Deep studio backdrop
	const QRectF bg = rect().adjusted(1, 1, -1, -1);
	p.setPen(QPen(QColor(52, 62, 80), 1.5));
	p.setBrush(QColor(15, 19, 27));
	p.drawRoundedRect(bg, 10, 10);

	// Subtle legend in top corners
	QFont legendFont = font();
	legendFont.setPointSize(8);
	p.setFont(legendFont);
	p.setPen(QColor(232, 180, 92, 190));
	p.drawText(QRectF(14, 8, 220, 18), Qt::AlignLeft | Qt::AlignVCenter, tr("▲ Major   •   Click or Drag to Glide"));
	p.setPen(QColor(92, 196, 232, 190));
	p.drawText(QRectF(width() - 234, 8, 220, 18), Qt::AlignRight | Qt::AlignVCenter, tr("▼ Minor   •   5ths ↔   3rds ↗↖"));

	// Draw triangles
	QFont triFont = font();
	triFont.setPointSize(9);
	triFont.setBold(true);

	for (int r = kRowMin; r < kRowMax; ++r)
	{
		for (int c = kColMin; c < kColMax; ++c)
		{
			for (int minor = 0; minor < 2; ++minor)
			{
				const TonnetzTriad t{c, r, minor == 1};
				const auto v = triangleVertices(t);
				QPolygonF poly;
				poly << v[0] << v[1] << v[2];

				const bool isActive = m_hasActive && (t == m_activeTriad);
				const bool isHover = m_hasHover && (t == m_hoverTriad);
				bool inPath = false;
				for (const auto& st : m_path)
				{
					if (st.triad == t) { inPath = true; break; }
				}

				QColor fill = t.isMinor ? QColor(24, 42, 62, 165) : QColor(52, 40, 26, 165);
				QColor border = QColor(56, 68, 88, 170);
				if (inPath)
				{
					fill = t.isMinor ? QColor(34, 78, 112, 210) : QColor(98, 72, 34, 210);
					border = t.isMinor ? QColor(90, 190, 238, 210) : QColor(238, 184, 88, 210);
				}
				if (isHover && !isActive)
				{
					fill = fill.lighter(135);
					border = QColor(180, 210, 240, 210);
				}
				if (isActive)
				{
					fill = QColor(42, 196, 148, 225);
					border = QColor(220, 255, 242, 255);
				}

				p.setPen(QPen(border, isActive ? 2.2 : 1.0));
				p.setBrush(fill);
				p.drawPolygon(poly);

				// Chord label at centroid
				const QPointF ctr = triangleCenter(t);
				p.setFont(triFont);
				p.setPen(isActive ? QColor(10, 22, 18) : (t.isMinor ? QColor(156, 214, 242, 220) : QColor(246, 206, 134, 220)));
				p.drawText(QRectF(ctr.x() - 22, ctr.y() - 10, 44, 20), Qt::AlignCenter, chordLabel(t));
			}
		}
	}

	// Draw glowing walk path ribbon connecting consecutive steps
	if (m_path.size() >= 2)
	{
		for (size_t i = 1; i < m_path.size(); ++i)
		{
			const QPointF p0 = triangleCenter(m_path[i - 1].triad);
			const QPointF p1 = triangleCenter(m_path[i].triad);
			p.setPen(QPen(QColor(86, 232, 184, 70), 6.0, Qt::SolidLine, Qt::RoundCap));
			p.drawLine(p0, p1);
			p.setPen(QPen(QColor(112, 245, 200, 225), 2.2, Qt::SolidLine, Qt::RoundCap));
			p.drawLine(p0, p1);
		}
	}

	// Draw step index badges on path triangles
	QFont badgeFont = font();
	badgeFont.setPointSize(7);
	badgeFont.setBold(true);
	p.setFont(badgeFont);
	for (size_t i = 0; i < m_path.size(); ++i)
	{
		const QPointF ctr = triangleCenter(m_path[i].triad);
		const QPointF bpos(ctr.x() + 14.0, ctr.y() - 11.0);
		p.setPen(QPen(QColor(16, 24, 34), 1.2));
		p.setBrush(i == 0 ? QColor(248, 196, 78) : QColor(78, 228, 178));
		p.drawEllipse(bpos, 8.0, 8.0);
		p.setPen(QColor(12, 18, 24));
		p.drawText(QRectF(bpos.x() - 8, bpos.y() - 8, 16, 16), Qt::AlignCenter, QString::number(i + 1));
	}

	// Draw pitch-class nodes at every lattice vertex
	QFont nodeFont = font();
	nodeFont.setPointSize(8);
	nodeFont.setBold(true);
	p.setFont(nodeFont);

	std::array<QPointF, 3> activeVerts{};
	if (m_hasActive) { activeVerts = triangleVertices(m_activeTriad); }

	for (int r = kRowMin; r <= kRowMax; ++r)
	{
		for (int c = kColMin; c <= kColMax; ++c)
		{
			const QPointF pt = latticePoint(c, r);
			bool lit = false;
			if (m_hasActive)
			{
				for (const auto& av : activeVerts)
				{
					if (QLineF(pt, av).length() < 1.5) { lit = true; break; }
				}
			}

			p.setPen(QPen(lit ? QColor(235, 255, 246) : QColor(88, 102, 128), lit ? 2.0 : 1.2));
			p.setBrush(lit ? QColor(42, 212, 158) : QColor(24, 30, 42));
			const qreal rad = lit ? 12.5 : 10.5;
			p.drawEllipse(pt, rad, rad);

			p.setPen(lit ? QColor(8, 18, 14) : QColor(196, 210, 232));
			p.drawText(QRectF(pt.x() - 13, pt.y() - 9, 26, 18), Qt::AlignCenter, QLatin1String(pitchClassName(pitchClassAt(c, r))));
		}
	}
}

void TonnetzLatticeWidget::mousePressEvent(QMouseEvent* event)
{
	if (event->button() != Qt::LeftButton && event->button() != Qt::RightButton) { return; }
	TonnetzTriad hit;
	if (hitTest(event->position(), hit))
	{
		m_mouseDown = (event->button() == Qt::LeftButton);
		setActiveTriad(hit, true);
		if (event->button() == Qt::RightButton)
		{
			emit triadTensionPressed(hit);
		}
		else
		{
			emit triadPressed(hit);
		}
	}
}

void TonnetzLatticeWidget::mouseMoveEvent(QMouseEvent* event)
{
	TonnetzTriad hit;
	if (hitTest(event->position(), hit))
	{
		const bool changedHover = (!m_hasHover || hit != m_hoverTriad);
		m_hoverTriad = hit;
		m_hasHover = true;
		if (m_mouseDown && (!m_hasActive || hit != m_activeTriad))
		{
			setActiveTriad(hit, true);
			emit triadGlided(hit);
		}
		else if (changedHover)
		{
			update();
		}
	}
	else if (m_hasHover)
	{
		m_hasHover = false;
		update();
	}
}

void TonnetzLatticeWidget::mouseReleaseEvent(QMouseEvent* event)
{
	if (event->button() == Qt::LeftButton && m_mouseDown)
	{
		m_mouseDown = false;
		emit triadReleased();
	}
}

void TonnetzLatticeWidget::leaveEvent(QEvent*)
{
	if (m_hasHover)
	{
		m_hasHover = false;
		update();
	}
}

// ============================================================================
// TonnetzDialog
// ============================================================================

TonnetzDialog::TonnetzDialog(QWidget* parent)
	: QDialog(parent)
{
	setWindowTitle(tr("Tonnetz Explorer — Live Ambient & </> Harmony"));
	resize(740, 560);

	auto* root = new QVBoxLayout(this);
	root->setSpacing(8);

	// Row 1: Target Track + Target Pattern + Help ?
	auto* topRow = new QHBoxLayout();
	topRow->setSpacing(6);

	m_trackCombo = new QComboBox(this);
	m_trackCombo->setToolTip(tr("Instrument track to play live (also feeds LoopDeck's Live MIDI Strip!) and receive </> patterns"));
	topRow->addWidget(new QLabel(tr("Track:"), this));
	topRow->addWidget(m_trackCombo, 2);

	m_patternCombo = new QComboBox(this);
	m_patternCombo->setToolTip(tr("Target Pattern in Pattern Editor (when a Pattern track is selected)"));
	topRow->addWidget(new QLabel(tr("Pattern:"), this));
	topRow->addWidget(m_patternCombo, 1);

	auto* helpBtn = StudioHelp::makeHelpButton(QStringLiteral("live-coding#tonnetz"),
		tr("Open Tonnetz Neo-Riemannian Harmony guide"), this);
	topRow->addWidget(helpBtn);
	root->addLayout(topRow);

	// Row 2: Live Ambient Performance Controls
	auto* liveRow = new QHBoxLayout();
	liveRow->setSpacing(8);

	m_latchCheck = new QCheckBox(tr("Latch / Drone"), this);
	m_latchCheck->setChecked(true);
	m_latchCheck->setToolTip(tr("Keep the chord ringing when you release the mouse — click adjacent triangles for smooth legato morphing"));
	liveRow->addWidget(m_latchCheck);

	m_recordWalkCheck = new QCheckBox(tr("Record Walk"), this);
	m_recordWalkCheck->setChecked(true);
	m_recordWalkCheck->setToolTip(tr("Append each clicked or auto-walked triangle into the tz(...) path below"));
	liveRow->addWidget(m_recordWalkCheck);

	m_ambientBtn = new QPushButton(tr("▶ Ambient Walk"), this);
	m_ambientBtn->setCheckable(true);
	m_ambientBtn->setToolTip(tr("Continuously glide across adjacent Tonnetz triangles in sync with BPM (captures live into LoopDeck MIDI Strip!)"));
	m_ambientBtn->setStyleSheet(QStringLiteral(
		"QPushButton { background: #1e3a5f; color: #e2f2ff; border: 1px solid #38649c; border-radius: 5px; padding: 4px 10px; font-weight: 600; }"
		"QPushButton:checked { background: #1c6b52; border-color: #46e0ad; color: #ffffff; }"));
	liveRow->addWidget(m_ambientBtn);

	m_rateCombo = new QComboBox(this);
	m_rateCombo->addItem(tr("1/2 Bar"), 0.5);
	m_rateCombo->addItem(tr("1 Bar"), 1.0);
	m_rateCombo->addItem(tr("2 Bars"), 2.0);
	m_rateCombo->addItem(tr("4 Bars"), 4.0);
	m_rateCombo->setCurrentIndex(1);
	m_rateCombo->setToolTip(tr("How often Ambient Walk glides to the next Tonnetz triangle"));
	liveRow->addWidget(m_rateCombo);

	liveRow->addWidget(new QLabel(tr("Gravity:"), this));
	m_gravitySlider = new QSlider(Qt::Horizontal, this);
	m_gravitySlider->setRange(0, 100);
	m_gravitySlider->setValue(55);
	m_gravitySlider->setFixedWidth(84);
	m_gravitySlider->setToolTip(tr("Higher Gravity keeps Ambient Walk closer to your Home chord; lower lets it wander freely"));
	liveRow->addWidget(m_gravitySlider);

	m_stopBtn = new QPushButton(tr("■ Stop Notes"), this);
	m_stopBtn->setToolTip(tr("Release all currently ringing Tonnetz notes and stop Ambient Walk"));
	liveRow->addWidget(m_stopBtn);
	root->addLayout(liveRow);

	// Centerpiece: Interactive Tonnetz Lattice
	m_lattice = new TonnetzLatticeWidget(this);
	root->addWidget(m_lattice, 1);

	m_nowPlayingLabel = new QLabel(tr("Click or drag across triangles to play live (notes feed the Live MIDI Strip automatically)."), this);
	m_nowPlayingLabel->setStyleSheet(QStringLiteral("color: #8fa6c4; font-size: 11px;"));
	root->addWidget(m_nowPlayingLabel);

	// Row 3: Chord Flavor (1-7 hotkeys), Voicing, Arpeggio Mode & Custom @{...} Template
	auto* modeRow = new QHBoxLayout();
	modeRow->setSpacing(6);

	modeRow->addWidget(new QLabel(tr("Flavor:"), this));
	m_flavorCombo = new QComboBox(this);
	m_flavorCombo->addItem(tr("1: Triad"), 0);
	m_flavorCombo->addItem(tr("2: 7th"), 1);
	m_flavorCombo->addItem(tr("3: Dom7"), 2);
	m_flavorCombo->addItem(tr("4: 9th"), 3);
	m_flavorCombo->addItem(tr("5: Sus4"), 4);
	m_flavorCombo->addItem(tr("6: m7b5"), 5);
	m_flavorCombo->addItem(tr("7: Dim7"), 6);
	m_flavorCombo->setCurrentIndex(1);
	m_flavorCombo->setToolTip(tr("Chord flavor applied to clicked triangles (press keys 1-7 to switch live; right-click any triangle for instant Dim7 tension)"));
	modeRow->addWidget(m_flavorCombo);

	modeRow->addWidget(new QLabel(tr("Oct:"), this));
	m_octaveSpin = new QSpinBox(this);
	m_octaveSpin->setRange(1, 5);
	m_octaveSpin->setValue(2);
	m_octaveSpin->setFixedWidth(48);
	modeRow->addWidget(m_octaveSpin);

	modeRow->addWidget(new QLabel(tr("Mode:"), this));
	m_modeCombo = new QComboBox(this);
	m_modeCombo->addItem(tr("Chord (Pad)"), QString());
	m_modeCombo->addItem(tr("@root (Bass)"), QStringLiteral("@root"));
	m_modeCombo->addItem(tr("@mid (Middle)"), QStringLiteral("@mid"));
	m_modeCombo->addItem(tr("@top (Melody)"), QStringLiteral("@top"));
	m_modeCombo->addItem(tr("@arp (Up)"), QStringLiteral("@arp"));
	m_modeCombo->addItem(tr("@arpd (Down)"), QStringLiteral("@arpd"));
	m_modeCombo->addItem(tr("@arpud (Wave)"), QStringLiteral("@arpud"));
	m_modeCombo->addItem(tr("@arp8 (Cascade)"), QStringLiteral("@arp8"));
	m_modeCombo->addItem(tr("Custom @{...}"), QStringLiteral("@custom"));
	modeRow->addWidget(m_modeCombo);

	m_customArpEdit = new QLineEdit(QStringLiteral("0 2 1 3 0 2 1 2"), this);
	m_customArpEdit->setPlaceholderText(tr("e.g. 0 2 1 2 or (0,2) ~ 3 [1 4]"));
	m_customArpEdit->setToolTip(tr("Custom chord-tone template for @{...} mode (0,1,2,3,-1, ~, [...], (0,2))"));
	m_customArpEdit->setEnabled(false);
	modeRow->addWidget(m_customArpEdit, 1);

	modeRow->addWidget(new QLabel(tr("Bars:"), this));
	m_barsCombo = new QComboBox(this);
	m_barsCombo->addItem(tr("Auto"), 0);
	m_barsCombo->addItem(tr("/1"), 1);
	m_barsCombo->addItem(tr("/2"), 2);
	m_barsCombo->addItem(tr("/4"), 4);
	m_barsCombo->addItem(tr("/8"), 8);
	m_barsCombo->setFixedWidth(64);
	modeRow->addWidget(m_barsCombo);
	root->addLayout(modeRow);

	// Row 4: Generated tz(...) Live-Code Bar + Path Actions
	auto* codeRow = new QHBoxLayout();
	codeRow->setSpacing(6);

	m_patternPreview = new QLineEdit(this);
	m_patternPreview->setReadOnly(false);
	m_patternPreview->setStyleSheet(QStringLiteral(
		"QLineEdit { background: #101622; color: #7ce8ff; border: 1px solid #2b3c58; border-radius: 5px; "
		"padding: 5px 8px; font-family: monospace; font-size: 12px; }"));
	codeRow->addWidget(m_patternPreview, 1);

	m_undoBtn = new QPushButton(tr("Undo"), this);
	m_homeBtn = new QPushButton(tr("+ Home"), this);
	m_randBtn = new QPushButton(tr("+ ?"), this);
	m_clearBtn = new QPushButton(tr("Clear"), this);
	m_copyBtn = new QPushButton(tr("Copy"), this);
	m_applyBtn = new QPushButton(tr("Apply to </>"), this);
	m_applyBtn->setStyleSheet(QStringLiteral(
		"QPushButton { background: #1f6f54; color: #ffffff; border: 1px solid #3cd49f; border-radius: 5px; padding: 5px 12px; font-weight: 600; }"
		"QPushButton:hover { background: #268666; }"));

	codeRow->addWidget(m_undoBtn);
	codeRow->addWidget(m_homeBtn);
	codeRow->addWidget(m_randBtn);
	codeRow->addWidget(m_clearBtn);
	codeRow->addWidget(m_copyBtn);
	codeRow->addWidget(m_applyBtn);
	root->addLayout(codeRow);

	// Timers for Ambient Walk & Live Arpeggio Mode
	m_ambientTimer = new QTimer(this);
	connect(m_ambientTimer, &QTimer::timeout, this, &TonnetzDialog::onAmbientStepTick);
	m_arpTimer = new QTimer(this);
	connect(m_arpTimer, &QTimer::timeout, this, &TonnetzDialog::onArpStepTick);

	// Connections
	connect(m_lattice, &TonnetzLatticeWidget::triadPressed, this, &TonnetzDialog::onTriadPressed);
	connect(m_lattice, &TonnetzLatticeWidget::triadTensionPressed, this, &TonnetzDialog::onTriadTensionPressed);
	connect(m_lattice, &TonnetzLatticeWidget::triadGlided, this, &TonnetzDialog::onTriadGlided);
	connect(m_lattice, &TonnetzLatticeWidget::triadReleased, this, &TonnetzDialog::onTriadReleased);
	connect(m_ambientBtn, &QPushButton::toggled, this, &TonnetzDialog::onAmbientWalkToggled);
	connect(m_rateCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int) { updateWalkTimerInterval(); });
	connect(m_latchCheck, &QCheckBox::toggled, this, &TonnetzDialog::onLatchToggled);
	connect(m_stopBtn, &QPushButton::clicked, this, &TonnetzDialog::onStopNotesClicked);
	connect(m_undoBtn, &QPushButton::clicked, this, &TonnetzDialog::onUndoStepClicked);
	connect(m_homeBtn, &QPushButton::clicked, this, &TonnetzDialog::onHomeClicked);
	connect(m_randBtn, &QPushButton::clicked, this, &TonnetzDialog::onRandomStepClicked);
	connect(m_clearBtn, &QPushButton::clicked, this, &TonnetzDialog::onClearWalkClicked);
	connect(m_copyBtn, &QPushButton::clicked, this, &TonnetzDialog::onCopyTextClicked);
	connect(m_applyBtn, &QPushButton::clicked, this, &TonnetzDialog::onApplyToLoopClicked);

	connect(m_flavorCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, &TonnetzDialog::onFlavorChanged);
	connect(m_modeCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, &TonnetzDialog::onModeChanged);
	connect(m_customArpEdit, &QLineEdit::textChanged, this, [this](const QString&) { updatePatternPreview(); });
	connect(m_barsCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int) { updatePatternPreview(); });

	auto bindContainerLifecycle = [this](TrackContainer* tc) {
		if (!tc) { return; }
		connect(tc, &TrackContainer::trackAdded, this, [this](Track*) { refreshTargets(); });
		connect(tc, &TrackContainer::trackRemoved, this, [this]() {
			if (!selectedTrack())
			{
				if (m_ambientBtn && m_ambientBtn->isChecked()) { m_ambientBtn->setChecked(false); }
				releaseAllActiveNotes();
			}
			refreshTargets();
		});
	};
	if (auto* song = Engine::getSong())
	{
		connect(song, &Song::playbackStateChanged, this, &TonnetzDialog::onSongPlaybackStateChanged);
		connect(song, &Song::projectLoaded, this, [this]() {
			if (m_ambientBtn && m_ambientBtn->isChecked()) { m_ambientBtn->setChecked(false); }
			releaseAllActiveNotes();
			refreshTargets();
		});
		bindContainerLifecycle(song);
	}
	bindContainerLifecycle(Engine::patternStore());

	// Start with an inviting 4-chord classic Tonnetz walk (Fm -> L -> R -> P) ready to preview or clear
	const TonnetzTriad home{-1, 0, true}; // F minor (col=-1, row=0 -> root at (-1,1) = -7+4 = -3 = 9? Let's place Fm cleanly!)
	// Wait: find the exact lattice cell for F minor (rootPc = 5, isMinor = true)
	TonnetzTriad fmCell{0, 0, true};
	for (int r = -1; r <= 1; ++r)
	{
		for (int c = -2; c <= 2; ++c)
		{
			const TonnetzTriad cand{c, r, true};
			if (TonnetzLatticeWidget::rootPitchClass(cand) == 5)
			{
				fmCell = cand;
				break;
			}
		}
	}
	(void)home;
	const auto adj0 = TonnetzLatticeWidget::adjacentTriads(fmCell); // [0]=P, [1]=L, [2]=R
	const auto adj1 = TonnetzLatticeWidget::adjacentTriads(adj0[1]); // from L -> [2]=R
	const auto adj2 = TonnetzLatticeWidget::adjacentTriads(adj1[2]); // from R -> [0]=P
	m_walk = {
		{ fmCell,  QStringLiteral(".") },
		{ adj0[1], QStringLiteral("L") },
		{ adj1[2], QStringLiteral("R") },
		{ adj2[0], QStringLiteral("P") }
	};
	m_lattice->setWalkPath(m_walk);
	updatePatternPreview();
}

TonnetzDialog::~TonnetzDialog()
{
	if (m_ambientTimer) { m_ambientTimer->stop(); }
	releaseAllActiveNotes();
}

void TonnetzDialog::showEvent(QShowEvent* event)
{
	QDialog::showEvent(event);
	refreshTargets();
}

void TonnetzDialog::hideEvent(QHideEvent* event)
{
	if (m_ambientBtn && m_ambientBtn->isChecked()) { m_ambientBtn->setChecked(false); }
	releaseAllActiveNotes();
	QDialog::hideEvent(event);
}

void TonnetzDialog::keyPressEvent(QKeyEvent* event)
{
	// Keys 1-7 switch Chord Flavor live unless focus is inside a text/number editor
	QWidget* fw = focusWidget();
	const bool inTextInput = qobject_cast<QLineEdit*>(fw) != nullptr || qobject_cast<QSpinBox*>(fw) != nullptr;
	if (!inTextInput && event->modifiers() == Qt::NoModifier)
	{
		const int k = event->key();
		if (k >= Qt::Key_1 && k <= Qt::Key_7 && m_flavorCombo)
		{
			const int idx = k - Qt::Key_1;
			if (idx < m_flavorCombo->count())
			{
				m_flavorCombo->setCurrentIndex(idx);
				event->accept();
				return;
			}
		}
	}
	QDialog::keyPressEvent(event);
}

int TonnetzDialog::currentFlavorIndex() const
{
	return m_flavorCombo ? std::clamp(m_flavorCombo->currentData().toInt(), 0, 6) : 1;
}

QString TonnetzDialog::flavorSuffixForStart(int flavorIdx, bool isMinor)
{
	switch (flavorIdx)
	{
		case 0: return QString();                                       // Triad
		case 1: return isMinor ? QStringLiteral("7") : QStringLiteral("maj7"); // 7th (Fm7 / Cmaj7)
		case 2: return QStringLiteral("7");                             // Dom7 (C7 / Fm7)
		case 3: return isMinor ? QStringLiteral("9") : QStringLiteral("maj9"); // 9th
		case 4: return QStringLiteral("sus4");                          // Sus4
		case 5: return QStringLiteral("m7b5");                          // Half-Dim
		case 6: return QStringLiteral("dim7");                          // Dim7
		default: return QString();
	}
}

QString TonnetzDialog::flavorSuffixForStep(int flavorIdx, bool isMinor)
{
	switch (flavorIdx)
	{
		case 0: return QStringLiteral("tri");
		case 1: return isMinor ? QStringLiteral("m7") : QStringLiteral("maj7");
		case 2: return QStringLiteral("7");
		case 3: return QStringLiteral("9");
		case 4: return QStringLiteral("sus4");
		case 5: return QStringLiteral("m7b5");
		case 6: return QStringLiteral("dim7");
		default: return QString();
	}
}

QString TonnetzDialog::flavorDisplayName(int flavorIdx)
{
	switch (flavorIdx)
	{
		case 0: return QString();
		case 1: return QStringLiteral("7");
		case 2: return QStringLiteral("7 (dom)");
		case 3: return QStringLiteral("9");
		case 4: return QStringLiteral("sus4");
		case 5: return QStringLiteral("m7b5");
		case 6: return QStringLiteral("dim7");
		default: return QString();
	}
}

void TonnetzDialog::refreshTargets(InstrumentTrack* selectTrack)
{
	m_trackCombo->blockSignals(true);
	m_patternCombo->blockSignals(true);

	InstrumentTrack* prevTrack = selectTrack ? selectTrack : selectedTrack();
	m_trackCombo->clear();

	auto addTracksFrom = [&](TrackContainer* tc, const QString& prefix) {
		if (!tc) { return; }
		for (Track* t : tc->tracks())
		{
			if (t && t->type() == Track::Type::Instrument)
			{
				auto* it = static_cast<InstrumentTrack*>(t);
				m_trackCombo->addItem(
					QStringLiteral("[%1] %2").arg(prefix, it->name()),
					QVariant::fromValue(reinterpret_cast<quintptr>(it)));
			}
		}
	};

	addTracksFrom(Engine::getSong(), tr("Song"));
	addTracksFrom(Engine::patternStore(), tr("Pattern"));

	int restoreIdx = 0;
	if (prevTrack)
	{
		for (int i = 0; i < m_trackCombo->count(); ++i)
		{
			if (reinterpret_cast<InstrumentTrack*>(m_trackCombo->itemData(i).value<quintptr>()) == prevTrack)
			{
				restoreIdx = i;
				break;
			}
		}
	}
	if (m_trackCombo->count() > 0) { m_trackCombo->setCurrentIndex(restoreIdx); }

	m_patternCombo->clear();
	if (auto* ps = Engine::patternStore())
	{
		const int nPats = std::max(1, ps->numOfPatterns());
		for (int i = 0; i < nPats; ++i)
		{
			m_patternCombo->addItem(tr("Pattern %1").arg(i + 1), i);
		}
		m_patternCombo->setCurrentIndex(std::clamp(ps->currentPattern(), 0, nPats - 1));
	}

	m_trackCombo->blockSignals(false);
	m_patternCombo->blockSignals(false);
}

InstrumentTrack* TonnetzDialog::selectedTrack() const
{
	if (!m_trackCombo || m_trackCombo->currentIndex() < 0) { return nullptr; }
	auto* cand = reinterpret_cast<InstrumentTrack*>(m_trackCombo->currentData().value<quintptr>());
	if (!cand) { return nullptr; }
	// Verify pointer is still alive in Song or PatternStore
	auto contains = [cand](TrackContainer* tc) {
		if (!tc) { return false; }
		for (Track* t : tc->tracks())
		{
			if (t == cand) { return true; }
		}
		return false;
	};
	return (contains(Engine::getSong()) || contains(Engine::patternStore())) ? cand : nullptr;
}

std::vector<int> TonnetzDialog::voiceLeadToTriad(const TonnetzTriad& t, int flavorOverride)
{
	const int rootPc = TonnetzLatticeWidget::rootPitchClass(t);
	const int baseOct = m_octaveSpin ? m_octaveSpin->value() : 2;
	const int flv = (flavorOverride >= 0) ? flavorOverride : currentFlavorIndex();

	const int thirdInt = t.isMinor ? 3 : 4;
	const int sevInt = t.isMinor ? 10 : 11;
	const int thirdPc = (rootPc + thirdInt) % 12;
	const int fifthPc = (rootPc + 7) % 12;

	std::vector<int> pcs;
	switch (flv)
	{
		case 0: pcs = { rootPc, thirdPc, fifthPc }; break;
		case 1: pcs = { rootPc, thirdPc, fifthPc, (rootPc + sevInt) % 12 }; break;
		case 2: pcs = { rootPc, thirdPc, fifthPc, (rootPc + 10) % 12 }; break;
		case 3: pcs = { rootPc, thirdPc, fifthPc, (rootPc + sevInt) % 12, (rootPc + 2) % 12 }; break;
		case 4: pcs = { rootPc, (rootPc + 5) % 12, fifthPc }; break;
		case 5: pcs = { rootPc, (rootPc + 3) % 12, (rootPc + 6) % 12, (rootPc + 10) % 12 }; break;
		case 6: pcs = { rootPc, (rootPc + 3) % 12, (rootPc + 6) % 12, (rootPc + 9) % 12 }; break;
		default: pcs = { rootPc, thirdPc, fifthPc }; break;
	}

	std::vector<int> out;
	if (!m_hasPrevVoiced)
	{
		const int rootMidi = std::clamp((baseOct + 1) * 12 + rootPc, 24, 96);
		switch (flv)
		{
			case 0: out = { rootMidi, rootMidi + thirdInt, rootMidi + 7 }; break;
			case 1: out = { rootMidi, rootMidi + thirdInt, rootMidi + 7, rootMidi + sevInt }; break;
			case 2: out = { rootMidi, rootMidi + thirdInt, rootMidi + 7, rootMidi + 10 }; break;
			case 3: out = { rootMidi, rootMidi + thirdInt, rootMidi + 7, rootMidi + sevInt, rootMidi + 14 }; break;
			case 4: out = { rootMidi, rootMidi + 5, rootMidi + 7 }; break;
			case 5: out = { rootMidi, rootMidi + 3, rootMidi + 6, rootMidi + 10 }; break;
			case 6: out = { rootMidi, rootMidi + 3, rootMidi + 6, rootMidi + 9 }; break;
			default: out = { rootMidi, rootMidi + thirdInt, rootMidi + 7 }; break;
		}
		int sum = 0;
		for (int m : out) { sum += m; }
		m_homeCenter = out.empty() ? 60 : (sum / static_cast<int>(out.size()));
	}
	else
	{
		auto voiceLeadSet = [&](const std::vector<int>& setIn, const std::vector<int>& prev) {
			std::vector<int> sp = setIn;
			std::sort(sp.begin(), sp.end());
			sp.erase(std::unique(sp.begin(), sp.end()), sp.end());
			const int n = static_cast<int>(sp.size());
			const int octStart = std::clamp((m_homeCenter / 12) - 1, 1, 7);
			std::vector<int> best;
			int bestCost = 10000000;
			for (int oct = octStart; oct <= octStart + 2; ++oct)
			{
				for (int rot = 0; rot < n; ++rot)
				{
					std::vector<int> cand;
					cand.reserve(static_cast<size_t>(n));
					int cur = oct * 12 + sp[static_cast<size_t>(rot)];
					if (cur < 12 || cur > 108) { continue; }
					cand.push_back(cur);
					for (int k = 1; k < n; ++k)
					{
						const int pc = sp[static_cast<size_t>((rot + k) % n)];
						int next = ((cur / 12) * 12) + pc;
						if (next <= cur) { next += 12; }
						cand.push_back(next);
						cur = next;
					}
					if (cand.back() > 115) { continue; }

					int moveCost = 0;
					if (!prev.empty())
					{
						if (prev.size() == cand.size())
						{
							for (size_t i = 0; i < cand.size(); ++i)
							{
								moveCost += std::abs(cand[i] - prev[i]);
							}
						}
						else
						{
							int sumA = 0;
							for (int c : cand)
							{
								int d = 999;
								for (int p : prev) { d = std::min(d, std::abs(c - p)); }
								sumA += d;
							}
							int sumB = 0;
							for (int p : prev)
							{
								int d = 999;
								for (int c : cand) { d = std::min(d, std::abs(c - p)); }
								sumB += d;
							}
							moveCost = (sumA + sumB) / 2;
						}
						moveCost += std::abs(cand.back() - prev.back()) * 2;
						moveCost += std::abs(cand.front() - prev.front());
					}
					int sum = 0;
					for (int m : cand) { sum += m; }
					const int drift = std::abs((sum / n) - m_homeCenter);
					const int cost = moveCost * 4 + (drift > 2 ? (drift - 2) * 3 : 0);
					if (cost < bestCost)
					{
						bestCost = cost;
						best = std::move(cand);
					}
				}
			}
			return best.empty() ? prev : best;
		};

		if (flv == 3 && pcs.size() == 5)
		{
			std::vector<int> corePcs(pcs.begin(), pcs.begin() + 4);
			std::vector<int> prevCore = (m_prevVoiced.size() >= 4)
				? std::vector<int>(m_prevVoiced.begin(), m_prevVoiced.begin() + 4)
				: m_prevVoiced;
			out = voiceLeadSet(corePcs, prevCore);
			if (out.size() >= 2)
			{
				const int refTop = m_prevVoiced.empty() ? (out.back() + 2) : m_prevVoiced.back();
				int ninthMidi = nearestMidiForPc(pcs[4], refTop);
				while (ninthMidi <= out[1]) { ninthMidi += 12; }
				if (ninthMidi > out.back() + 7 && ninthMidi - 12 > out[1]) { ninthMidi -= 12; }
				if (std::find(out.begin(), out.end(), ninthMidi) == out.end())
				{
					out.push_back(ninthMidi);
				}
				std::sort(out.begin(), out.end());
			}
		}
		else
		{
			out = voiceLeadSet(pcs, m_prevVoiced);
		}
	}

	m_prevVoiced = out;
	m_hasPrevVoiced = true;
	return out;
}

std::vector<std::vector<int>> TonnetzDialog::buildLiveStepsForMode(
	const TonnetzTriad& t, const std::vector<int>& chordNotes) const
{
	if (chordNotes.empty()) { return {}; }
	const QString modeTag = m_modeCombo ? m_modeCombo->currentData().toString() : QString();
	const int baseOct = m_octaveSpin ? m_octaveSpin->value() : 3;

	if (modeTag.isEmpty())
	{
		// Chord (Pad): single sustained chord
		return { chordNotes };
	}
	if (modeTag == QLatin1String("@root"))
	{
		const int targetRef = std::clamp((baseOct + 1) * 12 + 4, 24, 96);
		return { { nearestMidiForPc(TonnetzLatticeWidget::rootPitchClass(t), targetRef) } };
	}
	if (modeTag == QLatin1String("@mid"))
	{
		return { { chordNotes[std::min<size_t>(1, chordNotes.size() - 1)] } };
	}
	if (modeTag == QLatin1String("@top"))
	{
		return { { chordNotes[std::min<size_t>(2, chordNotes.size() - 1)] } };
	}
	if (modeTag == QLatin1String("@arp"))
	{
		std::vector<std::vector<int>> steps;
		for (int m : chordNotes) { steps.push_back({ m }); }
		return steps;
	}
	if (modeTag == QLatin1String("@arpd"))
	{
		std::vector<std::vector<int>> steps;
		for (auto it = chordNotes.rbegin(); it != chordNotes.rend(); ++it) { steps.push_back({ *it }); }
		return steps;
	}
	if (modeTag == QLatin1String("@arpud"))
	{
		std::vector<int> wave = (chordNotes.size() >= 4)
			? std::vector<int>{ chordNotes[0], chordNotes[1], chordNotes[2], chordNotes[3] }
			: std::vector<int>{ chordNotes[0], chordNotes[1], chordNotes[2], chordNotes[1] };
		std::vector<std::vector<int>> steps;
		for (int m : wave) { steps.push_back({ m }); }
		return steps;
	}
	if (modeTag == QLatin1String("@arp8"))
	{
		const int hi0 = std::min(115, chordNotes[0] + 12);
		const int hi1 = std::min(115, chordNotes[std::min<size_t>(1, chordNotes.size() - 1)] + 12);
		std::vector<int> casc = (chordNotes.size() >= 4)
			? std::vector<int>{ chordNotes[0], chordNotes[1], chordNotes[2], chordNotes[3], hi0, chordNotes[3], chordNotes[2], chordNotes[1] }
			: std::vector<int>{ chordNotes[0], chordNotes[1], chordNotes[2], hi0, hi1, hi0, chordNotes[2], chordNotes[1] };
		std::vector<std::vector<int>> steps;
		for (int m : casc) { steps.push_back({ m }); }
		return steps;
	}
	if (modeTag == QLatin1String("@custom"))
	{
		const QString tmpl = m_customArpEdit ? m_customArpEdit->text().trimmed() : QString();
		auto chordTone = [&](int idx) {
			const int n = static_cast<int>(chordNotes.size());
			int oct = idx / n;
			int rem = idx % n;
			if (rem < 0) { rem += n; --oct; }
			return std::clamp(chordNotes[static_cast<size_t>(rem)] + oct * 12, 12, 115);
		};

		std::vector<std::vector<int>> steps;
		int i = 0;
		const int n = tmpl.size();
		while (i < n)
		{
			const QChar ch = tmpl[i];
			if (ch.isSpace() || ch == QLatin1Char('[') || ch == QLatin1Char(']') || ch == QLatin1Char(','))
			{
				++i;
				continue;
			}
			if (ch == QLatin1Char('~') || ch == QLatin1Char('.'))
			{
				steps.push_back({}); // Rest
				++i;
				continue;
			}
			if (ch == QLatin1Char('('))
			{
				const int closeP = tmpl.indexOf(QLatin1Char(')'), i);
				const QString inner = (closeP > i) ? tmpl.mid(i + 1, closeP - i - 1) : QString();
				std::vector<int> dyad;
				for (const QString& part : inner.split(QLatin1Char(','), Qt::SkipEmptyParts))
				{
					bool ok = false;
					const int idx = part.trimmed().toInt(&ok);
					if (ok) { dyad.push_back(chordTone(idx)); }
				}
				if (!dyad.empty()) { steps.push_back(dyad); }
				i = (closeP > i) ? (closeP + 1) : (i + 1);
				continue;
			}
			if (ch.isDigit() || (ch == QLatin1Char('-') && i + 1 < n && tmpl[i + 1].isDigit()))
			{
				const int start = i;
				if (ch == QLatin1Char('-')) { ++i; }
				while (i < n && tmpl[i].isDigit()) { ++i; }
				bool ok = false;
				const int idx = tmpl.mid(start, i - start).toInt(&ok);
				if (ok) { steps.push_back({ chordTone(idx) }); }
				continue;
			}
			++i;
		}
		if (!steps.empty()) { return steps; }
	}
	return { chordNotes };
}

void TonnetzDialog::ensureExclusiveLivePlay(InstrumentTrack* trk)
{
	if (auto* imm = InteractionModeManager::instance())
	{
		imm->enterMode(
			InteractionMode::TonnetzLive,
			this,
			trk ? tr("Tonnetz Live: %1").arg(trk->name()) : tr("Tonnetz Live"),
			[this]() {
				if (m_ambientBtn && m_ambientBtn->isChecked()) { m_ambientBtn->setChecked(false); }
				releaseAllActiveNotes();
			},
			trk,
			nullptr);
	}

	// Stop Song/Pattern playback so live Tonnetz playing never clashes with pattern playback
	if (auto* song = Engine::getSong(); song && song->isPlaying())
	{
		song->stop();
	}

	// Temporarily bypass any MidiFxType::Pattern device on the target track while auditioning live
	if (m_bypassedTrack && m_bypassedTrack != trk)
	{
		restoreBypassedPatternFx();
	}
	if (trk && trk->midiFxChain() && m_bypassedPatternFxIndices.empty())
	{
		auto* chain = trk->midiFxChain();
		const auto& devs = chain->devices();
		for (size_t i = 0; i < devs.size(); ++i)
		{
			if (devs[i].type == MidiFxType::Pattern && devs[i].enabled)
			{
				m_bypassedTrack = trk;
				m_bypassedPatternFxIndices.push_back(i);
				chain->setDeviceEnabled(i, false);
			}
		}
	}
}

void TonnetzDialog::restoreBypassedPatternFx()
{
	if (m_bypassedTrack && m_bypassedTrack->midiFxChain())
	{
		auto* chain = m_bypassedTrack->midiFxChain();
		const size_t count = chain->devices().size();
		for (size_t idx : m_bypassedPatternFxIndices)
		{
			if (idx < count)
			{
				chain->setDeviceEnabled(idx, true);
			}
		}
	}
	m_bypassedTrack = nullptr;
	m_bypassedPatternFxIndices.clear();
}

void TonnetzDialog::playTriadLive(const TonnetzTriad& triad, int flavorOverride)
{
	InstrumentTrack* trk = selectedTrack();
	if (!trk) { return; }
	ensureExclusiveLivePlay(trk);

	const auto chordNotes = voiceLeadToTriad(triad, flavorOverride);
	const auto steps = buildLiveStepsForMode(triad, chordNotes);

	if (steps.size() <= 1)
	{
		if (m_arpTimer) { m_arpTimer->stop(); }
		m_arpSteps.clear();
		m_arpStepIndex = 0;
		sendLegatoNotes(steps.empty() ? chordNotes : steps[0]);
		return;
	}

	// Tempo-synced live arpeggio playback matching 1 bar per chord (like tz(...)/N)
	m_arpSteps = steps;
	m_arpStepIndex = 0;
	const double bpm = (Engine::getSong() && Engine::getSong()->getTempo() > 20)
		? static_cast<double>(Engine::getSong()->getTempo()) : 120.0;
	const double barMs = (60000.0 / bpm) * 4.0;
	const int stepMs = std::clamp(static_cast<int>(std::lround(barMs / static_cast<double>(m_arpSteps.size()))), 55, 1000);
	if (m_arpTimer)
	{
		m_arpTimer->setInterval(stepMs);
		onArpStepTick();
		m_arpTimer->start();
	}
}

void TonnetzDialog::onArpStepTick()
{
	if (m_arpSteps.empty())
	{
		if (m_arpTimer) { m_arpTimer->stop(); }
		return;
	}
	// Copy by value so track changes or re-entrant callbacks can never invalidate stepNotes
	const std::vector<int> stepNotes = m_arpSteps[m_arpStepIndex % m_arpSteps.size()];
	m_arpStepIndex = (m_arpStepIndex + 1) % m_arpSteps.size();

	// Release previous step notes cleanly before triggering next arp note (even if repeated note!)
	InstrumentTrack* trk = selectedTrack();
	if (!trk)
	{
		releaseAllActiveNotes();
		return;
	}
	if (m_soundingTrack && m_soundingTrack != trk)
	{
		for (int oldKey : m_soundingNotes)
		{
			m_soundingTrack->processInEvent(MidiEvent(MidiNoteOff, 0, oldKey, 0), TimePos(0), 0);
		}
		m_soundingNotes.clear();
		restoreBypassedPatternFx();
		ensureExclusiveLivePlay(trk);
	}
	else
	{
		for (int oldKey : m_soundingNotes)
		{
			trk->processInEvent(MidiEvent(MidiNoteOff, 0, oldKey, 0), TimePos(0), 0);
		}
		m_soundingNotes.clear();
	}
	m_soundingTrack = trk;
	for (int k : stepNotes)
	{
		trk->processInEvent(MidiEvent(MidiNoteOn, 0, k, 96), TimePos(0), 0);
		m_soundingNotes.push_back(k);
	}
}

void TonnetzDialog::onSongPlaybackStateChanged()
{
	if (auto* song = Engine::getSong(); song && song->isPlaying())
	{
		// User started DAW playback -> stop live Tonnetz so only the pattern/song plays!
		if (m_ambientBtn && m_ambientBtn->isChecked()) { m_ambientBtn->setChecked(false); }
		releaseAllActiveNotes();
	}
}

void TonnetzDialog::sendLegatoNotes(const std::vector<int>& newNotes)
{
	InstrumentTrack* trk = selectedTrack();
	if (!trk) { return; }

	if (m_soundingTrack && m_soundingTrack != trk)
	{
		for (int oldKey : m_soundingNotes)
		{
			m_soundingTrack->processInEvent(MidiEvent(MidiNoteOff, 0, oldKey, 0), TimePos(0), 0);
		}
		m_soundingNotes.clear();
	}
	m_soundingTrack = trk;

	// Legato voice-leading: release ONLY notes that left the chord
	for (int oldKey : m_soundingNotes)
	{
		if (std::find(newNotes.begin(), newNotes.end(), oldKey) == newNotes.end())
		{
			trk->processInEvent(MidiEvent(MidiNoteOff, 0, oldKey, 0), TimePos(0), 0);
		}
	}

	// Trigger ONLY notes that entered the chord (common tones stay smoothly held!)
	for (int newKey : newNotes)
	{
		if (std::find(m_soundingNotes.begin(), m_soundingNotes.end(), newKey) == m_soundingNotes.end())
		{
			trk->processInEvent(MidiEvent(MidiNoteOn, 0, newKey, 96), TimePos(0), 0);
		}
	}

	m_soundingNotes = newNotes;
}

void TonnetzDialog::releaseAllActiveNotes()
{
	if (m_arpTimer) { m_arpTimer->stop(); }
	m_arpSteps.clear();
	m_arpStepIndex = 0;

	if (m_soundingTrack)
	{
		for (int key : m_soundingNotes)
		{
			m_soundingTrack->processInEvent(MidiEvent(MidiNoteOff, 0, key, 0), TimePos(0), 0);
		}
	}
	m_soundingNotes.clear();
	restoreBypassedPatternFx();
	if (m_lattice) { m_lattice->setActiveTriad(m_lattice->activeTriad(), false); }

	if (!(m_ambientBtn && m_ambientBtn->isChecked()))
	{
		if (auto* imm = InteractionModeManager::instance())
		{
			imm->leaveMode(InteractionMode::TonnetzLive, this);
		}
	}
}

void TonnetzDialog::recordTriadStep(const TonnetzTriad& triad, int flavorOverride)
{
	if (!m_recordWalkCheck || !m_recordWalkCheck->isChecked()) { return; }
	const int flv = (flavorOverride >= 0) ? flavorOverride : currentFlavorIndex();

	if (m_walk.empty())
	{
		m_walk.push_back({ triad, QStringLiteral("."), flv });
	}
	else
	{
		if (m_walk.size() >= 16)
		{
			// Keep walk compact for clean live loops
			m_walk.erase(m_walk.begin());
			m_walk.front().op = QStringLiteral(".");
		}
		const QString op = TonnetzLatticeWidget::shortestOpBetween(m_walk.back().triad, triad);
		m_walk.push_back({ triad, op, flv });
	}
	m_lattice->setWalkPath(m_walk);
	updatePatternPreview();
}

void TonnetzDialog::onTriadPressed(const TonnetzTriad& triad)
{
	if (m_walk.empty()) { m_hasPrevVoiced = false; }
	const int flv = currentFlavorIndex();
	playTriadLive(triad, flv);
	recordTriadStep(triad, flv);
	m_nowPlayingLabel->setText(tr("Playing: %1%2  (keys 1-7 switch flavor live; right-click = Dim7 tension)")
		.arg(TonnetzLatticeWidget::chordLabel(triad), flavorDisplayName(flv)));
}

void TonnetzDialog::onTriadTensionPressed(const TonnetzTriad& triad)
{
	if (m_walk.empty()) { m_hasPrevVoiced = false; }
	playTriadLive(triad, 6); // 6 = Dim7 passing tension chord
	recordTriadStep(triad, 6);
	m_nowPlayingLabel->setText(tr("Tension (Right-Click): %1dim7  — click adjacent triangle to resolve!")
		.arg(TonnetzLatticeWidget::chordLabel(triad)));
}

void TonnetzDialog::onTriadGlided(const TonnetzTriad& triad)
{
	const int flv = currentFlavorIndex();
	playTriadLive(triad, flv);
	recordTriadStep(triad, flv);
	m_nowPlayingLabel->setText(tr("Gliding: %1%2")
		.arg(TonnetzLatticeWidget::chordLabel(triad), flavorDisplayName(flv)));
}

void TonnetzDialog::onTriadReleased()
{
	if (!m_latchCheck || !m_latchCheck->isChecked())
	{
		releaseAllActiveNotes();
	}
}

void TonnetzDialog::onLatchToggled(bool enabled)
{
	if (!enabled && (!m_ambientBtn || !m_ambientBtn->isChecked()))
	{
		releaseAllActiveNotes();
	}
}

void TonnetzDialog::updateWalkTimerInterval()
{
	const double bpm = (Engine::getSong() && Engine::getSong()->getTempo() > 20)
		? static_cast<double>(Engine::getSong()->getTempo()) : 120.0;
	const double bars = m_rateCombo ? m_rateCombo->currentData().toDouble() : 1.0;
	const int ms = std::clamp(static_cast<int>(std::lround((60000.0 / bpm) * 4.0 * bars)), 200, 16000);
	if (m_ambientTimer) { m_ambientTimer->setInterval(ms); }
}

void TonnetzDialog::onAmbientWalkToggled(bool enabled)
{
	if (enabled)
	{
		m_ambientBtn->setText(tr("⏸ Ambient Walk"));
		updateWalkTimerInterval();
		onAmbientStepTick();
		m_ambientTimer->start();
	}
	else
	{
		m_ambientBtn->setText(tr("▶ Ambient Walk"));
		m_ambientTimer->stop();
		if (!m_latchCheck || !m_latchCheck->isChecked())
		{
			releaseAllActiveNotes();
		}
	}
}

void TonnetzDialog::onAmbientStepTick()
{
	updateWalkTimerInterval();
	TonnetzTriad cur = m_lattice->hasActiveTriad()
		? m_lattice->activeTriad()
		: (m_walk.empty() ? TonnetzTriad{0, 0, false} : m_walk.back().triad);
	const TonnetzTriad home = m_walk.empty() ? cur : m_walk.front().triad;

	const auto neighbors = TonnetzLatticeWidget::adjacentTriads(cur);
	const float gravity = m_gravitySlider ? (static_cast<float>(m_gravitySlider->value()) / 100.0f) : 0.5f;

	// Score the 3 edge-adjacent Tonnetz neighbors (P, L, R) by distance to Home + RNG jitter
	auto nextUnit = [this]() -> float {
		uint32_t x = m_rngState;
		x ^= x << 13; x ^= x >> 17; x ^= x << 5;
		m_rngState = x;
		return static_cast<float>(x & 0xFFFFu) / 65536.0f;
	};

	TonnetzTriad best = neighbors[0];
	float bestScore = -1e9f;
	for (const auto& nb : neighbors)
	{
		if (nb.col < -3 || nb.col >= 3 || nb.row < -2 || nb.row >= 2) { continue; }
		const float distHome = std::hypot(
			static_cast<float>(nb.col - home.col),
			static_cast<float>(nb.row - home.row));
		const float score = -distHome * gravity * 1.4f + nextUnit() * 1.8f;
		if (score > bestScore)
		{
			bestScore = score;
			best = nb;
		}
	}

	const int flv = currentFlavorIndex();
	m_lattice->setActiveTriad(best, true);
	playTriadLive(best, flv);
	recordTriadStep(best, flv);
	m_nowPlayingLabel->setText(tr("Ambient Walk → %1%2")
		.arg(TonnetzLatticeWidget::chordLabel(best), flavorDisplayName(flv)));
}

void TonnetzDialog::onStopNotesClicked()
{
	if (m_ambientBtn && m_ambientBtn->isChecked()) { m_ambientBtn->setChecked(false); }
	releaseAllActiveNotes();
	m_nowPlayingLabel->setText(tr("Notes stopped."));
}

void TonnetzDialog::onUndoStepClicked()
{
	if (!m_walk.empty())
	{
		m_walk.pop_back();
		m_lattice->setWalkPath(m_walk);
		updatePatternPreview();
	}
}

void TonnetzDialog::onClearWalkClicked()
{
	m_walk.clear();
	m_hasPrevVoiced = false;
	m_lattice->setWalkPath(m_walk);
	updatePatternPreview();
}

void TonnetzDialog::onHomeClicked()
{
	if (m_walk.empty()) { return; }
	const TonnetzTriad home = m_walk.front().triad;
	const int flv = currentFlavorIndex();
	m_lattice->setActiveTriad(home, true);
	playTriadLive(home, flv);
	m_walk.push_back({ home, QStringLiteral("H"), flv });
	m_lattice->setWalkPath(m_walk);
	updatePatternPreview();
}

void TonnetzDialog::onRandomStepClicked()
{
	onAmbientStepTick();
}

void TonnetzDialog::onModeChanged(int)
{
	const bool isCustom = m_modeCombo && (m_modeCombo->currentData().toString() == QLatin1String("@custom"));
	if (m_customArpEdit) { m_customArpEdit->setEnabled(isCustom); }
	updatePatternPreview();
	if (m_lattice && m_lattice->hasActiveTriad() && (!m_soundingNotes.empty() || (m_arpTimer && m_arpTimer->isActive())))
	{
		playTriadLive(m_lattice->activeTriad());
	}
}

void TonnetzDialog::onFlavorChanged(int)
{
	updatePatternPreview();
	if (m_lattice && m_lattice->hasActiveTriad() && (!m_soundingNotes.empty() || (m_arpTimer && m_arpTimer->isActive())))
	{
		playTriadLive(m_lattice->activeTriad());
	}
}

QString TonnetzDialog::currentPatternString() const
{
	if (m_walk.empty())
	{
		return QStringLiteral("tz(Fm7: . L R P)/4");
	}
	const TonnetzTriad& home = m_walk.front().triad;
	const int homeFlv = m_walk.front().flavor;
	// For Sus4 / m7b5 / Dim7, use bare root name (e.g. Fdim7, Fm7b5, Fsus4) without double 'm'
	QString start;
	if (homeFlv == 4 || homeFlv == 5 || homeFlv == 6)
	{
		start = QLatin1String(pitchClassName(TonnetzLatticeWidget::rootPitchClass(home)))
			+ flavorSuffixForStart(homeFlv, home.isMinor);
	}
	else
	{
		start = TonnetzLatticeWidget::chordLabel(home) + flavorSuffixForStart(homeFlv, home.isMinor);
	}

	if (m_modeCombo)
	{
		const QString modeTag = m_modeCombo->currentData().toString();
		if (modeTag == QLatin1String("@custom"))
		{
			const QString tmpl = m_customArpEdit ? m_customArpEdit->text().trimmed() : QString();
			if (!tmpl.isEmpty())
			{
				start += QStringLiteral("@{%1}").arg(tmpl);
			}
		}
		else if (!modeTag.isEmpty())
		{
			start += modeTag;
		}
	}

	QStringList ops;
	ops.reserve(static_cast<int>(m_walk.size()));
	for (size_t i = 0; i < m_walk.size(); ++i)
	{
		QString stepTok = (i == 0) ? QStringLiteral(".") : m_walk[i].op;
		if (i > 0 && m_walk[i].flavor != homeFlv)
		{
			stepTok += flavorSuffixForStep(m_walk[i].flavor, m_walk[i].triad.isMinor);
		}
		ops.append(stepTok);
	}

	int bars = m_barsCombo ? m_barsCombo->currentData().toInt() : 0;
	if (bars <= 0)
	{
		bars = static_cast<int>(m_walk.size());
	}
	const QString suffix = (bars > 1) ? QStringLiteral("/%1").arg(bars) : QString();
	return QStringLiteral("tz(%1: %2)%3").arg(start, ops.join(QLatin1Char(' ')), suffix);
}

void TonnetzDialog::updatePatternPreview()
{
	if (m_patternPreview)
	{
		m_patternPreview->setText(currentPatternString());
	}
}

void TonnetzDialog::onCopyTextClicked()
{
	if (auto* cb = QApplication::clipboard())
	{
		cb->setText(m_patternPreview ? m_patternPreview->text() : currentPatternString());
		m_nowPlayingLabel->setText(tr("Copied tz(...) pattern to clipboard!"));
	}
}

void TonnetzDialog::onApplyToLoopClicked()
{
	// Stop any active live Tonnetz notes / Ambient Walk & restore Pattern MidiFx before applying
	if (m_ambientBtn && m_ambientBtn->isChecked()) { m_ambientBtn->setChecked(false); }
	releaseAllActiveNotes();

	InstrumentTrack* trk = selectedTrack();
	if (!trk)
	{
		m_nowPlayingLabel->setText(tr("No instrument track selected — add a WaveForge or synth track first."));
		return;
	}

	const QString patText = m_patternPreview ? m_patternPreview->text().trimmed() : currentPatternString();
	const int baseOct = m_octaveSpin ? m_octaveSpin->value() : 3;

	// If track belongs to PatternStore, apply to the selected Pattern's </> clip!
	if (auto* ps = Engine::patternStore(); ps && trk->trackContainer() == ps)
	{
		const int patIdx = m_patternCombo ? std::max(0, m_patternCombo->currentData().toInt()) : ps->currentPattern();
		if (patIdx >= trk->numOfClips()) { trk->createClipsForPattern(patIdx); }
		if (auto* clip = dynamic_cast<MidiClip*>(trk->getClip(patIdx)))
		{
			MidiFxDeviceConfig cfg = clip->codeConfig();
			cfg.type = MidiFxType::Pattern;
			cfg.patternNotes = patText;
			cfg.patternDur = QStringLiteral("1");
			cfg.patternOct = QStringLiteral("0");
			cfg.patternVel = QStringLiteral("92");
			cfg.patternRate = 5; // 1 Bar Cycle
			cfg.patternBaseOctave = baseOct;
			cfg.patternGate = 94.0f;
			clip->setCodeMode(true);
			clip->setCodeConfig(cfg, true);
			ps->updatePatternTrack(clip);
			if (auto* song = Engine::getSong()) { song->setModified(); }
			m_nowPlayingLabel->setText(tr("Applied to Pattern %1 on '%2'!").arg(patIdx + 1).arg(trk->name()));
			return;
		}
	}

	// Otherwise (Song Editor track), update or add a Pattern MidiFx device on the track
	if (auto* chain = trk->midiFxChain())
	{
		MidiFxDeviceConfig cfg;
		cfg.type = MidiFxType::Pattern;
		cfg.enabled = true;
		cfg.patternNotes = patText;
		cfg.patternDur = QStringLiteral("1");
		cfg.patternOct = QStringLiteral("0");
		cfg.patternVel = QStringLiteral("92");
		cfg.patternRate = 5;
		cfg.patternBaseOctave = baseOct;
		cfg.patternGate = 94.0f;
		cfg.patternInputMode = 1; // Free-run during clips

		const auto& devs = chain->devices();
		int existingIdx = -1;
		for (size_t i = 0; i < devs.size(); ++i)
		{
			if (devs[i].type == MidiFxType::Pattern) { existingIdx = static_cast<int>(i); break; }
		}
		if (existingIdx >= 0) { chain->setDeviceConfig(static_cast<size_t>(existingIdx), cfg); }
		else { chain->addDevice(cfg); }

		if (auto* song = Engine::getSong()) { song->setModified(); }
		m_nowPlayingLabel->setText(tr("Applied to Song track '%1'!").arg(trk->name()));
	}
}

} // namespace lmms::gui
