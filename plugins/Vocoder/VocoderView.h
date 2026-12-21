/*
 * VocoderView.h - Modern Qt 6 Studio UI for 32-Band Vocoder plugin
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

#ifndef OPENLOOPS_VOCODER_VIEW_H
#define OPENLOOPS_VOCODER_VIEW_H

#include <QPointer>
#include <QTimer>

#include "EffectControlDialog.h"
#include "VocoderControls.h"

class QComboBox;
class QLabel;
class QPushButton;
class QWidget;

namespace lmms
{
namespace gui
{

class Knob;

class VocoderSpectrumWidget : public QWidget
{
	Q_OBJECT
public:
	explicit VocoderSpectrumWidget(VocoderControls* controls, QWidget* parent = nullptr);

protected:
	void paintEvent(QPaintEvent* event) override;
	void mousePressEvent(QMouseEvent* event) override;
	void mouseMoveEvent(QMouseEvent* event) override;
	void mouseReleaseEvent(QMouseEvent* event) override;
	void leaveEvent(QEvent* event) override;

private:
	void paintEqAt(const QPointF& pos, bool resetToZero);
	int bandAtX(double x, int bands) const;

	QPointer<VocoderControls> m_controls;
	bool m_draggingLeft = false;
	bool m_draggingRight = false;
	int m_lastBand = -1;
	float m_lastDb = 0.0f;
	int m_hoverBand = -1;
};

class VocoderView : public EffectControlDialog
{
	Q_OBJECT
public:
	explicit VocoderView(VocoderControls* controls);
	~VocoderView() override;

protected:
	void showEvent(QShowEvent* ev) override;
	void hideEvent(QHideEvent* ev) override;

private slots:
	void syncFromModels();
	void updateTelemetry();

private:
	QPointer<VocoderControls> m_controls;
	QComboBox* m_presetCombo = nullptr;
	QComboBox* m_routingCombo = nullptr;
	QComboBox* m_bandsCombo = nullptr;
	QPushButton* m_freezeBtn = nullptr;
	QLabel* m_statusPill = nullptr;
	QLabel* m_sibMeterLabel = nullptr;

	VocoderSpectrumWidget* m_spectrum = nullptr;

	// Internal carrier controls
	QWidget* m_carrierControlsBox = nullptr;
	QComboBox* m_waveCombo = nullptr;
	QComboBox* m_pitchModeCombo = nullptr;
	QComboBox* m_keyCombo = nullptr;
	QComboBox* m_chordCombo = nullptr;
	QComboBox* m_scaleCombo = nullptr;
	Knob* m_detuneKnob = nullptr;

	QTimer m_timer;
	int m_lastPillStyle = -1;
	int m_lastSibPct = -1;
	QString m_lastPillText;
	bool m_spectrumIdle = false;
};

} // namespace gui
} // namespace lmms

#endif // OPENLOOPS_VOCODER_VIEW_H
