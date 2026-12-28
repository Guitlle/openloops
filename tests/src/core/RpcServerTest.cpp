/*
 * RpcServerTest.cpp - End-to-end test for OpenLoopsRpcServer + Python live-coding SDK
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

#include <QCoreApplication>
#include <QDir>
#include <QEventLoop>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QTemporaryDir>
#include <QTimer>
#include <QtTest>

#include "AutomationClip.h"
#include "AutomationTrack.h"
#include "ClapManager.h"
#include "Effect.h"
#include "EffectChain.h"
#include "Engine.h"
#include "Instrument.h"
#include "InstrumentTrack.h"
#include "MidiClip.h"
#include "MidiFx.h"
#include "MidiRouter.h"
#include "Mixer.h"
#include "OpenLoopsRpcServer.h"
#include "PatternStore.h"
#include "PluginFactory.h"
#include "Song.h"

using namespace lmms;

class RpcServerTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		qputenv("OPENLOOPS_DISABLE_RPC", "1");
		QDir::addSearchPath("plugins", QCoreApplication::applicationDirPath() + "/../plugins");
		Engine::init(true);

		// Register our built CLAP test plugin bundle so RPC can load CLAP synths by fuzzy name
		const QString clapDir = QCoreApplication::applicationDirPath() + "/clap_test_plugins";
		Engine::getClapManager()->scanDirectory(clapDir);
		getPluginFactory()->discoverPlugins();
	}

	void cleanupTestCase()
	{
		Engine::destroy();
	}

	void pythonLiveCodingEndToEndOverUnixSocket()
	{
		OpenLoopsRpcServer server;
		const QString sockName = QString("openloops-rpc-test-%1").arg(QCoreApplication::applicationPid());
		QVERIFY(server.start(sockName));

		const QString pySdkDir = QStringLiteral(OPENLOOPS_PYTHON_DIR);
		const QString script = R"PY(
import sys
sys.path.insert(0, sys.argv[1])
from openloops import Studio, euclid, scale, chord

with Studio(socket_name=sys.argv[2]) as s:
    pong = s.ping()
    assert pong["pong"] is True, pong
    s.bpm = 132
    assert s.bpm == 132

    lead = s.track("Lead", "tripleoscillator")
    res = lead.loop(scale("F3", "minor")[:4], steps=euclid(5, 16), bars=1)
    assert res["note_count"] == 5, res

    # Also test fuzzy-resolved CLAP synth loading + normalized fuzzy parameter set
    clap_track = s.track("ClapSine", "sine_synth")
    clap_track.loop([chord("A3", "min")], steps="x...............", bars=1)
    params = clap_track.params()
    assert any(p["name"] == "Gain" for p in params), params
    set_res = clap_track.set(gain=0.25, normalized=True)
    assert abs(set_res[0]["value"] - 0.25) < 1e-4, set_res

    clap_track.mix(volume=80.0, pan=-15.0)

    # Test mixer routing, sidechaining, and full-graph PDC over RPC
    kick_ch = s.add_channel("Kick")
    bass_ch = s.add_channel("Bass")
    assert kick_ch["name"] == "Kick" and bass_ch["name"] == "Bass"
    sc = s.sidechain(kick_ch["index"], bass_ch["index"], amount=0.9)
    assert sc["sidechain"] is True and abs(sc["amount"] - 0.9) < 1e-4, sc
    mixer_state = s.mixer()
    kick_entry = next(c for c in mixer_state if c["index"] == kick_ch["index"])
    assert any(r["to"] == bass_ch["index"] and r["sidechain"] for r in kick_entry["sends"]), kick_entry
    pdc = s.pdc()
    # ClapSine (org.openloops.test.sine_synth) reports 64 samples latency into Master
    assert pdc["total_latency_samples"] == 64, pdc
    rm = s.remove_send(kick_ch["index"], bass_ch["index"])
    assert rm["removed"] is True

    # Test GarageBand-style Rhythm & Groove Generator over RPC
    styles = s.groove_styles()
    assert len(styles) == 8, styles
    drums = s.track("Drums", "tripleoscillator")
    g = drums.groove("hiphop", complexity=0.65, intensity=0.8, swing=0.25, bars=2)
    assert g["style"] == "hiphop" and g["note_count"] > 16, g
print("PYTHON_LIVE_CODING_OK")
)PY";

		QProcess proc;
		proc.start("python3", QStringList() << "-c" << script << pySdkDir << sockName);
		QVERIFY(proc.waitForStarted(5000));

		// Pump Qt event loop so QLocalServer handles incoming Python RPC requests
		QEventLoop loop;
		QTimer timeout;
		timeout.setSingleShot(true);
		connect(&proc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), &loop, &QEventLoop::quit);
		connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
		timeout.start(10000);
		if (proc.state() != QProcess::NotRunning)
		{
			loop.exec();
		}

		const QString stdOut = QString::fromUtf8(proc.readAllStandardOutput());
		const QString stdErr = QString::fromUtf8(proc.readAllStandardError());
		QVERIFY2(proc.exitStatus() == QProcess::NormalExit && proc.exitCode() == 0,
			qPrintable(QString("Python failed (code=%1):\nSTDOUT:\n%2\nSTDERR:\n%3")
				.arg(proc.exitCode()).arg(stdOut, stdErr)));
		QVERIFY(stdOut.contains("PYTHON_LIVE_CODING_OK"));

		// Verify actual C++ Engine/Song state mutated by the Python live-coding script!
		auto* song = Engine::getSong();
		QCOMPARE(static_cast<int>(song->getTempo()), 132);

		InstrumentTrack* leadTrack = nullptr;
		InstrumentTrack* clapTrack = nullptr;
		for (Track* t : song->tracks())
		{
			if (t->type() != Track::Type::Instrument) { continue; }
			auto* it = static_cast<InstrumentTrack*>(t);
			if (it->name() == "Lead") { leadTrack = it; }
			if (it->name() == "ClapSine") { clapTrack = it; }
		}

		QVERIFY(leadTrack != nullptr);
		QVERIFY(clapTrack != nullptr);
		QCOMPARE(leadTrack->getClips().size(), size_t{1});
		auto* leadClip = dynamic_cast<MidiClip*>(leadTrack->getClips()[0]);
		QVERIFY(leadClip != nullptr);
		QCOMPARE(leadClip->notes().size(), size_t{5});

		QCOMPARE(clapTrack->getClips().size(), size_t{1});
		auto* clapClip = dynamic_cast<MidiClip*>(clapTrack->getClips()[0]);
		QVERIFY(clapClip != nullptr);
		// A minor triad chord = 3 notes
		QCOMPARE(clapClip->notes().size(), size_t{3});
		QVERIFY(std::fabs(clapTrack->volumeModel()->value() - 80.0f) < 1e-3f);
		QVERIFY(std::fabs(clapTrack->panningModel()->value() + 15.0f) < 1e-3f);
	}

	void openloopsCliEndToEnd()
	{
		OpenLoopsRpcServer server;
		const QString sockName = QString("openloops-cli-test-%1").arg(QCoreApplication::applicationPid());
		QVERIFY(server.start(sockName));

		const QString cliPath = QStringLiteral(OPENLOOPS_PYTHON_DIR) + "/openloops_cli.py";
		auto runCli = [&](const QStringList& args) -> QPair<int, QString> {
			QProcess proc;
			QStringList fullArgs;
			fullArgs << cliPath << "--socket" << sockName << args;
			proc.start("python3", fullArgs);
			if (!proc.waitForStarted(5000)) { return {-1, "Failed to start python3"}; }

			QEventLoop loop;
			QTimer timeout;
			timeout.setSingleShot(true);
			connect(&proc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), &loop, &QEventLoop::quit);
			connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
			timeout.start(10000);
			if (proc.state() != QProcess::NotRunning) { loop.exec(); }

			const QString out = QString::fromUtf8(proc.readAllStandardOutput());
			const QString err = QString::fromUtf8(proc.readAllStandardError());
			return {proc.exitCode(), out + (err.isEmpty() ? QString() : ("\nSTDERR:\n" + err))};
		};

		// 1. ping & bpm & plugins
		auto [c1, o1] = runCli({"--json", "ping"});
		QVERIFY2(c1 == 0, qPrintable(o1));
		QVERIFY(QJsonDocument::fromJson(o1.toUtf8()).object().value("pong").toBool());

		auto [c2, o2] = runCli({"--json", "bpm", "126"});
		QVERIFY2(c2 == 0, qPrintable(o2));
		QCOMPARE(QJsonDocument::fromJson(o2.toUtf8()).object().value("bpm").toInt(), 126);

		auto [c3, o3] = runCli({"--json", "plugins"});
		QVERIFY2(c3 == 0, qPrintable(o3));
		const QJsonObject plugObj = QJsonDocument::fromJson(o3.toUtf8()).object();
		QVERIFY(!plugObj.value("clap_instruments").toArray().isEmpty());
		QVERIFY(!plugObj.value("clap_effects").toArray().isEmpty());

		// 2. track add + pattern + params + set
		auto [c4, o4] = runCli({"--json", "track", "add", "CliBass", "sine_synth"});
		QVERIFY2(c4 == 0, qPrintable(o4));

		auto [c5, o5] = runCli({"--json", "pattern", "CliBass", "--notes", "F2,Ab2,Bb2,C3", "--euclid", "5,16"});
		QVERIFY2(c5 == 0, qPrintable(o5));
		QCOMPARE(QJsonDocument::fromJson(o5.toUtf8()).object().value("note_count").toInt(), 5);

		auto [c6, o6] = runCli({"--json", "set", "CliBass", "gain=0.4"});
		QVERIFY2(c6 == 0, qPrintable(o6));
		QVERIFY(std::fabs(QJsonDocument::fromJson(o6.toUtf8()).array()[0].toObject().value("value").toDouble() - 0.4) < 1e-4);

		// 3. groove styles + groove apply
		auto [c7, o7] = runCli({"--json", "groove", "styles"});
		QVERIFY2(c7 == 0, qPrintable(o7));
		QCOMPARE(QJsonDocument::fromJson(o7.toUtf8()).array().size(), 8);

		auto [c8, o8] = runCli({"--json", "track", "add", "CliDrums", "tripleoscillator"});
		QVERIFY2(c8 == 0, qPrintable(o8));

		auto [c9, o9] = runCli({"--json", "groove", "apply", "CliDrums", "trap", "--complexity", "0.7", "--bars", "2"});
		QVERIFY2(c9 == 0, qPrintable(o9));
		QVERIFY(QJsonDocument::fromJson(o9.toUtf8()).object().value("note_count").toInt() > 16);

		// 4. mixer add + sidechain + pdc + status (human output) + raw rpc
		auto [c10, o10] = runCli({"--json", "mixer", "add", "CliKick"});
		QVERIFY2(c10 == 0, qPrintable(o10));
		const int kickCh = QJsonDocument::fromJson(o10.toUtf8()).object().value("index").toInt();

		auto [c11, o11] = runCli({"--json", "mixer", "add", "CliSub"});
		QVERIFY2(c11 == 0, qPrintable(o11));
		const int subCh = QJsonDocument::fromJson(o11.toUtf8()).object().value("index").toInt();

		auto [c12, o12] = runCli({"--json", "mixer", "sidechain", QString::number(kickCh), QString::number(subCh)});
		QVERIFY2(c12 == 0, qPrintable(o12));
		QVERIFY(QJsonDocument::fromJson(o12.toUtf8()).object().value("sidechain").toBool());

		auto [c13, o13] = runCli({"--json", "pdc"});
		QVERIFY2(c13 == 0, qPrintable(o13));
		QCOMPARE(QJsonDocument::fromJson(o13.toUtf8()).object().value("total_latency_samples").toInt(), 64);

		auto [c14, o14] = runCli({"status"});
		QVERIFY2(c14 == 0, qPrintable(o14));
		QVERIFY(o14.contains("126 BPM"));
		QVERIFY(o14.contains("CliBass"));

		// 5. track freeze + status [FROZEN] + track unfreeze
		QTemporaryDir frzDir;
		QVERIFY(frzDir.isValid());
		auto [c15, o15] = runCli({"--json", "track", "freeze", "CliBass",
			"--bars", "1", "--tail", "0.1", "--output-dir", frzDir.path()});
		QVERIFY2(c15 == 0, qPrintable(o15));
		const QJsonObject frzObj = QJsonDocument::fromJson(o15.toUtf8()).object();
		QVERIFY(frzObj.value("frozen").toBool());
		QVERIFY(frzObj.value("peak_amplitude").toDouble() > 0.05);

		auto [c16, o16] = runCli({"status"});
		QVERIFY2(c16 == 0, qPrintable(o16));
		QVERIFY(o16.contains("[FROZEN]"));

		auto [c17, o17] = runCli({"--json", "track", "unfreeze", "CliBass", "--remove-file"});
		QVERIFY2(c17 == 0, qPrintable(o17));
		QVERIFY(!QJsonDocument::fromJson(o17.toUtf8()).object().value("frozen").toBool());

		auto [c18, o18] = runCli({"rpc", "ping"});
		QVERIFY2(c18 == 0, qPrintable(o18));
		QVERIFY(QJsonDocument::fromJson(o18.toUtf8()).object().value("pong").toBool());
	}

	void patternEditorFxAutomationAndSaveRpc()
	{
		OpenLoopsRpcServer server;
		int reqId = 1;
		auto callRpc = [&](const QString& method, const QJsonObject& params = {}) -> QJsonObject {
			QJsonObject req;
			req["jsonrpc"] = "2.0";
			req["id"] = reqId++;
			req["method"] = method;
			req["params"] = params;
			return server.dispatchRequest(req);
		};

		// 1. Hyphen/underscore-tolerant param matching on TripleOscillator
		const QJsonObject addOsc = callRpc("add_track", {
			{"name", "HyphenOsc"},
			{"instrument", "tripleoscillator"}
		});
		QVERIFY2(!addOsc.contains("error"), qPrintable(QJsonDocument(addOsc).toJson()));

		const QJsonObject setDetune = callRpc("set_param", {
			{"track", "HyphenOsc"},
			{"param", "osc_1_stereo_phase_detuning"},
			{"value", 45.0},
			{"normalized", false}
		});
		QVERIFY2(!setDetune.contains("error"), qPrintable(QJsonDocument(setDetune).toJson()));
		QVERIFY(std::fabs(setDetune["result"].toObject()["value"].toDouble() - 45.0) < 1e-3);

		// 2. Pattern Editor pitched-note support (PatternStore track)
		auto* ps = Engine::patternStore();
		QVERIFY(ps != nullptr);
		auto* patTrack = static_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, ps));
		QVERIFY(patTrack != nullptr);
		patTrack->loadInstrument("tripleoscillator");
		patTrack->setName("bass00");

		QJsonArray lydianNotes;
		const int keys[] = {41, 43, 45, 47, 48}; // F2, G2, A2, B2, C3 (F Lydian)
		for (int i = 0; i < 5; ++i)
		{
			lydianNotes.append(QJsonObject{
				{"key", keys[i]},
				{"start", i * (DefaultTicksPerBar / 8)},
				{"length", DefaultTicksPerBar / 8},
				{"volume", 110}
			});
		}
		const QJsonObject setPat = callRpc("set_pattern", {
			{"track", "bass00"},
			{"pattern", 0},
			{"bars", 1},
			{"notes", lydianNotes}
		});
		QVERIFY2(!setPat.contains("error"), qPrintable(QJsonDocument(setPat).toJson()));
		QCOMPARE(setPat["result"].toObject()["scope"].toString(), QString("pattern"));
		QCOMPARE(setPat["result"].toObject()["note_count"].toInt(), 5);

		auto* patClip = dynamic_cast<MidiClip*>(patTrack->getClip(0));
		QVERIFY(patClip != nullptr);
		QCOMPARE(patClip->notes().size(), size_t{5});

		// Pattern Editor track param lookup works via fallback without explicit pattern flag
		const QJsonObject patParams = callRpc("list_params", {{"track", "bass00"}});
		QVERIFY2(!patParams.contains("error"), qPrintable(QJsonDocument(patParams).toJson()));
		QVERIFY(!patParams["result"].toObject()["params"].toArray().isEmpty());

		// 3. FX Chain RPC (built-in effects in list_plugins + Mixer Channel FX + Track FX)
		const QJsonObject pluginsRes = callRpc("list_plugins");
		QVERIFY(!pluginsRes["result"].toObject()["builtin_effects"].toArray().isEmpty());

		const QJsonObject addFx = callRpc("add_effect", {
			{"channel", 0},
			{"effect", "gain_fx"}
		});
		// Fallback to any built-in effect if CLAP test effect isn't matched by name;
		// use 'clap' gain_fx or built-in 'compressor'
		QString chosenFx = "compressor";
		QJsonObject fxAddRes = addFx;
		if (fxAddRes.contains("error"))
		{
			fxAddRes = callRpc("add_effect", {{"channel", 0}, {"effect", chosenFx}});
		}
		else
		{
			chosenFx = "gain_fx";
		}
		QVERIFY2(!fxAddRes.contains("error"), qPrintable(QJsonDocument(fxAddRes).toJson()));
		QCOMPARE(fxAddRes["result"].toObject()["reused"].toBool(), false);

		// Idempotent reuse
		const QJsonObject fxReuseRes = callRpc("add_effect", {{"channel", 0}, {"effect", chosenFx}});
		QVERIFY2(!fxReuseRes.contains("error"), qPrintable(QJsonDocument(fxReuseRes).toJson()));
		QCOMPARE(fxReuseRes["result"].toObject()["reused"].toBool(), true);

		// List effects & toggle enabled + set Wet/Dry mix
		const QJsonObject fxListRes = callRpc("list_effects", {{"channel", 0}});
		QVERIFY2(!fxListRes.contains("error"), qPrintable(QJsonDocument(fxListRes).toJson()));
		QVERIFY(!fxListRes["result"].toObject()["effects"].toArray().isEmpty());

		const QJsonObject fxSetRes = callRpc("set_effect_param", {
			{"channel", 0},
			{"effect", 0},
			{"param", "wet_dry_mix"},
			{"value", 0.5},
			{"normalized", false}
		});
		QVERIFY2(!fxSetRes.contains("error"), qPrintable(QJsonDocument(fxSetRes).toJson()));
		QVERIFY(std::fabs(fxSetRes["result"].toObject()["value"].toDouble() - 0.5) < 1e-3);

		// 4. Automation Clip RPC (track param + effect param)
		QJsonArray sweepPts;
		sweepPts.append(QJsonObject{{"bar", 0.0}, {"value", 0.1}});
		sweepPts.append(QJsonObject{{"bar", 4.0}, {"value", 0.9}});
		const QJsonObject autoRes = callRpc("set_automation", {
			{"track", "HyphenOsc"},
			{"param", "osc_1_stereo_phase_detuning"},
			{"bar", 4},
			{"bars", 4},
			{"normalized", true},
			{"curve", "linear"},
			{"points", sweepPts}
		});
		QVERIFY2(!autoRes.contains("error"), qPrintable(QJsonDocument(autoRes).toJson()));
		QCOMPARE(autoRes["result"].toObject()["point_count"].toInt(), 2);
		QCOMPARE(autoRes["result"].toObject()["bars"].toInt(), 4);

		const QJsonObject autoFxRes = callRpc("set_automation", {
			{"channel", 0},
			{"effect", 0},
			{"param", "wet_dry_mix"},
			{"bar", 0},
			{"bars", 2},
			{"curve", "cubic"},
			{"points", QJsonArray{
				QJsonObject{{"bar", 0.0}, {"value", 0.0}},
				QJsonObject{{"bar", 2.0}, {"value", 1.0}}
			}}
		});
		QVERIFY2(!autoFxRes.contains("error"), qPrintable(QJsonDocument(autoFxRes).toJson()));

		// Remove effect cleanly
		const QJsonObject fxRmRes = callRpc("remove_effect", {{"channel", 0}, {"effect", 0}});
		QVERIFY2(!fxRmRes.contains("error"), qPrintable(QJsonDocument(fxRmRes).toJson()));

		// 4b. LOMM (OTT) searchable as "ott" + scriptable factory presets
		const QJsonObject addOtt = callRpc("add_effect", {{"channel", 0}, {"effect", "ott"}});
		QVERIFY2(!addOtt.contains("error"), qPrintable(QJsonDocument(addOtt).toJson()));
		QCOMPARE(addOtt["result"].toObject()["plugin"].toString(), QString("lomm"));

		// Switch to preset 3 (Tight Sub & Rolling Bass -> Mid/Low Split = 140 Hz)
		const QJsonObject setOttPreset = callRpc("set_effect_param", {
			{"channel", 0},
			{"effect", "ott"},
			{"param", "preset"},
			{"value", 3},
			{"normalized", false}
		});
		QVERIFY2(!setOttPreset.contains("error"), qPrintable(QJsonDocument(setOttPreset).toJson()));

		const QJsonObject ottList = callRpc("list_effects", {{"channel", 0}});
		const QJsonArray ottParams = ottList["result"].toObject()["effects"].toArray()[0].toObject()["params"].toArray();
		double split2Val = 0.0;
		for (const QJsonValue& pv : ottParams)
		{
			const QJsonObject po = pv.toObject();
			if (po["name"].toString() == "Mid/Low Split") { split2Val = po["value"].toDouble(); }
		}
		QVERIFY(std::fabs(split2Val - 140.0) < 1e-2);
		QVERIFY(!callRpc("remove_effect", {{"channel", 0}, {"effect", "ott"}}).contains("error"));

		// 5. Project Save RPC (.olp)
		QTemporaryDir saveDir;
		QVERIFY(saveDir.isValid());
		const QString saveTarget = saveDir.path() + "/scripted_jam";
		const QJsonObject saveRes = callRpc("save_project", {{"path", saveTarget}});
		QVERIFY2(!saveRes.contains("error"), qPrintable(QJsonDocument(saveRes).toJson()));
		const QString savedPath = saveRes["result"].toObject()["path"].toString();
		QVERIFY(savedPath.endsWith(".olp"));
		QVERIFY(QFileInfo::exists(savedPath));
		QVERIFY(QFileInfo(savedPath).size() > 0);
	}

	void readCapabilitiesAndSampleTracks()
	{
		OpenLoopsRpcServer server;
		const QString sockName = QString("openloops-rpc-read-test-%1").arg(QCoreApplication::applicationPid());
		QVERIFY(server.start(sockName));

		QTemporaryDir tmpDir;
		QVERIFY(tmpDir.isValid());
		const QString wavPath = tmpDir.path() + "/stem_vocals.wav";

		const QString pySdkDir = QStringLiteral(OPENLOOPS_PYTHON_DIR);
		const QString script = R"PY(
import math
import struct
import sys
import wave

sys.path.insert(0, sys.argv[1])
from openloops import Studio

sock_name = sys.argv[2]
wav_path = sys.argv[3]

# Write a short 0.5s mono 44.1kHz sine WAV for SampleClip loading
sr = 44100
n_frames = sr // 2
with wave.open(wav_path, "wb") as wf:
    wf.setnchannels(1)
    wf.setsampwidth(2)
    wf.setframerate(sr)
    samples = [int(12000 * math.sin(2 * math.pi * 440.0 * i / sr)) for i in range(n_frames)]
    wf.writeframes(struct.pack("<" + "h" * n_frames, *samples))

with Studio(socket_name=sock_name) as s:
    # 1. Enriched ping & get_state fields
    pong = s.ping()
    assert "undo_index" in pong and "undo_count" in pong, pong
    st = s.state()
    for key in ("project_path", "playhead_tick", "playhead_bar", "song_length_bars",
                "loop_enabled", "loop_start_tick", "loop_end_tick", "sample_tracks"):
        assert key in st, f"Missing {key} in get_state: {st.keys()}"

    # 2. SampleTrack create/reuse + SampleClip placement + readback
    bus = s.add_channel("Stems")
    st_res = s.add_sample_track("Vocals", mixer_channel=bus["index"], color="#4f8cff", volume=92.0, pan=-10.0)
    assert st_res["name"] == "Vocals" and st_res["reused"] is False, st_res
    assert st_res["mixer_channel"] == bus["index"], st_res
    assert st_res["color"] == "#4f8cff", st_res

    st_reuse = s.add_sample_track("Vocals")
    assert st_reuse["reused"] is True, st_reuse

    clip_res = s.add_sample_clip("Vocals", wav_path, bar=2.0, gain_db=-3.0, name="Vox Take 1", color="#ff5588")
    assert clip_res["track"] == "Vocals" and clip_res["track_created"] is False, clip_res
    assert abs(clip_res["start_bar"] - 2.0) < 1e-4, clip_res
    assert abs(clip_res["gain_db"] - (-3.0)) < 1e-4, clip_res
    assert clip_res["file_path"] == wav_path, clip_res
    assert clip_res["frames"] > 0 and clip_res["sample_rate"] > 0, clip_res

    # Auto-create a second SampleTrack directly from add_sample_clip
    drums_clip = s.add_sample_clip("Drums Stem", wav_path, bar=0.0, bars=2.0)
    assert drums_clip["track"] == "Drums Stem" and drums_clip["track_created"] is True, drums_clip
    assert abs(drums_clip["length_bars"] - 2.0) < 1e-4, drums_clip

    sample_tracks = s.sample_tracks()
    names = [t["name"] for t in sample_tracks]
    assert "Vocals" in names and "Drums Stem" in names, names
    vox_track = s.sample_tracks(track="Vocals")
    assert len(vox_track) == 1 and len(vox_track[0]["clips"]) == 1, vox_track
    assert vox_track[0]["clips"][0]["file_path"] == wav_path

    # 3. list_clips & get_notes
    synth = s.track("ReadSynth", "tripleoscillator")
    synth.loop([60, 64, 67], steps="x...x...x.......", bars=1)
    midi_clips = s.clips(track="ReadSynth", clip_type="midi")
    assert len(midi_clips) >= 1 and midi_clips[0]["note_count"] == 3, midi_clips

    notes_res = synth.notes(clip_index=0)
    assert notes_res["note_count"] == 3, notes_res
    assert [n["key"] for n in notes_res["notes"]] == [60, 64, 67], notes_res["notes"]

    sample_clips = s.clips(clip_type="sample")
    assert any(c["track"] == "Vocals" and c["file_path"] == wav_path for c in sample_clips), sample_clips

    # 4. list_automation
    s.set_automation(
        track="ReadSynth",
        param="vol",
        bar=0,
        bars=2,
        points=[{"bar": 0.0, "value": 0.2}, {"bar": 2.0, "value": 0.9}],
        normalized=True,
    )
    auto_tracks = s.automation()
    assert len(auto_tracks) >= 1, auto_tracks
    assert any(
        len(c.get("nodes", [])) >= 2 and len(c.get("targets", [])) >= 1
        for t in auto_tracks for c in t.get("clips", [])
    ), auto_tracks

    # 5. get_selection in headless mode
    sel = s.selection()
    assert sel["gui_available"] is False and sel["selected_clips"] == [], sel

    # 6. Audio I/O discovery, routing presets, pre-fader sends & external output pairs
    io_info = s.audio_io()
    assert io_info["output_channels"] >= 2 and len(io_info["output_pairs"]) >= 4, io_info

    dj = s.apply_routing_preset("dj_main_cue")
    assert dj["preset"] == "dj_main_cue", dj
    deck_a = dj["buses"]["deck_a"]
    cue_ch = dj["buses"]["cue"]
    pf_send = s.send(deck_a, cue_ch, amount=0.8, pre_fader=True)
    assert pf_send["pre_fader"] is True and abs(pf_send["amount"] - 0.8) < 1e-4, pf_send
    prefx_send = s.send(deck_a, cue_ch, amount=0.6, tap="pre_fx", muted=True, pan=-50.0, mono=True)
    assert prefx_send["tap"] == "pre_fx" and prefx_send["pre_fx"] is True, prefx_send
    assert prefx_send["muted"] is True and prefx_send["mono"] is True and abs(prefx_send["pan"] - (-50.0)) < 1e-3, prefx_send
    mix_chans = s.mixer()
    cue_entry = next(c for c in mix_chans if c["index"] == cue_ch)
    assert cue_entry["external_output_pair"] == 1 and cue_entry["export_jack_port"] is True, cue_entry
    deck_entry = next(c for c in mix_chans if c["index"] == deck_a)
    assert any(r["to"] == cue_ch and r["tap"] == "pre_fx" and r["muted"] and r["mono"] for r in deck_entry["sends"]), deck_entry

print("READ_CAPABILITIES_OK")
)PY";

		QProcess proc;
		proc.start(QStringLiteral("python3"), {QStringLiteral("-c"), script, pySdkDir, sockName, wavPath});
		QVERIFY2(proc.waitForStarted(5000), "Failed to start python3");

		QEventLoop loop;
		QTimer timeout;
		timeout.setSingleShot(true);
		connect(&proc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), &loop, &QEventLoop::quit);
		connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
		timeout.start(15000);
		loop.exec();

		const QByteArray stdOut = proc.readAllStandardOutput();
		const QByteArray stdErr = proc.readAllStandardError();
		QVERIFY2(proc.state() == QProcess::NotRunning,
			qPrintable(QString("Python read test timed out.\nstdout: %1\nstderr: %2").arg(QString(stdOut), QString(stdErr))));
		QVERIFY2(proc.exitCode() == 0,
			qPrintable(QString("Python read test failed (exit=%1).\nstdout: %2\nstderr: %3")
				.arg(proc.exitCode()).arg(QString(stdOut), QString(stdErr))));
		QVERIFY(stdOut.contains("READ_CAPABILITIES_OK"));
	}

	void liveTelemetryAndChordDetection()
	{
		OpenLoopsRpcServer server;
		auto callRpc = [&](const QString& method, const QJsonObject& params = {}) -> QJsonObject {
			return server.dispatchRequest(QJsonObject{
				{"jsonrpc", "2.0"},
				{"id", 1},
				{"method", method},
				{"params", params}
			});
		};

		// Create a track and publish a live C minor 7 chord (C4, Eb4, G4, Bb4) onto MidiLivePitchBus
		const QJsonObject addRes = callRpc("add_track", {{"name", "TonnetzPad"}, {"instrument", "tripleoscillator"}});
		QVERIFY2(!addRes.contains("error"), qPrintable(QJsonDocument(addRes).toJson()));

		InstrumentTrack* padTrack = nullptr;
		for (Track* t : Engine::getSong()->tracks())
		{
			if (t->type() == Track::Type::Instrument && t->name() == "TonnetzPad")
			{
				padTrack = static_cast<InstrumentTrack*>(t);
				break;
			}
		}
		QVERIFY(padTrack != nullptr);

		const uint32_t uid = padTrack->livePitchUid();
		MidiLivePitchBus::clearTrack(uid);
		MidiLivePitchBus::publishNoteOn(uid, 60); // C4
		MidiLivePitchBus::publishNoteOn(uid, 63); // Eb4
		MidiLivePitchBus::publishNoteOn(uid, 67); // G4
		MidiLivePitchBus::publishNoteOn(uid, 70); // Bb4

		const QJsonObject telResp = callRpc("get_telemetry", {{"active_only", true}});
		QVERIFY2(!telResp.contains("error"), qPrintable(QJsonDocument(telResp).toJson()));
		const QJsonObject tel = telResp["result"].toObject();

		QCOMPARE(tel["global_chord"].toString(), QStringLiteral("Cm7"));
		QCOMPARE(tel["global_chord_root"].toString(), QStringLiteral("C"));
		QCOMPARE(tel["global_chord_quality"].toString(), QStringLiteral("min7"));
		QCOMPARE(tel["global_active_notes"].toArray().size(), 4);
		QVERIFY(tel.contains("beat_phase") && tel.contains("bar_phase"));
		QVERIFY(tel["mixer_peaks"].toArray().size() >= 1);

		const QJsonArray tracks = tel["tracks"].toArray();
		QCOMPARE(tracks.size(), 1);
		QCOMPARE(tracks[0].toObject()["name"].toString(), QStringLiteral("TonnetzPad"));
		QCOMPARE(tracks[0].toObject()["chord"].toString(), QStringLiteral("Cm7"));

		MidiLivePitchBus::clearTrack(uid);
		const QJsonObject cleared = callRpc("get_telemetry", {{"active_only", true}})["result"].toObject();
		QCOMPARE(cleared["global_chord"].toString(), QString());
		QCOMPARE(cleared["tracks"].toArray().size(), 0);
	}

	void midiOutputAndPadLedRpc()
	{
		OpenLoopsRpcServer server;
		auto callRpc = [&](const QString& method, const QJsonObject& params = {}) -> QJsonObject {
			return server.dispatchRequest(QJsonObject{
				{"jsonrpc", "2.0"},
				{"id", 1},
				{"method", method},
				{"params", params}
			});
		};

		const QJsonObject listResp = callRpc("list_midi_outputs");
		QVERIFY2(!listResp.contains("error"), qPrintable(QJsonDocument(listResp).toJson()));
		const QJsonObject listRes = listResp["result"].toObject();
		QVERIFY(listRes.contains("available"));
		QVERIFY(listRes.contains("is_raw"));
		QVERIFY(listRes.contains("outputs"));

		// In headless test environment AudioEngine uses MidiDummy (raw=true) or ALSA;
		// when raw or writable ports exist, verify single and batch send_midi_out succeed cleanly.
		if (listRes["is_raw"].toBool() || !listRes["outputs"].toArray().isEmpty())
		{
			const QJsonObject singleResp = callRpc("send_midi_out", {
				{"type", "note_on"},
				{"channel", 1},
				{"note", 36},
				{"color", 21}
			});
			QVERIFY2(!singleResp.contains("error"), qPrintable(QJsonDocument(singleResp).toJson()));
			QCOMPARE(singleResp["result"].toObject()["sent"].toInt(), 1);

			const QJsonArray batch = {
				QJsonObject{{"type", "note_on"}, {"channel", 1}, {"note", 0}, {"color", 5}},
				QJsonObject{{"type", "cc"}, {"channel", 1}, {"cc", 117}, {"value", 127}},
				QJsonObject{{"type", "note_off"}, {"channel", 1}, {"note", 0}, {"velocity", 0}},
			};
			const QJsonObject batchResp = callRpc("send_midi_out", {{"events", batch}});
			QVERIFY2(!batchResp.contains("error"), qPrintable(QJsonDocument(batchResp).toJson()));
			QCOMPARE(batchResp["result"].toObject()["sent"].toInt(), 3);
		}

		// Verify poll_midi_in RPC reads external MIDI events pushed to MidiRouter
		const uint64_t beforeSeq = MidiRouter::instance()->latestIncomingEventSeq();
		MidiEvent extNote(MidiNoteOn, 0, 64, 112);
		extNote.setSource(MidiEvent::Source::External);
		MidiRouter::instance()->recordActivityRT(extNote);

		const QJsonObject pollResp = callRpc("poll_midi_in", {
			{"since_seq", static_cast<qint64>(beforeSeq)},
			{"max_events", 16}
		});
		QVERIFY2(!pollResp.contains("error"), qPrintable(QJsonDocument(pollResp).toJson()));
		const QJsonObject pollRes = pollResp["result"].toObject();
		QVERIFY(pollRes["latest_seq"].toInteger() > static_cast<qint64>(beforeSeq));
		const QJsonArray polledEvents = pollRes["events"].toArray();
		QCOMPARE(polledEvents.size(), 1);
		QCOMPARE(polledEvents[0].toObject()["type"].toString(), QStringLiteral("note_on"));
		QCOMPARE(polledEvents[0].toObject()["note"].toInt(), 64);
		QCOMPARE(polledEvents[0].toObject()["velocity"].toInt(), 112);
	}
};

QTEST_MAIN(RpcServerTest)
#include "RpcServerTest.moc"
