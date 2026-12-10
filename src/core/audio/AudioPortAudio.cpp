/*
 * AudioPortAudio.cpp - device-class that performs PCM-output via PortAudio
 *
 * Copyright (c) 2008 Csaba Hruska <csaba.hruska/at/gmail.com>
 * Copyright (c) 2010 Tobias Doerffel <tobydox/at/users.sourceforge.net>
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

#include <iostream>

#include "lmmsconfig.h"

#ifdef LMMS_HAVE_PORTAUDIO

#include "AudioEngine.h"
#include "AudioPortAudio.h"
#include "ConfigManager.h"
#include "LcdSpinBox.h"

namespace {
enum class Direction
{
	Input,
	Output
};

constexpr auto tag()
{
	return "audioportaudio";
}

constexpr auto backendAttribute()
{
	return "backend";
}

constexpr auto deviceNameAttribute(Direction direction)
{
	switch (direction)
	{
	case Direction::Input:
		return "inputdevice";
	case Direction::Output:
		return "outputdevice";
	}

	return "";
}

constexpr auto channelsAttribute(Direction direction)
{
	switch (direction)
	{
	case Direction::Input:
		return "inputchannels";
	case Direction::Output:
		return "outputchannels";
	}

	return "";
}

int maxChannels(const PaDeviceInfo* info, Direction direction)
{
	switch (direction)
	{
	case Direction::Input:
		return info->maxInputChannels;
	case Direction::Output:
		return info->maxOutputChannels;
	}

	return 0;
}

} // namespace

namespace lmms {
AudioPortAudio::AudioPortAudio(bool& successful, AudioEngine* engine)
	: AudioDevice(DEFAULT_CHANNELS, engine)
{
	const auto numDevices = Pa_GetDeviceCount();
	if (numDevices < 0)
	{
		std::cerr << "Pa_GetDeviceCount() failed: " << Pa_GetErrorText(numDevices) << '\n';
		successful = false;
		return;
	}

	const auto backend = ConfigManager::inst()->value(tag(), backendAttribute());
	
	const auto inputDeviceName = ConfigManager::inst()->value(tag(), deviceNameAttribute(Direction::Input));
	int inputDeviceChannels = ConfigManager::inst()->value(tag(), channelsAttribute(Direction::Input)).toInt();

	const auto outputDeviceName = ConfigManager::inst()->value(tag(), deviceNameAttribute(Direction::Output));
	int outputDeviceChannels = ConfigManager::inst()->value(tag(), channelsAttribute(Direction::Output)).toInt();

	auto inputDeviceIndex = paNoDevice;
	auto outputDeviceIndex = paNoDevice;

	for (auto i = 0; i < numDevices && (inputDeviceIndex == paNoDevice || outputDeviceIndex == paNoDevice); ++i)
	{
		const auto deviceInfo = Pa_GetDeviceInfo(i);
		if (!deviceInfo) { continue; }
		const auto hostApiInfo = Pa_GetHostApiInfo(deviceInfo->hostApi);
		if (!hostApiInfo) { continue; }
		if (deviceInfo->name == inputDeviceName && hostApiInfo->name == backend) { inputDeviceIndex = i; }
		if (deviceInfo->name == outputDeviceName && hostApiInfo->name == backend) { outputDeviceIndex = i; }
	}

	if (outputDeviceIndex == paNoDevice)
	{
		outputDeviceIndex = Pa_GetDefaultOutputDevice();
	}
	const PaDeviceInfo* outInfo = (outputDeviceIndex != paNoDevice) ? Pa_GetDeviceInfo(outputDeviceIndex) : nullptr;
	if (!outInfo || outInfo->maxOutputChannels <= 0)
	{
		successful = false;
		return;
	}
	if (outputDeviceChannels <= 0 || outputDeviceChannels > outInfo->maxOutputChannels)
	{
		outputDeviceChannels = std::min<int>(DEFAULT_CHANNELS, outInfo->maxOutputChannels);
	}

	if (inputDeviceIndex == paNoDevice && inputDeviceName.isEmpty())
	{
		inputDeviceIndex = Pa_GetDefaultInputDevice();
	}
	const PaDeviceInfo* inInfo = (inputDeviceIndex != paNoDevice) ? Pa_GetDeviceInfo(inputDeviceIndex) : nullptr;
	if (!inInfo || inInfo->maxInputChannels <= 0)
	{
		inputDeviceIndex = paNoDevice;
		inInfo = nullptr;
	}
	else if (inputDeviceChannels <= 0 || inputDeviceChannels > inInfo->maxInputChannels)
	{
		inputDeviceChannels = std::min<int>(DEFAULT_CHANNELS, inInfo->maxInputChannels);
	}

	const auto sampleRate = engine->baseSampleRate();
	const auto framesPerBuffer = engine->framesPerPeriod();
	const auto inputLatency = inInfo ? inInfo->defaultLowInputLatency : 0.;
	const auto outputLatency = outInfo->defaultLowOutputLatency;

	const auto inputParameters = PaStreamParameters {
		.device = inputDeviceIndex,
		.channelCount = inputDeviceChannels,
		.sampleFormat = paFloat32,
		.suggestedLatency = inputLatency,
		.hostApiSpecificStreamInfo = nullptr
	};
	
	const auto outputParameters = PaStreamParameters {
		.device = outputDeviceIndex,
		.channelCount = outputDeviceChannels,
		.sampleFormat = paFloat32,
		.suggestedLatency = outputLatency,
		.hostApiSpecificStreamInfo = nullptr
	};

	const PaStreamParameters* inputParametersPtr = inputDeviceIndex == paNoDevice ? nullptr : &inputParameters;
	auto err = Pa_IsFormatSupported(inputParametersPtr, &outputParameters, sampleRate);

	// Gracefully fall back to output-only if duplex format isn't supported by the host API
	if (err != paFormatIsSupported && inputParametersPtr != nullptr)
	{
		inputParametersPtr = nullptr;
		inputDeviceChannels = 0;
		err = Pa_IsFormatSupported(nullptr, &outputParameters, sampleRate);
	}

	if (err != paFormatIsSupported)
	{
		std::cerr << "Pa_IsFormatSupported() failed: " << Pa_GetErrorText(err) << '\n';
		successful = false;
		return;
	}

	m_inputChannels = inputParametersPtr ? inputDeviceChannels : 0;
	m_supportsCapture = (m_inputChannels > 0);
	m_outputDeviceIndex = outputDeviceIndex;
	m_outputChannels = outputDeviceChannels;
	m_currentInputDevice = (inputParametersPtr && !inputDeviceName.isEmpty()) ? inputDeviceName : QString();
	m_inputScratch.resize(std::max<size_t>(MAXIMUM_BUFFER_SIZE, framesPerBuffer * 4));

	err = Pa_OpenStream(&m_paStream, inputParametersPtr, &outputParameters, sampleRate, framesPerBuffer, paNoFlag,
		&AudioPortAudio::processCallback, this);
	if (err != paNoError && inputParametersPtr != nullptr)
	{
		// Many Linux ALSA/PortAudio devices pass Pa_IsFormatSupported but fail duplex Pa_OpenStream;
		// fall back cleanly to output-only so playback never fails.
		m_inputChannels = 0;
		m_supportsCapture = false;
		m_currentInputDevice.clear();
		err = Pa_OpenStream(&m_paStream, nullptr, &outputParameters, sampleRate, framesPerBuffer, paNoFlag,
			&AudioPortAudio::processCallback, this);
	}

	if (err != paNoError)
	{
		std::cerr << "Pa_OpenStream() failed: " << Pa_GetErrorText(err) << '\n';
		successful = false;
		return;
	}

	successful = true;
	setSampleRate(sampleRate);
	setChannels(outputDeviceChannels);
}

AudioPortAudio::~AudioPortAudio()
{
	stopProcessing();
	if (m_paStream)
	{
		Pa_CloseStream(m_paStream);
	}
}

QStringList AudioPortAudio::availableCaptureDevices() const
{
	QStringList devices;
	const int numDevices = Pa_GetDeviceCount();
	if (numDevices <= 0) { return devices; }

	const PaHostApiIndex activeHostApi = (m_outputDeviceIndex != paNoDevice && Pa_GetDeviceInfo(m_outputDeviceIndex))
		? Pa_GetDeviceInfo(m_outputDeviceIndex)->hostApi
		: -1;

	for (int i = 0; i < numDevices; ++i)
	{
		const PaDeviceInfo* info = Pa_GetDeviceInfo(i);
		if (!info || info->maxInputChannels <= 0) { continue; }
		if (activeHostApi >= 0 && info->hostApi != activeHostApi) { continue; }
		const QString devName = QString::fromUtf8(info->name);
		if (!devices.contains(devName)) { devices.append(devName); }
	}
	return devices;
}

QString AudioPortAudio::currentCaptureDevice() const
{
	return m_currentInputDevice;
}

bool AudioPortAudio::setCaptureDevice(const QString& deviceName, QString* errorOut)
{
	if (m_outputDeviceIndex == paNoDevice || !Pa_GetDeviceInfo(m_outputDeviceIndex))
	{
		if (errorOut) { *errorOut = QStringLiteral("PortAudio output device is unavailable."); }
		return false;
	}

	const PaHostApiIndex activeHostApi = Pa_GetDeviceInfo(m_outputDeviceIndex)->hostApi;
	PaDeviceIndex newInputIdx = paNoDevice;
	if (deviceName.isEmpty())
	{
		const PaHostApiInfo* hostInfo = Pa_GetHostApiInfo(activeHostApi);
		newInputIdx = (hostInfo && hostInfo->defaultInputDevice != paNoDevice)
			? hostInfo->defaultInputDevice
			: Pa_GetDefaultInputDevice();
	}
	else
	{
		const int numDevices = Pa_GetDeviceCount();
		for (int i = 0; i < numDevices; ++i)
		{
			const PaDeviceInfo* info = Pa_GetDeviceInfo(i);
			if (info && info->maxInputChannels > 0 && info->hostApi == activeHostApi
				&& QString::fromUtf8(info->name) == deviceName)
			{
				newInputIdx = i;
				break;
			}
		}
	}

	if (newInputIdx == paNoDevice || !Pa_GetDeviceInfo(newInputIdx))
	{
		if (errorOut) { *errorOut = QStringLiteral("PortAudio input device '%1' not found.").arg(deviceName); }
		return false;
	}

	const PaDeviceInfo* inInfo = Pa_GetDeviceInfo(newInputIdx);
	const PaDeviceInfo* outInfo = Pa_GetDeviceInfo(m_outputDeviceIndex);
	const int newInChannels = std::min<int>(DEFAULT_CHANNELS, inInfo->maxInputChannels);
	const auto sr = sampleRate();
	const auto fpb = audioEngine()->framesPerPeriod();

	const PaStreamParameters inParams {
		.device = newInputIdx,
		.channelCount = newInChannels,
		.sampleFormat = paFloat32,
		.suggestedLatency = inInfo->defaultLowInputLatency,
		.hostApiSpecificStreamInfo = nullptr
	};
	const PaStreamParameters outParams {
		.device = m_outputDeviceIndex,
		.channelCount = m_outputChannels,
		.sampleFormat = paFloat32,
		.suggestedLatency = outInfo->defaultLowOutputLatency,
		.hostApiSpecificStreamInfo = nullptr
	};

	PaError err = Pa_IsFormatSupported(&inParams, &outParams, sr);
	if (err != paFormatIsSupported)
	{
		if (errorOut)
		{
			*errorOut = QStringLiteral("Format not supported for '%1': %2")
				.arg(deviceName, QString::fromUtf8(Pa_GetErrorText(err)));
		}
		return false;
	}

	const bool wasRunning = isRunning();
	if (m_paStream)
	{
		Pa_StopStream(m_paStream);
		Pa_CloseStream(m_paStream);
		m_paStream = nullptr;
	}

	m_inputChannels = newInChannels;
	err = Pa_OpenStream(&m_paStream, &inParams, &outParams, sr, fpb, paNoFlag,
		&AudioPortAudio::processCallback, this);
	if (err != paNoError)
	{
		if (errorOut) { *errorOut = QString::fromUtf8(Pa_GetErrorText(err)); }
		// Restore output-only stream so playback stays alive
		m_inputChannels = 0;
		m_supportsCapture = false;
		if (Pa_OpenStream(&m_paStream, nullptr, &outParams, sr, fpb, paNoFlag,
			&AudioPortAudio::processCallback, this) == paNoError && wasRunning)
		{
			Pa_StartStream(m_paStream);
		}
		return false;
	}

	m_supportsCapture = (m_inputChannels > 0);
	m_currentInputDevice = deviceName;
	ConfigManager::inst()->setValue(tag(), deviceNameAttribute(Direction::Input), deviceName);
	ConfigManager::inst()->setValue(tag(), channelsAttribute(Direction::Input), QString::number(m_inputChannels));
	if (wasRunning)
	{
		Pa_StartStream(m_paStream);
	}
	return true;
}

void AudioPortAudio::startProcessingImpl()
{
	if (m_paStream) { Pa_StartStream(m_paStream); }
}

void AudioPortAudio::stopProcessingImpl()
{
	if (m_paStream) { Pa_StopStream(m_paStream); }
}

int AudioPortAudio::processCallback(const void* input, void* output, unsigned long frameCount,
	const PaStreamCallbackTimeInfo*, PaStreamCallbackFlags, void* userData)
{
	const auto device = static_cast<AudioPortAudio*>(userData);
	const auto channels = device->channels();
	const auto outputBuffer = reinterpret_cast<float*>(output);

	if (!device->isRunning())
	{
		std::fill_n(outputBuffer, frameCount * channels, 0.f);
		return paComplete;
	}

	// Capture live input frames before rendering so monitoring & recording have zero extra buffer latency
	if (input != nullptr && device->m_inputChannels > 0)
	{
		const auto* inFloat = static_cast<const float*>(input);
		const int inCh = device->m_inputChannels;
		const size_t maxFrames = device->m_inputScratch.size();
		size_t offset = 0;
		while (offset < frameCount)
		{
			const size_t chunk = std::min<size_t>(frameCount - offset, maxFrames);
			for (size_t i = 0; i < chunk; ++i)
			{
				const size_t idx = (offset + i) * static_cast<size_t>(inCh);
				const float l = inFloat[idx];
				const float r = (inCh >= 2) ? inFloat[idx + 1] : l;
				device->m_inputScratch[i] = SampleFrame{l, r};
			}
			device->audioEngine()->pushInputFrames(device->m_inputScratch.data(), static_cast<f_cnt_t>(chunk));
			offset += chunk;
		}
	}

	device->audioEngine()->renderNextBuffer({outputBuffer, channels, frameCount});
	return paContinue;
}
} // namespace lmms

namespace lmms::gui {

class AudioPortAudioSetupWidget::DeviceSelectorWidget : public QGroupBox
{
public:
	DeviceSelectorWidget(const QString& deviceLabel, Direction direction, QWidget* parent = nullptr)
		: QGroupBox{parent}
		, m_deviceComboBox{new QComboBox{this}}
		, m_channelSpinBox{new LcdSpinBox{1, this}}
		, m_direction(direction)
	{
		m_channelSpinBox->setModel(&m_channelModel);

		const auto layout = new QFormLayout{this};
		layout->addRow(deviceLabel, m_deviceComboBox);
		layout->addRow(tr("Channels"), m_channelSpinBox);

		connect(m_deviceComboBox, qOverload<int>(&QComboBox::currentIndexChanged), this,
			[this](int index) {
				if (index >= 0) { refreshChannels(m_deviceComboBox->itemData(index).toInt()); }
			});
	}

	void refreshFromConfig(PaHostApiIndex backendIndex)
	{
		using namespace lmms;

		m_deviceComboBox->clear();

		for (auto i = 0, deviceCount = Pa_GetDeviceCount(); i < deviceCount; ++i)
		{
			const auto deviceInfo = Pa_GetDeviceInfo(i);
			if (!deviceInfo) { continue; }

			if (maxChannels(deviceInfo, m_direction) > 0 && deviceInfo->hostApi == backendIndex)
			{
				m_deviceComboBox->addItem(deviceInfo->name, i);
			}
		}

		if (m_deviceComboBox->count() > 0)
		{
			const auto selectedDeviceName = ConfigManager::inst()->value(tag(), deviceNameAttribute(m_direction));
			const auto selectedDeviceIndex = std::max(0, m_deviceComboBox->findText(selectedDeviceName));
			m_deviceComboBox->setCurrentIndex(selectedDeviceIndex);
		}
	}

	void refreshChannels(PaDeviceIndex deviceIndex)
	{
		const auto* info = Pa_GetDeviceInfo(deviceIndex);
		if (!info) { return; }
		const auto maxChannelCount = std::max(1, maxChannels(info, m_direction));
		const auto channelCount = ConfigManager::inst()->value(tag(), channelsAttribute(m_direction)).toInt();
		m_channelModel.setRange(1, maxChannelCount);
		m_channelModel.setValue(channelCount == 0 ? DEFAULT_CHANNELS : channelCount);
		m_channelSpinBox->setNumDigits(QString::number(maxChannelCount).length());
	}

	void saveToConfig()
	{
		ConfigManager::inst()->setValue(tag(), deviceNameAttribute(m_direction), m_deviceComboBox->currentText());
		ConfigManager::inst()->setValue(tag(), channelsAttribute(m_direction), QString::number(m_channelModel.value()));
	}

private:
	QComboBox* m_deviceComboBox = nullptr;
	LcdSpinBox* m_channelSpinBox = nullptr;
	IntModel m_channelModel;
	Direction m_direction;
};

AudioPortAudioSetupWidget::AudioPortAudioSetupWidget(QWidget* parent)
	: AudioDeviceSetupWidget{AudioPortAudio::name(), parent}
	, m_backendComboBox{new QComboBox{this}}
	, m_inputDevice{new DeviceSelectorWidget{tr("Input device"), Direction::Input}}
	, m_outputDevice(new DeviceSelectorWidget{tr("Output device"), Direction::Output})
{
	constexpr auto formVerticalSpacing = 10;
	const auto form = new QFormLayout{this};
	form->setRowWrapPolicy(QFormLayout::WrapLongRows);
	form->setVerticalSpacing(formVerticalSpacing);

	form->addRow(tr("Backend"), m_backendComboBox);
	form->addRow(m_outputDevice);
	form->addRow(m_inputDevice);

	connect(m_backendComboBox, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int index) {
		if (index < 0) { return; }
		m_inputDevice->refreshFromConfig(m_backendComboBox->itemData(index).toInt());
		m_outputDevice->refreshFromConfig(m_backendComboBox->itemData(index).toInt());
	});

}

void AudioPortAudioSetupWidget::show()
{
	static auto s_initGuard = detail::PortAudioInitializationGuard{};

	if (m_backendComboBox->count() == 0)
	{
		for (auto i = 0, backendCount = Pa_GetHostApiCount(); i < backendCount; ++i)
		{
			if (const auto* info = Pa_GetHostApiInfo(i))
			{
				m_backendComboBox->addItem(info->name, i);
			}
		}

		if (m_backendComboBox->count() > 0)
		{
			const auto selectedBackendName = ConfigManager::inst()->value(tag(), backendAttribute());
			const auto selectedBackendIndex = std::max(0, m_backendComboBox->findText(selectedBackendName));
			m_backendComboBox->setCurrentIndex(selectedBackendIndex);
		}
	}

	AudioDeviceSetupWidget::show();
}

void AudioPortAudioSetupWidget::saveSettings()
{
	ConfigManager::inst()->setValue(tag(), backendAttribute(), m_backendComboBox->currentText());
	m_inputDevice->saveToConfig();
	m_outputDevice->saveToConfig();
}
} // namespace lmms::gui

#endif // LMMS_HAVE_PORTAUDIO
