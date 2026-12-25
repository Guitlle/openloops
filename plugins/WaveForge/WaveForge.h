/*
 * WaveForge.h - Native OpenLoops Wavetable Synthesizer Instrument
 *               Dual band-limited wavetable oscillators, 8 warp modes, stereo unison,
 *               2D Morph Pad, 8-step Tempo-Synced Wave Sequencer, ZDF Multi-Mode/Formant Filter,
 *               Smart Mutate, Bundled Shapes/WAV Import, and Live Mic Audio-to-Wavetable Forge.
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

#ifndef OPENLOOPS_WAVEFORGE_H
#define OPENLOOPS_WAVEFORGE_H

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
#include "WaveForgeDsp.h"

namespace lmms
{

namespace gui
{
class WaveForgeView;
}

class WaveForgeInstrument : public Instrument
{
	Q_OBJECT
public:
	static constexpr int kFactoryBankCount = WaveForgeTableBuilder::kFactoryBankCount;
	static constexpr int kSeqSteps = WaveForgeDsp::kSeqMaxSteps;
	static constexpr int kModSlots = WaveForgeDsp::kModMatrixSlots;
	static constexpr int kHarmonics = WaveForgeDsp::kHarmonicCount;
	static constexpr int kMacroCount = WaveForgeDsp::kMacroCount;
	static constexpr int kBuiltinTuningCount = WaveForgeTuningBuilder::kBuiltinCount;

	explicit WaveForgeInstrument(InstrumentTrack* instrumentTrack);
	~WaveForgeInstrument() override;

	void play(SampleFrame* workingBuffer) override;
	void playNote(NotePlayHandle* n, SampleFrame* workingBuffer) override;
	void deleteNotePluginData(NotePlayHandle* n) override;
	bool handleMidiEvent(const MidiEvent& event, const TimePos& time = TimePos(), f_cnt_t offset = 0) override;
	float desiredReleaseTimeMs() const override { return std::max(10.0f, m_ampRelease.value() * 1000.0f); }

	void saveSettings(QDomDocument& doc, QDomElement& element) override;
	void loadSettings(const QDomElement& element) override;
	void loadFile(const QString& file) override;

	QString nodeName() const override { return QStringLiteral("waveforge"); }
	gui::PluginView* instantiateView(QWidget* parent) override;

	// Wavetable bank, Harmonic Additive Forge, Transient Loader, Audio Forge & Scala Microtuning (GUI/main thread)
	static QStringList factoryBankNames();
	static QStringList bundledShapePaths();
	static QList<QPair<QString, QStringList>> bundledGranularCategories();
	static QStringList tuningPresetNames();
	Q_INVOKABLE void selectFactoryBank(int oscSlot, int bankIndex);
	Q_INVOKABLE bool loadWavetableFile(int oscSlot, const QString& filePath);
	Q_INVOKABLE bool loadGranularFile(int oscSlot, const QString& filePath);
	Q_INVOKABLE bool loadRandomGranularSample(int oscSlot);
	Q_INVOKABLE void resetGranularDefault(int oscSlot);
	Q_INVOKABLE bool loadTransientFile(const QString& filePath);
	Q_INVOKABLE bool captureFromLiveInput(int oscSlot);
	Q_INVOKABLE bool loadScalaFile(const QString& filePath);
	Q_INVOKABLE bool loadScalaText(const QString& sclText, const QString& label = QString());
	Q_INVOKABLE void reclaimRetiredResources();
	bool captureFromMonoBuffer(int oscSlot, const float* samples, size_t count, double sampleRate, const QString& label);
	bool applyHarmonics(int oscSlot, const std::array<float, kHarmonics>& partials);
	const std::array<float, kHarmonics>& harmonics(int oscSlot) const noexcept
	{
		return (oscSlot == 0) ? m_harmonicsA : m_harmonicsB;
	}
	QString customLabel(int oscSlot) const { return (oscSlot == 0) ? m_customLabelA : m_customLabelB; }
	QString customPath(int oscSlot) const { return (oscSlot == 0) ? m_customPathA : m_customPathB; }
	QString granularLabel(int oscSlot) const { return (oscSlot == 0) ? m_granLabelA : m_granLabelB; }
	QString granularPath(int oscSlot) const { return (oscSlot == 0) ? m_granPathA : m_granPathB; }
	QString transientLabel() const { return m_transientLabel; }
	QString customScalaName() const { return m_customSclName; }
	QString customScalaDesc() const { return m_customSclDesc; }

	QString macroName(int idx) const;
	void setMacroName(int idx, const QString& name);

	const WaveForgeWavetableBank* activeBank(int oscSlot) const noexcept
	{
		return (oscSlot == 0)
			? m_activeBankA.load(std::memory_order_acquire)
			: m_activeBankB.load(std::memory_order_acquire);
	}
	const WaveForgeGranularSample* activeGranular(int oscSlot) const noexcept
	{
		return (oscSlot == 0)
			? m_activeGranularA.load(std::memory_order_acquire)
			: m_activeGranularB.load(std::memory_order_acquire);
	}
	const WaveForgeTuningTable* activeTuning() const noexcept
	{
		return m_activeTuning.load(std::memory_order_acquire);
	}
	const WaveForgeSeqCurve* activeSeqCurve() const noexcept
	{
		return m_activeSeqCurve.load(std::memory_order_acquire);
	}
	WaveForgeSeqCurve seqCurve() const;
	void setSeqCurve(const WaveForgeSeqCurve& curve);
	Q_INVOKABLE void applySeqCurvePreset(int presetIdx);
	Q_INVOKABLE void convertSeqBarsToCurve();

	// Smart Mutate (musical guardrails + instant revert)
	Q_INVOKABLE void smartMutate(float amount01, uint32_t seedOverride = 0);
	Q_INVOKABLE bool canRevertMutation() const { return !m_preMutateXml.isEmpty(); }
	Q_INVOKABLE bool revertMutation();

	// Sample Slice Trim, Auto-Normalize & Lock-Free Preview (GRN & SMP)
	Q_INVOKABLE float autoGainSampleSlice(int oscSlot);
	Q_INVOKABLE void resetSampleTrim(int oscSlot);
	float computeSlicePeakDb(int oscSlot) const noexcept;
	Q_INVOKABLE void toggleSamplePreview(int oscSlot, bool loop);
	Q_INVOKABLE void stopSamplePreview();

	// Direct DSP access for telemetry & tests
	const WaveForgeDsp& dsp() const noexcept { return m_dsp; }
	WaveForgeDsp& dsp() noexcept { return m_dsp; }

	// Parameter model accessors (all automatable & ModulatorRack-targetable)
	IntModel& oscAEngineModel() { return m_oscAEngine; }
	IntModel& oscAGranModeModel() { return m_oscAGranMode; }
	IntModel& oscASamplerModeModel() { return m_oscASamplerMode; }
	IntModel& oscABankModel() { return m_oscABank; }
	FloatModel& oscAPosModel() { return m_oscAPos; }
	IntModel& oscAWarpModeModel() { return m_oscAWarpMode; }
	FloatModel& oscAWarpAmtModel() { return m_oscAWarpAmt; }
	FloatModel& oscAOctaveModel() { return m_oscAOctave; }
	FloatModel& oscASemiModel() { return m_oscASemi; }
	FloatModel& oscAUnisonModel() { return m_oscAUnison; }
	FloatModel& oscADetuneModel() { return m_oscADetune; }
	FloatModel& oscASpreadModel() { return m_oscASpread; }
	FloatModel& oscABlendModel() { return m_oscABlend; }
	FloatModel& oscAPhaseRandModel() { return m_oscAPhaseRand; }
	BoolModel& oscABypassFilterModel() { return m_oscABypassFilter; }
	FloatModel& oscALevelModel() { return m_oscALevel; }
	FloatModel& oscASampleStartModel() { return m_oscASampleStart; }
	FloatModel& oscASampleEndModel() { return m_oscASampleEnd; }
	FloatModel& oscASampleGainDbModel() { return m_oscASampleGainDb; }
	FloatModel& oscASamplePitchModel() { return m_oscASamplePitch; }
	FloatModel& oscAGrainEdgeModel() { return m_oscAGrainEdge; }

	IntModel& oscBEngineModel() { return m_oscBEngine; }
	IntModel& oscBGranModeModel() { return m_oscBGranMode; }
	IntModel& oscBSamplerModeModel() { return m_oscBSamplerMode; }
	IntModel& oscBBankModel() { return m_oscBBank; }
	FloatModel& oscBPosModel() { return m_oscBPos; }
	IntModel& oscBWarpModeModel() { return m_oscBWarpMode; }
	FloatModel& oscBWarpAmtModel() { return m_oscBWarpAmt; }
	FloatModel& oscBOctaveModel() { return m_oscBOctave; }
	FloatModel& oscBSemiModel() { return m_oscBSemi; }
	FloatModel& oscBUnisonModel() { return m_oscBUnison; }
	FloatModel& oscBDetuneModel() { return m_oscBDetune; }
	FloatModel& oscBSpreadModel() { return m_oscBSpread; }
	FloatModel& oscBBlendModel() { return m_oscBBlend; }
	FloatModel& oscBPhaseRandModel() { return m_oscBPhaseRand; }
	BoolModel& oscBBypassFilterModel() { return m_oscBBypassFilter; }
	FloatModel& oscBLevelModel() { return m_oscBLevel; }
	FloatModel& oscBSampleStartModel() { return m_oscBSampleStart; }
	FloatModel& oscBSampleEndModel() { return m_oscBSampleEnd; }
	FloatModel& oscBSampleGainDbModel() { return m_oscBSampleGainDb; }
	FloatModel& oscBSamplePitchModel() { return m_oscBSamplePitch; }
	FloatModel& oscBGrainEdgeModel() { return m_oscBGrainEdge; }

	FloatModel& subLevelModel() { return m_subLevel; }
	IntModel& subOctaveModel() { return m_subOctave; }
	BoolModel& subBypassFilterModel() { return m_subBypassFilter; }
	FloatModel& noiseLevelModel() { return m_noiseLevel; }
	IntModel& noiseModeModel() { return m_noiseMode; }
	BoolModel& noiseBypassFilterModel() { return m_noiseBypassFilter; }

	FloatModel& morphXModel() { return m_morphX; }
	FloatModel& morphYModel() { return m_morphY; }
	IntModel& morphModeModel() { return m_morphMode; }

	BoolModel& wseqEnabledModel() { return m_wseqEnabled; }
	BoolModel& wseqCurveModeModel() { return m_wseqCurveMode; }
	IntModel& wseqStepsModel() { return m_wseqSteps; }
	IntModel& wseqRateModel() { return m_wseqRate; }
	FloatModel& wseqGlideModel() { return m_wseqGlide; }
	IntModel& wseqTargetModel() { return m_wseqTarget; }
	FloatModel& wseqWaveModel(int step);
	FloatModel& wseqPitchModel(int step);

	IntModel& filterModeModel() { return m_filterMode; }
	FloatModel& filterCutoffModel() { return m_filterCutoff; }
	FloatModel& filterResModel() { return m_filterRes; }
	FloatModel& filterDriveModel() { return m_filterDrive; }
	IntModel& filterDriveModeModel() { return m_filterDriveMode; }
	BoolModel& filterDrivePostModel() { return m_filterDrivePost; }
	FloatModel& filterKeytrackModel() { return m_filterKeytrack; }
	FloatModel& filterEnvAmtModel() { return m_filterEnvAmt; }

	FloatModel& ampAttackModel() { return m_ampAttack; }
	FloatModel& ampDecayModel() { return m_ampDecay; }
	FloatModel& ampSustainModel() { return m_ampSustain; }
	FloatModel& ampReleaseModel() { return m_ampRelease; }
	FloatModel& ampCurveModel() { return m_ampCurve; }

	FloatModel& modAttackModel() { return m_modAttack; }
	FloatModel& modDecayModel() { return m_modDecay; }
	FloatModel& modSustainModel() { return m_modSustain; }
	FloatModel& modReleaseModel() { return m_modRelease; }
	FloatModel& modCurveModel() { return m_modCurve; }
	FloatModel& modToPosAModel() { return m_modToPosA; }

	FloatModel& env3AttackModel() { return m_env3Attack; }
	FloatModel& env3DecayModel() { return m_env3Decay; }
	FloatModel& env3SustainModel() { return m_env3Sustain; }
	FloatModel& env3ReleaseModel() { return m_env3Release; }
	FloatModel& env3CurveModel() { return m_env3Curve; }

	IntModel& lfoShapeModel(int idx);
	BoolModel& lfoSyncModel(int idx);
	FloatModel& lfoRateHzModel(int idx);
	IntModel& lfoRateSyncModel(int idx);
	BoolModel& lfoRetrigModel(int idx);

	IntModel& modSrcModel(int slot);
	IntModel& modDstModel(int slot);
	FloatModel& modAmtModel(int slot);

	FloatModel& macroModel(int idx);
	IntModel& voiceModeModel() { return m_voiceMode; }
	FloatModel& glideMsModel() { return m_glideMs; }
	BoolModel& glideAlwaysModel() { return m_glideAlways; }
	IntModel& pitchBendRangeModel() { return m_pitchBendRange; }
	IntModel& tuningModeModel() { return m_tuningMode; }
	IntModel& tuningRootModel() { return m_tuningRoot; }

	FloatModel& masterGainModel() { return m_masterGain; }

signals:
	void wavetableChanged(int oscSlot);
	void patchMutated();
	void macroNamesChanged();
	void tuningChanged();
	void seqCurveChanged();

private:
	enum class EventType : uint8_t { NoteOn = 0, NoteOff = 1, Pitch = 2, AllNotesOff = 3, AllSoundOff = 4 };
	struct NoteEvent
	{
		EventType type = EventType::NoteOn;
		uint32_t tag = 0;
		float freqHz = 220.0f;
		float velocity = 0.8f;
		float pan = 0.0f;
		f_cnt_t frameOffset = 0;
	};

	struct EventSlot
	{
		std::atomic<size_t> seq{0};
		NoteEvent ev{};
	};

	template<typename T>
	struct RetiredItem
	{
		std::shared_ptr<T> ptr;
		uint64_t retireAfterEpoch = 0;
	};

	static constexpr size_t kQueueCap = 512;
	static constexpr size_t kQueueMask = kQueueCap - 1;
	static constexpr size_t kMicRingSize = 16384;

	static const std::array<WaveForgeWavetableBank, kFactoryBankCount>& factoryBanks();
	static const std::shared_ptr<WaveForgeGranularSample>& defaultGranularSample();
	void pushEvent(const NoteEvent& ev) noexcept;
	void applyCustomBank(int oscSlot, std::shared_ptr<WaveForgeWavetableBank> bank,
		const QString& label, const QString& storedPath);
	void publishGranularSample(int oscSlot, std::shared_ptr<WaveForgeGranularSample> sample,
		const QString& label, const QString& storedPath);
	void refreshBankPointer(int oscSlot);
	void refreshTuningTable();
	float resolveNoteFrequency(NotePlayHandle* n) const noexcept;

	// OSC A models
	IntModel m_oscAEngine;
	IntModel m_oscAGranMode;
	IntModel m_oscASamplerMode;
	IntModel m_oscABank;
	FloatModel m_oscAPos;
	IntModel m_oscAWarpMode;
	FloatModel m_oscAWarpAmt;
	FloatModel m_oscAOctave;
	FloatModel m_oscASemi;
	FloatModel m_oscAUnison;
	FloatModel m_oscADetune;
	FloatModel m_oscASpread;
	FloatModel m_oscABlend;
	FloatModel m_oscAPhaseRand;
	BoolModel m_oscABypassFilter;
	FloatModel m_oscALevel;
	FloatModel m_oscASampleStart;
	FloatModel m_oscASampleEnd;
	FloatModel m_oscASampleGainDb;
	FloatModel m_oscASamplePitch;
	FloatModel m_oscAGrainEdge;
	FloatModel m_oscASpecSnap;
	FloatModel m_oscASpecFormant;
	FloatModel m_oscASpecInharm;
	FloatModel m_oscASpecTilt;
	FloatModel m_oscASpecDropout;
	IntModel m_oscASpecPartials;
	IntModel m_oscASpecPhase;
	IntModel m_oscASpecStereo;

	// OSC B models
	IntModel m_oscBEngine;
	IntModel m_oscBGranMode;
	IntModel m_oscBSamplerMode;
	IntModel m_oscBBank;
	FloatModel m_oscBPos;
	IntModel m_oscBWarpMode;
	FloatModel m_oscBWarpAmt;
	FloatModel m_oscBOctave;
	FloatModel m_oscBSemi;
	FloatModel m_oscBUnison;
	FloatModel m_oscBDetune;
	FloatModel m_oscBSpread;
	FloatModel m_oscBBlend;
	FloatModel m_oscBPhaseRand;
	BoolModel m_oscBBypassFilter;
	FloatModel m_oscBLevel;
	FloatModel m_oscBSampleStart;
	FloatModel m_oscBSampleEnd;
	FloatModel m_oscBSampleGainDb;
	FloatModel m_oscBSamplePitch;
	FloatModel m_oscBGrainEdge;
	FloatModel m_oscBSpecSnap;
	FloatModel m_oscBSpecFormant;
	FloatModel m_oscBSpecInharm;
	FloatModel m_oscBSpecTilt;
	FloatModel m_oscBSpecDropout;
	IntModel m_oscBSpecPartials;
	IntModel m_oscBSpecPhase;
	IntModel m_oscBSpecStereo;

	// Sub & Noise / Transient
	FloatModel m_subLevel;
	IntModel m_subOctave;
	BoolModel m_subBypassFilter;
	FloatModel m_noiseLevel;
	IntModel m_noiseMode;
	BoolModel m_noiseBypassFilter;

	// 2D Morph Pad
	FloatModel m_morphX;
	FloatModel m_morphY;
	IntModel m_morphMode;

	// Wave Sequencer
	BoolModel m_wseqEnabled;
	BoolModel m_wseqCurveMode;
	IntModel m_wseqSteps;
	IntModel m_wseqRate;
	FloatModel m_wseqGlide;
	IntModel m_wseqTarget;
	std::array<std::unique_ptr<FloatModel>, kSeqSteps> m_wseqWave;
	std::array<std::unique_ptr<FloatModel>, kSeqSteps> m_wseqPitch;

	// ZDF / Formant / Comb Filter & Drive
	IntModel m_filterMode;
	FloatModel m_filterCutoff;
	FloatModel m_filterRes;
	FloatModel m_filterDrive;
	IntModel m_filterDriveMode;
	BoolModel m_filterDrivePost;
	FloatModel m_filterKeytrack;
	FloatModel m_filterEnvAmt;

	// 3 Per-Voice Envelopes (with curve)
	FloatModel m_ampAttack;
	FloatModel m_ampDecay;
	FloatModel m_ampSustain;
	FloatModel m_ampRelease;
	FloatModel m_ampCurve;

	FloatModel m_modAttack;
	FloatModel m_modDecay;
	FloatModel m_modSustain;
	FloatModel m_modRelease;
	FloatModel m_modCurve;
	FloatModel m_modToPosA;

	FloatModel m_env3Attack;
	FloatModel m_env3Decay;
	FloatModel m_env3Sustain;
	FloatModel m_env3Release;
	FloatModel m_env3Curve;

	// 2 Per-Voice LFOs
	std::array<std::unique_ptr<IntModel>, 2> m_lfoShape;
	std::array<std::unique_ptr<BoolModel>, 2> m_lfoSync;
	std::array<std::unique_ptr<FloatModel>, 2> m_lfoRateHz;
	std::array<std::unique_ptr<IntModel>, 2> m_lfoRateSync;
	std::array<std::unique_ptr<BoolModel>, 2> m_lfoRetrig;

	// 8-Slot Compact Per-Voice Mod Matrix
	std::array<std::unique_ptr<IntModel>, kModSlots> m_modSrc;
	std::array<std::unique_ptr<IntModel>, kModSlots> m_modDst;
	std::array<std::unique_ptr<FloatModel>, kModSlots> m_modAmt;

	// 4 Named Performance Macros, Voice Mode / Glide / PB Range, & Microtuning
	std::array<std::unique_ptr<FloatModel>, kMacroCount> m_macros;
	std::array<QString, kMacroCount> m_macroNames;
	IntModel m_voiceMode;
	FloatModel m_glideMs;
	BoolModel m_glideAlways;
	IntModel m_pitchBendRange;
	IntModel m_tuningMode;
	IntModel m_tuningRoot;

	FloatModel m_masterGain;

	// Lock-free wavetable, transient, microtuning & wave-seq curve pointers + lifetime retention
	std::atomic<const WaveForgeWavetableBank*> m_activeBankA{nullptr};
	std::atomic<const WaveForgeWavetableBank*> m_activeBankB{nullptr};
	std::atomic<const WaveForgeGranularSample*> m_activeGranularA{nullptr};
	std::atomic<const WaveForgeGranularSample*> m_activeGranularB{nullptr};
	std::atomic<const WaveForgeTransientSample*> m_activeTransient{nullptr};
	std::atomic<const WaveForgeTuningTable*> m_activeTuning{nullptr};
	std::atomic<const WaveForgeSeqCurve*> m_activeSeqCurve{nullptr};
	std::shared_ptr<WaveForgeWavetableBank> m_customBankA;
	std::shared_ptr<WaveForgeWavetableBank> m_customBankB;
	std::shared_ptr<WaveForgeGranularSample> m_granularA;
	std::shared_ptr<WaveForgeGranularSample> m_granularB;
	std::shared_ptr<WaveForgeTransientSample> m_customTransient;
	std::shared_ptr<WaveForgeTuningTable> m_currentTuning;
	std::shared_ptr<WaveForgeSeqCurve> m_seqCurve;
	QString m_customLabelA;
	QString m_customLabelB;
	QString m_customPathA;
	QString m_customPathB;
	QString m_granLabelA;
	QString m_granLabelB;
	QString m_granPathA;
	QString m_granPathB;
	QString m_transientLabel;
	QString m_transientPath;
	QString m_customSclText;
	QString m_customSclName;
	QString m_customSclDesc;
	std::array<float, kHarmonics> m_harmonicsA{};
	std::array<float, kHarmonics> m_harmonicsB{};
	bool m_hasCustomHarmonicsA = false;
	bool m_hasCustomHarmonicsB = false;
	QMutex m_retainMutex;
	std::vector<RetiredItem<WaveForgeWavetableBank>> m_retiredBanks;
	std::vector<RetiredItem<WaveForgeGranularSample>> m_retiredGranulars;
	std::vector<RetiredItem<WaveForgeTransientSample>> m_retiredTransients;
	std::vector<RetiredItem<WaveForgeTuningTable>> m_retiredTunings;
	std::vector<RetiredItem<WaveForgeSeqCurve>> m_retiredSeqCurves;
	std::atomic<uint64_t> m_rtRenderEpoch{0};

	// Expressive MIDI CC1 / Aftertouch atomics (RT-safe)
	std::atomic<float> m_midiModWheel{0.0f};
	std::atomic<float> m_midiAftertouch{0.0f};

	// Wait-free bounded MPSC note event queue (safe across parallel worker threads + MIDI thread)
	std::array<EventSlot, kQueueCap> m_eventQueue{};
	std::atomic<size_t> m_eventWritePos{0};
	std::atomic<size_t> m_eventReadPos{0};
	std::atomic<uint32_t> m_nextVoiceTag{1};

	// Live mic capture ring buffer
	std::array<float, kMicRingSize> m_micRing{};
	std::atomic<size_t> m_micWrite{0};

	// Mutation RNG & Undo snapshot
	uint32_t m_mutateRng = 0x3C6EF372u;
	QString m_preMutateXml;

	WaveForgeDsp m_dsp;
};

} // namespace lmms

#endif // OPENLOOPS_WAVEFORGE_H
