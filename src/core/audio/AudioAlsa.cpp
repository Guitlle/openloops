/*
 * AudioAlsa.cpp - device-class which implements ALSA-PCM-output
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


#include "AudioAlsa.h"

#ifdef LMMS_HAVE_ALSA

#include <algorithm>
#include <chrono>

#include <QMessageBox>
#include <QMetaObject>

#include "AudioEngine.h"
#include "ConfigManager.h"
#include "GuiApplication.h"
#include "LmmsCommonMacros.h"
#include "MainWindow.h"
#include "endian_handling.h"

namespace lmms
{

AudioAlsa::AudioAlsa( bool & _success_ful, AudioEngine*  _audioEngine ) :
	AudioDevice(std::clamp<ch_cnt_t>(
		ConfigManager::inst()->value("audioalsa", "channels").toInt(),
		DEFAULT_CHANNELS,
		DEFAULT_CHANNELS), _audioEngine),
	m_handle( nullptr ),
	m_hwParams( nullptr ),
	m_swParams(nullptr)
{
	_success_ful = false;

	snd_pcm_hw_params_malloc( &m_hwParams );
	snd_pcm_sw_params_malloc( &m_swParams );

	QStringList candidates;
	const QString configured = probeDevice();
	if (!configured.isEmpty() && configured != QLatin1String("null"))
	{
		candidates << configured;
	}
	for (const char* fallback : {"default", "pipewire", "pulse"})
	{
		const QString fb = QLatin1String(fallback);
		if (!candidates.contains(fb)) { candidates << fb; }
	}

	bool opened = false;
	for (const QString& dev : candidates)
	{
		int err = snd_pcm_open(&m_handle, dev.toLatin1().constData(), SND_PCM_STREAM_PLAYBACK, 0);
		if (err < 0)
		{
			printf("Playback open error (%s): %s\n", dev.toUtf8().constData(), snd_strerror(err));
			m_handle = nullptr;
			continue;
		}
		if (int hwErr = setHWParams(channels(), SND_PCM_ACCESS_RW_INTERLEAVED); hwErr < 0)
		{
			printf("Setting of hwparams failed (%s): %s\n", dev.toUtf8().constData(), snd_strerror(hwErr));
			snd_pcm_close(m_handle);
			m_handle = nullptr;
			continue;
		}
		if (int swErr = setSWParams(); swErr < 0)
		{
			printf("Setting of swparams failed (%s): %s\n", dev.toUtf8().constData(), snd_strerror(swErr));
			snd_pcm_close(m_handle);
			m_handle = nullptr;
			continue;
		}
		printf("[AudioAlsa] opened playback device '%s' (rate=%u, period=%lu, buf=%lu)\n",
			dev.toUtf8().constData(),
			static_cast<unsigned int>(sampleRate()),
			static_cast<unsigned long>(m_periodSize),
			static_cast<unsigned long>(m_bufferSize));
		opened = true;
		break;
	}

	if (!opened)
	{
		return;
	}

	// set FD_CLOEXEC flag for all file descriptors so forked processes
	// do not inherit them
	const int count = snd_pcm_poll_descriptors_count( m_handle );
	if (count > 0)
	{
		auto ufds = std::vector<pollfd>(static_cast<size_t>(count));
		if (snd_pcm_poll_descriptors( m_handle, ufds.data(), count ) > 0)
		{
			for (int i = 0; i < count; ++i)
			{
				const int fd = ufds[static_cast<size_t>(i)].fd;
				const int oldflags = fcntl( fd, F_GETFD, 0 );
				if (oldflags < 0) { continue; }
				fcntl( fd, F_SETFD, oldflags | FD_CLOEXEC );
			}
		}
	}
	m_currentInputDevice = ConfigManager::inst()->value("audioalsa", "inputdevice");
	_success_ful = true;
}




AudioAlsa::~AudioAlsa()
{
	closeCaptureDevice();

	if( m_handle != nullptr )
	{
		snd_pcm_close( m_handle );
	}

	if( m_hwParams != nullptr )
	{
		snd_pcm_hw_params_free( m_hwParams );
	}

	if( m_swParams != nullptr )
	{
		snd_pcm_sw_params_free( m_swParams );
	}
}

QStringList AudioAlsa::availableCaptureDevices() const
{
	QStringList preferred;
	QStringList others;
	char** hints = nullptr;
	if (snd_device_name_hint(-1, "pcm", (void***)&hints) != 0 || !hints)
	{
		return {QStringLiteral("default")};
	}

	for (char** n = hints; *n != nullptr; ++n)
	{
		char* name = snd_device_name_get_hint(*n, "NAME");
		char* ioid = snd_device_name_get_hint(*n, "IOID");
		if (name)
		{
			const QString devName = QString::fromUtf8(name);
			const bool isOutputOnly = (ioid != nullptr && QString::fromUtf8(ioid) == QLatin1String("Output"));
			if (!isOutputOnly && devName != QLatin1String("null")
				&& !devName.startsWith(QLatin1String("hdmi:"))
				&& !devName.startsWith(QLatin1String("surround")))
			{
				if (devName == QLatin1String("pipewire")
					|| devName == QLatin1String("default")
					|| devName == QLatin1String("pulse"))
				{
					if (!preferred.contains(devName)) { preferred.append(devName); }
				}
				else if (!others.contains(devName))
				{
					others.append(devName);
				}
			}
		}
		free(name);
		free(ioid);
	}
	snd_device_name_free_hint((void**)hints);

	preferred.append(others);
	return preferred;
}

QString AudioAlsa::currentCaptureDevice() const
{
	return m_currentInputDevice;
}

bool AudioAlsa::setCaptureDevice(const QString& deviceName, QString* errorOut)
{
	std::lock_guard<std::mutex> lock(m_captureMutex);
	ConfigManager::inst()->setValue("audioalsa", "inputdevice", deviceName);
	if (!openCaptureDevice(deviceName, errorOut))
	{
		return false;
	}
	if (AudioDevice::isRunning())
	{
		startCaptureThread();
	}
	return true;
}

bool AudioAlsa::ensureCaptureReady()
{
	std::lock_guard<std::mutex> lock(m_captureMutex);
	if (m_captureHandle != nullptr)
	{
		if (AudioDevice::isRunning())
		{
			startCaptureThread();
		}
		return true;
	}

	const QString savedInput = ConfigManager::inst()->value("audioalsa", "inputdevice");
	bool ok = openCaptureDevice(savedInput, nullptr);
	if (!ok && !savedInput.isEmpty())
	{
		ok = openCaptureDevice(QString(), nullptr);
	}
	if (ok && AudioDevice::isRunning())
	{
		startCaptureThread();
	}
	return ok;
}

bool AudioAlsa::openCaptureDevice(const QString& deviceName, QString* errorOut)
{
	closeCaptureDevice();

	const QString targetName = deviceName.isEmpty() ? QStringLiteral("default") : deviceName;
	const QByteArray encoded = targetName.toUtf8();
	snd_pcm_t* cap = nullptr;
	int err = snd_pcm_open(&cap, encoded.constData(), SND_PCM_STREAM_CAPTURE, SND_PCM_NONBLOCK);
	if (err < 0)
	{
		if (errorOut) { *errorOut = QString::fromUtf8(snd_strerror(err)); }
		return false;
	}

	snd_pcm_hw_params_t* hw = nullptr;
	snd_pcm_hw_params_malloc(&hw);
	auto fail = [&](int code) {
		if (hw) { snd_pcm_hw_params_free(hw); }
		if (cap) { snd_pcm_close(cap); }
		if (errorOut) { *errorOut = QString::fromUtf8(snd_strerror(code)); }
		return false;
	};

	if ((err = snd_pcm_hw_params_any(cap, hw)) < 0) { return fail(err); }
	if ((err = snd_pcm_hw_params_set_access(cap, hw, SND_PCM_ACCESS_RW_INTERLEAVED)) < 0) { return fail(err); }

	bool isFloat = true;
	if (snd_pcm_hw_params_set_format(cap, hw, SND_PCM_FORMAT_FLOAT) < 0)
	{
		isFloat = false;
		if ((err = snd_pcm_hw_params_set_format(cap, hw, SND_PCM_FORMAT_S16_LE)) < 0)
		{
			return fail(err);
		}
	}

	unsigned int capCh = 2;
	if (snd_pcm_hw_params_set_channels(cap, hw, capCh) < 0)
	{
		capCh = 1;
		if ((err = snd_pcm_hw_params_set_channels(cap, hw, capCh)) < 0)
		{
			return fail(err);
		}
	}

	unsigned int rate = static_cast<unsigned int>(sampleRate());
	if ((err = snd_pcm_hw_params_set_rate_near(cap, hw, &rate, nullptr)) < 0) { return fail(err); }
	m_captureSampleRate.store(static_cast<sample_rate_t>(rate), std::memory_order_relaxed);

	snd_pcm_uframes_t period = static_cast<snd_pcm_uframes_t>(audioEngine()->framesPerPeriod());
	snd_pcm_hw_params_set_period_size_near(cap, hw, &period, nullptr);
	snd_pcm_uframes_t bufSize = period * 4;
	snd_pcm_hw_params_set_buffer_size_near(cap, hw, &bufSize);

	if ((err = snd_pcm_hw_params(cap, hw)) < 0) { return fail(err); }
	snd_pcm_hw_params_free(hw);

	if ((err = snd_pcm_prepare(cap)) < 0)
	{
		snd_pcm_close(cap);
		if (errorOut) { *errorOut = QString::fromUtf8(snd_strerror(err)); }
		return false;
	}

	m_captureHandle = cap;
	m_captureChannels = capCh;
	m_captureIsFloat = isFloat;
	m_capturePeriodSize = std::max<snd_pcm_uframes_t>(32, period);
	m_currentInputDevice = deviceName;
	m_supportsCapture = true;
	return true;
}

void AudioAlsa::startCaptureThread()
{
	if (!m_captureHandle || m_captureRunning.load(std::memory_order_acquire))
	{
		return;
	}
	if (m_captureThread.joinable())
	{
		m_captureThread.join();
	}
	snd_pcm_prepare(m_captureHandle);
	snd_pcm_start(m_captureHandle);
	m_captureRunning.store(true, std::memory_order_release);
	m_captureThread = std::thread(&AudioAlsa::captureThreadLoop, this);
}

void AudioAlsa::stopCaptureThread()
{
	m_captureRunning.store(false, std::memory_order_release);
	if (m_captureThread.joinable())
	{
		m_captureThread.join();
	}
}

void AudioAlsa::closeCaptureDevice()
{
	stopCaptureThread();
	if (m_captureHandle)
	{
		snd_pcm_close(m_captureHandle);
		m_captureHandle = nullptr;
	}
	m_supportsCapture = false;
}

void AudioAlsa::captureThreadLoop()
{
	const snd_pcm_uframes_t period = m_capturePeriodSize;
	const unsigned int ch = m_captureChannels;
	std::vector<float> floatBuf(m_captureIsFloat ? period * ch : 0);
	std::vector<int16_t> s16Buf(m_captureIsFloat ? 0 : period * ch);
	std::vector<SampleFrame> frameBuf(period);
	int consecutiveErrors = 0;

	while (m_captureRunning.load(std::memory_order_acquire))
	{
		const int waitRc = snd_pcm_wait(m_captureHandle, 40);
		if (!m_captureRunning.load(std::memory_order_acquire)) { break; }
		if (waitRc == 0) { continue; }
		if (waitRc < 0)
		{
			if (waitRc == -EPIPE)
			{
				snd_pcm_prepare(m_captureHandle);
				snd_pcm_start(m_captureHandle);
				continue;
			}
			if (waitRc == -EINTR) { continue; }
			if (++consecutiveErrors >= 10) { break; }
			std::this_thread::sleep_for(std::chrono::milliseconds(20));
			continue;
		}

		snd_pcm_sframes_t readFrames = m_captureIsFloat
			? snd_pcm_readi(m_captureHandle, floatBuf.data(), period)
			: snd_pcm_readi(m_captureHandle, s16Buf.data(), period);

		if (readFrames == -EAGAIN || readFrames == -EINTR) { continue; }
		if (readFrames == -EPIPE)
		{
			snd_pcm_prepare(m_captureHandle);
			snd_pcm_start(m_captureHandle);
			continue;
		}
#ifdef ESTRPIPE
		if (readFrames == -ESTRPIPE)
		{
			while (m_captureRunning.load(std::memory_order_acquire)
				&& snd_pcm_resume(m_captureHandle) == -EAGAIN)
			{
				std::this_thread::sleep_for(std::chrono::milliseconds(10));
			}
			snd_pcm_prepare(m_captureHandle);
			snd_pcm_start(m_captureHandle);
			continue;
		}
#endif
		if (readFrames <= 0)
		{
			if (readFrames < 0)
			{
				if (snd_pcm_recover(m_captureHandle, static_cast<int>(readFrames), 1) == 0)
				{
					snd_pcm_start(m_captureHandle);
					continue;
				}
				if (++consecutiveErrors >= 10) { break; }
				std::this_thread::sleep_for(std::chrono::milliseconds(20));
			}
			continue;
		}
		consecutiveErrors = 0;

		const auto n = static_cast<size_t>(std::min<snd_pcm_sframes_t>(readFrames, static_cast<snd_pcm_sframes_t>(period)));
		if (m_captureIsFloat)
		{
			if (ch >= 2)
			{
				for (size_t i = 0; i < n; ++i)
				{
					frameBuf[i][0] = floatBuf[i * ch];
					frameBuf[i][1] = floatBuf[i * ch + 1];
				}
			}
			else
			{
				for (size_t i = 0; i < n; ++i)
				{
					frameBuf[i][0] = floatBuf[i];
					frameBuf[i][1] = floatBuf[i];
				}
			}
		}
		else
		{
			constexpr float kInvS16 = 1.0f / 32768.0f;
			if (ch >= 2)
			{
				for (size_t i = 0; i < n; ++i)
				{
					frameBuf[i][0] = static_cast<float>(s16Buf[i * ch]) * kInvS16;
					frameBuf[i][1] = static_cast<float>(s16Buf[i * ch + 1]) * kInvS16;
				}
			}
			else
			{
				for (size_t i = 0; i < n; ++i)
				{
					const float s = static_cast<float>(s16Buf[i]) * kInvS16;
					frameBuf[i][0] = s;
					frameBuf[i][1] = s;
				}
			}
		}

		audioEngine()->pushInputFrames(frameBuf.data(), static_cast<f_cnt_t>(n));
	}
}




QString AudioAlsa::probeDevice()
{
	QString dev = ConfigManager::inst()->value( "audioalsa", "device" );
	if( dev.isEmpty() || dev == QLatin1String("null") )
	{
		if (const char* envDev = getenv("AUDIODEV");
			envDev != nullptr && envDev[0] != '\0' && QLatin1String(envDev) != QLatin1String("null"))
		{
			return QString::fromLocal8Bit(envDev);
		}
		return QStringLiteral("default");
	}
	return dev;
}




AudioAlsa::DeviceInfoCollection AudioAlsa::getAvailableDevices()
{
	DeviceInfoCollection preferred;
	DeviceInfoCollection others;

	char** hints = nullptr;

	/* Enumerate sound devices */
	int err = snd_device_name_hint(-1, "pcm", (void***)&hints);
	if (err != 0 || !hints)
	{
		return preferred;
	}

	char** n = hints;
	while (*n != nullptr)
	{
		char *name = snd_device_name_get_hint(*n, "NAME");
		char *description = snd_device_name_get_hint(*n, "DESC");
		char *ioid = snd_device_name_get_hint(*n, "IOID");

		if (name != nullptr && description != nullptr)
		{
			const QString devName = QString::fromUtf8(name);
			const bool isInputOnly = (ioid != nullptr && QString::fromUtf8(ioid) == QLatin1String("Input"));
			if (!isInputOnly && devName != QLatin1String("null"))
			{
				DeviceInfo info(devName, QString::fromUtf8(description));
				if (devName == QLatin1String("default")
					|| devName == QLatin1String("pipewire")
					|| devName == QLatin1String("pulse"))
				{
					preferred.push_back(std::move(info));
				}
				else
				{
					others.push_back(std::move(info));
				}
			}
		}

		free(name);
		free(description);
		free(ioid);

		n++;
	}

	//Free the hint buffer
	snd_device_name_free_hint((void**)hints);

	preferred.insert(preferred.end(),
		std::make_move_iterator(others.begin()),
		std::make_move_iterator(others.end()));
	return preferred;
}




int AudioAlsa::handleError( int _err )
{
	if( _err == -EPIPE )
	{
		// under-run
		_err = snd_pcm_prepare( m_handle );
		if( _err < 0 )
			printf( "Can't recover from underrun, prepare "
					"failed: %s\n", snd_strerror( _err ) );
		return _err;
	}
#ifdef ESTRPIPE
	else if( _err == -ESTRPIPE )
	{
		while( AudioDevice::isRunning() && ( _err = snd_pcm_resume( m_handle ) ) == -EAGAIN )
		{
			std::this_thread::sleep_for(std::chrono::milliseconds(50));
		}

		if( _err < 0 )
		{
			_err = snd_pcm_prepare( m_handle );
			if( _err < 0 )
				printf( "Can't recover from suspend, prepare "
					"failed: %s\n", snd_strerror( _err ) );
		}
		return _err;
	}
#endif
	return snd_pcm_recover(m_handle, _err, 1);
}




void AudioAlsa::startProcessingImpl()
{
	start(QThread::HighPriority);
	std::lock_guard<std::mutex> lock(m_captureMutex);
	startCaptureThread();
}




void AudioAlsa::stopProcessingImpl()
{
	{
		std::lock_guard<std::mutex> lock(m_captureMutex);
		stopCaptureThread();
	}
	stopProcessingThread( this );
}

bool AudioAlsa::reopenPlaybackDevice()
{
	if (m_handle != nullptr)
	{
		snd_pcm_close(m_handle);
		m_handle = nullptr;
	}

	QStringList candidates;
	const QString configured = probeDevice();
	if (!configured.isEmpty() && configured != QLatin1String("null"))
	{
		candidates << configured;
	}
	for (const char* fallback : {"default", "pipewire", "pulse"})
	{
		const QString fb = QLatin1String(fallback);
		if (!candidates.contains(fb)) { candidates << fb; }
	}

	for (const QString& dev : candidates)
	{
		snd_pcm_t* h = nullptr;
		if (snd_pcm_open(&h, dev.toLatin1().constData(), SND_PCM_STREAM_PLAYBACK, 0) < 0 || !h)
		{
			continue;
		}
		m_handle = h;
		if (setHWParams(channels(), SND_PCM_ACCESS_RW_INTERLEAVED) == 0 && setSWParams() == 0)
		{
			qWarning("AudioAlsa: reopened playback device '%s'", dev.toUtf8().constData());
			return true;
		}
		snd_pcm_close(m_handle);
		m_handle = nullptr;
	}
	return false;
}

void AudioAlsa::run() noexcept LMMS_NONBLOCKING
{
	const auto framesPerAudioBuffer = audioEngine()->framesPerAudioBuffer();
	const auto ch = channels();
	auto buf = std::vector<float>(framesPerAudioBuffer * ch);
	auto s16Buf = std::vector<int16_t>(framesPerAudioBuffer * ch);
	const auto periodUs = std::max<int64_t>(1000,
		static_cast<int64_t>(framesPerAudioBuffer) * 1000000LL
		/ std::max<int64_t>(1, static_cast<int64_t>(sampleRate())));
	int consecutiveErrors = 0;
	int fastPeriods = 0;
	int reopenAttempts = 0;
	bool notifiedUser = false;

	auto notifyAudioGlitchOnce = [&]() {
		if (notifiedUser) { return; }
		notifiedUser = true;
		if (auto* gui = gui::getGUI(); gui && gui->mainWindow())
		{
			auto* mw = gui->mainWindow();
			QMetaObject::invokeMethod(mw, [mw]() {
				QMessageBox::warning(
					mw,
					QObject::tr("Audio Output Not Responding"),
					QObject::tr("The ALSA audio output device stopped responding or is set to a null sink.\n\n"
								"Playback has been paced to real time to prevent tempo/recording glitches. "
								"Check Edit -> Settings -> Audio Settings and select an active output device."));
			}, Qt::QueuedConnection);
		}
	};

	while (AudioDevice::isRunning())
	{
		const auto t0 = std::chrono::steady_clock::now();
		audioEngine()->renderNextBuffer({buf.data(), ch, framesPerAudioBuffer});

		if (!m_playbackIsFloat)
		{
			const size_t totalSamples = static_cast<size_t>(framesPerAudioBuffer) * ch;
			for (size_t i = 0; i < totalSamples; ++i)
			{
				const float clamped = std::clamp(buf[i], -1.0f, 1.0f);
				s16Buf[i] = static_cast<int16_t>(clamped * 32767.0f);
			}
		}

		snd_pcm_uframes_t writtenTotal = 0;
		bool writeFailed = (m_handle == nullptr);
		while (!writeFailed && writtenTotal < framesPerAudioBuffer && AudioDevice::isRunning())
		{
			const snd_pcm_uframes_t remaining = framesPerAudioBuffer - writtenTotal;
			const snd_pcm_sframes_t framesWritten = m_playbackIsFloat
				? snd_pcm_writei(m_handle, buf.data() + writtenTotal * ch, remaining)
				: snd_pcm_writei(m_handle, s16Buf.data() + writtenTotal * ch, remaining);

			if (framesWritten == -EINTR)
			{
				continue;
			}
			if (framesWritten < 0)
			{
				if (handleError(static_cast<int>(framesWritten)) < 0)
				{
					writeFailed = true;
					break;
				}
				// Recovered from xrun/suspend; retry writing remaining frames once
				if (++consecutiveErrors > 4)
				{
					writeFailed = true;
					break;
				}
				continue;
			}
			if (framesWritten == 0)
			{
				writeFailed = true;
				break;
			}
			writtenTotal += static_cast<snd_pcm_uframes_t>(framesWritten);
			consecutiveErrors = 0;
		}

		const auto elapsedUs = std::chrono::duration_cast<std::chrono::microseconds>(
			std::chrono::steady_clock::now() - t0).count();

		if (!writeFailed)
		{
			if (elapsedUs < periodUs / 4)
			{
				++fastPeriods;
			}
			else
			{
				fastPeriods = 0;
				reopenAttempts = 0;
				notifiedUser = false;
			}
		}

		// Guard against both ALSA write errors AND unpaced/null/disconnected sinks that
		// accept writes faster than real time without blocking.
		const bool unpacedSink = (fastPeriods > 12);
		if (writeFailed || unpacedSink)
		{
			if (elapsedUs < periodUs)
			{
				std::this_thread::sleep_for(std::chrono::microseconds(periodUs - elapsedUs));
			}

			const int badCount = writeFailed ? ++consecutiveErrors : fastPeriods;
			if ((badCount % 40) == 0 && m_handle)
			{
				snd_pcm_prepare(m_handle);
			}
			if ((badCount % 160) == 0)
			{
				if (reopenAttempts < 3)
				{
					++reopenAttempts;
					if (reopenPlaybackDevice())
					{
						fastPeriods = 0;
						consecutiveErrors = 0;
					}
					else if (reopenAttempts >= 3)
					{
						notifyAudioGlitchOnce();
					}
				}
				else
				{
					notifyAudioGlitchOnce();
				}
			}
		}
	}
}




int AudioAlsa::setHWParams( const ch_cnt_t _channels, snd_pcm_access_t _access )
{
	// choose all parameters
	if (int err = snd_pcm_hw_params_any(m_handle, m_hwParams); err < 0)
	{
		printf( "Broken configuration for playback: no configurations "
				"available: %s\n", snd_strerror( err ) );
		return err;
	}

	// set the interleaved read/write format
	if (int err = snd_pcm_hw_params_set_access(m_handle, m_hwParams, _access); err < 0)
	{
		printf( "Access type not available for playback: %s\n",
							snd_strerror( err ) );
		return err;
	}

	// set the sample format (prefer 32-bit float, fall back to S16_LE for hardware/dmix devices)
	m_playbackIsFloat = true;
	if (int err = snd_pcm_hw_params_set_format(m_handle, m_hwParams, SND_PCM_FORMAT_FLOAT); err < 0)
	{
		m_playbackIsFloat = false;
		if (int err16 = snd_pcm_hw_params_set_format(m_handle, m_hwParams, SND_PCM_FORMAT_S16_LE); err16 < 0)
		{
			printf("Failed to set PCM format (float: %s, s16: %s)\n", snd_strerror(err), snd_strerror(err16));
			return err16;
		}
	}

	// set the count of channels
	if (int err = snd_pcm_hw_params_set_channels(m_handle, m_hwParams, _channels); err < 0)
	{
		printf( "Channel count (%i) not available for playbacks: %s\n"
				"(Does your soundcard not support surround?)\n",
					_channels, snd_strerror( err ) );
		return err;
	}

	// set the sample rate (use nearest supported rate so 48 kHz-only / PipeWire devices work cleanly)
	unsigned int actualRate = static_cast<unsigned int>(sampleRate());
	if (int err = snd_pcm_hw_params_set_rate_near(m_handle, m_hwParams, &actualRate, nullptr); err < 0)
	{
		actualRate = static_cast<unsigned int>(audioEngine()->baseSampleRate());
		if (int err2 = snd_pcm_hw_params_set_rate_near(m_handle, m_hwParams, &actualRate, nullptr); err2 < 0)
		{
			printf( "Could not set sample rate: %s\n",
							snd_strerror( err2 ) );
			return err2;
		}
	}
	if (actualRate > 0 && static_cast<sample_rate_t>(actualRate) != sampleRate())
	{
		setSampleRate(static_cast<sample_rate_t>(actualRate));
	}

	m_periodSize = audioEngine()->framesPerPeriod();
	m_bufferSize = m_periodSize * 8;
	int dir = 0;
	if (int err = snd_pcm_hw_params_set_period_size_near(m_handle, m_hwParams, &m_periodSize, &dir); err < 0)
	{
		printf( "Unable to set period size %lu for playback: %s\n",
					m_periodSize, snd_strerror( err ) );
		return err;
	}
	dir = 0;
	if (int err = snd_pcm_hw_params_get_period_size(m_hwParams, &m_periodSize, &dir); err < 0)
	{
		printf( "Unable to get period size for playback: %s\n",
							snd_strerror( err ) );
	}

	dir = 0;
	if (int err = snd_pcm_hw_params_set_buffer_size_near(m_handle, m_hwParams, &m_bufferSize); err < 0)
	{
		printf( "Unable to set buffer size %lu for playback: %s\n",
					m_bufferSize, snd_strerror( err ) );
		return ( err );
	}

	if (int err = snd_pcm_hw_params_get_buffer_size(m_hwParams, &m_bufferSize); err < 0 || 2 * m_periodSize > m_bufferSize)
	{
		printf( "buffer to small, could not use\n" );
		return ( err < 0 ) ? err : -EINVAL;
	}


	// write the parameters to device
	if (int err = snd_pcm_hw_params(m_handle, m_hwParams); err < 0)
	{
		printf( "Unable to set hw params for playback: %s\n",
							snd_strerror( err ) );
		return ( err );
	}

	return ( 0 );	// all ok
}




int AudioAlsa::setSWParams()
{
	// get the current swparams
	if (int err = snd_pcm_sw_params_current(m_handle, m_swParams); err < 0)
	{
		printf( "Unable to determine current swparams for playback: %s"
						"\n", snd_strerror( err ) );
		return err;
	}

	// start the transfer when a period is full
	if (int err = snd_pcm_sw_params_set_start_threshold(m_handle, m_swParams, m_periodSize); err < 0)
	{
		printf( "Unable to set start threshold mode for playback: %s\n",
							snd_strerror( err ) );
		return err;
	}

	// allow the transfer when at least m_periodSize samples can be
	// processed
	if (int err = snd_pcm_sw_params_set_avail_min(m_handle, m_swParams, m_periodSize); err < 0)
	{
		printf( "Unable to set avail min for playback: %s\n",
							snd_strerror( err ) );
		return err;
	}

	// align all transfers to 1 sample
	
#if SND_LIB_VERSION < ((1<<16)|(0)|16)
	if( ( err = snd_pcm_sw_params_set_xfer_align( m_handle,
							m_swParams, 1 ) ) < 0 )
	{
		printf( "Unable to set transfer align for playback: %s\n",
							snd_strerror( err ) );
		return err;
	}
#endif

	// write the parameters to the playback device
	if (int err = snd_pcm_sw_params(m_handle, m_swParams); err < 0)
	{
		printf( "Unable to set sw params for playback: %s\n",
							snd_strerror( err ) );
		return err;
	}

	return 0;	// all ok
}

} // namespace lmms

#endif // LMMS_HAVE_ALSA
