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
#include <QProcess>
#include <QTimer>
#include <QtTest>

#include "ClapManager.h"
#include "Engine.h"
#include "Instrument.h"
#include "InstrumentTrack.h"
#include "MidiClip.h"
#include "OpenLoopsRpcServer.h"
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
    assert len(styles) == 5, styles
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
};

QTEST_MAIN(RpcServerTest)
#include "RpcServerTest.moc"
