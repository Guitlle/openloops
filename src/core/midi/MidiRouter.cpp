/*
 * MidiRouter.cpp - Central plug-and-play MIDI router, per-device role manager,
 *                  hot-plug coordinator, and telemetry monitor.
 *
 * Copyright (c) 2026 OpenLoops Studio
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public
 * License along with this program (see COPYING); if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 */

#include "MidiRouter.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutexLocker>
#include <QPointer>
#include <QThread>

#include "AutomatableModel.h"
#include "ConfigManager.h"
#include "ControllerConnection.h"
#include "Engine.h"
#include "Instrument.h"
#include "InstrumentTrack.h"
#include "MidiClient.h"
#include "MidiPort.h"
#include "PatternStore.h"
#include "Song.h"
#include "Timeline.h"

namespace lmms
{

namespace
{
constexpr qint64 kStaccatoNoteHoldMs = 800;
const QString kRawRoleKey = QStringLiteral("__lmms_raw__");

bool parseBoolConfig(const QString& val, bool fallback = true)
{
	if (val.isEmpty())
	{
		return fallback;
	}
	return (QString::compare(val, QStringLiteral("0"), Qt::CaseInsensitive) != 0)
		&& (QString::compare(val, QStringLiteral("false"), Qt::CaseInsensitive) != 0);
}

MidiDeviceTargetMode parseTargetMode(const QString& raw)
{
	if (QString::compare(raw, QStringLiteral("focus"), Qt::CaseInsensitive) == 0)
	{
		return MidiDeviceTargetMode::FollowFocus;
	}
	if (QString::compare(raw, QStringLiteral("drumrack"), Qt::CaseInsensitive) == 0)
	{
		return MidiDeviceTargetMode::DrumRack;
	}
	return MidiDeviceTargetMode::Auto;
}

QString targetModeToString(MidiDeviceTargetMode mode)
{
	switch (mode)
	{
	case MidiDeviceTargetMode::FollowFocus:
		return QStringLiteral("focus");
	case MidiDeviceTargetMode::DrumRack:
		return QStringLiteral("drumrack");
	case MidiDeviceTargetMode::Auto:
	default:
		return QStringLiteral("auto");
	}
}

bool isDrumRackTrack(const InstrumentTrack* track)
{
	if (!track)
	{
		return false;
	}
	if (const Instrument* inst = track->instrument())
	{
		if (const auto* desc = inst->descriptor(); desc && desc->name)
		{
			return QString::compare(QString::fromLatin1(desc->name), QStringLiteral("drumrack"), Qt::CaseInsensitive) == 0;
		}
	}
	return track->name().contains(QStringLiteral("drum"), Qt::CaseInsensitive);
}

AutomatableModel* findChildModelByNames(QObject* root, std::initializer_list<const char*> names)
{
	if (!root)
	{
		return nullptr;
	}
	const auto models = root->findChildren<AutomatableModel*>();
	for (const char* targetName : names)
	{
		const QString needle = QString::fromLatin1(targetName);
		for (AutomatableModel* m : models)
		{
			if (!m)
			{
				continue;
			}
			if (QString::compare(m->objectName(), needle, Qt::CaseInsensitive) == 0
				|| QString::compare(m->displayName(), needle, Qt::CaseInsensitive) == 0)
			{
				return m;
			}
		}
	}
	return nullptr;
}
}

MidiRouter* MidiRouter::instance()
{
	static MidiRouter s_instance;
	return &s_instance;
}

MidiRouter::MidiRouter() :
	QObject(nullptr)
{
	loadConfig();
}

MidiRouter::~MidiRouter()
{
	detachClient();
}

void MidiRouter::loadConfig()
{
	const bool autoPlay = parseBoolConfig(ConfigManager::inst()->value(
		QStringLiteral("midi"), QStringLiteral("autoplayselected"), QStringLiteral("1")));
	const bool smartChannel = parseBoolConfig(ConfigManager::inst()->value(
		QStringLiteral("midi"), QStringLiteral("smartchannelrouting"), QStringLiteral("1")));
	const bool standardCc = parseBoolConfig(ConfigManager::inst()->value(
		QStringLiteral("midi"), QStringLiteral("standardccmapping"), QStringLiteral("1")));
	const bool pickupMode = parseBoolConfig(ConfigManager::inst()->value(
		QStringLiteral("midi"), QStringLiteral("pickupmode"), QStringLiteral("1")));
	const int velCurve = std::clamp(ConfigManager::inst()->value(
		QStringLiteral("midi"), QStringLiteral("velocitycurve"), QStringLiteral("0")).toInt(), 0, 3);
	const bool clockOutEn = parseBoolConfig(ConfigManager::inst()->value(
		QStringLiteral("midi"), QStringLiteral("clockoutenabled"), QStringLiteral("0")), false);
	const QString clockOutPort = ConfigManager::inst()->value(
		QStringLiteral("midi"), QStringLiteral("clockoutport"), QString());

	QHash<QString, RoleConfig> loadedRoles;
	bool rawTrack = true;
	bool rawRemote = true;

	const QString rawJson = ConfigManager::inst()->value(
		QStringLiteral("midi"), QStringLiteral("deviceroles"), QString());
	if (!rawJson.isEmpty())
	{
		const QJsonDocument doc = QJsonDocument::fromJson(rawJson.toUtf8());
		if (doc.isObject())
		{
			const QJsonObject root = doc.object();
			for (auto it = root.begin(); it != root.end(); ++it)
			{
				if (!it.value().isObject())
				{
					continue;
				}
				const QJsonObject obj = it.value().toObject();
				const RoleConfig def = defaultRoleForKey(it.key());
				const bool trackEn = obj.value(QStringLiteral("track")).toBool(def.trackEnabled);
				const bool remoteEn = obj.value(QStringLiteral("remote")).toBool(def.remoteEnabled);
				if (it.key() == kRawRoleKey)
				{
					rawTrack = trackEn;
					rawRemote = remoteEn;
				}
				else
				{
					RoleConfig cfg;
					cfg.trackEnabled = trackEn;
					cfg.remoteEnabled = remoteEn;
					cfg.targetMode = parseTargetMode(obj.value(QStringLiteral("target")).toString());
					cfg.lastDisplayName = obj.value(QStringLiteral("name")).toString();
					loadedRoles.insert(it.key(), cfg);
				}
			}
		}
	}

	{
		QMutexLocker lock(&m_devicesMutex);
		m_autoAssignEnabled = autoPlay;
		m_smartChannelRoutingEnabled = smartChannel;
		m_standardCcMappingEnabled = standardCc;
		m_pickupModeEnabled.store(pickupMode, std::memory_order_relaxed);
		m_velocityCurve.store(velCurve, std::memory_order_relaxed);
		m_clockOutEnabled.store(clockOutEn, std::memory_order_relaxed);
		m_clockOutPortFilter = clockOutPort;
		m_rawTrackEnabled = rawTrack;
		m_rawRemoteEnabled = rawRemote;
		m_deviceRoles = loadedRoles;
	}
}

void MidiRouter::saveConfig() const
{
	bool autoPlay = true;
	bool smartChannel = true;
	bool standardCc = true;
	bool pickupMode = true;
	int velCurve = 0;
	bool clockOutEn = false;
	QString clockOutPort;
	bool rawTrack = true;
	bool rawRemote = true;
	QHash<QString, RoleConfig> rolesCopy;

	{
		QMutexLocker lock(&m_devicesMutex);
		autoPlay = m_autoAssignEnabled;
		smartChannel = m_smartChannelRoutingEnabled;
		standardCc = m_standardCcMappingEnabled;
		pickupMode = m_pickupModeEnabled.load(std::memory_order_relaxed);
		velCurve = m_velocityCurve.load(std::memory_order_relaxed);
		clockOutEn = m_clockOutEnabled.load(std::memory_order_relaxed);
		clockOutPort = m_clockOutPortFilter;
		rawTrack = m_rawTrackEnabled;
		rawRemote = m_rawRemoteEnabled;
		rolesCopy = m_deviceRoles;
	}

	QJsonObject root;
	for (auto it = rolesCopy.cbegin(); it != rolesCopy.cend(); ++it)
	{
		QJsonObject obj;
		obj.insert(QStringLiteral("track"), it.value().trackEnabled);
		obj.insert(QStringLiteral("remote"), it.value().remoteEnabled);
		if (it.value().targetMode != MidiDeviceTargetMode::Auto)
		{
			obj.insert(QStringLiteral("target"), targetModeToString(it.value().targetMode));
		}
		if (!it.value().lastDisplayName.isEmpty())
		{
			obj.insert(QStringLiteral("name"), it.value().lastDisplayName);
		}
		root.insert(it.key(), obj);
	}
	if (!rawTrack || !rawRemote)
	{
		QJsonObject rawObj;
		rawObj.insert(QStringLiteral("track"), rawTrack);
		rawObj.insert(QStringLiteral("remote"), rawRemote);
		root.insert(kRawRoleKey, rawObj);
	}

	ConfigManager::inst()->setValue(
		QStringLiteral("midi"),
		QStringLiteral("autoplayselected"),
		autoPlay ? QStringLiteral("1") : QStringLiteral("0"));
	ConfigManager::inst()->setValue(
		QStringLiteral("midi"),
		QStringLiteral("smartchannelrouting"),
		smartChannel ? QStringLiteral("1") : QStringLiteral("0"));
	ConfigManager::inst()->setValue(
		QStringLiteral("midi"),
		QStringLiteral("standardccmapping"),
		standardCc ? QStringLiteral("1") : QStringLiteral("0"));
	ConfigManager::inst()->setValue(
		QStringLiteral("midi"),
		QStringLiteral("pickupmode"),
		pickupMode ? QStringLiteral("1") : QStringLiteral("0"));
	ConfigManager::inst()->setValue(
		QStringLiteral("midi"),
		QStringLiteral("velocitycurve"),
		QString::number(velCurve));
	ConfigManager::inst()->setValue(
		QStringLiteral("midi"),
		QStringLiteral("clockoutenabled"),
		clockOutEn ? QStringLiteral("1") : QStringLiteral("0"));
	ConfigManager::inst()->setValue(
		QStringLiteral("midi"),
		QStringLiteral("clockoutport"),
		clockOutPort);
	ConfigManager::inst()->setValue(
		QStringLiteral("midi"),
		QStringLiteral("deviceroles"),
		QString::fromUtf8(QJsonDocument(root).toJson(QJsonDocument::Compact)));
}

void MidiRouter::attachClient(MidiClient* client)
{
	detachClient();
	if (!client)
	{
		return;
	}

	m_client = client;
	m_globalInputPort = new MidiPort(
		QStringLiteral("MidiRouterGlobal"),
		m_client,
		this,
		nullptr,
		MidiPort::Mode::Input,
		true);
	auto* clockPort = new MidiPort(
		QStringLiteral("MidiRouterClockOut"),
		m_client,
		nullptr,
		nullptr,
		MidiPort::Mode::Output,
		true);
	m_clockOutPort.store(clockPort, std::memory_order_release);
	m_client->connectRPChanged(this, SLOT(refreshDevices()));
	m_client->connectWPChanged(this, SLOT(refreshDevices()));
	refreshDevices();
	syncClockOutPortSubscriptions();
}

void MidiRouter::detachClient()
{
	panicAllNotes();

	MidiPort* oldPort = m_globalInputPort;
	m_globalInputPort = nullptr;
	MidiPort* oldClockPort = m_clockOutPort.exchange(nullptr, std::memory_order_acq_rel);
	// Wait for any in-flight RT advanceMidiClockRT() call to finish before deleting oldClockPort
	while (m_clockRtInFlight.load(std::memory_order_acquire) > 0)
	{
		QThread::yieldCurrentThread();
	}
	m_client = nullptr;
	delete oldPort;
	delete oldClockPort;
	m_clockWasPlaying = false;
	m_clockPulseAccum = 0.0;
	m_pickupLastNorm.clear();
	m_pickupDestroyedWired.clear();

	m_activitySeq.store(0, std::memory_order_relaxed);
	m_activityTimeMs.store(0, std::memory_order_relaxed);
	m_activityPacked.store(0, std::memory_order_relaxed);

	QMutexLocker lock(&m_devicesMutex);
	m_cachedDevices.clear();
	m_connectedExternalKeys.clear();
	m_hasBaselineScan = false;
}

bool MidiRouter::isAutoAssignEnabled() const
{
	QMutexLocker lock(&m_devicesMutex);
	return m_autoAssignEnabled;
}

void MidiRouter::setAutoAssignEnabled(bool enabled)
{
	bool changed = false;
	{
		QMutexLocker lock(&m_devicesMutex);
		if (m_autoAssignEnabled != enabled)
		{
			m_autoAssignEnabled = enabled;
			changed = true;
		}
	}
	if (!changed)
	{
		return;
	}
	if (!enabled)
	{
		panicAllNotes();
	}
	saveConfig();
	emit settingsChanged();
}

bool MidiRouter::isSmartChannelRoutingEnabled() const
{
	QMutexLocker lock(&m_devicesMutex);
	return m_smartChannelRoutingEnabled;
}

void MidiRouter::setSmartChannelRoutingEnabled(bool enabled)
{
	{
		QMutexLocker lock(&m_devicesMutex);
		if (m_smartChannelRoutingEnabled == enabled)
		{
			return;
		}
		m_smartChannelRoutingEnabled = enabled;
	}
	saveConfig();
	emit settingsChanged();
}

bool MidiRouter::isStandardCcMappingEnabled() const
{
	QMutexLocker lock(&m_devicesMutex);
	return m_standardCcMappingEnabled;
}

void MidiRouter::setStandardCcMappingEnabled(bool enabled)
{
	{
		QMutexLocker lock(&m_devicesMutex);
		if (m_standardCcMappingEnabled == enabled)
		{
			return;
		}
		m_standardCcMappingEnabled = enabled;
	}
	saveConfig();
	emit settingsChanged();
}

bool MidiRouter::isPickupModeEnabled() const
{
	return m_pickupModeEnabled.load(std::memory_order_relaxed);
}

void MidiRouter::setPickupModeEnabled(bool enabled)
{
	if (m_pickupModeEnabled.exchange(enabled, std::memory_order_relaxed) == enabled)
	{
		return;
	}
	QMetaObject::invokeMethod(this, [this]() { m_pickupLastNorm.clear(); }, Qt::QueuedConnection);
	saveConfig();
	emit settingsChanged();
}

MidiVelocityCurve MidiRouter::velocityCurve() const
{
	return static_cast<MidiVelocityCurve>(
		std::clamp(m_velocityCurve.load(std::memory_order_relaxed), 0, 3));
}

void MidiRouter::setVelocityCurve(MidiVelocityCurve curve)
{
	const int val = std::clamp(static_cast<int>(curve), 0, 3);
	if (m_velocityCurve.exchange(val, std::memory_order_relaxed) == val)
	{
		return;
	}
	saveConfig();
	emit settingsChanged();
}

int MidiRouter::applyVelocityCurve(int rawVelocity, MidiVelocityCurve curve) noexcept
{
	if (rawVelocity <= 0) { return 0; }
	const int v = std::clamp(rawVelocity, 1, 127);
	switch (curve)
	{
	case MidiVelocityCurve::Soft:
	{
		const float n = static_cast<float>(v) / 127.0f;
		return std::clamp(static_cast<int>(std::lround(std::pow(n, 0.65f) * 127.0f)), 1, 127);
	}
	case MidiVelocityCurve::Hard:
	{
		const float n = static_cast<float>(v) / 127.0f;
		return std::clamp(static_cast<int>(std::lround(std::pow(n, 1.55f) * 127.0f)), 1, 127);
	}
	case MidiVelocityCurve::Fixed100:
		return 100;
	case MidiVelocityCurve::Linear:
	default:
		return v;
	}
}

bool MidiRouter::isMidiClockOutEnabled() const
{
	return m_clockOutEnabled.load(std::memory_order_relaxed);
}

void MidiRouter::setMidiClockOutEnabled(bool enabled)
{
	if (m_clockOutEnabled.exchange(enabled, std::memory_order_relaxed) == enabled)
	{
		return;
	}
	syncClockOutPortSubscriptions();
	saveConfig();
	emit settingsChanged();
}

QString MidiRouter::midiClockOutPort() const
{
	QMutexLocker lock(&m_devicesMutex);
	return m_clockOutPortFilter;
}

void MidiRouter::setMidiClockOutPort(const QString& port)
{
	{
		QMutexLocker lock(&m_devicesMutex);
		if (m_clockOutPortFilter == port)
		{
			return;
		}
		m_clockOutPortFilter = port;
	}
	syncClockOutPortSubscriptions();
	saveConfig();
	emit settingsChanged();
}

void MidiRouter::syncClockOutPortSubscriptions()
{
	MidiPort* clockPort = m_clockOutPort.load(std::memory_order_acquire);
	MidiClient* client = m_client;
	if (!clockPort || !client || client->isRaw())
	{
		return;
	}

	const bool enabled = m_clockOutEnabled.load(std::memory_order_relaxed);
	QString filter;
	{
		QMutexLocker lock(&m_devicesMutex);
		filter = m_clockOutPortFilter.trimmed();
	}

	const MidiPort::Map currentMap = clockPort->writablePorts();
	for (auto it = currentMap.cbegin(); it != currentMap.cend(); ++it)
	{
		bool want = false;
		if (enabled)
		{
			if (filter.isEmpty())
			{
				want = !MidiPort::isInternalOrThroughPort(it.key());
			}
			else
			{
				want = (it.key() == filter)
					|| it.key().contains(filter, Qt::CaseInsensitive)
					|| MidiPort::friendlyDeviceName(it.key()).contains(filter, Qt::CaseInsensitive);
			}
		}
		if (it.value() != want)
		{
			clockPort->subscribeWritablePort(it.key(), want);
		}
	}
}

void MidiRouter::advanceMidiClockRT(f_cnt_t frames, sample_rate_t sampleRate, double bpm, bool isPlaying) noexcept
{
	m_clockRtInFlight.fetch_add(1, std::memory_order_acq_rel);
	MidiPort* clockPort = m_clockOutPort.load(std::memory_order_acquire);
	if (!clockPort)
	{
		m_clockWasPlaying = false;
		m_clockPulseAccum = 0.0;
		m_clockRtInFlight.fetch_sub(1, std::memory_order_release);
		return;
	}

	if (!m_clockOutEnabled.load(std::memory_order_relaxed))
	{
		if (m_clockWasPlaying)
		{
			m_clockWasPlaying = false;
			m_clockPulseAccum = 0.0;
			clockPort->processOutEvent(MidiEvent(MidiStop, 0, 0, 0), TimePos());
		}
		m_clockRtInFlight.fetch_sub(1, std::memory_order_release);
		return;
	}
	if (frames <= 0 || sampleRate <= 0 || bpm <= 0.0)
	{
		m_clockRtInFlight.fetch_sub(1, std::memory_order_release);
		return;
	}

	if (isPlaying && !m_clockWasPlaying)
	{
		m_clockWasPlaying = true;
		m_clockPulseAccum = 0.0;
		clockPort->processOutEvent(MidiEvent(MidiStart, 0, 0, 0), TimePos());
		clockPort->processOutEvent(MidiEvent(MidiSync, 0, 0, 0), TimePos());
	}
	else if (!isPlaying && m_clockWasPlaying)
	{
		m_clockWasPlaying = false;
		m_clockPulseAccum = 0.0;
		clockPort->processOutEvent(MidiEvent(MidiStop, 0, 0, 0), TimePos());
		m_clockRtInFlight.fetch_sub(1, std::memory_order_release);
		return;
	}

	if (!isPlaying)
	{
		m_clockRtInFlight.fetch_sub(1, std::memory_order_release);
		return;
	}

	// 24 MIDI Clock pulses per quarter note (PPQN)
	const double sec = static_cast<double>(frames) / static_cast<double>(sampleRate);
	m_clockPulseAccum += sec * (bpm / 60.0) * 24.0;
	int emitted = 0;
	while (m_clockPulseAccum >= 1.0 && emitted < 16)
	{
		m_clockPulseAccum -= 1.0;
		clockPort->processOutEvent(MidiEvent(MidiSync, 0, 0, 0), TimePos());
		++emitted;
	}
	m_clockRtInFlight.fetch_sub(1, std::memory_order_release);
}

QVector<MidiInEventRecord> MidiRouter::pollIncomingEvents(
	uint64_t sinceSeq,
	int maxEvents,
	uint64_t* outLatestSeq) const
{
	const uint64_t latest = m_midiInSeq.load(std::memory_order_acquire);
	if (outLatestSeq) { *outLatestSeq = latest; }

	QVector<MidiInEventRecord> out;
	const uint64_t w = m_midiInRing.writeCount();
	if (w == 0 || latest <= sinceSeq)
	{
		return out;
	}

	const uint64_t avail = std::min<uint64_t>(w, kMidiInRingCapacity);
	const uint64_t startIdx = w - avail;
	const int limit = std::clamp(maxEvents, 1, static_cast<int>(kMidiInRingCapacity));
	out.reserve(std::min<int>(limit, static_cast<int>(avail)));

	for (uint64_t i = 0; i < avail; ++i)
	{
		MidiInEventRecord rec{};
		if (!m_midiInRing.tryRead(startIdx + i, rec)) { continue; }
		if (rec.sequence > sinceSeq)
		{
			out.push_back(rec);
			if (out.size() >= limit) { break; }
		}
	}
	return out;
}

bool MidiRouter::isLikelyPadController(const QString& keyOrPort)
{
	const QString low = keyOrPort.toLower();
	if (low.isEmpty())
	{
		return false;
	}
	// Avoid false positives on combo keyboards that have "pad" only in a sub-port name vs keyboard port
	static const QStringList kPadKeywords = {
		QStringLiteral("mpd"),
		QStringLiteral("lpd"),
		QStringLiteral("launchpad"),
		QStringLiteral("beatstep"),
		QStringLiteral("maschine"),
		QStringLiteral("drum"),
		QStringLiteral("spd-"),
		QStringLiteral("dd-"),
		QStringLiteral("finger"),
		QStringLiteral("trigger finger"),
		QStringLiteral("padkontrol"),
		QStringLiteral("nanopad"),
		QStringLiteral("mpk mini pad"),
		QStringLiteral("pad"),
	};
	for (const QString& kw : kPadKeywords)
	{
		if (low.contains(kw))
		{
			return true;
		}
	}
	return false;
}

InstrumentTrack* MidiRouter::focusedTrack() const
{
	QMutexLocker lock(&m_routeMutex);
	return m_focusedTrack;
}

void MidiRouter::setFocusedTrack(InstrumentTrack* track)
{
	InstrumentTrack* oldTrack = nullptr;
	std::array<std::array<bool, MidiMaxKey + 1>, MidiChannelCount> notesToFlush{};
	uint16_t sustainToFlush = 0;

	{
		QMutexLocker lock(&m_routeMutex);
		if (track && isDrumRackTrack(track) && m_activeDrumRackTrack != track)
		{
			if (m_drumRackDestroyConn)
			{
				disconnect(m_drumRackDestroyConn);
				m_drumRackDestroyConn = QMetaObject::Connection();
			}
			m_activeDrumRackTrack = track;
			m_drumRackDestroyConn = connect(
				m_activeDrumRackTrack,
				&QObject::destroyed,
				this,
				[this, track]() { clearFocusedTrack(track); },
				Qt::DirectConnection);
		}
		if (m_focusedTrack == track)
		{
			return;
		}
		oldTrack = m_focusedTrack;
		notesToFlush = m_activeNotes;
		sustainToFlush = m_activeSustainMask;
		for (auto& ch : m_activeNotes)
		{
			ch.fill(false);
		}
		m_activeSustainMask = 0;

		if (m_focusedDestroyConn)
		{
			disconnect(m_focusedDestroyConn);
			m_focusedDestroyConn = QMetaObject::Connection();
		}
		m_focusedTrack = track;
		if (m_focusedTrack)
		{
			m_focusedDestroyConn = connect(
				m_focusedTrack,
				&QObject::destroyed,
				this,
				[this, track]() { clearFocusedTrack(track); },
				Qt::DirectConnection);
		}
	}

	if (oldTrack)
	{
		for (int ch = 0; ch < MidiChannelCount; ++ch)
		{
			for (int key = 0; key <= MidiMaxKey; ++key)
			{
				if (notesToFlush[ch][key])
				{
					oldTrack->processInEvent(MidiEvent(MidiNoteOff, ch, key, 0));
				}
			}
			if ((sustainToFlush & (1u << ch)) != 0)
			{
				oldTrack->processInEvent(MidiEvent(MidiControlChange, ch, MidiControllerSustain, 0));
			}
		}
	}

	QMetaObject::invokeMethod(this, [this]() { m_pickupLastNorm.clear(); }, Qt::QueuedConnection);
	emit focusedTrackChanged(track);
}

void MidiRouter::clearFocusedTrack(InstrumentTrack* track)
{
	bool cleared = false;
	{
		QMutexLocker lock(&m_routeMutex);
		if (m_activeDrumRackTrack == track)
		{
			if (m_drumRackDestroyConn)
			{
				disconnect(m_drumRackDestroyConn);
				m_drumRackDestroyConn = QMetaObject::Connection();
			}
			m_activeDrumRackTrack = nullptr;
		}
		if (m_focusedTrack != track)
		{
			return;
		}
		if (m_focusedDestroyConn)
		{
			disconnect(m_focusedDestroyConn);
			m_focusedDestroyConn = QMetaObject::Connection();
		}
		m_focusedTrack = nullptr;
		for (auto& ch : m_activeNotes)
		{
			ch.fill(false);
		}
		m_activeSustainMask = 0;
		cleared = true;
	}

	if (cleared)
	{
		emit focusedTrackChanged(nullptr);
	}
}

InstrumentTrack* MidiRouter::ensureFallbackFocusedTrack()
{
	if (auto* current = focusedTrack())
	{
		return current;
	}

	InstrumentTrack* fallback = nullptr;
	if (auto* song = Engine::getSong())
	{
		for (Track* t : song->tracks())
		{
			if (auto* inst = dynamic_cast<InstrumentTrack*>(t))
			{
				fallback = inst;
				break;
			}
		}
	}
	if (!fallback)
	{
		if (auto* ps = Engine::patternStore())
		{
			for (Track* t : ps->tracks())
			{
				if (auto* inst = dynamic_cast<InstrumentTrack*>(t))
				{
					fallback = inst;
					break;
				}
			}
		}
	}

	if (fallback)
	{
		setFocusedTrack(fallback);
	}
	return fallback;
}

QVector<InstrumentTrack*> MidiRouter::allInstrumentTracks() const
{
	QVector<InstrumentTrack*> list;
	if (auto* song = Engine::getSong())
	{
		for (Track* t : song->tracks())
		{
			if (auto* inst = dynamic_cast<InstrumentTrack*>(t))
			{
				list.push_back(inst);
			}
		}
	}
	if (auto* ps = Engine::patternStore())
	{
		for (Track* t : ps->tracks())
		{
			if (auto* inst = dynamic_cast<InstrumentTrack*>(t))
			{
				list.push_back(inst);
			}
		}
	}
	return list;
}

InstrumentTrack* MidiRouter::stepFocusedTrack(int delta)
{
	const QVector<InstrumentTrack*> tracks = allInstrumentTracks();
	if (tracks.isEmpty())
	{
		return nullptr;
	}
	InstrumentTrack* cur = focusedTrack();
	int idx = tracks.indexOf(cur);
	if (idx < 0)
	{
		idx = 0;
	}
	else if (delta != 0)
	{
		const int n = tracks.size();
		idx = ((idx + delta) % n + n) % n;
	}
	InstrumentTrack* next = tracks[idx];
	setFocusedTrack(next);
	return next;
}

QString MidiRouter::trackContainerLabel(const InstrumentTrack* track) const
{
	if (!track)
	{
		return QString();
	}
	if (auto* ps = Engine::patternStore())
	{
		for (Track* t : ps->tracks())
		{
			if (t == track)
			{
				return QStringLiteral("Pattern");
			}
		}
	}
	return QStringLiteral("Song");
}

InstrumentTrack* MidiRouter::findTrackPinnedToChannel(int channel) const
{
	const int targetCh = channel + 1; // MidiPort inputChannelModel is 1..16 (0 = All/Omni)
	if (targetCh < 1 || targetCh > 16)
	{
		return nullptr;
	}
	auto scanContainer = [targetCh](TrackContainer* container) -> InstrumentTrack* {
		if (!container) { return nullptr; }
		for (Track* t : container->tracks())
		{
			if (auto* inst = dynamic_cast<InstrumentTrack*>(t))
			{
				if (auto* port = inst->midiPort(); port && port->m_inputChannelModel.value() == targetCh)
				{
					return inst;
				}
			}
		}
		return nullptr;
	};
	if (auto* hit = scanContainer(Engine::getSong())) { return hit; }
	return scanContainer(Engine::patternStore());
}

QVector<MidiRouter::PresetEntry> MidiRouter::availablePresetsForTrack(const InstrumentTrack* track) const
{
	QVector<PresetEntry> out;
	if (!track || !track->instrument() || !track->instrument()->descriptor())
	{
		return out;
	}
	const QString pluginId = QString::fromUtf8(track->instrument()->descriptor()->name);
	const QString pluginDisplay = QString::fromUtf8(track->instrument()->descriptor()->displayName);
	if (pluginId.isEmpty() || pluginId.compare(QStringLiteral("sf2player"), Qt::CaseInsensitive) == 0)
	{
		return out;
	}

	auto* cfg = ConfigManager::inst();
	if (!cfg) { return out; }

	QStringList roots;
	roots << cfg->factoryPresetsDir() << cfg->userPresetsDir();
	QSet<QString> seenPaths;

	for (const QString& rootPath : roots)
	{
		QDir rootDir(rootPath);
		if (!rootDir.exists()) { continue; }
		const QStringList subdirs = rootDir.entryList(QDir::Dirs | QDir::NoDotAndDotDot);
		for (const QString& sub : subdirs)
		{
			if (sub.compare(pluginId, Qt::CaseInsensitive) != 0
				&& sub.compare(pluginDisplay, Qt::CaseInsensitive) != 0)
			{
				continue;
			}
			QDir pDir(rootDir.filePath(sub));
			const QFileInfoList files = pDir.entryInfoList(
				QStringList{QStringLiteral("*.xpf")},
				QDir::Files | QDir::Readable,
				QDir::Name | QDir::IgnoreCase);
			for (const QFileInfo& fi : files)
			{
				const QString canon = fi.absoluteFilePath();
				if (seenPaths.contains(canon)) { continue; }
				seenPaths.insert(canon);
				out.push_back({fi.completeBaseName(), canon});
			}
		}
	}
	return out;
}

bool MidiRouter::loadPresetByProgram(InstrumentTrack* track, int program)
{
	if (!track) { return false; }
	const QVector<PresetEntry> presets = availablePresetsForTrack(track);
	if (presets.isEmpty()) { return false; }

	const int count = presets.size();
	const int idx = ((program % count) + count) % count;
	const PresetEntry& chosen = presets[idx];
	if (!track->loadPresetFile(chosen.path, /*preserveTrackName=*/true))
	{
		return false;
	}

	if (!m_trackPresetState.contains(track))
	{
		connect(track, &QObject::destroyed, this, [this, track]() {
			m_trackPresetState.remove(track);
		});
	}
	m_trackPresetState.insert(track, qMakePair(idx, chosen.name));
	emit presetChanged(track, chosen.name, idx, count);
	return true;
}

bool MidiRouter::stepPreset(InstrumentTrack* track, int delta)
{
	if (!track) { return false; }
	const QVector<PresetEntry> presets = availablePresetsForTrack(track);
	if (presets.isEmpty()) { return false; }
	const int cur = currentPresetIndex(track);
	const int next = (cur < 0) ? (delta >= 0 ? 0 : presets.size() - 1) : (cur + delta);
	return loadPresetByProgram(track, next);
}

QString MidiRouter::currentPresetName(const InstrumentTrack* track) const
{
	auto it = m_trackPresetState.constFind(track);
	return (it != m_trackPresetState.constEnd()) ? it.value().second : QString();
}

int MidiRouter::currentPresetIndex(const InstrumentTrack* track) const
{
	auto it = m_trackPresetState.constFind(track);
	return (it != m_trackPresetState.constEnd()) ? it.value().first : -1;
}

QVector<MidiControlSnapshot> MidiRouter::standardControlSnapshots(InstrumentTrack* track) const
{
	QVector<MidiControlSnapshot> out;
	if (!track) { return out; }

	Instrument* inst = track->instrument();
	const bool pickup = m_pickupModeEnabled.load(std::memory_order_relaxed);
	constexpr float kCatchTol = 0.045f;

	auto addCtrl = [&](const QString& fallbackName, int cc, AutomatableModel* m, float overrideLo = 0.0f, float overrideHi = 0.0f, bool useOverride = false) {
		MidiControlSnapshot snap;
		snap.cc = cc;
		snap.label = fallbackName;
		if (m)
		{
			snap.bound = true;
			const QString dn = m->displayName().trimmed();
			if (!dn.isEmpty() && dn.length() <= 16)
			{
				snap.label = dn;
			}
			const float lo = useOverride ? overrideLo : m->minValue<float>();
			const float hi = useOverride ? overrideHi : m->maxValue<float>();
			const float span = std::max(1e-6f, hi - lo);
			snap.valueNorm = std::clamp((m->value<float>() - lo) / span, 0.0f, 1.0f);
			if (pickup)
			{
				auto it = m_pickupLastNorm.constFind(m);
				if (it != m_pickupLastNorm.constEnd() && std::abs(it.value() - snap.valueNorm) > kCatchTol)
				{
					snap.hasPickupGhost = true;
					snap.pickupGhostNorm = std::clamp(it.value(), 0.0f, 1.0f);
				}
			}
		}
		out.push_back(snap);
	};

	addCtrl(QStringLiteral("Vol"), 7, track->volumeModel(), 0.0f, 100.0f, true);
	addCtrl(QStringLiteral("Pan"), 10, track->panningModel());
	addCtrl(QStringLiteral("Macro 1"), 74, findChildModelByNames(inst, {"macro_0", "cutoff", "Cutoff", "Filter Cutoff"}));
	addCtrl(QStringLiteral("Macro 2"), 71, findChildModelByNames(inst, {"macro_1", "resonance", "Resonance", "Filter Resonance"}));
	addCtrl(QStringLiteral("Macro 3"), 73, findChildModelByNames(inst, {"macro_2", "attack", "Attack"}));
	addCtrl(QStringLiteral("Macro 4"), 72, findChildModelByNames(inst, {"macro_3", "release", "Release"}));
	addCtrl(QStringLiteral("Reverb"), 91, findChildModelByNames(inst, {"reverbLevel", "Reverb level"}));
	addCtrl(QStringLiteral("Chorus"), 93, findChildModelByNames(inst, {"chorusLevel", "Chorus level"}));
	return out;
}

bool MidiRouter::setStandardControlValueNorm(InstrumentTrack* track, int cc, float norm)
{
	if (!track) { return false; }
	const float clamped = std::clamp(norm, 0.0f, 1.0f);
	Instrument* inst = track->instrument();

	AutomatableModel* m = nullptr;
	float lo = 0.0f;
	float hi = 1.0f;
	bool useOverride = false;

	switch (cc)
	{
		case 7:
			m = track->volumeModel();
			lo = 0.0f;
			hi = 100.0f;
			useOverride = true;
			break;
		case 10:
			m = track->panningModel();
			break;
		case 74:
			m = findChildModelByNames(inst, {"macro_0", "cutoff", "Cutoff", "Filter Cutoff"});
			break;
		case 71:
			m = findChildModelByNames(inst, {"macro_1", "resonance", "Resonance", "Filter Resonance"});
			break;
		case 73:
			m = findChildModelByNames(inst, {"macro_2", "attack", "Attack"});
			break;
		case 72:
			m = findChildModelByNames(inst, {"macro_3", "release", "Release"});
			break;
		case 91:
			m = findChildModelByNames(inst, {"reverbLevel", "Reverb level"});
			break;
		case 93:
			m = findChildModelByNames(inst, {"chorusLevel", "Chorus level"});
			break;
		default:
			return false;
	}

	if (!m) { return false; }
	if (!useOverride)
	{
		lo = m->minValue<float>();
		hi = m->maxValue<float>();
	}
	m->setValue(lo + clamped * (hi - lo));
	m_pickupLastNorm.remove(m); // Direct UI/touch drag clears any stale hardware pickup offset
	return true;
}

InstrumentTrack* MidiRouter::findDrumRackTrack() const
{
	{
		QMutexLocker lock(&m_routeMutex);
		if (m_activeDrumRackTrack)
		{
			return m_activeDrumRackTrack;
		}
	}
	if (auto* ps = Engine::patternStore())
	{
		for (Track* t : ps->tracks())
		{
			if (auto* inst = dynamic_cast<InstrumentTrack*>(t); inst && isDrumRackTrack(inst))
			{
				return inst;
			}
		}
	}
	if (auto* song = Engine::getSong())
	{
		for (Track* t : song->tracks())
		{
			if (auto* inst = dynamic_cast<InstrumentTrack*>(t); inst && isDrumRackTrack(inst))
			{
				return inst;
			}
		}
	}
	return nullptr;
}

InstrumentTrack* MidiRouter::findSecondaryChannelTrack() const
{
	if (auto* song = Engine::getSong())
	{
		InstrumentTrack* secondInst = nullptr;
		int idx = 0;
		for (Track* t : song->tracks())
		{
			auto* inst = dynamic_cast<InstrumentTrack*>(t);
			if (!inst || isDrumRackTrack(inst))
			{
				continue;
			}
			if (inst->name().contains(QStringLiteral("organ"), Qt::CaseInsensitive))
			{
				return inst;
			}
			if (idx == 1)
			{
				secondInst = inst;
			}
			++idx;
		}
		if (secondInst)
		{
			return secondInst;
		}
	}
	return nullptr;
}

void MidiRouter::panicAllNotes()
{
	InstrumentTrack* target = nullptr;
	std::array<std::array<bool, MidiMaxKey + 1>, MidiChannelCount> notesToFlush{};
	uint16_t sustainToFlush = 0;

	{
		QMutexLocker lock(&m_routeMutex);
		target = m_focusedTrack;
		notesToFlush = m_activeNotes;
		sustainToFlush = m_activeSustainMask;
		for (auto& ch : m_activeNotes)
		{
			ch.fill(false);
		}
		m_activeSustainMask = 0;
	}

	if (!target)
	{
		return;
	}

	for (int ch = 0; ch < MidiChannelCount; ++ch)
	{
		for (int key = 0; key <= MidiMaxKey; ++key)
		{
			if (notesToFlush[ch][key])
			{
				target->processInEvent(MidiEvent(MidiNoteOff, ch, key, 0));
			}
		}
		if ((sustainToFlush & (1u << ch)) != 0)
		{
			target->processInEvent(MidiEvent(MidiControlChange, ch, MidiControllerSustain, 0));
		}
	}
	target->silenceAllNotes();
}

QVector<MidiDeviceInfo> MidiRouter::devices() const
{
	QMutexLocker lock(&m_devicesMutex);
	return m_cachedDevices;
}

int MidiRouter::connectedExternalDeviceCount() const
{
	QMutexLocker lock(&m_devicesMutex);
	int count = 0;
	for (const MidiDeviceInfo& dev : m_cachedDevices)
	{
		if (dev.connected && !dev.isInternal)
		{
			++count;
		}
	}
	return count;
}

MidiRouter::RoleConfig MidiRouter::defaultRoleForKey(const QString& canonicalKey)
{
	const bool internal = MidiPort::isInternalOrThroughPort(canonicalKey);
	RoleConfig cfg;
	cfg.trackEnabled = !internal;
	cfg.remoteEnabled = !internal;
	cfg.lastDisplayName = MidiPort::friendlyDeviceName(canonicalKey);
	return cfg;
}

MidiRouter::RoleConfig MidiRouter::roleForKeyLocked(const QString& canonicalKey) const
{
	auto it = m_deviceRoles.constFind(canonicalKey);
	if (it != m_deviceRoles.constEnd())
	{
		return it.value();
	}
	return defaultRoleForKey(canonicalKey);
}

bool MidiRouter::isTrackPortEnabled(const QString& portName) const
{
	QMutexLocker lock(&m_devicesMutex);
	if (portName.isEmpty())
	{
		return (m_client && m_client->isRaw()) ? m_rawTrackEnabled : true;
	}
	const QString key = MidiPort::canonicalDeviceKey(portName);
	if (key.isEmpty())
	{
		return true;
	}
	return roleForKeyLocked(key).trackEnabled;
}

bool MidiRouter::isRemotePortEnabled(const QString& portName) const
{
	QMutexLocker lock(&m_devicesMutex);
	if (portName.isEmpty())
	{
		return (m_client && m_client->isRaw()) ? m_rawRemoteEnabled : true;
	}
	const QString key = MidiPort::canonicalDeviceKey(portName);
	if (key.isEmpty())
	{
		return true;
	}
	return roleForKeyLocked(key).remoteEnabled;
}

bool MidiRouter::isRemoteEnabledForEvent(const MidiEvent& event) const
{
	if (event.source() != MidiEvent::Source::External)
	{
		return true;
	}
	if (!m_client)
	{
		return true;
	}
	const QString portName = m_client->sourcePortName(event);
	return isRemotePortEnabled(portName);
}

MidiDeviceTargetMode MidiRouter::deviceTargetMode(const QString& portName) const
{
	QMutexLocker lock(&m_devicesMutex);
	if (portName.isEmpty())
	{
		return MidiDeviceTargetMode::Auto;
	}
	const QString key = MidiPort::canonicalDeviceKey(portName);
	if (key.isEmpty())
	{
		return MidiDeviceTargetMode::Auto;
	}
	return roleForKeyLocked(key).targetMode;
}

void MidiRouter::setDeviceTrackEnabled(const QString& keyOrPort, bool enabled)
{
	const QString key = (keyOrPort == kRawRoleKey)
		? kRawRoleKey
		: MidiPort::canonicalDeviceKey(keyOrPort);
	if (key.isEmpty())
	{
		return;
	}

	{
		QMutexLocker lock(&m_devicesMutex);
		if (key == kRawRoleKey)
		{
			if (m_rawTrackEnabled == enabled)
			{
				return;
			}
			m_rawTrackEnabled = enabled;
		}
		else
		{
			RoleConfig cfg = roleForKeyLocked(key);
			if (cfg.trackEnabled == enabled)
			{
				return;
			}
			cfg.trackEnabled = enabled;
			m_deviceRoles.insert(key, cfg);
			for (MidiDeviceInfo& dev : m_cachedDevices)
			{
				if (dev.key == key)
				{
					dev.trackEnabled = enabled;
				}
			}
		}
	}

	if (!enabled)
	{
		panicAllNotes();
	}
	syncGlobalPortSubscriptions();
	saveConfig();
	emit devicesChanged();
	emit settingsChanged();
}

void MidiRouter::setDeviceRemoteEnabled(const QString& keyOrPort, bool enabled)
{
	const QString key = (keyOrPort == kRawRoleKey)
		? kRawRoleKey
		: MidiPort::canonicalDeviceKey(keyOrPort);
	if (key.isEmpty())
	{
		return;
	}

	{
		QMutexLocker lock(&m_devicesMutex);
		if (key == kRawRoleKey)
		{
			if (m_rawRemoteEnabled == enabled)
			{
				return;
			}
			m_rawRemoteEnabled = enabled;
		}
		else
		{
			RoleConfig cfg = roleForKeyLocked(key);
			if (cfg.remoteEnabled == enabled)
			{
				return;
			}
			cfg.remoteEnabled = enabled;
			m_deviceRoles.insert(key, cfg);
			for (MidiDeviceInfo& dev : m_cachedDevices)
			{
				if (dev.key == key)
				{
					dev.remoteEnabled = enabled;
				}
			}
		}
	}

	syncGlobalPortSubscriptions();
	saveConfig();
	emit devicesChanged();
	emit settingsChanged();
}

void MidiRouter::setDeviceTargetMode(const QString& keyOrPort, MidiDeviceTargetMode mode)
{
	const QString key = MidiPort::canonicalDeviceKey(keyOrPort);
	if (key.isEmpty() || key == kRawRoleKey)
	{
		return;
	}
	{
		QMutexLocker lock(&m_devicesMutex);
		RoleConfig cfg = roleForKeyLocked(key);
		if (cfg.targetMode == mode)
		{
			return;
		}
		cfg.targetMode = mode;
		m_deviceRoles.insert(key, cfg);
		for (MidiDeviceInfo& dev : m_cachedDevices)
		{
			if (dev.key == key)
			{
				dev.targetMode = mode;
			}
		}
	}
	saveConfig();
	emit devicesChanged();
	emit settingsChanged();
}

void MidiRouter::refreshDevices()
{
	MidiClient* client = m_client;
	if (!client)
	{
		return;
	}

	const QStringList rawPorts = client->readablePorts();
	QVector<MidiDeviceInfo> nextDevices;
	QSet<QString> nextExternalKeys;
	QSet<QString> seenKeys;
	QStringList newlyConnectedNames;
	QStringList newlyDisconnectedNames;

	{
		QMutexLocker lock(&m_devicesMutex);
		nextDevices.reserve(rawPorts.size());

		for (const QString& rawPort : rawPorts)
		{
			const QString key = MidiPort::canonicalDeviceKey(rawPort);
			if (key.isEmpty() || seenKeys.contains(key))
			{
				continue;
			}
			seenKeys.insert(key);

			const bool isInternal = MidiPort::isInternalOrThroughPort(rawPort);
			RoleConfig role = roleForKeyLocked(key);
			const QString friendly = MidiPort::friendlyDeviceName(rawPort);
			if (m_deviceRoles.contains(key) && !friendly.isEmpty())
			{
				role.lastDisplayName = friendly;
				m_deviceRoles.insert(key, role);
			}

			MidiDeviceInfo info;
			info.key = key;
			info.displayName = friendly.isEmpty() ? key : friendly;
			info.rawPortName = rawPort;
			info.trackEnabled = role.trackEnabled;
			info.remoteEnabled = role.remoteEnabled;
			info.connected = true;
			info.isInternal = isInternal;
			info.isLikelyPad = !isInternal && isLikelyPadController(info.displayName + QStringLiteral(" ") + rawPort);
			info.targetMode = role.targetMode;
			nextDevices.push_back(info);

			if (!isInternal)
			{
				nextExternalKeys.insert(key);
				if (m_hasBaselineScan && !m_connectedExternalKeys.contains(key))
				{
					newlyConnectedNames.push_back(info.displayName);
				}
			}
		}

		if (m_hasBaselineScan)
		{
			for (const QString& prevKey : m_connectedExternalKeys)
			{
				if (!nextExternalKeys.contains(prevKey))
				{
					const RoleConfig prevRole = roleForKeyLocked(prevKey);
					const QString label = prevRole.lastDisplayName.isEmpty()
						? MidiPort::friendlyDeviceName(prevKey)
						: prevRole.lastDisplayName;
					newlyDisconnectedNames.push_back(label.isEmpty() ? prevKey : label);
				}
			}
		}

		// Keep remembered disconnected external devices visible in settings
		for (auto it = m_deviceRoles.cbegin(); it != m_deviceRoles.cend(); ++it)
		{
			if (seenKeys.contains(it.key()) || MidiPort::isInternalOrThroughPort(it.key()))
			{
				continue;
			}
			MidiDeviceInfo offlineInfo;
			offlineInfo.key = it.key();
			offlineInfo.displayName = it.value().lastDisplayName.isEmpty()
				? MidiPort::friendlyDeviceName(it.key())
				: it.value().lastDisplayName;
			offlineInfo.trackEnabled = it.value().trackEnabled;
			offlineInfo.remoteEnabled = it.value().remoteEnabled;
			offlineInfo.connected = false;
			offlineInfo.isInternal = false;
			offlineInfo.isLikelyPad = isLikelyPadController(offlineInfo.displayName + QStringLiteral(" ") + it.key());
			offlineInfo.targetMode = it.value().targetMode;
			nextDevices.push_back(offlineInfo);
		}

		std::stable_sort(nextDevices.begin(), nextDevices.end(), [](const MidiDeviceInfo& a, const MidiDeviceInfo& b) {
			if (a.connected != b.connected)
			{
				return a.connected > b.connected;
			}
			if (a.isInternal != b.isInternal)
			{
				return !a.isInternal;
			}
			return a.displayName.localeAwareCompare(b.displayName) < 0;
		});

		m_cachedDevices = nextDevices;
		m_connectedExternalKeys = nextExternalKeys;
		m_hasBaselineScan = true;
	}

	if (!newlyDisconnectedNames.isEmpty())
	{
		panicAllNotes();
	}

	syncGlobalPortSubscriptions();
	syncClockOutPortSubscriptions();
	emit devicesChanged();

	for (const QString& name : newlyConnectedNames)
	{
		emit deviceHotPlugged(name, true);
	}
	for (const QString& name : newlyDisconnectedNames)
	{
		emit deviceHotPlugged(name, false);
	}
}

void MidiRouter::syncGlobalPortSubscriptions()
{
	MidiPort* globalPort = m_globalInputPort;
	MidiClient* client = m_client;
	if (!globalPort || !client)
	{
		return;
	}

	QVector<MidiDeviceInfo> snapshot;
	{
		QMutexLocker lock(&m_devicesMutex);
		snapshot = m_cachedDevices;
	}

	const QStringList clientPorts = client->readablePorts();
	const MidiPort::Map& currentPorts = globalPort->readablePorts();
	bool portsMismatch = (currentPorts.size() != clientPorts.size());
	if (!portsMismatch)
	{
		for (const QString& port : clientPorts)
		{
			if (!currentPorts.contains(port))
			{
				portsMismatch = true;
				break;
			}
		}
	}
	if (portsMismatch)
	{
		globalPort->updateReadablePorts();
	}

	QHash<QString, bool> desiredByRaw;
	for (const MidiDeviceInfo& dev : snapshot)
	{
		if (dev.connected && !dev.rawPortName.isEmpty())
		{
			desiredByRaw.insert(dev.rawPortName, dev.trackEnabled || dev.remoteEnabled);
		}
	}

	const MidiPort::Map currentMap = globalPort->readablePorts();
	for (auto it = currentMap.cbegin(); it != currentMap.cend(); ++it)
	{
		const bool want = desiredByRaw.contains(it.key())
			? desiredByRaw.value(it.key())
			: (isTrackPortEnabled(it.key()) || isRemotePortEnabled(it.key()));
		if (it.value() != want)
		{
			globalPort->subscribeReadablePort(it.key(), want);
		}
	}
}

InstrumentTrack* MidiRouter::resolveTargetTrack(const QString& portName, int channel) const
{
	const MidiDeviceTargetMode mode = deviceTargetMode(portName);
	const bool smart = isSmartChannelRoutingEnabled();

	// Rule 1: Any track explicitly pinned to this MIDI channel (Ch 1..16) routes directly
	if (mode == MidiDeviceTargetMode::Auto)
	{
		if (auto* pinned = findTrackPinnedToChannel(channel))
		{
			return pinned;
		}
	}

	if (mode == MidiDeviceTargetMode::DrumRack
		|| (mode == MidiDeviceTargetMode::Auto && smart && isLikelyPadController(portName)))
	{
		if (auto* dr = findDrumRackTrack())
		{
			return dr;
		}
	}

	if (mode == MidiDeviceTargetMode::Auto && smart)
	{
		// MIDI Channel 10 (0-indexed 9) -> DrumRack (GM drums & Oxygen/MPK combo pads)
		if (channel == 9)
		{
			if (auto* dr = findDrumRackTrack())
			{
				return dr;
			}
		}
		// MIDI Channel 2 (0-indexed 1) -> Secondary Song instrument (e.g. WaveForge Organ)
		if (channel == 1)
		{
			if (auto* sec = findSecondaryChannelTrack())
			{
				return sec;
			}
		}
	}

	return focusedTrack();
}

bool MidiRouter::handleTransportEvent(const MidiEvent& event)
{
	Song* song = Engine::getSong();
	if (!song)
	{
		return false;
	}

	enum class TransportCmd { None, PlayToggle, Stop, RecordToggle, Rewind, FastForward, LoopToggle, TrackPrev, TrackNext };
	TransportCmd cmd = TransportCmd::None;

	if (event.type() == MidiStart || event.type() == MidiContinue)
	{
		cmd = TransportCmd::PlayToggle;
	}
	else if (event.type() == MidiStop)
	{
		cmd = TransportCmd::Stop;
	}
	else if (event.type() == MidiControlChange)
	{
		const int cc = event.controllerNumber();
		const int val = event.controllerValue();
		// Trigger on button press (val >= 64); swallow release (val < 64) for transport/track CCs
		switch (cc)
		{
		case 14:  // Oxygen 49 Track < (standard mode)
		case 110: // Oxygen 49 / DAW Track < (DirectLink)
			if (val >= 64) { cmd = TransportCmd::TrackPrev; }
			else { return true; }
			break;
		case 15:  // Oxygen 49 Track > (standard mode)
		case 111: // Oxygen 49 / DAW Track > (DirectLink)
			if (val >= 64) { cmd = TransportCmd::TrackNext; }
			else { return true; }
			break;
		case 113: // Loop (Oxygen 49 / standard DAW transport)
			if (val >= 64) { cmd = TransportCmd::LoopToggle; }
			else { return true; }
			break;
		case 114: // Rewind
			if (val >= 64) { cmd = TransportCmd::Rewind; }
			else { return true; }
			break;
		case 115: // Fast Forward
			if (val >= 64) { cmd = TransportCmd::FastForward; }
			else { return true; }
			break;
		case 116: // Stop
			if (val >= 64) { cmd = TransportCmd::Stop; }
			else { return true; }
			break;
		case 117: // Play
			if (val >= 64) { cmd = TransportCmd::PlayToggle; }
			else { return true; }
			break;
		case 118: // Record
			if (val >= 64) { cmd = TransportCmd::RecordToggle; }
			else { return true; }
			break;
		default:
			return false;
		}
	}

	if (cmd == TransportCmd::None)
	{
		return false;
	}

	QMetaObject::invokeMethod(song, [this, song, cmd]() {
		switch (cmd)
		{
		case TransportCmd::TrackPrev:
			stepFocusedTrack(-1);
			break;
		case TransportCmd::TrackNext:
			stepFocusedTrack(+1);
			break;
		case TransportCmd::PlayToggle:
			if (song->isPlaying())
			{
				song->togglePause();
			}
			else
			{
				song->playSong();
			}
			break;
		case TransportCmd::Stop:
			song->stop();
			break;
		case TransportCmd::RecordToggle:
			if (song->isRecording())
			{
				song->stop();
			}
			else
			{
				song->playAndRecord();
			}
			break;
		case TransportCmd::Rewind:
		{
			const tick_t cur = song->getPlayPos().getTicks();
			const tick_t step = DefaultTicksPerBar;
			song->setPlayPos(cur > step ? (cur - step) : 0, song->playMode());
			break;
		}
		case TransportCmd::FastForward:
		{
			const tick_t cur = song->getPlayPos().getTicks();
			song->setPlayPos(cur + DefaultTicksPerBar, song->playMode());
			break;
		}
		case TransportCmd::LoopToggle:
		{
			auto& tl = song->getTimeline();
			tl.setLoopEnabled(!tl.loopEnabled());
			break;
		}
		case TransportCmd::None:
			break;
		}
	}, Qt::QueuedConnection);

	return true;
}

void MidiRouter::handleStandardCcForTrack(InstrumentTrack* target, int cc, int value)
{
	if (!target)
	{
		return;
	}

	const float norm = std::clamp(static_cast<float>(value) / 127.0f, 0.0f, 1.0f);
	const bool pickup = m_pickupModeEnabled.load(std::memory_order_relaxed);
	QPointer<InstrumentTrack> safeTrack(target);

	QMetaObject::invokeMethod(target, [this, safeTrack, cc, value, norm, pickup]() {
		InstrumentTrack* tr = safeTrack.data();
		if (!tr)
		{
			return;
		}

		auto shouldApplyWithPickup = [this, pickup](AutomatableModel* m, float targetVal, float lo, float hi) -> bool {
			if (!m || m->controllerConnection() != nullptr)
			{
				return false;
			}
			if (!pickup)
			{
				return true;
			}
			const float span = std::max(1e-6f, hi - lo);
			const float curNorm = std::clamp((m->value<float>() - lo) / span, 0.0f, 1.0f);
			const float tgtNorm = std::clamp((targetVal - lo) / span, 0.0f, 1.0f);
			constexpr float kCatchTol = 0.045f; // ~5 MIDI steps tolerance
			const bool closeEnough = std::abs(tgtNorm - curNorm) <= kCatchTol;
			bool crossed = false;
			auto it = m_pickupLastNorm.constFind(m);
			if (it != m_pickupLastNorm.constEnd())
			{
				const float prevNorm = it.value();
				crossed = ((prevNorm - curNorm) * (tgtNorm - curNorm) <= 0.0f);
			}
			if (!m_pickupDestroyedWired.contains(m))
			{
				m_pickupDestroyedWired.insert(m);
				connect(m, &QObject::destroyed, this, [this, m]() {
					m_pickupLastNorm.remove(m);
					m_pickupDestroyedWired.remove(m);
				});
			}
			m_pickupLastNorm.insert(m, tgtNorm);
			return closeEnough || crossed;
		};

		auto setIfUnbound = [&shouldApplyWithPickup](AutomatableModel* m, float targetVal) {
			if (!m) { return; }
			const float lo = m->minValue<float>();
			const float hi = m->maxValue<float>();
			if (!shouldApplyWithPickup(m, targetVal, lo, hi))
			{
				return;
			}
			m->setValue(targetVal);
		};
		auto setNormalizedIfUnbound = [&setIfUnbound](AutomatableModel* m, float n) {
			if (!m || m->controllerConnection() != nullptr)
			{
				return;
			}
			const float lo = m->minValue<float>();
			const float hi = m->maxValue<float>();
			setIfUnbound(m, lo + n * (hi - lo));
		};

		Instrument* inst = tr->instrument();
		switch (cc)
		{
		case 7: // Channel / Track Volume (map 0..127 -> 0..100% nominal)
			if (auto* vm = tr->volumeModel(); vm && shouldApplyWithPickup(vm, norm * 100.0f, 0.0f, 100.0f))
			{
				vm->setValue(norm * 100.0f);
			}
			break;
		case 10: // Pan (-100..+100 with clean center snap at 64)
			setIfUnbound(tr->panningModel(), (value == 64) ? 0.0f : (norm * 200.0f - 100.0f));
			break;
		case 74: // Brightness / Cutoff / Macro 1 (Oxygen Knob 1)
		case 20:
			if (auto* m = findChildModelByNames(inst, {"macro_0", "cutoff", "Cutoff", "Filter Cutoff"}))
			{
				setNormalizedIfUnbound(m, norm);
			}
			break;
		case 71: // Resonance / Timbre / Macro 2 (Oxygen Knob 2)
		case 21:
			if (auto* m = findChildModelByNames(inst, {"macro_1", "resonance", "Resonance", "Filter Resonance"}))
			{
				setNormalizedIfUnbound(m, norm);
			}
			break;
		case 73: // Attack / Macro 3 (Oxygen Knob 5)
		case 22:
			if (auto* m = findChildModelByNames(inst, {"macro_2", "attack", "Attack"}))
			{
				setNormalizedIfUnbound(m, norm);
			}
			break;
		case 72: // Release / Macro 4 (Oxygen Knob 6)
		case 23:
			if (auto* m = findChildModelByNames(inst, {"macro_3", "release", "Release"}))
			{
				setNormalizedIfUnbound(m, norm);
			}
			break;
		case 91: // Reverb Send / Level (Oxygen Knob 3)
			if (auto* revOn = findChildModelByNames(inst, {"reverbOn", "Reverb"}))
			{
				if (revOn->controllerConnection() == nullptr) { revOn->setValue(value > 0 ? 1.0f : 0.0f); }
			}
			if (auto* revLvl = findChildModelByNames(inst, {"reverbLevel", "Reverb level"}))
			{
				setNormalizedIfUnbound(revLvl, norm);
			}
			break;
		case 93: // Chorus Send / Level (Oxygen Knob 4)
			if (auto* choOn = findChildModelByNames(inst, {"chorusOn", "Chorus"}))
			{
				if (choOn->controllerConnection() == nullptr) { choOn->setValue(value > 0 ? 1.0f : 0.0f); }
			}
			if (auto* choLvl = findChildModelByNames(inst, {"chorusLevel", "Chorus level"}))
			{
				setNormalizedIfUnbound(choLvl, norm);
			}
			break;
		default:
			break;
		}
	}, Qt::QueuedConnection);
}

void MidiRouter::processInEvent(const MidiEvent& event, const TimePos& time, f_cnt_t offset)
{
	QString portName;
	if (event.source() == MidiEvent::Source::External && m_client)
	{
		portName = m_client->sourcePortName(event);
	}

	// Transport buttons (Oxygen 49 CC 113-118 + MidiStart/Stop/Continue) work whenever Remote is enabled
	if (isStandardCcMappingEnabled() && isRemotePortEnabled(portName))
	{
		if (handleTransportEvent(event))
		{
			return;
		}
	}

	if (!isAutoAssignEnabled())
	{
		return;
	}

	if (event.source() == MidiEvent::Source::External && m_client && !isTrackPortEnabled(portName))
	{
		return;
	}

	InstrumentTrack* target = resolveTargetTrack(portName, event.channel());
	if (!target)
	{
		return;
	}

	MidiPort* targetPort = target->midiPort();
	if (targetPort && targetPort->isInputEnabled())
	{
		if (!portName.isEmpty() && targetPort->readablePorts().value(portName, false))
		{
			return; // Avoid duplicate notes: track already has an explicit subscription to this port
		}
		if (portName.isEmpty() && m_client && m_client->isRaw())
		{
			return; // Avoid duplicate notes on raw client broadcasts
		}
	}

	MidiEvent filteredEvent = event;
	if (targetPort)
	{
		const int inChan = targetPort->m_inputChannelModel.value();
		if (inChan > 0 && inChan - 1 != filteredEvent.channel())
		{
			return;
		}
		const int fixedVel = targetPort->m_fixedInputVelocityModel.value();
		if (fixedVel >= 0 && filteredEvent.type() == MidiNoteOn && filteredEvent.velocity() > 0)
		{
			filteredEvent.setVelocity(fixedVel);
		}
	}

	// Apply global input velocity curve (Soft / Linear / Hard / Fixed100) when track doesn't override fixed velocity
	if (filteredEvent.type() == MidiNoteOn && filteredEvent.velocity() > 0
		&& (!targetPort || targetPort->m_fixedInputVelocityModel.value() < 0))
	{
		const MidiVelocityCurve curve = velocityCurve();
		if (curve != MidiVelocityCurve::Linear)
		{
			filteredEvent.setVelocity(applyVelocityCurve(filteredEvent.velocity(), curve));
		}
	}

	// MIDI Program Change (0xC0, e.g. Oxygen 49 PGM -/+) -> switch .xpf presets for native LMMS synths (e.g. WaveForge).
	// Pass through natively to SF2, CLAP, VST3, LV2, and DrumRack plugins (zero-alloc check on MIDI thread).
	if (filteredEvent.type() == MidiProgramChange)
	{
		const char* pluginName = (target->instrument() && target->instrument()->descriptor())
			? target->instrument()->descriptor()->name
			: nullptr;
		const bool passThroughNative = !pluginName
			|| qstricmp(pluginName, "sf2player") == 0
			|| qstricmp(pluginName, "clapinstrument") == 0
			|| qstricmp(pluginName, "vst3instrument") == 0
			|| qstricmp(pluginName, "lv2instrument") == 0
			|| qstricmp(pluginName, "drumrack") == 0;
		if (!passThroughNative)
		{
			const int prog = std::clamp<int>(filteredEvent.program(), 0, MidiProgramCount - 1);
			QPointer<InstrumentTrack> safeTarget(target);
			QMetaObject::invokeMethod(this, [this, safeTarget, prog]() {
				if (InstrumentTrack* tr = safeTarget.data())
				{
					loadPresetByProgram(tr, prog);
				}
			}, Qt::QueuedConnection);
			return;
		}
	}

	// Standard hardware knobs/sliders -> Volume, Pan, Macros 1-4, Reverb, Chorus (respects explicit MIDI Learn)
	if (filteredEvent.type() == MidiControlChange
		&& isStandardCcMappingEnabled()
		&& isRemotePortEnabled(portName))
	{
		const int cc = filteredEvent.controllerNumber();
		if (cc == 7 || cc == 10 || cc == 71 || cc == 72 || cc == 73 || cc == 74
			|| cc == 91 || cc == 93 || (cc >= 20 && cc <= 23))
		{
			handleStandardCcForTrack(target, cc, filteredEvent.controllerValue());
		}
	}

	{
		QMutexLocker lock(&m_routeMutex);
		if (m_focusedTrack == target)
		{
			const int ch = std::clamp<int>(filteredEvent.channel(), 0, MidiChannelCount - 1);
			if (filteredEvent.type() == MidiNoteOn && filteredEvent.velocity() > 0)
			{
				const int key = std::clamp<int>(filteredEvent.key(), 0, MidiMaxKey);
				m_activeNotes[ch][key] = true;
			}
			else if (filteredEvent.type() == MidiNoteOff
				|| (filteredEvent.type() == MidiNoteOn && filteredEvent.velocity() == 0))
			{
				const int key = std::clamp<int>(filteredEvent.key(), 0, MidiMaxKey);
				m_activeNotes[ch][key] = false;
			}
			else if (filteredEvent.type() == MidiControlChange
				&& filteredEvent.controllerNumber() == MidiControllerSustain)
			{
				if (filteredEvent.controllerValue() >= 64)
				{
					m_activeSustainMask |= static_cast<uint16_t>(1u << ch);
				}
				else
				{
					m_activeSustainMask &= static_cast<uint16_t>(~(1u << ch));
				}
			}
		}
	}

	target->processInEvent(filteredEvent, time, offset);
}

void MidiRouter::recordActivityRT(const MidiEvent& event)
{
	if (event.source() != MidiEvent::Source::External)
	{
		return;
	}

	const qint64 eventNowMs = QDateTime::currentMSecsSinceEpoch();
	const MidiEventTypes type = event.type();

	// Always push into the lock-free incoming MIDI stream ring (used by poll_midi_in / Project Scripts)
	if (type == MidiNoteOn || type == MidiNoteOff || type == MidiControlChange
		|| type == MidiPitchBend || type == MidiProgramChange
		|| type == MidiChannelPressure || type == MidiKeyPressure)
	{
		MidiInEventRecord rec{};
		rec.sequence = m_midiInSeq.fetch_add(1, std::memory_order_acq_rel) + 1;
		rec.timestampMs = eventNowMs;
		rec.type = type;
		rec.channel = std::clamp<int>(event.channel(), 0, MidiChannelCount - 1);
		if (type == MidiNoteOn || type == MidiNoteOff || type == MidiKeyPressure)
		{
			rec.data1 = std::clamp<int>(event.key(), 0, MidiMaxKey);
			rec.data2 = std::clamp<int>(event.velocity(), 0, MidiMaxVelocity);
		}
		else if (type == MidiControlChange)
		{
			rec.data1 = std::clamp<int>(event.controllerNumber(), 0, MidiControllerCount - 1);
			rec.data2 = std::clamp<int>(event.controllerValue(), 0, MidiMaxControllerValue);
		}
		else if (type == MidiPitchBend)
		{
			rec.data1 = std::clamp<int>(event.pitchBend(), MidiMinPitchBend, MidiMaxPitchBend);
			rec.data2 = 0;
		}
		else
		{
			rec.data1 = std::clamp<int>(event.param(0), 0, 127);
			rec.data2 = std::clamp<int>(event.param(1), 0, 127);
		}
		if (m_client)
		{
			const QByteArray pUtf8 = m_client->sourcePortName(event).toUtf8();
			const size_t n = std::min<size_t>(static_cast<size_t>(pUtf8.size()), sizeof(rec.portName) - 1);
			if (n > 0) { std::memcpy(rec.portName, pUtf8.constData(), n); }
			rec.portName[n] = '\0';
		}
		m_midiInRing.push(rec);
	}

	int data1 = 0;
	int data2 = 0;

	switch (type)
	{
	case MidiNoteOn:
		if (event.velocity() <= 0)
		{
			// Preserve recent NoteOn badge for staccato playing
			const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
			const qint64 prevMs = m_activityTimeMs.load(std::memory_order_relaxed);
			const uint64_t prevPacked = m_activityPacked.load(std::memory_order_relaxed);
			const auto prevType = static_cast<MidiEventTypes>(prevPacked & 0xFFu);
			if (prevType == MidiNoteOn && (nowMs - prevMs) < kStaccatoNoteHoldMs)
			{
				return;
			}
			return;
		}
		data1 = std::clamp<int>(event.key(), 0, MidiMaxKey);
		data2 = std::clamp<int>(event.velocity(), 0, MidiMaxVelocity);
		break;

	case MidiNoteOff:
		// Keep previous NoteOn readout visible across quick staccato releases
		return;

	case MidiControlChange:
		data1 = std::clamp<int>(event.controllerNumber(), 0, MidiControllerCount - 1);
		data2 = std::clamp<int>(event.controllerValue(), 0, MidiMaxControllerValue);
		break;

	case MidiPitchBend:
		data1 = std::clamp<int>(event.pitchBend(), MidiMinPitchBend, MidiMaxPitchBend);
		data2 = 0;
		break;

	case MidiProgramChange:
		data1 = std::clamp<int>(event.program(), 0, MidiProgramCount - 1);
		data2 = 0;
		break;

	case MidiChannelPressure:
		data1 = std::clamp<int>(event.channelPressure(), 0, MidiMaxVelocity);
		data2 = 0;
		break;

	case MidiKeyPressure:
		data1 = std::clamp<int>(event.key(), 0, MidiMaxKey);
		data2 = std::clamp<int>(event.velocity(), 0, MidiMaxVelocity);
		break;

	default:
		return;
	}

	const uint64_t packed =
		(static_cast<uint64_t>(static_cast<uint8_t>(type)) & 0xFFull)
		| ((static_cast<uint64_t>(std::clamp<int>(event.channel(), 0, MidiChannelCount - 1)) & 0xFFull) << 8)
		| ((static_cast<uint64_t>(data1) & 0xFFFFull) << 16)
		| ((static_cast<uint64_t>(data2) & 0xFFFFull) << 32);

	const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
	m_activityTimeMs.store(nowMs, std::memory_order_relaxed);
	m_activityPacked.store(packed, std::memory_order_relaxed);
	m_activitySeq.fetch_add(1, std::memory_order_release);
}

MidiActivitySnapshot MidiRouter::activitySnapshot() const
{
	MidiActivitySnapshot snap;
	uint64_t seqBefore = 0;
	uint64_t seqAfter = 0;
	uint64_t packed = 0;
	qint64 timeMs = 0;

	do
	{
		seqBefore = m_activitySeq.load(std::memory_order_acquire);
		packed = m_activityPacked.load(std::memory_order_relaxed);
		timeMs = m_activityTimeMs.load(std::memory_order_relaxed);
		seqAfter = m_activitySeq.load(std::memory_order_acquire);
	} while (seqBefore != seqAfter);

	snap.sequence = seqAfter;
	snap.timestampMs = timeMs;
	if (seqAfter > 0)
	{
		snap.type = static_cast<MidiEventTypes>(packed & 0xFFu);
		snap.channel = static_cast<int>((packed >> 8) & 0xFFu);
		snap.data1 = static_cast<int>((packed >> 16) & 0xFFFFu);
		snap.data2 = static_cast<int>((packed >> 32) & 0xFFFFu);
	}
	return snap;
}

QString MidiRouter::formatMidiEventBadge(const MidiActivitySnapshot& snapshot)
{
	static constexpr const char* kNoteNames[12] = {
		"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"
	};

	switch (snapshot.type)
	{
	case MidiNoteOn:
	{
		const int key = std::clamp(snapshot.data1, 0, MidiMaxKey);
		const int octave = (key / 12) - 1;
		const QString noteName = QString::fromLatin1(kNoteNames[key % 12]) + QString::number(octave);
		return QStringLiteral("%1 %2").arg(noteName).arg(snapshot.data2);
	}
	case MidiControlChange:
		return QStringLiteral("CC%1 %2").arg(snapshot.data1).arg(snapshot.data2);
	case MidiPitchBend:
	{
		const int pct = std::clamp(static_cast<int>(qRound(((snapshot.data1 - 8192) * 100.0) / 8192.0)), -100, 100);
		return pct >= 0
			? QStringLiteral("PB +%1%").arg(pct)
			: QStringLiteral("PB %1%").arg(pct);
	}
	case MidiProgramChange:
		return QStringLiteral("PC %1").arg(snapshot.data1, 3, 10, QLatin1Char('0'));
	case MidiChannelPressure:
		return QStringLiteral("AT %1").arg(snapshot.data1);
	case MidiKeyPressure:
	{
		const int key = std::clamp(snapshot.data1, 0, MidiMaxKey);
		const int octave = (key / 12) - 1;
		const QString noteName = QString::fromLatin1(kNoteNames[key % 12]) + QString::number(octave);
		return QStringLiteral("PA %1 %2").arg(noteName).arg(snapshot.data2);
	}
	default:
		return QString();
	}
}

} // namespace lmms
