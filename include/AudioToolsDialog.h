/*
 * AudioToolsDialog.h - Live Audio Recorder & Mini-Edison Waveform Clip Editor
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
#include <QPointer>
#include <QTimer>

#include <atomic>
#include <memory>
#include <vector>

#include "AudioTools.h"
#include "LmmsTypes.h"

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QPushButton;
class QSlider;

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
	explicit AudioToolsDialog(QWidget* parent = nullptr);
	~AudioToolsDialog() override;

	//! Attach a Song Editor SampleClip to edit (or nullptr for standalone recorder/scratch editor).
	void setTargetClip(SampleClip* clip);
	SampleClip* targetClip() const;

	//! Refresh armed track dropdown and current clip display.
	void refreshState();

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

	void onClipPropertyChanged();
	void onResetPropertiesClicked();

	// Destructive Mini-Edison tools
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
	void buildUi();
	void refreshTrackList();
	void refreshInputDevices();
	void syncControlsFromClip();
	void applyBufferEdit(std::shared_ptr<const SampleBuffer> newBuf);
	std::shared_ptr<const SampleBuffer> activeBuffer() const;
	std::pair<f_cnt_t, f_cnt_t> effectiveSelectionFrames() const;
	void updateAnalysisLabel();
	SampleTrack* selectedAudioTrack() const;

	QPointer<SampleClip> m_targetClip;
	std::shared_ptr<const SampleBuffer> m_standaloneBuffer;
	SamplePlayHandle* m_previewHandle = nullptr;
	std::shared_ptr<std::atomic<bool>> m_previewAlive;
	bool m_updatingControls = false;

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
