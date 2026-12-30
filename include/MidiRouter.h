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
#include "rt/RtPrimitives.h"

namespace lmms
{

class AutomatableModel;
class InstrumentTrack;
class MidiClient;
class MidiPort;

enum class MidiDeviceTargetMode : int
{
	Auto = 0,
	FollowFocus = 1,
	DrumRack = 2
};

enum class MidiVelocityCurve : int
{
	Linear = 0,
	Soft = 1,
	Hard = 2,
	Fixed100 = 3
};

struct LMMS_EXPORT MidiInEventRecord
{
	uint64_t sequence = 0;
	qint64 timestampMs = 0;
	MidiEventTypes type = MidiNoteOn;
	int channel = 0; // 0..15
	int data1 = 0;
	int data2 = 0;
	char portName[64]{};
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

struct LMMS_EXPORT MidiControlSnapshot
{
	QString label;
	int cc = 0;
	float valueNorm = 0.0f;
	bool bound = false;
	bool hasPickupGhost = false;
	float pickupGhostNorm = 0.0f;
};

class LMMS_EXPORT MidiRouter : public QObject, public MidiEventProcessor
{
	Q_OBJECT
public:
	static constexpr size_t kMidiInRingCapacity = 1024;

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

	// Soft-takeover (Pickup Mode) for standard CC knobs/faders
	bool isPickupModeEnabled() const;
	void setPickupModeEnabled(bool enabled);

	// Input velocity curve (Linear, Soft, Hard, Fixed100)
	MidiVelocityCurve velocityCurve() const;
	void setVelocityCurve(MidiVelocityCurve curve);
	static int applyVelocityCurve(int rawVelocity, MidiVelocityCurve curve) noexcept;

	// 24 PPQN MIDI Clock Output + Start/Stop
	bool isMidiClockOutEnabled() const;
	void setMidiClockOutEnabled(bool enabled);
	QString midiClockOutPort() const;
	void setMidiClockOutPort(const QString& port);
	void advanceMidiClockRT(f_cnt_t frames, sample_rate_t sampleRate, double bpm, bool isPlaying) noexcept;

	// Lock-free incoming MIDI event stream for Project Scripts / RPC (poll_midi_in)
	QVector<MidiInEventRecord> pollIncomingEvents(
		uint64_t sinceSeq,
		int maxEvents = 64,
		uint64_t* outLatestSeq = nullptr) const;
	uint64_t latestIncomingEventSeq() const noexcept
	{
		return m_midiInSeq.load(std::memory_order_acquire);
	}

	static bool isLikelyPadController(const QString& keyOrPort);

	InstrumentTrack* focusedTrack() const;
	void setFocusedTrack(InstrumentTrack* track);
	void clearFocusedTrack(InstrumentTrack* track);
	InstrumentTrack* ensureFallbackFocusedTrack();
	QVector<InstrumentTrack*> allInstrumentTracks() const;
	InstrumentTrack* stepFocusedTrack(int delta);
	QString trackContainerLabel(const InstrumentTrack* track) const;
	InstrumentTrack* findTrackPinnedToChannel(int channel) const;
	InstrumentTrack* findDrumRackTrack() const;
	InstrumentTrack* findSecondaryChannelTrack() const;
	void panicAllNotes();

	// Universal .xpf preset switching via MIDI Program Change (0xC0) & HUD
	struct PresetEntry
	{
		QString name;
		QString path;
	};
	QVector<PresetEntry> availablePresetsForTrack(const InstrumentTrack* track) const;
	bool loadPresetByProgram(InstrumentTrack* track, int program);
	bool stepPreset(InstrumentTrack* track, int delta);
	QString currentPresetName(const InstrumentTrack* track) const;
	int currentPresetIndex(const InstrumentTrack* track) const;

	// Live 8-control snapshot (with Pickup Mode ghost position) for the MIDI Controller HUD
	QVector<MidiControlSnapshot> standardControlSnapshots(InstrumentTrack* track) const;
	bool setStandardControlValueNorm(InstrumentTrack* track, int cc, float norm);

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
	void presetChanged(lmms::InstrumentTrack* track, const QString& presetName, int index, int total);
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
	void syncClockOutPortSubscriptions();
	static RoleConfig defaultRoleForKey(const QString& canonicalKey);
	RoleConfig roleForKeyLocked(const QString& canonicalKey) const;
	InstrumentTrack* resolveTargetTrack(const QString& portName, int channel) const;
	bool handleTransportEvent(const MidiEvent& event);
	void handleStandardCcForTrack(InstrumentTrack* target, int cc, int value);

	MidiClient* m_client = nullptr;
	MidiPort* m_globalInputPort = nullptr;
	std::atomic<MidiPort*> m_clockOutPort{nullptr};
	std::atomic<int> m_clockRtInFlight{0};

	mutable QMutex m_routeMutex;
	InstrumentTrack* m_focusedTrack = nullptr;
	QMetaObject::Connection m_focusedDestroyConn;
	InstrumentTrack* m_activeDrumRackTrack = nullptr;
	QMetaObject::Connection m_drumRackDestroyConn;
	std::array<std::array<bool, MidiMaxKey + 1>, MidiChannelCount> m_activeNotes{};
	uint16_t m_activeSustainMask = 0;

	// Main-thread pickup latch map (model -> last normalized CC seen)
	QHash<const AutomatableModel*, float> m_pickupLastNorm;
	QSet<const AutomatableModel*> m_pickupDestroyedWired;
	// Main-thread last loaded preset per track (track -> {index, displayName})
	QHash<const InstrumentTrack*, QPair<int, QString>> m_trackPresetState;

	mutable QMutex m_devicesMutex;
	bool m_autoAssignEnabled = true;
	bool m_smartChannelRoutingEnabled = true;
	bool m_standardCcMappingEnabled = true;
	std::atomic<bool> m_pickupModeEnabled{true};
	std::atomic<int> m_velocityCurve{static_cast<int>(MidiVelocityCurve::Linear)};
	std::atomic<bool> m_clockOutEnabled{false};
	QString m_clockOutPortFilter;
	bool m_rawTrackEnabled = true;
	bool m_rawRemoteEnabled = true;
	QHash<QString, RoleConfig> m_deviceRoles;
	QVector<MidiDeviceInfo> m_cachedDevices;
	QSet<QString> m_connectedExternalKeys;
	bool m_hasBaselineScan = false;

	// RT MIDI Clock generator state (audio thread only)
	bool m_clockWasPlaying = false;
	double m_clockPulseAccum = 0.0;

	std::atomic<uint64_t> m_activitySeq{0};
	std::atomic<qint64> m_activityTimeMs{0};
	std::atomic<uint64_t> m_activityPacked{0};

	// Lock-free incoming MIDI event stream ring for Project Scripts / RPC
	std::atomic<uint64_t> m_midiInSeq{0};
	rt::SeqlockRing<MidiInEventRecord, kMidiInRingCapacity> m_midiInRing;
};

} // namespace lmms

#endif // LMMS_MIDI_ROUTER_H
