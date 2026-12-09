/*
 * ClapHostTest.cpp - End-to-end tests for OpenLoops native CLAP plugin host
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

#include <cmath>
#include <vector>

#include <QCoreApplication>
#include <QDir>
#include <QtTest>

#include "ClapManager.h"
#include "ClapPluginInstance.h"

using namespace lmms;

class ClapHostTest : public QObject
{
	Q_OBJECT

private:
	QString testClapDir() const
	{
		return QCoreApplication::applicationDirPath() + "/clap_test_plugins";
	}

private slots:
	void discoverAndClassifyPlugins()
	{
		ClapManager mgr;
		mgr.clear();
		mgr.scanDirectory(testClapDir());

		const auto* synth = mgr.getPluginInfo("org.openloops.test.sine_synth");
		const auto* fx = mgr.getPluginInfo("org.openloops.test.gain_fx");

		QVERIFY(synth != nullptr);
		QVERIFY(fx != nullptr);
		QCOMPARE(QString::fromStdString(synth->name), QString("OpenLoops Test Sine Synth"));
		QCOMPARE(QString::fromStdString(fx->name), QString("OpenLoops Test Gain FX"));
		QVERIFY(synth->isInstrument());
		QVERIFY(fx->isEffect());
	}

	void synthNoteRenderingAndParamAutomation()
	{
		ClapManager mgr;
		mgr.clear();
		mgr.scanDirectory(testClapDir());

		auto synth = mgr.createInstance("org.openloops.test.sine_synth");
		QVERIFY(synth != nullptr);
		QVERIFY(synth->isValid());
		QCOMPARE(synth->latencySamples(), 64u);

		QVERIFY(synth->activate(48000.0, 1, 256));
		QVERIFY(synth->startProcessing());

		// Query parameters
		const auto params = synth->queryParams();
		QCOMPARE(params.size(), size_t{2});
		QCOMPARE(QString::fromStdString(params[0].name), QString("Gain"));
		QCOMPARE(QString::fromStdString(params[1].name), QString("Detune"));

		// Trigger A4 (MIDI note 69) at full velocity
		synth->pushNoteOn(0, 69, 1.0);

		std::vector<SampleFrame> out(256);
		synth->process(nullptr, out.data(), 256);

		float peakFull = 0.0f;
		for (const auto& frame : out)
		{
			peakFull = std::max(peakFull, std::fabs(frame[0]));
			QCOMPARE(frame[0], frame[1]);
		}
		// Default gain is 0.5 -> peak should be ~0.5
		QVERIFY2(peakFull > 0.45f && peakFull <= 0.501f, qPrintable(QString("peakFull=%1").arg(peakFull)));

		// Automate Gain to 0.25 and verify amplitude halves
		synth->setParamValue(params[0].id, 0.25);
		synth->process(nullptr, out.data(), 256);

		float peakQuarter = 0.0f;
		for (const auto& frame : out)
		{
			peakQuarter = std::max(peakQuarter, std::fabs(frame[0]));
		}
		QVERIFY2(peakQuarter > 0.20f && peakQuarter <= 0.251f, qPrintable(QString("peakQuarter=%1").arg(peakQuarter)));

		// NoteOff silences output
		synth->pushNoteOff(0, 69);
		synth->process(nullptr, out.data(), 256);
		for (const auto& frame : out)
		{
			QCOMPARE(frame[0], 0.0f);
			QCOMPARE(frame[1], 0.0f);
		}
	}

	void effectProcessingAndStateRoundTrip()
	{
		ClapManager mgr;
		mgr.clear();
		mgr.scanDirectory(testClapDir());

		auto fx = mgr.createInstance("org.openloops.test.gain_fx");
		QVERIFY(fx != nullptr);
		QVERIFY(fx->supportsState());
		QCOMPARE(fx->latencySamples(), 32u);

		QVERIFY(fx->activate(48000.0, 1, 128));
		QVERIFY(fx->startProcessing());

		const auto params = fx->queryParams();
		QCOMPARE(params.size(), size_t{1});

		// Set gain = 2.0x and process stereo test signal
		fx->setParamValue(params[0].id, 2.0);
		std::vector<SampleFrame> in(128);
		std::vector<SampleFrame> out(128);
		for (size_t i = 0; i < 128; ++i)
		{
			in[i][0] = 0.25f;
			in[i][1] = -0.30f;
		}

		fx->process(in.data(), out.data(), 128);
		for (size_t i = 0; i < 128; ++i)
		{
			QVERIFY(std::fabs(out[i][0] - 0.50f) < 1e-5f);
			QVERIFY(std::fabs(out[i][1] + 0.60f) < 1e-5f);
		}

		// Save state at 2.0x, change to 0.5x, reload state, verify restored to 2.0x
		const auto savedState = fx->saveState();
		QVERIFY(!savedState.empty());

		fx->setParamValue(params[0].id, 0.5);
		fx->process(in.data(), out.data(), 128);
		double val = 0.0;
		QVERIFY(fx->getParamValue(params[0].id, val));
		QVERIFY(std::fabs(val - 0.5) < 1e-6);

		QVERIFY(fx->loadState(savedState));
		QVERIFY(fx->getParamValue(params[0].id, val));
		QVERIFY(std::fabs(val - 2.0) < 1e-6);
	}
};

QTEST_GUILESS_MAIN(ClapHostTest)
#include "ClapHostTest.moc"
