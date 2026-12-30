/*
 * SessionTelemetryWidget.h - Compact live Transport, Master Peak/Clip, DAG PDC & Recording status bar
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

#ifndef LMMS_GUI_SESSION_TELEMETRY_WIDGET_H
#define LMMS_GUI_SESSION_TELEMETRY_WIDGET_H

#include "lmms_export.h"

#include <QFrame>
#include <QString>

class QPushButton;

namespace lmms::gui
{

class LMMS_EXPORT SessionTelemetryWidget : public QFrame
{
	Q_OBJECT
public:
	enum class TimeFormat
	{
		BarsBeatsTicks,
		MinutesSeconds
	};

	explicit SessionTelemetryWidget(QWidget* parent = nullptr);
	~SessionTelemetryWidget() override = default;

	TimeFormat timeFormat() const { return m_timeFormat; }
	void setTimeFormat(TimeFormat fmt);
	void toggleTimeFormat();

	float heldPeakDb() const { return m_heldPeakDb; }
	bool isClipped() const { return m_clipped; }
	void resetPeakHold();

	QString timeText() const;
	QString peakText() const;
	QString pdcText() const;
	QString recordText() const;
	QString midiText() const;

	//! Pure formatting helpers (also exercised directly by unit tests)
	static QString formatBarsBeatsTicks(int totalTicks, int ticksPerBar, int beatsPerBar);
	static QString formatMinutesSeconds(int totalMs);
	static QString formatPdcBadge(int latencySamples, int sampleRate);

public slots:
	void refreshTelemetry();

signals:
	void pdcClicked();
	void recordClicked();
	void midiSettingsClicked();
	void midiHudToggleRequested();

private:
	void updatePeakButton(float linearPeak);
	void updatePdcButton();
	void updateRecordButton();
	void updateMidiButton();
	void openMidiQuickMenu();

	QPushButton* m_timeBtn = nullptr;
	QPushButton* m_peakBtn = nullptr;
	QPushButton* m_pdcBtn = nullptr;
	QPushButton* m_recBtn = nullptr;
	QPushButton* m_midiBtn = nullptr;

	TimeFormat m_timeFormat = TimeFormat::BarsBeatsTicks;
	float m_heldPeakLin = 0.0f;
	float m_heldPeakDb = -96.0f;
	bool m_clipped = false;
	int m_lastPdcSamples = -1;
	int m_lastPdcSampleRate = -1;
	int m_lastPeakBand = -1;
	int m_lastRecState = -1;
	int m_lastMidiState = -1;
};

} // namespace lmms::gui

#endif // LMMS_GUI_SESSION_TELEMETRY_WIDGET_H
