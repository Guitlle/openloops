/*
 * AudioAlsa.h - device-class that implements ALSA-PCM-output
 *
 * Copyright (c) 2004-2009 Tobias Doerffel <tobydox/at/users.sourceforge.net>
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

#ifndef LMMS_AUDIO_ALSA_H
#define LMMS_AUDIO_ALSA_H

#include "lmmsconfig.h"

#ifdef LMMS_HAVE_ALSA

// older ALSA-versions might require this
#define ALSA_PCM_NEW_HW_PARAMS_API

#include <alsa/asoundlib.h>
#include <atomic>
#include <mutex>
#include <thread>
#include <QThread>

#include "AudioDevice.h"

namespace lmms
{

class AudioAlsa : public QThread, public AudioDevice
{
	Q_OBJECT
public:
	/**
	 * @brief Contains the relevant information about available ALSA devices
	 */
	class DeviceInfo
	{
	public:
		DeviceInfo(QString const & deviceName, QString const & deviceDescription) :
			m_deviceName(deviceName),
			m_deviceDescription(deviceDescription)
		{}
		~DeviceInfo() = default;

		QString const & getDeviceName() const { return m_deviceName; }
		QString const & getDeviceDescription() const { return m_deviceDescription; }

	private:
		QString m_deviceName;
		QString m_deviceDescription;

	};

	using DeviceInfoCollection = std::vector<DeviceInfo>;

public:
	AudioAlsa( bool & _success_ful, AudioEngine* audioEngine );
	~AudioAlsa() override;

	inline static QString name()
	{
		return QT_TRANSLATE_NOOP( "AudioDeviceSetupWidget",
			"ALSA (Advanced Linux Sound Architecture)" );
	}

	QStringList availableCaptureDevices() const override;
	QString currentCaptureDevice() const override;
	bool setCaptureDevice(const QString& deviceName, QString* errorOut = nullptr) override;
	bool ensureCaptureReady() override;
	f_cnt_t estimatedRoundTripLatencyFrames() const override
	{
		return static_cast<f_cnt_t>(m_bufferSize + m_capturePeriodSize * 2)
			+ AudioDevice::estimatedRoundTripLatencyFrames();
	}

	sample_rate_t captureSampleRate() const override
	{
		const sample_rate_t r = m_captureSampleRate.load(std::memory_order_relaxed);
		return r > 0 ? r : sampleRate();
	}

	static QString probeDevice();

	//! @brief Creates a list of all available devices.
	//!
	//! Uses the hints API of ALSA to collect all devices. This also includes plug devices. The reason to collect these
	//! and not the raw hardware devices (e.g. hw:0,0) is that hardware devices often have a very limited number of
	//! supported formats, etc. Plugs on the other hand are software components that map all types of formats and inputs
	//! to the hardware and therefore they are much more flexible and more what we want.
	//!
	//! @see Further helpful info at [http://jan.newmarch.name/LinuxSound/Sampled/Alsa](https://web.archive.org/web/20211204221331/http://jan.newmarch.name/LinuxSound/Sampled/Alsa/).
	//! @return A collection of devices found on the system.
	static DeviceInfoCollection getAvailableDevices();

private:
	void startProcessingImpl() override;
	void stopProcessingImpl() override;
	void run() noexcept override;

	int setHWParams( const ch_cnt_t _channels, snd_pcm_access_t _access );
	int setSWParams();
	bool reopenPlaybackDevice();
	int handleError( int _err );

	bool openCaptureDevice(const QString& deviceName, QString* errorOut);
	void startCaptureThread();
	void stopCaptureThread();
	void closeCaptureDevice();
	void captureThreadLoop();

	snd_pcm_t * m_handle;

	snd_pcm_uframes_t m_bufferSize;
	snd_pcm_uframes_t m_periodSize;
	bool m_playbackIsFloat = true;

	snd_pcm_hw_params_t * m_hwParams;
	snd_pcm_sw_params_t * m_swParams;

	std::mutex m_captureMutex;
	snd_pcm_t* m_captureHandle = nullptr;
	unsigned int m_captureChannels = 2;
	bool m_captureIsFloat = true;
	snd_pcm_uframes_t m_capturePeriodSize = 256;
	std::atomic<sample_rate_t> m_captureSampleRate{0};
	QString m_currentInputDevice;
	std::atomic<bool> m_captureRunning{false};
	std::thread m_captureThread;
} ;

} // namespace lmms

#endif // LMMS_HAVE_ALSA

#endif // LMMS_AUDIO_ALSA_H
