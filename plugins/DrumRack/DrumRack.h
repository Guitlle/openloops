/*
 * DrumRack.h - 16-pad multi-sample drum machine instrument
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

#ifndef LMMS_DRUMRACK_H
#define LMMS_DRUMRACK_H

#include "AudioBuffer.h"
#include "AutomatableModel.h"
#include "DrumRackDsp.h"
#include "Instrument.h"
#include "SampleBuffer.h"

#include <QMutex>
#include <QString>
#include <array>
#include <atomic>
#include <memory>
#include <vector>

namespace lmms
{

namespace gui
{
class DrumRackView;
}

class DrumRackInstrument : public Instrument
{
	Q_OBJECT
public:
	static constexpr int kPadsPerBank = DrumRackDsp::kPadsPerBank;
	static constexpr int kNumBanks = DrumRackDsp::kNumBanks;
	static constexpr int kNumPads = DrumRackDsp::kNumPads;

	struct PadSlot
	{
		std::unique_ptr<FloatModel> volume;     // -48 .. +12 dB
		std::unique_ptr<FloatModel> pan;        // -1 .. +1
		std::unique_ptr<FloatModel> pitch;      // -24 .. +24 st
		std::unique_ptr<FloatModel> attack;     // 0 .. 500 ms
		std::unique_ptr<FloatModel> decay;      // 20 .. 5000 ms
		std::unique_ptr<FloatModel> filter;     // -1 (LP) .. 0 (Off) .. +1 (HP)
		std::unique_ptr<FloatModel> startPos;   // 0.0 .. 0.99 slice start
		std::unique_ptr<FloatModel> endPos;     // 0.01 .. 1.0 slice end
		std::unique_ptr<IntModel> chokeGroup;   // 0..4
		std::unique_ptr<IntModel> mixerChannel; // 0 = Track default, 1..64 = Direct Mixer FX channel
		std::unique_ptr<BoolModel> reverse;     // false/true
		std::unique_ptr<BoolModel> gateMode;    // false=One-Shot, true=Gate
		std::unique_ptr<BoolModel> mute;        // false/true
		QString samplePath;
		QString label;
		QString mnemonic;
		std::atomic<const SampleBuffer*> buffer{nullptr};
	};

	explicit DrumRackInstrument(InstrumentTrack* instrumentTrack);
	~DrumRackInstrument() override;

	void play(SampleFrame* workingBuffer) override;
	void playNote(NotePlayHandle* n, SampleFrame* workingBuffer) override;
	void deleteNotePluginData(NotePlayHandle* n) override;

	void saveSettings(QDomDocument& doc, QDomElement& element) override;
	void loadSettings(const QDomElement& element) override;
	void loadFile(const QString& file) override;

	QString nodeName() const override;
	gui::PluginView* instantiateView(QWidget* parent) override;
	QHash<QString, int> customLiveCodeMnemonics() const override;

	// Pad sample management (call from GUI/main thread)
	bool loadSampleToPad(int padIndex, const QString& filePath);
	void setPadSampleBuffer(int padIndex, std::shared_ptr<const SampleBuffer> buffer,
		const QString& label = QString(), const QString& samplePath = QString());
	void clearPad(int padIndex);
	void copyPad(int srcPad, int dstPad);
	void swapPads(int padA, int padB);
	Q_INVOKABLE bool loadStarterKit(int kitIndex);
	Q_INVOKABLE bool loadBankLibrary(int bankIndex, int libraryId);
	Q_INVOKABLE bool sliceLoopIntoBank(int bankIndex, const QString& filePath, bool transientMode = true);
	Q_INVOKABLE bool sliceFactoryBreakIntoBank(int bankIndex, int breakPresetIndex);
	void loadDefaultBanks();

	// Per-pad Live-Code mnemonic management (strict validation: unique & non-reserved)
	QString padMnemonic(int padIndex) const;
	bool setPadMnemonic(int padIndex, const QString& rawMnemonic, QString* outError = nullptr);
	Q_INVOKABLE bool setPadMnemonicInvokable(int padIndex, const QString& rawMnemonic);
	Q_INVOKABLE QString validatePadMnemonic(int padIndex, const QString& rawMnemonic) const;

	// Modulo-128 MIDI note mapping across all 8 banks (128 pads)
	int midiNoteForPad(int padIndex) const;
	int padIndexForMidiNote(int midiNote) const;

	// Bank status helpers
	bool isBankPopulated(int bankIndex) const;
	int populatedPadCountInBank(int bankIndex) const;

	// Thread-safe audition / trigger (safe from GUI or audio thread)
	void triggerPad(int padIndex, float velocity = 1.0f, float notePan = 0.0f, int delayFrames = 0);
	void releasePad(int padIndex);

	// Direct accessors for UI and tests
	PadSlot& pad(int index) { return m_pads[static_cast<size_t>(std::clamp(index, 0, kNumPads - 1))]; }
	const PadSlot& pad(int index) const { return m_pads[static_cast<size_t>(std::clamp(index, 0, kNumPads - 1))]; }

	FloatModel& masterGainModel() { return m_masterGainModel; }
	IntModel& baseNoteModel() { return m_baseNoteModel; }
	IntModel& selectedPadModel() { return m_selectedPadModel; }

	int activeVoiceCount() const { return m_dsp.activeVoiceCount(); }
	float consumePadActivity(int padIndex) { return m_dsp.consumePadActivity(padIndex); }

	static QString defaultPadName(int padIndex);
	static QString defaultPadMnemonic(int padIndex);
	static bool isReservedMnemonic(const QString& lowerToken);
	static QString bankName(int bankIndex);
	static QStringList bankLibraryNames();
	static QStringList factoryBreakNames();
	static QString midiNoteName(int midiNote);

signals:
	void padSampleChanged(int padIndex);
	void padMnemonicChanged(int padIndex);
	void kitChanged();

private:
	struct TriggerEvent
	{
		int padIndex = 0;
		float velocity = 1.0f;
		float notePan = 0.0f;
		int delayFrames = 0;
		bool isRelease = false;
	};

	static constexpr size_t kQueueCapacity = 64;
	static constexpr size_t kQueueMask = kQueueCapacity - 1;

	void enqueueTrigger(const TriggerEvent& ev);
	void notifyLiveCodeTracksChanged();
	DrumRackDsp::PadParams readPadParams(int padIndex) const;
	static QString resolveFactorySample(const QString& relPath);

	std::array<PadSlot, kNumPads> m_pads;
	FloatModel m_masterGainModel;
	IntModel m_baseNoteModel;
	IntModel m_selectedPadModel;

	DrumRackDsp m_dsp;
	AudioBuffer m_auxBuffer;
	std::vector<SampleFrame> m_auxScratch;

	// Lock-free MPSC ring buffer for note/audition triggers
	std::array<TriggerEvent, kQueueCapacity> m_triggerQueue{};
	std::atomic<size_t> m_queueWriteClaimed{0};
	std::atomic<size_t> m_queueWriteCommitted{0};
	std::atomic<size_t> m_queueReadSeq{0};

	// Retains all SampleBuffers swapped onto pads until ~DrumRackInstrument() (after play handle removal),
	// guaranteeing zero audio-thread deallocations and wait-free pointer reads.
	QMutex m_retainMutex;
	std::vector<std::shared_ptr<const SampleBuffer>> m_retainedBuffers;

	friend class gui::DrumRackView;
};

} // namespace lmms

#endif // LMMS_DRUMRACK_H
