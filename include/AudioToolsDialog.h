/*
 * AudioToolsDialog.h - Live Audio Recorder & Waveform Clip Editor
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

#ifndef OPENLOOPS_AUDIO_TOOLS_DIALOG_H
#define OPENLOOPS_AUDIO_TOOLS_DIALOG_H

#include <QDialog>
#include <QElapsedTimer>
#include <QPointer>
#include <QTimer>

#include <atomic>
#include <cstddef>
#include <memory>
#include <vector>

#include "AudioTools.h"
#include "LmmsTypes.h"

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QMenu;
class QPushButton;
class QSlider;
class QToolButton;

namespace lmms
{

class SampleBuffer;
class SampleClip;
class SamplePlayHandle;
class SampleTrack;

namespace gui
{

class StereoInputMeterWidget;
class AudioWaveformEditorWidget;

class AudioToolsDialog : public QDialog
{
	Q_OBJECT
public:
	static constexpr int kMaxUndoSteps = 100;
	static constexpr int kMinUndoSteps = 5;
	static constexpr size_t kMaxUndoBytes = 512ULL * 1024ULL * 1024ULL;

	explicit AudioToolsDialog(QWidget* parent = nullptr);
	~AudioToolsDialog() override;

	//! Attach a Song Editor SampleClip to edit (or nullptr for standalone recorder/scratch editor).
	void setTargetClip(SampleClip* clip);
	SampleClip* targetClip() const;

	//! Pre-select a specific SampleTrack in the Target Track dropdown.
	void selectAudioTrack(SampleTrack* track);

	//! Refresh armed track dropdown and current clip display.
	void refreshState();

	bool canUndo() const;
	bool canRedo() const;
	int undoStepCount() const;
	int redoStepCount() const;
	void undoEdit();
	void redoEdit();

protected:
	void showEvent(QShowEvent* event) override;
	void hideEvent(QHideEvent* event) override;

private slots:
	void onMeterTimer();
	void onNewAudioTrackClicked();
	void onTrackComboChanged(int index);
	void onInputDeviceChanged(int index);
	void onInputModeChanged(int index);
	void onInputGainChanged(double db);
	void onMonitorToggled(bool checked);
	void onRecordToggleClicked();

	void onLoadFileClicked();
	void onSaveWavClicked();
	void onAuditionClicked();
	void onStopAuditionClicked();
	void onInsertToSongClicked();
	void onUndoClicked();
	void onRedoClicked();
	void onExternalClipSampleChanged();

	void onClipPropertyChanged();
	void onResetPropertiesClicked();

	// Destructive waveform editing tools
	void onToolNormalize();
	void onToolRemoveDc();
	void onToolCropSelection();
	void onToolTrimSilence();
	void onToolSilenceSelection();
	void onToolFadeInSelection();
	void onToolFadeOutSelection();
	void onToolReverseSelection();
	void onToolInvertPhase();
	void onToolSwapStereo();
	void onToolMonoSum();
	void onToolAnalyze();

private:
	struct UndoSnapshot
	{
		std::shared_ptr<const SampleBuffer> buffer;
		QString label;
		size_t approxBytes = 0;
	};

	void buildUi();
	void refreshTrackList();
	void refreshInputDevices();
	void syncControlsFromClip();
	void applyBufferEdit(std::shared_ptr<const SampleBuffer> newBuf, const QString& actionLabel = {});
	void resetHistoryWithBuffer(std::shared_ptr<const SampleBuffer> buf, const QString& label);
	void pushHistorySnapshot(std::shared_ptr<const SampleBuffer> buf, const QString& label);
	void jumpToHistoryIndex(int targetIndex);
	void updateUndoRedoUi();
	void resetAuditionUi();
	size_t totalHistoryBytes() const;
	std::shared_ptr<const SampleBuffer> activeBuffer() const;
	std::pair<f_cnt_t, f_cnt_t> effectiveSelectionFrames() const;
	void updateAnalysisLabel();
	SampleTrack* selectedAudioTrack() const;

	QPointer<SampleClip> m_targetClip;
	QPointer<SampleTrack> m_preferredTrack;
	std::shared_ptr<const SampleBuffer> m_standaloneBuffer;
	SamplePlayHandle* m_previewHandle = nullptr;
	std::shared_ptr<std::atomic<bool>> m_previewAlive;
	bool m_updatingControls = false;
	bool m_applyingInternalEdit = false;

	// Audition playhead state
	QElapsedTimer m_auditionClock;
	bool m_auditionActive = false;
	f_cnt_t m_auditionStartFrame = 0;
	f_cnt_t m_auditionEndFrame = 0;
	double m_auditionSampleRate = 44100.0;
	double m_auditionSpeedRatio = 1.0;

	// 100-step waveform Undo / Redo history
	std::vector<UndoSnapshot> m_history;
	int m_historyIndex = -1;

	// Live Recorder section
	QComboBox* m_trackCombo = nullptr;
	QPushButton* m_newTrackBtn = nullptr;
	QComboBox* m_inputDeviceCombo = nullptr;
	QPushButton* m_refreshDevicesBtn = nullptr;
	QComboBox* m_inputModeCombo = nullptr;
	QDoubleSpinBox* m_inputGainSpin = nullptr;
	QComboBox* m_countInCombo = nullptr;
	QCheckBox* m_autoThreshCheck = nullptr;
	QDoubleSpinBox* m_autoThreshSpin = nullptr;
	QCheckBox* m_latencyCompCheck = nullptr;
	QDoubleSpinBox* m_latencyOffsetSpin = nullptr;
	QCheckBox* m_loopAutoTakesCheck = nullptr;
	QCheckBox* m_punchInOutCheck = nullptr;
	QPushButton* m_dumpRetroBtn = nullptr;
	QCheckBox* m_monitorCheck = nullptr;
	QPushButton* m_recordBtn = nullptr;
	QPushButton* m_splitTakeBtn = nullptr;
	QLabel* m_recordTimeLabel = nullptr;
	QLabel* m_captureStatusLabel = nullptr;
	StereoInputMeterWidget* m_inputMeter = nullptr;

	// Waveform Editor
	QPushButton* m_auditionBtn = nullptr;
	QPushButton* m_stopAudBtn = nullptr;
	QToolButton* m_undoBtn = nullptr;
	QToolButton* m_redoBtn = nullptr;
	QMenu* m_undoMenu = nullptr;
	QMenu* m_redoMenu = nullptr;
	AudioWaveformEditorWidget* m_waveformWidget = nullptr;
	QCheckBox* m_zeroCrossCheck = nullptr;
	QLabel* m_selectionLabel = nullptr;
	QLabel* m_analysisLabel = nullptr;

	// Non-destructive clip controls
	QDoubleSpinBox* m_clipGainSpin = nullptr;
	QDoubleSpinBox* m_clipPitchSpin = nullptr;
	QDoubleSpinBox* m_fadeInSpin = nullptr;
	QDoubleSpinBox* m_fadeOutSpin = nullptr;
	QComboBox* m_fadeCurveCombo = nullptr;
	QComboBox* m_declickCombo = nullptr;
	QCheckBox* m_reverseCheck = nullptr;
	QCheckBox* m_phaseCheck = nullptr;
	QCheckBox* m_swapCheck = nullptr;
	QCheckBox* m_monoCheck = nullptr;

	QTimer m_meterTimer;
};

} // namespace gui
} // namespace lmms

#endif // OPENLOOPS_AUDIO_TOOLS_DIALOG_H
