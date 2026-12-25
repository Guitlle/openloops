/*
 * SlicerT.h - declaration of class SlicerT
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

#ifndef LMMS_SLICERT_H
#define LMMS_SLICERT_H

#include <array>
#include <atomic>
#include <mutex>

#include "AutomatableModel.h"
#include "ComboBoxModel.h"
#include "Instrument.h"
#include "Note.h"
#include "Sample.h"
#include "SlicerTView.h"

namespace lmms {

class SampleThumbnailCache;

class SlicerT : public Instrument
{
	Q_OBJECT

public slots:
	void updateFile(QString file);
	void updateSlices();

signals:
	void isPlaying(float current, float start, float end);
	void sampleLoaded();

public:
	SlicerT(InstrumentTrack* instrumentTrack);

	void playNote(NotePlayHandle* handle, SampleFrame* workingBuffer) override;
	void deleteNotePluginData(NotePlayHandle* handle) override;

	void saveSettings(QDomDocument& document, QDomElement& element) override;
	void loadSettings(const QDomElement& element) override;

	void loadFile(const QString& file) override;
	void findSlices();
	void findBPM();

	QString getSampleName() const { return m_originalSample.sampleFile(); }
	Q_INVOKABLE double sampleDurationSeconds() const;
	Q_INVOKABLE int sliceCount() const { return static_cast<int>(m_slicePoints.size() > 1 ? m_slicePoints.size() - 1 : 0); }

	QString nodeName() const override;
	gui::PluginView* instantiateView(QWidget* parent) override;

	std::vector<Note> getMidi();

	void readPlaybackTelemetry(float& outCurrent, float& outStart, float& outEnd) const noexcept
	{
		outCurrent = m_rtPlayCurrent.load(std::memory_order_relaxed);
		outStart = m_rtPlayStart.load(std::memory_order_relaxed);
		outEnd = m_rtPlayEnd.load(std::memory_order_relaxed);
	}

private:
	static constexpr size_t kVoicePoolSize = 32;
	struct VoicePoolSlot
	{
		std::atomic<bool> inUse{false};
		Sample::PlaybackState state{};
	};

	VoicePoolSlot* acquireVoiceSlotRT(int startFrame) noexcept;
	void releaseVoiceSlotRT(VoicePoolSlot* slot) noexcept;

	FloatModel m_noteThreshold;
	FloatModel m_fadeOutFrames;
	IntModel m_originalBPM;
	ComboBoxModel m_sliceSnap;
	BoolModel m_enableSync;

	Sample m_originalSample;
	std::shared_ptr<const SampleThumbnailCache> m_sampleThumbnailCache;

	std::vector<float> m_slicePoints;
	mutable std::mutex m_stateMutex;

	std::array<VoicePoolSlot, kVoicePoolSize> m_voicePool{};
	std::atomic<float> m_rtPlayCurrent{-1.0f};
	std::atomic<float> m_rtPlayStart{0.0f};
	std::atomic<float> m_rtPlayEnd{0.0f};

	InstrumentTrack* m_parentTrack;

	friend class gui::SlicerTView;
	friend class gui::SlicerTWaveform;
};
} // namespace lmms
#endif // LMMS_SLICERT_H
