/*
 * ClapInstrument.h - Native CLAP instrument plugin for OpenLoops Studio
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

#ifndef OPENLOOPS_CLAP_INSTRUMENT_H
#define OPENLOOPS_CLAP_INSTRUMENT_H

#include <QDialog>
#include <QPointer>
#include <QString>

#include "ClapControlBase.h"
#include "Instrument.h"
#include "InstrumentView.h"

class QPushButton;
class QShowEvent;

namespace lmms
{

namespace gui
{
class ClapInstrumentView;
}

class ClapInstrument : public Instrument, public ClapControlBase
{
	Q_OBJECT
public:
	ClapInstrument(
		InstrumentTrack* instrumentTrack,
		Descriptor::SubPluginFeatures::Key* key);
	~ClapInstrument() override;

	void saveSettings(QDomDocument& doc, QDomElement& that) override;
	void loadSettings(const QDomElement& that) override;
	QString nodeName() const override { return "clapinstrument"; }

	bool handleMidiEvent(
		const MidiEvent& event,
		const TimePos& time = TimePos(),
		f_cnt_t offset = 0) override;
	void play(SampleFrame* buf) override;

	f_cnt_t latencySamples() const override
	{
		const auto* inst = clapInstance();
		return inst ? static_cast<f_cnt_t>(inst->latencySamples()) : 0;
	}

	gui::PluginView* instantiateView(QWidget* parent) override;

private slots:
	void onSampleRateChanged();

private:
	friend class gui::ClapInstrumentView;
};

namespace gui
{

class ClapInstrumentView : public InstrumentView
{
	Q_OBJECT
public:
	ClapInstrumentView(ClapInstrument* instrument, QWidget* parent);
	~ClapInstrumentView() override;

	bool isResizable() const override { return true; }

protected:
	void showEvent(QShowEvent* event) override;

private slots:
	void toggleNativeGui(bool checked);
	void automateLastTweaked();

private:
	ClapInstrument* activeInstrument() const;

	std::shared_ptr<const std::atomic<bool>> m_controlAlive;
	QPushButton* m_uiBtn = nullptr;
	QPushButton* m_automateBtn = nullptr;
	QWidget* m_embedHost = nullptr;
	QWidget* m_paramsScroll = nullptr;
	QPointer<QDialog> m_guiWindow;
	bool m_autoOpenedGui = false;
};

} // namespace gui

} // namespace lmms

#endif // OPENLOOPS_CLAP_INSTRUMENT_H
