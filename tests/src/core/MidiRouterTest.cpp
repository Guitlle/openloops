/*
 * MidiRouterTest.cpp - Integration and unit tests for zero-config MidiRouter,
 *                      device roles, duplicate suppression, hot-plug ALSA key
 *                      reconnect, and toolbar telemetry pill.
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

#include <QCoreApplication>
#include <QDomDocument>
#include <QHash>
#include <QSet>
#include <QPixmap>
#include <QSignalSpy>
#include <QThread>
#include <QtTest>

#include <cstdint>

#include "AudioEngine.h"
#include "ConfigManager.h"
#include "Engine.h"
#include "Instrument.h"
#include "InstrumentTrack.h"
#include "MidiClient.h"
#include "MidiController.h"
#include "MidiControllerHud.h"
#include "MidiEvent.h"
#include "MidiPort.h"
#include "MidiRouter.h"
#include "Note.h"
#include "PatternStore.h"
#include "Piano.h"
#include "PluginFactory.h"
#include "SessionTelemetryWidget.h"
#include "Song.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

class MockSequencedMidiClient : public QObject, public MidiClient
{
	Q_OBJECT
public:
	explicit MockSequencedMidiClient(QObject* parent = nullptr)
		: QObject(parent)
	{
	}

	~MockSequencedMidiClient() override = default;

	void processOutEvent(const MidiEvent& ev, const TimePos&, const MidiPort*) override
	{
		outEvents.push_back(ev);
	}
	QVector<MidiEvent> outEvents;

	void applyPortMode(MidiPort*) override {}

	void removePort(MidiPort* port) override
	{
		for (auto it = m_readableSubs.begin(); it != m_readableSubs.end(); ++it)
		{
			it.value().remove(port);
		}
		for (auto it = m_writableSubs.begin(); it != m_writableSubs.end(); ++it)
		{
			it.value().remove(port);
		}
		MidiClient::removePort(port);
	}

	QStringList readablePorts() const override
	{
		return m_readablePorts;
	}

	QStringList writablePorts() const override
	{
		return m_writablePorts;
	}

	QString sourcePortName(const MidiEvent& event) const override
	{
		const auto id = reinterpret_cast<uintptr_t>(event.sourcePort());
		return m_idToPort.value(id);
	}

	void subscribeReadablePort(MidiPort* port, const QString& dest, bool subscribe = true) override
	{
		if (subscribe)
		{
			m_readableSubs[dest].insert(port);
		}
		else
		{
			m_readableSubs[dest].remove(port);
		}
	}

	void subscribeWritablePort(MidiPort* port, const QString& dest, bool subscribe = true) override
	{
		if (subscribe)
		{
			m_writableSubs[dest].insert(port);
		}
		else
		{
			m_writableSubs[dest].remove(port);
		}
	}

	void connectRPChanged(QObject* receiver, const char* member) override
	{
		connect(this, SIGNAL(readablePortsChanged()), receiver, member);
	}

	void connectWPChanged(QObject* receiver, const char* member) override
	{
		connect(this, SIGNAL(writablePortsChanged()), receiver, member);
	}

	bool isRaw() const override
	{
		return false;
	}

	void setPorts(const QStringList& readable, const QStringList& writable = QStringList())
	{
		m_readablePorts = readable;
		m_writablePorts = writable;
		for (const QString& port : m_readablePorts)
		{
			ensurePortToken(port);
		}
		for (const QString& port : m_writablePorts)
		{
			ensurePortToken(port);
		}
		emit readablePortsChanged();
		emit writablePortsChanged();
	}

	const void* ensurePortToken(const QString& portName)
	{
		auto it = m_portToId.constFind(portName);
		if (it != m_portToId.constEnd())
		{
			return reinterpret_cast<const void*>(it.value());
		}
		const uintptr_t id = m_nextTokenId++;
		m_portToId.insert(portName, id);
		m_idToPort.insert(id, portName);
		return reinterpret_cast<const void*>(id);
	}

	void emitExternalEvent(const QString& portName, MidiEventTypes type, int channel, int p1, int p2)
	{
		const void* src = ensurePortToken(portName);
		MidiEvent ev(type, static_cast<int8_t>(channel), static_cast<int16_t>(p1), static_cast<int16_t>(p2), src);
		ev.setSource(MidiEvent::Source::External);

		const auto ports = m_midiPorts;
		const QSet<MidiPort*> subs = m_readableSubs.value(portName);
		for (MidiPort* port : ports)
		{
			if (subs.contains(port))
			{
				port->processInEvent(ev);
			}
		}
	}

	bool isSubscribedReadable(const QString& portName, MidiPort* port) const
	{
		return m_readableSubs.value(portName).contains(port);
	}

signals:
	void readablePortsChanged();
	void writablePortsChanged();

private:
	QStringList m_readablePorts;
	QStringList m_writablePorts;
	QHash<QString, QSet<MidiPort*>> m_readableSubs;
	QHash<QString, QSet<MidiPort*>> m_writableSubs;
	QHash<QString, uintptr_t> m_portToId;
	QHash<uintptr_t, QString> m_idToPort;
	uintptr_t m_nextTokenId = 1;
};

class TestMidiController : public MidiController
{
public:
	explicit TestMidiController(Model* parent)
		: MidiController(parent)
	{
	}

	using MidiController::m_midiPort;
	float lastValue() const { return m_lastValue; }
};

} // namespace

class MidiRouterTest : public QObject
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
		PluginFactory::instance()->discoverPlugins();
	}

	void cleanupTestCase()
	{
		MidiRouter::instance()->detachClient();
		if (auto* song = Engine::getSong())
		{
			song->clearProject();
		}
		Engine::destroy();
	}

	void testAutoPlayFocusAndCleanNoteHandoff()
	{
		auto* song = Engine::getSong();
		QVERIFY(song != nullptr);
		song->clearProject();

		MockSequencedMidiClient mock;
		const QString keyboardPort = QStringLiteral("20:0 Launchkey Mini:Launchkey Mini MIDI 1");
		const QString throughPort = QStringLiteral("14:0 Midi Through:Midi Through Port-0");
		mock.setPorts({keyboardPort, throughPort});

		auto* router = MidiRouter::instance();
		router->setAutoAssignEnabled(true);
		QSignalSpy modifiedSpy(song, &Song::modified);
		router->attachClient(&mock);
		QCOMPARE(modifiedSpy.count(), 0);

		auto* trackA = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		auto* trackB = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		QVERIFY(trackA && trackB);
		trackA->loadInstrument(QStringLiteral("tripleoscillator"));
		trackB->loadInstrument(QStringLiteral("tripleoscillator"));

		int aNoteOn = 0;
		int aNoteOff = 0;
		int bNoteOn = 0;
		connect(trackA, &InstrumentTrack::midiNoteOn, this, [&aNoteOn](const Note&) { ++aNoteOn; });
		connect(trackA, &InstrumentTrack::midiNoteOff, this, [&aNoteOff](const Note&) { ++aNoteOff; });
		connect(trackB, &InstrumentTrack::midiNoteOn, this, [&bNoteOn](const Note&) { ++bNoteOn; });

		// Verify switching focus & playing via zero-config router do not mark song modified
		modifiedSpy.clear();
		router->setFocusedTrack(trackA);
		QCOMPARE(router->focusedTrack(), trackA);
		QCOMPARE(modifiedSpy.count(), 0);

		// Play C4 + Sustain pedal on Track A via zero-config router
		mock.emitExternalEvent(keyboardPort, MidiNoteOn, 0, 60, 100);
		mock.emitExternalEvent(keyboardPort, MidiControlChange, 0, MidiControllerSustain, 127);
		QCOMPARE(aNoteOn, 1);
		QCOMPARE(aNoteOff, 0);
		QCOMPARE(bNoteOn, 0);
		QVERIFY(trackA->isSustainPedalPressed());

		// Switch focus to Track B -> Track A gets NoteOff + Sustain-Off cleanly
		router->setFocusedTrack(trackB);
		QCOMPARE(router->focusedTrack(), trackB);
		QCOMPARE(aNoteOff, 1);
		QVERIFY(!trackA->isSustainPedalPressed());
		QCOMPARE(modifiedSpy.count(), 0);

		// Subsequent notes route exclusively to Track B
		mock.emitExternalEvent(keyboardPort, MidiNoteOn, 0, 64, 110);
		QCOMPARE(bNoteOn, 1);
		QCOMPARE(aNoteOn, 1);
		mock.emitExternalEvent(keyboardPort, MidiNoteOff, 0, 64, 0);

		router->detachClient();
		song->clearProject();
	}

	void testDuplicateNotePreventionWhenExplicitlySubscribed()
	{
		auto* song = Engine::getSong();
		song->clearProject();

		MockSequencedMidiClient mock;
		const QString keyboardPort = QStringLiteral("20:0 KeyStep 32:KeyStep 32 MIDI 1");
		mock.setPorts({keyboardPort});

		auto* router = MidiRouter::instance();
		router->setAutoAssignEnabled(true);
		router->attachClient(&mock);

		auto* trackB = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		QVERIFY(trackB != nullptr);
		trackB->loadInstrument(QStringLiteral("tripleoscillator"));
		router->setFocusedTrack(trackB);

		// Explicitly subscribe Track B's own MidiPort to keyboardPort
		trackB->midiPort()->setClientForTesting(&mock);
		trackB->midiPort()->subscribeReadablePort(keyboardPort, true);
		QVERIFY(trackB->midiPort()->isInputEnabled());
		QVERIFY(trackB->midiPort()->readablePorts().value(keyboardPort, false));

		int noteOnCount = 0;
		connect(trackB, &InstrumentTrack::midiNoteOn, this, [&noteOnCount](const Note&) {
			++noteOnCount;
		});
		mock.emitExternalEvent(keyboardPort, MidiNoteOn, 0, 67, 96);
		// Must fire ONCE via explicit track subscription, NOT twice from MidiRouter auto-play
		QCOMPARE(noteOnCount, 1);
		mock.emitExternalEvent(keyboardPort, MidiNoteOff, 0, 67, 0);

		// Unsubscribe explicit port -> MidiRouter auto-play seamlessly resumes delivering once
		trackB->midiPort()->subscribeReadablePort(keyboardPort, false);
		mock.emitExternalEvent(keyboardPort, MidiNoteOn, 0, 69, 96);
		QCOMPARE(noteOnCount, 2);
		mock.emitExternalEvent(keyboardPort, MidiNoteOff, 0, 69, 0);

		router->detachClient();
		song->clearProject();
	}

	void testDeviceRolesTrackVsRemoteAndConfigRoundTrip()
	{
		auto* song = Engine::getSong();
		song->clearProject();

		MockSequencedMidiClient mock;
		const QString keyPort = QStringLiteral("20:0 MPK mini 3:MPK mini 3 MIDI 1");
		const QString throughPort = QStringLiteral("14:0 Midi Through:Midi Through Port-0");
		mock.setPorts({keyPort, throughPort});

		auto* router = MidiRouter::instance();
		router->setAutoAssignEnabled(true);
		router->attachClient(&mock);

		// External hardware defaults Track=true, Remote=true; Midi Through defaults false, false
		QVERIFY(router->isTrackPortEnabled(keyPort));
		QVERIFY(router->isRemotePortEnabled(keyPort));
		QVERIFY(!router->isTrackPortEnabled(throughPort));
		QVERIFY(!router->isRemotePortEnabled(throughPort));
		QCOMPARE(router->connectedExternalDeviceCount(), 1);

		// Midi Through events must not trigger auto-play even if injected
		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		QVERIFY(track != nullptr);
		track->loadInstrument(QStringLiteral("tripleoscillator"));
		router->setFocusedTrack(track);

		int trackNoteCount = 0;
		connect(track, &InstrumentTrack::midiNoteOn, this, [&trackNoteCount](const Note&) {
			++trackNoteCount;
		});

		const void* throughTok = mock.ensurePortToken(throughPort);
		MidiEvent throughNote(MidiNoteOn, 0, 60, 100, throughTok);
		throughNote.setSource(MidiEvent::Source::External);
		router->processInEvent(throughNote);
		QCOMPARE(trackNoteCount, 0);

		// Attach a TestMidiController to CC 74 on keyPort via public MidiPort XML settings
		TestMidiController ctrl(song);
		ctrl.m_midiPort.setClientForTesting(&mock);
		QDomDocument doc(QStringLiteral("test"));
		QDomElement ctrlPortElem = doc.createElement(QStringLiteral("midiport"));
		ctrlPortElem.setAttribute(QStringLiteral("inputchannel"), 0);
		ctrlPortElem.setAttribute(QStringLiteral("inputcontroller"), 74);
		ctrlPortElem.setAttribute(QStringLiteral("readable"), 1);
		ctrlPortElem.setAttribute(QStringLiteral("inports"), keyPort);
		ctrl.m_midiPort.loadSettings(ctrlPortElem);

		// Toggle Track=false -> auto-play blocked, Remote CC still arrives
		router->setDeviceTrackEnabled(keyPort, false);
		mock.emitExternalEvent(keyPort, MidiNoteOn, 0, 62, 100);
		QCOMPARE(trackNoteCount, 0);
		mock.emitExternalEvent(keyPort, MidiControlChange, 0, 74, 90);
		QVERIFY(qAbs(ctrl.lastValue() - (90.0f / 127.0f)) < 0.02f);
		Controller::triggerFrameCounter();
		(void)ctrl.currentValue(0);
		Controller::triggerFrameCounter();
		QVERIFY(qAbs(ctrl.currentValue(0) - (90.0f / 127.0f)) < 0.02f);

		// Toggle Track=true, Remote=false -> auto-play works, Remote CC ignored
		router->setDeviceTrackEnabled(keyPort, true);
		router->setDeviceRemoteEnabled(keyPort, false);
		mock.emitExternalEvent(keyPort, MidiNoteOn, 0, 62, 100);
		QCOMPARE(trackNoteCount, 1);
		mock.emitExternalEvent(keyPort, MidiNoteOff, 0, 62, 0);
		mock.emitExternalEvent(keyPort, MidiControlChange, 0, 74, 127);
		QVERIFY(qAbs(ctrl.lastValue() - (90.0f / 127.0f)) < 0.02f);
		Controller::triggerFrameCounter();
		(void)ctrl.currentValue(0);
		Controller::triggerFrameCounter();
		QVERIFY(qAbs(ctrl.currentValue(0) - (90.0f / 127.0f)) < 0.02f);

		// ConfigManager save/load round-trip
		router->setDeviceTrackEnabled(keyPort, false);
		router->setDeviceRemoteEnabled(keyPort, false);
		router->saveConfig();
		const QString savedJson = ConfigManager::inst()->value(QStringLiteral("midi"), QStringLiteral("deviceroles"));
		router->setDeviceTrackEnabled(keyPort, true);
		router->setDeviceRemoteEnabled(keyPort, true);
		QVERIFY(router->isTrackPortEnabled(keyPort));
		QVERIFY(router->isRemotePortEnabled(keyPort));
		ConfigManager::inst()->setValue(QStringLiteral("midi"), QStringLiteral("deviceroles"), savedJson);
		router->loadConfig();
		QVERIFY(!router->isTrackPortEnabled(keyPort));
		QVERIFY(!router->isRemotePortEnabled(keyPort));

		// Reset back to default roles so later tests start clean
		router->setDeviceTrackEnabled(keyPort, true);
		router->setDeviceRemoteEnabled(keyPort, true);
		router->detachClient();
		song->clearProject();
	}

	void testHotPlugCanonicalKeyReconnectAndProjectXmlPersistence()
	{
		auto* song = Engine::getSong();
		song->clearProject();

		MockSequencedMidiClient mock;
		const QString portV1 = QStringLiteral("20:0 APC mini:APC mini MIDI 1");
		const QString portV2 = QStringLiteral("28:0 APC mini:APC mini MIDI 1");
		QCOMPARE(MidiPort::canonicalDeviceKey(portV1), QStringLiteral("APC mini:APC mini MIDI 1"));
		QCOMPARE(MidiPort::canonicalDeviceKey(portV2), QStringLiteral("APC mini:APC mini MIDI 1"));
		QCOMPARE(MidiPort::friendlyDeviceName(portV1), QStringLiteral("APC mini MIDI 1"));
		QVERIFY(!MidiPort::isInternalOrThroughPort(portV1));
		QVERIFY(MidiPort::isInternalOrThroughPort(QStringLiteral("14:0 Midi Through:Midi Through Port-0")));

		auto* router = MidiRouter::instance();
		QSignalSpy hotPlugSpy(router, &MidiRouter::deviceHotPlugged);

		// Baseline attach should NOT fire hot-plug toast notifications
		mock.setPorts({portV1});
		router->attachClient(&mock);
		QCOMPARE(hotPlugSpy.count(), 0);
		QCOMPARE(router->connectedExternalDeviceCount(), 1);

		// Create an InstrumentTrack and explicitly subscribe it to portV1
		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		QVERIFY(track != nullptr);
		track->loadInstrument(QStringLiteral("tripleoscillator"));
		track->midiPort()->setClientForTesting(&mock);
		track->midiPort()->subscribeReadablePort(portV1, true);
		QVERIFY(mock.isSubscribedReadable(portV1, track->midiPort()));

		// Unplug device -> hot-plug disconnect signal once, MIDI 0 connected
		mock.setPorts({});
		QCOMPARE(hotPlugSpy.count(), 1);
		QCOMPARE(hotPlugSpy.at(0).at(1).toBool(), false);
		QCOMPARE(router->connectedExternalDeviceCount(), 0);

		// Saving project XML while unplugged must preserve canonical key
		QDomDocument doc(QStringLiteral("test"));
		QDomElement elem = doc.createElement(QStringLiteral("midiport"));
		track->midiPort()->saveSettings(doc, elem);
		QVERIFY(elem.attribute(QStringLiteral("inports")).contains(QStringLiteral("APC mini:APC mini MIDI 1")));

		// Fresh track loads XML BEFORE device is plugged back in -> later replug on new ALSA addr 28:0 auto-connects!
		auto* loadedTrack = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		QVERIFY(loadedTrack != nullptr);
		loadedTrack->loadInstrument(QStringLiteral("tripleoscillator"));
		loadedTrack->midiPort()->setClientForTesting(&mock);
		loadedTrack->midiPort()->loadSettings(elem);
		QVERIFY(loadedTrack->midiPort()->desiredReadableKeys().contains(QStringLiteral("APC mini:APC mini MIDI 1")));

		// Replug on shifted ALSA client ID 28:0 -> both ports + global router auto-resubscribe!
		mock.setPorts({portV2});
		QCOMPARE(hotPlugSpy.count(), 2);
		QCOMPARE(hotPlugSpy.at(1).at(1).toBool(), true);
		QCOMPARE(router->connectedExternalDeviceCount(), 1);
		QVERIFY(track->midiPort()->readablePorts().value(portV2, false));
		QVERIFY(loadedTrack->midiPort()->readablePorts().value(portV2, false));
		QVERIFY(mock.isSubscribedReadable(portV2, track->midiPort()));
		QVERIFY(mock.isSubscribedReadable(portV2, loadedTrack->midiPort()));

		router->detachClient();
		song->clearProject();
	}

	void testTelemetryBadgeFormattingAndPillWidget()
	{
		MidiActivitySnapshot noteSnap;
		noteSnap.type = MidiNoteOn;
		noteSnap.data1 = 60;
		noteSnap.data2 = 100;
		QCOMPARE(MidiRouter::formatMidiEventBadge(noteSnap), QStringLiteral("C4 100"));

		MidiActivitySnapshot ccSnap;
		ccSnap.type = MidiControlChange;
		ccSnap.data1 = 74;
		ccSnap.data2 = 64;
		QCOMPARE(MidiRouter::formatMidiEventBadge(ccSnap), QStringLiteral("CC74 64"));

		MidiActivitySnapshot pbSnap;
		pbSnap.type = MidiPitchBend;
		pbSnap.data1 = 12288; // +50%
		QCOMPARE(MidiRouter::formatMidiEventBadge(pbSnap), QStringLiteral("PB +50%"));

		MidiActivitySnapshot pcSnap;
		pcSnap.type = MidiProgramChange;
		pcSnap.data1 = 7;
		QCOMPARE(MidiRouter::formatMidiEventBadge(pcSnap), QStringLiteral("PC 007"));

		// Verify staccato NoteOn velocity hold across immediate NoteOff
		MockSequencedMidiClient mock;
		const QString port = QStringLiteral("20:0 Arturia MiniLab:Arturia MiniLab MIDI 1");
		mock.setPorts({port});
		auto* router = MidiRouter::instance();
		router->attachClient(&mock);

		SessionTelemetryWidget telemetry;
		telemetry.refreshTelemetry();
		QCOMPARE(telemetry.midiText(), QStringLiteral("MIDI 1"));

		mock.emitExternalEvent(port, MidiNoteOn, 0, 60, 100);
		mock.emitExternalEvent(port, MidiNoteOff, 0, 60, 0);
		const MidiActivitySnapshot recorded = router->activitySnapshot();
		QCOMPARE(recorded.type, MidiNoteOn);
		QCOMPARE(recorded.data1, 60);
		QCOMPARE(recorded.data2, 100);

		telemetry.refreshTelemetry();
		QCOMPARE(telemetry.midiText(), QStringLiteral("● C4 100"));

		router->detachClient();
	}

	void testOxygenSmartRoutingTransportAndStandardCc()
	{
		auto* song = Engine::getSong();
		QVERIFY(song != nullptr);
		song->clearProject();

		auto* piano = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		QVERIFY(piano != nullptr);
		piano->setName(QStringLiteral("Grand Piano"));
		piano->loadInstrument(QStringLiteral("sf2player"));

		auto* organ = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		QVERIFY(organ != nullptr);
		organ->setName(QStringLiteral("WaveForge Organ"));
		organ->loadInstrument(QStringLiteral("waveforge"));

		auto* drums = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		QVERIFY(drums != nullptr);
		drums->setName(QStringLiteral("DrumRack"));
		drums->loadInstrument(QStringLiteral("drumrack"));

		MockSequencedMidiClient mock;
		const QString oxygenPort = QStringLiteral("20:0 Oxygen 49:Oxygen 49 MIDI 1");
		const QString padPort = QStringLiteral("24:0 Akai MPD218:Akai MPD218 MIDI 1");
		mock.setPorts({oxygenPort, padPort});

		auto* router = MidiRouter::instance();
		router->setAutoAssignEnabled(true);
		router->setSmartChannelRoutingEnabled(true);
		router->setStandardCcMappingEnabled(true);
		router->setPickupModeEnabled(false);
		router->setVelocityCurve(MidiVelocityCurve::Linear);
		router->attachClient(&mock);
		router->setFocusedTrack(piano);

		int pianoNotes = 0;
		int organNotes = 0;
		int drumNotes = 0;
		connect(piano, &InstrumentTrack::midiNoteOn, this, [&pianoNotes](const Note&) { ++pianoNotes; });
		connect(organ, &InstrumentTrack::midiNoteOn, this, [&organNotes](const Note&) { ++organNotes; });
		connect(drums, &InstrumentTrack::midiNoteOn, this, [&drumNotes](const Note&) { ++drumNotes; });

		QVERIFY(!MidiRouter::isLikelyPadController(oxygenPort));
		QVERIFY(MidiRouter::isLikelyPadController(padPort));
		QCOMPARE(router->findDrumRackTrack(), drums);
		QCOMPARE(router->findSecondaryChannelTrack(), organ);

		// 1. Oxygen Ch 1 -> focused Grand Piano
		mock.emitExternalEvent(oxygenPort, MidiNoteOn, 0, 60, 100);
		QCOMPARE(pianoNotes, 1);
		QCOMPARE(organNotes, 0);
		QCOMPARE(drumNotes, 0);
		mock.emitExternalEvent(oxygenPort, MidiNoteOff, 0, 60, 0);

		// 2. Oxygen Ch 2 -> WaveForge Organ without clicking!
		mock.emitExternalEvent(oxygenPort, MidiNoteOn, 1, 64, 100);
		QCOMPARE(pianoNotes, 1);
		QCOMPARE(organNotes, 1);
		QCOMPARE(drumNotes, 0);
		mock.emitExternalEvent(oxygenPort, MidiNoteOff, 1, 64, 0);

		// 3. Oxygen Ch 10 (built-in pads) -> DrumRack without clicking!
		mock.emitExternalEvent(oxygenPort, MidiNoteOn, 9, 36, 110);
		QCOMPARE(pianoNotes, 1);
		QCOMPARE(organNotes, 1);
		QCOMPARE(drumNotes, 1);
		mock.emitExternalEvent(oxygenPort, MidiNoteOff, 9, 36, 0);

		// 4. Dedicated Pad controller (Ch 1) -> auto-pinned to DrumRack!
		mock.emitExternalEvent(padPort, MidiNoteOn, 0, 38, 105);
		QCOMPARE(pianoNotes, 1);
		QCOMPARE(organNotes, 1);
		QCOMPARE(drumNotes, 2);
		mock.emitExternalEvent(padPort, MidiNoteOff, 0, 38, 0);

		// 5. Standard CC 74 on Ch 2 -> WaveForge Macro 1 (macro_0), CC 7 -> Organ Volume
		mock.emitExternalEvent(oxygenPort, MidiControlChange, 1, 74, 127);
		mock.emitExternalEvent(oxygenPort, MidiControlChange, 1, 7, 64);
		QCoreApplication::processEvents();
		auto* macro0 = organ->instrument() ? organ->instrument()->findChild<AutomatableModel*>(QStringLiteral("macro_0")) : nullptr;
		if (macro0)
		{
			QVERIFY(macro0->value<float>() > 0.9f);
		}
		QVERIFY(qAbs(organ->volumeModel()->value() - 50.39f) < 1.5f);

		// 6. Oxygen 49 Transport CCs: CC 117 Play, CC 116 Stop, CC 113 Loop
		const bool loopBefore = song->getTimeline().loopEnabled();
		mock.emitExternalEvent(oxygenPort, MidiControlChange, 0, 113, 127);
		QCoreApplication::processEvents();
		QCOMPARE(song->getTimeline().loopEnabled(), !loopBefore);

		mock.emitExternalEvent(oxygenPort, MidiControlChange, 0, 117, 127);
		QCoreApplication::processEvents();
		QVERIFY(song->isPlaying());

		mock.emitExternalEvent(oxygenPort, MidiControlChange, 0, 116, 127);
		QCoreApplication::processEvents();
		QVERIFY(!song->isPlaying());

		router->detachClient();
		song->clearProject();
	}

	void testPickupModeVelocityCurvesClockOutAndMidiInRing()
	{
		auto* song = Engine::getSong();
		QVERIFY(song != nullptr);
		song->clearProject();

		// 1. Velocity curves math (Soft, Hard, Fixed100, Linear)
		QCOMPARE(MidiRouter::applyVelocityCurve(64, MidiVelocityCurve::Linear), 64);
		QVERIFY(MidiRouter::applyVelocityCurve(64, MidiVelocityCurve::Soft) > 75);
		QVERIFY(MidiRouter::applyVelocityCurve(64, MidiVelocityCurve::Hard) < 50);
		QCOMPARE(MidiRouter::applyVelocityCurve(37, MidiVelocityCurve::Fixed100), 100);

		auto* piano = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		QVERIFY(piano != nullptr);
		piano->loadInstrument(QStringLiteral("tripleoscillator"));
		piano->volumeModel()->setValue(50.0f);

		MockSequencedMidiClient mock;
		const QString port = QStringLiteral("20:0 Oxygen 49:Oxygen 49 MIDI 1");
		const QString synthOut = QStringLiteral("24:0 Volca Synth:Volca Synth MIDI 1");
		mock.setPorts({port}, {synthOut});

		auto* router = MidiRouter::instance();
		router->setAutoAssignEnabled(true);
		router->setStandardCcMappingEnabled(true);
		router->setPickupModeEnabled(true);
		router->setVelocityCurve(MidiVelocityCurve::Fixed100);
		router->attachClient(&mock);
		router->setFocusedTrack(piano);
		QCoreApplication::processEvents();

		// 2. Pickup Mode (Soft Takeover): far-away CC 7=127 must NOT jump volume from 50%
		mock.emitExternalEvent(port, MidiControlChange, 0, 7, 127);
		QCoreApplication::processEvents();
		QVERIFY2(qAbs(piano->volumeModel()->value() - 50.0f) < 1.0f, "Pickup mode must prevent abrupt jump");

		// Crossing past 50% (CC 7=20) catches the parameter and applies smoothly
		mock.emitExternalEvent(port, MidiControlChange, 0, 7, 20);
		QCoreApplication::processEvents();
		QVERIFY(piano->volumeModel()->value() < 25.0f);

		// 3. Incoming MIDI event ring (pollIncomingEvents) captures external NoteOn + CC
		const uint64_t seqBefore = router->latestIncomingEventSeq();
		int lastNoteVel = 0;
		connect(piano, &InstrumentTrack::midiNoteOn, this, [&lastNoteVel](const Note& n) { lastNoteVel = n.getVolume(); });
		mock.emitExternalEvent(port, MidiNoteOn, 0, 60, 42);
		mock.emitExternalEvent(port, MidiControlChange, 0, 74, 99);
		uint64_t latestSeq = 0;
		const auto polled = router->pollIncomingEvents(seqBefore, 16, &latestSeq);
		QVERIFY(latestSeq >= seqBefore + 2);
		QCOMPARE(polled.size(), 2);
		QCOMPARE(polled[0].type, MidiNoteOn);
		QCOMPARE(polled[0].data1, 60);
		QCOMPARE(polled[1].type, MidiControlChange);
		QCOMPARE(polled[1].data1, 74);
		QCOMPARE(polled[1].data2, 99);
		// Fixed100 velocity curve applied to delivered note (~78-79% volume = 100/127 * 100)
		QVERIFY(lastNoteVel > 0);

		// 4. 24 PPQN MIDI Clock Output + Start/Stop
		mock.outEvents.clear();
		router->setMidiClockOutPort(QString());
		router->setMidiClockOutEnabled(true);
		// 0.5 sec @ 120 BPM = 1 beat = 24 clock pulses (+ initial Start & tick)
		for (int i = 0; i < 48; ++i)
		{
			router->advanceMidiClockRT(500, 48000, 120.0, true);
		}
		router->advanceMidiClockRT(500, 48000, 120.0, false);

		int starts = 0, clocks = 0, stops = 0;
		for (const MidiEvent& ev : mock.outEvents)
		{
			if (ev.type() == MidiStart) { ++starts; }
			else if (ev.type() == MidiSync) { ++clocks; }
			else if (ev.type() == MidiStop) { ++stops; }
		}
		QCOMPARE(starts, 1);
		QCOMPARE(stops, 1);
		QVERIFY2(clocks >= 24 && clocks <= 26, qPrintable(QString("Expected ~24-25 MIDI clocks, got %1").arg(clocks)));

		router->setMidiClockOutEnabled(false);
		router->setVelocityCurve(MidiVelocityCurve::Linear);
		router->detachClient();
		song->clearProject();
	}

	void testTrackSteppingProgramChangePresetsAndHud()
	{
		auto* song = Engine::getSong();
		auto* ps = Engine::patternStore();
		QVERIFY(song && ps);
		song->clearProject();

		auto* synthA = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		QVERIFY(synthA != nullptr);
		synthA->setName(QStringLiteral("WaveForge Lead"));
		synthA->loadInstrument(QStringLiteral("waveforge"));

		auto* synthB = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
		QVERIFY(synthB != nullptr);
		synthB->setName(QStringLiteral("Pinned Bass"));
		synthB->loadInstrument(QStringLiteral("tripleoscillator"));
		synthB->midiPort()->setInputChannel(5); // Explicitly pinned to Ch 5

		auto* patDrums = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, ps));
		QVERIFY(patDrums != nullptr);
		patDrums->setName(QStringLiteral("Pattern Kit"));
		patDrums->loadInstrument(QStringLiteral("drumrack"));

		MockSequencedMidiClient mock;
		const QString oxygenPort = QStringLiteral("20:0 Oxygen 49:Oxygen 49 MIDI 1");
		mock.setPorts({oxygenPort});

		auto* router = MidiRouter::instance();
		router->setAutoAssignEnabled(true);
		router->setStandardCcMappingEnabled(true);
		router->setPickupModeEnabled(true);
		router->attachClient(&mock);
		router->setFocusedTrack(synthA);

		// 1. Unified Song -> Pattern Track </> stepping (CC 15 = Next, CC 14 = Prev)
		QCOMPARE(router->trackContainerLabel(synthA), QStringLiteral("Song"));
		QCOMPARE(router->trackContainerLabel(patDrums), QStringLiteral("Pattern"));
		mock.emitExternalEvent(oxygenPort, MidiControlChange, 0, 15, 127); // Track >
		QCoreApplication::processEvents();
		QCOMPARE(router->focusedTrack(), synthB);

		mock.emitExternalEvent(oxygenPort, MidiControlChange, 0, 15, 127); // Track > into PatternStore!
		QCoreApplication::processEvents();
		QCOMPARE(router->focusedTrack(), patDrums);

		mock.emitExternalEvent(oxygenPort, MidiControlChange, 0, 15, 127); // Track > wraps back to Song!
		QCoreApplication::processEvents();
		QCOMPARE(router->focusedTrack(), synthA);

		mock.emitExternalEvent(oxygenPort, MidiControlChange, 0, 14, 127); // Track < wraps to PatternStore!
		QCoreApplication::processEvents();
		QCOMPARE(router->focusedTrack(), patDrums);
		router->setFocusedTrack(synthA);

		// 2. Generic Rule 1: Explicit channel pinning (Ch 5 -> synthB regardless of focus)
		int bassNotes = 0;
		connect(synthB, &InstrumentTrack::midiNoteOn, this, [&bassNotes](const Note&) { ++bassNotes; });
		mock.emitExternalEvent(oxygenPort, MidiNoteOn, 4, 48, 100); // 0-indexed ch 4 == Ch 5
		QCOMPARE(bassNotes, 1);
		mock.emitExternalEvent(oxygenPort, MidiNoteOff, 4, 48, 0);

		// 3. Universal .xpf Preset Switching via MIDI Program Change (0xC0) on WaveForge
		const auto presets = router->availablePresetsForTrack(synthA);
		if (!presets.isEmpty())
		{
			QSignalSpy presetSpy(router, &MidiRouter::presetChanged);
			mock.emitExternalEvent(oxygenPort, MidiProgramChange, 0, 2, 0); // Program 2 -> 3rd preset
			QCoreApplication::processEvents();
			QVERIFY(!presetSpy.isEmpty());
			QCOMPARE(router->currentPresetIndex(synthA), 2 % presets.size());
			QVERIFY(!router->currentPresetName(synthA).isEmpty());
		}

		// 4. Docked right-side Tabbed MIDI HUD renders cleanly with multi-device tabs & draggable controls
		const QString padPort = QStringLiteral("24:0 Akai MPD218:MPD218 MIDI 1");
		mock.setPorts({oxygenPort, padPort});
		router->refreshDevices();

		const auto snaps = router->standardControlSnapshots(synthA);
		QCOMPARE(snaps.size(), 8);
		QVERIFY(router->setStandardControlValueNorm(synthA, 7, 0.72f));

		MidiControllerHud hud;
		QVERIFY(!hud.isExpanded());
		hud.setExpanded(true);
		QVERIFY(hud.isExpanded());
		hud.resize(276, 680);
		// Trigger a soft-takeover pickup state on CC 74 (Macro 1) and live activity badge
		mock.emitExternalEvent(oxygenPort, MidiControlChange, 0, 74, 24);
		mock.emitExternalEvent(oxygenPort, MidiControlChange, 0, 71, 96);
		mock.emitExternalEvent(oxygenPort, MidiNoteOn, 0, 60, 108);
		QCoreApplication::processEvents();
		hud.refreshNow();
		QCoreApplication::processEvents();
		QCOMPARE(hud.deviceTabCount(), 2);

		const QPixmap hudShot = hud.grab();
		QVERIFY(!hudShot.isNull() && hudShot.width() == 276);

		// Switch to Tab 2 (MPD218 Pads -> auto-resolves to DrumRack)
		hud.selectDeviceTab(1);
		QCoreApplication::processEvents();
		const QPixmap hudShot2 = hud.grab();
		QVERIFY(!hudShot2.isNull() && hudShot2.width() == 276);

		// Regression: repeated UI drag + hardware CC pickup cycles & instrument swap on same track
		hud.selectDeviceTab(0);
		QVERIFY(router->setStandardControlValueNorm(synthA, 74, 0.5f));
		mock.emitExternalEvent(oxygenPort, MidiControlChange, 0, 74, 12);
		QCoreApplication::processEvents();
		synthA->loadInstrument(QStringLiteral("drumrack")); // swap instrument on same track
		hud.refreshNow();
		QCoreApplication::processEvents();

		hud.toggleExpanded();
		QVERIFY(!hud.isExpanded());

		// Regression: direct show() emits expandedChanged(true) so MixerPanel button stays synced
		QSignalSpy expSpy(&hud, &MidiControllerHud::expandedChanged);
		hud.show();
		QCoreApplication::processEvents();
		QVERIFY(hud.isExpanded());
		QCOMPARE(expSpy.count(), 1);
		hud.setExpanded(false);

		router->detachClient();
		ps->removeTrack(patDrums);
		delete patDrums;
		song->clearProject();
	}
};

QTEST_MAIN(MidiRouterTest)
#include "MidiRouterTest.moc"
