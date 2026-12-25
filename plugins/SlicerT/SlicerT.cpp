/*
 * SlicerT.cpp - simple slicer plugin
 *
 * Copyright (c) 2023 Daniel Kauss Serna <daniel.kauss.serna@gmail.com>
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

#include "SlicerT.h"

#include <QDomElement>
#include <cmath>
#include <fftw3.h>

#include "Engine.h"
#include "InstrumentTrack.h"
#include "PathUtil.h"
#include "SampleCache.h"
#include "SlicerTView.h"
#include "Song.h"
#include "embed.h"
#include "interpolation.h"
#include "plugin_export.h"

namespace lmms {

extern "C" {
Plugin::Descriptor PLUGIN_EXPORT slicert_plugin_descriptor = {
	LMMS_STRINGIFY(PLUGIN_NAME),
	"SlicerT",
	QT_TRANSLATE_NOOP("PluginBrowser", "Basic Slicer"),
	"Daniel Kauss Serna <daniel.kauss.serna@gmail.com>",
	0x0100,
	Plugin::Type::Instrument,
	new PluginPixmapLoader("logo"),
	nullptr,
	nullptr,
};
} // end extern

// ################################# SlicerT ####################################

SlicerT::SlicerT(InstrumentTrack* instrumentTrack)
	: Instrument(instrumentTrack, &slicert_plugin_descriptor)
	, m_noteThreshold(0.6f, 0.0f, 2.0f, 0.01f, this, tr("Note threshold"))
	, m_fadeOutFrames(10.0f, 0.0f, 100.0f, 0.1f, this, tr("FadeOut"))
	, m_originalBPM(1, 1, 999, this, tr("Original bpm"))
	, m_sliceSnap(this, tr("Slice snap"))
	, m_enableSync(false, this, tr("BPM sync"))
	, m_originalSample()
	, m_parentTrack(instrumentTrack)
{
	m_sliceSnap.addItem("Off");
	m_sliceSnap.addItem("1/1");
	m_sliceSnap.addItem("1/2");
	m_sliceSnap.addItem("1/4");
	m_sliceSnap.addItem("1/8");
	m_sliceSnap.addItem("1/16");
	m_sliceSnap.addItem("1/32");
	m_sliceSnap.setValue(0);
}

SlicerT::VoicePoolSlot* SlicerT::acquireVoiceSlotRT(int startFrame) noexcept
{
	for (auto& slot : m_voicePool)
	{
		bool expected = false;
		if (slot.inUse.compare_exchange_strong(expected, true, std::memory_order_acq_rel))
		{
			slot.state = Sample::PlaybackState(AudioResampler::Mode::Linear, startFrame);
			return &slot;
		}
	}
	return nullptr;
}

void SlicerT::releaseVoiceSlotRT(VoicePoolSlot* slot) noexcept
{
	if (!slot) { return; }
	slot->inUse.store(false, std::memory_order_release);
}

void SlicerT::playNote(NotePlayHandle* handle, SampleFrame* workingBuffer)
{
	std::unique_lock<std::mutex> stateLock(m_stateMutex, std::try_to_lock);
	if (!stateLock.owns_lock()) { return; }
	if (m_originalSample.sampleSize() <= 1) { return; }

	int noteIndex = handle->key() - m_parentTrack->baseNote();
	const f_cnt_t frames = handle->framesLeftForCurrentPeriod();
	const f_cnt_t offset = handle->noteOffset();
	const int bpm = Engine::getSong()->getTempo();
	const float pitchRatio = 1 / std::exp2(m_parentTrack->pitchModel()->value() / 1200);

	float speedRatio = static_cast<float>(m_originalBPM.value()) / bpm;
	if (!m_enableSync.value()) { speedRatio = 1; }
	speedRatio *= pitchRatio;

	float sliceStart, sliceEnd;
	if (noteIndex == 0) // full sample at base note
	{
		sliceStart = 0;
		sliceEnd = 1;
	}
	else if (noteIndex > 0 && static_cast<std::size_t>(noteIndex) < m_slicePoints.size())
	{
		noteIndex -= 1;
		sliceStart = m_slicePoints[noteIndex];
		sliceEnd = m_slicePoints[noteIndex + 1];
	}
	else
	{
		m_rtPlayCurrent.store(-1.0f, std::memory_order_relaxed);
		return;
	}

	const auto startFrame = static_cast<int>(sliceStart * m_originalSample.sampleSize());
	if (!handle->m_pluginData)
	{
		handle->m_pluginData = acquireVoiceSlotRT(startFrame);
		if (!handle->m_pluginData) { return; }
	}

	auto* slot = static_cast<VoicePoolSlot*>(handle->m_pluginData);
	auto* playbackState = &slot->state;
	const auto endFrame = sliceEnd * m_originalSample.sampleSize();
	const auto framesLeft = endFrame - playbackState->frameIndex();

	if (framesLeft > 0
		&& m_originalSample.play(workingBuffer + offset, playbackState, frames, Sample::Loop::Off, speedRatio))
	{
		// exponential fade out, applyRelease() not used since it extends the note length
		const int fadeOutFrames = static_cast<int>(m_fadeOutFrames.value() / 1000.0f * Engine::audioEngine()->outputSampleRate());
		if (fadeOutFrames > 0)
		{
			for (f_cnt_t i = 0; i < frames; i++)
			{
				float fadeValue = static_cast<float>(framesLeft * speedRatio - i) / fadeOutFrames;
				fadeValue = std::clamp(fadeValue, 0.0f, 1.0f);
				fadeValue = cosinusInterpolate(0, 1, fadeValue);

				workingBuffer[i + offset][0] *= fadeValue;
				workingBuffer[i + offset][1] *= fadeValue;
			}
		}

		const auto currentNote = static_cast<float>(playbackState->frameIndex()) / m_originalSample.sampleSize();
		m_rtPlayStart.store(sliceStart, std::memory_order_relaxed);
		m_rtPlayEnd.store(sliceEnd, std::memory_order_relaxed);
		m_rtPlayCurrent.store(currentNote, std::memory_order_relaxed);
	}
	else
	{
		m_rtPlayCurrent.store(-1.0f, std::memory_order_relaxed);
	}
}

void SlicerT::deleteNotePluginData(NotePlayHandle* handle)
{
	releaseVoiceSlotRT(static_cast<VoicePoolSlot*>(handle->m_pluginData));
	handle->m_pluginData = nullptr;
	m_rtPlayCurrent.store(-1.0f, std::memory_order_relaxed);
}

// uses the spectral flux to determine the change in magnitude
// resources:
// http://www.iro.umontreal.ca/~pift6080/H09/documents/papers/bello_onset_tutorial.pdf
void SlicerT::findSlices()
{
	if (m_originalSample.sampleSize() <= 1) { return; }

	const int windowSize = 512;
	const float minBeatLength = 0.05f; // in seconds, ~ 1/4 length at 220 bpm

	int sampleRate = m_originalSample.sampleRate();
	if (sampleRate <= 0) { sampleRate = 44100; }
	int minDist = static_cast<int>(sampleRate * minBeatLength);

	float maxMag = 0.0f;
	std::vector<float> singleChannel(m_originalSample.sampleSize(), 0);
	for (auto i = std::size_t{0}; i < m_originalSample.sampleSize(); i++)
	{
		singleChannel[i] = (m_originalSample.data()[i][0] + m_originalSample.data()[i][1]) / 2;
		maxMag = std::max(maxMag, std::abs(singleChannel[i]));
	}
	if (maxMag <= 1e-7f) { maxMag = 1.0f; }

	// normalize and find 0 crossings
	std::vector<int> zeroCrossings;
	float lastValue = 1;
	for (auto i = std::size_t{0}; i < singleChannel.size(); i++)
	{
		singleChannel[i] /= maxMag;
		if ((lastValue >= 0) != (singleChannel[i] >= 0))
		{
			zeroCrossings.push_back(i);
			lastValue = singleChannel[i];
		}
	}

	std::vector<float> newSlices;
	std::vector<float> prevMags(windowSize / 2, 0);
	std::vector<float> fftIn(windowSize, 0);
	std::array<fftwf_complex, windowSize> fftOut;

	fftwf_plan fftPlan = fftwf_plan_dft_r2c_1d(windowSize, fftIn.data(), fftOut.data(), FFTW_ESTIMATE);
	if (!fftPlan) { return; }

	int lastPoint = -minDist - 1; // to always store 0 first
	float spectralFlux = 1E-10f; // small value, no division by zero on silent samples
	float prevFlux = 1E-10f; // small value, no division by zero

	for (int i = 0; i < static_cast<int>(singleChannel.size()) - windowSize; i += windowSize)
	{
		// fft
		std::copy_n(singleChannel.data() + i, windowSize, fftIn.data());
		fftwf_execute(fftPlan);

		// calculate spectral flux in regard to last window
		for (int j = 0; j < windowSize / 2; j++) // only use niquistic frequencies
		{
			float real = fftOut[j][0];
			float imag = fftOut[j][1];
			float magnitude = std::sqrt(real * real + imag * imag);

			// using L2-norm (euclidean distance)
			float diff = std::abs(magnitude - prevMags[j]);
			spectralFlux += diff;

			prevMags[j] = magnitude;
		}

		if (spectralFlux / prevFlux > 1.0f + m_noteThreshold.value() && i - lastPoint > minDist)
		{
			newSlices.push_back(i);
			lastPoint = i;
			if (newSlices.size() >= 128) { break; } // no more keys on the keyboard
		}

		prevFlux = spectralFlux;
		spectralFlux = 1E-10f; // again for no division by zero
	}

	fftwf_destroy_plan(fftPlan);

	if (newSlices.empty()) { newSlices.push_back(0.0f); }
	newSlices.push_back(m_originalSample.sampleSize());

	for (float& sliceValue : newSlices)
	{
		auto closestZeroCrossing = std::lower_bound(zeroCrossings.begin(), zeroCrossings.end(), sliceValue);
		if (closestZeroCrossing == zeroCrossings.end()) { continue; }
		if (std::abs(sliceValue - *closestZeroCrossing) < windowSize) { sliceValue = *closestZeroCrossing; }
	}

	float beatsPerMin = std::max(1.0f, static_cast<float>(m_originalBPM.value())) / 60.0f;
	float samplesPerBeat = sampleRate / beatsPerMin * 4.0f;
	int noteSnap = m_sliceSnap.value();
	int sliceLock = static_cast<int>(samplesPerBeat / std::exp2(noteSnap + 1));
	if (noteSnap == 0 || sliceLock < 1) { sliceLock = 1; }
	for (float& sliceValue : newSlices)
	{
		sliceValue += sliceLock / 2.f;
		sliceValue -= static_cast<int>(sliceValue) % sliceLock;
	}

	newSlices.erase(std::unique(newSlices.begin(), newSlices.end()), newSlices.end());

	for (float& sliceIndex : newSlices)
	{
		sliceIndex /= m_originalSample.sampleSize();
	}

	if (newSlices.size() < 2)
	{
		newSlices = {0.0f, 1.0f};
	}
	else
	{
		newSlices.front() = 0.0f;
		newSlices.back() = 1.0f;
	}

	{
		std::lock_guard<std::mutex> lock(m_stateMutex);
		m_slicePoints = std::move(newSlices);
	}

	emit dataChanged();
}

// find the bpm of the sample by assuming its in 4/4 time signature ,
// and lies in the 100 - 200 bpm range
void SlicerT::findBPM()
{
	if (m_originalSample.sampleSize() <= 1) { return; }

	const float sampleRate = static_cast<float>(m_originalSample.sampleRate());
	const float totalFrames = static_cast<float>(m_originalSample.sampleSize());
	if (!std::isfinite(sampleRate) || sampleRate <= 0.0f || totalFrames <= 1.0f) { return; }

	const float sampleLength = totalFrames / sampleRate;
	if (!std::isfinite(sampleLength) || sampleLength <= 0.0f) { return; }

	float bpmEstimate = 240.0f / sampleLength;
	if (!std::isfinite(bpmEstimate) || bpmEstimate <= 0.0f) { return; }

	int guard = 0;
	while (bpmEstimate < 100.0f && guard++ < 64)
	{
		bpmEstimate *= 2.0f;
	}

	guard = 0;
	while (bpmEstimate > 200.0f && guard++ < 64)
	{
		bpmEstimate /= 2.0f;
	}

	m_originalBPM.setValue(bpmEstimate);
	m_originalBPM.setInitValue(bpmEstimate);
}

double SlicerT::sampleDurationSeconds() const
{
	const auto sampleSize = m_originalSample.sampleSize();
	const auto sampleRate = m_originalSample.sampleRate();
	if (sampleSize <= 1 || sampleRate <= 0) { return 0.0; }
	return static_cast<double>(sampleSize) / static_cast<double>(sampleRate);
}

std::vector<Note> SlicerT::getMidi()
{
	std::vector<Note> outputNotes;
	if (m_slicePoints.size() < 2) { return outputNotes; }

	float speedRatio = static_cast<float>(m_originalBPM.value()) / Engine::getSong()->getTempo();
	float outFrames = m_originalSample.sampleSize() * speedRatio;

	float framesPerTick = Engine::framesPerTick();
	float totalTicks = outFrames / framesPerTick;
	float lastEnd = 0;

	for (auto i = std::size_t{0}; i < m_slicePoints.size() - 1; i++)
	{
		float sliceStart = lastEnd;
		float sliceEnd = totalTicks * m_slicePoints[i + 1];

		Note sliceNote = Note();
		sliceNote.setKey(std::clamp(static_cast<int>(i) + m_parentTrack->baseNote() + 1, 0, 127));
		sliceNote.setPos(sliceStart);
		sliceNote.setLength(sliceEnd - sliceStart + 1); // + 1 so that the notes allign
		outputNotes.push_back(sliceNote);

		lastEnd = sliceEnd;
	}

	return outputNotes;
}

void SlicerT::updateFile(QString file)
{
	const auto path = PathUtil::stringToPath(file);

	// TODO: Return an error value back to the caller (via std::expected or our own polyfill)
	auto buffer = SampleCache::instance().fetchBuffer(path);
	if (!buffer) { return; }

	// TODO: Return an error value back to the caller (via std::expected or our own polyfill)
	auto thumbnailCache = SampleCache::instance().fetchThumbnailCache(path);
	if (!thumbnailCache) { return; }

	{
		std::lock_guard<std::mutex> lock(m_stateMutex);
		m_originalSample = Sample{std::move(buffer)};
		m_sampleThumbnailCache = std::move(thumbnailCache);
	}

	emit sampleLoaded();

	findBPM();
	findSlices();
	if (m_originalSample.sampleSize() <= 1) { emit dataChanged(); }
}

void SlicerT::loadFile(const QString& file)
{
	updateFile(file);
}

void SlicerT::updateSlices()
{
	findSlices();
}

void SlicerT::saveSettings(QDomDocument& document, QDomElement& element)
{
	element.setAttribute("version", "1");
	element.setAttribute("src", m_originalSample.sampleFile());
	if (m_originalSample.sampleFile().isEmpty())
	{
		element.setAttribute("sampledata", m_originalSample.toBase64());
	}

	element.setAttribute("totalSlices", static_cast<int>(m_slicePoints.size()));
	for (auto i = std::size_t{0}; i < m_slicePoints.size(); i++)
	{
		element.setAttribute(QString("slice_%1").arg(i), m_slicePoints[i]);
	}

	m_fadeOutFrames.saveSettings(document, element, "fadeOut");
	m_noteThreshold.saveSettings(document, element, "threshold");
	m_originalBPM.saveSettings(document, element, "origBPM");
	m_enableSync.saveSettings(document, element, "syncEnable");
	m_sliceSnap.saveSettings(document, element, "sliceSnap");
}

void SlicerT::loadSettings(const QDomElement& element)
{
	if (auto srcFile = element.attribute("src"); !srcFile.isEmpty())
	{
		const auto path = PathUtil::stringToPath(srcFile);

		if (std::filesystem::exists(path))
		{
			auto buffer = SampleCache::instance().fetchBuffer(path);
			auto sampleThumbnailCache = SampleCache::instance().fetchThumbnailCache(path);

			if (buffer && sampleThumbnailCache)
			{
				std::lock_guard<std::mutex> lock(m_stateMutex);
				m_originalSample = Sample{std::move(buffer)};
				m_sampleThumbnailCache = std::move(sampleThumbnailCache);
			}
			else
			{
				Engine::getSong()->collectError(tr("Failed to load sample: %1").arg(srcFile));
			}
		}
		else
		{
			QString message = tr("Sample not found: %1").arg(srcFile);
			Engine::getSong()->collectError(message);
		}
	}
	else if (auto sampleData = element.attribute("sampledata"); !sampleData.isEmpty())
	{
		auto buffer = SampleBuffer::fromBase64(sampleData);
		std::lock_guard<std::mutex> lock(m_stateMutex);
		m_originalSample = Sample{std::move(buffer)};
		m_sampleThumbnailCache = std::make_shared<const SampleThumbnailCache>(m_originalSample.buffer());
	}

	if (!element.attribute("totalSlices").isEmpty())
	{
		const int totalSlices = std::clamp(element.attribute("totalSlices").toInt(), 0, 512);
		std::vector<float> loadedSlices;
		loadedSlices.reserve(static_cast<std::size_t>(totalSlices));
		for (int i = 0; i < totalSlices; i++)
		{
			const float v = element.attribute(QString("slice_%1").arg(i)).toFloat();
			if (std::isfinite(v))
			{
				loadedSlices.push_back(std::clamp(v, 0.0f, 1.0f));
			}
		}
		std::sort(loadedSlices.begin(), loadedSlices.end());
		if (loadedSlices.size() < 2)
		{
			loadedSlices = {0.0f, 1.0f};
		}
		{
			std::lock_guard<std::mutex> lock(m_stateMutex);
			m_slicePoints = std::move(loadedSlices);
		}
	}

	m_fadeOutFrames.loadSettings(element, "fadeOut");
	m_noteThreshold.loadSettings(element, "threshold");
	m_originalBPM.loadSettings(element, "origBPM");
	m_enableSync.loadSettings(element, "syncEnable");
	if (element.hasAttribute("sliceSnap"))
	{
		m_sliceSnap.loadSettings(element, "sliceSnap");
	}

	emit sampleLoaded();
	emit dataChanged();
}

QString SlicerT::nodeName() const
{
	return slicert_plugin_descriptor.name;
}

gui::PluginView* SlicerT::instantiateView(QWidget* parent)
{
	return new gui::SlicerTView(this, parent);
}

extern "C" {
PLUGIN_EXPORT Plugin* lmms_plugin_main(Model* m, void*)
{
	return new SlicerT(static_cast<InstrumentTrack*>(m));
}
} // extern
} // namespace lmms
