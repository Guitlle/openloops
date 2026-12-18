/*
 * MultiSamplerView.cpp - Modern Dark Qt 6 UI for MultiSampler (E-Drum Kit & 2D SFZ Zone Map)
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

#include <QComboBox>
#include <QDir>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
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

constexpr int kUiWidth = 780;
constexpr int kUiHeight = 472;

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
// DrumKitStageWidget - Interactive Acoustic Drum Kit View
// ============================================================================

DrumKitStageWidget::DrumKitStageWidget(MultiSamplerInstrument* inst, QWidget* parent)
	: QWidget(parent)
	, m_inst(inst)
{
	setFixedHeight(204);
	setAcceptDrops(true);
	setMouseTracking(true);
	setCursor(Qt::PointingHandCursor);
	setToolTip(tr("Left-click piece to select & audition · Right-click to MIDI Learn from your drum pad · Drop .sfz or samples"));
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
		// Vertical distance within drum head scales audition velocity cleanly (68..124)
		const auto& g = stagePieceLayout()[static_cast<size_t>(hit)];
		const double cx = g.nx * width();
		const double cy = g.ny * height();
		const double rad = std::max(1.0, static_cast<double>(g.nr) * height());
		const double offNorm = std::clamp(1.0 - (std::hypot(event->position().x() - cx, event->position().y() - cy) / rad) * 0.45, 0.55, 1.0);
		const int vel = std::clamp(static_cast<int>(std::lround(offNorm * 124.0)), 60, 124);

		int key = drumPieceDefaultKey(piece);
		if (piece == DrumPiece::HiHat && m_inst->dsp().cc4Value() >= 45)
		{
			key = (m_inst->dsp().cc4Value() >= 90) ? 42 : 46;
		}
		else if (piece == DrumPiece::HiHat && event->position().x() < cx)
		{
			key = 46; // Left side of hi-hat auditions open hat
		}
		m_inst->triggerAudition(key, vel);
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
	if (files.size() == 1 && QFileInfo(files.first()).suffix().compare(QStringLiteral("sfz"), Qt::CaseInsensitive) == 0)
	{
		m_inst->loadSfzFile(files.first());
	}
	else
	{
		m_inst->loadSampleFiles(files);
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
		QColor fill = g.isCymbal ? QColor(42, 34, 18) : QColor(22, 30, 44);
		if (g.isCymbal)
		{
			fill = QColor(46, 36, 18).lighter(100 + static_cast<int>(act * 45));
		}
		else
		{
			fill = QColor(22, 30, 44).lighter(100 + static_cast<int>(act * 65));
		}
		if (isMuted) { fill.setAlpha(110); }

		QColor rimCol = isLearn
			? QColor(251, 191, 36)
			: (isSel ? QColor(56, 189, 248) : (isHover ? g.color.lighter(130) : g.color));
		if (isMuted && !isSel) { rimCol = QColor(71, 85, 105); }

		p.setPen(QPen(rimCol, isSel || isLearn ? 2.4 : 1.5));
		p.setBrush(fill);
		p.drawEllipse(QPointF(cx, cy), rad, rad);

		// Cymbal lathe grooves + bell, or drum head collar + lug ticks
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
		p.setPen(isMuted ? QColor(100, 116, 139) : QColor(241, 245, 249));
		const QString txt = isLearn
			? tr("HIT PAD")
			: (isMuted ? QStringLiteral("MUTE") : QString::fromLatin1(g.shortLabel));
		p.drawText(QRectF(cx - rad - 6.0, cy - 8.0, (rad + 6.0) * 2.0, 16.0), Qt::AlignCenter, txt);
	}
}

// ============================================================================
// ZoneMapWidget - Interactive 2D Key (X) x Velocity (Y) Zone Canvas
// ============================================================================

ZoneMapWidget::ZoneMapWidget(MultiSamplerInstrument* inst, QWidget* parent)
	: QWidget(parent)
	, m_inst(inst)
{
	setFixedHeight(190);
	setAcceptDrops(true);
	setCursor(Qt::PointingHandCursor);
	setToolTip(tr("Click any zone or piano key to audition at Y velocity · Drop .wav/.flac/.ogg/.sfz files here to build a kit or instrument"));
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
	constexpr double kMinKey = 12.0; // C0
	constexpr double kMaxKey = 109.0; // C8+1
	const double kLo = std::clamp(static_cast<double>(r.lokey), kMinKey, kMaxKey - 1.0);
	const double kHi = std::clamp(static_cast<double>(r.hikey) + 1.0, kLo + 1.0, kMaxKey);
	const double vLo = std::clamp(static_cast<double>(r.lovel), 0.0, 126.0);
	const double vHi = std::clamp(static_cast<double>(r.hivel) + 1.0, vLo + 1.0, 128.0);

	const double x1 = grid.left() + ((kLo - kMinKey) / (kMaxKey - kMinKey)) * grid.width();
	const double x2 = grid.left() + ((kHi - kMinKey) / (kMaxKey - kMinKey)) * grid.width();
	const double yTop = grid.bottom() - (vHi / 128.0) * grid.height();
	const double yBot = grid.bottom() - (vLo / 128.0) * grid.height();

	return QRectF(x1, yTop, std::max(3.0, x2 - x1), std::max(3.0, yBot - yTop));
}

void ZoneMapWidget::mousePressEvent(QMouseEvent* event)
{
	if (!m_inst || event->button() != Qt::LeftButton)
	{
		QWidget::mousePressEvent(event);
		return;
	}
	const auto patch = m_inst->activePatchShared();
	const QRectF grid = gridRect();
	const QPointF pt = event->position();

	if (pt.x() >= grid.left() && pt.x() <= grid.right())
	{
		const double nx = (pt.x() - grid.left()) / grid.width();
		const int clickedKey = std::clamp(static_cast<int>(std::floor(12.0 + nx * (109.0 - 12.0))), 0, 127);
		const double ny = std::clamp(1.0 - (pt.y() - grid.top()) / grid.height(), 0.08, 1.0);
		const int vel = std::clamp(static_cast<int>(std::lround(ny * 127.0)), 10, 127);

		if (patch)
		{
			for (int i = 0; i < static_cast<int>(patch->regions.size()); ++i)
			{
				const auto& r = patch->regions[static_cast<size_t>(i)];
				if (clickedKey >= r.lokey && clickedKey <= r.hikey
					&& vel >= r.lovel && vel <= r.hivel)
				{
					setSelectedRegionIndex(i);
					break;
				}
			}
		}
		m_inst->triggerAudition(clickedKey, vel);
		update();
		event->accept();
		return;
	}
	QWidget::mousePressEvent(event);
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
		m_inst->loadSfzFile(files.first());
	}
	else
	{
		m_inst->loadSampleFiles(files);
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
	constexpr double kMinKey = 12.0;
	constexpr double kMaxKey = 109.0;
	for (int k = 12; k <= 108; ++k)
	{
		const double x1 = grid.left() + ((static_cast<double>(k) - kMinKey) / (kMaxKey - kMinKey)) * grid.width();
		const double x2 = grid.left() + ((static_cast<double>(k + 1) - kMinKey) / (kMaxKey - kMinKey)) * grid.width();
		const int pc = k % 12;
		const bool isBlack = (pc == 1 || pc == 3 || pc == 6 || pc == 8 || pc == 10);

		if (pc == 0)
		{
			p.setPen(QPen(QColor(51, 65, 85, 160), 1.0));
			p.drawLine(QPointF(x1, grid.top()), QPointF(x1, grid.bottom()));
		}

		const float act = m_inst ? m_inst->dsp().keyActivity(k) : 0.0f;
		QColor kCol = isBlack ? QColor(24, 31, 44) : QColor(203, 213, 225, 200);
		if (act > 0.02f)
		{
			kCol = QColor(56, 189, 248);
		}
		p.setPen(Qt::NoPen);
		p.setBrush(kCol);
		p.drawRect(QRectF(x1, kbRect.top(), std::max(1.0, x2 - x1 - 0.5), isBlack ? 8.5 : kbRect.height()));
	}

	p.setPen(QColor(148, 163, 184));
	for (int k = 24; k <= 96; k += 12)
	{
		const double x1 = grid.left() + ((static_cast<double>(k) - kMinKey) / (kMaxKey - kMinKey)) * grid.width();
		p.drawText(QRectF(x1, kbRect.bottom() + 1.0, 24.0, 11.0), Qt::AlignLeft | Qt::AlignVCenter, SfzParser::formatMidiNote(k));
	}

	if (!m_inst) { return; }
	const auto patch = m_inst->activePatchShared();
	if (!patch) { return; }

	const int nRegions = static_cast<int>(patch->regions.size());
	for (int i = 0; i < nRegions; ++i)
	{
		const auto& r = patch->regions[static_cast<size_t>(i)];
		const QRectF rr = regionRect(r, grid);
		const bool isSel = (i == m_selectedRegion);
		const float keyAct = m_inst->dsp().keyActivity(r.pitchKeycenter);

		QColor fill = (r.trigger == SfzTriggerMode::Release)
			? QColor(245, 158, 11, 130)
			: ((r.seqLength > 1) ? QColor(16, 185, 129, 135) : QColor(56, 189, 248, 135));
		if (keyAct > 0.05f) { fill = fill.lighter(135); }
		QColor border = isSel ? QColor(248, 250, 252) : fill.lighter(145);

		p.setPen(QPen(border, isSel ? 1.8 : 0.9));
		p.setBrush(fill);
		p.drawRoundedRect(rr.adjusted(0.5, 0.5, -0.5, -0.5), 2.0, 2.0);
	}
}

// ============================================================================
// ZoneWaveformWidget - Selected Region Waveform & Loop Preview
// ============================================================================

ZoneWaveformWidget::ZoneWaveformWidget(MultiSamplerInstrument* inst, QWidget* parent)
	: QWidget(parent)
	, m_inst(inst)
{
	setMinimumHeight(96);
	setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
}

void ZoneWaveformWidget::setRegionIndex(int regionIndex)
{
	m_regionIndex = regionIndex;
	update();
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
	const auto& samp = patch->samples[static_cast<size_t>(reg.sampleIndex)];
	if (samp.numFrames <= 0) { return; }

	const QRectF area = box.adjusted(4.0, 4.0, -4.0, -4.0);
	const double midY = area.center().y();
	const double halfH = area.height() * 0.46;

	// Loop range highlight
	const int loopS = (reg.loopStart >= 0) ? reg.loopStart : samp.embeddedLoopStart;
	const int loopE = (reg.loopEnd > 0) ? reg.loopEnd : samp.embeddedLoopEnd;
	if (loopS >= 0 && loopE > loopS && samp.numFrames > 0)
	{
		const double lx1 = area.left() + (static_cast<double>(loopS) / samp.numFrames) * area.width();
		const double lx2 = area.left() + (static_cast<double>(std::min(loopE, samp.numFrames)) / samp.numFrames) * area.width();
		p.setPen(Qt::NoPen);
		p.setBrush(QColor(16, 185, 129, 32));
		p.drawRect(QRectF(lx1, area.top(), std::max(2.0, lx2 - lx1), area.height()));
		p.setPen(QPen(QColor(16, 185, 129, 170), 1.2));
		p.drawLine(QPointF(lx1, area.top()), QPointF(lx1, area.bottom()));
		p.drawLine(QPointF(lx2, area.top()), QPointF(lx2, area.bottom()));
	}

	// Waveform peaks
	const int cols = std::max(16, static_cast<int>(area.width()));
	p.setPen(QPen(QColor(56, 189, 248, 200), 1.1));
	constexpr float kInv = 1.0f / 32768.0f;
	for (int x = 0; x < cols; ++x)
	{
		const int f0 = (x * samp.numFrames) / cols;
		const int f1 = std::min(samp.numFrames, ((x + 1) * samp.numFrames) / cols + 1);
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
		"padding: 2px 6px; font-size: 10px; min-height: 20px; }"
		"#MultiSamplerRoot QComboBox::drop-down { border: none; width: 16px; }"
		"#MultiSamplerRoot QComboBox QAbstractItemView { background: #171e2b; color: #e2e8f0; selection-background-color: #0284c7; }"
		"#MultiSamplerRoot QPushButton { background: #1e2736; color: #cbd5e1; border: 1px solid #334155; border-radius: 4px; "
		"padding: 2px 6px; font-size: 9px; font-weight: bold; }"
		"#MultiSamplerRoot QPushButton:hover { background: #293548; color: #f8fafc; border-color: #38bdf8; }"
		"#MultiSamplerRoot QPushButton:checked { background: #0284c7; color: #f8fafc; border-color: #38bdf8; }"
		"#MultiSamplerRoot QPushButton.amberBtn:checked { background: #d97706; color: #0f172a; border-color: #fbbf24; }"
		"#MultiSamplerRoot QSpinBox { background: #0f141e; color: #e2e8f0; border: 1px solid #334155; border-radius: 3px; padding: 0px 4px; font-size: 9px; }"));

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
	// Header Bar: Title | Library Picker | Browse / Get Kits | View Tabs | MIDI Map
	// =========================================================================
	auto* hdrRow = new QHBoxLayout();
	hdrRow->setSpacing(5);

	auto* title = new QLabel(tr("MULTISAMPLER"), this);
	title->setStyleSheet(QStringLiteral("color: #38bdf8; font-size: 12px; font-weight: bold; letter-spacing: 0.5px;"));
	hdrRow->addWidget(title);

	m_libraryCombo = new QComboBox(this);
	m_libraryCombo->setFixedWidth(158);
	m_libraryCombo->setToolTip(tr("Select Built-in Acoustic Kit or an installed SFZ library"));
	connect(m_libraryCombo, qOverload<int>(&QComboBox::activated), this, [this](int idx) {
		if (!m_inst || idx < 0) { return; }
		const QString path = m_libraryCombo->itemData(idx).toString();
		if (path.isEmpty())
		{
			m_inst->loadStarterKit();
		}
		else
		{
			m_inst->loadSfzFile(path);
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
			m_inst->loadFile(path);
			rebuildLibraryCombo();
		}
	});
	hdrRow->addWidget(browseBtn);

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
	m_midiMapCombo->setFixedWidth(96);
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
	// Stacked Pages: 0 = Drum Kit | 1 = Zone Map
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
		m_inst->triggerAudition(drumPieceDefaultKey(piece), 112);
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
	auto* cLbl = new QLabel(tr("PAD CURVE:"), feelCard);
	cLbl->setStyleSheet(QStringLiteral("color: #64748b; font-size: 8px; font-weight: bold;"));
	curveRow->addWidget(cLbl);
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

	// --- Page 1: Zone Map & Synth Shaping ---
	auto* zonePage = new QWidget(this);
	auto* zoneLay = new QVBoxLayout(zonePage);
	zoneLay->setContentsMargins(0, 0, 0, 0);
	zoneLay->setSpacing(6);

	m_zoneMap = new ZoneMapWidget(inst, zonePage);
	zoneLay->addWidget(m_zoneMap);

	auto* zoneBottom = new QHBoxLayout();
	zoneBottom->setSpacing(8);

	// Left Card: Waveform & SFZ Export
	auto* waveCard = makeCard(zonePage);
	auto* waveLay = new QVBoxLayout(waveCard);
	waveLay->setContentsMargins(8, 6, 8, 6);
	waveLay->setSpacing(4);

	auto* wHdr = new QHBoxLayout();
	m_zoneMetaLabel = new QLabel(tr("Click a zone above or drop .wav/.flac/.sfz"), waveCard);
	m_zoneMetaLabel->setFixedHeight(19);
	m_zoneMetaLabel->setStyleSheet(QStringLiteral("color: #94a3b8; font-size: 9px; font-family: monospace;"));
	wHdr->addWidget(m_zoneMetaLabel, 1);

	auto* exportBtn = new QPushButton(tr("Export .sfz..."), waveCard);
	exportBtn->setFixedHeight(19);
	connect(exportBtn, &QPushButton::clicked, this, [this]() {
		if (!m_inst) { return; }
		const QString out = QFileDialog::getSaveFileName(
			this, tr("Export MultiSampler Patch as SFZ"), QDir::homePath() + QStringLiteral("/custom_instrument.sfz"),
			tr("SFZ Files (*.sfz)"));
		if (!out.isEmpty())
		{
			m_inst->exportCurrentSfz(out);
		}
	});
	wHdr->addWidget(exportBtn);
	waveLay->addLayout(wHdr);

	m_waveform = new ZoneWaveformWidget(inst, waveCard);
	waveLay->addWidget(m_waveform, 1);
	zoneBottom->addWidget(waveCard, 1);

	// Right Card: AHDSR + Filter Shaping
	auto* synthCard = makeCard(zonePage);
	synthCard->setFixedWidth(404);
	auto* synthLay = new QVBoxLayout(synthCard);
	synthLay->setContentsMargins(9, 6, 9, 6);
	synthLay->setSpacing(5);

	auto* sHdr = new QHBoxLayout();
	auto* sTitle = new QLabel(tr("ENVELOPE & FILTER SHAPER"), synthCard);
	sTitle->setObjectName(QStringLiteral("sectionHdr"));
	sHdr->addWidget(sTitle);
	sHdr->addStretch(1);

	auto* bendLbl = new QLabel(tr("BEND:"), synthCard);
	bendLbl->setStyleSheet(QStringLiteral("color: #64748b; font-size: 8px; font-weight: bold;"));
	m_bendSpin = new QSpinBox(synthCard);
	m_bendSpin->setRange(1, 24);
	m_bendSpin->setSuffix(tr(" st"));
	m_bendSpin->setFixedHeight(19);
	m_bendSpin->setValue(inst->pitchBendRangeModel().value());
	connect(m_bendSpin, qOverload<int>(&QSpinBox::valueChanged), this, [this](int val) {
		if (m_inst && !m_updatingUi) { m_inst->pitchBendRangeModel().setValue(val); }
	});
	sHdr->addWidget(bendLbl);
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
	sKnobs->setSpacing(12);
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

	connect(m_zoneMap, &ZoneMapWidget::selectedRegionChanged, this, [this](int rIdx) {
		if (m_waveform) { m_waveform->setRegionIndex(rIdx); }
		syncFromModels();
	});

	connect(inst, &MultiSamplerInstrument::patchChanged, this, &MultiSamplerView::onPatchChanged);
	connect(inst, &MultiSamplerInstrument::midiMapChanged, this, &MultiSamplerView::syncPieceInspector);
	connect(&inst->selectedPieceModel(), &Model::dataChanged, this, &MultiSamplerView::syncPieceInspector);
	connect(&inst->velCurveModel(), &Model::dataChanged, this, &MultiSamplerView::syncFromModels);
	connect(&inst->midiMapModel(), &Model::dataChanged, this, &MultiSamplerView::syncFromModels);

	onPatchChanged();
	syncPieceInspector();
	syncFromModels();

	m_timer.setInterval(33);
	connect(&m_timer, &QTimer::timeout, this, &MultiSamplerView::updateTelemetry);
	m_timer.start();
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
	rebuildLibraryCombo();
	syncPieceInspector();
	syncFromModels();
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
			m_libraryCombo->addItem(m_inst->currentPatchName(), QString());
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
	syncFromModels();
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

	const auto patch = m_inst->activePatchShared();
	if (patch && m_zoneMetaLabel)
	{
		const int rIdx = std::clamp(m_zoneMap ? m_zoneMap->selectedRegionIndex() : 0,
			0, std::max(0, static_cast<int>(patch->regions.size()) - 1));
		if (rIdx < static_cast<int>(patch->regions.size()))
		{
			const auto& r = patch->regions[static_cast<size_t>(rIdx)];
			const QString sampName = (r.sampleIndex >= 0 && r.sampleIndex < static_cast<int>(patch->samples.size()))
				? QString::fromStdString(patch->samples[static_cast<size_t>(r.sampleIndex)].name)
				: QStringLiteral("-");
			m_zoneMetaLabel->setText(QStringLiteral("%1 · %2-%3 · v%4-%5%6")
				.arg(sampName)
				.arg(SfzParser::formatMidiNote(r.lokey), SfzParser::formatMidiNote(r.hikey))
				.arg(r.lovel)
				.arg(r.hivel)
				.arg(r.seqLength > 1 ? QStringLiteral(" · RR%1/%2").arg(r.seqPosition).arg(r.seqLength) : QString()));
		}
	}

	m_updatingUi = false;
}

void MultiSamplerView::updateTelemetry()
{
	if (!m_inst) { return; }

	// Promptly free any retired SFZ patches once RT audio thread has moved past their epoch
	m_inst->reclaimRetiredPatches();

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
	if (zones != m_lastZones || voices != m_lastVoices)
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
