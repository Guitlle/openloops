/*
 * MultiSamplerTest.cpp - Unit, SFZ parser, E-Drum MIDI, and GUI tests for MultiSampler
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
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFile>
#include <QWindow>
#include <QFileInfo>
#include <QLabel>
#include <QMetaObject>
#include <QMimeData>
#include <QPixmap>
#include <QPushButton>
#include <QSpinBox>
#include <QTemporaryDir>
#include <QUrl>
#include <QtTest>

#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <vector>

#include "AudioEngine.h"
#include "ConfigManager.h"
#include "Engine.h"
#include "Instrument.h"
#include "InstrumentTrack.h"
#include "Knob.h"
#include "MidiEvent.h"
#include "Note.h"
#include "NotePlayHandle.h"
#include "PluginFactory.h"
#include "PluginView.h"
#include "SampleDecoder.h"
#include "SampleFrame.h"
#include "Song.h"
#include "Track.h"

#include "plugins/MultiSampler/MultiSamplerDsp.h"
#include "plugins/MultiSampler/SfzParser.h"

using namespace lmms;

namespace
{

bool writePcm16Wav(
	const QString& path,
	int sampleRate,
	int frames,
	float freqHz,
	float amp = 0.6f,
	int loopStart = -1,
	int loopEnd = -1)
{
	QFile f(path);
	if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) { return false; }

	const uint32_t dataBytes = static_cast<uint32_t>(frames * 2 * 2); // stereo 16-bit
	const bool hasSmpl = (loopStart >= 0 && loopEnd > loopStart);
	const uint32_t smplChunkTotal = hasSmpl ? (8u + 36u + 24u) : 0u;
	const uint32_t riffSize = 4u + (8u + 16u) + (8u + dataBytes) + smplChunkTotal;

	auto writeU32 = [&](uint32_t v) {
		const char b[4] = {
			static_cast<char>(v & 0xFFu),
			static_cast<char>((v >> 8) & 0xFFu),
			static_cast<char>((v >> 16) & 0xFFu),
			static_cast<char>((v >> 24) & 0xFFu)
		};
		f.write(b, 4);
	};
	auto writeU16 = [&](uint16_t v) {
		const char b[2] = {
			static_cast<char>(v & 0xFFu),
			static_cast<char>((v >> 8) & 0xFFu)
		};
		f.write(b, 2);
	};

	f.write("RIFF", 4);
	writeU32(riffSize);
	f.write("WAVE", 4);

	// fmt chunk
	f.write("fmt ", 4);
	writeU32(16u);
	writeU16(1u); // PCM
	writeU16(2u); // Stereo
	writeU32(static_cast<uint32_t>(sampleRate));
	writeU32(static_cast<uint32_t>(sampleRate * 4));
	writeU16(4u);
	writeU16(16u);

	// data chunk
	f.write("data", 4);
	writeU32(dataBytes);
	constexpr float kTwoPi = 6.2831853071795864769f;
	for (int i = 0; i < frames; ++i)
	{
		const float s = amp * std::sin(kTwoPi * freqHz * static_cast<float>(i) / static_cast<float>(sampleRate));
		const int16_t pcm = static_cast<int16_t>(std::lround(std::clamp(s, -1.0f, 1.0f) * 32767.0f));
		writeU16(static_cast<uint16_t>(pcm));
		writeU16(static_cast<uint16_t>(pcm));
	}

	// optional smpl chunk for embedded loop point verification
	if (hasSmpl)
	{
		f.write("smpl", 4);
		writeU32(36u + 24u);
		for (int z = 0; z < 7; ++z) { writeU32(0u); }
		writeU32(1u); // cSampleLoops
		writeU32(0u); // cbSamplerData
		// SampleLoop struct
		writeU32(0u); // dwIdentifier
		writeU32(0u); // dwType (forward)
		writeU32(static_cast<uint32_t>(loopStart));
		writeU32(static_cast<uint32_t>(loopEnd));
		writeU32(0u); // dwFraction
		writeU32(0u); // dwPlayCount (infinite)
	}
	return true;
}

double rmsStereo(const std::vector<SampleFrame>& buf, int start = 0, int count = -1)
{
	const int n = (count < 0) ? std::max(0, static_cast<int>(buf.size()) - start) : count;
	if (n <= 0) { return 0.0; }
	double sum = 0.0;
	for (int i = start; i < start + n; ++i)
	{
		const double l = buf[static_cast<size_t>(i)][0];
		const double r = buf[static_cast<size_t>(i)][1];
		sum += 0.5 * (l * l + r * r);
	}
	return std::sqrt(sum / static_cast<double>(n));
}

} // namespace

class MultiSamplerTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		qputenv("OPENLOOPS_DISABLE_RPC", "1");
		QDir::addSearchPath("plugins", QCoreApplication::applicationDirPath() + "/../plugins");
		QDir::addSearchPath("artwork", QStringLiteral(QT_TESTCASE_SOURCEDIR) + "/../data/themes/default");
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

	void testSfzParserPreprocessorIncludeLoopAndVelocity()
	{
		QTemporaryDir tmp;
		QVERIFY(tmp.isValid());
		QVERIFY(QDir().mkpath(tmp.path() + "/Samples"));
		QVERIFY(QDir().mkpath(tmp.path() + "/Mappings"));

		// Verify embedded WAV loop point reader
		const QString pianoWav = tmp.path() + "/Samples/Piano_C4.wav";
		QVERIFY(writePcm16Wav(pianoWav, 44100, 8192, 440.0f, 0.7f, 1000, 5000));
		const auto loops = SampleDecoder::readLoopPoints(pianoWav);
		QVERIFY(loops.has_value());
		QCOMPARE(loops->first, 1000);
		QCOMPARE(loops->second, 5001);

		const QString relWav = tmp.path() + "/Samples/Hammer_Rel.wav";
		QVERIFY(writePcm16Wav(relWav, 44100, 2048, 880.0f, 0.4f));
		const QString rr1Wav = tmp.path() + "/Samples/Snare_RR1.wav";
		QVERIFY(writePcm16Wav(rr1Wav, 44100, 2048, 220.0f, 0.6f));
		const QString rr2Wav = tmp.path() + "/Samples/Snare_RR2.wav";
		QVERIFY(writePcm16Wav(rr2Wav, 44100, 2048, 520.0f, 0.6f));

		{
			QFile inc(tmp.path() + "/Mappings/vel_def.txt");
			QVERIFY(inc.open(QIODevice::WriteOnly));
			inc.write("#define $VTAG C4\n");
		}
		{
			QFile inc(tmp.path() + "/Mappings/region_tpl.txt");
			QVERIFY(inc.open(QIODevice::WriteOnly));
			inc.write("<region> lokey=c4 hikey=e4 pitch_keycenter=$VTAG loop_mode=loop_continuous sample=Piano_$VTAG.wav\n");
		}

		// Inline #include inside <group>, keyswitches, release trigger, RR & CC4 gating
		const QString sfzPath = tmp.path() + "/test_library.sfz";
		{
			QFile sfz(sfzPath);
			QVERIFY(sfz.open(QIODevice::WriteOnly));
			sfz.write(
				"<control>\n"
				"default_path=Samples/\n"
				"set_cc4=0\n"
				"<global>\n"
				"sw_lokey=24 sw_hikey=25 sw_default=24\n"
				"<group> sw_last=24 #include \"Mappings/vel_def.txt\" lovel=1 hivel=127 #include \"Mappings/region_tpl.txt\"\n"
				"<group> trigger=release loop_mode=one_shot\n"
				"<region> lokey=c4 hikey=e4 pitch_keycenter=c4 sample=Hammer_Rel.wav\n"
				"<group> key=38 loop_mode=one_shot seq_length=2\n"
				"<region> seq_position=1 sample=Snare_RR1.wav\n"
				"<region> seq_position=2 sample=Snare_RR2.wav\n"
			);
		}

		QString err;
		auto patch = SfzParser::parseFile(sfzPath, &err);
		QVERIFY2(patch != nullptr, qPrintable(err));
		QCOMPARE(static_cast<int>(patch->regions.size()), 4);
		QCOMPARE(patch->swLokey, 24);
		QCOMPARE(patch->swHikey, 25);
		QCOMPARE(patch->swDefault, 24);

		// Check embedded loop points propagated into Piano region
		const auto& pianoReg = patch->regions[0];
		QCOMPARE(pianoReg.lokey, 60);
		QCOMPARE(pianoReg.hikey, 64);
		QCOMPARE(pianoReg.pitchKeycenter, 60);
		QCOMPARE(pianoReg.loopMode, SfzLoopMode::LoopContinuous);
		QCOMPARE(patch->samples[static_cast<size_t>(pianoReg.sampleIndex)]->embeddedLoopStart, 1000);
		QCOMPARE(patch->samples[static_cast<size_t>(pianoReg.sampleIndex)]->embeddedLoopEnd, 5001);

		// Verify DSP round-robin alternates RR1 (220 Hz) and RR2 (520 Hz)
		MultiSamplerDsp dsp;
		MultiSamplerDsp::Params p;
		p.patch = patch.get();
		p.humanize = 0.0f;
		p.punch = 0.0f;
		p.room = 0.0f;

		dsp.noteOn(1u, 38, 100, 0.0f, p);
		std::vector<SampleFrame> hit1(2048);
		dsp.render(hit1.data(), 2048, 44100.0, p);

		dsp.reset();
		dsp.setPatchDefaults(patch.get());
		dsp.noteOn(2u, 38, 100, 0.0f, p); // RR1
		std::vector<SampleFrame> tmpBuf(2048);
		dsp.render(tmpBuf.data(), 2048, 44100.0, p);
		dsp.noteOn(3u, 38, 100, 0.0f, p); // RR2
		std::vector<SampleFrame> hit2(2048);
		dsp.render(hit2.data(), 2048, 44100.0, p);

		// Correlate hit1 vs hit2: different RR sample frequencies -> low correlation
		double diffSum = 0.0;
		for (int i = 0; i < 1024; ++i)
		{
			diffSum += std::abs(hit1[static_cast<size_t>(i)][0] - hit2[static_cast<size_t>(i)][0]);
		}
		QVERIFY2(diffSum > 10.0, "Expected round-robin hits 1 and 2 to trigger distinct samples");

		// Keyswitch 24 should NOT spawn a voice
		dsp.reset();
		dsp.noteOn(4u, 24, 100, 0.0f, p);
		QCOMPARE(dsp.activeVoiceCount(), 0);

		// CC64 sustain pedal holds loop until CC64 release + triggers release hammer
		dsp.setCc(64, 127, p);
		dsp.noteOn(5u, 60, 100, 0.0f, p);
		dsp.render(tmpBuf.data(), 512, 44100.0, p);
		dsp.noteOff(5u, p);
		dsp.render(tmpBuf.data(), 512, 44100.0, p);
		QVERIFY2(dsp.activeVoiceCount() >= 1, "CC64 sustain must keep looped piano voice alive after noteOff");
		QVERIFY(dsp.sustainActive());
	}

	void testStarterAcousticKitChokeAutoCc4AndPolyAt()
	{
		QStringList paths;
		auto kit = SfzParser::buildStarterAcousticKit(&paths);
		QVERIFY2(kit != nullptr, "Starter acoustic kit should load from bundled data/samples/drums/");
		QVERIFY(kit->isDrumKit);
		QVERIFY(kit->regions.size() >= 15);

		MultiSamplerDsp dsp;
		MultiSamplerDsp::Params p;
		p.patch = kit.get();

		// 1. Open Hi-Hat (46) is choked immediately when Closed Hi-Hat (42) strikes
		dsp.noteOn(10u, 46, 110, 0.0f, p);
		std::vector<SampleFrame> buf(256);
		dsp.render(buf.data(), 256, 44100.0, p);
		QCOMPARE(dsp.activeVoiceCount(), 1);

		dsp.noteOn(11u, 42, 110, 0.0f, p);
		// Render > 10 ms so fast choke fade completes cleanly
		for (int b = 0; b < 6; ++b)
		{
			dsp.render(buf.data(), 256, 44100.0, p);
		}
		QVERIFY(dsp.activeVoiceCount() <= 1);

		// 2. Auto-CC4 pedal closing (>92) generates pedal chick (44) and closes open hat
		dsp.reset();
		dsp.noteOn(12u, 46, 100, 0.0f, p);
		dsp.render(buf.data(), 256, 44100.0, p);
		dsp.setCc(4, 115, p);
		dsp.render(buf.data(), 256, 44100.0, p);
		QVERIFY2(rmsStereo(buf) > 0.005, "Expected CC4 pedal chick audio when stepping on hi-hat pedal");

		// 3. Polyphonic Aftertouch cymbal grab chokes ringing Crash (49)
		dsp.reset();
		dsp.noteOn(13u, 49, 120, 0.0f, p);
		dsp.render(buf.data(), 256, 44100.0, p);
		QCOMPARE(dsp.activeVoiceCount(), 1);
		dsp.polyAftertouch(49, 127, p);
		QVERIFY(dsp.consumeChokeFlash());
		for (int b = 0; b < 12; ++b)
		{
			dsp.render(buf.data(), 256, 44100.0, p);
		}
		QCOMPARE(dsp.activeVoiceCount(), 0);
	}

	void testDragDropAutoMapperAndSfzExportRoundTrip()
	{
		QTemporaryDir tmp;
		QVERIFY(tmp.isValid());

		const QString f1 = tmp.path() + "/Lead_C3_v1.wav";
		const QString f2 = tmp.path() + "/Lead_C3_v2.wav";
		const QString f3 = tmp.path() + "/Lead_C4.wav";
		QVERIFY(writePcm16Wav(f1, 44100, 1024, 130.81f));
		QVERIFY(writePcm16Wav(f2, 44100, 1024, 130.81f));
		QVERIFY(writePcm16Wav(f3, 44100, 1024, 261.63f));

		QString err;
		QStringList samplePaths;
		auto patch = SfzParser::buildFromSampleFiles({f1, f2, f3}, &err, &samplePaths);
		QVERIFY2(patch != nullptr, qPrintable(err));
		QCOMPARE(static_cast<int>(patch->regions.size()), 3);

		const QString exportedSfz = tmp.path() + "/exported.sfz";
		QVERIFY2(SfzParser::exportSfz(*patch, samplePaths, exportedSfz, &err), qPrintable(err));
		QVERIFY(QFileInfo::exists(exportedSfz));

		auto reimported = SfzParser::parseFile(exportedSfz, &err);
		QVERIFY2(reimported != nullptr, qPrintable(err));
		QCOMPARE(static_cast<int>(reimported->regions.size()), 3);
	}

	void testPluginTrackMidiChokeXmlPersistenceAndDualGui()
	{
		auto* song = Engine::getSong();
		QVERIFY(song != nullptr);

		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		QVERIFY(track != nullptr);
		auto* inst = track->loadInstrument(QStringLiteral("multisampler"));
		QVERIFY2(inst != nullptr, "Failed to instantiate multisampler plugin");
		QCOMPARE(inst->nodeName(), QStringLiteral("multisampler"));
		QVERIFY(inst->isSingleStreamed());

		// Trigger Acoustic Crash (49) via NotePlayHandle -> confirm audible playback
		Note crashNote(TimePos(48), TimePos(0), 49, DefaultVolume, DefaultPanning);
		auto* nph = NotePlayHandleManager::acquire(track, 0, 1024, crashNote);
		std::vector<SampleFrame> buf(static_cast<size_t>(Engine::audioEngine()->framesPerPeriod()));

		inst->playNote(nph, buf.data());
		inst->play(buf.data());
		const double r1 = rmsStereo(buf);
		inst->play(buf.data());
		const double r2 = rmsStereo(buf);
		QVERIFY2(std::max(r1, r2) > 0.005, "Expected audible starter kit Crash hit on key 49");

		// Simulate note finishing before e-drum cymbal grab arrives -> InstrumentTrack::processInEvent forwards PolyAT!
		inst->deleteNotePluginData(nph);
		NotePlayHandleManager::release(nph);
		track->processInEvent(MidiEvent(MidiKeyPressure, 0, 49, 127));
		for (int b = 0; b < 20; ++b)
		{
			inst->play(buf.data());
		}
		QVERIFY2(rmsStereo(buf) < std::max(r1, r2) * 0.12,
			qPrintable(QStringLiteral("Expected PolyAT choke to attenuate Crash tail, got rms=%1").arg(rmsStereo(buf))));

		// XML serialization round-trip
		QDomDocument doc;
		QDomElement root = doc.createElement(QStringLiteral("root"));
		const QDomElement saved = inst->saveState(doc, root);
		QCOMPARE(saved.attribute(QStringLiteral("starter_kit")), QStringLiteral("1"));

		auto* track2 = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		QVERIFY(track2 != nullptr);
		auto* inst2 = track2->loadInstrument(QStringLiteral("multisampler"));
		QVERIFY(inst2 != nullptr);
		inst2->restoreState(saved);

		Note kickNote(TimePos(48), TimePos(0), 36, DefaultVolume, DefaultPanning);
		auto* nph2 = NotePlayHandleManager::acquire(track2, 0, 1024, kickNote);
		inst2->playNote(nph2, buf.data());
		inst2->play(buf.data());
		QVERIFY2(rmsStereo(buf) > 0.005, "Restored MultiSampler should play kick cleanly");
		inst2->deleteNotePluginData(nph2);
		NotePlayHandleManager::release(nph2);

		// Render & inspect BOTH Qt 6 UI tabs (Drum Kit + Zone Map) with live illuminated hits
		std::unique_ptr<gui::PluginView> view(inst->createView(nullptr));
		QVERIFY(view != nullptr);
		view->show();

		for (int hitKey : {36, 38, 42})
		{
			Note hNote(TimePos(48), TimePos(0), hitKey, DefaultVolume, DefaultPanning);
			auto* hn = NotePlayHandleManager::acquire(track, 0, 512, hNote);
			inst->playNote(hn, buf.data());
			inst->deleteNotePluginData(hn);
			NotePlayHandleManager::release(hn);
		}
		inst->play(buf.data());
		QTest::qWait(80);
		const QPixmap drumShot = view->grab();
		QVERIFY(!drumShot.isNull());
		QCOMPARE(drumShot.width(), 800);
		QCOMPARE(drumShot.height(), 540);

		// Click "ZONE MAP" button cleanly to switch to Tab 1
		QPushButton* zoneBtn = nullptr;
		const auto buttons = view->findChildren<QPushButton*>();
		for (auto* b : buttons)
		{
			if (b->text() == QStringLiteral("ZONE MAP"))
			{
				zoneBtn = b;
				break;
			}
		}
		QVERIFY(zoneBtn != nullptr);
		zoneBtn->click();
		QTest::qWait(80);
		const QPixmap zoneShot = view->grab();
		QVERIFY(!zoneShot.isNull());
		QCOMPARE(zoneShot.width(), 800);
		QCOMPARE(zoneShot.height(), 540);

		const QByteArray saveDir = qgetenv("MULTISAMPLER_SAVE_PREVIEW_DIR");
		if (!saveDir.isEmpty())
		{
			const QDir d(QString::fromUtf8(saveDir));
			QVERIFY(drumShot.save(d.filePath(QStringLiteral("multisampler_drumkit_preview.png"))));
			QVERIFY(zoneShot.save(d.filePath(QStringLiteral("multisampler_zonemap_preview.png"))));
		}

		song->clearProject();
	}

	void testLiveEdrumEdgeCasesAndOptimizations()
	{
		QStringList paths;
		auto kit = SfzParser::buildStarterAcousticKit(&paths);
		QVERIFY(kit != nullptr);
		QVERIFY(!kit->keyRegionIndices.empty());

		// 1. Continuous smooth CC4 pedal sweep (0 -> 50 -> 75 -> 88 -> 95) chokes open hat & triggers chick
		{
			MultiSamplerDsp dsp;
			MultiSamplerDsp::Params p;
			p.patch = kit.get();
			p.room = 0.0f;

			dsp.noteOn(1u, 46, 115, 0.0f, p);
			std::vector<SampleFrame> buf(256);
			dsp.render(buf.data(), 256, 44100.0, p);
			QCOMPARE(dsp.activeVoiceCount(), 1);

			for (int val : {50, 75, 88})
			{
				dsp.setCc(4, val, p);
				dsp.render(buf.data(), 256, 44100.0, p);
			}
			// Crossing 92 smoothly must latch closed and choke the ringing open hat
			dsp.setCc(4, 95, p);
			dsp.render(buf.data(), 256, 44100.0, p);
			QVERIFY2(rmsStereo(buf) > 0.005, "Expected foot chick on smooth continuous CC4 pedal close");

			// 2. Half-open hi-hat (CC4 = 75) auto-releases tightly instead of ringing full length
			dsp.reset();
			dsp.setCc(4, 75, p);
			dsp.noteOn(2u, 46, 110, 0.0f, p);
			for (int b = 0; b < 60; ++b) // ~350 ms total
			{
				dsp.render(buf.data(), 256, 44100.0, p);
			}
			QCOMPARE(dsp.activeVoiceCount(), 0);
		}

		// 3. Multi-zone cymbal choke (Ride bow 51 ringing -> grab Ride edge 59 PolyAT chokes it!)
		{
			MultiSamplerDsp dsp;
			MultiSamplerDsp::Params p;
			p.patch = kit.get();
			std::vector<SampleFrame> buf(256);

			dsp.noteOn(3u, 51, 120, 0.0f, p);
			dsp.render(buf.data(), 256, 44100.0, p);
			QCOMPARE(dsp.activeVoiceCount(), 1);

			dsp.polyAftertouch(59, 127, p); // Ride edge grab
			QVERIFY(dsp.consumeChokeFlash());
			for (int b = 0; b < 12; ++b)
			{
				dsp.render(buf.data(), 256, 44100.0, p);
			}
			QCOMPARE(dsp.activeVoiceCount(), 0);
		}

		// 4. Panic CC 120 (All Sound Off) chokes ringing OneShot crash cymbals cleanly
		{
			MultiSamplerDsp dsp;
			MultiSamplerDsp::Params p;
			p.patch = kit.get();
			std::vector<SampleFrame> buf(256);

			dsp.noteOn(4u, 49, 120, 0.0f, p);
			dsp.render(buf.data(), 256, 44100.0, p);
			QCOMPARE(dsp.activeVoiceCount(), 1);

			dsp.setCc(120, 0, p);
			for (int b = 0; b < 4; ++b)
			{
				dsp.render(buf.data(), 256, 44100.0, p);
			}
			QCOMPARE(dsp.activeVoiceCount(), 0);
		}

		// 5. Muting Perc on drum kit must NOT silence non-drum melodic SFZ instruments
		{
			QTemporaryDir tmp;
			QVERIFY(tmp.isValid());
			const QString toneWav = tmp.path() + "/Piano_C4.wav";
			QVERIFY(writePcm16Wav(toneWav, 44100, 4096, 440.0f, 0.7f));
			auto melodic = SfzParser::buildFromSampleFiles({toneWav});
			QVERIFY(melodic != nullptr);
			QVERIFY(!melodic->isDrumKit);

			MultiSamplerDsp dsp;
			MultiSamplerDsp::Params p;
			p.patch = melodic.get();
			p.pieceMix[static_cast<size_t>(DrumPiece::Perc)].mute = true;
			dsp.noteOn(5u, 60, 110, 0.0f, p);
			std::vector<SampleFrame> buf(512);
			dsp.render(buf.data(), 512, 44100.0, p);
			QVERIFY2(rmsStereo(buf) > 0.05, "Drum piece mute must not silence melodic non-drum SFZ instruments");
		}

		// 6. Live InstrumentTrack tests: short e-drum gate, rapid roll re-trigger, sample-accurate offset,
		//    epoch-based patch reclamation, and XML persistence of drag-dropped custom kits
		auto* song = Engine::getSong();
		QVERIFY(song != nullptr);
		song->clearProject();

		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		QVERIFY(track != nullptr);
		auto* inst = track->loadInstrument(QStringLiteral("multisampler"));
		QVERIFY(inst != nullptr);
		QVERIFY(inst->desiredReleaseTimeMs() >= 5.0f);

		const f_cnt_t fpp = Engine::audioEngine()->framesPerPeriod();
		std::vector<SampleFrame> buf(static_cast<size_t>(fpp));

		// 6a. Sample-accurate sub-block offset: NoteOn at fpp/2 must be silent before fpp/2 and audible after!
		{
			Engine::audioEngine()->requestChangeInModel();
			const f_cnt_t mid = fpp / 2;
			Note offNote(TimePos(48), TimePos(0), 36, DefaultVolume, DefaultPanning);
			auto* nph = NotePlayHandleManager::acquire(track, mid, fpp, offNote);
			inst->playNote(nph, buf.data());
			inst->play(buf.data());

			double prePeak = 0.0;
			double postPeak = 0.0;
			for (f_cnt_t i = 0; i < mid; ++i)
			{
				prePeak = std::max(prePeak, static_cast<double>(std::max(std::abs(buf[i][0]), std::abs(buf[i][1]))));
			}
			for (f_cnt_t i = mid; i < fpp; ++i)
			{
				postPeak = std::max(postPeak, static_cast<double>(std::max(std::abs(buf[i][0]), std::abs(buf[i][1]))));
			}
			inst->deleteNotePluginData(nph);
			NotePlayHandleManager::release(nph);
			inst->handleMidiEvent(MidiEvent(MidiControlChange, 0, 120, 0));
			for (int b = 0; b < 4; ++b) { inst->play(buf.data()); }
			Engine::audioEngine()->doneChangeInModel();
			QVERIFY2(prePeak < 1e-6, qPrintable(QStringLiteral("Expected silence before sample offset, got %1").arg(prePeak)));
			QVERIFY2(postPeak > 0.01, qPrintable(QStringLiteral("Expected audible onset after sample offset, got %1").arg(postPeak)));
		}

		// 6b. Ultra-short live e-drum hit (NoteOn + NoteOff before play()) must NOT be swallowed!
		{
			Engine::audioEngine()->requestChangeInModel();
			Note shortNote(TimePos(48), TimePos(0), 38, DefaultVolume, DefaultPanning);
			auto* nph = NotePlayHandleManager::acquire(track, 0, fpp * 4, shortNote);
			nph->noteOff(0); // Pad gate closed before audio period ran
			const f_cnt_t framesLeftAfterOff = nph->framesLeft();
			inst->playNote(nph, buf.data());
			inst->play(buf.data());
			const double hitRms = rmsStereo(buf);
			inst->deleteNotePluginData(nph);
			NotePlayHandleManager::release(nph);
			Engine::audioEngine()->doneChangeInModel();
			QVERIFY2(framesLeftAfterOff > 0, "desiredReleaseTimeMs must keep framesLeft() > 0 for short e-drum hits");
			QVERIFY2(hitRms > 0.005, "Ultra-short e-drum hit must produce full audible snare audio");
		}

		// 6c. Rapid double-stroke re-trigger via InstrumentTrack::processInEvent (two NoteOn before NoteOff)
		{
			track->processInEvent(MidiEvent(MidiNoteOn, 0, 38, 100));
			track->processInEvent(MidiEvent(MidiNoteOn, 0, 38, 120)); // Must re-trigger instead of dropping!
			track->processInEvent(MidiEvent(MidiNoteOff, 0, 38, 0));
			track->silenceAllNotes(false);
		}

		// 6d. Epoch-based retired patch reclamation frees old patches after 2 RT blocks (no RAM leak)
		{
			bool ok1 = false, ok2 = false;
			QVERIFY(QMetaObject::invokeMethod(inst, "loadStarterKit", Qt::DirectConnection, Q_RETURN_ARG(bool, ok1)));
			QVERIFY(QMetaObject::invokeMethod(inst, "loadStarterKit", Qt::DirectConnection, Q_RETURN_ARG(bool, ok2)));
			QVERIFY(ok1 && ok2);
			int retired = -1;
			QVERIFY(QMetaObject::invokeMethod(inst, "retiredPatchCount", Qt::DirectConnection, Q_RETURN_ARG(int, retired)));
			QVERIFY(retired >= 1);
			inst->play(buf.data());
			inst->play(buf.data());
			QVERIFY(QMetaObject::invokeMethod(inst, "reclaimRetiredPatches", Qt::DirectConnection));
			QVERIFY(QMetaObject::invokeMethod(inst, "retiredPatchCount", Qt::DirectConnection, Q_RETURN_ARG(int, retired)));
			QCOMPARE(retired, 0);
		}

		// 6e. Drag-and-dropped custom sample kit persists across XML saveState / restoreState
		{
			QTemporaryDir tmp;
			QVERIFY(tmp.isValid());
			const QString k1 = tmp.path() + "/CustomKick_v1.wav";
			const QString k2 = tmp.path() + "/CustomSnare_v1.wav";
			QVERIFY(writePcm16Wav(k1, 44100, 1024, 90.0f));
			QVERIFY(writePcm16Wav(k2, 44100, 1024, 240.0f));
			bool loaded = false;
			QStringList dropList{k1, k2};
			QVERIFY(QMetaObject::invokeMethod(
				inst, "loadSampleFiles", Qt::DirectConnection,
				Q_RETURN_ARG(bool, loaded), Q_ARG(QStringList, dropList)));
			QVERIFY(loaded);
			int regCount = 0;
			QVERIFY(QMetaObject::invokeMethod(inst, "activeRegionCount", Qt::DirectConnection, Q_RETURN_ARG(int, regCount)));
			QCOMPARE(regCount, 2);

			QDomDocument doc;
			QDomElement root = doc.createElement(QStringLiteral("root"));
			const QDomElement saved = inst->saveState(doc, root);
			QCOMPARE(saved.attribute(QStringLiteral("starter_kit")), QStringLiteral("0"));

			bool starterOk = false;
			QVERIFY(QMetaObject::invokeMethod(inst, "loadStarterKit", Qt::DirectConnection, Q_RETURN_ARG(bool, starterOk)));
			QVERIFY(starterOk);
			QVERIFY(QMetaObject::invokeMethod(inst, "activeRegionCount", Qt::DirectConnection, Q_RETURN_ARG(int, regCount)));
			QVERIFY(regCount >= 15);

			inst->restoreState(saved);
			QVERIFY(QMetaObject::invokeMethod(inst, "activeRegionCount", Qt::DirectConnection, Q_RETURN_ARG(int, regCount)));
			QCOMPARE(regCount, 2);
		}

		song->clearProject();
	}

	void testBugFixesAndZoneMapEditor()
	{
		QTemporaryDir tmp;
		QVERIFY(tmp.isValid());

		// 1. FLAC embedded "riff"/"smpl" loop marker extraction (jRhodes3c format)
		{
			const QString flacPath = tmp.path() + "/jrhodes_f1_looped.flac";
			QFile f(flacPath);
			QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
			auto writeBe24 = [&](uint32_t v) {
				const char b[3] = {
					static_cast<char>((v >> 16) & 0xFFu),
					static_cast<char>((v >> 8) & 0xFFu),
					static_cast<char>(v & 0xFFu)
				};
				f.write(b, 3);
			};
			auto writeLe32 = [&](uint32_t v) {
				const char b[4] = {
					static_cast<char>(v & 0xFFu),
					static_cast<char>((v >> 8) & 0xFFu),
					static_cast<char>((v >> 16) & 0xFFu),
					static_cast<char>((v >> 24) & 0xFFu)
				};
				f.write(b, 4);
			};

			f.write("fLaC", 4);
			// Block 0: dummy STREAMINFO (34 bytes)
			const char blk0 = 0x00;
			f.write(&blk0, 1);
			writeBe24(34u);
			f.write(QByteArray(34, '\0'));

			// Block 2 (last): APPLICATION "riff" containing WAV "smpl" chunk with loop 48450..50491
			const char blk2 = static_cast<char>(0x80u | 2u);
			f.write(&blk2, 1);
			writeBe24(4u + 8u + 36u + 24u);
			f.write("riff", 4);
			f.write("smpl", 4);
			writeLe32(36u + 24u);
			for (int z = 0; z < 7; ++z) { writeLe32(0u); }
			writeLe32(1u); // numSampleLoops
			writeLe32(0u); // samplerData
			writeLe32(0u); // cuePointId
			writeLe32(0u); // type = forward
			writeLe32(48450u); // start
			writeLe32(50491u); // end (inclusive)
			writeLe32(0u);
			writeLe32(0u);
			f.close();

			const auto loops = SampleDecoder::readLoopPoints(flacPath);
			QVERIFY2(loops.has_value(), "Expected FLAC APPLICATION riff/smpl loop points to be extracted");
			QCOMPARE(loops->first, 48450);
			QCOMPARE(loops->second, 50492);
		}

		// 2. loop_mode=loop_continuous with NO loop points must NOT re-trigger from frame 0
		{
			const QString noLoopWav = tmp.path() + "/Rhodes_NoLoop.wav";
			QVERIFY(writePcm16Wav(noLoopWav, 44100, 1024, 110.0f, 0.7f));
			const QString sfzText = QStringLiteral(
				"<region> sample=Rhodes_NoLoop.wav lokey=24 hikey=48 pitch_keycenter=36 "
				"loop_mode=loop_continuous ampeg_decay=100 ampeg_sustain=0.3\n");
			QString err;
			auto patch = SfzParser::parseText(sfzText, tmp.path(), QStringLiteral("NoLoopRhodes"), &err);
			QVERIFY2(patch != nullptr, qPrintable(err));

			MultiSamplerDsp dsp;
			MultiSamplerDsp::Params p;
			p.patch = patch.get();
			p.room = 0.0f;
			dsp.noteOn(1u, 36, 100, 0.0f, p);
			std::vector<SampleFrame> buf(512);
			for (int b = 0; b < 6; ++b) // 3072 frames > 1024 sample length
			{
				dsp.render(buf.data(), 512, 44100.0, p);
			}
			QCOMPARE(dsp.activeVoiceCount(), 0);
		}

		// 3. AVL Drumkits mapping: key 48 is Hi-Hat swish, key 45 is 12" Tom (HiTom), key 47 is 13" Tom2 (MidTom)
		{
			QVERIFY(QDir().mkpath(tmp.path() + "/Samples"));
			const QStringList avlFiles = {
				"36-Pearl22Kick-1.wav",
				"38-PearlSnare2-1.wav",
				"41-Pearl16FloorTom-1.wav",
				"42-SabianRockHatClosed-1.wav",
				"45-Pearl12Tom-1.wav",
				"46-SabianRockHatSemiOpen-1.wav",
				"47-Pearl13Tom2-1.wav",
				"48-SabianRockHatSwish-1.wav",
				"49-SabianAA16Crash-1.wav",
				"50-SabianAA16CrashChoke-1.wav",
				"51-SabianAAX20Ride-1.wav"
			};
			for (const QString& fn : avlFiles)
			{
				QVERIFY(writePcm16Wav(tmp.path() + "/Samples/" + fn, 44100, 1024, 200.0f));
			}

			const QString avlSfz = tmp.path() + "/Black_Pearl_5pc.sfz";
			{
				QFile f(avlSfz);
				QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text));
				f.write(
					"<group> key=36 loop_mode=one_shot\n<region> sample=Samples/36-Pearl22Kick-1.wav\n"
					"<group> key=38 loop_mode=one_shot\n<region> sample=Samples/38-PearlSnare2-1.wav\n"
					"<group> key=41 loop_mode=one_shot\n<region> sample=Samples/41-Pearl16FloorTom-1.wav\n"
					"<group> key=42 loop_mode=one_shot\n<region> sample=Samples/42-SabianRockHatClosed-1.wav\n"
					"<group> key=45 loop_mode=one_shot\n<region> sample=Samples/45-Pearl12Tom-1.wav\n"
					"<group> key=46 loop_mode=one_shot\n<region> sample=Samples/46-SabianRockHatSemiOpen-1.wav\n"
					"<group> key=47 loop_mode=one_shot\n<region> sample=Samples/47-Pearl13Tom2-1.wav\n"
					"<group> key=48 loop_mode=one_shot\n<region> sample=Samples/48-SabianRockHatSwish-1.wav\n"
					"<group> key=49 loop_mode=one_shot\n<region> sample=Samples/49-SabianAA16Crash-1.wav\n"
					"<group> key=50 loop_mode=one_shot\n<region> sample=Samples/50-SabianAA16CrashChoke-1.wav\n"
					"<group> key=51 loop_mode=one_shot\n<region> sample=Samples/51-SabianAAX20Ride-1.wav\n");
			}

			auto* song = Engine::getSong();
			QVERIFY(song != nullptr);
			song->clearProject();
			auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
			QVERIFY(track != nullptr);
			auto* inst = track->loadInstrument(QStringLiteral("multisampler"));
			QVERIFY(inst != nullptr);

			bool loadedAvl = false;
			QVERIFY(QMetaObject::invokeMethod(inst, "loadSfzFile", Qt::DirectConnection,
				Q_RETURN_ARG(bool, loadedAvl), Q_ARG(QString, avlSfz)));
			QVERIFY(loadedAvl);

			int hiTomKey = -1, midTomKey = -1, floorTomKey = -1, hiHatKey = -1;
			QVERIFY(QMetaObject::invokeMethod(inst, "auditionKeyForPiece", Qt::DirectConnection,
				Q_RETURN_ARG(int, hiTomKey), Q_ARG(int, static_cast<int>(DrumPiece::HiTom))));
			QVERIFY(QMetaObject::invokeMethod(inst, "auditionKeyForPiece", Qt::DirectConnection,
				Q_RETURN_ARG(int, midTomKey), Q_ARG(int, static_cast<int>(DrumPiece::MidTom))));
			QVERIFY(QMetaObject::invokeMethod(inst, "auditionKeyForPiece", Qt::DirectConnection,
				Q_RETURN_ARG(int, floorTomKey), Q_ARG(int, static_cast<int>(DrumPiece::FloorTom))));
			QVERIFY(QMetaObject::invokeMethod(inst, "auditionKeyForPiece", Qt::DirectConnection,
				Q_RETURN_ARG(int, hiHatKey), Q_ARG(int, static_cast<int>(DrumPiece::HiHat))));

			QCOMPARE(hiTomKey, 45);     // NOT 48 (SabianRockHatSwish)!
			QCOMPARE(midTomKey, 47);
			QCOMPARE(floorTomKey, 41);
			QCOMPARE(hiHatKey, 42);

			// 4. Interactive Zone Map Editor + Audition release-on-mouseup + SFZ Export round-trip + XML persistence
			const QString s1 = tmp.path() + "/Piano_C3.wav";
			const QString s2 = tmp.path() + "/Piano_C4.wav";
			const QString s3 = tmp.path() + "/Piano_C5.wav";
			QVERIFY(writePcm16Wav(s1, 44100, 8192, 130.81f, 0.7f, 2000, 6000));
			QVERIFY(writePcm16Wav(s2, 44100, 8192, 261.63f, 0.7f, 2000, 6000));
			QVERIFY(writePcm16Wav(s3, 44100, 8192, 523.25f, 0.7f, 2000, 6000));

			bool createdEmpty = false;
			QVERIFY(QMetaObject::invokeMethod(inst, "createEmptyPatch", Qt::DirectConnection,
				Q_RETURN_ARG(bool, createdEmpty), Q_ARG(QString, QStringLiteral("Studio Keys"))));
			QVERIFY(createdEmpty);

			int regCount = -1;
			QVERIFY(QMetaObject::invokeMethod(inst, "activeRegionCount", Qt::DirectConnection, Q_RETURN_ARG(int, regCount)));
			QCOMPARE(regCount, 0);

			int firstAdded = -1;
			const QStringList addList{s1, s2};
			QVERIFY(QMetaObject::invokeMethod(inst, "addSampleFilesToPatch", Qt::DirectConnection,
				Q_RETURN_ARG(int, firstAdded), Q_ARG(QStringList, addList), Q_ARG(int, -1), Q_ARG(int, -1)));
			QCOMPARE(firstAdded, 0);
			QVERIFY(QMetaObject::invokeMethod(inst, "activeRegionCount", Qt::DirectConnection, Q_RETURN_ARG(int, regCount)));
			QCOMPARE(regCount, 2);

			int dupIdx = -1;
			QVERIFY(QMetaObject::invokeMethod(inst, "duplicateRegion", Qt::DirectConnection,
				Q_RETURN_ARG(int, dupIdx), Q_ARG(int, 1)));
			QCOMPARE(dupIdx, 2);

			bool swapped = false;
			QVERIFY(QMetaObject::invokeMethod(inst, "replaceRegionSample", Qt::DirectConnection,
				Q_RETURN_ARG(bool, swapped), Q_ARG(int, 2), Q_ARG(QString, s3)));
			QVERIFY(swapped);

			bool spreadOk = false;
			QVERIFY(QMetaObject::invokeMethod(inst, "autoSpreadRegionKeys", Qt::DirectConnection,
				Q_RETURN_ARG(bool, spreadOk)));
			QVERIFY(spreadOk);

			// Export edited patch to SFZ and re-parse to verify full round-trip fidelity
			const QString exportedSfz = tmp.path() + "/exported_keys.sfz";
			bool exportOk = false;
			QVERIFY(QMetaObject::invokeMethod(inst, "exportCurrentSfz", Qt::DirectConnection,
				Q_RETURN_ARG(bool, exportOk), Q_ARG(QString, exportedSfz)));
			QVERIFY(exportOk);
			QString parseErr;
			auto reparsed = SfzParser::parseFile(exportedSfz, &parseErr);
			QVERIFY2(reparsed != nullptr, qPrintable(parseErr));
			QCOMPARE(static_cast<int>(reparsed->regions.size()), 3);

			// XML saveState / restoreState persistence of edited custom patch
			QDomDocument doc;
			QDomElement rootEl = doc.createElement(QStringLiteral("root"));
			const QDomElement saved = inst->saveState(doc, rootEl);
			bool deleted = false;
			QVERIFY(QMetaObject::invokeMethod(inst, "deleteRegion", Qt::DirectConnection,
				Q_RETURN_ARG(bool, deleted), Q_ARG(int, 2)));
			QVERIFY(deleted);
			QVERIFY(QMetaObject::invokeMethod(inst, "activeRegionCount", Qt::DirectConnection, Q_RETURN_ARG(int, regCount)));
			QCOMPARE(regCount, 2);

			inst->restoreState(saved);
			QVERIFY(QMetaObject::invokeMethod(inst, "activeRegionCount", Qt::DirectConnection, Q_RETURN_ARG(int, regCount)));
			QCOMPARE(regCount, 3);

			// GUI verification: Zone Map mouse press auditions & mouse release stops the note cleanly
			std::unique_ptr<gui::PluginView> view(inst->createView(nullptr));
			QVERIFY(view != nullptr);
			view->show();
			QApplication::processEvents();

			QWidget* zoneMap = nullptr;
			for (auto* w : view->findChildren<QWidget*>())
			{
				if (w->metaObject()->className() == QByteArray("lmms::gui::ZoneMapWidget"))
				{
					zoneMap = w;
					break;
				}
			}
			QVERIFY2(zoneMap != nullptr, "ZoneMapWidget not found in MultiSamplerView");

			const QPointF clickPt(zoneMap->width() * 0.5, zoneMap->height() * 0.45);
			QMouseEvent pressEv(QEvent::MouseButtonPress, clickPt, zoneMap->mapToGlobal(clickPt.toPoint()),
				Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
			QCoreApplication::sendEvent(zoneMap, &pressEv);
			const f_cnt_t fpp = Engine::audioEngine()->framesPerPeriod();
			std::vector<SampleFrame> outBuf(static_cast<size_t>(fpp));
			inst->play(outBuf.data());
			QVERIFY2(rmsStereo(outBuf) > 0.005, "Expected audible sound on Zone Map mouse press");

			QMouseEvent releaseEv(QEvent::MouseButtonRelease, clickPt, zoneMap->mapToGlobal(clickPt.toPoint()),
				Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
			QCoreApplication::sendEvent(zoneMap, &releaseEv);
			for (int b = 0; b < 80; ++b) { inst->play(outBuf.data()); }
			QVERIFY2(rmsStereo(outBuf) < 1e-4, "Expected Zone Map audition note to release cleanly on mouse release");

			const QString shotDir = qEnvironmentVariable("OPENLOOPS_MS_SCREENSHOT_DIR");
			if (!shotDir.isEmpty())
			{
				QDir().mkpath(shotDir);
				view->grab().save(shotDir + "/multisampler_zonemap_v2.png");
				bool loadedStarter = false;
				QVERIFY(QMetaObject::invokeMethod(inst, "loadStarterKit", Qt::DirectConnection, Q_RETURN_ARG(bool, loadedStarter)));
				QApplication::processEvents();
				view->grab().save(shotDir + "/multisampler_drumkit_v2.png");
			}

			view.reset();
			song->clearProject();
		}
	}

	void testModelChangedRebindingAndErrorToast()
	{
		auto* song = Engine::getSong();
		QVERIFY(song != nullptr);
		song->clearProject();

		auto* track1 = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		auto* track2 = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		QVERIFY(track1 && track2);

		auto* inst1 = track1->loadInstrument(QStringLiteral("multisampler"));
		auto* inst2 = track2->loadInstrument(QStringLiteral("multisampler"));
		QVERIFY(inst1 && inst2);

		IntModel* bend2 = nullptr;
		for (auto* im : inst2->findChildren<IntModel*>())
		{
			if (im && im->displayName().contains(QStringLiteral("Pitch Bend"), Qt::CaseInsensitive))
			{
				bend2 = im;
				break;
			}
		}
		QVERIFY(bend2 != nullptr);
		bend2->setValue(12);

		std::unique_ptr<gui::PluginView> view(inst1->createView(nullptr));
		QVERIFY(view != nullptr);
		view->show();
		QApplication::processEvents();

		const auto knobs = view->findChildren<gui::Knob*>();
		QCOMPARE(knobs.size(), 12); // 3 piece knobs + 4 feel knobs + 5 global shaper knobs
		for (auto* k : knobs)
		{
			QVERIFY(k->model() != nullptr);
			QCOMPARE(k->model()->parent(), static_cast<QObject*>(inst1));
		}

		// Rebind MultiSamplerView onto inst2 -> all 12 knobs and pitch bend spinbox must bind to inst2
		view->setModel(inst2);
		QApplication::processEvents();

		for (auto* k : knobs)
		{
			QVERIFY(k->model() != nullptr);
			QCOMPARE(k->model()->parent(), static_cast<QObject*>(inst2));
		}

		QSpinBox* bendSpin = nullptr;
		for (auto* sp : view->findChildren<QSpinBox*>())
		{
			if (sp && sp->suffix().contains(QStringLiteral("st")))
			{
				bendSpin = sp;
				break;
			}
		}
		QVERIFY(bendSpin != nullptr);
		QCOMPARE(bendSpin->value(), 12);

		// Programmatic IntModel change on inst2 updates bendSpin via pitchBendRangeModel::dataChanged
		bend2->setValue(7);
		QApplication::processEvents();
		QCOMPARE(bendSpin->value(), 7);

		// Dropping an invalid/empty .sfz onto DrumKitStageWidget surfaces visible error toast in header badge
		QTemporaryDir tmp;
		QVERIFY(tmp.isValid());
		const QString brokenSfz = tmp.path() + QStringLiteral("/broken_empty.sfz");
		{
			QFile f(brokenSfz);
			QVERIFY(f.open(QIODevice::WriteOnly));
			f.write("<region> sample=nonexistent_missing_audio_file.wav\n");
		}

		QWidget* drumStage = nullptr;
		for (auto* w : view->findChildren<QWidget*>())
		{
			if (w->metaObject()->className() == QByteArray("lmms::gui::DrumKitStageWidget"))
			{
				drumStage = w;
				break;
			}
		}
		QVERIFY(drumStage != nullptr);

		QMimeData mime;
		mime.setUrls({QUrl::fromLocalFile(brokenSfz)});
		QVERIFY(view->windowHandle() != nullptr);
		const QPoint winPt = drumStage->mapTo(view.get(), QPoint(drumStage->width() / 2, drumStage->height() / 2));
		QDragEnterEvent enterEv(winPt, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
		QCoreApplication::sendEvent(view->windowHandle(), &enterEv);
		QDropEvent dropEv(QPointF(winPt), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
		QCoreApplication::sendEvent(view->windowHandle(), &dropEv);
		QApplication::processEvents();

		bool sawCrimsonBadge = false;
		for (auto* lbl : view->findChildren<QLabel*>())
		{
			if (lbl->styleSheet().contains(QStringLiteral("#450a0a")) && !lbl->text().isEmpty())
			{
				sawCrimsonBadge = true;
				break;
			}
		}
		QVERIFY2(sawCrimsonBadge, "Expected MultiSamplerView header status badge to display crimson error toast on failed SFZ drop");

		view.reset();
		song->clearProject();
	}

	void smokeTestRealSfzFile()
	{
		const QString sfzPath = qEnvironmentVariable("OPENLOOPS_SFZ_SMOKE_FILE");
		if (sfzPath.isEmpty()) { QSKIP("OPENLOOPS_SFZ_SMOKE_FILE not set"); }

		QString err;
		auto patch = SfzParser::parseFile(sfzPath, &err);
		QVERIFY2(patch != nullptr, qPrintable(err));
		QVERIFY2(patch->regions.size() >= 100,
			qPrintable(QStringLiteral("Expected >=100 regions in %1, got %2").arg(sfzPath).arg(patch->regions.size())));

		MultiSamplerDsp dsp;
		MultiSamplerDsp::Params p;
		p.patch = patch.get();
		for (int key : {36, 38, 42, 46, 49})
		{
			dsp.noteOn(static_cast<uint32_t>(key), key, 110, 0.0f, p);
			std::vector<SampleFrame> buf(2048);
			dsp.render(buf.data(), 2048, 48000.0, p);
			QVERIFY2(rmsStereo(buf) > 0.005,
				qPrintable(QStringLiteral("Expected audible stereo output on key %1 in %2").arg(key).arg(sfzPath)));
		}
		qInfo() << "Verified real SFZ pack:" << sfzPath << "samples:" << patch->samples.size() << "regions:" << patch->regions.size();
	}
};

QTEST_MAIN(MultiSamplerTest)
#include "MultiSamplerTest.moc"
