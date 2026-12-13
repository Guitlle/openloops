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

#include <QDateTime>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutexLocker>

#include "ConfigManager.h"
#include "Engine.h"
#include "InstrumentTrack.h"
#include "MidiClient.h"
#include "MidiPort.h"
#include "PatternStore.h"
#include "Song.h"

namespace lmms
{

namespace
{
constexpr qint64 kStaccatoNoteHoldMs = 800;
const QString kRawRoleKey = QStringLiteral("__lmms_raw__");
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
	const QString autoPlayVal = ConfigManager::inst()->value(
		QStringLiteral("midi"), QStringLiteral("autoplayselected"), QStringLiteral("1"));
	const bool autoPlay = (QString::compare(autoPlayVal, QStringLiteral("0"), Qt::CaseInsensitive) != 0)
		&& (QString::compare(autoPlayVal, QStringLiteral("false"), Qt::CaseInsensitive) != 0);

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
					cfg.lastDisplayName = obj.value(QStringLiteral("name")).toString();
					loadedRoles.insert(it.key(), cfg);
				}
			}
		}
	}

	{
		QMutexLocker lock(&m_devicesMutex);
		m_autoAssignEnabled = autoPlay;
		m_rawTrackEnabled = rawTrack;
		m_rawRemoteEnabled = rawRemote;
		m_deviceRoles = loadedRoles;
	}
}

void MidiRouter::saveConfig() const
{
	bool autoPlay = true;
	bool rawTrack = true;
	bool rawRemote = true;
	QHash<QString, RoleConfig> rolesCopy;

	{
		QMutexLocker lock(&m_devicesMutex);
		autoPlay = m_autoAssignEnabled;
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
	m_client->connectRPChanged(this, SLOT(refreshDevices()));
	refreshDevices();
}

void MidiRouter::detachClient()
{
	panicAllNotes();

	MidiPort* oldPort = m_globalInputPort;
	m_globalInputPort = nullptr;
	m_client = nullptr;
	delete oldPort;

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

	emit focusedTrackChanged(track);
}

void MidiRouter::clearFocusedTrack(InstrumentTrack* track)
{
	bool cleared = false;
	{
		QMutexLocker lock(&m_routeMutex);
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

void MidiRouter::processInEvent(const MidiEvent& event, const TimePos& time, f_cnt_t offset)
{
	if (!isAutoAssignEnabled())
	{
		return;
	}

	QString portName;
	if (event.source() == MidiEvent::Source::External && m_client)
	{
		portName = m_client->sourcePortName(event);
		if (!isTrackPortEnabled(portName))
		{
			return;
		}
	}

	InstrumentTrack* target = focusedTrack();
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

	{
		QMutexLocker lock(&m_routeMutex);
		if (m_focusedTrack != target)
		{
			return;
		}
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

	target->processInEvent(filteredEvent, time, offset);
}

void MidiRouter::recordActivityRT(const MidiEvent& event)
{
	if (event.source() != MidiEvent::Source::External)
	{
		return;
	}

	int data1 = 0;
	int data2 = 0;
	const MidiEventTypes type = event.type();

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
