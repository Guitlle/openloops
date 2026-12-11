/*
 * FlowRibbonWidget.h - Live scrolling Audio + MIDI idea stream with bar selection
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

#ifndef OPENLOOPS_GUI_FLOW_RIBBON_WIDGET_H
#define OPENLOOPS_GUI_FLOW_RIBBON_WIDGET_H

#include <QWidget>
#include <vector>

#include "LoopDeck.h"
#include "lmms_export.h"

namespace lmms::gui
{

class LMMS_EXPORT FlowRibbonWidget : public QWidget
{
	Q_OBJECT
public:
	explicit FlowRibbonWidget(QWidget* parent = nullptr);
	~FlowRibbonWidget() override = default;

	void setWindowBars(double bars);
	double windowBars() const noexcept { return m_windowBars; }

	//! Update live scrolling waveform peaks + MIDI notes (ignored while frozen)
	void updateLiveData(
		std::vector<float> audioPeaks,
		std::vector<FlowMidiNote> midiNotes,
		double windowEndBeat,
		int beatsPerBar);

	//! Freeze the ribbon onto a captured FlowSnapshot so the user can calmly select & extract multiple ideas
	void setFrozenSnapshot(const FlowSnapshot& snap);
	void unfreeze();
	bool isFrozen() const noexcept { return m_frozen; }
	const FlowSnapshot& frozenSnapshot() const noexcept { return m_frozenSnapshot; }

	bool hasSelection() const noexcept { return m_hasSelection && m_selEndBeat > m_selStartBeat + 0.2; }
	double selectionStartBeat() const noexcept { return m_selStartBeat; }
	double selectionEndBeat() const noexcept { return m_selEndBeat; }
	void setSelectionBeats(double startBeat, double endBeat);
	void clearSelection();

	static std::vector<float> computePeaksFromFrames(const std::vector<SampleFrame>& frames, size_t numBins);

signals:
	//! Emitted when user starts dragging a selection while live so the parent can freeze a snapshot immediately
	void freezeRequested();
	void selectionChanged(bool hasSelection, double startBeat, double endBeat);

protected:
	void paintEvent(QPaintEvent* event) override;
	void mousePressEvent(QMouseEvent* event) override;
	void mouseMoveEvent(QMouseEvent* event) override;
	void mouseReleaseEvent(QMouseEvent* event) override;
	void mouseDoubleClickEvent(QMouseEvent* event) override;

private:
	enum class DragMode
	{
		None,
		NewSelection,
		ResizeLeft,
		ResizeRight,
		MoveSelection
	};

	double windowStartBeat() const noexcept;
	double windowBeats() const noexcept;
	double xToBeat(double x) const noexcept;
	double beatToX(double beat) const noexcept;
	double snapBeat(double beat, bool fineBeatSnap) const noexcept;

	double m_windowBars = 8.0;
	double m_windowEndBeat = 32.0;
	int m_beatsPerBar = 4;

	std::vector<float> m_audioPeaks;
	std::vector<FlowMidiNote> m_midiNotes;

	bool m_frozen = false;
	FlowSnapshot m_frozenSnapshot;

	bool m_hasSelection = false;
	double m_selStartBeat = 0.0;
	double m_selEndBeat = 0.0;

	DragMode m_dragMode = DragMode::None;
	double m_dragAnchorBeat = 0.0;
	double m_dragOrigStart = 0.0;
	double m_dragOrigEnd = 0.0;
};

} // namespace lmms::gui

#endif // OPENLOOPS_GUI_FLOW_RIBBON_WIDGET_H
