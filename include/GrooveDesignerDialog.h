/*
 * GrooveDesignerDialog.h - Simplified </> Live-Code Rhythm & Groove Designer UI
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

#include <QDialog>
#include <QWidget>

#include "GrooveGenerator.h"

class QCheckBox;
class QComboBox;
class QLabel;
class QPlainTextEdit;
class QPushButton;
class QSlider;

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

class GrooveDesignerDialog : public QDialog
{
	Q_OBJECT
public:
	explicit GrooveDesignerDialog(QWidget* parent = nullptr);

	GrooveParams currentParams() const;

	void refreshSources();
	void selectDrumTrack(InstrumentTrack* track);

protected:
	void showEvent(QShowEvent* event) override;

private slots:
	void onPatternChanged(int idx);
	void onStyleChanged(int idx);
	void onParamsEdited();
	void onMutateClicked();
	void onPlayToggleClicked();
	void onApplyClicked();
	void updatePlayButtonState();

private:
	void refreshPatternList(int selectPattern = -1);
	void refreshDrumTrackList(InstrumentTrack* selectTrack = nullptr);
	InstrumentTrack* selectedDrumTrack() const;
	void refreshPreview();

	QComboBox* m_patternCombo = nullptr;
	QComboBox* m_drumTrackCombo = nullptr;

	QComboBox* m_styleCombo = nullptr;
	QComboBox* m_sectionCombo = nullptr;
	QLabel* m_styleDescLabel = nullptr;

	GrooveXYPad* m_xyPad = nullptr;
	QLabel* m_feelReadout = nullptr;

	QSlider* m_swingSlider = nullptr;
	QLabel* m_swingValueLabel = nullptr;
	QPushButton* m_mutateBtn = nullptr;

	QCheckBox* m_kickCheck = nullptr;
	QCheckBox* m_snareCheck = nullptr;
	QCheckBox* m_hatsCheck = nullptr;
	QCheckBox* m_percCheck = nullptr;

	QPlainTextEdit* m_codePreviewEdit = nullptr;
	QPushButton* m_playBtn = nullptr;
	QPushButton* m_applyBtn = nullptr;
	QLabel* m_statusLabel = nullptr;

	uint32_t m_seed = 1;
	bool m_updatingUi = false;
};

} // namespace gui
} // namespace lmms

#endif // OPENLOOPS_GROOVE_DESIGNER_DIALOG_H
