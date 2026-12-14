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
#include <cmath>
#include <cstddef>
#include <memory>
#include <vector>

#include "AudioTools.h"
#include "LmmsTypes.h"
#include "RealtimeStretcher.h"
#include "lmms_export.h"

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

class LoopDeckEngine;
class ProjectJournal;
class SampleBuffer;
class SampleClip;
class SamplePlayHandle;
class SampleTrack;

namespace gui
{

class StereoInputMeterWidget;
class AudioWaveformEditorWidget;

class LMMS_EXPORT AudioToolsDialog : public QDialog
{
	Q_OBJECT
public:
	static constexpr int kMaxUndoSteps = 100;

	explicit AudioToolsDialog(QWidget* parent = nullptr);
	~AudioToolsDialog() override;

	//! Attach a Song Editor SampleClip to edit (or nullptr for standalone recorder/scratch editor).
	void setTargetClip(SampleClip* clip);
	SampleClip* targetClip() const;

	//! Attach a Loop Deck audio layer to edit in place (edits & Undo/Redo write straight back into the live loop).
	void setTargetLoopLayer(LoopDeckEngine* engine, uint32_t loopId, uint32_t layerId);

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
	void onTargetClipDestroyed();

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
	struct ClipPropsSnapshot
	{
		float gainDb = 0.0f;
		float pitchSemitones = 0.0f;
		float fadeInMs = 0.0f;
		float fadeOutMs = 0.0f;
		FadeCurve fadeCurve = FadeCurve::Smooth;
		DeclickMode declickMode = DeclickMode::None;
		bool reversed = false;
		bool invertPhase = false;
		bool swapStereo = false;
		bool monoSum = false;
		WarpMode warpMode = WarpMode::Off;
		float sourceBpm = 120.0f;
		std::vector<WarpMarker> warpMarkers;

		bool operator==(const ClipPropsSnapshot& o) const noexcept
		{
			return std::abs(gainDb - o.gainDb) < 1e-4f
				&& std::abs(pitchSemitones - o.pitchSemitones) < 1e-4f
				&& std::abs(fadeInMs - o.fadeInMs) < 1e-3f
				&& std::abs(fadeOutMs - o.fadeOutMs) < 1e-3f
				&& fadeCurve == o.fadeCurve
				&& declickMode == o.declickMode
				&& reversed == o.reversed
				&& invertPhase == o.invertPhase
				&& swapStereo == o.swapStereo
				&& monoSum == o.monoSum
				&& warpMode == o.warpMode
				&& std::abs(sourceBpm - o.sourceBpm) < 1e-3f
				&& warpMarkers == o.warpMarkers;
		}
		bool operator!=(const ClipPropsSnapshot& o) const noexcept { return !(*this == o); }
	};

	static ClipPropsSnapshot captureClipProps(SampleClip* clip);
	static void applyClipProps(SampleClip* clip, const ClipPropsSnapshot& props);

	void buildUi();
	void refreshTrackList();
	void refreshInputDevices();
	void syncControlsFromClip();
	void applyBufferEdit(std::shared_ptr<const SampleBuffer> newBuf, const QString& actionLabel = {});
	void updateUndoRedoUi();
	void resetAuditionUi();
	std::shared_ptr<const SampleBuffer> activeBuffer() const;
	std::pair<f_cnt_t, f_cnt_t> effectiveSelectionFrames() const;
	void updateAnalysisLabel();
	SampleTrack* selectedAudioTrack() const;

	QPointer<ProjectJournal> m_journal;
	QPointer<SampleClip> m_targetClip;
	QPointer<SampleTrack> m_preferredTrack;
	QPointer<LoopDeckEngine> m_loopDeckEngine;
	uint32_t m_loopDeckLoopId = 0;
	uint32_t m_loopDeckLayerId = 0;
	QString m_loopLayerLabel;
	std::shared_ptr<const SampleBuffer> m_standaloneBuffer;
	ClipPropsSnapshot m_lastClipProps;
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

	// Real-time Elastic / Warp controls
	QPushButton* m_warpToggleBtn = nullptr;
	QComboBox* m_warpModeCombo = nullptr;
	QDoubleSpinBox* m_sourceBpmSpin = nullptr;
	QPushButton* m_detectBpmBtn = nullptr;
	QPushButton* m_halfBpmBtn = nullptr;
	QPushButton* m_doubleBpmBtn = nullptr;
	QPushButton* m_autoWarpMarkersBtn = nullptr;
	QPushButton* m_clearWarpMarkersBtn = nullptr;
	QLabel* m_warpInfoLabel = nullptr;

	QTimer m_meterTimer;
};

} // namespace gui
} // namespace lmms

#endif // OPENLOOPS_AUDIO_TOOLS_DIALOG_H
