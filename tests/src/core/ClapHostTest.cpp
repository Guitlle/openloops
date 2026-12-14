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

#include <atomic>
#include <cmath>
#include <thread>
#include <vector>

#include <QCoreApplication>
#include <QDir>
#include <QDomDocument>
#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

#include "ClapControlBase.h"
#include "ClapManager.h"
#include "ClapPluginInstance.h"
#include "ClapPresetBar.h"
#include "ConfigManager.h"
#include "Engine.h"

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
		// Per CLAP spec, latency is not queried before activate()
		QCOMPARE(synth->latencySamples(), 0u);

		QVERIFY(synth->activate(48000.0, 1, 256));
		QCOMPARE(synth->latencySamples(), 64u);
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
		QCOMPARE(fx->latencySamples(), 0u);

		QVERIFY(fx->activate(48000.0, 1, 128));
		QCOMPARE(fx->latencySamples(), 32u);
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

	void sidechainDuckerMultiBus()
	{
		ClapManager mgr;
		mgr.clear();
		mgr.scanDirectory(testClapDir());

		auto sc = mgr.createInstance("org.openloops.test.sidechain_ducker");
		QVERIFY(sc != nullptr);
		QCOMPARE(sc->audioInputPortCount(), 2u);
		QCOMPARE(sc->audioOutputPortCount(), 1u);
		QVERIFY(sc->hasSidechainInput());

		QVERIFY(sc->activate(48000.0, 1, 64));
		QVERIFY(sc->startProcessing());

		std::vector<SampleFrame> mainIn(64, SampleFrame{0.8f, -0.8f});
		std::vector<SampleFrame> scIn(64, SampleFrame{0.0f, 0.0f});
		std::vector<SampleFrame> out(64, SampleFrame{0.0f, 0.0f});

		// Sample 0..19: sc=0.0 -> gain=1.0; Sample 20..39: sc=0.5 -> gain=0.5; Sample 40..63: sc=1.0 -> gain=0.0
		for (size_t i = 20; i < 40; ++i) { scIn[i] = SampleFrame{0.5f, 0.5f}; }
		for (size_t i = 40; i < 64; ++i) { scIn[i] = SampleFrame{1.0f, 0.0f}; }

		sc->process(mainIn.data(), out.data(), 64, {}, scIn.data());

		for (size_t i = 0; i < 20; ++i)
		{
			QVERIFY(std::fabs(out[i][0] - 0.8f) < 1e-5f);
			QVERIFY(std::fabs(out[i][1] + 0.8f) < 1e-5f);
		}
		for (size_t i = 20; i < 40; ++i)
		{
			QVERIFY(std::fabs(out[i][0] - 0.4f) < 1e-5f);
			QVERIFY(std::fabs(out[i][1] + 0.4f) < 1e-5f);
		}
		for (size_t i = 40; i < 64; ++i)
		{
			QVERIFY(std::fabs(out[i][0]) < 1e-5f);
			QVERIFY(std::fabs(out[i][1]) < 1e-5f);
		}
	}

	void lockFreeConcurrentEventStress()
	{
		ClapManager mgr;
		mgr.clear();
		mgr.scanDirectory(testClapDir());

		auto fx = mgr.createInstance("org.openloops.test.gain_fx");
		QVERIFY(fx != nullptr);
		QVERIFY(fx->activate(48000.0, 1, 64));
		QVERIFY(fx->startProcessing());

		const auto params = fx->queryParams();
		QCOMPARE(params.size(), size_t{1});
		const clap_id gainId = params[0].id;

		std::atomic<bool> producerDone{false};
		std::thread producer([&]() {
			for (int i = 0; i < 400; ++i)
			{
				const bool isLast = (i == 399);
				const double v = isLast ? 1.75 : (0.5 + 0.001 * i);
				const uint32_t offset = isLast ? 63u : static_cast<uint32_t>(i % 63);
				fx->setParamValue(gainId, v, offset);
			}
			producerDone.store(true, std::memory_order_release);
		});

		std::vector<SampleFrame> in(64, SampleFrame{1.0f, 1.0f});
		std::vector<SampleFrame> out(64, SampleFrame{0.0f, 0.0f});
		while (!producerDone.load(std::memory_order_acquire))
		{
			fx->process(in.data(), out.data(), 64);
		}
		producer.join();

		// Drain any final queued events in one last audio block
		fx->process(in.data(), out.data(), 64);

		double finalGain = 0.0;
		QVERIFY(fx->getParamValue(gainId, finalGain));
		QVERIFY2(std::fabs(finalGain - 1.75) < 1e-5, qPrintable(QString("finalGain=%1").arg(finalGain)));
	}

	void sampleAccurateAutomationAndParamMod()
	{
		ClapManager mgr;
		mgr.clear();
		mgr.scanDirectory(testClapDir());

		auto fx = mgr.createInstance("org.openloops.test.gain_fx");
		QVERIFY(fx != nullptr);
		QVERIFY(fx->activate(48000.0, 1, 64));
		QVERIFY(fx->startProcessing());

		const clap_id gainId = fx->queryParams()[0].id;
		// Queue sample-accurate automation + non-destructive modulation inside one 64-frame block
		fx->setParamValue(gainId, 0.5, 0);
		fx->setParamValue(gainId, 2.0, 32);
		fx->pushParamMod(gainId, 0.5, -1, -1, -1, 48);

		std::vector<SampleFrame> in(64, SampleFrame{1.0f, -1.0f});
		std::vector<SampleFrame> out(64, SampleFrame{0.0f, 0.0f});
		fx->process(in.data(), out.data(), 64);

		for (size_t i = 0; i < 32; ++i)
		{
			QVERIFY(std::fabs(out[i][0] - 0.5f) < 1e-5f);
		}
		for (size_t i = 32; i < 48; ++i)
		{
			QVERIFY(std::fabs(out[i][0] - 2.0f) < 1e-5f);
		}
		for (size_t i = 48; i < 64; ++i)
		{
			QVERIFY(std::fabs(out[i][0] - 2.5f) < 1e-5f);
		}

		// Modulation is non-destructive: base param value remains 2.0
		double baseGain = 0.0;
		QVERIFY(fx->getParamValue(gainId, baseGain));
		QVERIFY(std::fabs(baseGain - 2.0) < 1e-6);
	}

	void polyphonicNoteExpressionPanAndVolume()
	{
		ClapManager mgr;
		mgr.clear();
		mgr.scanDirectory(testClapDir());

		auto synth = mgr.createInstance("org.openloops.test.sine_synth");
		QVERIFY(synth != nullptr);
		QVERIFY(synth->activate(48000.0, 1, 128));
		QVERIFY(synth->startProcessing());

		// Trigger note hard-left via CLAP_NOTE_EXPRESSION_PAN = 0.0
		synth->pushNoteOn(0, 69, 1.0);
		synth->pushNoteExpression(0, 69, CLAP_NOTE_EXPRESSION_PAN, 0.0);

		std::vector<SampleFrame> out(128);
		synth->process(nullptr, out.data(), 128);

		float peakL = 0.0f, peakR = 0.0f;
		for (const auto& f : out)
		{
			peakL = std::max(peakL, std::fabs(f[0]));
			peakR = std::max(peakR, std::fabs(f[1]));
		}
		QVERIFY2(peakL > 0.45f && peakL <= 0.501f, qPrintable(QString("peakL=%1").arg(peakL)));
		QVERIFY2(peakR < 1e-5f, qPrintable(QString("peakR=%1").arg(peakR)));

		// Pan hard-right + halve voice volume via CLAP_NOTE_EXPRESSION_VOLUME = 0.5
		synth->pushNoteExpression(0, 69, CLAP_NOTE_EXPRESSION_PAN, 1.0);
		synth->pushNoteExpression(0, 69, CLAP_NOTE_EXPRESSION_VOLUME, 0.5);
		synth->process(nullptr, out.data(), 128);

		peakL = 0.0f;
		peakR = 0.0f;
		for (const auto& f : out)
		{
			peakL = std::max(peakL, std::fabs(f[0]));
			peakR = std::max(peakR, std::fabs(f[1]));
		}
		QVERIFY2(peakL < 1e-5f, qPrintable(QString("peakL=%1").arg(peakL)));
		QVERIFY2(peakR > 0.20f && peakR <= 0.251f, qPrintable(QString("peakR=%1").arg(peakR)));
	}

	void strictFlushThreadCheckWhenActivated()
	{
		// Regression test for CLAP spec [active ? audio-thread : main-thread] on
		// clap_plugin_params.flush() (mirrors Odin 2 / clap-helpers project load crash).
		ClapManager mgr;
		mgr.clear();
		mgr.scanDirectory(testClapDir());

		auto synth = mgr.createInstance("org.openloops.test.sine_synth");
		QVERIFY(synth != nullptr);
		const auto params = synth->queryParams();
		QVERIFY(!params.empty());

		// 1. Inactive (State::Initialized): main-thread setParamValue() may flush immediately.
		synth->setParamValue(params[0].id, 0.35);
		double val = 0.0;
		QVERIFY(synth->getParamValue(params[0].id, val));
		QVERIFY(std::fabs(val - 0.35) < 1e-6);

		// 2. Activated (State::Activated, before first process()): simulating loadClapSettings()
		//    on the Qt main thread. Must NOT invoke clap_plugin_params.flush() on the main thread
		//    (OpenLoopsTestClap calls std::abort() if violated).
		QVERIFY(synth->activate(48000.0, 1, 128));
		synth->setParamValue(params[0].id, 0.75);
		synth->flushParams();
		synth->processMainThreadCallbacks();

		// Value is queued and delivered cleanly on the first audio-thread process() block.
		std::vector<SampleFrame> out(128);
		synth->process(nullptr, out.data(), 128);
		QVERIFY(synth->getParamValue(params[0].id, val));
		QVERIFY(std::fabs(val - 0.75) < 1e-6);
	}

	void concurrentProcessAndLifecycleRestart()
	{
		// Verify process() on an audio thread never races with activate()/deactivate()
		// on the main thread (non-blocking try_lock on audio thread).
		ClapManager mgr;
		mgr.clear();
		mgr.scanDirectory(testClapDir());

		auto synth = mgr.createInstance("org.openloops.test.sine_synth");
		QVERIFY(synth != nullptr);
		QVERIFY(synth->activate(48000.0, 1, 128));

		std::atomic<bool> stop{false};
		std::thread audioThread([&]() {
			std::vector<SampleFrame> out(128);
			while (!stop.load(std::memory_order_relaxed))
			{
				synth->process(nullptr, out.data(), 128);
			}
		});

		const auto saved = synth->saveState();
		QVERIFY(!saved.empty());

		for (int i = 0; i < 20; ++i)
		{
			QVERIFY(synth->loadState(saved));
			synth->pushNoteOn(0, 69, 0.8, -1, 9999); // Out-of-range offset must be clamped safely
			synth->deactivate();
			QVERIFY(synth->activate(48000.0, 1, 128));
			synth->processMainThreadCallbacks();
		}

		stop.store(true, std::memory_order_relaxed);
		audioThread.join();
		QCOMPARE(synth->latencySamples(), 64u);
	}

	void nativePresetDiscoveryLoadAndUserStatePresets()
	{
		ClapManager mgr;
		mgr.clear();
		mgr.scanDirectory(testClapDir());

		// 1. Native CLAP preset discovery returns the 2 factory presets for sine_synth only
		const auto synthPresets = mgr.discoverPresets("org.openloops.test.sine_synth", true);
		int nativeCount = 0;
		const ClapPresetInfo* warmSub = nullptr;
		const ClapPresetInfo* brightLead = nullptr;
		for (const auto& p : synthPresets)
		{
			if (p.source == ClapPresetInfo::Source::ClapNative)
			{
				++nativeCount;
				if (p.loadKey == "warm_sub") { warmSub = &p; }
				if (p.loadKey == "bright_lead") { brightLead = &p; }
			}
		}
		QCOMPARE(nativeCount, 2);
		QVERIFY(warmSub != nullptr);
		QVERIFY(brightLead != nullptr);
		QCOMPARE(QString::fromStdString(warmSub->name), QString("Warm Sub"));
		QCOMPARE(QString::fromStdString(brightLead->name), QString("Bright Lead"));

		// gain_fx must NOT receive sine_synth's native presets
		const auto fxPresets = mgr.discoverPresets("org.openloops.test.gain_fx", true);
		for (const auto& p : fxPresets)
		{
			QVERIFY(p.source != ClapPresetInfo::Source::ClapNative);
		}

		// 2. Native CLAP preset load applies internal state and fires host loaded callback
		auto synth = mgr.createInstance("org.openloops.test.sine_synth");
		QVERIFY(synth != nullptr);
		QVERIFY(synth->supportsPresetLoad());

		std::string loadedKey;
		synth->setPresetLoadedCallback([&](uint32_t, const std::string&, const std::string& key) {
			loadedKey = key;
		});

		QVERIFY(synth->loadPresetFromLocation(warmSub->locationKind, warmSub->location, warmSub->loadKey));
		QCOMPARE(QString::fromStdString(loadedKey), QString("warm_sub"));

		const auto params = synth->queryParams();
		QCOMPARE(params.size(), size_t(2));
		double gainVal = 0.0, detuneVal = 0.0;
		QVERIFY(synth->getParamValue(params[0].id, gainVal));
		QVERIFY(synth->getParamValue(params[1].id, detuneVal));
		QVERIFY(std::fabs(gainVal - 0.8) < 1e-6);
		QVERIFY(std::fabs(detuneVal - (-12.0)) < 1e-6);

		QVERIFY(synth->loadPresetFromLocation(brightLead->locationKind, brightLead->location, brightLead->loadKey));
		QCOMPARE(QString::fromStdString(loadedKey), QString("bright_lead"));
		QVERIFY(synth->getParamValue(params[0].id, gainVal));
		QVERIFY(synth->getParamValue(params[1].id, detuneVal));
		QVERIFY(std::fabs(gainVal - 0.65) < 1e-6);
		QVERIFY(std::fabs(detuneVal - 7.0) < 1e-6);
	}

	void presetBarUiAndControlBaseRoundTrip()
	{
		qputenv("OPENLOOPS_DISABLE_RPC", "1");
		Engine::init(true);
		auto* mgr = Engine::getClapManager();
		QVERIFY(mgr != nullptr);
		mgr->clear();
		mgr->scanDirectory(testClapDir());

		QTemporaryDir tmpPresets;
		QVERIFY(tmpPresets.isValid());
		const QString origUserDir = ConfigManager::inst()->workingDir();
		ConfigManager::inst()->setWorkingDir(tmpPresets.path());

		{
			ClapControlBase ctrl(nullptr, QStringLiteral("org.openloops.test.sine_synth"));
			QVERIFY(ctrl.isLoaded());

			gui::ClapPresetBar bar(&ctrl);
			bar.refreshPresets(true);
			QVERIFY(bar.presets().size() >= 2);
			bar.resize(360, 32);
			bar.grab();

			// Load native preset via ClapPresetBar
			int warmIdx = -1;
			for (size_t i = 0; i < bar.presets().size(); ++i)
			{
				if (bar.presets()[i].loadKey == "warm_sub")
				{
					warmIdx = static_cast<int>(i);
					break;
				}
			}
			QVERIFY(warmIdx >= 0);
			QVERIFY(bar.selectPresetByIndex(warmIdx));
			QCOMPARE(ctrl.currentPresetName(), QString("Warm Sub"));
			QVERIFY(std::fabs(ctrl.paramBindings()[0].model->value() - 0.8f) < 1e-5f);

			// Save universal OpenLoops .clapstate user preset
			QString savedPath;
			QVERIFY(ctrl.saveUserPreset(QStringLiteral("My Acid Sub"), &savedPath));
			QVERIFY(QFile::exists(savedPath));
			QCOMPARE(ctrl.currentPresetName(), QString("My Acid Sub"));

			// Switch to another native preset, then reload our saved user preset
			int leadIdx = -1;
			bar.refreshPresets(false);
			int userIdx = -1;
			for (size_t i = 0; i < bar.presets().size(); ++i)
			{
				if (bar.presets()[i].loadKey == "bright_lead") { leadIdx = static_cast<int>(i); }
				if (bar.presets()[i].source == ClapPresetInfo::Source::OpenLoopsState
					&& bar.presets()[i].name == "My Acid Sub")
				{
					userIdx = static_cast<int>(i);
				}
			}
			QVERIFY(leadIdx >= 0);
			QVERIFY(userIdx >= 0);
			QVERIFY(bar.selectPresetByIndex(leadIdx));
			QVERIFY(std::fabs(ctrl.paramBindings()[0].model->value() - 0.65f) < 1e-5f);

			QVERIFY(bar.selectPresetByIndex(userIdx));
			QCOMPARE(ctrl.currentPresetName(), QString("My Acid Sub"));
			QVERIFY(std::fabs(ctrl.paramBindings()[0].model->value() - 0.8f) < 1e-5f);

			// XML settings round-trip preserves preset_name
			QDomDocument doc("openloops-test");
			QDomElement el = doc.createElement("clap");
			doc.appendChild(el);
			ctrl.saveClapSettings(doc, el);
			QCOMPARE(el.attribute("preset_name"), QString("My Acid Sub"));

			ClapControlBase ctrl2(nullptr, QStringLiteral("org.openloops.test.sine_synth"));
			ctrl2.loadClapSettings(el);
			QCOMPARE(ctrl2.currentPresetName(), QString("My Acid Sub"));
		}

		// Regression test for instrument-replacement UAF (e.g. dragging TripleOscillator onto Odin 2):
		// ClapInstrument / ClapControlBase is deleted BEFORE InstrumentTrackWindow deletes the old view/ClapPresetBar.
		{
			auto owner = std::make_unique<Model>(nullptr, QStringLiteral("TestOwner"));
			auto ctrl = std::make_unique<ClapControlBase>(owner.get(), QStringLiteral("org.openloops.test.sine_synth"));
			QVERIFY(ctrl->isLoaded());

			auto bar = std::make_unique<gui::ClapPresetBar>(ctrl.get());
			bar->refreshPresets(true);
			QVERIFY(!bar->presets().empty());

			// Destroy ClapControlBase and its owner Model while ClapPresetBar is still alive
			ctrl.reset();
			owner.reset();

			// Operations on the orphaned ClapPresetBar and its destructor must be safe no-ops (no UAF)
			bar->refreshPresets(false);
			QVERIFY(!bar->selectPresetByIndex(0));
			bar.reset();

			// Verify Engine DnD plugin key clearing on widget teardown
			Plugin::Descriptor::SubPluginFeatures::Key dummyKey;
			Engine::setDndPluginKey(&dummyKey);
			QCOMPARE(Engine::pickDndPluginKey(), static_cast<void*>(&dummyKey));
			Engine::clearDndPluginKey(&dummyKey);
			QCOMPARE(Engine::pickDndPluginKey(), static_cast<void*>(nullptr));
		}

		ConfigManager::inst()->setWorkingDir(origUserDir);
		Engine::destroy();
	}

	void obXfAndDexedBundledPresets()
	{
		// 1. OB-Xf .fxp -> VC2! single-program-format="1" conversion
		const QByteArray sampleFxp = QByteArrayLiteral(
			"CcnK\x00\x00\x01\x00" "FPCh" "OBXf"
			"<?xml version=\"1.0\" encoding=\"UTF-8\"?> "
			"<OB-Xf ob-xf_version=\"2025-12-13\" Volume=\"0.35\" Polyphony=\"1.0\"/>");
		const std::vector<uint8_t> vc2 = ClapManager::convertObXfFxpToClapState(sampleFxp);
		QVERIFY(vc2.size() > 20);
		QVERIFY(std::memcmp(vc2.data(), "VC2!", 4) == 0);
		const QByteArray xmlOut(reinterpret_cast<const char*>(vc2.data() + 8), static_cast<int>(vc2.size() - 9));
		QVERIFY(xmlOut.contains("single-program-format=\"1\""));
		QVERIFY(xmlOut.contains("<program "));
		QVERIFY(xmlOut.contains("Volume=\"0.35\""));

		// 2. Dexed 32-voice DX7 SysEx cartridge decoding
		QByteArray sysex(4104, '\0');
		sysex[0] = static_cast<char>(0xF0);
		sysex[1] = static_cast<char>(0x43);
		sysex[2] = 0x00;
		sysex[3] = 0x09;
		sysex[4] = 0x20;
		sysex[5] = 0x00;
		const char* name0 = "E.PIANO 1 ";
		const char* name1 = "BASS 1    ";
		std::memcpy(sysex.data() + 6 + 0 * 128 + 118, name0, 10);
		std::memcpy(sysex.data() + 6 + 1 * 128 + 118, name1, 10);
		sysex[4103] = static_cast<char>(0xF7);

		const QByteArray dexedXml = QByteArrayLiteral("VC2!\x00\x00\x00\x00"
			"<root><cartridge program=\"0\" voiceName=\"E.PIANO 1 \" sysex=\"")
			+ sysex.toBase64() + QByteArrayLiteral("\"/></root>");
		const auto voices = ClapManager::extractDexedCartridgePresets(std::span<const uint8_t>(
			reinterpret_cast<const uint8_t*>(dexedXml.constData()),
			static_cast<size_t>(dexedXml.size())));
		QCOMPARE(voices.size(), size_t{32});
		QCOMPARE(voices[0].source, ClapPresetInfo::Source::DexedCartridge);
		QCOMPARE(voices[0].programIndex, 0);
		QCOMPARE(QString::fromStdString(voices[0].name), QStringLiteral("01: E.PIANO 1"));
		QCOMPARE(voices[1].programIndex, 1);
		QCOMPARE(QString::fromStdString(voices[1].name), QStringLiteral("02: BASS 1"));
	}
};

QTEST_MAIN(ClapHostTest)
#include "ClapHostTest.moc"
