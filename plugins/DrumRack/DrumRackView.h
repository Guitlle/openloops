/*
 * DrumRackView.h - 8-bank paginated 4x4 MPC-style pad sampler UI for DrumRack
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

#ifndef LMMS_GUI_DRUMRACK_VIEW_H
#define LMMS_GUI_DRUMRACK_VIEW_H

#include "DrumRack.h"
#include "InstrumentView.h"

#include <QColor>
#include <QTimer>
#include <array>
#include <vector>

class QComboBox;
class QLabel;
class QLineEdit;
class QMimeData;
class QPushButton;
class QSpinBox;

namespace lmms::gui
{

class Knob;
class LedCheckBox;

class PadWaveformWidget : public QWidget
{
	Q_OBJECT
public:
	explicit PadWaveformWidget(QWidget* parent = nullptr);

	void setWaveformData(
		const SampleBuffer* buffer,
		float startNorm,
		float endNorm,
		bool reversed,
		QColor accent);

signals:
	void rangeChanged(float startNorm, float endNorm);

protected:
	void paintEvent(QPaintEvent* event) override;
	void mousePressEvent(QMouseEvent* event) override;
	void mouseMoveEvent(QMouseEvent* event) override;
	void mouseReleaseEvent(QMouseEvent* event) override;

private:
	void rebuildPeaks(const SampleBuffer* buffer);
	float posToNorm(qreal x) const;

	const SampleBuffer* m_cachedBuffer = nullptr;
	std::vector<float> m_peaks; // peak amplitude per bin [0..1]
	float m_startNorm = 0.0f;
	float m_endNorm = 1.0f;
	bool m_reversed = false;
	QColor m_accent{56, 189, 248};
	int m_dragHandle = 0; // 0=none, 1=start, 2=end
};

class DrumPadWidget : public QWidget
{
	Q_OBJECT
public:
	DrumPadWidget(int padIndex, QColor accent, QWidget* parent = nullptr);

	void setPadIndex(int padIndex, QColor accent);
	void setSelected(bool selected);
	void setActivity(float activity);
	void setPadInfo(
		const QString& label,
		const QString& noteText,
		const QString& mnemonic,
		bool hasSample,
		int chokeGroup,
		bool muted);

	QSize sizeHint() const override { return QSize(78, 78); }

signals:
	void padTriggered(int padIndex, float velocity);
	void padSelected(int padIndex);
	void padLoadRequested(int padIndex);
	void padContextMenuRequested(int padIndex, const QPoint& globalPos);
	void fileDropped(int padIndex, const QString& filePath);

protected:
	void paintEvent(QPaintEvent* event) override;
	void mousePressEvent(QMouseEvent* event) override;
	void mouseDoubleClickEvent(QMouseEvent* event) override;
	void dragEnterEvent(QDragEnterEvent* event) override;
	void dragLeaveEvent(QDragLeaveEvent* event) override;
	void dropEvent(QDropEvent* event) override;

private:
	static QString extractFilePath(const QMimeData* mime);

	int m_padIndex = 0;
	QColor m_accent;
	bool m_selected = false;
	bool m_dragHover = false;
	bool m_hasSample = false;
	bool m_muted = false;
	int m_chokeGroup = 0;
	float m_activity = 0.0f;
	QString m_label;
	QString m_noteText;
	QString m_mnemonic;
};

class DrumRackView : public InstrumentView
{
	Q_OBJECT
public:
	DrumRackView(Instrument* instrument, QWidget* parent);
	~DrumRackView() override = default;

	QSize sizeHint() const override { return QSize(602, 488); }
	QSize minimumSizeHint() const override { return sizeHint(); }

protected:
	void modelChanged() override;

private slots:
	void selectBank(int bankIndex);
	void selectPad(int padIndex);
	void onPadTriggered(int padIndex, float velocity);
	void onPadContextMenu(int padIndex, const QPoint& globalPos);
	void onLoadSampleClicked();
	void onLoadSampleForPad(int padIndex);
	void onClearSampleClicked();
	void onFileDroppedOnPad(int padIndex, const QString& filePath);
	void onKitSelected(int kitIndex);
	void onLoadBankLibraryClicked();
	void onSliceLoopFileRequested(bool transientMode);
	void onWaveformRangeChanged(float startNorm, float endNorm);
	void onReverseToggled(bool checked);
	void onGateToggled(bool checked);
	void onChokeComboChanged(int index);
	void onFxChannelChanged(int value);
	void onBaseNoteChanged(int value);
	void onMnemonicEdited(const QString& text);
	void onMnemonicCommit();
	void onGroovesClicked();
	void refreshAllPads();
	void refreshBankButtons();
	void refreshSinglePad(int padIndex);
	void refreshInspector();
	void updateMeters();

private:
	DrumRackInstrument* drumModel();
	const DrumRackInstrument* drumModel() const;
	static QColor padAccentColor(int padIndex);
	void clearMnemonicError();

	std::array<DrumPadWidget*, DrumRackInstrument::kPadsPerBank> m_padWidgets{};
	std::array<QPushButton*, DrumRackInstrument::kNumBanks> m_bankButtons{};
	QPushButton* m_loadBankBtn = nullptr;
	QComboBox* m_kitCombo = nullptr;
	QSpinBox* m_baseNoteSpin = nullptr;
	Knob* m_masterGainKnob = nullptr;

	// Inspector controls (bound dynamically to selected pad)
	QLabel* m_padTitleLabel = nullptr;
	QLabel* m_sampleFileLabel = nullptr;
	QPushButton* m_loadBtn = nullptr;
	QPushButton* m_clearBtn = nullptr;
	QPushButton* m_auditionBtn = nullptr;
	PadWaveformWidget* m_waveformWidget = nullptr;
	QPushButton* m_revBtn = nullptr;
	QPushButton* m_gateBtn = nullptr;
	QLineEdit* m_mnemonicEdit = nullptr;
	QLabel* m_mnemonicErrorLabel = nullptr;
	Knob* m_volKnob = nullptr;
	Knob* m_panKnob = nullptr;
	Knob* m_pitchKnob = nullptr;
	Knob* m_attackKnob = nullptr;
	Knob* m_decayKnob = nullptr;
	Knob* m_filterKnob = nullptr;
	QComboBox* m_chokeCombo = nullptr;
	QSpinBox* m_fxChannelSpin = nullptr;
	LedCheckBox* m_muteCheck = nullptr;

	QTimer m_meterTimer;
	int m_currentBank = 0;
	int m_selectedPad = 0;
	int m_copiedPad = -1;
	bool m_updatingUi = false;
};

} // namespace lmms::gui

#endif // LMMS_GUI_DRUMRACK_VIEW_H
