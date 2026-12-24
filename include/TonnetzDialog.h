/*
 * TonnetzDialog.h - Interactive Visual Tonnetz Explorer, Live Ambient Player & </> Composer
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

#ifndef OPENLOOPS_TONNETZ_DIALOG_H
#define OPENLOOPS_TONNETZ_DIALOG_H

#include <array>
#include <vector>

#include <QDialog>
#include <QPointF>
#include <QPointer>
#include <QString>
#include <QWidget>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSlider;
class QSpinBox;
class QTimer;

namespace lmms
{
class InstrumentTrack;
}

namespace lmms::gui
{

struct TonnetzTriad
{
	int col = 0;        //!< Lattice column (5ths axis)
	int row = 0;        //!< Lattice row (major 3rds axis)
	bool isMinor = false; //!< false = upward Major triangle, true = downward Minor triangle

	bool operator==(const TonnetzTriad& o) const
	{
		return col == o.col && row == o.row && isMinor == o.isMinor;
	}
	bool operator!=(const TonnetzTriad& o) const { return !(*this == o); }
};

struct TonnetzStep
{
	TonnetzTriad triad;
	QString op;      //!< ".", "P", "L", "R", "PL", "H", etc.
	int flavor = 1;  //!< 0=Triad, 1=7th, 2=Dom7, 3=9th, 4=Sus4, 5=m7b5, 6=Dim7
};

//! Interactive glowing Euler Tonnetz lattice widget (point-and-click, legato glide, path display)
class TonnetzLatticeWidget : public QWidget
{
	Q_OBJECT
public:
	explicit TonnetzLatticeWidget(QWidget* parent = nullptr);

	static int pitchClassAt(int col, int row);
	static int rootPitchClass(const TonnetzTriad& t);
	static QString chordLabel(const TonnetzTriad& t);
	static QString shortestOpBetween(const TonnetzTriad& from, const TonnetzTriad& to);
	static std::array<TonnetzTriad, 3> adjacentTriads(const TonnetzTriad& t);

	void setActiveTriad(const TonnetzTriad& t, bool active);
	void setWalkPath(const std::vector<TonnetzStep>& path);
	const TonnetzTriad& activeTriad() const { return m_activeTriad; }
	bool hasActiveTriad() const { return m_hasActive; }

signals:
	void triadPressed(const TonnetzTriad& triad);
	void triadTensionPressed(const TonnetzTriad& triad);
	void triadGlided(const TonnetzTriad& triad);
	void triadReleased();

protected:
	void paintEvent(QPaintEvent* event) override;
	void mousePressEvent(QMouseEvent* event) override;
	void mouseMoveEvent(QMouseEvent* event) override;
	void mouseReleaseEvent(QMouseEvent* event) override;
	void leaveEvent(QEvent* event) override;

private:
	static constexpr int kColMin = -3;
	static constexpr int kColMax = 3;
	static constexpr int kRowMin = -2;
	static constexpr int kRowMax = 2;

	QPointF latticePoint(int col, int row) const;
	std::array<QPointF, 3> triangleVertices(const TonnetzTriad& t) const;
	QPointF triangleCenter(const TonnetzTriad& t) const;
	bool hitTest(const QPointF& pos, TonnetzTriad& outTriad) const;

	TonnetzTriad m_activeTriad{0, 0, false};
	bool m_hasActive = false;
	TonnetzTriad m_hoverTriad{0, 0, false};
	bool m_hasHover = false;
	bool m_mouseDown = false;
	std::vector<TonnetzStep> m_path;
};

//! Interactive Visual Tonnetz Explorer, Live Ambient Instrument & </> Text Composer
class TonnetzDialog : public QDialog
{
	Q_OBJECT
public:
	explicit TonnetzDialog(QWidget* parent = nullptr);
	~TonnetzDialog() override;

	void refreshTargets(InstrumentTrack* selectTrack = nullptr);
	QString currentPatternString() const;

protected:
	void showEvent(QShowEvent* event) override;
	void hideEvent(QHideEvent* event) override;
	void keyPressEvent(QKeyEvent* event) override;

private slots:
	void onTriadPressed(const TonnetzTriad& triad);
	void onTriadTensionPressed(const TonnetzTriad& triad);
	void onTriadGlided(const TonnetzTriad& triad);
	void onTriadReleased();
	void onAmbientWalkToggled(bool enabled);
	void onAmbientStepTick();
	void onLatchToggled(bool enabled);
	void onStopNotesClicked();
	void onUndoStepClicked();
	void onClearWalkClicked();
	void onHomeClicked();
	void onRandomStepClicked();
	void onModeChanged(int index);
	void onFlavorChanged(int index);
	void onApplyToLoopClicked();
	void onCopyTextClicked();
	void onArpStepTick();
	void onSongPlaybackStateChanged();

private:
	InstrumentTrack* selectedTrack() const;
	int currentFlavorIndex() const;
	static QString flavorSuffixForStart(int flavorIdx, bool isMinor);
	static QString flavorSuffixForStep(int flavorIdx, bool isMinor);
	static QString flavorDisplayName(int flavorIdx);
	std::vector<int> voiceLeadToTriad(const TonnetzTriad& t, int flavorOverride = -1);
	std::vector<std::vector<int>> buildLiveStepsForMode(const TonnetzTriad& t, const std::vector<int>& chordNotes) const;
	void playTriadLive(const TonnetzTriad& triad, int flavorOverride = -1);
	void ensureExclusiveLivePlay(InstrumentTrack* trk);
	void restoreBypassedPatternFx();
	void sendLegatoNotes(const std::vector<int>& newNotes);
	void releaseAllActiveNotes();
	void recordTriadStep(const TonnetzTriad& triad, int flavorOverride = -1);
	void updatePatternPreview();
	void updateWalkTimerInterval();

	QComboBox* m_trackCombo = nullptr;
	QComboBox* m_patternCombo = nullptr;
	QCheckBox* m_latchCheck = nullptr;
	QCheckBox* m_recordWalkCheck = nullptr;
	QPushButton* m_ambientBtn = nullptr;
	QComboBox* m_rateCombo = nullptr;
	QSlider* m_gravitySlider = nullptr;
	QPushButton* m_stopBtn = nullptr;

	TonnetzLatticeWidget* m_lattice = nullptr;
	QLabel* m_nowPlayingLabel = nullptr;

	QComboBox* m_flavorCombo = nullptr;
	QSpinBox* m_octaveSpin = nullptr;
	QComboBox* m_modeCombo = nullptr;
	QLineEdit* m_customArpEdit = nullptr;
	QComboBox* m_barsCombo = nullptr;

	QLineEdit* m_patternPreview = nullptr;
	QPushButton* m_undoBtn = nullptr;
	QPushButton* m_homeBtn = nullptr;
	QPushButton* m_randBtn = nullptr;
	QPushButton* m_clearBtn = nullptr;
	QPushButton* m_copyBtn = nullptr;
	QPushButton* m_applyBtn = nullptr;

	QTimer* m_ambientTimer = nullptr;
	QTimer* m_arpTimer = nullptr;
	std::vector<TonnetzStep> m_walk;
	std::vector<int> m_soundingNotes;
	std::vector<std::vector<int>> m_arpSteps;
	size_t m_arpStepIndex = 0;
	std::array<int, 3> m_prevVoiced{53, 56, 60};
	int m_homeCenter = 56;
	bool m_hasPrevVoiced = false;
	QPointer<InstrumentTrack> m_soundingTrack;
	QPointer<InstrumentTrack> m_bypassedTrack;
	std::vector<size_t> m_bypassedPatternFxIndices;
	uint32_t m_rngState = 0x51A7F329u;
};

} // namespace lmms::gui

#endif // OPENLOOPS_TONNETZ_DIALOG_H
