/*
 * MultiSamplerView.cpp - Modern Dark Qt 6 UI for MultiSampler (E-Drum Kit & Interactive 2D SFZ Zone Editor)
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

#include "MultiSamplerView.h"

#include <algorithm>
#include <array>
#include <cmath>

#include "UiAnimationClock.h"
#include <QComboBox>
#include <QContextMenuEvent>
#include <QDir>
#include <QDoubleSpinBox>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPolygonF>
#include <QPushButton>
#include <QRadialGradient>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStackedWidget>
#include <QUrl>
#include <QVBoxLayout>

#include "ContentManager.h"
#include "ContentManagerDialog.h"
#include "Knob.h"
#include "SfzParser.h"

namespace lmms::gui
{

namespace
{

constexpr int kUiWidth = 800;
constexpr int kUiHeight = 540;
constexpr double kZoneMinKey = 12.0; // C0
constexpr double kZoneMaxKey = 109.0; // C8+1

struct StagePieceGeom
{
	DrumPiece piece;
	float nx;      // Normalized center X (0..1)
	float ny;      // Normalized center Y (0..1)
	float nr;      // Normalized radius relative to widget height
	bool isCymbal;
	QColor color;
	const char* shortLabel;
};

const std::array<StagePieceGeom, MultiSamplerDsp::kNumPieces>& stagePieceLayout()
{
	static const std::array<StagePieceGeom, MultiSamplerDsp::kNumPieces> kLayout = {{
		{DrumPiece::Kick,     0.49f, 0.72f, 0.21f, false, QColor(56, 189, 248),  "KICK"},
		{DrumPiece::Snare,    0.31f, 0.69f, 0.16f, false, QColor(226, 232, 240), "SNARE"},
		{DrumPiece::Rim,      0.21f, 0.84f, 0.09f, false, QColor(245, 158, 11),  "RIM"},
		{DrumPiece::HiHat,    0.15f, 0.54f, 0.14f, true,  QColor(251, 191, 36),  "HI-HAT"},
		{DrumPiece::HiTom,    0.38f, 0.39f, 0.12f, false, QColor(16, 185, 129),  "HI TOM"},
		{DrumPiece::MidTom,   0.56f, 0.38f, 0.13f, false, QColor(52, 211, 153),  "MID TOM"},
		{DrumPiece::FloorTom, 0.70f, 0.66f, 0.16f, false, QColor(20, 184, 166),  "FL TOM"},
		{DrumPiece::CrashL,   0.20f, 0.22f, 0.16f, true,  QColor(168, 85, 247),  "CRASH L"},
		{DrumPiece::CrashR,   0.78f, 0.21f, 0.16f, true,  QColor(192, 132, 252), "CRASH R"},
		{DrumPiece::Ride,     0.84f, 0.49f, 0.17f, true,  QColor(245, 158, 11),  "RIDE"},
		{DrumPiece::Perc,     0.88f, 0.80f, 0.11f, false, QColor(244, 114, 182), "PERC"},
	}};
	return kLayout;
}

QFrame* makeCard(QWidget* parent)
{
	auto* f = new QFrame(parent);
	f->setObjectName(QStringLiteral("MSCard"));
	return f;
}

QLabel* makeTinyLabel(const QString& text, QWidget* parent)
{
	auto* l = new QLabel(text, parent);
	l->setStyleSheet(QStringLiteral("color: #64748b; font-size: 8px; font-weight: bold;"));
	return l;
}

bool isSupportedAudioOrSfz(const QString& path)
{
	const QString suf = QFileInfo(path).suffix().toLower();
	return suf == QStringLiteral("sfz")
		|| suf == QStringLiteral("wav")
		|| suf == QStringLiteral("flac")
		|| suf == QStringLiteral("ogg")
		|| suf == QStringLiteral("aiff")
		|| suf == QStringLiteral("aif");
}

QStringList extractDroppedPaths(const QMimeData* mime)
{
	QStringList out;
	if (!mime || !mime->hasUrls()) { return out; }
	for (const QUrl& u : mime->urls())
	{
		if (u.isLocalFile())
		{
			const QString p = u.toLocalFile();
			if (isSupportedAudioOrSfz(p)) { out.append(p); }
		}
	}
	return out;
}

} // namespace

// ============================================================================
// NoteSpinBox - MIDI Note Editor Displaying Note Names (C0..G9)
// ============================================================================

NoteSpinBox::NoteSpinBox(QWidget* parent)
	: QSpinBox(parent)
{
	setRange(0, 127);
	setFixedWidth(50);
	setFixedHeight(20);
	setAlignment(Qt::AlignCenter);
}

QString NoteSpinBox::textFromValue(int value) const
{
	return SfzParser::formatMidiNote(value);
}

int NoteSpinBox::valueFromText(const QString& text) const
{
	const int parsed = SfzParser::parseMidiNote(text);
	return (parsed >= 0) ? parsed : value();
}

QValidator::State NoteSpinBox::validate(QString& text, int& /*pos*/) const
{
	const QString trimmed = text.trimmed();
	if (trimmed.isEmpty()) { return QValidator::Intermediate; }
	if (SfzParser::parseMidiNote(trimmed) >= 0) { return QValidator::Acceptable; }
	if (trimmed.size() <= 4) { return QValidator::Intermediate; }
	return QValidator::Invalid;
}

// ============================================================================
// DrumKitStageWidget - Interactive Acoustic Drum Kit View
// ============================================================================

DrumKitStageWidget::DrumKitStageWidget(MultiSamplerInstrument* inst, QWidget* parent)
	: QWidget(parent)
	, m_inst(inst)
{
	setFixedHeight(248);
	setAcceptDrops(true);
	setMouseTracking(true);
	setCursor(Qt::PointingHandCursor);
	setToolTip(tr("Left-click piece to select & audition · Right-click to MIDI Learn from your drum pad · Drop .sfz or samples"));
}

void DrumKitStageWidget::setInstrument(MultiSamplerInstrument* inst)
{
	m_inst = inst;
	m_hoverPiece = -1;
	m_dragHover = false;
	update();
}

int DrumKitStageWidget::hitTestPiece(const QPointF& pos) const
{
	const auto& layout = stagePieceLayout();
	const double w = static_cast<double>(width());
	const double h = static_cast<double>(height());
	int best = -1;
	double bestRatio = 1.05;
	for (int i = 0; i < static_cast<int>(layout.size()); ++i)
	{
		const auto& g = layout[static_cast<size_t>(i)];
		const double cx = g.nx * w;
		const double cy = g.ny * h;
		const double rad = g.nr * h;
		const double dist = std::hypot(pos.x() - cx, pos.y() - cy);
		const double ratio = dist / std::max(1.0, rad);
		if (ratio <= bestRatio)
		{
			bestRatio = ratio;
			best = i;
		}
	}
	return best;
}

void DrumKitStageWidget::mousePressEvent(QMouseEvent* event)
{
	if (!m_inst) { return; }
	const int hit = hitTestPiece(event->position());
	if (hit < 0)
	{
		QWidget::mousePressEvent(event);
		return;
	}
	const auto piece = stagePieceLayout()[static_cast<size_t>(hit)].piece;
	m_inst->selectedPieceModel().setValue(static_cast<int>(piece));

	if (event->button() == Qt::RightButton)
	{
		m_inst->startMidiLearn(piece);
		update();
		event->accept();
		return;
	}

	if (event->button() == Qt::LeftButton)
	{
		// Distance from drum center scales audition velocity naturally (60..124)
		const auto& g = stagePieceLayout()[static_cast<size_t>(hit)];
		const double cx = g.nx * width();
		const double cy = g.ny * height();
		const double rad = std::max(1.0, static_cast<double>(g.nr) * height());
		const double offNorm = std::clamp(1.0 - (std::hypot(event->position().x() - cx, event->position().y() - cy) / rad) * 0.45, 0.55, 1.0);
		const int vel = std::clamp(static_cast<int>(std::lround(offNorm * 124.0)), 60, 124);

		int key = m_inst->auditionKeyForPiece(piece);
		if (piece == DrumPiece::HiHat)
		{
			if (m_inst->dsp().cc4Value() >= 45)
			{
				key = (m_inst->dsp().cc4Value() >= 90) ? 42 : 46;
			}
			else if (event->position().x() < cx)
			{
				key = 46; // Left side of hi-hat auditions open hat
			}
		}
		if (key >= 0)
		{
			m_inst->triggerAudition(key, vel);
		}
		update();
		event->accept();
		return;
	}
	QWidget::mousePressEvent(event);
}

void DrumKitStageWidget::mouseMoveEvent(QMouseEvent* event)
{
	const int h = hitTestPiece(event->position());
	if (h != m_hoverPiece)
	{
		m_hoverPiece = h;
		update();
	}
	QWidget::mouseMoveEvent(event);
}

void DrumKitStageWidget::dragEnterEvent(QDragEnterEvent* event)
{
	if (!extractDroppedPaths(event->mimeData()).isEmpty())
	{
		m_dragHover = true;
		update();
		event->acceptProposedAction();
		return;
	}
	QWidget::dragEnterEvent(event);
}

void DrumKitStageWidget::dragLeaveEvent(QDragLeaveEvent* event)
{
	m_dragHover = false;
	update();
	QWidget::dragLeaveEvent(event);
}

void DrumKitStageWidget::dropEvent(QDropEvent* event)
{
	m_dragHover = false;
	update();
	if (!m_inst) { return; }
	const QStringList files = extractDroppedPaths(event->mimeData());
	if (files.isEmpty()) { return; }
	QString err;
	bool ok = false;
	if (files.size() == 1 && QFileInfo(files.first()).suffix().compare(QStringLiteral("sfz"), Qt::CaseInsensitive) == 0)
	{
		ok = m_inst->loadSfzFile(files.first(), &err);
	}
	else
	{
		ok = m_inst->loadSampleFiles(files, &err);
	}
	if (!ok)
	{
		emit fileLoadFailed(err.isEmpty()
			? tr("Failed to load %1").arg(QFileInfo(files.first()).fileName())
			: err);
	}
	event->acceptProposedAction();
}

void DrumKitStageWidget::paintEvent(QPaintEvent*)
{
	QPainter p(this);
	p.setRenderHint(QPainter::Antialiasing, true);

	const QRectF box = rect().adjusted(0.5, 0.5, -0.5, -0.5);
	p.setPen(QPen(m_dragHover ? QColor(56, 189, 248) : QColor(38, 50, 69), m_dragHover ? 2.0 : 1.0));
	p.setBrush(QColor(10, 14, 21));
	p.drawRoundedRect(box, 7, 7);

	// Studio drum rug ellipse underneath the kit
	const QRectF rug(width() * 0.05, height() * 0.10, width() * 0.90, height() * 0.84);
	p.setPen(QPen(QColor(30, 41, 59, 140), 1.2, Qt::DashLine));
	p.setBrush(QColor(15, 22, 34, 175));
	p.drawRoundedRect(rug, 24, 24);

	// Subtle overhead drum rack crossbar arc
	p.setPen(QPen(QColor(51, 65, 85, 130), 2.5));
	p.setBrush(Qt::NoBrush);
	p.drawArc(QRectF(width() * 0.18, height() * 0.16, width() * 0.64, height() * 0.60), 20 * 16, 140 * 16);

	if (!m_inst) { return; }
	const int selected = m_inst->selectedPieceModel().value();
	const int learnPiece = m_inst->learningPiece();
	const int cc4 = m_inst->dsp().cc4Value();

	QFont lblFont = p.font();
	lblFont.setPointSize(7);
	lblFont.setBold(true);
	p.setFont(lblFont);

	const auto& layout = stagePieceLayout();
	for (int i = 0; i < static_cast<int>(layout.size()); ++i)
	{
		const auto& g = layout[static_cast<size_t>(i)];
		const int pieceIdx = static_cast<int>(g.piece);
		const double cx = g.nx * width();
		const double cy = g.ny * height();
		const double rad = g.nr * height();

		const float act = m_inst->dsp().pieceActivity(pieceIdx);
		const bool isSel = (pieceIdx == selected);
		const bool isLearn = (pieceIdx == learnPiece);
		const bool isMuted = m_inst->pieceModels(pieceIdx).mute->value();
		const bool isHover = (i == m_hoverPiece);
		const bool isUnmapped = (m_inst->auditionKeyForPiece(pieceIdx) < 0);

		// Hit velocity glow halo
		if (act > 0.02f || isLearn)
		{
			const double haloR = rad + 6.0 + static_cast<double>(act) * 14.0;
			QRadialGradient rg(QPointF(cx, cy), haloR);
			QColor hc = isLearn ? QColor(245, 158, 11) : g.color;
			hc.setAlpha(isLearn ? 185 : static_cast<int>(std::clamp(act, 0.0f, 1.0f) * 195.0f));
			rg.setColorAt(0.2, hc);
			rg.setColorAt(1.0, QColor(hc.red(), hc.green(), hc.blue(), 0));
			p.setPen(Qt::NoPen);
			p.setBrush(rg);
			p.drawEllipse(QPointF(cx, cy), haloR, haloR);
		}

		// Shell / Cymbal body
		QColor fill = g.isCymbal
			? QColor(46, 36, 18).lighter(100 + static_cast<int>(act * 45))
			: QColor(22, 30, 44).lighter(100 + static_cast<int>(act * 65));
		if (isMuted || isUnmapped) { fill.setAlpha(110); }

		QColor rimCol = isLearn
			? QColor(251, 191, 36)
			: (isSel ? QColor(56, 189, 248) : (isHover ? g.color.lighter(130) : g.color));
		if ((isMuted || isUnmapped) && !isSel) { rimCol = QColor(71, 85, 105); }

		p.setPen(QPen(rimCol, isSel || isLearn ? 2.4 : 1.5));
		p.setBrush(fill);
		p.drawEllipse(QPointF(cx, cy), rad, rad);

		// Cymbal lathe grooves + bell, or drum head collar
		if (g.isCymbal)
		{
			p.setPen(QPen(QColor(g.color.red(), g.color.green(), g.color.blue(), 65), 1.0));
			p.setBrush(Qt::NoBrush);
			p.drawEllipse(QPointF(cx, cy), rad * 0.72, rad * 0.72);
			p.drawEllipse(QPointF(cx, cy), rad * 0.45, rad * 0.45);
			p.setBrush(QColor(g.color.red(), g.color.green(), g.color.blue(), 170));
			p.drawEllipse(QPointF(cx, cy), rad * 0.18, rad * 0.18);

			// Live Hi-Hat CC4 pedal aperture indicator ring
			if (g.piece == DrumPiece::HiHat && cc4 > 0)
			{
				const float openFrac = 1.0f - (static_cast<float>(cc4) / 127.0f) * 0.65f;
				p.setPen(QPen(QColor(56, 189, 248, 210), 1.8));
				p.setBrush(Qt::NoBrush);
				p.drawEllipse(QPointF(cx, cy), rad * openFrac, rad * openFrac);
			}
		}
		else
		{
			p.setPen(QPen(QColor(226, 232, 240, 45), 1.0));
			p.setBrush(Qt::NoBrush);
			p.drawEllipse(QPointF(cx, cy), rad * 0.80, rad * 0.80);
		}

		// Piece label
		p.setPen((isMuted || isUnmapped) ? QColor(100, 116, 139) : QColor(241, 245, 249));
		const QString txt = isLearn
			? tr("HIT PAD")
			: (isMuted ? QStringLiteral("MUTE") : QString::fromLatin1(g.shortLabel));
		p.drawText(QRectF(cx - rad - 6.0, cy - 8.0, (rad + 6.0) * 2.0, 16.0), Qt::AlignCenter, txt);
	}
}

// ============================================================================
// ZoneMapWidget - Interactive 2D Key (X) x Velocity (Y) Zone Editor Canvas
// ============================================================================

ZoneMapWidget::ZoneMapWidget(MultiSamplerInstrument* inst, QWidget* parent)
	: QWidget(parent)
	, m_inst(inst)
{
	setFixedHeight(192);
	setAcceptDrops(true);
	setMouseTracking(true);
	setFocusPolicy(Qt::ClickFocus);
	setCursor(Qt::PointingHandCursor);
	setToolTip(tr("Click & hold to audition (releases on mouse up) · Drag zone body to move or borders to resize key/velocity · Right-click for menu · Drop .wav/.flac/.ogg/.sfz"));
}

ZoneMapWidget::~ZoneMapWidget()
{
	releaseActiveAudition();
}

void ZoneMapWidget::setInstrument(MultiSamplerInstrument* inst)
{
	if (m_inst == inst) { return; }
	releaseActiveAudition();
	m_inst = inst;
	m_dragMode = DragMode::None;
	m_dragHover = false;
	m_selectedRegion = 0;
	update();
}

void ZoneMapWidget::releaseActiveAudition()
{
	if (m_inst && m_auditionTag != 0u)
	{
		m_inst->releaseAudition(m_auditionTag, m_auditionKey);
	}
	m_auditionTag = 0u;
}

void ZoneMapWidget::setSelectedRegionIndex(int idx)
{
	if (idx != m_selectedRegion)
	{
		m_selectedRegion = idx;
		update();
		emit selectedRegionChanged(m_selectedRegion);
	}
}

QRectF ZoneMapWidget::gridRect() const
{
	return QRectF(26.0, 10.0, width() - 36.0, height() - 38.0);
}

QRectF ZoneMapWidget::regionRect(const MultiSamplerRegion& r, const QRectF& grid) const
{
	const double kLo = std::clamp(static_cast<double>(r.lokey), kZoneMinKey, kZoneMaxKey - 1.0);
	const double kHi = std::clamp(static_cast<double>(r.hikey) + 1.0, kLo + 1.0, kZoneMaxKey);
	const double vLo = std::clamp(static_cast<double>(r.lovel), 0.0, 126.0);
	const double vHi = std::clamp(static_cast<double>(r.hivel) + 1.0, vLo + 1.0, 128.0);

	const double x1 = grid.left() + ((kLo - kZoneMinKey) / (kZoneMaxKey - kZoneMinKey)) * grid.width();
	const double x2 = grid.left() + ((kHi - kZoneMinKey) / (kZoneMaxKey - kZoneMinKey)) * grid.width();
	const double yTop = grid.bottom() - (vHi / 128.0) * grid.height();
	const double yBot = grid.bottom() - (vLo / 128.0) * grid.height();

	return QRectF(x1, yTop, std::max(4.0, x2 - x1), std::max(4.0, yBot - yTop));
}

int ZoneMapWidget::keyAtX(double x, const QRectF& grid) const
{
	const double nx = std::clamp((x - grid.left()) / std::max(1.0, grid.width()), 0.0, 0.999999);
	return std::clamp(static_cast<int>(std::floor(kZoneMinKey + nx * (kZoneMaxKey - kZoneMinKey))), 0, 127);
}

int ZoneMapWidget::velAtY(double y, const QRectF& grid) const
{
	const double ny = std::clamp(1.0 - (y - grid.top()) / std::max(1.0, grid.height()), 0.0, 1.0);
	return std::clamp(static_cast<int>(std::lround(ny * 127.0)), 1, 127);
}

ZoneMapWidget::DragMode ZoneMapWidget::hitTestRegionHandle(
	const MultiSamplerRegion& r, const QPointF& pt, const QRectF& grid) const
{
	const QRectF rr = regionRect(r, grid);
	if (!rr.adjusted(-5.0, -5.0, 5.0, 5.0).contains(pt)) { return DragMode::None; }

	constexpr double kEdgePx = 5.0;
	const bool wideEnough = rr.width() >= 14.0;
	const bool tallEnough = rr.height() >= 14.0;
	if (wideEnough && std::abs(pt.x() - rr.left()) <= kEdgePx) { return DragMode::ResizeLeft; }
	if (wideEnough && std::abs(pt.x() - rr.right()) <= kEdgePx) { return DragMode::ResizeRight; }
	if (tallEnough && std::abs(pt.y() - rr.top()) <= kEdgePx) { return DragMode::ResizeTop; }
	if (tallEnough && std::abs(pt.y() - rr.bottom()) <= kEdgePx) { return DragMode::ResizeBottom; }
	if (rr.contains(pt)) { return DragMode::PendingBody; }
	return DragMode::None;
}

void ZoneMapWidget::mousePressEvent(QMouseEvent* event)
{
	if (!m_inst || event->button() != Qt::LeftButton)
	{
		QWidget::mousePressEvent(event);
		return;
	}
	releaseActiveAudition();

	const auto patch = m_inst->activePatchShared();
	const QRectF grid = gridRect();
	const QPointF pt = event->position();

	if (pt.x() < grid.left() || pt.x() > grid.right())
	{
		QWidget::mousePressEvent(event);
		return;
	}

	const int clickedKey = keyAtX(pt.x(), grid);
	const bool inKeyboardStrip = (pt.y() > grid.bottom());
	const int vel = inKeyboardStrip ? 105 : velAtY(pt.y(), grid);

	// 1. Check if grabbing a resize border on the currently selected region
	if (!inKeyboardStrip && patch && m_selectedRegion >= 0
		&& m_selectedRegion < static_cast<int>(patch->regions.size()))
	{
		const auto& selReg = patch->regions[static_cast<size_t>(m_selectedRegion)];
		const DragMode hm = hitTestRegionHandle(selReg, pt, grid);
		if (hm == DragMode::ResizeLeft || hm == DragMode::ResizeRight
			|| hm == DragMode::ResizeTop || hm == DragMode::ResizeBottom)
		{
			m_dragMode = hm;
			m_dragStartPos = pt;
			m_dragStartKey = clickedKey;
			m_dragStartVel = vel;
			m_dragOrigRegion = selReg;
			event->accept();
			return;
		}
	}

	// 2. Hit-test regions (preferring currently selected region if under cursor, else smallest matching zone)
	int hitIdx = -1;
	if (patch && !patch->regions.empty())
	{
		if (!inKeyboardStrip && m_selectedRegion >= 0
			&& m_selectedRegion < static_cast<int>(patch->regions.size()))
		{
			const auto& selReg = patch->regions[static_cast<size_t>(m_selectedRegion)];
			if (regionRect(selReg, grid).contains(pt)) { hitIdx = m_selectedRegion; }
		}
		if (hitIdx < 0)
		{
			double bestArea = 1e18;
			for (int i = 0; i < static_cast<int>(patch->regions.size()); ++i)
			{
				const auto& r = patch->regions[static_cast<size_t>(i)];
				const bool match = inKeyboardStrip
					? (clickedKey >= r.lokey && clickedKey <= r.hikey)
					: (regionRect(r, grid).contains(pt));
				if (match)
				{
					const QRectF rr = regionRect(r, grid);
					const double area = rr.width() * rr.height();
					if (area <= bestArea)
					{
						bestArea = area;
						hitIdx = i;
					}
				}
			}
		}
	}

	if (hitIdx >= 0 && patch)
	{
		setSelectedRegionIndex(hitIdx);
		if (!inKeyboardStrip)
		{
			m_dragMode = DragMode::PendingBody;
			m_dragStartPos = pt;
			m_dragStartKey = clickedKey;
			m_dragStartVel = vel;
			m_dragOrigRegion = patch->regions[static_cast<size_t>(hitIdx)];
		}
	}

	// Audition note while mouse button is held; mouseReleaseEvent sends NoteOff cleanly!
	m_auditionKey = clickedKey;
	m_auditionTag = m_inst->triggerAudition(clickedKey, vel);
	update();
	event->accept();
}

void ZoneMapWidget::mouseMoveEvent(QMouseEvent* event)
{
	if (!m_inst) { return; }
	const auto patch = m_inst->activePatchShared();
	const QRectF grid = gridRect();
	const QPointF pt = event->position();

	if (m_dragMode == DragMode::None)
	{
		Qt::CursorShape cur = Qt::PointingHandCursor;
		if (patch && m_selectedRegion >= 0 && m_selectedRegion < static_cast<int>(patch->regions.size()))
		{
			const DragMode hm = hitTestRegionHandle(patch->regions[static_cast<size_t>(m_selectedRegion)], pt, grid);
			if (hm == DragMode::ResizeLeft || hm == DragMode::ResizeRight) { cur = Qt::SizeHorCursor; }
			else if (hm == DragMode::ResizeTop || hm == DragMode::ResizeBottom) { cur = Qt::SizeVerCursor; }
			else if (hm == DragMode::PendingBody) { cur = Qt::OpenHandCursor; }
		}
		setCursor(cur);
		QWidget::mouseMoveEvent(event);
		return;
	}

	if (!(event->buttons() & Qt::LeftButton))
	{
		m_dragMode = DragMode::None;
		releaseActiveAudition();
		return;
	}

	if (m_dragMode == DragMode::PendingBody)
	{
		if (std::hypot(pt.x() - m_dragStartPos.x(), pt.y() - m_dragStartPos.y()) < 5.0)
		{
			return;
		}
		m_dragMode = DragMode::MoveBody;
		releaseActiveAudition();
		setCursor(Qt::ClosedHandCursor);
	}

	const int curKey = keyAtX(pt.x(), grid);
	const int curVel = velAtY(pt.y(), grid);
	MultiSamplerRegion edited = m_dragOrigRegion;

	switch (m_dragMode)
	{
	case DragMode::MoveBody:
	{
		const int keyDelta = curKey - m_dragStartKey;
		const int velDelta = curVel - m_dragStartVel;
		const int keySpan = m_dragOrigRegion.hikey - m_dragOrigRegion.lokey;
		const int newLoK = std::clamp(m_dragOrigRegion.lokey + keyDelta, 0, 127 - keySpan);
		const int actualKDelta = newLoK - m_dragOrigRegion.lokey;
		edited.lokey = newLoK;
		edited.hikey = newLoK + keySpan;
		edited.pitchKeycenter = std::clamp(m_dragOrigRegion.pitchKeycenter + actualKDelta, 0, 127);

		const int velSpan = m_dragOrigRegion.hivel - m_dragOrigRegion.lovel;
		const int newLoV = std::clamp(m_dragOrigRegion.lovel + velDelta, 1, 127 - velSpan);
		edited.lovel = newLoV;
		edited.hivel = newLoV + velSpan;
		break;
	}
	case DragMode::ResizeLeft:
		edited.lokey = std::clamp(curKey, 0, m_dragOrigRegion.hikey);
		break;
	case DragMode::ResizeRight:
		edited.hikey = std::clamp(curKey, m_dragOrigRegion.lokey, 127);
		break;
	case DragMode::ResizeTop:
		edited.hivel = std::clamp(curVel, std::max(1, m_dragOrigRegion.lovel), 127);
		break;
	case DragMode::ResizeBottom:
		edited.lovel = std::clamp(curVel, 1, m_dragOrigRegion.hivel);
		break;
	default:
		return;
	}

	m_inst->updateRegion(m_selectedRegion, edited);
	update();
	event->accept();
}

void ZoneMapWidget::mouseReleaseEvent(QMouseEvent* event)
{
	releaseActiveAudition();
	if (m_dragMode != DragMode::None)
	{
		m_dragMode = DragMode::None;
		setCursor(Qt::PointingHandCursor);
	}
	update();
	QWidget::mouseReleaseEvent(event);
}

void ZoneMapWidget::contextMenuEvent(QContextMenuEvent* event)
{
	if (!m_inst) { return; }
	const QRectF grid = gridRect();
	const QPointF pt = event->pos();
	const int key = keyAtX(pt.x(), grid);
	const int vel = velAtY(pt.y(), grid);

	const auto patch = m_inst->activePatchShared();
	int hitIdx = -1;
	if (patch)
	{
		for (int i = 0; i < static_cast<int>(patch->regions.size()); ++i)
		{
			if (regionRect(patch->regions[static_cast<size_t>(i)], grid).contains(pt))
			{
				hitIdx = i;
				break;
			}
		}
	}
	if (hitIdx >= 0) { setSelectedRegionIndex(hitIdx); }
	const bool hasSel = patch && m_selectedRegion >= 0 && m_selectedRegion < static_cast<int>(patch->regions.size());

	QMenu menu(this);
	auto* addAct = menu.addAction(tr("Add Sample(s) at %1...").arg(SfzParser::formatMidiNote(key)));
	connect(addAct, &QAction::triggered, this, [this, key, vel]() { emit addSamplesRequested(key, vel); });

	if (hasSel)
	{
		menu.addSeparator();
		auto* swapAct = menu.addAction(tr("Replace Zone Sample..."));
		connect(swapAct, &QAction::triggered, this, [this]() { emit replaceSampleRequested(m_selectedRegion); });

		auto* dupAct = menu.addAction(tr("Duplicate Zone"));
		connect(dupAct, &QAction::triggered, this, [this]() { emit duplicateRegionRequested(m_selectedRegion); });

		auto* delAct = menu.addAction(tr("Delete Zone (Del)"));
		connect(delAct, &QAction::triggered, this, [this]() { emit deleteRegionRequested(m_selectedRegion); });
	}
	if (patch && !patch->regions.empty())
	{
		menu.addSeparator();
		auto* spreadAct = menu.addAction(tr("Auto-Spread All Zones Across Keyboard"));
		connect(spreadAct, &QAction::triggered, this, [this]() { emit autoSpreadRequested(); });
	}
	menu.exec(event->globalPos());
}

void ZoneMapWidget::keyPressEvent(QKeyEvent* event)
{
	if (event->key() == Qt::Key_Delete || event->key() == Qt::Key_Backspace)
	{
		emit deleteRegionRequested(m_selectedRegion);
		event->accept();
		return;
	}
	QWidget::keyPressEvent(event);
}

void ZoneMapWidget::dragEnterEvent(QDragEnterEvent* event)
{
	if (!extractDroppedPaths(event->mimeData()).isEmpty())
	{
		m_dragHover = true;
		update();
		event->acceptProposedAction();
		return;
	}
	QWidget::dragEnterEvent(event);
}

void ZoneMapWidget::dragLeaveEvent(QDragLeaveEvent* event)
{
	m_dragHover = false;
	update();
	QWidget::dragLeaveEvent(event);
}

void ZoneMapWidget::dropEvent(QDropEvent* event)
{
	m_dragHover = false;
	update();
	if (!m_inst) { return; }
	const QStringList files = extractDroppedPaths(event->mimeData());
	if (files.isEmpty()) { return; }
	if (files.size() == 1 && QFileInfo(files.first()).suffix().compare(QStringLiteral("sfz"), Qt::CaseInsensitive) == 0)
	{
		QString err;
		if (!m_inst->loadSfzFile(files.first(), &err))
		{
			emit fileLoadFailed(err.isEmpty()
				? tr("Failed to load %1").arg(QFileInfo(files.first()).fileName())
				: err);
		}
	}
	else
	{
		const QRectF grid = gridRect();
		const int dropKey = keyAtX(event->position().x(), grid);
		const int dropVel = velAtY(event->position().y(), grid);
		const int addedIdx = m_inst->addSampleFilesToPatch(files, dropKey, dropVel);
		if (addedIdx >= 0)
		{
			setSelectedRegionIndex(addedIdx);
		}
		else
		{
			emit fileLoadFailed(tr("Failed to load %1").arg(QFileInfo(files.first()).fileName()));
		}
	}
	event->acceptProposedAction();
}

void ZoneMapWidget::paintEvent(QPaintEvent*)
{
	QPainter p(this);
	p.setRenderHint(QPainter::Antialiasing, true);

	const QRectF box = rect().adjusted(0.5, 0.5, -0.5, -0.5);
	p.setPen(QPen(m_dragHover ? QColor(56, 189, 248) : QColor(38, 50, 69), m_dragHover ? 2.0 : 1.0));
	p.setBrush(QColor(10, 14, 21));
	p.drawRoundedRect(box, 6, 6);

	const QRectF grid = gridRect();
	p.setPen(QPen(QColor(30, 41, 59), 1.0));
	p.setBrush(QColor(13, 18, 28));
	p.drawRect(grid);

	QFont f = p.font();
	f.setPointSize(7);
	p.setFont(f);

	// Velocity guide lines (32, 64, 96)
	p.setPen(QPen(QColor(30, 41, 59, 170), 1.0, Qt::DashLine));
	for (int v : {32, 64, 96})
	{
		const double y = grid.bottom() - (static_cast<double>(v) / 128.0) * grid.height();
		p.drawLine(QPointF(grid.left(), y), QPointF(grid.right(), y));
	}
	p.setPen(QColor(100, 116, 139));
	p.drawText(QRectF(2.0, grid.top(), 22.0, 12.0), Qt::AlignRight | Qt::AlignVCenter, QStringLiteral("127"));
	p.drawText(QRectF(2.0, grid.center().y() - 6.0, 22.0, 12.0), Qt::AlignRight | Qt::AlignVCenter, QStringLiteral("64"));
	p.drawText(QRectF(2.0, grid.bottom() - 12.0, 22.0, 12.0), Qt::AlignRight | Qt::AlignVCenter, QStringLiteral("1"));

	// Octave lines & keyboard strip along bottom
	const QRectF kbRect(grid.left(), grid.bottom() + 2.0, grid.width(), 14.0);
	for (int k = 12; k <= 108; ++k)
	{
		const double x1 = grid.left() + ((static_cast<double>(k) - kZoneMinKey) / (kZoneMaxKey - kZoneMinKey)) * grid.width();
		const double x2 = grid.left() + ((static_cast<double>(k + 1) - kZoneMinKey) / (kZoneMaxKey - kZoneMinKey)) * grid.width();
		const int pc = k % 12;
		const bool isBlack = (pc == 1 || pc == 3 || pc == 6 || pc == 8 || pc == 10);

		if (pc == 0)
		{
			p.setPen(QPen(QColor(51, 65, 85, 160), 1.0));
			p.drawLine(QPointF(x1, grid.top()), QPointF(x1, grid.bottom()));
		}

		const float act = m_inst ? m_inst->dsp().keyActivity(k) : 0.0f;
		QColor kCol = isBlack ? QColor(24, 31, 44) : QColor(203, 213, 225, 200);
		if (act > 0.02f) { kCol = QColor(56, 189, 248); }
		p.setPen(Qt::NoPen);
		p.setBrush(kCol);
		p.drawRect(QRectF(x1, kbRect.top(), std::max(1.0, x2 - x1 - 0.5), isBlack ? 8.5 : kbRect.height()));
	}

	p.setPen(QColor(148, 163, 184));
	for (int k = 24; k <= 96; k += 12)
	{
		const double x1 = grid.left() + ((static_cast<double>(k) - kZoneMinKey) / (kZoneMaxKey - kZoneMinKey)) * grid.width();
		p.drawText(QRectF(x1, kbRect.bottom() + 1.0, 24.0, 11.0), Qt::AlignLeft | Qt::AlignVCenter, SfzParser::formatMidiNote(k));
	}

	if (!m_inst) { return; }
	const auto patch = m_inst->activePatchShared();
	if (!patch || patch->regions.empty())
	{
		p.setPen(QColor(148, 163, 184, 180));
		QFont hintFont = p.font();
		hintFont.setPointSize(9);
		p.setFont(hintFont);
		p.drawText(grid, Qt::AlignCenter, tr("Empty Patch — Click '+ Add' or drop .wav / .flac / .ogg files onto the grid"));
		return;
	}

	const int nRegions = static_cast<int>(patch->regions.size());
	// Draw unselected regions first, then selected region on top so its resize handles are always crisp
	auto drawOne = [&](int i) {
		const auto& r = patch->regions[static_cast<size_t>(i)];
		const QRectF rr = regionRect(r, grid);
		const bool isSel = (i == m_selectedRegion);
		const float keyAct = m_inst->dsp().keyActivity(r.pitchKeycenter);

		QColor fill = (r.trigger == SfzTriggerMode::Release)
			? QColor(245, 158, 11, 130)
			: ((r.seqLength > 1) ? QColor(16, 185, 129, 135) : QColor(56, 189, 248, 135));
		if (isSel) { fill = fill.lighter(120); fill.setAlpha(185); }
		else if (keyAct > 0.05f) { fill = fill.lighter(135); }
		QColor border = isSel ? QColor(248, 250, 252) : fill.lighter(145);

		p.setPen(QPen(border, isSel ? 1.8 : 0.9));
		p.setBrush(fill);
		p.drawRoundedRect(rr.adjusted(0.5, 0.5, -0.5, -0.5), 2.0, 2.0);

		if (isSel)
		{
			// Draw subtle resize grip ticks on left/right edges when wide enough
			if (rr.width() >= 14.0)
			{
				p.setPen(QPen(QColor(248, 250, 252, 210), 1.6));
				const double cy = rr.center().y();
				const double gh = std::min(6.0, rr.height() * 0.25);
				p.drawLine(QPointF(rr.left() + 2.5, cy - gh), QPointF(rr.left() + 2.5, cy + gh));
				p.drawLine(QPointF(rr.right() - 2.5, cy - gh), QPointF(rr.right() - 2.5, cy + gh));
			}

			// Draw root key amber diamond on keyboard strip under pitchKeycenter
			if (r.pitchKeycenter >= 12 && r.pitchKeycenter <= 108)
			{
				const double rx = grid.left()
					+ ((static_cast<double>(r.pitchKeycenter) + 0.5 - kZoneMinKey) / (kZoneMaxKey - kZoneMinKey)) * grid.width();
				const double ry = kbRect.center().y();
				QPolygonF diamond;
				diamond << QPointF(rx, ry - 4.5) << QPointF(rx + 4.0, ry)
						<< QPointF(rx, ry + 4.5) << QPointF(rx - 4.0, ry);
				p.setPen(QPen(QColor(15, 23, 42), 1.0));
				p.setBrush(QColor(251, 191, 36));
				p.drawPolygon(diamond);
			}
		}
	};

	for (int i = 0; i < nRegions; ++i)
	{
		if (i != m_selectedRegion) { drawOne(i); }
	}
	if (m_selectedRegion >= 0 && m_selectedRegion < nRegions)
	{
		drawOne(m_selectedRegion);
	}
}

// ============================================================================
// ZoneWaveformWidget - Selected Region Waveform & Draggable Loop Editor
// ============================================================================

ZoneWaveformWidget::ZoneWaveformWidget(MultiSamplerInstrument* inst, QWidget* parent)
	: QWidget(parent)
	, m_inst(inst)
{
	setMinimumHeight(92);
	setMouseTracking(true);
	setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
	setToolTip(tr("Drag green L / R handles to adjust sample loop points"));
}

void ZoneWaveformWidget::setInstrument(MultiSamplerInstrument* inst)
{
	m_inst = inst;
	m_dragHandle = LoopHandle::None;
	m_hoverHandle = LoopHandle::None;
	update();
}

void ZoneWaveformWidget::setRegionIndex(int regionIndex)
{
	m_regionIndex = regionIndex;
	update();
}

ZoneWaveformWidget::LoopHandle ZoneWaveformWidget::hitTestLoopHandle(const QPointF& pos) const
{
	if (!m_inst) { return LoopHandle::None; }
	const auto patch = m_inst->activePatchShared();
	if (!patch || patch->regions.empty()) { return LoopHandle::None; }

	const int idx = std::clamp(m_regionIndex, 0, static_cast<int>(patch->regions.size()) - 1);
	const auto& reg = patch->regions[static_cast<size_t>(idx)];
	if (reg.sampleIndex < 0 || reg.sampleIndex >= static_cast<int>(patch->samples.size())) { return LoopHandle::None; }
	const auto* samp = patch->samples[static_cast<size_t>(reg.sampleIndex)].get();
	if (!samp || samp->numFrames <= 0) { return LoopHandle::None; }

	const int loopS = (reg.loopStart >= 0) ? reg.loopStart : samp->embeddedLoopStart;
	const int loopE = (reg.loopEnd > 0) ? reg.loopEnd : samp->embeddedLoopEnd;
	if (loopS < 0 || loopE <= loopS) { return LoopHandle::None; }

	const QRectF area = rect().adjusted(4.5, 4.5, -4.5, -4.5);
	const double lx1 = area.left() + (static_cast<double>(loopS) / samp->numFrames) * area.width();
	const double lx2 = area.left() + (static_cast<double>(std::min(loopE, samp->numFrames)) / samp->numFrames) * area.width();
	if (std::abs(pos.x() - lx1) <= 6.0) { return LoopHandle::Start; }
	if (std::abs(pos.x() - lx2) <= 6.0) { return LoopHandle::End; }
	return LoopHandle::None;
}

void ZoneWaveformWidget::mousePressEvent(QMouseEvent* event)
{
	if (event->button() != Qt::LeftButton)
	{
		QWidget::mousePressEvent(event);
		return;
	}
	m_dragHandle = hitTestLoopHandle(event->position());
	if (m_dragHandle != LoopHandle::None)
	{
		setCursor(Qt::SizeHorCursor);
		event->accept();
		return;
	}
	QWidget::mousePressEvent(event);
}

void ZoneWaveformWidget::mouseMoveEvent(QMouseEvent* event)
{
	if (m_dragHandle == LoopHandle::None)
	{
		const LoopHandle hh = hitTestLoopHandle(event->position());
		if (hh != m_hoverHandle)
		{
			m_hoverHandle = hh;
			setCursor(hh != LoopHandle::None ? Qt::SizeHorCursor : Qt::ArrowCursor);
			update();
		}
		QWidget::mouseMoveEvent(event);
		return;
	}

	if (!m_inst || !(event->buttons() & Qt::LeftButton))
	{
		m_dragHandle = LoopHandle::None;
		return;
	}

	const auto patch = m_inst->activePatchShared();
	if (!patch || patch->regions.empty()) { return; }
	const int idx = std::clamp(m_regionIndex, 0, static_cast<int>(patch->regions.size()) - 1);
	MultiSamplerRegion reg = patch->regions[static_cast<size_t>(idx)];
	if (reg.sampleIndex < 0 || reg.sampleIndex >= static_cast<int>(patch->samples.size())) { return; }
	const auto* samp = patch->samples[static_cast<size_t>(reg.sampleIndex)].get();
	if (!samp || samp->numFrames <= 32) { return; }

	const QRectF area = rect().adjusted(4.5, 4.5, -4.5, -4.5);
	const double norm = std::clamp((event->position().x() - area.left()) / std::max(1.0, area.width()), 0.0, 1.0);
	const int frame = std::clamp(static_cast<int>(std::lround(norm * samp->numFrames)), 0, samp->numFrames);

	int curS = (reg.loopStart >= 0) ? reg.loopStart : samp->embeddedLoopStart;
	int curE = (reg.loopEnd > 0) ? reg.loopEnd : samp->embeddedLoopEnd;
	if (curS < 0 || curE <= curS)
	{
		curS = samp->numFrames / 4;
		curE = (samp->numFrames * 85) / 100;
	}

	if (m_dragHandle == LoopHandle::Start)
	{
		reg.loopStart = std::clamp(frame, 0, std::max(0, curE - 32));
		reg.loopEnd = curE;
	}
	else if (m_dragHandle == LoopHandle::End)
	{
		reg.loopStart = curS;
		reg.loopEnd = std::clamp(frame, std::min(samp->numFrames, curS + 32), samp->numFrames);
	}
	if (reg.loopMode != SfzLoopMode::LoopContinuous && reg.loopMode != SfzLoopMode::LoopSustain)
	{
		reg.loopMode = SfzLoopMode::LoopContinuous;
	}

	m_inst->updateRegion(idx, reg);
	update();
	event->accept();
}

void ZoneWaveformWidget::mouseReleaseEvent(QMouseEvent* event)
{
	if (m_dragHandle != LoopHandle::None)
	{
		m_dragHandle = LoopHandle::None;
		setCursor(hitTestLoopHandle(event->position()) != LoopHandle::None ? Qt::SizeHorCursor : Qt::ArrowCursor);
	}
	QWidget::mouseReleaseEvent(event);
}

void ZoneWaveformWidget::paintEvent(QPaintEvent*)
{
	QPainter p(this);
	p.setRenderHint(QPainter::Antialiasing, true);

	const QRectF box = rect().adjusted(0.5, 0.5, -0.5, -0.5);
	p.setPen(QPen(QColor(38, 50, 69), 1.0));
	p.setBrush(QColor(10, 14, 21));
	p.drawRoundedRect(box, 5, 5);

	if (!m_inst) { return; }
	const auto patch = m_inst->activePatchShared();
	if (!patch || patch->regions.empty()) { return; }

	const int idx = std::clamp(m_regionIndex, 0, static_cast<int>(patch->regions.size()) - 1);
	const auto& reg = patch->regions[static_cast<size_t>(idx)];
	if (reg.sampleIndex < 0 || reg.sampleIndex >= static_cast<int>(patch->samples.size())) { return; }
	const auto* sampPtr = patch->samples[static_cast<size_t>(reg.sampleIndex)].get();
	if (!sampPtr || sampPtr->numFrames <= 0) { return; }
	const auto& samp = *sampPtr;

	const QRectF area = box.adjusted(4.0, 4.0, -4.0, -4.0);
	const double midY = area.center().y();
	const double halfH = area.height() * 0.45;

	// Waveform peaks
	const int cols = std::max(16, static_cast<int>(area.width()));
	p.setPen(QPen(QColor(56, 189, 248, 200), 1.1));
	constexpr float kInv = 1.0f / 32768.0f;
	for (int x = 0; x < cols; ++x)
	{
		const int f0 = static_cast<int>((static_cast<int64_t>(x) * samp.numFrames) / cols);
		const int f1 = std::min(samp.numFrames,
			static_cast<int>((static_cast<int64_t>(x + 1) * samp.numFrames) / cols) + 1);
		float peak = 0.0f;
		const int step = std::max(1, (f1 - f0) / 16);
		for (int f = f0; f < f1; f += step)
		{
			const float sL = std::abs(static_cast<float>(samp.pcm[static_cast<size_t>(f) * 2]) * kInv);
			const float sR = std::abs(static_cast<float>(samp.pcm[static_cast<size_t>(f) * 2 + 1]) * kInv);
			peak = std::max(peak, std::max(sL, sR));
		}
		const double px = area.left() + x;
		const double ph = std::max(1.0, static_cast<double>(peak) * halfH);
		p.drawLine(QPointF(px, midY - ph), QPointF(px, midY + ph));
	}

	// Loop range highlight + draggable L / R handles
	const int loopS = (reg.loopStart >= 0) ? reg.loopStart : samp.embeddedLoopStart;
	const int loopE = (reg.loopEnd > 0) ? reg.loopEnd : samp.embeddedLoopEnd;
	if (loopS >= 0 && loopE > loopS && samp.numFrames > 0)
	{
		const double lx1 = area.left() + (static_cast<double>(loopS) / samp.numFrames) * area.width();
		const double lx2 = area.left() + (static_cast<double>(std::min(loopE, samp.numFrames)) / samp.numFrames) * area.width();
		p.setPen(Qt::NoPen);
		p.setBrush(QColor(16, 185, 129, 36));
		p.drawRect(QRectF(lx1, area.top(), std::max(2.0, lx2 - lx1), area.height()));

		const bool hiL = (m_dragHandle == LoopHandle::Start || m_hoverHandle == LoopHandle::Start);
		const bool hiR = (m_dragHandle == LoopHandle::End || m_hoverHandle == LoopHandle::End);

		p.setPen(QPen(hiL ? QColor(110, 231, 183) : QColor(16, 185, 129, 210), hiL ? 2.0 : 1.4));
		p.drawLine(QPointF(lx1, area.top()), QPointF(lx1, area.bottom()));
		p.setPen(QPen(hiR ? QColor(110, 231, 183) : QColor(16, 185, 129, 210), hiR ? 2.0 : 1.4));
		p.drawLine(QPointF(lx2, area.top()), QPointF(lx2, area.bottom()));

		QFont tagFont = p.font();
		tagFont.setPointSize(7);
		tagFont.setBold(true);
		p.setFont(tagFont);

		const QRectF tagL(lx1, area.top(), 11.0, 12.0);
		p.setPen(Qt::NoPen);
		p.setBrush(hiL ? QColor(110, 231, 183) : QColor(16, 185, 129));
		p.drawRoundedRect(tagL, 2.0, 2.0);
		p.setPen(QColor(10, 14, 21));
		p.drawText(tagL, Qt::AlignCenter, QStringLiteral("L"));

		const QRectF tagR(std::max(area.left(), lx2 - 11.0), area.top(), 11.0, 12.0);
		p.setPen(Qt::NoPen);
		p.setBrush(hiR ? QColor(110, 231, 183) : QColor(16, 185, 129));
		p.drawRoundedRect(tagR, 2.0, 2.0);
		p.setPen(QColor(10, 14, 21));
		p.drawText(tagR, Qt::AlignCenter, QStringLiteral("R"));
	}
}

// ============================================================================
// MultiSamplerView
// ============================================================================

MultiSamplerView::MultiSamplerView(MultiSamplerInstrument* inst, QWidget* parent)
	: InstrumentView(inst, parent)
	, m_inst(inst)
{
	setObjectName(QStringLiteral("MultiSamplerRoot"));
	setAttribute(Qt::WA_StyledBackground, true);
	setFixedSize(kUiWidth, kUiHeight);
	setStyleSheet(QStringLiteral(
		"#MultiSamplerRoot { background: #12161f; color: #e2e8f0; }"
		"#MultiSamplerRoot QLabel { background: transparent; color: #e2e8f0; border: none; }"
		"#MultiSamplerRoot QFrame#MSCard { background: #171e2b; border: 1px solid #263245; border-radius: 6px; }"
		"#MultiSamplerRoot QLabel#sectionHdr { color: #94a3b8; font-size: 9px; font-weight: bold; letter-spacing: 0.9px; }"
		"#MultiSamplerRoot QComboBox { background: #0f141e; color: #e2e8f0; border: 1px solid #334155; border-radius: 4px; "
		"padding: 1px 5px; font-size: 9px; min-height: 19px; }"
		"#MultiSamplerRoot QComboBox::drop-down { border: none; width: 14px; }"
		"#MultiSamplerRoot QComboBox QAbstractItemView { background: #171e2b; color: #e2e8f0; selection-background-color: #0284c7; }"
		"#MultiSamplerRoot QPushButton { background: #1e2736; color: #cbd5e1; border: 1px solid #334155; border-radius: 4px; "
		"padding: 2px 6px; font-size: 9px; font-weight: bold; }"
		"#MultiSamplerRoot QPushButton:hover { background: #293548; color: #f8fafc; border-color: #38bdf8; }"
		"#MultiSamplerRoot QPushButton:checked { background: #0284c7; color: #f8fafc; border-color: #38bdf8; }"
		"#MultiSamplerRoot QPushButton:disabled { background: #141a25; color: #475569; border-color: #1e293b; }"
		"#MultiSamplerRoot QPushButton.amberBtn:checked { background: #d97706; color: #0f172a; border-color: #fbbf24; }"
		"#MultiSamplerRoot QSpinBox, #MultiSamplerRoot QDoubleSpinBox { background: #0f141e; color: #e2e8f0; border: 1px solid #334155; "
		"border-radius: 3px; padding: 0px 3px; font-size: 9px; }"));

	auto* root = new QVBoxLayout(this);
	root->setContentsMargins(9, 7, 9, 8);
	root->setSpacing(6);

	auto makeKnob = [](QWidget* pWidget, FloatModel* m, const QString& label, const QString& unit) -> Knob* {
		auto* k = new Knob(KnobType::Bright26, label, pWidget);
		if (m) { k->setModel(m); }
		k->setHintText(label + QStringLiteral(":"), unit);
		return k;
	};

	// =========================================================================
	// Header Bar: Title | Library Picker | Load .sfz / + Samples / Get Kits | View Tabs | MIDI Map
	// =========================================================================
	auto* hdrRow = new QHBoxLayout();
	hdrRow->setSpacing(4);

	auto* title = new QLabel(tr("MULTISAMPLER"), this);
	title->setStyleSheet(QStringLiteral("color: #38bdf8; font-size: 12px; font-weight: bold; letter-spacing: 0.5px;"));
	hdrRow->addWidget(title);

	m_libraryCombo = new QComboBox(this);
	m_libraryCombo->setFixedWidth(130);
	m_libraryCombo->setToolTip(tr("Select Built-in Acoustic Kit or an installed SFZ library"));
	connect(m_libraryCombo, qOverload<int>(&QComboBox::activated), this, [this](int idx) {
		if (!m_inst || idx < 0) { return; }
		const QString path = m_libraryCombo->itemData(idx).toString();
		if (path == QStringLiteral("__custom__")) { return; }
		if (path.isEmpty())
		{
			m_inst->loadStarterKit();
		}
		else
		{
			QString err;
			if (!m_inst->loadSfzFile(path, &err))
			{
				showStatusToast(err.isEmpty() ? tr("Failed to load %1").arg(QFileInfo(path).fileName()) : err, true);
				rebuildLibraryCombo();
			}
		}
	});
	hdrRow->addWidget(m_libraryCombo);

	auto* browseBtn = new QPushButton(tr("Load .sfz"), this);
	browseBtn->setFixedHeight(22);
	connect(browseBtn, &QPushButton::clicked, this, [this]() {
		if (!m_inst) { return; }
		const QString path = QFileDialog::getOpenFileName(
			this,
			tr("Open SFZ Instrument or Drum Kit"),
			ContentManager::defaultBaseDir() + QStringLiteral("/samples"),
			tr("SFZ Files (*.sfz);;Audio Files (*.wav *.flac *.ogg *.aiff);;All Files (*)"));
		if (!path.isEmpty())
		{
			QString err;
			const QFileInfo fi(path);
			const bool ok = (fi.suffix().compare(QStringLiteral("sfz"), Qt::CaseInsensitive) == 0)
				? m_inst->loadSfzFile(path, &err)
				: m_inst->loadSampleFiles({path}, &err);
			if (!ok)
			{
				showStatusToast(err.isEmpty() ? tr("Failed to load %1").arg(fi.fileName()) : err, true);
			}
			rebuildLibraryCombo();
		}
	});
	hdrRow->addWidget(browseBtn);

	auto* addSamplesHdrBtn = new QPushButton(tr("+ Samples"), this);
	addSamplesHdrBtn->setFixedHeight(22);
	addSamplesHdrBtn->setToolTip(tr("Add one or more .wav/.flac/.ogg/.aiff samples as zones in the Zone Map Editor"));
	connect(addSamplesHdrBtn, &QPushButton::clicked, this, [this]() {
		setActiveTab(1);
		promptAddSamples();
	});
	hdrRow->addWidget(addSamplesHdrBtn);

	auto* getKitsBtn = new QPushButton(tr("Get Kits..."), this);
	getKitsBtn->setFixedHeight(22);
	getKitsBtn->setToolTip(tr("Download free studio acoustic drums, grand pianos, & Rhodes packs in Content Manager"));
	connect(getKitsBtn, &QPushButton::clicked, this, [this]() {
		ContentManagerDialog dlg(this);
		dlg.selectCategory(QStringLiteral("sfz_pack"));
		dlg.exec();
		rebuildLibraryCombo();
	});
	hdrRow->addWidget(getKitsBtn);

	hdrRow->addStretch(1);

	m_midiMapCombo = new QComboBox(this);
	m_midiMapCombo->setFixedWidth(84);
	m_midiMapCombo->addItems({tr("GM / Roland"), tr("Alesis"), tr("Yamaha DTX"), tr("Custom")});
	m_midiMapCombo->setToolTip(tr("E-Drum hardware MIDI note mapping"));
	connect(m_midiMapCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
		if (m_inst && !m_updatingUi)
		{
			m_inst->midiMapModel().setValue(idx);
		}
	});
	hdrRow->addWidget(m_midiMapCombo);

	m_drumTabBtn = new QPushButton(tr("DRUM KIT"), this);
	m_drumTabBtn->setCheckable(true);
	m_drumTabBtn->setFixedHeight(22);
	connect(m_drumTabBtn, &QPushButton::clicked, this, [this]() { setActiveTab(0); });

	m_zoneTabBtn = new QPushButton(tr("ZONE MAP"), this);
	m_zoneTabBtn->setCheckable(true);
	m_zoneTabBtn->setFixedHeight(22);
	connect(m_zoneTabBtn, &QPushButton::clicked, this, [this]() { setActiveTab(1); });

	hdrRow->addWidget(m_drumTabBtn);
	hdrRow->addWidget(m_zoneTabBtn);

	m_statusBadge = new QLabel(QStringLiteral("0z · 0/%1v").arg(MultiSamplerDsp::kMaxVoices), this);
	m_statusBadge->setFixedHeight(22);
	m_statusBadge->setAlignment(Qt::AlignCenter);
	m_statusBadge->setStyleSheet(QStringLiteral(
		"background: #0f141e; color: #94a3b8; border: 1px solid #334155; border-radius: 4px; "
		"padding: 1px 5px; font-family: monospace; font-size: 9px;"));
	hdrRow->addWidget(m_statusBadge);
	root->addLayout(hdrRow);

	// =========================================================================
	// Stacked Pages: 0 = Drum Kit | 1 = Interactive Zone Map Editor
	// =========================================================================
	m_pages = new QStackedWidget(this);

	// --- Page 0: Drum Kit ---
	auto* drumPage = new QWidget(this);
	auto* drumLay = new QVBoxLayout(drumPage);
	drumLay->setContentsMargins(0, 0, 0, 0);
	drumLay->setSpacing(6);

	m_drumStage = new DrumKitStageWidget(inst, drumPage);
	drumLay->addWidget(m_drumStage);

	auto* drumBottom = new QHBoxLayout();
	drumBottom->setSpacing(8);

	// Left Card: Selected Piece Mix + 1-Click MIDI Learn
	auto* pieceCard = makeCard(drumPage);
	auto* pieceLay = new QVBoxLayout(pieceCard);
	pieceLay->setContentsMargins(9, 7, 9, 7);
	pieceLay->setSpacing(5);

	auto* pHdr = new QHBoxLayout();
	m_pieceNameLabel = new QLabel(tr("KICK"), pieceCard);
	m_pieceNameLabel->setStyleSheet(QStringLiteral("color: #38bdf8; font-size: 11px; font-weight: bold;"));
	m_pieceMapLabel = new QLabel(tr("Note: C2 (36)"), pieceCard);
	m_pieceMapLabel->setStyleSheet(QStringLiteral("color: #94a3b8; font-size: 9px; font-family: monospace;"));
	pHdr->addWidget(m_pieceNameLabel);
	pHdr->addSpacing(6);
	pHdr->addWidget(m_pieceMapLabel, 1);

	m_auditionPieceBtn = new QPushButton(tr("HIT"), pieceCard);
	m_auditionPieceBtn->setFixedHeight(20);
	connect(m_auditionPieceBtn, &QPushButton::clicked, this, [this]() {
		if (!m_inst) { return; }
		const auto piece = static_cast<DrumPiece>(std::clamp(m_inst->selectedPieceModel().value(), 0, MultiSamplerInstrument::kNumPieces - 1));
		const int key = m_inst->auditionKeyForPiece(piece);
		if (key >= 0) { m_inst->triggerAudition(key, 112); }
	});
	pHdr->addWidget(m_auditionPieceBtn);

	m_midiLearnBtn = new QPushButton(tr("MIDI LEARN"), pieceCard);
	m_midiLearnBtn->setCheckable(true);
	m_midiLearnBtn->setProperty("class", QStringLiteral("amberBtn"));
	m_midiLearnBtn->setFixedHeight(20);
	connect(m_midiLearnBtn, &QPushButton::clicked, this, [this](bool checked) {
		if (!m_inst) { return; }
		const auto piece = static_cast<DrumPiece>(std::clamp(m_inst->selectedPieceModel().value(), 0, MultiSamplerInstrument::kNumPieces - 1));
		if (checked) { m_inst->startMidiLearn(piece); }
		else { m_inst->cancelMidiLearn(); }
		if (m_drumStage) { m_drumStage->update(); }
	});
	pHdr->addWidget(m_midiLearnBtn);

	m_pieceMuteBtn = new QPushButton(tr("MUTE"), pieceCard);
	m_pieceMuteBtn->setCheckable(true);
	m_pieceMuteBtn->setProperty("class", QStringLiteral("amberBtn"));
	m_pieceMuteBtn->setFixedHeight(20);
	connect(m_pieceMuteBtn, &QPushButton::toggled, this, [this](bool m) {
		if (!m_inst || m_updatingUi) { return; }
		const int pIdx = std::clamp(m_inst->selectedPieceModel().value(), 0, MultiSamplerInstrument::kNumPieces - 1);
		m_inst->pieceModels(pIdx).mute->setValue(m);
		if (m_drumStage) { m_drumStage->update(); }
	});
	pHdr->addWidget(m_pieceMuteBtn);
	pieceLay->addLayout(pHdr);

	auto* pKnobs = new QHBoxLayout();
	pKnobs->setSpacing(16);
	m_pieceLevelKnob = makeKnob(pieceCard, nullptr, tr("LEVEL"), QStringLiteral(" dB"));
	m_piecePanKnob = makeKnob(pieceCard, nullptr, tr("PAN"), QStringLiteral("%"));
	m_pieceTuneKnob = makeKnob(pieceCard, nullptr, tr("TUNE"), QStringLiteral(" st"));
	pKnobs->addStretch(1);
	pKnobs->addWidget(m_pieceLevelKnob);
	pKnobs->addWidget(m_piecePanKnob);
	pKnobs->addWidget(m_pieceTuneKnob);
	pKnobs->addStretch(1);
	pieceLay->addStretch(1);
	pieceLay->addLayout(pKnobs);
	pieceLay->addStretch(1);
	drumBottom->addWidget(pieceCard, 1);

	// Right Card: Organic Acoustic Polish & E-Drum Feel
	auto* feelCard = makeCard(drumPage);
	feelCard->setFixedWidth(416);
	auto* feelLay = new QVBoxLayout(feelCard);
	feelLay->setContentsMargins(9, 7, 9, 7);
	feelLay->setSpacing(5);

	auto* feelHdr = new QHBoxLayout();
	auto* fTitle = new QLabel(tr("ACOUSTIC FEEL & MIX"), feelCard);
	fTitle->setObjectName(QStringLiteral("sectionHdr"));
	feelHdr->addWidget(fTitle);
	feelHdr->addStretch(1);

	m_cc4Readout = new QLabel(tr("CC4 HAT: OPEN"), feelCard);
	m_cc4Readout->setFixedHeight(19);
	m_cc4Readout->setAlignment(Qt::AlignCenter);
	m_cc4Readout->setStyleSheet(QStringLiteral(
		"background: #0f141e; color: #38bdf8; border: 1px solid #334155; border-radius: 3px; "
		"padding: 1px 5px; font-family: monospace; font-size: 8px;"));
	feelHdr->addWidget(m_cc4Readout);

	m_chokeLed = new QLabel(tr("CHOKE"), feelCard);
	m_chokeLed->setFixedHeight(19);
	m_chokeLed->setAlignment(Qt::AlignCenter);
	m_chokeLed->setStyleSheet(QStringLiteral(
		"background: #0f141e; color: #475569; border: 1px solid #334155; border-radius: 3px; "
		"padding: 1px 5px; font-size: 8px; font-weight: bold;"));
	feelHdr->addWidget(m_chokeLed);
	feelLay->addLayout(feelHdr);

	auto* curveRow = new QHBoxLayout();
	curveRow->setSpacing(4);
	curveRow->addWidget(makeTinyLabel(tr("PAD CURVE:"), feelCard));
	static constexpr std::array<const char*, 4> kCurveLabels = {"SOFT", "NATURAL", "PUNCHY", "HEAVY"};
	for (int i = 0; i < 4; ++i)
	{
		auto* b = new QPushButton(QString::fromLatin1(kCurveLabels[i]), feelCard);
		b->setCheckable(true);
		b->setFixedHeight(19);
		connect(b, &QPushButton::clicked, this, [this, i]() {
			if (m_inst) { m_inst->velCurveModel().setValue(i); syncFromModels(); }
		});
		m_velCurveBtns[i] = b;
		curveRow->addWidget(b);
	}
	feelLay->addLayout(curveRow);
	feelLay->addStretch(1);

	auto* fKnobs = new QHBoxLayout();
	fKnobs->setSpacing(14);
	m_humanizeKnob = makeKnob(feelCard, &inst->humanizeModel(), tr("HUMANIZE"), QStringLiteral("%"));
	m_punchKnob = makeKnob(feelCard, &inst->punchModel(), tr("PUNCH"), QStringLiteral("%"));
	m_roomKnob = makeKnob(feelCard, &inst->roomModel(), tr("ROOM"), QStringLiteral("%"));
	m_outputGainKnob = makeKnob(feelCard, &inst->outputGainModel(), tr("OUT GAIN"), QStringLiteral(" dB"));
	fKnobs->addStretch(1);
	fKnobs->addWidget(m_humanizeKnob);
	fKnobs->addWidget(m_punchKnob);
	fKnobs->addWidget(m_roomKnob);
	fKnobs->addWidget(m_outputGainKnob);
	fKnobs->addStretch(1);
	feelLay->addLayout(fKnobs);
	feelLay->addStretch(1);
	drumBottom->addWidget(feelCard);

	drumLay->addLayout(drumBottom);
	m_pages->addWidget(drumPage);

	// --- Page 1: Interactive Zone Map Editor & Synth Shaping ---
	auto* zonePage = new QWidget(this);
	auto* zoneLay = new QVBoxLayout(zonePage);
	zoneLay->setContentsMargins(0, 0, 0, 0);
	zoneLay->setSpacing(6);

	m_zoneMap = new ZoneMapWidget(inst, zonePage);
	zoneLay->addWidget(m_zoneMap);

	// Middle Card: Selected Zone Inspector & Patch Actions
	auto* zoneEditCard = makeCard(zonePage);
	auto* zeLay = new QVBoxLayout(zoneEditCard);
	zeLay->setContentsMargins(8, 5, 8, 5);
	zeLay->setSpacing(5);

	auto* zeTopRow = new QHBoxLayout();
	zeTopRow->setSpacing(4);

	m_zoneMetaLabel = new QLabel(tr("Click a zone above or drop .wav/.flac/.sfz"), zoneEditCard);
	m_zoneMetaLabel->setFixedHeight(20);
	m_zoneMetaLabel->setStyleSheet(QStringLiteral("color: #cbd5e1; font-size: 9px; font-family: monospace;"));
	zeTopRow->addWidget(m_zoneMetaLabel, 1);

	auto* newPatchBtn = new QPushButton(tr("New"), zoneEditCard);
	newPatchBtn->setFixedHeight(20);
	newPatchBtn->setToolTip(tr("Start a blank custom multisample patch"));
	connect(newPatchBtn, &QPushButton::clicked, this, [this]() {
		if (!m_inst) { return; }
		m_inst->createEmptyPatch();
		setActiveTab(1);
	});
	zeTopRow->addWidget(newPatchBtn);

	auto* addZoneBtn = new QPushButton(tr("+ Add"), zoneEditCard);
	addZoneBtn->setFixedHeight(20);
	addZoneBtn->setToolTip(tr("Add sample file(s) as new zones"));
	connect(addZoneBtn, &QPushButton::clicked, this, [this]() { promptAddSamples(); });
	zeTopRow->addWidget(addZoneBtn);

	m_swapSampleBtn = new QPushButton(tr("Swap"), zoneEditCard);
	m_swapSampleBtn->setFixedHeight(20);
	m_swapSampleBtn->setToolTip(tr("Replace the audio file of the selected zone"));
	connect(m_swapSampleBtn, &QPushButton::clicked, this, [this]() {
		if (m_zoneMap) { promptReplaceSample(m_zoneMap->selectedRegionIndex()); }
	});
	zeTopRow->addWidget(m_swapSampleBtn);

	m_dupZoneBtn = new QPushButton(tr("Dup"), zoneEditCard);
	m_dupZoneBtn->setFixedHeight(20);
	m_dupZoneBtn->setToolTip(tr("Duplicate selected zone"));
	connect(m_dupZoneBtn, &QPushButton::clicked, this, [this]() {
		if (!m_inst || !m_zoneMap) { return; }
		const int idx = m_inst->duplicateRegion(m_zoneMap->selectedRegionIndex());
		if (idx >= 0) { m_zoneMap->setSelectedRegionIndex(idx); }
	});
	zeTopRow->addWidget(m_dupZoneBtn);

	m_delZoneBtn = new QPushButton(tr("Del"), zoneEditCard);
	m_delZoneBtn->setFixedHeight(20);
	m_delZoneBtn->setToolTip(tr("Delete selected zone (Del)"));
	connect(m_delZoneBtn, &QPushButton::clicked, this, [this]() {
		if (!m_inst || !m_zoneMap) { return; }
		const int cur = m_zoneMap->selectedRegionIndex();
		if (m_inst->deleteRegion(cur))
		{
			const int rem = m_inst->activeRegionCount();
			m_zoneMap->setSelectedRegionIndex(std::max(0, std::min(cur, rem - 1)));
		}
	});
	zeTopRow->addWidget(m_delZoneBtn);

	m_spreadBtn = new QPushButton(tr("Spread"), zoneEditCard);
	m_spreadBtn->setFixedHeight(20);
	m_spreadBtn->setToolTip(tr("Auto-spread all zones smoothly across the keyboard based on their root notes"));
	connect(m_spreadBtn, &QPushButton::clicked, this, [this]() {
		if (m_inst && m_inst->autoSpreadRegionKeys())
		{
			showStatusToast(tr("Spread zones across keyboard"));
		}
	});
	zeTopRow->addWidget(m_spreadBtn);

	m_exportBtn = new QPushButton(tr("Export .sfz..."), zoneEditCard);
	m_exportBtn->setFixedHeight(20);
	m_exportBtn->setToolTip(tr("Save the current (or edited) multisample patch as a portable .sfz file"));
	connect(m_exportBtn, &QPushButton::clicked, this, [this]() {
		if (!m_inst) { return; }
		QString defaultName = m_inst->currentPatchName().simplified();
		defaultName.replace(QLatin1Char(' '), QLatin1Char('_'));
		if (defaultName.isEmpty()) { defaultName = QStringLiteral("custom_instrument"); }
		const QString out = QFileDialog::getSaveFileName(
			this,
			tr("Export MultiSampler Patch as SFZ"),
			QDir::homePath() + QLatin1Char('/') + defaultName + QStringLiteral(".sfz"),
			tr("SFZ Files (*.sfz)"));
		if (out.isEmpty()) { return; }
		QString err;
		if (m_inst->exportCurrentSfz(out, &err))
		{
			showStatusToast(tr("Exported %1").arg(QFileInfo(out).fileName()));
			rebuildLibraryCombo();
		}
		else
		{
			QMessageBox::warning(this, tr("Export SFZ Failed"), err.isEmpty() ? tr("Unable to write SFZ file.") : err);
		}
	});
	zeTopRow->addWidget(m_exportBtn);
	zeLay->addLayout(zeTopRow);

	// Row 2: Per-Zone Parameters (Lo/Hi/Root, Vel Lo-Hi, Loop Mode, Vol, Pan, Tune)
	auto* zeParamRow = new QHBoxLayout();
	zeParamRow->setSpacing(4);

	m_zoneLoKeySpin = new NoteSpinBox(zoneEditCard);
	m_zoneLoKeySpin->setToolTip(tr("Zone lowest MIDI key (lokey)"));
	m_zoneHiKeySpin = new NoteSpinBox(zoneEditCard);
	m_zoneHiKeySpin->setToolTip(tr("Zone highest MIDI key (hikey)"));
	m_zoneRootSpin = new NoteSpinBox(zoneEditCard);
	m_zoneRootSpin->setToolTip(tr("Zone natural pitch root key (pitch_keycenter)"));

	m_zoneLoVelSpin = new QSpinBox(zoneEditCard);
	m_zoneLoVelSpin->setRange(1, 127);
	m_zoneLoVelSpin->setFixedSize(44, 20);
	m_zoneLoVelSpin->setToolTip(tr("Minimum MIDI velocity (lovel)"));

	m_zoneHiVelSpin = new QSpinBox(zoneEditCard);
	m_zoneHiVelSpin->setRange(1, 127);
	m_zoneHiVelSpin->setFixedSize(44, 20);
	m_zoneHiVelSpin->setToolTip(tr("Maximum MIDI velocity (hivel)"));

	m_zoneLoopCombo = new QComboBox(zoneEditCard);
	m_zoneLoopCombo->addItems({tr("Off"), tr("One-Shot"), tr("Continuous"), tr("Sustain")});
	m_zoneLoopCombo->setFixedWidth(78);
	m_zoneLoopCombo->setToolTip(tr("Zone playback / loop mode"));

	m_zoneVolSpin = new QDoubleSpinBox(zoneEditCard);
	m_zoneVolSpin->setRange(-24.0, 12.0);
	m_zoneVolSpin->setSingleStep(0.5);
	m_zoneVolSpin->setDecimals(1);
	m_zoneVolSpin->setSuffix(tr("dB"));
	m_zoneVolSpin->setFixedSize(62, 20);
	m_zoneVolSpin->setToolTip(tr("Zone gain offset (volume)"));

	m_zonePanSpin = new QSpinBox(zoneEditCard);
	m_zonePanSpin->setRange(-100, 100);
	m_zonePanSpin->setFixedSize(48, 20);
	m_zonePanSpin->setToolTip(tr("Zone stereo pan (-100 L .. +100 R)"));

	m_zoneTuneSpin = new QSpinBox(zoneEditCard);
	m_zoneTuneSpin->setRange(-1200, 1200);
	m_zoneTuneSpin->setSingleStep(10);
	m_zoneTuneSpin->setSuffix(tr("c"));
	m_zoneTuneSpin->setFixedSize(58, 20);
	m_zoneTuneSpin->setToolTip(tr("Zone fine tuning in cents"));

	zeParamRow->addWidget(makeTinyLabel(tr("LO"), zoneEditCard));
	zeParamRow->addWidget(m_zoneLoKeySpin);
	zeParamRow->addWidget(makeTinyLabel(tr("HI"), zoneEditCard));
	zeParamRow->addWidget(m_zoneHiKeySpin);
	zeParamRow->addWidget(makeTinyLabel(tr("ROOT"), zoneEditCard));
	zeParamRow->addWidget(m_zoneRootSpin);
	zeParamRow->addSpacing(4);
	zeParamRow->addWidget(makeTinyLabel(tr("VEL"), zoneEditCard));
	zeParamRow->addWidget(m_zoneLoVelSpin);
	zeParamRow->addWidget(makeTinyLabel(QStringLiteral("-"), zoneEditCard));
	zeParamRow->addWidget(m_zoneHiVelSpin);
	zeParamRow->addSpacing(4);
	zeParamRow->addWidget(makeTinyLabel(tr("LOOP"), zoneEditCard));
	zeParamRow->addWidget(m_zoneLoopCombo);
	zeParamRow->addSpacing(4);
	zeParamRow->addWidget(makeTinyLabel(tr("VOL"), zoneEditCard));
	zeParamRow->addWidget(m_zoneVolSpin);
	zeParamRow->addWidget(makeTinyLabel(tr("PAN"), zoneEditCard));
	zeParamRow->addWidget(m_zonePanSpin);
	zeParamRow->addWidget(makeTinyLabel(tr("TUNE"), zoneEditCard));
	zeParamRow->addWidget(m_zoneTuneSpin);
	zeParamRow->addStretch(1);
	zeLay->addLayout(zeParamRow);

	zoneLay->addWidget(zoneEditCard);

	auto connectZoneSpin = [this](auto* w) {
		connect(w, qOverload<int>(&QSpinBox::valueChanged), this, [this](int) {
			if (!m_updatingUi) { applyZoneInspectorEdits(); }
		});
	};
	connectZoneSpin(m_zoneLoKeySpin);
	connectZoneSpin(m_zoneHiKeySpin);
	connectZoneSpin(m_zoneRootSpin);
	connectZoneSpin(m_zoneLoVelSpin);
	connectZoneSpin(m_zoneHiVelSpin);
	connectZoneSpin(m_zonePanSpin);
	connectZoneSpin(m_zoneTuneSpin);
	connect(m_zoneVolSpin, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [this](double) {
		if (!m_updatingUi) { applyZoneInspectorEdits(); }
	});
	connect(m_zoneLoopCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int) {
		if (!m_updatingUi) { applyZoneInspectorEdits(); }
	});

	// Bottom Row: Waveform & Loop Editor (Left) | Envelope & Filter Shaper (Right)
	auto* zoneBottom = new QHBoxLayout();
	zoneBottom->setSpacing(8);

	auto* waveCard = makeCard(zonePage);
	auto* waveLay = new QVBoxLayout(waveCard);
	waveLay->setContentsMargins(8, 6, 8, 6);
	waveLay->setSpacing(4);

	auto* wHdr = new QHBoxLayout();
	auto* wTitle = new QLabel(tr("WAVEFORM & LOOP"), waveCard);
	wTitle->setObjectName(QStringLiteral("sectionHdr"));
	wHdr->addWidget(wTitle);

	m_loopInfoLabel = new QLabel(tr("No loop"), waveCard);
	m_loopInfoLabel->setStyleSheet(QStringLiteral("color: #64748b; font-size: 8px; font-family: monospace;"));
	wHdr->addSpacing(6);
	wHdr->addWidget(m_loopInfoLabel, 1);

	m_autoLoopBtn = new QPushButton(tr("Set Loop"), waveCard);
	m_autoLoopBtn->setFixedHeight(19);
	m_autoLoopBtn->setToolTip(tr("Toggle loop points for the selected zone (drag green L/R handles on waveform to fine-tune)"));
	connect(m_autoLoopBtn, &QPushButton::clicked, this, [this]() {
		if (!m_inst || !m_zoneMap) { return; }
		const auto patch = m_inst->activePatchShared();
		const int idx = m_zoneMap->selectedRegionIndex();
		if (!patch || idx < 0 || idx >= static_cast<int>(patch->regions.size())) { return; }
		MultiSamplerRegion r = patch->regions[static_cast<size_t>(idx)];
		if (r.sampleIndex < 0 || r.sampleIndex >= static_cast<int>(patch->samples.size())) { return; }
		const auto* samp = patch->samples[static_cast<size_t>(r.sampleIndex)].get();
		if (!samp || samp->numFrames <= 64) { return; }

		const bool isLooping = (r.loopMode == SfzLoopMode::LoopContinuous || r.loopMode == SfzLoopMode::LoopSustain);
		if (isLooping)
		{
			r.loopMode = SfzLoopMode::NoLoop;
			r.loopStart = -1;
			r.loopEnd = -1;
		}
		else
		{
			r.loopMode = SfzLoopMode::LoopContinuous;
			if (r.loopStart < 0 || r.loopEnd <= r.loopStart)
			{
				if (samp->embeddedLoopStart >= 0 && samp->embeddedLoopEnd > samp->embeddedLoopStart)
				{
					r.loopStart = samp->embeddedLoopStart;
					r.loopEnd = samp->embeddedLoopEnd;
				}
				else
				{
					r.loopStart = samp->numFrames / 4;
					r.loopEnd = (samp->numFrames * 85) / 100;
				}
			}
		}
		m_inst->updateRegion(idx, r);
	});
	wHdr->addWidget(m_autoLoopBtn);
	waveLay->addLayout(wHdr);

	m_waveform = new ZoneWaveformWidget(inst, waveCard);
	waveLay->addWidget(m_waveform, 1);
	zoneBottom->addWidget(waveCard, 1);

	// Right Card: AHDSR + Filter Shaping
	auto* synthCard = makeCard(zonePage);
	synthCard->setFixedWidth(388);
	auto* synthLay = new QVBoxLayout(synthCard);
	synthLay->setContentsMargins(9, 6, 9, 6);
	synthLay->setSpacing(5);

	auto* sHdr = new QHBoxLayout();
	auto* sTitle = new QLabel(tr("ENVELOPE & FILTER SHAPER"), synthCard);
	sTitle->setObjectName(QStringLiteral("sectionHdr"));
	sHdr->addWidget(sTitle);
	sHdr->addStretch(1);

	sHdr->addWidget(makeTinyLabel(tr("BEND:"), synthCard));
	m_bendSpin = new QSpinBox(synthCard);
	m_bendSpin->setRange(1, 24);
	m_bendSpin->setSuffix(tr(" st"));
	m_bendSpin->setFixedHeight(19);
	m_bendSpin->setValue(inst->pitchBendRangeModel().value());
	connect(m_bendSpin, qOverload<int>(&QSpinBox::valueChanged), this, [this](int val) {
		if (m_inst && !m_updatingUi) { m_inst->pitchBendRangeModel().setValue(val); }
	});
	sHdr->addWidget(m_bendSpin);

	m_sustainLed = new QLabel(tr("CC64 SUSTAIN"), synthCard);
	m_sustainLed->setFixedHeight(19);
	m_sustainLed->setAlignment(Qt::AlignCenter);
	m_sustainLed->setStyleSheet(QStringLiteral(
		"background: #0f141e; color: #475569; border: 1px solid #334155; border-radius: 3px; "
		"padding: 1px 6px; font-size: 8px; font-weight: bold;"));
	sHdr->addWidget(m_sustainLed);
	synthLay->addLayout(sHdr);
	synthLay->addStretch(1);

	auto* sKnobs = new QHBoxLayout();
	sKnobs->setSpacing(10);
	m_attackKnob = makeKnob(synthCard, &inst->attackScaleModel(), tr("ATK"), QStringLiteral("x"));
	m_releaseKnob = makeKnob(synthCard, &inst->releaseScaleModel(), tr("REL"), QStringLiteral("x"));
	m_cutoffKnob = makeKnob(synthCard, &inst->filterCutoffModel(), tr("CUTOFF"), QStringLiteral(" Hz"));
	m_resoKnob = makeKnob(synthCard, &inst->filterResoModel(), tr("RESO"), QStringLiteral("%"));
	m_widthKnob = makeKnob(synthCard, &inst->widthModel(), tr("WIDTH"), QStringLiteral("%"));
	sKnobs->addStretch(1);
	sKnobs->addWidget(m_attackKnob);
	sKnobs->addWidget(m_releaseKnob);
	sKnobs->addWidget(m_cutoffKnob);
	sKnobs->addWidget(m_resoKnob);
	sKnobs->addWidget(m_widthKnob);
	sKnobs->addStretch(1);
	synthLay->addLayout(sKnobs);
	synthLay->addStretch(1);
	zoneBottom->addWidget(synthCard);

	zoneLay->addLayout(zoneBottom);
	m_pages->addWidget(zonePage);

	root->addWidget(m_pages, 1);

	// Connect ZoneMapWidget signals
	connect(m_zoneMap, &ZoneMapWidget::selectedRegionChanged, this, [this](int rIdx) {
		if (m_waveform) { m_waveform->setRegionIndex(rIdx); }
		syncZoneInspector();
	});
	connect(m_zoneMap, &ZoneMapWidget::addSamplesRequested, this, [this](int key, int vel) {
		promptAddSamples(key, vel);
	});
	connect(m_zoneMap, &ZoneMapWidget::replaceSampleRequested, this, [this](int rIdx) {
		promptReplaceSample(rIdx);
	});
	connect(m_zoneMap, &ZoneMapWidget::duplicateRegionRequested, this, [this](int rIdx) {
		if (!m_inst) { return; }
		const int idx = m_inst->duplicateRegion(rIdx);
		if (idx >= 0 && m_zoneMap) { m_zoneMap->setSelectedRegionIndex(idx); }
	});
	connect(m_zoneMap, &ZoneMapWidget::deleteRegionRequested, this, [this](int rIdx) {
		if (!m_inst || !m_zoneMap) { return; }
		if (m_inst->deleteRegion(rIdx))
		{
			const int rem = m_inst->activeRegionCount();
			m_zoneMap->setSelectedRegionIndex(std::max(0, std::min(rIdx, rem - 1)));
		}
	});
	connect(m_zoneMap, &ZoneMapWidget::autoSpreadRequested, this, [this]() {
		if (m_inst && m_inst->autoSpreadRegionKeys()) { showStatusToast(tr("Spread zones across keyboard")); }
	});
	connect(m_zoneMap, &ZoneMapWidget::fileLoadFailed, this, [this](const QString& msg) {
		showStatusToast(msg, true);
	});
	connect(m_drumStage, &DrumKitStageWidget::fileLoadFailed, this, [this](const QString& msg) {
		showStatusToast(msg, true);
	});

	connect(inst, &MultiSamplerInstrument::patchChanged, this, &MultiSamplerView::onPatchChanged);
	connect(inst, &MultiSamplerInstrument::patchEdited, this, &MultiSamplerView::onPatchEdited);
	connect(inst, &MultiSamplerInstrument::midiMapChanged, this, &MultiSamplerView::syncPieceInspector);
	connect(&inst->selectedPieceModel(), &Model::dataChanged, this, &MultiSamplerView::syncPieceInspector);
	connect(&inst->velCurveModel(), &Model::dataChanged, this, &MultiSamplerView::syncFromModels);
	connect(&inst->midiMapModel(), &Model::dataChanged, this, &MultiSamplerView::syncFromModels);
	connect(&inst->pitchBendRangeModel(), &Model::dataChanged, this, &MultiSamplerView::syncFromModels);

	onPatchChanged();
	syncPieceInspector();
	syncFromModels();

	if (auto* clock = UiAnimationClock::instance())
	{
		clock->subscribe(this, [this](uint64_t) { updateTelemetry(); }, 1, true);
	}
}

void MultiSamplerView::promptAddSamples(int dropKey, int dropVel)
{
	if (!m_inst) { return; }
	const QStringList files = QFileDialog::getOpenFileNames(
		this,
		tr("Add Sample(s) to MultiSampler"),
		ContentManager::defaultBaseDir() + QStringLiteral("/samples"),
		tr("Audio Files (*.wav *.flac *.ogg *.aiff *.aif);;All Files (*)"));
	if (files.isEmpty()) { return; }
	const int addedIdx = m_inst->addSampleFilesToPatch(files, dropKey, dropVel);
	if (addedIdx >= 0 && m_zoneMap)
	{
		m_zoneMap->setSelectedRegionIndex(addedIdx);
		showStatusToast(tr("Added %1 sample(s)").arg(files.size()));
	}
	else if (addedIdx < 0)
	{
		showStatusToast(tr("Failed to load %1").arg(QFileInfo(files.first()).fileName()), true);
	}
}

void MultiSamplerView::promptReplaceSample(int regionIdx)
{
	if (!m_inst) { return; }
	const QString file = QFileDialog::getOpenFileName(
		this,
		tr("Replace Zone Sample"),
		ContentManager::defaultBaseDir() + QStringLiteral("/samples"),
		tr("Audio Files (*.wav *.flac *.ogg *.aiff *.aif);;All Files (*)"));
	if (file.isEmpty()) { return; }
	if (m_inst->replaceRegionSample(regionIdx, file))
	{
		showStatusToast(tr("Swapped sample to %1").arg(QFileInfo(file).fileName()));
	}
	else
	{
		showStatusToast(tr("Failed to load %1").arg(QFileInfo(file).fileName()), true);
	}
}

void MultiSamplerView::applyZoneInspectorEdits()
{
	if (!m_inst || !m_zoneMap) { return; }
	const auto patch = m_inst->activePatchShared();
	const int idx = m_zoneMap->selectedRegionIndex();
	if (!patch || idx < 0 || idx >= static_cast<int>(patch->regions.size())) { return; }

	MultiSamplerRegion r = patch->regions[static_cast<size_t>(idx)];
	r.lokey = m_zoneLoKeySpin->value();
	r.hikey = std::max(r.lokey, m_zoneHiKeySpin->value());
	r.pitchKeycenter = m_zoneRootSpin->value();
	r.lovel = m_zoneLoVelSpin->value();
	r.hivel = std::max(r.lovel, m_zoneHiVelSpin->value());
	r.volumeDb = static_cast<float>(m_zoneVolSpin->value());
	r.pan = static_cast<float>(m_zonePanSpin->value());
	r.tuneCents = static_cast<float>(m_zoneTuneSpin->value());

	const auto newLoopMode = static_cast<SfzLoopMode>(std::clamp(m_zoneLoopCombo->currentIndex(), 0, 3));
	if (newLoopMode != r.loopMode
		&& (newLoopMode == SfzLoopMode::LoopContinuous || newLoopMode == SfzLoopMode::LoopSustain))
	{
		if (r.sampleIndex >= 0 && r.sampleIndex < static_cast<int>(patch->samples.size())
			&& patch->samples[static_cast<size_t>(r.sampleIndex)])
		{
			const auto& samp = *patch->samples[static_cast<size_t>(r.sampleIndex)];
			if (r.loopStart < 0 && samp.embeddedLoopStart < 0 && samp.numFrames > 64)
			{
				r.loopStart = samp.numFrames / 4;
				r.loopEnd = (samp.numFrames * 85) / 100;
			}
		}
	}
	r.loopMode = newLoopMode;
	m_inst->updateRegion(idx, r);
}

void MultiSamplerView::showStatusToast(const QString& msg, bool isError)
{
	const QString clean = msg.trimmed();
	if (clean.isEmpty()) { return; }
	m_toastHoldTicks = isError ? 75 : 60;
	m_toastIsError = isError;
	if (m_zoneMetaLabel)
	{
		m_zoneMetaLabel->setStyleSheet(isError
			? QStringLiteral("color: #fca5a5; font-size: 9px; font-family: monospace; font-weight: bold;")
			: QStringLiteral("color: #cbd5e1; font-size: 9px; font-family: monospace;"));
		m_zoneMetaLabel->setText(clean);
	}
	if (isError && m_statusBadge)
	{
		m_statusBadge->setStyleSheet(QStringLiteral(
			"background: #450a0a; color: #fecaca; border: 1px solid #ef4444; border-radius: 4px; "
			"padding: 1px 5px; font-family: monospace; font-size: 9px; font-weight: bold;"));
		m_statusBadge->setText(clean.size() > 30 ? (clean.left(29) + QStringLiteral("…")) : clean);
	}
}

void MultiSamplerView::setActiveTab(int tabIndex)
{
	const int idx = std::clamp(tabIndex, 0, 1);
	m_pages->setCurrentIndex(idx);
	QSignalBlocker b0(m_drumTabBtn);
	QSignalBlocker b1(m_zoneTabBtn);
	m_drumTabBtn->setChecked(idx == 0);
	m_zoneTabBtn->setChecked(idx == 1);
}

int MultiSamplerView::activeTab() const
{
	return m_pages ? m_pages->currentIndex() : 0;
}

void MultiSamplerView::modelChanged()
{
	auto* nextInst = castModel<MultiSamplerInstrument>();
	if (m_inst && m_inst != nextInst)
	{
		disconnect(m_inst, nullptr, this, nullptr);
		disconnect(&m_inst->selectedPieceModel(), nullptr, this, nullptr);
		disconnect(&m_inst->velCurveModel(), nullptr, this, nullptr);
		disconnect(&m_inst->midiMapModel(), nullptr, this, nullptr);
		disconnect(&m_inst->pitchBendRangeModel(), nullptr, this, nullptr);
	}
	m_inst = nextInst;

	if (m_drumStage) { m_drumStage->setInstrument(m_inst); }
	if (m_zoneMap) { m_zoneMap->setInstrument(m_inst); }
	if (m_waveform) { m_waveform->setInstrument(m_inst); }

	if (m_inst)
	{
		if (m_humanizeKnob) { m_humanizeKnob->setModel(&m_inst->humanizeModel()); }
		if (m_punchKnob) { m_punchKnob->setModel(&m_inst->punchModel()); }
		if (m_roomKnob) { m_roomKnob->setModel(&m_inst->roomModel()); }
		if (m_outputGainKnob) { m_outputGainKnob->setModel(&m_inst->outputGainModel()); }
		if (m_attackKnob) { m_attackKnob->setModel(&m_inst->attackScaleModel()); }
		if (m_releaseKnob) { m_releaseKnob->setModel(&m_inst->releaseScaleModel()); }
		if (m_cutoffKnob) { m_cutoffKnob->setModel(&m_inst->filterCutoffModel()); }
		if (m_resoKnob) { m_resoKnob->setModel(&m_inst->filterResoModel()); }
		if (m_widthKnob) { m_widthKnob->setModel(&m_inst->widthModel()); }

		connect(m_inst, &MultiSamplerInstrument::patchChanged, this, &MultiSamplerView::onPatchChanged, Qt::UniqueConnection);
		connect(m_inst, &MultiSamplerInstrument::patchEdited, this, &MultiSamplerView::onPatchEdited, Qt::UniqueConnection);
		connect(m_inst, &MultiSamplerInstrument::midiMapChanged, this, &MultiSamplerView::syncPieceInspector, Qt::UniqueConnection);
		connect(&m_inst->selectedPieceModel(), &Model::dataChanged, this, &MultiSamplerView::syncPieceInspector, Qt::UniqueConnection);
		connect(&m_inst->velCurveModel(), &Model::dataChanged, this, &MultiSamplerView::syncFromModels, Qt::UniqueConnection);
		connect(&m_inst->midiMapModel(), &Model::dataChanged, this, &MultiSamplerView::syncFromModels, Qt::UniqueConnection);
		connect(&m_inst->pitchBendRangeModel(), &Model::dataChanged, this, &MultiSamplerView::syncFromModels, Qt::UniqueConnection);
	}
	onPatchChanged();
}

void MultiSamplerView::rebuildLibraryCombo()
{
	if (!m_libraryCombo || !m_inst) { return; }
	QSignalBlocker b(m_libraryCombo);
	m_libraryCombo->clear();
	m_libraryCombo->addItem(tr("Built-in Acoustic Kit"), QString());

	const QStringList sfzs = MultiSamplerInstrument::discoverInstalledLibraries();
	for (const QString& sfz : sfzs)
	{
		const QFileInfo fi(sfz);
		const QString packFolder = fi.dir().dirName();
		const QString label = packFolder.isEmpty() || packFolder.compare(QStringLiteral("sfz"), Qt::CaseInsensitive) == 0
			? fi.completeBaseName()
			: QStringLiteral("%1 — %2").arg(packFolder, fi.completeBaseName());
		m_libraryCombo->addItem(label, sfz);
	}

	const QString curPath = m_inst->currentSfzPath();
	if (curPath.isEmpty())
	{
		if (m_inst->isUsingStarterKit())
		{
			m_libraryCombo->setCurrentIndex(0);
		}
		else
		{
			const QString label = m_inst->isPatchEdited()
				? QStringLiteral("%1 *").arg(m_inst->currentPatchName())
				: m_inst->currentPatchName();
			m_libraryCombo->addItem(label, QStringLiteral("__custom__"));
			m_libraryCombo->setCurrentIndex(m_libraryCombo->count() - 1);
		}
	}
	else
	{
		int found = m_libraryCombo->findData(curPath);
		if (found < 0)
		{
			m_libraryCombo->addItem(QFileInfo(curPath).completeBaseName(), curPath);
			found = m_libraryCombo->count() - 1;
		}
		m_libraryCombo->setCurrentIndex(found);
	}
}

void MultiSamplerView::onPatchChanged()
{
	if (!m_inst) { return; }
	rebuildLibraryCombo();
	const auto patch = m_inst->activePatchShared();
	if (patch)
	{
		setActiveTab(patch->isDrumKit ? 0 : 1);
	}
	if (m_zoneMap)
	{
		m_zoneMap->setSelectedRegionIndex(0);
		m_zoneMap->update();
	}
	if (m_waveform) { m_waveform->setRegionIndex(0); }
	if (m_drumStage) { m_drumStage->update(); }
	m_lastZones = m_inst->activeRegionCount();
	m_lastVoices = m_inst->dsp().activeVoiceCount();
	if (m_statusBadge && !(m_toastIsError && m_toastHoldTicks > 0))
	{
		m_statusBadge->setText(QStringLiteral("%1z · %2/%3v").arg(m_lastZones).arg(m_lastVoices).arg(MultiSamplerDsp::kMaxVoices));
	}
	syncPieceInspector();
	syncFromModels();
}

void MultiSamplerView::onPatchEdited()
{
	if (!m_inst) { return; }
	const auto patch = m_inst->activePatchShared();
	if (m_zoneMap && patch)
	{
		const int maxIdx = std::max(0, static_cast<int>(patch->regions.size()) - 1);
		if (m_zoneMap->selectedRegionIndex() > maxIdx)
		{
			m_zoneMap->setSelectedRegionIndex(maxIdx);
		}
		m_zoneMap->update();
	}
	if (m_waveform && m_zoneMap)
	{
		m_waveform->setRegionIndex(m_zoneMap->selectedRegionIndex());
		m_waveform->update();
	}
	if (m_drumStage) { m_drumStage->update(); }
	m_lastZones = m_inst->activeRegionCount();
	m_lastVoices = m_inst->dsp().activeVoiceCount();
	if (m_statusBadge && !(m_toastIsError && m_toastHoldTicks > 0))
	{
		m_statusBadge->setText(QStringLiteral("%1z · %2/%3v").arg(m_lastZones).arg(m_lastVoices).arg(MultiSamplerDsp::kMaxVoices));
	}
	syncZoneInspector();
}

void MultiSamplerView::syncPieceInspector()
{
	if (!m_inst) { return; }
	m_updatingUi = true;

	const int pIdx = std::clamp(m_inst->selectedPieceModel().value(), 0, MultiSamplerInstrument::kNumPieces - 1);
	const auto piece = static_cast<DrumPiece>(pIdx);
	auto& pm = m_inst->pieceModels(pIdx);

	m_pieceNameLabel->setText(QString::fromLatin1(drumPieceName(piece)).toUpper());
	m_pieceMapLabel->setText(tr("Note: %1").arg(m_inst->customMappingSummaryForPiece(piece)));

	m_pieceLevelKnob->setModel(pm.levelDb.get());
	m_piecePanKnob->setModel(pm.pan.get());
	m_pieceTuneKnob->setModel(pm.tuneSemis.get());
	m_pieceMuteBtn->setChecked(pm.mute->value());
	m_midiLearnBtn->setChecked(m_inst->learningPiece() == pIdx);

	m_updatingUi = false;
	if (m_drumStage) { m_drumStage->update(); }
}

void MultiSamplerView::syncZoneInspector()
{
	if (!m_inst) { return; }
	m_updatingUi = true;

	const auto patch = m_inst->activePatchShared();
	const bool hasZones = patch && !patch->regions.empty();
	const int rIdx = hasZones
		? std::clamp(m_zoneMap ? m_zoneMap->selectedRegionIndex() : 0, 0, static_cast<int>(patch->regions.size()) - 1)
		: -1;

	m_swapSampleBtn->setEnabled(hasZones);
	m_dupZoneBtn->setEnabled(hasZones);
	m_delZoneBtn->setEnabled(hasZones);
	m_spreadBtn->setEnabled(hasZones);
	m_exportBtn->setEnabled(hasZones);
	m_autoLoopBtn->setEnabled(hasZones);
	m_zoneLoKeySpin->setEnabled(hasZones);
	m_zoneHiKeySpin->setEnabled(hasZones);
	m_zoneRootSpin->setEnabled(hasZones);
	m_zoneLoVelSpin->setEnabled(hasZones);
	m_zoneHiVelSpin->setEnabled(hasZones);
	m_zoneLoopCombo->setEnabled(hasZones);
	m_zoneVolSpin->setEnabled(hasZones);
	m_zonePanSpin->setEnabled(hasZones);
	m_zoneTuneSpin->setEnabled(hasZones);

	if (hasZones && rIdx >= 0)
	{
		const auto& r = patch->regions[static_cast<size_t>(rIdx)];
		const MultiSamplerSample* samp = (r.sampleIndex >= 0 && r.sampleIndex < static_cast<int>(patch->samples.size()))
			? patch->samples[static_cast<size_t>(r.sampleIndex)].get()
			: nullptr;
		const QString sampName = samp ? QString::fromStdString(samp->name) : QStringLiteral("-");

		if (m_toastHoldTicks <= 0 && m_zoneMetaLabel)
		{
			m_zoneMetaLabel->setStyleSheet(QStringLiteral("color: #cbd5e1; font-size: 9px; font-family: monospace;"));
			m_zoneMetaLabel->setText(QStringLiteral("#%1  %2%3")
				.arg(rIdx + 1)
				.arg(sampName)
				.arg(r.seqLength > 1 ? QStringLiteral(" · RR%1/%2").arg(r.seqPosition).arg(r.seqLength) : QString()));
		}

		QSignalBlocker b1(m_zoneLoKeySpin);
		QSignalBlocker b2(m_zoneHiKeySpin);
		QSignalBlocker b3(m_zoneRootSpin);
		QSignalBlocker b4(m_zoneLoVelSpin);
		QSignalBlocker b5(m_zoneHiVelSpin);
		QSignalBlocker b6(m_zoneLoopCombo);
		QSignalBlocker b7(m_zoneVolSpin);
		QSignalBlocker b8(m_zonePanSpin);
		QSignalBlocker b9(m_zoneTuneSpin);

		m_zoneLoKeySpin->setValue(r.lokey);
		m_zoneHiKeySpin->setValue(r.hikey);
		m_zoneRootSpin->setValue(r.pitchKeycenter);
		m_zoneLoVelSpin->setValue(std::max(1, r.lovel));
		m_zoneHiVelSpin->setValue(std::max(1, r.hivel));
		m_zoneLoopCombo->setCurrentIndex(static_cast<int>(r.loopMode));
		m_zoneVolSpin->setValue(static_cast<double>(r.volumeDb));
		m_zonePanSpin->setValue(static_cast<int>(std::lround(r.pan)));
		m_zoneTuneSpin->setValue(static_cast<int>(std::lround(r.tuneCents)));

		const int loopS = (r.loopStart >= 0) ? r.loopStart : (samp ? samp->embeddedLoopStart : -1);
		const int loopE = (r.loopEnd > 0) ? r.loopEnd : (samp ? samp->embeddedLoopEnd : -1);
		const bool isLooping = (r.loopMode == SfzLoopMode::LoopContinuous || r.loopMode == SfzLoopMode::LoopSustain);
		m_autoLoopBtn->setText(isLooping ? tr("Clear Loop") : tr("Set Loop"));
		if (loopS >= 0 && loopE > loopS)
		{
			m_loopInfoLabel->setText(QStringLiteral("%1–%2 f").arg(loopS).arg(loopE));
		}
		else
		{
			m_loopInfoLabel->setText(tr("No loop"));
		}
	}
	else
	{
		if (m_toastHoldTicks <= 0 && m_zoneMetaLabel)
		{
			m_zoneMetaLabel->setStyleSheet(QStringLiteral("color: #cbd5e1; font-size: 9px; font-family: monospace;"));
			m_zoneMetaLabel->setText(tr("No zones — click '+ Add' or drop audio files"));
		}
		m_loopInfoLabel->setText(tr("No loop"));
		m_autoLoopBtn->setText(tr("Set Loop"));
	}

	if (m_waveform) { m_waveform->update(); }
	m_updatingUi = false;
}

void MultiSamplerView::syncFromModels()
{
	if (!m_inst) { return; }
	m_updatingUi = true;

	if (m_midiMapCombo)
	{
		QSignalBlocker b(m_midiMapCombo);
		m_midiMapCombo->setCurrentIndex(std::clamp(m_inst->midiMapModel().value(), 0, 3));
	}
	if (m_bendSpin)
	{
		QSignalBlocker b(m_bendSpin);
		m_bendSpin->setValue(m_inst->pitchBendRangeModel().value());
	}

	const int curveIdx = std::clamp(m_inst->velCurveModel().value(), 0, 3);
	for (int i = 0; i < 4; ++i)
	{
		QSignalBlocker b(m_velCurveBtns[i]);
		m_velCurveBtns[i]->setChecked(i == curveIdx);
	}

	m_updatingUi = false;
	syncZoneInspector();
}

void MultiSamplerView::updateTelemetry()
{
	if (!m_inst) { return; }

	// Promptly free any retired SFZ patches once RT audio thread has moved past their epoch
	m_inst->reclaimRetiredPatches();

	if (m_toastHoldTicks > 0)
	{
		--m_toastHoldTicks;
		if (m_toastHoldTicks == 0)
		{
			if (m_toastIsError && m_statusBadge)
			{
				m_statusBadge->setStyleSheet(QStringLiteral(
					"background: #0f141e; color: #94a3b8; border: 1px solid #334155; border-radius: 4px; "
					"padding: 1px 5px; font-family: monospace; font-size: 9px;"));
				m_lastZones = -1;
			}
			m_toastIsError = false;
			syncZoneInspector();
		}
	}

	DrumPiece learnedPiece = DrumPiece::Kick;
	int learnedKey = -1;
	if (m_inst->pollMidiLearn(&learnedPiece, &learnedKey))
	{
		m_midiLearnBtn->setChecked(false);
		m_pieceMapLabel->setText(tr("Mapped %1 (%2)!").arg(SfzParser::formatMidiNote(learnedKey)).arg(learnedKey));
		syncFromModels();
		if (m_drumStage) { m_drumStage->update(); }
	}

	if (!isVisible()) { return; }

	const int zones = m_inst->activeRegionCount();
	const int voices = m_inst->dsp().activeVoiceCount();
	if (!(m_toastIsError && m_toastHoldTicks > 0) && (zones != m_lastZones || voices != m_lastVoices))
	{
		m_lastZones = zones;
		m_lastVoices = voices;
		m_statusBadge->setText(QStringLiteral("%1z · %2/%3v").arg(zones).arg(voices).arg(MultiSamplerDsp::kMaxVoices));
	}

	const int cc4 = m_inst->dsp().cc4Value();
	if (cc4 != m_lastCc4)
	{
		m_lastCc4 = cc4;
		if (cc4 >= 90) { m_cc4Readout->setText(QStringLiteral("CC4 HAT: CLOSED")); }
		else if (cc4 >= 40) { m_cc4Readout->setText(QStringLiteral("CC4 HAT: %1%").arg((127 - cc4) * 100 / 127)); }
		else { m_cc4Readout->setText(QStringLiteral("CC4 HAT: OPEN")); }
		if (m_pages->currentIndex() == 0 && m_drumStage) { m_drumStage->update(); }
	}

	if (m_inst->dsp().consumeChokeFlash())
	{
		m_chokeLedHoldTicks = 10;
	}
	const bool chokeLit = (m_chokeLedHoldTicks > 0);
	if (m_chokeLedHoldTicks > 0) { --m_chokeLedHoldTicks; }
	if (chokeLit != m_lastChokeLit)
	{
		m_lastChokeLit = chokeLit;
		m_chokeLed->setStyleSheet(chokeLit
			? QStringLiteral(
				"background: #7c2d12; color: #fdba74; border: 1px solid #f97316; border-radius: 3px; "
				"padding: 1px 5px; font-size: 8px; font-weight: bold;")
			: QStringLiteral(
				"background: #0f141e; color: #475569; border: 1px solid #334155; border-radius: 3px; "
				"padding: 1px 5px; font-size: 8px; font-weight: bold;"));
	}

	const bool sus = m_inst->dsp().sustainActive();
	if (sus != m_lastSustainLit)
	{
		m_lastSustainLit = sus;
		m_sustainLed->setStyleSheet(sus
			? QStringLiteral("background: #064e3b; color: #34d399; border: 1px solid #10b981; border-radius: 3px; padding: 1px 6px; font-size: 8px; font-weight: bold;")
			: QStringLiteral("background: #0f141e; color: #475569; border: 1px solid #334155; border-radius: 3px; padding: 1px 6px; font-size: 8px; font-weight: bold;"));
	}

	// Only repaint interactive stage / zone map while active, decaying, or learning (0% idle GPU/CPU)
	bool hasActivity = (voices > 0) || (m_inst->learningPiece() >= 0);
	if (!hasActivity)
	{
		if (m_pages->currentIndex() == 0)
		{
			for (int i = 0; i < MultiSamplerDsp::kNumPieces; ++i)
			{
				if (m_inst->dsp().pieceActivity(i) > 0.015f) { hasActivity = true; break; }
			}
		}
		else
		{
			for (int k = 12; k <= 108; ++k)
			{
				if (m_inst->dsp().keyActivity(k) > 0.015f) { hasActivity = true; break; }
			}
		}
	}

	if (hasActivity || m_lastHadActivity)
	{
		if (m_pages->currentIndex() == 0 && m_drumStage)
		{
			m_drumStage->update();
		}
		else if (m_pages->currentIndex() == 1 && m_zoneMap)
		{
			m_zoneMap->update();
		}
	}
	m_lastHadActivity = hasActivity;
}

} // namespace lmms::gui
