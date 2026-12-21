/*
 * PatternEditor.h - basic main-window for editing patterns
 *
 * Copyright (c) 2004-2014 Tobias Doerffel <tobydox/at/users.sourceforge.net>
 * 
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public
 * License along with this program (see COPYING); if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 *
 */

#ifndef LMMS_GUI_PATTERN_EDITOR_H
#define LMMS_GUI_PATTERN_EDITOR_H

#include <QPointer>
#include "Editor.h"
#include "TrackContainerView.h"

class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSpinBox;
class QToolButton;

namespace lmms
{

class MidiClip;
class PatternStore;

namespace gui
{

class ComboBox;
class TimeLineWidget;
class PatternEditor;


class StepGraphDrawer : public QWidget
{
	Q_OBJECT
public:
	enum class Lane : int
	{
		Velocity = 0,
		Pan = 1,
		Pitch = 2,
		Shift = 3
	};

	explicit StepGraphDrawer(PatternEditor* editor, QWidget* parent = nullptr);

	void setClip(MidiClip* clip);
	MidiClip* clip() const;
	void setLane(Lane lane);
	Lane lane() const { return m_lane; }
	void refreshFromClip();

protected:
	void paintEvent(QPaintEvent* event) override;
	void resizeEvent(QResizeEvent* event) override;
	void mousePressEvent(QMouseEvent* event) override;
	void mouseMoveEvent(QMouseEvent* event) override;
	void mouseReleaseEvent(QMouseEvent* event) override;
	void leaveEvent(QEvent* event) override;

private:
	int canvasTop() const { return 30; }
	QRect stepAreaRect() const;
	int stepAtX(int x) const;
	void applyPaintAt(const QPoint& pos, bool isInitialClick);
	QString formatStepValue(int step) const;
	void syncHeaderControls();
	void buildCodeCompanionWidget();
	void syncCodeCompanionControls();

	PatternEditor* m_editor;
	QPointer<MidiClip> m_clip;
	Lane m_lane = Lane::Velocity;
	bool m_dragging = false;
	int m_hoverStep = -1;

	QWidget* m_headerWidget = nullptr;
	QLabel* m_trackLabel = nullptr;
	QPushButton* m_velBtn = nullptr;
	QPushButton* m_panBtn = nullptr;
	QPushButton* m_pitchBtn = nullptr;
	QPushButton* m_shiftBtn = nullptr;
	QLabel* m_stepsLabel = nullptr;
	QSpinBox* m_stepsSpin = nullptr;
	QComboBox* m_divCombo = nullptr;
	QPushButton* m_humanizeBtn = nullptr;
	QPushButton* m_resetBtn = nullptr;
	QLabel* m_readoutLabel = nullptr;

	// Adaptive Live-Code Companion panel (shown when active clip is in `</>` Code mode)
	QWidget* m_codeCompanionWidget = nullptr;
	QLineEdit* m_codeDurEdit = nullptr;
	QLineEdit* m_codeOctEdit = nullptr;
	QLineEdit* m_codeVelEdit = nullptr;
	QSpinBox* m_codeGateSpin = nullptr;
	QSpinBox* m_codeSwingSpin = nullptr;
	QLabel* m_codeDiagLabel = nullptr;
	QPushButton* m_codeBakeBtn = nullptr;

	bool m_updatingControls = false;
};


class PatternEditor : public TrackContainerView
{
	Q_OBJECT
public:
	PatternEditor(PatternStore* ps);

	bool fixedClips() const override
	{
		return true;
	}

	void removeViewsForPattern(int pattern);

	void saveSettings(QDomDocument& doc, QDomElement& element) override;
	void loadSettings(const QDomElement& element) override;

	void setActiveStepClip(MidiClip* clip);
	MidiClip* activeStepClip() const;
	bool isStepGraphVisible() const;
	void setStepGraphVisible(bool visible);
	QString stepSummaryText() const;
	bool anyCodeRowInCurrentPattern() const;
	bool isCodeBarQuantized() const noexcept { return m_codeBarQuantize; }
	void setCodeBarQuantized(bool enabled);

	//! Minimum width which the beat clips in the Pattern Editor can be resized to by changing the width of the track header.
	static constexpr int MinPatternWidthPixels = 384;

public slots:
	void addSteps();
	void cloneSteps();
	void removeSteps();
	void togglePatternCodeMode();
	void addSampleTrack();
	void addAutomationTrack();
	void addInstrumentTrack(const QString& pluginName);
	void cloneClip();
	void updateMaxSteps();
	void updatePosition();

signals:
	void stepSummaryChanged(const QString& text);

protected slots:
	void dropEvent(QDropEvent * de ) override;
	void resizeEvent(QResizeEvent* de) override;
	void updatePixelsPerBar();

private:
	MidiClip* findDefaultStepClip() const;
	PatternStore* m_ps;
	TimeLineWidget* m_timeLine;
	QWidget* m_addTrackFooter;
	StepGraphDrawer* m_stepGraphDrawer;
	tick_t m_maxClipLength;
	bool m_codeBarQuantize = false;
	void makeSteps( bool clone );
};


class PatternEditorWindow : public Editor
{
Q_OBJECT
public:
	PatternEditorWindow(PatternStore* ps);
	~PatternEditorWindow() = default;

	QSize sizeHint() const override;

	PatternEditor* m_editor;

public slots:
	void play() override;
	void stop() override;
	void openGrooveDesigner();

protected:
	void keyPressEvent(QKeyEvent* ke) override;

private:
	ComboBox* m_patternComboBox;
	QSpinBox* m_swingSpin = nullptr;
	QPushButton* m_codeModeBtn = nullptr;
	QPushButton* m_codeEvalModeBtn = nullptr;
	QPushButton* m_graphToggleBtn = nullptr;
	QPushButton* m_autoLastTouchedBtn = nullptr;
	QPushButton* m_toggleLanesBtn = nullptr;
	QToolButton* m_autoRecBtn = nullptr;
	QLabel* m_stepsBadgeLabel = nullptr;
};


} // namespace gui

} // namespace lmms

#endif // LMMS_GUI_PATTERN_EDITOR_H
