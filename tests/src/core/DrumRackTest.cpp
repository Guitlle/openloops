/*
 * DrumRackTest.cpp - Unit & headless GUI tests for DrumRack 16-pad drum sampler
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
#include <QDir>
#include <QDomDocument>
#include <QFileInfo>
#include <QPixmap>
#include <QtTest>

#include <cmath>
#include <memory>
#include <vector>

#include "AudioEngine.h"
#include "ConfigManager.h"
#include "Engine.h"
#include "Instrument.h"
#include "InstrumentTrack.h"
#include "MidiClip.h"
#include "MidiFx.h"
#include "Note.h"
#include "NotePlayHandle.h"
#include "PluginFactory.h"
#include "PluginView.h"
#include "SampleFrame.h"
#include "Song.h"

#include <QLineEdit>
#include <QPushButton>
#include <set>

#include "Effect.h"
#include "EffectChain.h"
#include "EffectControlDialog.h"
#include "EffectControls.h"
#include "plugins/DrumRack/DrumRackDsp.h"
#include "plugins/Ps1Spu/Ps1SpuDsp.h"

using namespace lmms;

namespace
{

double rmsStereo(const std::vector<SampleFrame>& buf, int start, int count)
{
	double sum = 0.0;
	for (int i = start; i < start + count; ++i)
	{
		sum += static_cast<double>(buf[static_cast<size_t>(i)][0]) * buf[static_cast<size_t>(i)][0]
			+ static_cast<double>(buf[static_cast<size_t>(i)][1]) * buf[static_cast<size_t>(i)][1];
	}
	return std::sqrt(sum / std::max(1, count * 2));
}

std::vector<SampleFrame> makeToneSample(int frames, float freqHz, float sr = 44100.0f)
{
	std::vector<SampleFrame> s(static_cast<size_t>(frames));
	for (int i = 0; i < frames; ++i)
	{
		const float v = 0.5f * std::sin(2.0f * 3.14159265358979323846f * freqHz * static_cast<float>(i) / sr);
		s[static_cast<size_t>(i)][0] = v;
		s[static_cast<size_t>(i)][1] = v;
	}
	return s;
}

} // namespace

class DrumRackTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		qputenv("OPENLOOPS_DISABLE_RPC", "1");
		QDir::addSearchPath("plugins", QCoreApplication::applicationDirPath() + "/../plugins");
		ConfigManager::inst()->setValue("app", "configured", "1");
		ConfigManager::inst()->setValue("audioengine", "audiodev", "Dummy (no sound output)");
		Engine::init(true);
		getPluginFactory()->discoverPlugins();
	}

	void cleanupTestCase()
	{
		if (auto* song = Engine::getSong())
		{
			song->clearProject();
		}
		Engine::destroy();
	}

	void testDspTriggerPanPitchAndDecay()
	{
		constexpr float sr = 44100.0f;
		const auto sample = makeToneSample(4410, 440.0f, sr); // 100 ms
		DrumRackDsp::SampleView view{sample.data(), sample.size(), sr};

		// 1. Trigger with hard left pan
		DrumRackDsp dsp;
		DrumRackDsp::PadParams p;
		p.pan = -1.0f;
		dsp.triggerPad(0, 1.0f, 0.0f, 0, view, p, sr);
		QCOMPARE(dsp.activeVoiceCount(), 1);

		std::vector<SampleFrame> out(512);
		dsp.render(out.data(), 512, 1.0f);

		double sumL = 0.0;
		double sumR = 0.0;
		for (const auto& f : out)
		{
			sumL += std::abs(f[0]);
			sumR += std::abs(f[1]);
		}
		QVERIFY(sumL > 50.0);
		QVERIFY(sumR < 1e-4);

		// 2. Pitch +12 semitones doubles playback rate -> 4410 frames finishes in ~2205 frames
		dsp.reset();
		DrumRackDsp::PadParams pPitch;
		pPitch.pitchSemitones = 12.0f;
		dsp.triggerPad(1, 1.0f, 0.0f, 0, view, pPitch, sr);

		std::vector<SampleFrame> pitchBuf(2500);
		dsp.render(pitchBuf.data(), 2500, 1.0f);
		QCOMPARE(dsp.activeVoiceCount(), 0);
		QVERIFY(rmsStereo(pitchBuf, 0, 1000) > 0.1);
		QVERIFY(rmsStereo(pitchBuf, 2250, 200) < 1e-6);

		// 3. Short decay (30 ms) attenuates long sample smoothly
		dsp.reset();
		const auto longSample = makeToneSample(44100, 220.0f, sr);
		DrumRackDsp::SampleView longView{longSample.data(), longSample.size(), sr};
		DrumRackDsp::PadParams pDecay;
		pDecay.decayMs = 30.0f;
		dsp.triggerPad(2, 1.0f, 0.0f, 0, longView, pDecay, sr);

		std::vector<SampleFrame> decBuf(4096);
		dsp.render(decBuf.data(), 4096, 1.0f);
		const double earlyRms = rmsStereo(decBuf, 0, 256);
		const double lateRms = rmsStereo(decBuf, 3000, 512);
		QVERIFY(earlyRms > 0.15);
		QVERIFY(lateRms < earlyRms * 0.05);
	}

	void testDspChokeGroupAndVoiceStealing()
	{
		constexpr float sr = 44100.0f;
		const auto openHat = makeToneSample(22050, 4000.0f, sr);   // 500 ms
		const auto closedHat = makeToneSample(200, 8000.0f, sr);    // ~4.5 ms
		const auto kick = makeToneSample(22050, 80.0f, sr);         // 500 ms

		DrumRackDsp dsp;
		DrumRackDsp::PadParams openParams;
		openParams.chokeGroup = 1;
		DrumRackDsp::PadParams closedParams;
		closedParams.chokeGroup = 1;
		DrumRackDsp::PadParams kickParams;
		kickParams.chokeGroup = 0;

		// Trigger Open Hat (group 1) and Kick (group 0)
		dsp.triggerPad(10, 1.0f, 0.0f, 0, {openHat.data(), openHat.size(), sr}, openParams, sr);
		dsp.triggerPad(0, 1.0f, 0.0f, 0, {kick.data(), kick.size(), sr}, kickParams, sr);
		QCOMPARE(dsp.activeVoiceCount(), 2);

		std::vector<SampleFrame> block(256);
		dsp.render(block.data(), 256, 1.0f);

		// Now trigger Closed Hat (group 1) -> must choke Open Hat within ~3 ms (~132 frames) while Kick keeps playing
		dsp.triggerPad(6, 1.0f, 0.0f, 0, {closedHat.data(), closedHat.size(), sr}, closedParams, sr);
		dsp.render(block.data(), 256, 1.0f);
		dsp.render(block.data(), 256, 1.0f);

		// Both Open Hat (choked) and Closed Hat (200 frames) should be done; only Kick remains!
		QCOMPARE(dsp.activeVoiceCount(), 1);
		QVERIFY(rmsStereo(block, 0, 256) > 0.1);

		// Voice stealing stress test: trigger 48 simultaneous hits
		for (int i = 0; i < 48; ++i)
		{
			dsp.triggerPad(i % 16, 0.5f, 0.0f, 0, {kick.data(), kick.size(), sr}, kickParams, sr);
		}
		QCOMPARE(dsp.activeVoiceCount(), DrumRackDsp::kMaxVoices);
		dsp.render(block.data(), 256, 0.5f);
		for (const auto& f : block)
		{
			QVERIFY(std::isfinite(f[0]) && std::isfinite(f[1]));
		}
	}

	void testPluginInstantiationPlaybackSerializationAndGui()
	{
		auto* song = Engine::getSong();
		QVERIFY(song != nullptr);

		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		QVERIFY(track != nullptr);

		auto* inst = track->loadInstrument(QStringLiteral("drumrack"));
		QVERIFY2(inst != nullptr, "Failed to instantiate drumrack instrument plugin");
		QCOMPARE(inst->nodeName(), QStringLiteral("drumrack"));
		QVERIFY(inst->isSingleStreamed());

		// Load a real drum sample from repository data/samples/drums/kick01.ogg via loadFile
		QString samplePath;
		const QStringList candidates = {
			QDir::currentPath() + QStringLiteral("/data/samples/drums/kick01.ogg"),
			QStringLiteral(OPENLOOPS_CATALOG_PATH).section(QStringLiteral("/data/"), 0, 0)
				+ QStringLiteral("/data/samples/drums/kick01.ogg")
		};
		for (const auto& c : candidates)
		{
			if (QFileInfo::exists(c))
			{
				samplePath = c;
				break;
			}
		}
		QVERIFY2(!samplePath.isEmpty(), "Could not locate data/samples/drums/kick01.ogg");
		inst->loadFile(samplePath);

		// Trigger Pad 0 via MIDI note 36 (GM Kick) using NotePlayHandle
		Note kickNote(TimePos(48), TimePos(0), 36, DefaultVolume, DefaultPanning);
		auto* nph = NotePlayHandleManager::acquire(track, 0, 1024, kickNote);
		std::vector<SampleFrame> buf(static_cast<size_t>(Engine::audioEngine()->framesPerPeriod()));

		inst->playNote(nph, buf.data());
		inst->play(buf.data());
		const double rms1 = rmsStereo(buf, 0, static_cast<int>(buf.size()));
		inst->play(buf.data());
		const double rms2 = rmsStereo(buf, 0, static_cast<int>(buf.size()));
		QVERIFY2(std::max(rms1, rms2) > 0.01, "Expected audible drum hit from MIDI note 36");

		inst->deleteNotePluginData(nph);
		NotePlayHandleManager::release(nph);

		// XML serialization round-trip
		QDomDocument doc;
		QDomElement root = doc.createElement(QStringLiteral("root"));
		QDomElement saved = inst->saveState(doc, root);
		QVERIFY(!saved.isNull());

		auto* track2 = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		QVERIFY(track2 != nullptr);
		auto* inst2 = track2->loadInstrument(QStringLiteral("drumrack"));
		QVERIFY(inst2 != nullptr);
		inst2->restoreState(saved);

		// Trigger restored instrument on note 36 and verify it also produces audio
		Note kickNote2(TimePos(48), TimePos(0), 36, DefaultVolume, DefaultPanning);
		auto* nph2 = NotePlayHandleManager::acquire(track2, 0, 1024, kickNote2);
		inst2->playNote(nph2, buf.data());
		inst2->play(buf.data());
		const double restoredRms1 = rmsStereo(buf, 0, static_cast<int>(buf.size()));
		inst2->play(buf.data());
		const double restoredRms2 = rmsStereo(buf, 0, static_cast<int>(buf.size()));
		QVERIFY2(std::max(restoredRms1, restoredRms2) > 0.01, "Restored DrumRack should play saved sample");
		inst2->deleteNotePluginData(nph2);
		NotePlayHandleManager::release(nph2);

		// Headless GUI smoke test
		std::unique_ptr<gui::PluginView> view(inst->createView(nullptr));
		QVERIFY(view != nullptr);
		view->resize(view->sizeHint());
		const QPixmap shot = view->grab();
		QVERIFY(!shot.isNull());
		QVERIFY(shot.width() >= 500 && shot.height() >= 350);

		song->clearProject();
	}

	void testEightBanksCuratedDefaultsAndLibraryLoader()
	{
		auto* song = Engine::getSong();
		QVERIFY(song != nullptr);

		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		QVERIFY(track != nullptr);

		auto* inst = track->loadInstrument(QStringLiteral("drumrack"));
		QVERIFY(inst != nullptr);

		// All 128 pads should have unique mnemonics and unique modulo-128 MIDI notes
		const QHash<QString, int> mnem = inst->customLiveCodeMnemonics();
		QCOMPARE(mnem.size(), 128);
		std::set<int> uniqueNotes;
		for (auto it = mnem.constBegin(); it != mnem.constEnd(); ++it)
		{
			QVERIFY(it.value() >= 0 && it.value() < 128);
			uniqueNotes.insert(it.value());
		}
		QCOMPARE(static_cast<int>(uniqueNotes.size()), 128);

		// Verify default curated mnemonics across Banks A, B, C, D, E, H
		QCOMPARE(mnem.value(QStringLiteral("bd"), -1), 36);
		QCOMPARE(mnem.value(QStringLiteral("taik"), -1), 36 + 16 + 11);  // Bank B Pad 12 = 63
		QCOMPARE(mnem.value(QStringLiteral("cpbg"), -1), 36 + 32);       // Bank C Pad 1 = 68
		QCOMPARE(mnem.value(QStringLiteral("swp"), -1), 36 + 48);        // Bank D Pad 1 = 84
		QCOMPARE(mnem.value(QStringLiteral("e1"), -1), 36 + 64);         // Bank E Pad 1 = 100
		QCOMPARE(mnem.value(QStringLiteral("h16"), -1), (36 + 127) % 128); // Bank H Pad 16 = 35

		auto triggerAndMeasureRms = [&](int midiKey) -> double {
			Note note(TimePos(48), TimePos(0), midiKey, DefaultVolume, DefaultPanning);
			auto* nph = NotePlayHandleManager::acquire(track, 0, 1024, note);
			std::vector<SampleFrame> buf(static_cast<size_t>(Engine::audioEngine()->framesPerPeriod()));
			double peakRms = 0.0;
			inst->playNote(nph, buf.data());
			for (int b = 0; b < 4; ++b)
			{
				inst->play(buf.data());
				peakRms = std::max(peakRms, rmsStereo(buf, 0, static_cast<int>(buf.size())));
			}
			inst->deleteNotePluginData(nph);
			NotePlayHandleManager::release(nph);
			return peakRms;
		};

		// Curated Banks A, B, C, D should produce audible sound out of the box
		QVERIFY2(triggerAndMeasureRms(36) > 0.005, "Bank A (bd) should be loaded by default");
		QVERIFY2(triggerAndMeasureRms(63) > 0.005, "Bank B (taik) should be loaded by default");
		QVERIFY2(triggerAndMeasureRms(68) > 0.005, "Bank C (cpbg) should be loaded by default");
		QVERIFY2(triggerAndMeasureRms(84) > 0.005, "Bank D (swp) should be loaded by default");

		// Wait for voices to settle / drain and verify Bank E (e1 = 100) is empty by default
		// Use a fresh DrumRack so lingering Bank D sweep tail doesn't affect silence check
		auto* trackE = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		auto* instE = trackE->loadInstrument(QStringLiteral("drumrack"));
		QVERIFY(instE != nullptr);
		auto triggerE = [&](int midiKey) -> double {
			Note note(TimePos(48), TimePos(0), midiKey, DefaultVolume, DefaultPanning);
			auto* nph = NotePlayHandleManager::acquire(trackE, 0, 1024, note);
			std::vector<SampleFrame> buf(static_cast<size_t>(Engine::audioEngine()->framesPerPeriod()));
			double peakRms = 0.0;
			instE->playNote(nph, buf.data());
			for (int b = 0; b < 3; ++b)
			{
				instE->play(buf.data());
				peakRms = std::max(peakRms, rmsStereo(buf, 0, static_cast<int>(buf.size())));
			}
			instE->deleteNotePluginData(nph);
			NotePlayHandleManager::release(nph);
			return peakRms;
		};

		QVERIFY2(triggerE(100) < 1e-6, "Bank E Pad 1 should be empty by default");

		// Load TR-808 (libraryId 6) into Bank E (bankIndex 4)
		bool loadedOk = false;
		QVERIFY(QMetaObject::invokeMethod(instE, "loadBankLibrary", Qt::DirectConnection,
			Q_RETURN_ARG(bool, loadedOk), Q_ARG(int, 4), Q_ARG(int, 6)));
		QVERIFY(loadedOk);
		QVERIFY2(triggerE(100) > 0.005, "Bank E Pad 1 should play TR-808 Kick after loadBankLibrary");

		// Clear Bank E (libraryId 14)
		bool clearedOk = false;
		QVERIFY(QMetaObject::invokeMethod(instE, "loadBankLibrary", Qt::DirectConnection,
			Q_RETURN_ARG(bool, clearedOk), Q_ARG(int, 4), Q_ARG(int, 14)));
		QVERIFY(clearedOk);
		// Drain any prior tail
		std::vector<SampleFrame> drainBuf(static_cast<size_t>(Engine::audioEngine()->framesPerPeriod()));
		for (int b = 0; b < 80; ++b) { instE->play(drainBuf.data()); }
		QVERIFY2(triggerE(100) < 1e-6, "Bank E Pad 1 should be silent after Clear Bank");

		// Load Jungle / DnB starter kit (kitIndex 3 -> libraryId 13) into Bank A
		bool dnbOk = false;
		QVERIFY(QMetaObject::invokeMethod(instE, "loadStarterKit", Qt::DirectConnection,
			Q_RETURN_ARG(bool, dnbOk), Q_ARG(int, 3)));
		QVERIFY(dnbOk);

		song->clearProject();
	}

	void testMnemonicsValidationXmlAndLiveCodeIntegration()
	{
		auto* song = Engine::getSong();
		QVERIFY(song != nullptr);

		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		QVERIFY(track != nullptr);
		auto* inst = track->loadInstrument(QStringLiteral("drumrack"));
		QVERIFY(inst != nullptr);

		auto setMnem = [&](int padIdx, const QString& tok) -> bool {
			bool ok = false;
			QMetaObject::invokeMethod(inst, "setPadMnemonicInvokable", Qt::DirectConnection,
				Q_RETURN_ARG(bool, ok), Q_ARG(int, padIdx), Q_ARG(QString, tok));
			return ok;
		};
		auto validateMnem = [&](int padIdx, const QString& tok) -> QString {
			QString err;
			QMetaObject::invokeMethod(inst, "validatePadMnemonic", Qt::DirectConnection,
				Q_RETURN_ARG(QString, err), Q_ARG(int, padIdx), Q_ARG(QString, tok));
			return err;
		};

		// Valid rename on Bank E Pad 1 (pad 64: "e1" -> "sub_boom")
		QVERIFY(validateMnem(64, QStringLiteral("sub_boom")).isEmpty());
		QVERIFY(setMnem(64, QStringLiteral("SUB_BOOM"))); // normalized to lowercase
		const QHash<QString, int> afterRename = inst->customLiveCodeMnemonics();
		QCOMPARE(afterRename.value(QStringLiteral("sub_boom"), -1), 100);
		QVERIFY(!afterRename.contains(QStringLiteral("e1")));

		// Duplicate rejection (same bank & cross-bank, case-insensitive)
		QVERIFY(!validateMnem(65, QStringLiteral("sub_boom")).isEmpty());
		QVERIFY(!setMnem(65, QStringLiteral("sub_boom")));
		QVERIFY(!setMnem(65, QStringLiteral("SUB_BOOM")));
		QVERIFY(!setMnem(65, QStringLiteral("bd")));
		QVERIFY(!setMnem(65, QStringLiteral("taik")));

		// Reserved & malformed token rejection
		const QStringList badTokens = {
			QString(), QStringLiteral("x"), QStringLiteral("r"), QStringLiteral("a"),
			QStringLiteral("rest"), QStringLiteral("none"), QStringLiteral("off"),
			QStringLiteral("bb"), QStringLiteral("bb3"), QStringLiteral("eb4"), QStringLiteral("fs2"),
			QStringLiteral("123"), QStringLiteral("bad-tok"), QStringLiteral("too_long_token_123")
		};
		for (const QString& bad : badTokens)
		{
			QVERIFY2(!validateMnem(65, bad).isEmpty(), qPrintable(QStringLiteral("Expected rejection for: %1").arg(bad)));
			QVERIFY2(!setMnem(65, bad), qPrintable(QStringLiteral("Expected setPadMnemonic failure for: %1").arg(bad)));
		}

		// XML save/load round-trip preserves custom mnemonic
		QDomDocument doc;
		QDomElement root = doc.createElement(QStringLiteral("root"));
		QDomElement saved = inst->saveState(doc, root);
		auto* track2 = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		auto* inst2 = track2->loadInstrument(QStringLiteral("drumrack"));
		inst2->restoreState(saved);
		const QHash<QString, int> restoredMap = inst2->customLiveCodeMnemonics();
		QCOMPARE(restoredMap.value(QStringLiteral("sub_boom"), -1), 100);
		QCOMPARE(restoredMap.value(QStringLiteral("taik"), -1), 63);
		QCOMPARE(restoredMap.value(QStringLiteral("swp"), -1), 84);

		// Live-Code (</>) MidiClip compilation & bake using Bank A, B, D and custom Bank E mnemonics
		auto* clip = new MidiClip(track2);
		MidiFxDeviceConfig cfg;
		cfg.type = MidiFxType::Pattern;
		cfg.patternNotes = QStringLiteral("bd ~ taik ~ | swp ~ sub_boom ~");
		cfg.patternRate = 5; // 1 Bar cycle
		cfg.patternScale = 13; // Chromatic / Drums
		clip->setCodeMode(true);
		clip->setCodeConfig(cfg, false);
		QVERIFY2(clip->codeDiagnostics().valid, qPrintable(clip->codeDiagnostics().error));

		const std::vector<Note> baked = MidiFxChain::bakeStandaloneCodeConfig(
			cfg, DefaultTicksPerBar, 120.0, 44100.0, &restoredMap);
		std::set<int> bakedKeys;
		for (const Note& n : baked)
		{
			bakedKeys.insert(n.key());
		}
		QVERIFY2(bakedKeys.count(36) > 0, "Expected MIDI 36 (bd) in baked Live-Code pattern");
		QVERIFY2(bakedKeys.count(63) > 0, "Expected MIDI 63 (taik) in baked Live-Code pattern");
		QVERIFY2(bakedKeys.count(84) > 0, "Expected MIDI 84 (swp) in baked Live-Code pattern");
		QVERIFY2(bakedKeys.count(100) > 0, "Expected MIDI 100 (sub_boom) in baked Live-Code pattern");

		// Optional visual verification screenshot capture when env var is set
		const QString shotDir = qEnvironmentVariable("OPENLOOPS_DRUMRACK_SHOT_DIR");
		if (!shotDir.isEmpty())
		{
			std::unique_ptr<gui::PluginView> view(inst2->createView(nullptr));
			QVERIFY(view != nullptr);
			view->resize(view->sizeHint());
			view->show();
			QApplication::processEvents();
			view->grab().save(shotDir + QStringLiteral("/drumrack_8bank_a.png"));

			// Switch to Bank B by clicking button "B·"
			for (auto* btn : view->findChildren<QPushButton*>())
			{
				if (btn->text().startsWith(QLatin1Char('B')) && btn->isCheckable())
				{
					btn->click();
					QApplication::processEvents();
					break;
				}
			}
			view->grab().save(shotDir + QStringLiteral("/drumrack_8bank_b.png"));
		}

		song->clearProject();
	}

	void testPadSamplerFeaturesAndBreakSlicing()
	{
		// 1. DSP unit tests: Start/End trim, Reverse, Gate release, Bipolar Filter
		constexpr float sr = 44100.0f;
		// Build a 1000-frame ramp sample (0.0 -> 1.0) so forward vs reverse is unmistakable
		std::vector<SampleFrame> ramp(1000);
		for (int i = 0; i < 1000; ++i)
		{
			const float v = static_cast<float>(i) / 1000.0f;
			ramp[static_cast<size_t>(i)][0] = v;
			ramp[static_cast<size_t>(i)][1] = v;
		}
		DrumRackDsp::SampleView view{ramp.data(), ramp.size(), sr};

		// Reverse playback within [0.2, 0.8] -> starts high (~0.8) and descends toward ~0.2
		DrumRackDsp dsp;
		DrumRackDsp::PadParams revP;
		revP.startNorm = 0.2f;
		revP.endNorm = 0.8f;
		revP.reverse = true;
		dsp.triggerPad(0, 1.0f, 0.0f, 0, view, revP, sr);
		std::vector<SampleFrame> revOut(600);
		dsp.render(revOut.data(), 600, 1.0f);
		const double earlyRev = rmsStereo(revOut, 80, 120);
		const double lateRev = rmsStereo(revOut, 380, 120);
		QVERIFY2(earlyRev > lateRev * 1.3, "Reverse ramp should be louder near start than end");

		// Gate mode stops voice shortly after releasePad
		dsp.reset();
		const auto longTone = makeToneSample(44100, 440.0f, sr);
		DrumRackDsp::SampleView toneView{longTone.data(), longTone.size(), sr};
		DrumRackDsp::PadParams gateP;
		gateP.gateMode = true;
		dsp.triggerPad(1, 1.0f, 0.0f, 0, toneView, gateP, sr);
		QCOMPARE(dsp.activeVoiceCount(), 1);
		std::vector<SampleFrame> blk(512);
		dsp.render(blk.data(), 512, 1.0f);
		QCOMPARE(dsp.activeVoiceCount(), 1);
		dsp.releasePad(1, sr);
		dsp.render(blk.data(), 512, 1.0f); // 5 ms release = ~220 frames -> finishes inside 512 frames
		QCOMPARE(dsp.activeVoiceCount(), 0);

		// Bipolar LP filter (-0.85) heavily attenuates 8 kHz tone compared to unfiltered
		dsp.reset();
		const auto hiTone = makeToneSample(4096, 8000.0f, sr);
		DrumRackDsp::SampleView hiView{hiTone.data(), hiTone.size(), sr};
		DrumRackDsp::PadParams dryP;
		dsp.triggerPad(2, 1.0f, 0.0f, 0, hiView, dryP, sr);
		std::vector<SampleFrame> dryOut(1024);
		dsp.render(dryOut.data(), 1024, 1.0f);
		const double dryRms = rmsStereo(dryOut, 256, 512);

		dsp.reset();
		DrumRackDsp::PadParams lpP;
		lpP.filterTilt = -0.85f;
		dsp.triggerPad(2, 1.0f, 0.0f, 0, hiView, lpP, sr);
		std::vector<SampleFrame> lpOut(1024);
		dsp.render(lpOut.data(), 1024, 1.0f);
		const double lpRms = rmsStereo(lpOut, 256, 512);
		QVERIFY2(lpRms < dryRms * 0.2, "LP filter should strongly attenuate 8 kHz sine");

		// 2. Integration: Slice factory Jungle Break (168 BPM) into Bank E (bankIndex 4)
		auto* song = Engine::getSong();
		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		auto* inst = track->loadInstrument(QStringLiteral("drumrack"));
		QVERIFY(inst != nullptr);

		bool slicedOk = false;
		QVERIFY(QMetaObject::invokeMethod(inst, "sliceFactoryBreakIntoBank", Qt::DirectConnection,
			Q_RETURN_ARG(bool, slicedOk), Q_ARG(int, 4), Q_ARG(int, 0)));
		QVERIFY2(slicedOk, "Expected Jungle Break (168 BPM) to slice cleanly into Bank E");

		// Verify Bank E pads (MIDI 100..115) produce audible audio
		int audibleSlices = 0;
		for (int s = 0; s < 16; ++s)
		{
			Note note(TimePos(48), TimePos(0), 100 + s, DefaultVolume, DefaultPanning);
			auto* nph = NotePlayHandleManager::acquire(track, 0, 1024, note);
			std::vector<SampleFrame> buf(static_cast<size_t>(Engine::audioEngine()->framesPerPeriod()));
			double pk = 0.0;
			inst->playNote(nph, buf.data());
			for (int b = 0; b < 4; ++b)
			{
				inst->play(buf.data());
				pk = std::max(pk, rmsStereo(buf, 0, static_cast<int>(buf.size())));
			}
			inst->deleteNotePluginData(nph);
			NotePlayHandleManager::release(nph);
			if (pk > 0.002) { ++audibleSlices; }
		}
		QVERIFY2(audibleSlices >= 12, qPrintable(QStringLiteral("Expected >=12 audible break slices, got %1").arg(audibleSlices)));

		song->clearProject();
	}

	void testPs1SpuDspAndPlugin()
	{
		// 1. DSP test: Gaussian rate crunch + ADPCM grit + 22 kHz SPU Hall reverb tail + Phase Wide
		constexpr float sr = 44100.0f;
		Ps1SpuDsp dsp;
		Ps1SpuDsp::Params p;
		p.clockHz = 22050.0f;
		p.adpcmGrit = 0.5f;
		p.spaceMode = Ps1SpuSpaceMode::Hall;
		p.spaceMix = 0.5f;
		p.spaceDecay = 0.7f;
		p.phaseWide = true;

		// Feed a 512-sample burst, then 4096 samples of silence -> must produce finite reverb tail
		std::vector<SampleFrame> burst = makeToneSample(512, 440.0f, sr);
		const float pkIn = dsp.processBlock(burst.data(), 512, sr, p);
		QVERIFY(pkIn > 0.05f && std::isfinite(pkIn));

		std::vector<SampleFrame> tail(4096, SampleFrame{0.0f, 0.0f});
		const float pkTail = dsp.processBlock(tail.data(), 4096, sr, p);
		QVERIFY2(pkTail > 0.002f && std::isfinite(pkTail), "Expected audible 22 kHz SPU Hall reverb tail");
		for (const auto& f : tail)
		{
			QVERIFY(std::isfinite(f[0]) && std::isfinite(f[1]));
		}

		// Test all 6 Space modes (Off, Room, Studio, Hall, SpaceEcho, Delay) for stability & finiteness
		for (int m = 0; m <= 5; ++m)
		{
			dsp.reset();
			p.spaceMode = static_cast<Ps1SpuSpaceMode>(m);
			std::vector<SampleFrame> blk = makeToneSample(1024, 330.0f, sr);
			const float pk = dsp.processBlock(blk.data(), 1024, sr, p);
			QVERIFY(std::isfinite(pk) && pk < 4.1f);
		}

		// 2. Plugin instantiation, preset invocation & headless GUI smoke test
		EffectChain chain(nullptr);
		std::unique_ptr<Effect> fx(Effect::instantiate("ps1spu", &chain, nullptr));
		QVERIFY2(fx != nullptr, "Failed to instantiate ps1spu effect plugin");
		QVERIFY(fx->controls() != nullptr);

		// Apply preset 2 (Wipeout Pad Hall)
		QVERIFY(QMetaObject::invokeMethod(fx->controls(), "applyPreset", Qt::DirectConnection, Q_ARG(int, 2)));

		const f_cnt_t fpp = Engine::audioEngine()->framesPerPeriod();
		AudioBuffer ab(fpp, 2);
		ab.allocateInterleavedBuffer();
		auto frames = ab.interleavedBuffer().asSampleFrames();
		for (f_cnt_t i = 0; i < fpp; ++i)
		{
			const float v = 0.5f * std::sin(2.0f * 3.14159265358979323846f * 440.0f * static_cast<float>(i) / sr);
			frames[static_cast<size_t>(i)] = SampleFrame{v, v};
		}
		ab.assumeNonSilent(0);
		ab.assumeNonSilent(1);
		fx->processAudioBuffer(ab);
		double sumSq = 0.0;
		for (f_cnt_t i = 0; i < fpp; ++i)
		{
			const float s = frames[static_cast<size_t>(i)][0];
			sumSq += static_cast<double>(s) * static_cast<double>(s);
		}
		QVERIFY(std::sqrt(sumSq / static_cast<double>(fpp)) > 0.01);

		std::unique_ptr<gui::EffectControlDialog> dlg(fx->controls()->createView());
		QVERIFY(dlg != nullptr);
		dlg->resize(dlg->sizeHint());
		const QPixmap shot = dlg->grab();
		QVERIFY(!shot.isNull());
		QVERIFY(shot.width() >= 400 && shot.height() >= 180);

		const QString shotDir = qEnvironmentVariable("OPENLOOPS_DRUMRACK_SHOT_DIR");
		if (!shotDir.isEmpty())
		{
			shot.save(shotDir + QStringLiteral("/ps1_spu_fx.png"));
		}
	}
};

QTEST_MAIN(DrumRackTest)
#include "DrumRackTest.moc"
