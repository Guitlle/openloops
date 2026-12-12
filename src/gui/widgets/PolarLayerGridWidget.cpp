/*
 * PolarLayerGridWidget.cpp - Concentric polar ring grid for interactive per-layer phase alignment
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

#include "PolarLayerGridWidget.h"

#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <algorithm>
#include <cmath>
#include <numbers>

namespace lmms::gui
{

namespace
{

QColor ringColorForIndex(size_t idx)
{
	static const QColor kColors[] = {
		QColor(QStringLiteral("#10B981")), // Emerald (L0)
		QColor(QStringLiteral("#38BDF8")), // Sky (L1)
		QColor(QStringLiteral("#A78BFA")), // Violet (L2)
		QColor(QStringLiteral("#F59E0B")), // Amber (L3)
		QColor(QStringLiteral("#F472B6")), // Rose (L4)
		QColor(QStringLiteral("#2DD4BF")), // Teal (L5)
		QColor(QStringLiteral("#FB923C")), // Orange (L6)
		QColor(QStringLiteral("#818CF8")), // Indigo (L7)
	};
	return kColors[idx % std::size(kColors)];
}

double wrapPos(double v, double mod)
{
	if (mod <= 1e-9) { return 0.0; }
	double r = std::fmod(v, mod);
	if (r < 0.0) { r += mod; }
	return r;
}

} // namespace

PolarLayerGridWidget::PolarLayerGridWidget(QWidget* parent)
	: QWidget(parent)
{
	setMinimumSize(188, 172);
	setMaximumHeight(196);
	setMouseTracking(true);
	setCursor(Qt::OpenHandCursor);
	setToolTip(tr("Concentric Polar Layer Grid — drag any layer ring clockwise/counter-clockwise to align by step/beat; right-click a ring to reset phase to 0"));
}

void PolarLayerGridWidget::setTarget(LoopDeckEngine* engine, uint32_t loopId)
{
	const bool targetChanged = (m_engine != engine || m_loopId != loopId);
	m_engine = engine;
	m_loopId = loopId;
	if (targetChanged)
	{
		m_dragRingIdx = -1;
		m_dragAccumBeats = 0.0;
	}
	refreshLayers();
}

void PolarLayerGridWidget::setGranularity(PolarGridGranularity gran)
{
	if (m_granularity == gran) { return; }
	m_granularity = gran;
	refreshLayers();
}

void PolarLayerGridWidget::setPlayheadPhase(float phase01)
{
	const float c = std::clamp(phase01, 0.0f, 1.0f);
	if (std::abs(c - m_playheadPhase) > 0.002f)
	{
		m_playheadPhase = c;
		update();
	}
}

int PolarLayerGridWidget::computeCellCount(double lengthBeats, int beatsPerBar) const noexcept
{
	const int bpb = std::max(1, beatsPerBar);
	const double effLen = std::max(0.25, lengthBeats);
	switch (m_granularity)
	{
	case PolarGridGranularity::Step:
		return std::clamp(static_cast<int>(std::lround(effLen * 4.0)), 4, 32);
	case PolarGridGranularity::Beat:
		return std::clamp(static_cast<int>(std::lround(effLen)), 4, 32);
	case PolarGridGranularity::Bar:
		return std::clamp(static_cast<int>(std::lround(effLen / static_cast<double>(bpb))), 2, 32);
	case PolarGridGranularity::Auto:
	default:
		if (effLen <= 8.01)
		{
			// <= 2 bars -> 16th-note steps (up to 32)
			return std::clamp(static_cast<int>(std::lround(effLen * 4.0)), 4, 32);
		}
		if (effLen <= 32.01)
		{
			// 3..8 bars -> 1 cell per beat (up to 32)
			return std::clamp(static_cast<int>(std::lround(effLen)), 4, 32);
		}
		// > 8 bars -> 1 cell per bar
		return std::clamp(static_cast<int>(std::lround(effLen / static_cast<double>(bpb))), 4, 32);
	}
}

void PolarLayerGridWidget::refreshLayers()
{
	m_rings.clear();
	if (!m_engine || m_loopId == 0)
	{
		update();
		return;
	}

	LoopSlotConfig cfg;
	if (!m_engine->getLoopConfig(m_loopId, cfg))
	{
		update();
		return;
	}

	m_lengthBeats = std::max(0.25, cfg.lengthBeats);
	m_loopPhaseOffsetBeats = cfg.phaseOffsetBeats;
	m_beatsPerBar = std::max(1, m_engine->beatsPerBar());
	m_numCells = computeCellCount(m_lengthBeats, m_beatsPerBar);

	if (cfg.kind == LoopKind::Audio)
	{
		std::vector<AudioLoopLayer> layers;
		m_engine->getAudioLayers(m_loopId, layers);
		for (size_t li = 0; li < layers.size(); ++li)
		{
			const auto& al = layers[li];
			LayerRing ring;
			ring.layerId = al.id;
			ring.name = al.name.isEmpty() ? QStringLiteral("L%1").arg(li) : al.name;
			ring.color = ringColorForIndex(li);
			ring.muted = al.muted;
			ring.phaseOffsetBeats = al.phaseOffsetBeats;
			ring.cellEnergy.assign(static_cast<size_t>(m_numCells), 0.0f);

			if (al.samples && !al.samples->empty())
			{
				const auto& buf = *al.samples;
				const size_t n = buf.size();
				const double totalSlipFrac = wrapPos(m_loopPhaseOffsetBeats + al.phaseOffsetBeats, m_lengthBeats) / m_lengthBeats;
				float maxPk = 0.001f;
				for (int c = 0; c < m_numCells; ++c)
				{
					// Map displayed polar cell [c, c+1) to source audio window accounting for phase slip
					const double f0Norm = wrapPos(static_cast<double>(c) / static_cast<double>(m_numCells) + totalSlipFrac, 1.0);
					const size_t span = std::max<size_t>(1, n / static_cast<size_t>(m_numCells));
					const size_t start = static_cast<size_t>(std::llround(f0Norm * static_cast<double>(n))) % n;
					const size_t stride = std::max<size_t>(1, span / 48u);
					float pk = 0.0f;
					for (size_t k = 0; k < span; k += stride)
					{
						const SampleFrame& sf = buf[(start + k) % n];
						pk = std::max(pk, std::max(std::abs(sf[0]), std::abs(sf[1])));
					}
					ring.cellEnergy[static_cast<size_t>(c)] = pk;
					maxPk = std::max(maxPk, pk);
				}
				for (float& e : ring.cellEnergy)
				{
					e = std::clamp(e / maxPk, 0.0f, 1.0f);
				}
			}
			m_rings.push_back(std::move(ring));
		}
	}
	else
	{
		std::vector<MidiLoopLayer> layers;
		m_engine->getMidiLayers(m_loopId, layers);
		for (size_t li = 0; li < layers.size(); ++li)
		{
			const auto& ml = layers[li];
			LayerRing ring;
			ring.layerId = ml.id;
			ring.name = ml.name.isEmpty() ? QStringLiteral("L%1").arg(li) : ml.name;
			ring.color = ringColorForIndex(li);
			ring.muted = ml.muted;
			ring.phaseOffsetBeats = ml.phaseOffsetBeats;
			ring.cellEnergy.assign(static_cast<size_t>(m_numCells), 0.0f);

			const double totalSlip = m_loopPhaseOffsetBeats + ml.phaseOffsetBeats;
			const double beatsPerCell = m_lengthBeats / static_cast<double>(m_numCells);
			for (const auto& note : ml.notes)
			{
				const double effStart = wrapPos(note.startBeat - totalSlip, m_lengthBeats);
				const int cell = std::clamp(static_cast<int>(std::floor(effStart / beatsPerCell)), 0, m_numCells - 1);
				const float velNorm = std::clamp(static_cast<float>(note.velocity) / 127.0f, 0.35f, 1.0f);
				ring.cellEnergy[static_cast<size_t>(cell)] = std::max(ring.cellEnergy[static_cast<size_t>(cell)], velNorm);
			}
			m_rings.push_back(std::move(ring));
		}
	}

	if (!m_rings.empty())
	{
		const double maxR = wheelMaxRadius();
		const double minR = std::max(14.0, maxR * 0.24);
		const double ringGap = 2.5;
		const double availR = std::max(12.0, maxR - minR);
		const double ringThick = std::max(7.0, (availR - ringGap * static_cast<double>(m_rings.size() - 1)) / static_cast<double>(m_rings.size()));
		for (size_t ri = 0; ri < m_rings.size(); ++ri)
		{
			const double rIn = minR + static_cast<double>(ri) * (ringThick + ringGap);
			m_rings[ri].innerRadius = rIn;
			m_rings[ri].outerRadius = std::min(maxR, rIn + ringThick);
		}
	}
	if (m_dragRingIdx >= static_cast<int>(m_rings.size()))
	{
		m_dragRingIdx = -1;
	}

	update();
}

QPointF PolarLayerGridWidget::wheelCenter() const
{
	const double side = std::min(static_cast<double>(width()) * 0.56, static_cast<double>(height()) - 8.0);
	return QPointF(10.0 + side * 0.5, static_cast<double>(height()) * 0.5);
}

double PolarLayerGridWidget::wheelMaxRadius() const
{
	const double side = std::min(static_cast<double>(width()) * 0.56, static_cast<double>(height()) - 10.0);
	return std::max(28.0, side * 0.46);
}

int PolarLayerGridWidget::hitTestRing(const QPointF& pos) const
{
	if (m_rings.empty()) { return -1; }
	const QPointF c = wheelCenter();
	const double dx = pos.x() - c.x();
	const double dy = pos.y() - c.y();
	const double dist = std::hypot(dx, dy);
	for (size_t i = 0; i < m_rings.size(); ++i)
	{
		if (dist >= m_rings[i].innerRadius - 2.0 && dist <= m_rings[i].outerRadius + 2.0)
		{
			return static_cast<int>(i);
		}
	}
	return -1;
}

double PolarLayerGridWidget::pointAngleRadians(const QPointF& pos) const
{
	const QPointF c = wheelCenter();
	// 12 o'clock = 0 rad, increasing clockwise
	double a = std::atan2(pos.x() - c.x(), -(pos.y() - c.y()));
	if (a < 0.0) { a += 2.0 * std::numbers::pi; }
	return a;
}

void PolarLayerGridWidget::paintEvent(QPaintEvent*)
{
	QPainter p(this);
	p.setRenderHint(QPainter::Antialiasing, true);

	const QRectF bounds = rect().adjusted(0.5, 0.5, -0.5, -0.5);
	p.setBrush(QColor(13, 18, 28));
	p.setPen(QPen(QColor(34, 46, 66), 1.0));
	p.drawRoundedRect(bounds, 5.0, 5.0);

	const QPointF center = wheelCenter();
	const double maxR = wheelMaxRadius();
	const double minR = std::max(14.0, maxR * 0.24);

	if (m_rings.empty())
	{
		p.setPen(QColor(100, 116, 139));
		QFont f = font();
		f.setPixelSize(10);
		p.setFont(f);
		p.drawText(bounds, Qt::AlignCenter, tr("Record or extract layers to align them on the Polar Grid"));
		return;
	}

	const size_t nRings = m_rings.size();
	const double ringGap = 2.5;
	const double availR = std::max(12.0, maxR - minR);
	const double ringThick = std::max(7.0, (availR - ringGap * static_cast<double>(nRings - 1)) / static_cast<double>(nRings));
	const double cellSweepDeg = 360.0 / static_cast<double>(std::max(1, m_numCells));
	const double cellGapDeg = (m_numCells <= 16) ? 2.2 : 1.3;

	// Draw concentric rings of polar cells (inner = L0, outward = L1, L2...)
	for (size_t ri = 0; ri < nRings; ++ri)
	{
		auto& ring = m_rings[ri];
		const double rIn = minR + static_cast<double>(ri) * (ringThick + ringGap);
		const double rOut = std::min(maxR, rIn + ringThick);
		ring.innerRadius = rIn;
		ring.outerRadius = rOut;

		const bool isDragged = (static_cast<int>(ri) == m_dragRingIdx);
		for (int ci = 0; ci < m_numCells; ++ci)
		{
			// Qt angles: 0 deg = 3 o'clock, counter-clockwise positive -> 12 o'clock = 90 deg, clockwise = negative
			const double startDeg = 90.0 - static_cast<double>(ci) * cellSweepDeg - cellGapDeg * 0.5;
			const double spanDeg = -(cellSweepDeg - cellGapDeg);

			QPainterPath wedge;
			const QRectF outerRect(center.x() - rOut, center.y() - rOut, rOut * 2.0, rOut * 2.0);
			const QRectF innerRect(center.x() - rIn, center.y() - rIn, rIn * 2.0, rIn * 2.0);
			wedge.arcMoveTo(outerRect, startDeg);
			wedge.arcTo(outerRect, startDeg, spanDeg);
			wedge.arcTo(innerRect, startDeg + spanDeg, -spanDeg);
			wedge.closeSubpath();

			const float energy = (ci < static_cast<int>(ring.cellEnergy.size()))
				? ring.cellEnergy[static_cast<size_t>(ci)]
				: 0.0f;
			QColor fill = ring.color;
			if (ring.muted)
			{
				fill = QColor(51, 65, 85, static_cast<int>(55 + energy * 95));
			}
			else
			{
				const int alpha = static_cast<int>(36 + std::pow(energy, 0.7f) * 212.0f);
				fill.setAlpha(std::clamp(alpha, 32, 248));
			}
			p.setBrush(fill);
			const bool isDownbeatCell = (ci == 0);
			p.setPen(isDragged
				? QPen(QColor(248, 250, 252, 180), 1.0)
				: (isDownbeatCell ? QPen(QColor(226, 232, 240, 120), 0.9) : QPen(QColor(15, 23, 42, 140), 0.6)));
			p.drawPath(wedge);
		}
	}

	// 12 o'clock downbeat tick marker
	p.setPen(QPen(QColor(148, 163, 184, 190), 1.4));
	p.drawLine(QPointF(center.x(), center.y() - maxR - 4.0), QPointF(center.x(), center.y() - maxR + 1.0));

	// Live radial playhead needle sweeping all rings together
	const double playAngle = static_cast<double>(m_playheadPhase) * 2.0 * std::numbers::pi;
	const QPointF needleEnd(
		center.x() + std::sin(playAngle) * (maxR + 2.0),
		center.y() - std::cos(playAngle) * (maxR + 2.0));
	p.setPen(QPen(QColor(248, 250, 252, 230), 1.8));
	p.drawLine(center, needleEnd);

	// Center hub readout (cell count / granularity)
	p.setBrush(QColor(11, 16, 26));
	p.setPen(QPen(QColor(56, 189, 248, 160), 1.0));
	p.drawEllipse(center, minR - 2.0, minR - 2.0);
	QFont hubFont = font();
	hubFont.setPixelSize(8);
	hubFont.setBold(true);
	p.setFont(hubFont);
	p.setPen(QColor(186, 230, 253));
	p.drawText(QRectF(center.x() - minR, center.y() - minR, minR * 2.0, minR * 2.0),
		Qt::AlignCenter, QStringLiteral("%1").arg(m_numCells));

	// Right-side legend showing each ring's name + live phase offset (beats)
	const double legX = center.x() + maxR + 14.0;
	const double legW = std::max(40.0, bounds.right() - legX - 6.0);
	if (legW >= 54.0)
	{
		QFont legFont = font();
		legFont.setPixelSize(9);
		legFont.setBold(true);
		p.setFont(legFont);
		p.setPen(QColor(148, 163, 184));
		p.drawText(QRectF(legX, bounds.top() + 5.0, legW, 14.0),
			Qt::AlignLeft | Qt::AlignVCenter, tr("Drag rings to sync"));

		double y = bounds.top() + 22.0;
		for (size_t ri = 0; ri < nRings && y + 14.0 < bounds.bottom() - 4.0; ++ri)
		{
			const auto& ring = m_rings[ri];
			const bool isDragged = (static_cast<int>(ri) == m_dragRingIdx);
			if (isDragged)
			{
				p.fillRect(QRectF(legX - 3.0, y - 1.0, legW + 2.0, 15.0), QColor(30, 41, 59, 200));
			}
			p.setPen(Qt::NoPen);
			p.setBrush(ring.muted ? QColor(71, 85, 105) : ring.color);
			p.drawEllipse(QPointF(legX + 5.0, y + 6.5), 4.0, 4.0);

			// Display signed phase slip relative to Beat 1 (negative/positive shortest path)
			double signedOff = -ring.phaseOffsetBeats;
			if (signedOff < -m_lengthBeats * 0.5) { signedOff += m_lengthBeats; }
			if (signedOff > m_lengthBeats * 0.5) { signedOff -= m_lengthBeats; }
			const QString offStr = (std::abs(signedOff) < 0.01)
				? QStringLiteral("0")
				: QStringLiteral("%1%2b").arg(signedOff > 0.0 ? QStringLiteral("+") : QString()).arg(signedOff, 0, 'f', 2);

			p.setPen(ring.muted ? QColor(100, 116, 139) : QColor(226, 232, 240));
			const QFontMetrics fm(legFont);
			const int offW = fm.horizontalAdvance(offStr) + 4;
			const QString elided = fm.elidedText(ring.name, Qt::ElideRight, std::max(24, static_cast<int>(legW) - 16 - offW));
			p.drawText(QRectF(legX + 13.0, y, legW - 13.0 - offW, 14.0), Qt::AlignLeft | Qt::AlignVCenter, elided);
			p.setPen(std::abs(signedOff) > 0.01 ? QColor(56, 189, 248) : QColor(100, 116, 139));
			p.drawText(QRectF(legX + legW - offW, y, offW, 14.0), Qt::AlignRight | Qt::AlignVCenter, offStr);
			y += 16.0;
		}
	}
}

void PolarLayerGridWidget::mousePressEvent(QMouseEvent* event)
{
	const int hit = hitTestRing(event->position());
	if (hit < 0 || !m_engine || m_loopId == 0)
	{
		QWidget::mousePressEvent(event);
		return;
	}

	if (event->button() == Qt::RightButton)
	{
		const uint32_t lid = m_rings[static_cast<size_t>(hit)].layerId;
		m_engine->setLayerPhaseOffset(m_loopId, lid, 0.0);
		refreshLayers();
		emit layerPhaseChanged(m_loopId, lid);
		event->accept();
		return;
	}

	if (event->button() == Qt::LeftButton)
	{
		m_dragRingIdx = hit;
		m_dragStartAngle = pointAngleRadians(event->position());
		m_dragOrigOffsetBeats = m_rings[static_cast<size_t>(hit)].phaseOffsetBeats;
		m_dragAccumBeats = 0.0;
		setCursor(Qt::ClosedHandCursor);
		update();
		event->accept();
		return;
	}
	QWidget::mousePressEvent(event);
}

void PolarLayerGridWidget::mouseMoveEvent(QMouseEvent* event)
{
	if (m_dragRingIdx < 0 || m_dragRingIdx >= static_cast<int>(m_rings.size()) || !m_engine)
	{
		const int hit = hitTestRing(event->position());
		setCursor(hit >= 0 ? Qt::OpenHandCursor : Qt::ArrowCursor);
		QWidget::mouseMoveEvent(event);
		return;
	}

	const double angle = pointAngleRadians(event->position());
	double deltaRad = angle - m_dragStartAngle;
	if (deltaRad > std::numbers::pi) { deltaRad -= 2.0 * std::numbers::pi; }
	if (deltaRad < -std::numbers::pi) { deltaRad += 2.0 * std::numbers::pi; }
	m_dragStartAngle = angle;

	const double deltaBeatsRaw = (deltaRad / (2.0 * std::numbers::pi)) * m_lengthBeats;
	m_dragAccumBeats += deltaBeatsRaw;

	// Snap clockwise drag to 1 polar cell (or 1/16th step when holding Shift)
	const double cellBeats = m_lengthBeats / static_cast<double>(std::max(1, m_numCells));
	const double snapUnit = (event->modifiers() & Qt::ShiftModifier) ? 0.25 : cellBeats;
	const double snappedDelta = std::round(m_dragAccumBeats / snapUnit) * snapUnit;
	// Clockwise drag (+snappedDelta) shifts hits later around the wheel -> decreases phaseOffsetBeats
	const double targetOffset = wrapPos(m_dragOrigOffsetBeats - snappedDelta, m_lengthBeats);
	auto& ring = m_rings[static_cast<size_t>(m_dragRingIdx)];
	if (std::abs(targetOffset - ring.phaseOffsetBeats) > 1e-4)
	{
		const uint32_t lid = ring.layerId;
		m_engine->setLayerPhaseOffset(m_loopId, lid, targetOffset);
		refreshLayers();
		emit layerPhaseChanged(m_loopId, lid);
	}
	event->accept();
}

void PolarLayerGridWidget::mouseReleaseEvent(QMouseEvent* event)
{
	if (m_dragRingIdx >= 0)
	{
		m_dragRingIdx = -1;
		setCursor(Qt::OpenHandCursor);
		update();
		event->accept();
		return;
	}
	QWidget::mouseReleaseEvent(event);
}

} // namespace lmms::gui
