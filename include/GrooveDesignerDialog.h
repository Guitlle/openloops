/*
 * GrooveDesignerDialog.h - Pattern-Editor-first Rhythm & Groove Designer UI with X/Y Feel Pad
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

#ifndef OPENLOOPS_GROOVE_DESIGNER_DIALOG_H
#define OPENLOOPS_GROOVE_DESIGNER_DIALOG_H

#include <array>
#include <vector>

#include <QDialog>
#include <QWidget>

#include "GrooveGenerator.h"

class QCheckBox;
class QComboBox;
class QGroupBox;
class QLabel;
class QPushButton;
class QSlider;
class QSpinBox;

namespace lmms
{

class InstrumentTrack;

namespace gui
{

//! Draggable 2D X/Y Feel Pad (X = Simple..Complex, Y = Soft..Loud)
class GrooveXYPad : public QWidget
{
	Q_OBJECT
public:
	explicit GrooveXYPad(QWidget* parent = nullptr);

	float complexity() const { return m_complexity; }
	float intensity() const { return m_intensity; }
	void setFeel(float complexity, float intensity);

signals:
	void feelChanged(float complexity, float intensity);

protected:
	void paintEvent(QPaintEvent* event) override;
	void mousePressEvent(QMouseEvent* event) override;
	void mouseMoveEvent(QMouseEvent* event) override;

private:
	void updateFromPos(const QPointF& pos);

	float m_complexity = 0.5f;
	float m_intensity = 0.7f;
};

//! Compact 4-lane visual rhythm preview strip (Kick / Snare / Hats / Perc)
class GroovePreviewStrip : public QWidget
{
	Q_OBJECT
public:
	explicit GroovePreviewStrip(QWidget* parent = nullptr);

	void setNotes(const std::vector<GrooveNote>& notes, int bars);

protected:
	void paintEvent(QPaintEvent* event) override;

private:
	std::vector<GrooveNote> m_notes;
	int m_bars = 2;
};

class GrooveDesignerDialog : public QDialog
{
	Q_OBJECT
public:
	enum class TargetMode
	{
		PatternEditor = 0,
		SongEditorGmTrack = 1
	};

	explicit GrooveDesignerDialog(QWidget* parent = nullptr);

	GrooveParams currentParams() const;
	PatternDrumMapping currentPatternMapping() const;

	void refreshSources();

protected:
	void showEvent(QShowEvent* event) override;

private slots:
	void onTargetModeChanged(int idx);
	void onStyleChanged(int idx);
	void onParamsEdited();
	void onMutateClicked();
	void onLoadStyleKitClicked();
	void onAutoMapClicked();
	void onPlayToggleClicked();
	void onApplyClicked();
	void onNewSongGmTrackClicked();
	void updatePlayButtonState();

private:
	TargetMode currentTargetMode() const;
	void refreshPatternTrackCombos(const PatternDrumMapping* overrideMapping = nullptr);
	void refreshSongTrackList(InstrumentTrack* selectTrack = nullptr);
	InstrumentTrack* selectedSongTrack() const;
	void refreshPreview();
	void updateStyleKitButtonLabel();

	QComboBox* m_targetModeCombo = nullptr;
	QComboBox* m_styleCombo = nullptr;
	QLabel* m_styleDescLabel = nullptr;

	// Pattern Editor multi-track target UI
	QGroupBox* m_patternMapBox = nullptr;
	QLabel* m_patternInfoLabel = nullptr;
	QPushButton* m_loadKitBtn = nullptr;
	QPushButton* m_autoMapBtn = nullptr;
	std::array<QComboBox*, kDrumRoleCount> m_roleCombos{};

	// Song Editor single GM track target UI (optional mode)
	QWidget* m_songTargetWidget = nullptr;
	QComboBox* m_songTrackCombo = nullptr;
	QPushButton* m_newGmTrackBtn = nullptr;

	GrooveXYPad* m_xyPad = nullptr;
	GroovePreviewStrip* m_previewStrip = nullptr;
	QLabel* m_feelReadout = nullptr;

	QSlider* m_swingSlider = nullptr;
	QSlider* m_humanizeSlider = nullptr;
	QSlider* m_fillSlider = nullptr;
	QComboBox* m_barsCombo = nullptr;
	QSpinBox* m_startBarSpin = nullptr;

	QCheckBox* m_kickCheck = nullptr;
	QCheckBox* m_snareCheck = nullptr;
	QCheckBox* m_hatsCheck = nullptr;
	QCheckBox* m_percCheck = nullptr;
	QCheckBox* m_liveApplyCheck = nullptr;
	QLabel* m_statusLabel = nullptr;
	QPushButton* m_playBtn = nullptr;
	QPushButton* m_applyBtn = nullptr;

	uint32_t m_seed = 1;
	bool m_updatingUi = false;
};

} // namespace gui

} // namespace lmms

#endif // OPENLOOPS_GROOVE_DESIGNER_DIALOG_H
