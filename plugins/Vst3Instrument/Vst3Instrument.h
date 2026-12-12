/*
 * Vst3Instrument.h - Native Linux VST3 instrument plugin for OpenLoops Studio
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

#ifndef OPENLOOPS_VST3_INSTRUMENT_H
#define OPENLOOPS_VST3_INSTRUMENT_H

#include <QString>

#include "Instrument.h"
#include "InstrumentView.h"
#include "Vst3ControlBase.h"

class QPushButton;

namespace lmms
{

namespace gui
{
class Vst3InstrumentView;
}

class Vst3Instrument : public Instrument, public Vst3ControlBase
{
	Q_OBJECT
public:
	Vst3Instrument(
		InstrumentTrack* instrumentTrack,
		Descriptor::SubPluginFeatures::Key* key);
	~Vst3Instrument() override;

	void saveSettings(QDomDocument& doc, QDomElement& that) override;
	void loadSettings(const QDomElement& that) override;
	QString nodeName() const override { return "vst3instrument"; }

	bool handleMidiEvent(
		const MidiEvent& event,
		const TimePos& time = TimePos(),
		f_cnt_t offset = 0) override;
	void play(SampleFrame* buf) override;

	f_cnt_t latencySamples() const override
	{
		const auto* inst = vst3Instance();
		return inst ? static_cast<f_cnt_t>(inst->latencySamples()) : 0;
	}

	gui::PluginView* instantiateView(QWidget* parent) override;

private slots:
	void onSampleRateChanged();

private:
	friend class gui::Vst3InstrumentView;
};

namespace gui
{

class Vst3InstrumentView : public InstrumentView
{
	Q_OBJECT
public:
	Vst3InstrumentView(Vst3Instrument* instrument, QWidget* parent);
	~Vst3InstrumentView() override;

	bool isResizable() const override { return true; }

private slots:
	void automateLastTweaked();

private:
	Vst3Instrument* activeInstrument() const;

	std::shared_ptr<const std::atomic<bool>> m_controlAlive;
	QPushButton* m_automateBtn = nullptr;
};

} // namespace gui

} // namespace lmms

#endif // OPENLOOPS_VST3_INSTRUMENT_H
