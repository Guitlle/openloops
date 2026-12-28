/*
 * AudioDevice.h - base-class for audio-devices, used by LMMS audio engine
 *
 * Copyright (c) 2004-2014 Tobias Doerffel <tobydox/at/users.sourceforge.net>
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
 *
 */

#ifndef LMMS_AUDIO_DEVICE_H
#define LMMS_AUDIO_DEVICE_H

#include <span>
#include <QMutex>
#include <QString>
#include <QStringList>
#include <samplerate.h>

#include "LmmsTypes.h"

class QThread;

namespace lmms
{

class AudioEngine;
class AudioBusHandle;
class SampleFrame;


class AudioDevice
{
public:
	AudioDevice( const ch_cnt_t _channels, AudioEngine* audioEngine );
	virtual ~AudioDevice();

	// if audio-driver supports ports, classes inheriting AudioBusHandle
	// (e.g. channel-tracks) can register themselves for making
	// audio-driver able to collect their individual output and provide
	// them at a specific port - currently only supported by JACK
	virtual void registerPort(AudioBusHandle* port);
	virtual void unregisterPort(AudioBusHandle* port);
	virtual void renamePort(AudioBusHandle* port);

	inline bool supportsCapture() const
	{
		return m_supportsCapture;
	}

	//! Estimated hardware + driver round-trip latency in frames (playback + capture buffers).
	virtual f_cnt_t estimatedRoundTripLatencyFrames() const;

	//! Actual negotiated hardware capture sample rate (defaults to playback sampleRate()).
	virtual sample_rate_t captureSampleRate() const { return sampleRate(); }

	//! Enumerate live audio capture devices/sources exposed by this backend.
	virtual QStringList availableCaptureDevices() const { return {}; }

	//! Active capture device/source identifier (empty string = system default).
	virtual QString currentCaptureDevice() const { return {}; }

	//! Hot-switch the active capture device/source without restarting the app.
	virtual bool setCaptureDevice(const QString& deviceName, QString* errorOut = nullptr);

	//! Lazily initialize and start audio capture if the backend defers opening the microphone until needed.
	virtual bool ensureCaptureReady() { return m_supportsCapture; }

	//! Total hardware/driver output channels opened on this device (2 = stereo Out 1-2, 4 = Out 1-2 + Out 3-4, etc.).
	ch_cnt_t outputChannels() const { return m_channels; }

	//! True if this backend supports dynamically registering named per-bus output ports (e.g., JACK / PipeWire).
	virtual bool supportsNamedBusPorts() const { return false; }

	//! Synchronize dynamic per-MixerChannel named output ports with the audio backend (main thread).
	virtual void syncMixerBusPorts() {}

	//! List of currently registered named bus output ports exposed to the OS audio server.
	virtual QStringList registeredBusPortNames() const { return {}; }

	inline sample_rate_t sampleRate() const
	{
		return m_sampleRate;
	}

	void startProcessing();

	void stopProcessing();

	bool isRunning() const { return m_running.test(std::memory_order_acquire); }

protected:
	//! @brief Converts an interleaved @ref sample_t audio buffer to an interleaved little-endian @ref int_sample_t
	//! buffer.
	//!
	//! @param[in] src The origin audio buffer
	//! @param[out] dst The destination audio buffer. As there is no @ref int_sample_t equivalent of @ref SampleFrame,
	//! this span must be exactly twice the length of @p src, as a @ref SampleFrame contains two @ref sample_t.
	void toInt16leInterleaved(std::span<const SampleFrame> src, std::span<int_sample_t> dst);

	//! @brief Converts a @ref sample_t audio buffer to a @ref int_sample_t buffer.
	//!
	//! @param[in] src The origin audio buffer
	//! @param[out] dst The destination audio buffer.
	void toInt16(std::span<const sample_t> src, std::span<int_sample_t> dst);

	ch_cnt_t channels() const { return m_channels; }

	AudioEngine* audioEngine() { return m_audioEngine; }

	void setSampleRate(const sample_rate_t _new_sr) { m_sampleRate = _new_sr; }
	void setChannels(const ch_cnt_t channels) { m_channels = channels; }

	static void stopProcessingThread( QThread * thread );
protected:
	bool m_supportsCapture;

private:
	virtual void startProcessingImpl() = 0;
	virtual void stopProcessingImpl() = 0;

	sample_rate_t m_sampleRate;
	ch_cnt_t m_channels;
	AudioEngine* m_audioEngine = nullptr;
	std::atomic_flag m_running = ATOMIC_FLAG_INIT;
};

} // namespace lmms

#endif // LMMS_AUDIO_DEVICE_H
