/*
 * MidiRouter.h - Central plug-and-play MIDI router, per-device role manager,
 *                hot-plug coordinator, and telemetry monitor.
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

#ifndef LMMS_MIDI_ROUTER_H
#define LMMS_MIDI_ROUTER_H

#include <array>
#include <atomic>
#include <cstdint>

#include <QHash>
#include <QMetaObject>
#include <QMutex>
#include <QObject>
#include <QSet>
#include <QString>
#include <QVector>

#include "lmms_export.h"
#include "Midi.h"
#include "MidiEvent.h"
#include "MidiEventProcessor.h"

namespace lmms
{

class InstrumentTrack;
class MidiClient;
class MidiPort;

enum class MidiDeviceTargetMode : int
{
	Auto = 0,
	FollowFocus = 1,
	DrumRack = 2
};

struct LMMS_EXPORT MidiDeviceInfo
{
	QString key;
	QString displayName;
	QString rawPortName;
	bool trackEnabled = true;
	bool remoteEnabled = true;
	bool connected = true;
	bool isInternal = false;
	bool isLikelyPad = false;
	MidiDeviceTargetMode targetMode = MidiDeviceTargetMode::Auto;
};

struct LMMS_EXPORT MidiActivitySnapshot
{
	uint64_t sequence = 0;
	qint64 timestampMs = 0;
	MidiEventTypes type = MidiNoteOn;
	int channel = 0;
	int data1 = 0;
	int data2 = 0;
};

class LMMS_EXPORT MidiRouter : public QObject, public MidiEventProcessor
{
	Q_OBJECT
public:
	static MidiRouter* instance();

	void loadConfig();
	void saveConfig() const;

	void attachClient(MidiClient* client);
	void detachClient();
	MidiClient* client() const { return m_client; }

	bool isAutoAssignEnabled() const;
	void setAutoAssignEnabled(bool enabled);

	bool isSmartChannelRoutingEnabled() const;
	void setSmartChannelRoutingEnabled(bool enabled);

	bool isStandardCcMappingEnabled() const;
	void setStandardCcMappingEnabled(bool enabled);

	static bool isLikelyPadController(const QString& keyOrPort);

	InstrumentTrack* focusedTrack() const;
	void setFocusedTrack(InstrumentTrack* track);
	void clearFocusedTrack(InstrumentTrack* track);
	InstrumentTrack* ensureFallbackFocusedTrack();
	InstrumentTrack* findDrumRackTrack() const;
	InstrumentTrack* findSecondaryChannelTrack() const;
	void panicAllNotes();

	QVector<MidiDeviceInfo> devices() const;
	int connectedExternalDeviceCount() const;
	bool isTrackPortEnabled(const QString& portName) const;
	bool isRemotePortEnabled(const QString& portName) const;
	bool isRemoteEnabledForEvent(const MidiEvent& event) const;
	MidiDeviceTargetMode deviceTargetMode(const QString& portName) const;

	void setDeviceTrackEnabled(const QString& keyOrPort, bool enabled);
	void setDeviceRemoteEnabled(const QString& keyOrPort, bool enabled);
	void setDeviceTargetMode(const QString& keyOrPort, MidiDeviceTargetMode mode);

	void processInEvent(const MidiEvent& event, const TimePos& time = TimePos(), f_cnt_t offset = 0) override;
	void processOutEvent(const MidiEvent& event, const TimePos& time = TimePos(), f_cnt_t offset = 0) override {}

	void recordActivityRT(const MidiEvent& event);
	MidiActivitySnapshot activitySnapshot() const;
	static QString formatMidiEventBadge(const MidiActivitySnapshot& snapshot);

public slots:
	void refreshDevices();

signals:
	void focusedTrackChanged(lmms::InstrumentTrack* track);
	void devicesChanged();
	void settingsChanged();
	void deviceHotPlugged(const QString& displayName, bool connected);

private:
	struct RoleConfig
	{
		bool trackEnabled = true;
		bool remoteEnabled = true;
		MidiDeviceTargetMode targetMode = MidiDeviceTargetMode::Auto;
		QString lastDisplayName;
	};

	MidiRouter();
	~MidiRouter() override;

	void syncGlobalPortSubscriptions();
	static RoleConfig defaultRoleForKey(const QString& canonicalKey);
	RoleConfig roleForKeyLocked(const QString& canonicalKey) const;
	InstrumentTrack* resolveTargetTrack(const QString& portName, int channel) const;
	bool handleTransportEvent(const MidiEvent& event);
	void handleStandardCcForTrack(InstrumentTrack* target, int cc, int value);

	MidiClient* m_client = nullptr;
	MidiPort* m_globalInputPort = nullptr;

	mutable QMutex m_routeMutex;
	InstrumentTrack* m_focusedTrack = nullptr;
	QMetaObject::Connection m_focusedDestroyConn;
	InstrumentTrack* m_activeDrumRackTrack = nullptr;
	QMetaObject::Connection m_drumRackDestroyConn;
	std::array<std::array<bool, MidiMaxKey + 1>, MidiChannelCount> m_activeNotes{};
	uint16_t m_activeSustainMask = 0;

	mutable QMutex m_devicesMutex;
	bool m_autoAssignEnabled = true;
	bool m_smartChannelRoutingEnabled = true;
	bool m_standardCcMappingEnabled = true;
	bool m_rawTrackEnabled = true;
	bool m_rawRemoteEnabled = true;
	QHash<QString, RoleConfig> m_deviceRoles;
	QVector<MidiDeviceInfo> m_cachedDevices;
	QSet<QString> m_connectedExternalKeys;
	bool m_hasBaselineScan = false;

	std::atomic<uint64_t> m_activitySeq{0};
	std::atomic<qint64> m_activityTimeMs{0};
	std::atomic<uint64_t> m_activityPacked{0};
};

} // namespace lmms

#endif // LMMS_MIDI_ROUTER_H
