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
#include "Note.h"
#include "NotePlayHandle.h"
#include "PluginFactory.h"
#include "PluginView.h"
#include "SampleFrame.h"
#include "Song.h"

#include "plugins/DrumRack/DrumRackDsp.h"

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
};

QTEST_MAIN(DrumRackTest)
#include "DrumRackTest.moc"
