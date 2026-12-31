/*
 * ChromaticTunerDialog.h - Always-accessible global Chromatic Tuner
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

#ifndef LMMS_GUI_CHROMATIC_TUNER_DIALOG_H
#define LMMS_GUI_CHROMATIC_TUNER_DIALOG_H

#include "LoopDeck.h"
#include "lmms_export.h"

#include <QDialog>
#include <QString>

class QComboBox;
class QLabel;
class QPushButton;
class QTimer;

namespace lmms::gui
{

class ChromaticMeterWidget;

/**
 * Compact global Chromatic Tuner accessible directly from the main toolbar,
 * Tools menu, View menu, and Command Palette (Ctrl+Shift+U).
 *
 * - Reads live audio input from AudioRecorder's rolling input ring buffer
 *   using LoopDeckEngine::detectPitch() (~15 Hz off-RT, 0% idle CPU when closed).
 * - Automatically enables rolling input capture while open (restoring prior
 *   state on close if Flow Ribbon / Loop Deck don't need it).
 * - Supports A4 reference calibration (432 / 440 / 442 / 444 Hz) and optional
 *   Always-on-Top pinning.
 */
class LMMS_EXPORT ChromaticTunerDialog : public QDialog
{
	Q_OBJECT
public:
	explicit ChromaticTunerDialog(QWidget* parent = nullptr);
	~ChromaticTunerDialog() override;

	double referenceHz() const noexcept { return m_refHz; }
	void setReferenceHz(double hz);

	void applyPitchReading(const TunerReading& reading, float inputPeak = 0.0f);
	QString lastDisplayedNote() const { return m_lastNote; }
	double lastDisplayedCents() const noexcept { return m_lastCents; }

public slots:
	void pollTuner();

protected:
	void showEvent(QShowEvent* event) override;
	void hideEvent(QHideEvent* event) override;

private:
	void ensureInputCapture(bool active);

	double m_refHz = 440.0;
	bool m_enabledRetroForTuner = false;
	QString m_lastNote;
	double m_lastCents = 0.0;

	QTimer* m_pollTimer = nullptr;
	QComboBox* m_refCombo = nullptr;
	QPushButton* m_pinBtn = nullptr;
	ChromaticMeterWidget* m_meter = nullptr;
	QLabel* m_statusLabel = nullptr;
};

} // namespace lmms::gui

#endif // LMMS_GUI_CHROMATIC_TUNER_DIALOG_H
