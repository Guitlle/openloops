/*
 * PolarLayerGridWidget.h - Concentric polar ring grid for interactive per-layer phase alignment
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

#ifndef OPENLOOPS_GUI_POLAR_LAYER_GRID_WIDGET_H
#define OPENLOOPS_GUI_POLAR_LAYER_GRID_WIDGET_H

#include <QColor>
#include <QPointer>
#include <QWidget>
#include <cstdint>
#include <vector>

#include "LoopDeck.h"
#include "lmms_export.h"

namespace lmms::gui
{

enum class PolarGridGranularity : int
{
	Auto = 0,
	Step = 1,
	Beat = 2,
	Bar = 3
};

/*! Interactive concentric Polar Layer Grid for aligning layers inside a loop.
 *  Each layer (L0, L1, L2...) is drawn as a concentric ring of polar cells
 *  lit by its real audio energy / MIDI note hits. Dragging any ring clockwise
 *  or counter-clockwise slips that layer's phase by step/beat/bar live.
 */
class LMMS_EXPORT PolarLayerGridWidget : public QWidget
{
	Q_OBJECT
public:
	explicit PolarLayerGridWidget(QWidget* parent = nullptr);
	~PolarLayerGridWidget() override = default;

	void setTarget(LoopDeckEngine* engine, uint32_t loopId);
	void setGranularity(PolarGridGranularity gran);
	PolarGridGranularity granularity() const noexcept { return m_granularity; }

	void setPlayheadPhase(float phase01);
	void refreshLayers();

	int ringCount() const noexcept { return static_cast<int>(m_rings.size()); }
	int cellCount() const noexcept { return m_numCells; }
	int subBinsPerCell() const noexcept { return m_subBinsPerCell; }
	int histBinCount() const noexcept { return m_numCells * m_subBinsPerCell; }

signals:
	void layerPhaseChanged(uint32_t loopId, uint32_t layerId);

protected:
	void paintEvent(QPaintEvent* event) override;
	void mousePressEvent(QMouseEvent* event) override;
	void mouseMoveEvent(QMouseEvent* event) override;
	void mouseReleaseEvent(QMouseEvent* event) override;

private:
	struct LayerRing
	{
		uint32_t layerId = 0;
		QString name;
		QColor color;
		bool muted = false;
		double phaseOffsetBeats = 0.0;
		std::vector<float> cellEnergy;
		std::vector<float> histEnergy;
		double innerRadius = 0.0;
		double outerRadius = 0.0;
	};

	QPointF wheelCenter() const;
	double wheelMaxRadius() const;
	int hitTestRing(const QPointF& pos) const;
	double pointAngleRadians(const QPointF& pos) const;
	int computeCellCount(double lengthBeats, int beatsPerBar) const noexcept;
	int computeSubBinsPerCell(double lengthBeats, int numCells) const noexcept;

	QPointer<LoopDeckEngine> m_engine;
	uint32_t m_loopId = 0;
	double m_lengthBeats = 4.0;
	double m_loopPhaseOffsetBeats = 0.0;
	int m_beatsPerBar = 4;
	int m_numCells = 16;
	int m_subBinsPerCell = 8;
	PolarGridGranularity m_granularity = PolarGridGranularity::Auto;
	float m_playheadPhase = 0.0f;

	std::vector<LayerRing> m_rings;

	int m_dragRingIdx = -1;
	double m_dragStartAngle = 0.0;
	double m_dragOrigOffsetBeats = 0.0;
	double m_dragAccumBeats = 0.0;
};

} // namespace lmms::gui

#endif // OPENLOOPS_GUI_POLAR_LAYER_GRID_WIDGET_H
