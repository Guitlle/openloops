/*
 * ModulatorTest.cpp - Comprehensive tests for Bitwig-style inline ModulatorRack,
 *                     additive AutomatableModel modulation, CLAP_EVENT_PARAM_MOD,
 *                     Global 100-Step Undo, XML persistence, GUI Mapping Mode,
 *                     JSON-RPC, CLI, and Python SDK (`track.mod`).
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

#include <QApplication>
#include <QCoreApplication>
#include <QDir>
#include <QDomDocument>
#include <QElapsedTimer>
#include <QMouseEvent>
#include <QPixmap>
#include <QProcess>
#include <QTemporaryDir>
#include <QWheelEvent>
#include <QtTest>

#include <array>
#include <cmath>
#include <memory>

#include "AudioBusHandle.h"
#include "AudioEngine.h"
#include "AutomatableModel.h"
#include "AutomationClip.h"
#include "AutomationTrack.h"
#include "ClapControlBase.h"
#include "ClapManager.h"
#include "ConfigManager.h"
#include "DataFile.h"
#include "Effect.h"
#include "EffectChain.h"
#include "Engine.h"
#include "Fader.h"
#include "Instrument.h"
#include "InstrumentCodeView.h"
#include "InstrumentSoundShaping.h"
#include "InstrumentTrack.h"
#include "InteractionModeManager.h"
#include "Knob.h"
#include "LoopDeck.h"
#include "MidiClip.h"
#include "Mixer.h"
#include "ModulatorRack.h"
#include "ModulatorRackView.h"
#include "NotePlayHandle.h"
#include "OpenLoopsRpcServer.h"
#include "ParamPath.h"
#include "PluginFactory.h"
#include "ProjectJournal.h"
#include "Song.h"
#include "ValueBuffer.h"

using namespace lmms;

class ModulatorTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		qputenv("OPENLOOPS_DISABLE_RPC", "1");
		QDir::addSearchPath(QStringLiteral("plugins"), QCoreApplication::applicationDirPath() + QStringLiteral("/../plugins"));
		ConfigManager::inst()->setValue("app", "configured", "1");
		ConfigManager::inst()->setValue("audioengine", "audiodev", "Dummy (no sound output)");
		Engine::init(true);
		const QString clapDir = QCoreApplication::applicationDirPath() + QStringLiteral("/clap_test_plugins");
		Engine::getClapManager()->scanDirectory(clapDir);
		PluginFactory::instance()->discoverPlugins();
	}

	void cleanupTestCase()
	{
		if (auto* song = Engine::getSong())
		{
			song->clearProject();
		}
		Engine::destroy();
	}

	void testAdditiveModulationLinearLogAndValueBuffer()
	{
		// Linear FloatModel [0..100], base 50
		FloatModel linModel(50.0f, 0.0f, 100.0f, 0.1f, nullptr, QStringLiteral("CutoffLin"));
		QCOMPARE(linModel.baseValue(), 50.0f);
		QCOMPARE(linModel.value(), 50.0f);
		QVERIFY(!linModel.hasActiveModulation());

		// Apply +0.25 normalized modulation -> +25.0 -> 75.0, while baseValue stays 50.0
		linModel.setModulationState(0.25f, -0.3f, 0.3f);
		QVERIFY(linModel.hasActiveModulation());
		QCOMPARE(linModel.baseValue(), 50.0f);
		QVERIFY(std::abs(linModel.value() - 75.0f) < 0.05f);
		QVERIFY(std::abs(linModel.modulationMinNorm() - (-0.3f)) < 1e-4f);
		QVERIFY(std::abs(linModel.modulationMaxNorm() - 0.3f) < 1e-4f);

		// Verify clamping at upper and lower bounds
		linModel.setModulationState(0.9f, 0.0f, 0.9f);
		QCOMPARE(linModel.value(), 100.0f);
		linModel.setModulationState(-0.9f, -0.9f, 0.0f);
		QCOMPARE(linModel.value(), 0.0f);

		// Verify zipper-free valueBuffer() returns a buffer interpolating to modulated target
		linModel.setModulationState(0.20f, 0.0f, 0.20f);
		ValueBuffer* vb = linModel.valueBuffer();
		QVERIFY(vb != nullptr);
		QVERIFY(vb->length() > 0);
		QVERIFY(std::abs(vb->values()[vb->length() - 1] - 70.0f) < 0.2f);
		QCOMPARE(linModel.baseValue(), 50.0f);

		// Clear restores baseValue exactly
		linModel.clearModulationState();
		QVERIFY(!linModel.hasActiveModulation());
		QCOMPARE(linModel.value(), 50.0f);

		// Logarithmic FloatModel [20..20000] Hz
		FloatModel logModel(200.0f, 20.0f, 20000.0f, 1.0f, nullptr, QStringLiteral("CutoffLog"));
		logModel.setScaleLogarithmic(true);
		const float baseLog = logModel.baseValue();
		logModel.setModulationState(0.25f, -0.25f, 0.25f);
		QCOMPARE(logModel.baseValue(), baseLog);
		QVERIFY(logModel.value() > baseLog * 1.5f);
		QVERIFY(logModel.value() <= 20000.0f);
		logModel.setModulationState(-0.25f, -0.25f, 0.25f);
		QVERIFY(logModel.value() < baseLog * 0.7f);
		QVERIFY(logModel.value() >= 20.0f);
		logModel.clearModulationState();
	}

	void testAllFiveModulatorTypesAndMultiSourceStacking()
	{
		auto* song = Engine::getSong();
		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		QVERIFY(track != nullptr);
		track->setName(QStringLiteral("ModEngineTrack"));

		auto* rack = track->modulatorRack();
		FloatModel target(50.0f, 0.0f, 100.0f, 0.1f, nullptr, QStringLiteral("TestTarget"));

		// 1. Macro (unipolar 0.5) routed with +0.40 depth -> +0.20 normalized -> +20.0
		ModulatorConfig macro;
		macro.type = ModulatorType::Macro;
		macro.bipolar = false;
		macro.macroValue = 0.5f;
		const uint32_t macroId = rack->addModulator(macro);
		QVERIFY(macroId != 0);
		QVERIFY(rack->setRoute(macroId, &target, 0.40f, false));

		ModulationRouter::instance()->processAllPeriods(256, 120.0, 48000);
		QVERIFY(std::abs(target.modulationOffsetNorm() - 0.20f) < 0.01f);
		QVERIFY(std::abs(target.value() - 70.0f) < 1.0f);

		// 2. Stack a second Macro (unipolar 1.0) with +0.15 depth -> total offset +0.35 -> 85.0
		ModulatorConfig macro2;
		macro2.type = ModulatorType::Macro;
		macro2.bipolar = false;
		macro2.macroValue = 1.0f;
		const uint32_t macro2Id = rack->addModulator(macro2);
		QVERIFY(rack->setRoute(macro2Id, &target, 0.15f, false));

		ModulationRouter::instance()->processAllPeriods(256, 120.0, 48000);
		QVERIFY(std::abs(target.modulationOffsetNorm() - 0.35f) < 0.01f);
		QVERIFY(std::abs(target.value() - 85.0f) < 1.0f);
		// Verify extent bounds sum both routes: [0, 0.40 + 0.15 = 0.55]
		QVERIFY(std::abs(target.modulationMaxNorm() - 0.55f) < 0.01f);

		// 3. LFO (free Hz, sine, bipolar) oscillates both positive and negative
		rack->clear();
		ModulatorConfig lfo;
		lfo.type = ModulatorType::Lfo;
		lfo.tempoSync = false;
		lfo.freeHz = 4.0f;
		lfo.waveform = ModLfoWaveform::Sine;
		lfo.smooth = 0.0f;
		lfo.bipolar = true;
		const uint32_t lfoId = rack->addModulator(lfo);
		QVERIFY(rack->setRoute(lfoId, &target, 0.5f, false));

		float minSeen = 10.0f;
		float maxSeen = -10.0f;
		for (int i = 0; i < 60; ++i)
		{
			ModulationRouter::instance()->processAllPeriods(256, 120.0, 48000);
			const float off = target.modulationOffsetNorm();
			minSeen = std::min(minSeen, off);
			maxSeen = std::max(maxSeen, off);
		}
		QVERIFY(maxSeen > 0.35f);
		QVERIFY(minSeen < -0.35f);

		// 4. StepSeq (4 steps: [1.0, 0.0, 0.5, 0.25], unipolar, smooth=0)
		rack->clear();
		ModulatorConfig seq;
		seq.type = ModulatorType::StepSeq;
		seq.bipolar = false;
		seq.smooth = 0.0f;
		seq.tempoSync = true;
		seq.syncRateIndex = 1; // 1/16 = 0.25 beat = 6000 frames @ 120 BPM / 48 kHz
		seq.stepCount = 4;
		seq.stepValues[0] = 1.0f;
		seq.stepValues[1] = 0.0f;
		seq.stepValues[2] = 0.5f;
		seq.stepValues[3] = 0.25f;
		const uint32_t seqId = rack->addModulator(seq);
		QVERIFY(rack->setRoute(seqId, &target, 1.0f, false));

		ModulationRouter::instance()->processAllPeriods(256, 120.0, 48000);
		const float step0Out = rack->liveOutput(0);
		QVERIFY(std::abs(step0Out - 1.0f) < 0.05f);
		// Advance past step 0 (6000 frames) into step 1
		for (int i = 0; i < 25; ++i)
		{
			ModulationRouter::instance()->processAllPeriods(256, 120.0, 48000);
		}
		const float step1Out = rack->liveOutput(0);
		QVERIFY(std::abs(step1Out - 0.0f) < 0.05f);

		// 5. Random (seeded deterministic S&H / smooth drift) produces varying non-NaN outputs
		rack->clear();
		ModulatorConfig rnd;
		rnd.type = ModulatorType::Random;
		rnd.tempoSync = false;
		rnd.freeHz = 12.0f;
		rnd.smooth = 0.2f;
		rnd.randomSeed = 4242u;
		const uint32_t rndId = rack->addModulator(rnd);
		QVERIFY(rack->setRoute(rndId, &target, 0.5f, false));
		float rMin = 10.0f;
		float rMax = -10.0f;
		for (int i = 0; i < 80; ++i)
		{
			ModulationRouter::instance()->processAllPeriods(256, 120.0, 48000);
			const float o = rack->liveOutput(0);
			QVERIFY(std::isfinite(o));
			rMin = std::min(rMin, o);
			rMax = std::max(rMax, o);
		}
		QVERIFY(rMax - rMin > 0.2f);

		// 6. Envelope Follower (direct RT test with synthetic peak + invert/duck mode)
		rack->clear();
		ModulatorConfig env;
		env.type = ModulatorType::EnvFollower;
		env.bipolar = false;
		env.envSourceChannel = -1;
		env.envAttackMs = 2.0f;
		env.envReleaseMs = 50.0f;
		env.envGain = 1.0f;
		env.envInvert = false;
		const uint32_t envId = rack->addModulator(env);
		QVERIFY(rack->setRoute(envId, &target, 0.5f, false));

		std::array<ModulatorRack::TargetAccum, 8> accum{};
		size_t accumCount = 0;
		for (int i = 0; i < 10; ++i)
		{
			accumCount = 0;
			rack->processPeriodRt(256, 120.0, 48000, 0.8f, 0, accum.data(), accumCount, accum.size());
		}
		QCOMPARE(static_cast<int>(accumCount), 1);
		QVERIFY(accum[0].offset > 0.30f);

		// Now flip to Invert/Duck mode -> output becomes negative for sidechain ducking
		env.envInvert = true;
		rack->setModulatorConfig(0, env, false);
		accumCount = 0;
		rack->processPeriodRt(256, 120.0, 48000, 0.8f, 0, accum.data(), accumCount, accum.size());
		QCOMPARE(static_cast<int>(accumCount), 1);
		QVERIFY(accum[0].offset < -0.25f);

		song->removeTrack(track);
		delete track;
	}

	void testDestroyedModelSafety()
	{
		auto* song = Engine::getSong();
		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		QVERIFY(track != nullptr);
		auto* rack = track->modulatorRack();

		auto tempModel = std::make_unique<FloatModel>(0.5f, 0.0f, 1.0f, 0.01f, nullptr, QStringLiteral("Ephemeral"));
		ModulatorConfig macro;
		macro.type = ModulatorType::Macro;
		macro.bipolar = false;
		macro.macroValue = 0.8f;
		const uint32_t modId = rack->addModulator(macro);
		QVERIFY(rack->setRoute(modId, tempModel.get(), 0.4f, false));
		QCOMPARE(static_cast<int>(rack->routeCount()), 1);

		ModulationRouter::instance()->processAllPeriods(256, 120.0, 48000);
		QVERIFY(tempModel->hasActiveModulation());

		// Destroy target while route is active -> ~AutomatableModel() must detach cleanly
		tempModel.reset();
		QCOMPARE(static_cast<int>(rack->routeCount()), 0);

		// Audio thread tick after destruction must not crash or touch freed memory
		ModulationRouter::instance()->processAllPeriods(256, 120.0, 48000);

		song->removeTrack(track);
		delete track;
	}

	void testXmlRoundTripAndResolveTargets()
	{
		auto* song = Engine::getSong();
		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		QVERIFY(track != nullptr);
		track->setName(QStringLiteral("XmlModTrack"));

		auto* rack = track->modulatorRack();
		ModulatorConfig lfo;
		lfo.type = ModulatorType::Lfo;
		lfo.name = QStringLiteral("Wobble");
		lfo.waveform = ModLfoWaveform::Triangle;
		lfo.syncRateIndex = 2; // 1/8
		lfo.smooth = 0.15f;
		const uint32_t lfoId = rack->addModulator(lfo);
		QVERIFY(rack->setRoute(lfoId, track->volumeModel(), 0.30f, false));

		ModulatorConfig seq;
		seq.type = ModulatorType::StepSeq;
		seq.name = QStringLiteral("GateSeq");
		seq.stepCount = 4;
		seq.stepValues[0] = 0.9f;
		seq.stepValues[1] = 0.1f;
		seq.stepValues[2] = 0.7f;
		seq.stepValues[3] = 0.3f;
		const uint32_t seqId = rack->addModulator(seq);
		QVERIFY(rack->setRoute(seqId, track->panningModel(), -0.45f, false));

		QDomDocument doc(QStringLiteral("openloops-test"));
		QDomElement root = doc.createElement(QStringLiteral("track"));
		doc.appendChild(root);
		rack->saveSettings(doc, root);

		// Wipe rack, then reload from XML and resolve JournallingObject IDs
		rack->clear();
		QCOMPARE(static_cast<int>(rack->modulatorCount()), 0);
		QCOMPARE(static_cast<int>(rack->routeCount()), 0);

		rack->loadSettings(root.firstChildElement(QStringLiteral("modulators")));
		ModulationRouter::instance()->resolveAllTargets();

		QCOMPARE(static_cast<int>(rack->modulatorCount()), 2);
		QCOMPARE(static_cast<int>(rack->routeCount()), 2);
		QCOMPARE(rack->modulators()[0].name, QStringLiteral("Wobble"));
		QCOMPARE(rack->modulators()[0].waveform, ModLfoWaveform::Triangle);
		QCOMPARE(rack->modulators()[1].stepCount, 4);
		QVERIFY(std::abs(rack->modulators()[1].stepValues[2] - 0.7f) < 1e-3f);

		// Verify targets actually resolved back to track->volumeModel() and track->panningModel()
		QVERIFY(std::abs(rack->routeDepth(rack->modulators()[0].id, track->volumeModel()) - 0.30f) < 1e-3f);
		QVERIFY(std::abs(rack->routeDepth(rack->modulators()[1].id, track->panningModel()) - (-0.45f)) < 1e-3f);

		song->removeTrack(track);
		delete track;
	}

	void testGlobalUndoRedoIntegration()
	{
		auto* song = Engine::getSong();
		auto* journal = Engine::projectJournal();
		journal->clearJournal();

		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		QVERIFY(track != nullptr);
		track->setName(QStringLiteral("UndoModTrack"));
		journal->clearJournal();

		auto* rack = track->modulatorRack();
		const uint32_t modId = rack->addModulator(ModulatorType::Macro);
		QCOMPARE(static_cast<int>(rack->modulatorCount()), 1);
		QVERIFY(journal->canUndo());

		QVERIFY(rack->setRoute(modId, track->volumeModel(), 0.42f, true));
		QCOMPARE(static_cast<int>(rack->routeCount()), 1);
		QVERIFY(std::abs(rack->routeDepth(modId, track->volumeModel()) - 0.42f) < 1e-3f);

		// Undo route mapping
		journal->undo();
		QCOMPARE(static_cast<int>(rack->modulatorCount()), 1);
		QCOMPARE(static_cast<int>(rack->routeCount()), 0);

		// Undo adding modulator
		journal->undo();
		QCOMPARE(static_cast<int>(rack->modulatorCount()), 0);

		// Redo both steps
		journal->redo();
		QCOMPARE(static_cast<int>(rack->modulatorCount()), 1);
		journal->redo();
		QCOMPARE(static_cast<int>(rack->routeCount()), 1);
		QVERIFY(std::abs(rack->routeDepth(modId, track->volumeModel()) - 0.42f) < 1e-3f);

		song->removeTrack(track);
		delete track;
	}

	void testClapNonDestructiveParamModAndAutoMap()
	{
		auto* song = Engine::getSong();
		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		QVERIFY(track != nullptr);
		track->setName(QStringLiteral("ClapModTrack"));

		Plugin::Descriptor::SubPluginFeatures::Key key;
		key.name = QStringLiteral("OpenLoops Test Sine Synth");
		key.attributes[QStringLiteral("id")] = QStringLiteral("org.openloops.test.sine_synth");
		auto* inst = track->loadInstrument(QStringLiteral("clapinstrument"), &key);
		QVERIFY2(inst != nullptr, "Failed to load clapinstrument");
		auto* clapBase = dynamic_cast<ClapControlBase*>(inst);
		QVERIFY(clapBase != nullptr);
		QVERIFY2(clapBase->isLoaded(), "Failed to load OpenLoops Test Sine Synth CLAP");

		// Find the modulatable "Gain" parameter (min 0, max 1, default 0.5)
		FloatModel* gainModel = nullptr;
		for (const auto& binding : clapBase->paramBindings())
		{
			if (binding.info.name == "Gain")
			{
				QVERIFY(binding.info.isModulatable());
				gainModel = binding.model.get();
				break;
			}
		}
		QVERIFY(gainModel != nullptr);
		gainModel->setValue(0.30f);

		auto measurePeak = [&]() -> float {
			const f_cnt_t frames = Engine::audioEngine()->framesPerPeriod();
			std::vector<SampleFrame> buf(frames);
			inst->handleMidiEvent(MidiEvent(MidiNoteOn, 0, 69, 127), TimePos(0), 0);
			inst->play(buf.data());
			float peak = 0.0f;
			for (f_cnt_t f = 0; f < frames; ++f)
			{
				peak = std::max(peak, std::max(std::abs(buf[f][0]), std::abs(buf[f][1])));
			}
			inst->handleMidiEvent(MidiEvent(MidiNoteOff, 0, 69, 0), TimePos(0), 0);
			inst->play(buf.data());
			return peak;
		};

		// Baseline peak with Gain = 0.30 and no modulation
		const float basePeak = measurePeak();
		QVERIFY2(basePeak > 0.15f && basePeak < 0.45f,
			qPrintable(QStringLiteral("Unexpected baseline CLAP peak: %1").arg(basePeak)));

		// Attach Macro (1.0) -> Gain (+0.50 depth) => effective gain 0.80 via CLAP_EVENT_PARAM_MOD!
		auto* rack = track->modulatorRack();
		ModulatorConfig macro;
		macro.type = ModulatorType::Macro;
		macro.bipolar = false;
		macro.macroValue = 1.0f;
		const uint32_t macroId = rack->addModulator(macro);
		QVERIFY(rack->setRoute(macroId, gainModel, 0.50f, false));
		ModulationRouter::instance()->processAllPeriods(256, 120.0, 48000);

		const float modPeak = measurePeak();
		QVERIFY2(modPeak > basePeak + 0.30f,
			qPrintable(QStringLiteral("Expected CLAP_EVENT_PARAM_MOD boost: base=%1 mod=%2")
				.arg(basePeak).arg(modPeak)));
		// Non-destructive guarantee: base knob value stayed 0.30!
		QVERIFY(std::abs(gainModel->baseValue() - 0.30f) < 1e-4f);

		// Also verify Bitwig Mapping Mode auto-map when tweaking a CLAP parameter
		rack->removeRoute(macroId, gainModel, false);
		ModulationRouter::instance()->beginMapping(rack, macroId);
		QVERIFY(ModulationRouter::instance()->isMapping());
		ModulationRouter::instance()->notifyModelTweaked(gainModel);
		QVERIFY(rack->hasRoute(macroId, gainModel));
		ModulationRouter::instance()->endMapping();
		QVERIFY(!ModulationRouter::instance()->isMapping());

		song->removeTrack(track);
		delete track;
	}

	void testGuiModulatorRackViewAndKnobModMapping()
	{
		auto* song = Engine::getSong();
		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		QVERIFY(track != nullptr);
		track->setName(QStringLiteral("GuiModTrack"));

		auto* rack = track->modulatorRack();
		const uint32_t lfoId = rack->addModulator(ModulatorType::Lfo);
		rack->addModulator(ModulatorType::StepSeq);

		gui::ModulatorRackView rackView(track);
		rackView.resize(620, 170);
		QCOMPARE(rackView.modulatorCardCount(), 2);

		// Create a Knob attached to a FloatModel and test Bitwig click+drag Mod Mapping
		FloatModel knobModel(50.0f, 0.0f, 100.0f, 0.1f, nullptr, QStringLiteral("Filter Cutoff"));
		gui::Knob knob(gui::KnobType::Bright26);
		knob.setModel(&knobModel);
		knob.resize(36, 36);

		auto* journal = Engine::projectJournal();
		journal->clearJournal();

		// Enter Bitwig Mapping Mode for LFO 1 and drag UP on the Knob
		ModulationRouter::instance()->beginMapping(rack, lfoId);
		QVERIFY(ModulationRouter::instance()->isMapping());

		const QPointF center(18.0, 18.0);
		const QPointF draggedUp(18.0, -32.0); // 50px upward drag -> +50% depth
		QMouseEvent press(QEvent::MouseButtonPress, center, center, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
		QApplication::sendEvent(&knob, &press);
		QMouseEvent move(QEvent::MouseMove, draggedUp, draggedUp, Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
		QApplication::sendEvent(&knob, &move);
		QMouseEvent release(QEvent::MouseButtonRelease, draggedUp, draggedUp, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
		QApplication::sendEvent(&knob, &release);

		// Route created with positive depth, base knob value untouched, and 1 clean undo step recorded
		QVERIFY(rack->hasRoute(lfoId, &knobModel));
		QVERIFY(rack->routeDepth(lfoId, &knobModel) > 0.30f);
		QCOMPARE(knobModel.baseValue(), 50.0f);
		QCOMPARE(journal->count(), 1);

		// Render both ModulatorRackView and modulated Knob to offscreen QPixmaps
		ModulationRouter::instance()->processAllPeriods(256, 120.0, 48000);
		QPixmap rackPx(rackView.size());
		rackView.render(&rackPx);
		QVERIFY(!rackPx.isNull());

		QPixmap knobPx(knob.size());
		knob.render(&knobPx);
		QVERIFY(!knobPx.isNull());

		// Mapping Mode wheel adjusts modulation depth without touching baseValue()
		const float depthBeforeWheel = rack->routeDepth(lfoId, &knobModel);
		QWheelEvent wheelUp(center, center, QPoint(0, 0), QPoint(0, 120),
			Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
		QApplication::sendEvent(&knob, &wheelUp);
		QVERIFY(rack->routeDepth(lfoId, &knobModel) > depthBeforeWheel + 0.03f);
		QCOMPARE(knobModel.baseValue(), 50.0f);

		// Mapping Mode double-click unmaps the active modulator from the knob
		QMouseEvent dblClick(QEvent::MouseButtonDblClick, center, center, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
		QApplication::sendEvent(&knob, &dblClick);
		QVERIFY(!rack->hasRoute(lfoId, &knobModel));

		// Exit Mapping Mode, apply a large active modulation (+30%) via Macro, then scroll wheel on Knob:
		// baseValue() must move smoothly by ~1 step from 50.0, NOT jump to 80.0 (modulated value)!
		ModulationRouter::instance()->endMapping();
		ModulatorConfig macro;
		macro.type = ModulatorType::Macro;
		macro.bipolar = false;
		macro.macroValue = 1.0f;
		const uint32_t macroId = rack->addModulator(macro);
		QVERIFY(rack->setRoute(macroId, &knobModel, 0.30f, false));
		ModulationRouter::instance()->processAllPeriods(256, 120.0, 48000);
		QVERIFY(std::abs(knobModel.value() - 80.0f) < 1.0f);
		QCOMPARE(knobModel.baseValue(), 50.0f);

		QWheelEvent baseWheelUp(center, center, QPoint(0, 0), QPoint(0, 120),
			Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
		QApplication::sendEvent(&knob, &baseWheelUp);
		QVERIFY2(knobModel.baseValue() > 50.0f && knobModel.baseValue() < 55.0f,
			qPrintable(QStringLiteral("Expected smooth base edit near 51, got %1").arg(knobModel.baseValue())));

		// Also verify Mixer Fader participates in Bitwig Mod Mapping Mode and renders cleanly
		FloatModel faderModel(1.0f, 0.0f, 2.0f, 0.01f, nullptr, QStringLiteral("Ch1 Vol"));
		gui::Fader fader(&faderModel, QStringLiteral("Ch1 Vol"), nullptr, true);
		fader.resize(26, 120);
		ModulationRouter::instance()->beginMapping(rack, macroId);
		const QPointF fCenter(13.0, 60.0);
		const QPointF fUp(13.0, 10.0);
		QMouseEvent fPress(QEvent::MouseButtonPress, fCenter, fCenter, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
		QApplication::sendEvent(&fader, &fPress);
		QMouseEvent fMove(QEvent::MouseMove, fUp, fUp, Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
		QApplication::sendEvent(&fader, &fMove);
		QMouseEvent fRel(QEvent::MouseButtonRelease, fUp, fUp, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
		QApplication::sendEvent(&fader, &fRel);
		QVERIFY(rack->hasRoute(macroId, &faderModel));
		QCOMPARE(faderModel.baseValue(), 1.0f);
		ModulationRouter::instance()->processAllPeriods(256, 120.0, 48000);
		QPixmap faderPx(fader.size());
		fader.render(&faderPx);
		QVERIFY(!faderPx.isNull());

		ModulationRouter::instance()->endMapping();
		rackView.setTrack(nullptr);
		song->removeTrack(track);
		delete track;
	}

	void testFreshTrackFullXmlReloadLinearAndClapTargets()
	{
		// Regression test: linear non-automated native + CLAP params MUST save their JournallingObject ID
		// so reloading into a brand-new InstrumentTrack reconnects every modulator route cleanly!
		auto* song = Engine::getSong();
		auto* srcTrack = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		QVERIFY(srcTrack != nullptr);
		srcTrack->setName(QStringLiteral("SaveReloadSrc"));

		Plugin::Descriptor::SubPluginFeatures::Key key;
		key.name = QStringLiteral("OpenLoops Test Sine Synth");
		key.attributes[QStringLiteral("id")] = QStringLiteral("org.openloops.test.sine_synth");
		auto* srcInst = srcTrack->loadInstrument(QStringLiteral("clapinstrument"), &key);
		QVERIFY(srcInst != nullptr);
		auto* srcClap = dynamic_cast<ClapControlBase*>(srcInst);
		QVERIFY(srcClap && srcClap->isLoaded());

		FloatModel* srcGain = nullptr;
		for (const auto& b : srcClap->paramBindings())
		{
			if (b.info.name == "Gain") { srcGain = b.model.get(); break; }
		}
		QVERIFY(srcGain != nullptr);
		QVERIFY(!srcTrack->volumeModel()->isAutomated());
		QVERIFY(!srcGain->isAutomated());

		auto* srcRack = srcTrack->modulatorRack();
		ModulatorConfig lfo;
		lfo.type = ModulatorType::Lfo;
		lfo.name = QStringLiteral("ReloadLfo");
		const uint32_t modId = srcRack->addModulator(lfo);
		QVERIFY(srcRack->setRoute(modId, srcTrack->volumeModel(), 0.25f, false));
		QVERIFY(srcRack->setRoute(modId, srcGain, 0.40f, false));
		QVERIFY(srcTrack->volumeModel()->isModulated());
		QVERIFY(srcGain->isModulated());

		// Serialize full InstrumentTrack state, then destroy source track completely
		QDomDocument doc(QStringLiteral("openloops-reload-test"));
		QDomElement root = doc.createElement(QStringLiteral("project"));
		doc.appendChild(root);
		QDomElement savedTrackEl = srcTrack->saveState(doc, root);
		QVERIFY(!savedTrackEl.isNull());

		song->removeTrack(srcTrack);
		delete srcTrack;

		// Load into a brand-new InstrumentTrack and resolve all targets
		auto* dstTrack = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		QVERIFY(dstTrack != nullptr);
		dstTrack->restoreState(savedTrackEl);
		ModulationRouter::instance()->resolveAllTargets();

		auto* dstRack = dstTrack->modulatorRack();
		QCOMPARE(static_cast<int>(dstRack->modulatorCount()), 1);
		QCOMPARE(static_cast<int>(dstRack->routeCount()), 2);

		const uint32_t dstModId = dstRack->modulators()[0].id;
		QVERIFY2(dstRack->hasRoute(dstModId, dstTrack->volumeModel()),
			"Linear non-automated track volumeModel lost modulation route after fresh-track reload!");
		QVERIFY(std::abs(dstRack->routeDepth(dstModId, dstTrack->volumeModel()) - 0.25f) < 1e-3f);

		auto* dstClap = dynamic_cast<ClapControlBase*>(dstTrack->instrument());
		QVERIFY(dstClap && dstClap->isLoaded());
		FloatModel* dstGain = nullptr;
		for (const auto& b : dstClap->paramBindings())
		{
			if (b.info.name == "Gain") { dstGain = b.model.get(); break; }
		}
		QVERIFY(dstGain != nullptr);
		QVERIFY2(dstRack->hasRoute(dstModId, dstGain),
			"CLAP Gain parameter lost modulation route after fresh-track reload!");
		QVERIFY(std::abs(dstRack->routeDepth(dstModId, dstGain) - 0.40f) < 1e-3f);

		song->removeTrack(dstTrack);
		delete dstTrack;
	}

	void testRpcPythonSdkAndCliEndToEnd()
	{
		OpenLoopsRpcServer server;
		const QString sockName = QStringLiteral("openloops-mod-test-%1")
			.arg(QCoreApplication::applicationPid());
		QVERIFY(server.start(sockName));

		const QString pyCode = QStringLiteral(
			"import sys\n"
			"sys.path.insert(0, r'%1')\n"
			"from openloops import Studio\n"
			"s = Studio(socket_name=r'%2')\n"
			"lead = s.track('ModRpcLead', 'tripleoscillator')\n"
			"(lead.mod.clear()\n"
			"    .lfo('1/8', waveform='triangle', smooth=0.1, name='FilterWobble')\n"
			"    .map('vol', 0.35)\n"
			"    .map('pan', -0.25)\n"
			"    .macro(0.65, name='Macro1')\n"
			"    .map('vol', 0.20)\n"
			"    .step([1.0, 0.2, 0.8, 0.4], rate='1/16')\n"
			"    .env_follower(source=-1, attack_ms=5, release_ms=100, invert=True)\n"
			"    .random('1/4', smooth=0.5, seed=99))\n"
			"mods = lead.mod.list()\n"
			"assert len(mods) == 5, mods\n"
			"assert mods[0]['type'] == 'lfo' and mods[0]['name'] == 'FilterWobble'\n"
			"assert len(mods[0]['routes']) == 2, mods[0]\n"
			"assert mods[1]['type'] == 'macro' and abs(mods[1]['value'] - 0.65) < 1e-3\n"
			"assert mods[2]['type'] == 'step' and mods[2]['steps'] == 4\n"
			"assert mods[3]['type'] == 'env_follower' and mods[3]['invert'] is True\n"
			"assert mods[4]['type'] == 'random' and mods[4]['seed'] == 99\n"
			"lead.mod.set(1, value=0.85)\n"
			"lead.mod.unmap('pan', index=0)\n"
			"mods2 = lead.mod.list()\n"
			"assert abs(mods2[1]['value'] - 0.85) < 1e-3\n"
			"assert len(mods2[0]['routes']) == 1\n"
			"print('MOD_SDK_OK')\n"
		).arg(QStringLiteral(OPENLOOPS_PYTHON_DIR), sockName);

		QProcess proc;
		proc.start(QStringLiteral("python3"), {QStringLiteral("-c"), pyCode});
		QVERIFY(proc.waitForStarted(5000));
		QElapsedTimer timer;
		timer.start();
		while (proc.state() == QProcess::Running && timer.elapsed() < 10000)
		{
			QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
		}
		QVERIFY2(proc.state() == QProcess::NotRunning, "Python Mod SDK test timed out");
		const QByteArray stdoutBytes = proc.readAllStandardOutput();
		const QByteArray stderrBytes = proc.readAllStandardError();
		QVERIFY2(proc.exitCode() == 0, qPrintable(QStringLiteral("Python failed:\n%1\n%2")
			.arg(QString::fromUtf8(stdoutBytes), QString::fromUtf8(stderrBytes))));
		QVERIFY(stdoutBytes.contains("MOD_SDK_OK"));

		// Verify openloops-cli mod subcommands end-to-end
		QProcess cli;
		cli.start(QStringLiteral("python3"), {
			QStringLiteral(OPENLOOPS_PYTHON_DIR "/openloops_cli.py"),
			QStringLiteral("--socket"), sockName,
			QStringLiteral("--json"),
			QStringLiteral("mod"), QStringLiteral("list"), QStringLiteral("ModRpcLead")
		});
		QVERIFY(cli.waitForStarted(5000));
		timer.restart();
		while (cli.state() == QProcess::Running && timer.elapsed() < 10000)
		{
			QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
		}
		QCOMPARE(cli.exitCode(), 0);
		const QByteArray cliOut = cli.readAllStandardOutput();
		QVERIFY(cliOut.contains("\"FilterWobble\""));
		QVERIFY(cliOut.contains("\"env_follower\""));
		QVERIFY(cliOut.contains("\"random\""));

		server.stop();
	}

	void testMappingModeExitsOnPresetReloadAndUndo()
	{
		auto* song = Engine::getSong();
		auto* journal = Engine::projectJournal();
		QVERIFY(song != nullptr && journal != nullptr);
		journal->clearJournal();
		journal->setJournalling(true);

		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		QVERIFY(track != nullptr);
		ModulatorRack* rack = track->modulatorRack();
		auto* router = ModulationRouter::instance();
		QVERIFY(rack != nullptr && router != nullptr);

		// 1. Add a modulator, enter Mapping Mode, then simulate loading a preset with empty <modulators>
		ModulatorConfig lfo;
		lfo.type = ModulatorType::Lfo;
		lfo.name = QStringLiteral("Wobble");
		const uint32_t modId = rack->addModulator(lfo);
		QVERIFY(modId != 0);

		router->beginMapping(rack, modId);
		QVERIFY(router->isMapping());

		QDomDocument emptyDoc;
		QDomElement emptyMods = emptyDoc.createElement(QStringLiteral("modulators"));
		rack->loadSettings(emptyMods);
		QVERIFY2(!router->isMapping(), "Mapping Mode stayed stuck after ModulatorRack::loadSettings()!");
		QCOMPARE(router->mappingModId(), 0u);

		// 2. Add a modulator, enter Mapping Mode, then Undo the addition -> must exit Mapping Mode
		const uint32_t modId2 = rack->addModulator(lfo);
		QVERIFY(modId2 != 0);
		router->beginMapping(rack, modId2);
		QVERIFY(router->isMapping());

		journal->undo();
		QVERIFY2(!router->isMapping(), "Mapping Mode stayed stuck after undoing modulator creation!");
		QCOMPARE(router->mappingModId(), 0u);

		song->removeTrack(track);
		delete track;
	}

	void testInteractionModeManagerExclusivityAndLifecycle()
	{
		auto* song = Engine::getSong();
		auto* imm = InteractionModeManager::instance();
		auto* router = ModulationRouter::instance();
		auto* deck = Engine::audioEngine() ? Engine::audioEngine()->loopDeck() : nullptr;
		QVERIFY(song != nullptr && imm != nullptr && router != nullptr && deck != nullptr);

		imm->cancelActiveMode();
		QCOMPARE(imm->activeMode(), InteractionMode::None);

		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		QVERIFY(track != nullptr);
		track->loadInstrument(QStringLiteral("tripleoscillator"));
		ModulatorRack* rack = track->modulatorRack();
		QVERIFY(rack != nullptr);

		ModulatorConfig macro;
		macro.type = ModulatorType::Macro;
		macro.name = QStringLiteral("Macro 1");
		const uint32_t modId = rack->addModulator(macro);
		QVERIFY(modId != 0);

		// 1. Mutual exclusion: ModulatorMapping -> LoopDeckMidiLearn -> ModulatorMapping
		router->beginMapping(rack, modId);
		QVERIFY(router->isMapping());
		QCOMPARE(imm->activeMode(), InteractionMode::ModulatorMapping);

		deck->beginMidiLearn(LoopBindingTarget::LoopPrimaryPedal, 1);
		QVERIFY(deck->isMidiLearning());
		QVERIFY2(!router->isMapping(), "Entering LoopDeckMidiLearn must automatically cancel ModulatorMapping!");
		QCOMPARE(imm->activeMode(), InteractionMode::LoopDeckMidiLearn);

		router->beginMapping(rack, modId);
		QVERIFY(router->isMapping());
		QVERIFY2(!deck->isMidiLearning(), "Entering ModulatorMapping must automatically cancel LoopDeckMidiLearn!");
		QCOMPARE(imm->activeMode(), InteractionMode::ModulatorMapping);

		// 2. Instrument swap / preset reload while ModulatorMapping is active must exit ModulatorMapping
		track->loadInstrument(QStringLiteral("tripleoscillator"));
		QVERIFY2(!router->isMapping(), "Swapping/reloading instrument must automatically exit ModulatorMapping!");
		QCOMPARE(imm->activeMode(), InteractionMode::None);

		// 3. Clip deletion cancels clip-bound StepRecording mode
		auto* clip = new MidiClip(track);
		bool stepCancelled = false;
		QObject dummyStepOwner;
		imm->enterMode(
			InteractionMode::StepRecording,
			&dummyStepOwner,
			QStringLiteral("Step Recording"),
			[&stepCancelled]() { stepCancelled = true; },
			track,
			clip);
		QCOMPARE(imm->activeMode(), InteractionMode::StepRecording);
		delete clip;
		QVERIFY2(stepCancelled, "Deleting bound MidiClip must cancel StepRecording!");
		QCOMPARE(imm->activeMode(), InteractionMode::None);

		// 4. Track deletion cancels track-bound TonnetzLive mode
		bool tonnetzCancelled = false;
		QObject dummyTonnetzOwner;
		imm->enterMode(
			InteractionMode::TonnetzLive,
			&dummyTonnetzOwner,
			QStringLiteral("Tonnetz Live"),
			[&tonnetzCancelled]() { tonnetzCancelled = true; },
			track,
			nullptr);
		QCOMPARE(imm->activeMode(), InteractionMode::TonnetzLive);
		song->removeTrack(track);
		delete track;
		QVERIFY2(tonnetzCancelled, "Deleting bound InstrumentTrack must cancel TonnetzLive!");
		QCOMPARE(imm->activeMode(), InteractionMode::None);

		// 5. Project reset cancels active global modes (e.g. LoopDeckMidiLearn)
		deck->beginMidiLearn(LoopBindingTarget::LoopPrimaryPedal, 1);
		QVERIFY(deck->isMidiLearning());
		QCOMPARE(imm->activeMode(), InteractionMode::LoopDeckMidiLearn);
		song->clearProject();
		QVERIFY2(!deck->isMidiLearning(), "Song::clearProject() must cancel LoopDeckMidiLearn!");
		QCOMPARE(imm->activeMode(), InteractionMode::None);
	}

	void testParamPathAddressingDuplicateFxAndPresetAutomationSurvival()
	{
		auto* song = Engine::getSong();
		QVERIFY(song != nullptr);
		song->clearProject();

		// 1. Song & Mixer global canonical ParamPath addressing
		AutomatableModel* bpmModel = ParamPath::resolve(QStringLiteral("@song/bpm"));
		QVERIFY2(bpmModel != nullptr, "Failed to resolve @song/bpm");
		QCOMPARE(ParamPath::canonicalPath(bpmModel), QStringLiteral("@song/bpm"));

		AutomatableModel* masterMixerVol = ParamPath::resolve(QStringLiteral("@mixer:0/volume"));
		QVERIFY2(masterMixerVol != nullptr, "Failed to resolve @mixer:0/volume");
		QCOMPARE(ParamPath::canonicalPath(masterMixerVol), QStringLiteral("@mixer:0/volume"));

		// 2. Track persistent 16-char hex UID + WaveForge hierarchical ParamPath + SoundShaping
		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		QVERIFY(track != nullptr);
		track->setName(QStringLiteral("AcidLead"));
		const QString uid = track->uid();
		QCOMPARE(uid.size(), 16);
		QCOMPARE(ParamPath::findTrackByUid(uid), track);

		Instrument* wf1 = track->loadInstrument(QStringLiteral("waveforge"));
		QVERIFY2(wf1 != nullptr, "WaveForge instrument plugin failed to load");
		track->setName(QStringLiteral("AcidLead"));

		AutomatableModel* cutoff1 = ParamPath::resolveRelativeToTrack(
			track, QStringLiteral("inst.waveforge.filter_cutoff"), false);
		QVERIFY2(cutoff1 != nullptr, "Failed to resolve inst.waveforge.filter_cutoff");
		QCOMPARE(ParamPath::relativeToTrack(track, cutoff1), QStringLiteral("inst.waveforge.filter_cutoff"));
		QCOMPARE(ParamPath::canonicalPath(cutoff1),
			QStringLiteral("@track:%1/inst.waveforge.filter_cutoff").arg(uid));

		// Track & SoundShaping paths
		QCOMPARE(ParamPath::resolveRelativeToTrack(track, QStringLiteral("track.vol"), false), track->volumeModel());
		QCOMPARE(ParamPath::canonicalPath(track->volumeModel()),
			QStringLiteral("@track:%1/track.vol").arg(uid));
		AutomatableModel* shapingCut = ParamPath::resolveRelativeToTrack(track, QStringLiteral("shaping.fcut"), false);
		QVERIFY(shapingCut != nullptr);
		AutomatableModel* shapingEnvAtt = ParamPath::resolveRelativeToTrack(track, QStringLiteral("shaping.elcut.att"), false);
		QVERIFY(shapingEnvAtt != nullptr);
		QCOMPARE(ParamPath::relativeToTrack(track, shapingEnvAtt), QStringLiteral("shaping.elcut.att"));

		// Human track-name alias + track-rename resilience on canonical @track:<uid>/...
		QCOMPARE(ParamPath::resolve(QStringLiteral("AcidLead/filter_cutoff")), cutoff1);
		track->setName(QStringLiteral("RenamedLead"));
		QCOMPARE(ParamPath::resolve(QStringLiteral("@track:%1/inst.waveforge.filter_cutoff").arg(uid)), cutoff1);
		QCOMPARE(ParamPath::resolve(QStringLiteral("RenamedLead/inst.waveforge.filter_cutoff")), cutoff1);

		// 3. Duplicate FX slot disambiguation (two Delay instances on the same track)
		EffectChain* fxChain = track->audioBusHandle()->effects();
		QVERIFY(fxChain != nullptr);
		Effect* delay0 = Effect::instantiate(QStringLiteral("delay"), fxChain, nullptr);
		Effect* delay1 = Effect::instantiate(QStringLiteral("delay"), fxChain, nullptr);
		QVERIFY2(delay0 != nullptr && delay1 != nullptr, "Delay effect plugin failed to instantiate");
		fxChain->appendEffect(delay0);
		fxChain->appendEffect(delay1);

		ParamPath::ensurePluginKeysDiscovered(delay0);
		ParamPath::ensurePluginKeysDiscovered(delay1);

		AutomatableModel* d0Wet = ParamPath::resolveRelativeToTrack(track, QStringLiteral("fx.0.delay.wet"), false);
		AutomatableModel* d1Wet = ParamPath::resolveRelativeToTrack(track, QStringLiteral("fx.1.delay.wet"), false);
		QVERIFY(d0Wet != nullptr && d1Wet != nullptr);
		QVERIFY2(d0Wet != d1Wet, "fx.0.delay.wet and fx.1.delay.wet must resolve to distinct Effect slots!");
		QCOMPARE(ParamPath::relativeToTrack(track, d0Wet), QStringLiteral("fx.0.delay.wet"));
		QCOMPARE(ParamPath::relativeToTrack(track, d1Wet), QStringLiteral("fx.1.delay.wet"));

		// Route a ModulatorRack LFO specifically to slot 1 (fx.1.delay.wet), clone the track,
		// and verify BOTH UID uniqueness AND that the cloned ModulatorRack binds to the CLONED track's slot 1!
		auto* rack = track->modulatorRack();
		const uint32_t lfoId = rack->addModulator(ModulatorType::Lfo);
		QVERIFY(rack->setRoute(lfoId, d1Wet, 0.45f, false));
		QCOMPARE(rack->routes().front().savedTargetParam, QStringLiteral("fx.1.delay.wet"));

		auto* clonedTrack = dynamic_cast<InstrumentTrack*>(track->clone());
		QVERIFY(clonedTrack != nullptr);
		QVERIFY2(clonedTrack->uid() != track->uid(), "Cloned track must receive a unique persistent UID!");
		AutomatableModel* clonedD0Wet = ParamPath::resolveRelativeToTrack(clonedTrack, QStringLiteral("fx.0.delay.wet"), false);
		AutomatableModel* clonedD1Wet = ParamPath::resolveRelativeToTrack(clonedTrack, QStringLiteral("fx.1.delay.wet"), false);
		QVERIFY(clonedD0Wet != nullptr && clonedD1Wet != nullptr);
		QVERIFY(clonedD1Wet != d1Wet);
		QCOMPARE(static_cast<int>(clonedTrack->modulatorRack()->routeCount()), 1);
		QCOMPARE(clonedTrack->modulatorRack()->routes().front().target.data(), clonedD1Wet);
		song->removeTrack(clonedTrack);
		delete clonedTrack;

		// 4. Preset switching on same instrument type (WaveForge -> WaveForge .xpf):
		//    - Sub-lane AutomationTrack + AutomationClip targeting inst.waveforge.filter_cutoff MUST survive & rebind!
		//    - Track volume AutomationClip (track.vol) MUST remain bound!
		//    - Track ModulatorRack MUST clear when loading a preset without <modulators> (user requirement #2)!
		AutomationTrack* cutoffLane = AutomationClip::ensureAutomationLaneForModel(
			cutoff1, track, true, TimePos(0), TimePos(2, 0));
		QVERIFY(cutoffLane != nullptr);
		QCOMPARE(cutoffLane->ownerTrack(), static_cast<Track*>(track));
		QCOMPARE(cutoffLane->targetModel(), cutoff1);
		QVERIFY(!cutoffLane->getClips().empty());
		auto* cutoffClip = dynamic_cast<AutomationClip*>(cutoffLane->getClips().front());
		QVERIFY(cutoffClip != nullptr);
		QCOMPARE(cutoffClip->firstObject(), cutoff1);

		AutomationTrack* volLane = AutomationClip::ensureAutomationLaneForModel(
			track->volumeModel(), track, true, TimePos(0), TimePos(2, 0));
		QVERIFY(volLane != nullptr);
		auto* volClip = dynamic_cast<AutomationClip*>(volLane->getClips().front());
		QVERIFY(volClip != nullptr);
		QCOMPARE(volClip->firstObject(), track->volumeModel());

		// Author a clean WaveForge .xpf preset file (no <modulators>) in a temporary directory
		QTemporaryDir tmpDir;
		QVERIFY(tmpDir.isValid());
		const QString presetPath = tmpDir.filePath(QStringLiteral("TestWaveForgePatch.xpf"));
		{
			auto* presetHelperTrack = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
			QVERIFY(presetHelperTrack != nullptr);
			presetHelperTrack->loadInstrument(QStringLiteral("waveforge"));
			AutomatableModel* helperCutoff = ParamPath::resolveRelativeToTrack(
				presetHelperTrack, QStringLiteral("inst.waveforge.filter_cutoff"), false);
			QVERIFY(helperCutoff != nullptr);
			helperCutoff->setValue(2400.0f);

			DataFile presetData(DataFile::Type::InstrumentTrackSettings);
			presetHelperTrack->savePreset(presetData, presetData.content());
			QVERIFY(presetData.writeFile(presetPath));

			song->removeTrack(presetHelperTrack);
			delete presetHelperTrack;
		}

		QPointer<AutomatableModel> oldCutoffGuard(cutoff1);
		QVERIFY( static_cast<int>(rack->modulatorCount()) > 0 );

		// Load the WaveForge .xpf preset onto `track`
		QVERIFY2(track->loadPresetFile(presetPath, true), "InstrumentTrack::loadPresetFile failed");
		QVERIFY2(oldCutoffGuard.isNull(), "Old WaveForge filter_cutoff model should have been destroyed on preset load");

		AutomatableModel* cutoff2 = ParamPath::resolveRelativeToTrack(
			track, QStringLiteral("inst.waveforge.filter_cutoff"), false);
		QVERIFY(cutoff2 != nullptr);
		QVERIFY(std::abs(cutoff2->value<float>() - 2400.0f) < 1.0f);

		// Requirement #1: AutomationClip & AutomationTrack sub-lane automatically rebound to the new WaveForge model!
		QCOMPARE(cutoffClip->firstObject(), cutoff2);
		QCOMPARE(cutoffLane->targetModel(), cutoff2);
		QCOMPARE(volClip->firstObject(), track->volumeModel());

		// Requirement #2: Loading a preset without <modulators> cleared the track's ModulatorRack!
		QCOMPARE(static_cast<int>(rack->modulatorCount()), 0);
		QCOMPARE(static_cast<int>(rack->routeCount()), 0);

		// 5. Switch to a DIFFERENT instrument type (TripleOscillator):
		//    - Track automation (track.vol) stays bound
		//    - WaveForge automation (inst.waveforge.filter_cutoff) safely unbinds without crashing
		//    - Legacy synth parameters auto-discover in ParamPath AND InstrumentCodeView
		//    - Switching BACK to WaveForge automatically re-attaches cutoffClip!
		Instrument* tri = track->loadInstrument(QStringLiteral("tripleoscillator"));
		QVERIFY(tri != nullptr);
		QCOMPARE(volClip->firstObject(), track->volumeModel());
		QVERIFY2(cutoffClip->objects().empty(),
			"WaveForge-specific automation clip must unbind cleanly while TripleOscillator is loaded");

		AutomatableModel* triVol0 = ParamPath::resolveRelativeToTrack(
			track, QStringLiteral("inst.tripleoscillator.vol0"), false);
		QVERIFY2(triVol0 != nullptr, "Auto-discovered legacy TripleOscillator param inst.tripleoscillator.vol0 missing");

		gui::InstrumentCodeView codeView(track);
		const QString exportedTriCode = codeView.exportConfigText(0, QString());
		QVERIFY2(exportedTriCode.contains(QStringLiteral("vol0")),
			qPrintable(QStringLiteral("InstrumentCodeView failed to list auto-discovered TripleOscillator params:\n%1")
				.arg(exportedTriCode)));

		// Switch back to WaveForge -> cutoffClip automatically heals and re-attaches!
		Instrument* wf3 = track->loadInstrument(QStringLiteral("waveforge"));
		QVERIFY(wf3 != nullptr);
		AutomatableModel* cutoff3 = ParamPath::resolveRelativeToTrack(
			track, QStringLiteral("inst.waveforge.filter_cutoff"), false);
		QVERIFY(cutoff3 != nullptr);
		QCOMPARE(cutoffClip->firstObject(), cutoff3);
		QCOMPARE(cutoffLane->targetModel(), cutoff3);

		song->clearProject();
	}
};

QTEST_MAIN(ModulatorTest)
#include "ModulatorTest.moc"
