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

enum class FlowSnapMode : int
{
	Bar = 0,
	Beat = 1,
	Eighth = 2,
	Sixteenth = 3,
	Free = 4
};

class LMMS_EXPORT FlowRibbonWidget : public QWidget
{
	Q_OBJECT
public:
	explicit FlowRibbonWidget(QWidget* parent = nullptr);
	~FlowRibbonWidget() override = default;

	void setWindowBars(double bars);
	double windowBars() const noexcept { return m_windowBars; }

	void setSnapMode(FlowSnapMode mode);
	FlowSnapMode snapMode() const noexcept { return m_snapMode; }

	//! Update live scrolling waveform peaks + MIDI notes (ignored while frozen)
	void updateLiveData(
		std::vector<float> audioPeaks,
		std::vector<FlowMidiNote> midiNotes,
		double windowEndBeat,
		int beatsPerBar);

	//! Update intact Song section / LoopState tag spans (auto-packed into compact micro-rows for irregular overlaps)
	void setTagSpans(std::vector<FlowTagSpan> spans, int64_t windowStartFrame, int64_t windowEndFrame);
	uint32_t selectedTagStateId() const noexcept { return m_selectedTagStateId; }
	int packedTagRowCount() const noexcept { return m_packedTagRows; }

	//! Freeze the ribbon onto a captured FlowSnapshot so the user can calmly zoom, pan, preview & extract
	void setFrozenSnapshot(const FlowSnapshot& snap);
	void unfreeze();
	bool isFrozen() const noexcept { return m_frozen; }
	const FlowSnapshot& frozenSnapshot() const noexcept { return m_frozenSnapshot; }

	void setPreviewPlayhead(bool active, float phase);

	bool hasSelection() const noexcept { return m_hasSelection && m_selEndBeat > m_selStartBeat + 0.2; }
	double selectionStartBeat() const noexcept { return m_selStartBeat; }
	double selectionEndBeat() const noexcept { return m_selEndBeat; }
	void setSelectionBeats(double startBeat, double endBeat);
	void clearSelection();

	// Navigation & Zoom (auto-freezes if currently live)
	void zoomBy(double factor, double anchorNorm = 0.5);
	void zoomFitAll();
	void panByFraction(double fraction);
	bool jumpToActivity(int direction);

	static std::vector<float> computePeaksFromFrames(const std::vector<SampleFrame>& frames, size_t numBins);

signals:
	//! Emitted when user starts dragging a selection while live so the parent can freeze a snapshot immediately
	void freezeRequested();
	void selectionChanged(bool hasSelection, double startBeat, double endBeat);
	void tagSpanSelected(uint32_t stateId, const QString& stateName);
	void previewToggleRequested();

protected:
	bool event(QEvent* ev) override;
	void paintEvent(QPaintEvent* event) override;
	void mousePressEvent(QMouseEvent* event) override;
	void mouseMoveEvent(QMouseEvent* event) override;
	void mouseReleaseEvent(QMouseEvent* event) override;
	void mouseDoubleClickEvent(QMouseEvent* event) override;
	void wheelEvent(QWheelEvent* event) override;
	void keyPressEvent(QKeyEvent* event) override;

private:
	static constexpr double kMinimapHeight = 14.0;

	struct PackedTag
	{
		FlowTagSpan span;
		double startBeat = 0.0;
		double endBeat = 0.0;
		int row = 0;
	};

	enum class DragMode
	{
		None,
		NewSelection,
		ResizeLeft,
		ResizeRight,
		MoveSelection,
		PanView,
		ScrubMinimap
	};

	double viewStartBeat() const noexcept;
	double viewEndBeat() const noexcept;
	double viewBeats() const noexcept;
	double fullStartBeat() const noexcept;
	double fullEndBeat() const noexcept;
	double xToBeat(double x) const noexcept;
	double beatToX(double beat) const noexcept;
	double snapStepBeats(bool shiftMod) const noexcept;
	double snapBeat(double beat, bool shiftMod) const noexcept;
	void recomputeFrozenViewPeaks();
	void rebuildPackedTags();

	double m_windowBars = 64.0;
	double m_windowEndBeat = 256.0;
	int m_beatsPerBar = 4;
	FlowSnapMode m_snapMode = FlowSnapMode::Bar;

	std::vector<float> m_audioPeaks;
	std::vector<FlowMidiNote> m_midiNotes;
	std::vector<FlowTagSpan> m_tagSpans;
	int64_t m_tagWinStartFrame = 0;
	int64_t m_tagWinEndFrame = 0;
	std::vector<PackedTag> m_packedTags;
	int m_packedTagRows = 0;
	uint32_t m_selectedTagStateId = 0;

	bool m_frozen = false;
	FlowSnapshot m_frozenSnapshot;
	double m_viewStartBeat = 0.0;
	double m_viewEndBeat = 256.0;

	bool m_previewActive = false;
	float m_previewPhase = 0.0f;

	bool m_hasSelection = false;
	double m_selStartBeat = 0.0;
	double m_selEndBeat = 0.0;

	DragMode m_dragMode = DragMode::None;
	double m_dragAnchorBeat = 0.0;
	double m_dragOrigStart = 0.0;
	double m_dragOrigEnd = 0.0;
	double m_panOrigViewStart = 0.0;
	double m_panOrigViewEnd = 0.0;
	double m_panStartX = 0.0;
};

} // namespace lmms::gui

#endif // OPENLOOPS_GUI_FLOW_RIBBON_WIDGET_H
