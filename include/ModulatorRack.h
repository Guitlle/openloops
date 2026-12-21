/*
 * ModulatorRack.h - Bitwig-style RT-safe inline per-track Modulator Engine & Router
 *
 * Supports stackable LFO, Macro Knob, Audio Envelope Follower (self or mixer
 * sidechain), Step Sequencer, and Random/S&H modulators with additive bipolar
 * multi-target routing, live scope buffers, CLAP_EVENT_PARAM_MOD forwarding,
 * Global 100-Step Undo/Redo, and .olp XML persistence.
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

#ifndef OPENLOOPS_MODULATOR_RACK_H
#define OPENLOOPS_MODULATOR_RACK_H

#include <array>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <vector>

#include <QDomDocument>
#include <QDomElement>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>
#include <QTimer>

#include "LmmsTypes.h"
#include "lmms_export.h"

namespace lmms
{

class AutomatableModel;
class InstrumentTrack;

enum class ModulatorType : int
{
	Lfo = 0,
	Macro = 1,
	EnvFollower = 2,
	StepSeq = 3,
	Random = 4,
	Count
};

enum class ModLfoWaveform : int
{
	Sine = 0,
	Triangle = 1,
	SawUp = 2,
	SawDown = 3,
	Square = 4,
	SampleAndHold = 5,
	Count
};

struct LMMS_EXPORT ModulatorConfig
{
	uint32_t id = 0;
	ModulatorType type = ModulatorType::Lfo;
	bool enabled = true;
	QString name;

	// LFO / StepSeq / Random timing
	bool tempoSync = true;
	int syncRateIndex = 3;          // 0=1/32, 1=1/16, 2=1/8, 3=1/4, 4=1/2, 5=1Bar, 6=2Bars, 7=4Bars, 8=8Bars
	float freeHz = 1.0f;            // 0.05..30.0 Hz when tempoSync == false
	float phaseDeg = 0.0f;          // 0..360 degrees
	float smooth = 0.05f;           // 0..1 one-pole smoothing
	bool bipolar = true;            // true: -1..+1, false: 0..+1
	bool noteRetrigger = false;     // reset phase/step on track note trigger

	// LFO specific
	ModLfoWaveform waveform = ModLfoWaveform::Sine;

	// Macro specific (0..1)
	float macroValue = 0.0f;

	// Envelope Follower specific
	int envSourceChannel = -1;      // -1 = this track's own output, 0 = Master, 1..N = Mixer channel
	float envAttackMs = 10.0f;      // 1..500 ms
	float envReleaseMs = 150.0f;    // 5..2000 ms
	float envGain = 1.5f;           // 0.25..4.0x sensitivity
	bool envInvert = false;         // invert/duck polarity

	// Step Sequencer specific
	int stepCount = 8;              // 2..16
	std::array<float, 16> stepValues = {
		1.0f, 0.25f, 0.75f, 0.0f, 0.85f, 0.35f, 0.6f, 0.1f,
		1.0f, 0.25f, 0.75f, 0.0f, 0.85f, 0.35f, 0.6f, 0.1f
	};

	// Random / S&H specific
	uint32_t randomSeed = 1337u;
};

struct LMMS_EXPORT ModulatorRoute
{
	uint32_t modId = 0;
	jo_id_t savedTargetId = 0;
	QString savedTargetParam;
	QPointer<AutomatableModel> target;
	float depth = 0.35f;            // bipolar -1.0..+1.0 (normalized fraction of target range)
	QString targetLabel;
};

//! Per-track RT-safe stackable modulator rack (Bitwig-style inline modulators)
class LMMS_EXPORT ModulatorRack : public QObject
{
	Q_OBJECT
public:
	static constexpr size_t kMaxModulators = 8;
	static constexpr size_t kMaxRoutes = 64;
	static constexpr size_t kScopeSamples = 32;

	explicit ModulatorRack(QObject* parent = nullptr);
	~ModulatorRack() override;

	static QString typeName(ModulatorType type);
	static QString typeKey(ModulatorType type);
	static ModulatorType typeFromKey(const QString& key);
	static QStringList syncRateNames();
	static double syncRateBeats(int index);
	static QStringList waveformNames();

	const std::vector<ModulatorConfig>& modulators() const { return m_modulators; }
	const std::vector<ModulatorRoute>& routes() const { return m_routes; }
	size_t modulatorCount() const { return m_modulators.size(); }
	size_t routeCount() const { return m_routes.size(); }
	bool isEmpty() const { return m_modulators.empty(); }

	int indexOfModulator(uint32_t modId) const;
	const ModulatorConfig* findModulator(uint32_t modId) const;

	// Main-thread mutators (all undoable via ProjectJournal when parented)
	uint32_t addModulator(ModulatorType type);
	uint32_t addModulator(const ModulatorConfig& config);
	bool removeModulator(size_t index);
	bool removeModulatorById(uint32_t modId);
	bool setModulatorConfig(size_t index, const ModulatorConfig& config, bool recordUndoStep = true);
	bool setModulatorEnabled(size_t index, bool enabled);
	bool setMacroValue(uint32_t modId, float value, bool recordUndoStep = false);
	void clear(bool recordUndoStep = true);

	// Target routing (bipolar -1.0..+1.0)
	bool setRoute(uint32_t modId, AutomatableModel* target, float depth, bool recordUndoStep = true);
	bool removeRoute(uint32_t modId, AutomatableModel* target, bool recordUndoStep = true);
	void removeRoutesForTarget(AutomatableModel* target, bool recordUndoStep = true);
	float routeDepth(uint32_t modId, const AutomatableModel* target) const;
	bool hasRoute(uint32_t modId, const AutomatableModel* target) const;
	std::vector<ModulatorRoute> routesForModulator(uint32_t modId) const;

	// Live GUI telemetry (lock-free atomic reads)
	float liveOutput(size_t index) const noexcept;
	void copyLiveScope(size_t index, std::array<float, kScopeSamples>& out) const noexcept;

	// Serialization (.olp XML)
	void saveSettings(QDomDocument& doc, QDomElement& parent) const;
	void loadSettings(const QDomElement& element);
	void resolveTargetIds();

	// Two-phase model teardown called by ModulationRouter::unregisterModel():
	//   1. detachDestroyedModelRt() runs under m_registryMutex -> m_rtMutex (zero signals, race-free)
	//   2. detachDestroyedModelUi() runs outside m_registryMutex (updates m_routes & emits rackChanged)
	void detachDestroyedModelRt(AutomatableModel* model) noexcept;
	void detachDestroyedModelUi(AutomatableModel* model);
	InstrumentTrack* ownerTrack() const noexcept { return m_ownerTrack; }

	// Called by ModulationRouter on the audio thread (zero allocations, try_lock)
	struct TargetAccum
	{
		AutomatableModel* model = nullptr;
		float offset = 0.0f;
		float minExtent = 0.0f;
		float maxExtent = 0.0f;
	};
	void processPeriodRt(
		f_cnt_t frames,
		double bpm,
		sample_rate_t sampleRate,
		float trackAudioPeak,
		uint32_t noteTriggerCounter,
		TargetAccum* accumBuf,
		size_t& accumCount,
		size_t accumCapacity) noexcept;

signals:
	void rackChanged();

private:
	struct RtModulator
	{
		ModulatorConfig config;
		double phase = 0.0;
		float smoothed = 0.0f;
		float envLevel = 0.0f;
		float heldRandom = 0.0f;
		float targetRandom = 0.0f;
		uint32_t rngState = 1337u;
		uint32_t lastNoteTrigger = 0;
		int lastStepIndex = -1;
	};

	struct RtRoute
	{
		uint8_t modIndex = 0;
		AutomatableModel* target = nullptr;
		float depth = 0.0f;
		bool bipolar = true;
	};

	struct UndoSnapshot
	{
		std::vector<ModulatorConfig> modulators;
		std::vector<ModulatorRoute> routes;
	};

	static ModulatorConfig sanitizeConfig(const ModulatorConfig& cfg);
	static QString buildTargetLabel(const AutomatableModel* target);
	UndoSnapshot captureSnapshot() const;
	void restoreSnapshot(const UndoSnapshot& snap);
	void recordUndo(const QString& label, UndoSnapshot before);
	void syncConfigToRt(bool resetRuntime);

	InstrumentTrack* m_ownerTrack = nullptr;
	std::vector<ModulatorConfig> m_modulators;
	std::vector<ModulatorRoute> m_routes;
	uint32_t m_nextModId = 1;

	// Audio-thread state (guarded by m_rtMutex; RT uses try_to_lock)
	mutable std::mutex m_rtMutex;
	std::array<RtModulator, kMaxModulators> m_rtMods{};
	size_t m_rtModCount = 0;
	std::array<RtRoute, kMaxRoutes> m_rtRoutes{};
	size_t m_rtRouteCount = 0;

	// Lock-free telemetry for 30fps GUI scope drawing
	std::array<std::atomic<float>, kMaxModulators> m_liveOutputs{};
	std::array<std::array<std::atomic<float>, kScopeSamples>, kMaxModulators> m_liveScopes{};
	std::array<std::atomic<uint32_t>, kMaxModulators> m_scopeWriteIdx{};
};

//! Global modulation engine coordinator & Bitwig-style Mapping Mode controller
class LMMS_EXPORT ModulationRouter : public QObject
{
	Q_OBJECT
public:
	static ModulationRouter* instance();

	void registerRack(ModulatorRack* rack);
	void unregisterRack(ModulatorRack* rack);
	void unregisterModel(AutomatableModel* model);
	void resolveAllTargets();
	void clearAllModulationStates();

	// Called once per audio period on the audio thread (zero allocations)
	void processAllPeriods(f_cnt_t frames, double bpm, sample_rate_t sampleRate) noexcept;

	// Bitwig-style Mod Mapping Mode ("⊕" button on any modulator)
	void beginMapping(ModulatorRack* rack, uint32_t modId);
	void endMapping();
	bool isMapping() const
	{
		return !m_mappingRack.isNull()
			&& m_mappingModId != 0
			&& m_mappingRack->findModulator(m_mappingModId) != nullptr;
	}
	ModulatorRack* mappingRack() const { return m_mappingRack.data(); }
	uint32_t mappingModId() const { return m_mappingModId; }
	QString mappingModName() const;

	//! Map or adjust depth on target while Mapping Mode is active (returns true if handled)
	bool applyMappingToModel(AutomatableModel* target, float depth, bool recordUndoStep = true);
	//! Called by ClapControlBase when user tweaks a parameter inside a native CLAP GUI
	void notifyModelTweaked(AutomatableModel* target);
	//! Clear all routes targeting a model across all racks
	void clearAllRoutesForTarget(AutomatableModel* target);
	bool hasAnyRoutesForTarget(const AutomatableModel* target) const;

	void updateVisualTimerState();
	void notifyVisualRepaint();

signals:
	void mappingChanged();
	void modulationVisualTick();

private:
	explicit ModulationRouter(QObject* parent = nullptr);
	~ModulationRouter() override;

	static constexpr size_t kMaxActiveTargets = 512;

	mutable std::mutex m_registryMutex;
	std::vector<ModulatorRack*> m_racks;
	std::atomic<bool> m_hasAnyRoutes{false};

	// Audio-thread scratch buffers (preallocated, zero RT allocations)
	std::array<ModulatorRack::TargetAccum, kMaxActiveTargets> m_rtAccum{};
	std::array<AutomatableModel*, kMaxActiveTargets> m_prevActiveTargets{};
	std::atomic<size_t> m_prevActiveCount{0};

	QPointer<ModulatorRack> m_mappingRack;
	uint32_t m_mappingModId = 0;
	QTimer m_visualTimer;
};

} // namespace lmms

#endif // OPENLOOPS_MODULATOR_RACK_H
