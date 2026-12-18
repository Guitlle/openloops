/*
 * MultiSampler.h - Native SFZ Multisample & Plug-and-Play Acoustic E-Drum Instrument
 *
 * Copyright (c) 2026 OpenLoops Studio Contributors
 *
 * This file is part of OpenLoops Studio (forked from LMMS).
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 */

#ifndef OPENLOOPS_MULTISAMPLER_H
#define OPENLOOPS_MULTISAMPLER_H

#include <QMutex>
#include <QString>
#include <QStringList>
#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>

#include "AutomatableModel.h"
#include "Instrument.h"
#include "MultiSamplerDsp.h"

namespace lmms
{

namespace gui
{
class MultiSamplerView;
}

class MultiSamplerInstrument : public Instrument
{
	Q_OBJECT
public:
	static constexpr int kNumPieces = MultiSamplerDsp::kNumPieces;

	struct PieceModels
	{
		std::unique_ptr<FloatModel> levelDb;    // -24 .. +12 dB
		std::unique_ptr<FloatModel> pan;        // -100 .. +100 %
		std::unique_ptr<FloatModel> tuneSemis;  // -12 .. +12 st
		std::unique_ptr<BoolModel> mute;
	};

	explicit MultiSamplerInstrument(InstrumentTrack* instrumentTrack);
	~MultiSamplerInstrument() override;

	void play(SampleFrame* workingBuffer) override;
	void playNote(NotePlayHandle* n, SampleFrame* workingBuffer) override;
	void deleteNotePluginData(NotePlayHandle* n) override;
	bool handleMidiEvent(const MidiEvent& event, const TimePos& time = TimePos(), f_cnt_t offset = 0) override;
	float desiredReleaseTimeMs() const override { return 10.0f; }

	void saveSettings(QDomDocument& doc, QDomElement& element) override;
	void loadSettings(const QDomElement& element) override;
	void loadFile(const QString& file) override;

	QString nodeName() const override { return QStringLiteral("multisampler"); }
	gui::PluginView* instantiateView(QWidget* parent) override;

	// Patch / Kit loading & SFZ export (GUI/main thread)
	Q_INVOKABLE bool loadStarterKit();
	Q_INVOKABLE bool loadSfzFile(const QString& filePath, QString* errorOut = nullptr);
	Q_INVOKABLE bool loadSampleFiles(const QStringList& filePaths, QString* errorOut = nullptr);
	Q_INVOKABLE bool exportCurrentSfz(const QString& outPath, QString* errorOut = nullptr) const;
	Q_INVOKABLE void reclaimRetiredPatches();
	static QStringList discoverInstalledLibraries();

	// Interactive Zone Map Editor API (copy-on-write, RT-safe, zero PCM copies)
	Q_INVOKABLE bool createEmptyPatch(const QString& name = QStringLiteral("Custom Patch"));
	Q_INVOKABLE int addSampleFilesToPatch(const QStringList& filePaths, int dropKey = -1, int dropVel = -1);
	Q_INVOKABLE bool replaceRegionSample(int regionIndex, const QString& filePath);
	bool updateRegion(int regionIndex, const MultiSamplerRegion& updated);
	Q_INVOKABLE int duplicateRegion(int regionIndex);
	Q_INVOKABLE bool deleteRegion(int regionIndex);
	Q_INVOKABLE bool autoSpreadRegionKeys();

	QString currentPatchName() const;
	QString currentSfzPath() const { return m_sfzPath; }
	bool isUsingStarterKit() const { return m_isStarterKit; }
	bool isPatchEdited() const { return m_isEdited; }
	const QStringList& samplePaths() const { return m_samplePaths; }
	std::shared_ptr<const MultiSamplerPatch> activePatchShared() const;
	Q_INVOKABLE int activeRegionCount() const noexcept { return m_activeRegionCount.load(std::memory_order_relaxed); }
	Q_INVOKABLE int retiredPatchCount() const;
	Q_INVOKABLE int auditionKeyForPiece(int pieceIndex) const;
	int auditionKeyForPiece(DrumPiece piece) const { return auditionKeyForPiece(static_cast<int>(piece)); }

	// Thread-safe audition from Drum Kit / Zone Map UI (returns note tag for releaseAudition)
	uint32_t triggerAudition(int midiKey, int velocity127 = 100);
	void releaseAudition(uint32_t tag, int midiKey = 60);

	// 1-Click E-Drum MIDI Learn
	void startMidiLearn(DrumPiece piece);
	void cancelMidiLearn();
	int learningPiece() const { return m_learningPiece.load(std::memory_order_relaxed); }
	bool pollMidiLearn(DrumPiece* outPiece = nullptr, int* outRawKey = nullptr);

	void setCustomKeyMapping(int rawKey, int targetKey);
	void resetCustomKeyMapping();
	QString customMappingSummaryForPiece(DrumPiece piece) const;

	// Direct DSP telemetry access
	const MultiSamplerDsp& dsp() const noexcept { return m_dsp; }
	MultiSamplerDsp& dsp() noexcept { return m_dsp; }

	// Automatable models
	IntModel& velCurveModel() { return m_velCurve; }
	IntModel& midiMapModel() { return m_midiMapPreset; }
	FloatModel& humanizeModel() { return m_humanize; }
	FloatModel& punchModel() { return m_punch; }
	FloatModel& roomModel() { return m_room; }
	FloatModel& widthModel() { return m_width; }
	FloatModel& outputGainModel() { return m_outputGain; }
	FloatModel& attackScaleModel() { return m_attackScale; }
	FloatModel& releaseScaleModel() { return m_releaseScale; }
	FloatModel& filterCutoffModel() { return m_filterCutoff; }
	FloatModel& filterResoModel() { return m_filterReso; }
	IntModel& pitchBendRangeModel() { return m_pitchBendRange; }
	IntModel& selectedPieceModel() { return m_selectedPiece; }

	PieceModels& pieceModels(int idx)
	{
		return m_pieces[static_cast<size_t>(std::clamp(idx, 0, kNumPieces - 1))];
	}
	const PieceModels& pieceModels(int idx) const
	{
		return m_pieces[static_cast<size_t>(std::clamp(idx, 0, kNumPieces - 1))];
	}

signals:
	void patchChanged();
	void patchEdited();
	void midiMapChanged();
	void midiLearnCompleted(int pieceIndex, int rawMidiKey);

private:
	enum class EventType : uint8_t
	{
		NoteOn = 0,
		NoteOff = 1,
		ControlChange = 2,
		PolyAftertouch = 3
	};

	struct QueuedEvent
	{
		EventType type = EventType::NoteOn;
		uint32_t tag = 0;
		int keyOrCc = 0;
		int value = 0;
		float pan = 0.0f;
		f_cnt_t frameOffset = 0;
	};

	struct EventSlot
	{
		std::atomic<size_t> seq{0};
		QueuedEvent ev{};
	};

	struct RetiredPatch
	{
		std::shared_ptr<const MultiSamplerPatch> patch;
		uint64_t retireAfterEpoch = 0;
	};

	static constexpr size_t kQueueCapacity = 512;
	static constexpr size_t kQueueMask = kQueueCapacity - 1;
	static constexpr size_t kUiQueueCapacity = 64;
	static constexpr size_t kUiQueueMask = kUiQueueCapacity - 1;
	static constexpr uintptr_t kReleasedBit = uintptr_t{1} << 31;

	void pushEvent(const QueuedEvent& ev) noexcept;
	void pushUiEvent(const QueuedEvent& ev) noexcept;
	void updatePieceTargetKeys(const MultiSamplerPatch* patch) noexcept;
	void publishPatch(
		std::shared_ptr<const MultiSamplerPatch> patch,
		const QString& sfzPath,
		bool isStarter,
		QStringList samplePaths,
		bool isEdited = false,
		bool emitEditOnly = false);
	void syncMidiMapToAudio();
	MultiSamplerDsp::Params buildDspParams() const;

	// Global automatable models
	IntModel m_velCurve;
	IntModel m_midiMapPreset;
	FloatModel m_humanize;
	FloatModel m_punch;
	FloatModel m_room;
	FloatModel m_width;
	FloatModel m_outputGain;
	FloatModel m_attackScale;
	FloatModel m_releaseScale;
	FloatModel m_filterCutoff;
	FloatModel m_filterReso;
	IntModel m_pitchBendRange;
	IntModel m_selectedPiece;
	std::array<PieceModels, kNumPieces> m_pieces;

	// Patch & sample paths (epoch-based non-RT reclamation guarantees zero RT deallocation & zero leaks)
	mutable QMutex m_retainMutex;
	std::vector<RetiredPatch> m_retiredPatches;
	std::shared_ptr<const MultiSamplerPatch> m_currentPatchShared;
	std::atomic<const MultiSamplerPatch*> m_activePatch{nullptr};
	std::atomic<int> m_activeRegionCount{0};
	std::atomic<uint64_t> m_rtRenderEpoch{0};
	QString m_sfzPath;
	bool m_isStarterKit = false;
	bool m_isEdited = false;
	QStringList m_samplePaths;

	// Dynamic per-piece audition/learn target keys resolved from the active patch
	std::array<std::atomic<int>, kNumPieces> m_pieceTargetKeys{};

	// E-drum MIDI map (lock-free atomic array read by RT thread)
	std::array<int8_t, 128> m_customMap{};
	std::array<std::atomic<int8_t>, 128> m_effectiveMap{};

	// 1-Click MIDI Learn lock-free handshake
	std::atomic<int> m_learningPiece{-1};
	std::atomic<int> m_learnedEvent{-1}; // (piece << 8) | rawKey

	// Wait-free bounded MPSC queue (RT/MIDI threads -> audio render)
	std::array<EventSlot, kQueueCapacity> m_eventQueue{};
	std::atomic<size_t> m_writePos{0};
	std::atomic<size_t> m_readPos{0};

	// Dedicated SPSC queue (GUI audition -> audio render, prevents GUI/RT priority inversion)
	std::array<QueuedEvent, kUiQueueCapacity> m_uiQueue{};
	std::atomic<size_t> m_uiWritePos{0};
	std::atomic<size_t> m_uiReadPos{0};

	std::atomic<uint32_t> m_nextTag{1u};

	MultiSamplerDsp m_dsp;
};

} // namespace lmms

#endif // OPENLOOPS_MULTISAMPLER_H
