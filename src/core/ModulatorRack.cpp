/*
 * ModulatorRack.cpp - Bitwig-style RT-safe inline per-track Modulator Engine & Router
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

#include "ModulatorRack.h"

#include <algorithm>
#include <cmath>
#include <numbers>

#include <QCoreApplication>
#include <QThread>

#include "AudioEngine.h"
#include "AutomatableModel.h"
#include "Effect.h"
#include "EffectChain.h"
#include "Engine.h"
#include "Instrument.h"
#include "InstrumentTrack.h"
#include "InteractionModeManager.h"
#include "Mixer.h"
#include "ParamPath.h"
#include "ProjectJournal.h"
#include "Song.h"

namespace lmms
{

namespace
{

uint32_t xorshift32(uint32_t& state) noexcept
{
	uint32_t x = state ? state : 0x9E3779B9u;
	x ^= x << 13;
	x ^= x >> 17;
	x ^= x << 5;
	state = x;
	return x;
}

float randUnitBipolar(uint32_t& state) noexcept
{
	const uint32_t r = xorshift32(state);
	const float u = static_cast<float>(r & 0x00FFFFFFu) / static_cast<float>(0x01000000u);
	return (u * 2.0f) - 1.0f;
}

float evalLfoWave(ModLfoWaveform wf, double phase01, float heldRandom) noexcept
{
	const double p = phase01 - std::floor(phase01);
	switch (wf)
	{
		case ModLfoWaveform::Sine:
			return static_cast<float>(std::sin(p * 2.0 * std::numbers::pi));
		case ModLfoWaveform::Triangle:
			if (p < 0.25) { return static_cast<float>(p * 4.0); }
			if (p < 0.75) { return static_cast<float>(2.0 - p * 4.0); }
			return static_cast<float>(p * 4.0 - 4.0);
		case ModLfoWaveform::SawUp:
			return static_cast<float>(p * 2.0 - 1.0);
		case ModLfoWaveform::SawDown:
			return static_cast<float>(1.0 - p * 2.0);
		case ModLfoWaveform::Square:
			return p < 0.5 ? 1.0f : -1.0f;
		case ModLfoWaveform::SampleAndHold:
			return heldRandom;
		default:
			return 0.0f;
	}
}

void accumulateTarget(
	ModulatorRack::TargetAccum* buf,
	size_t& count,
	size_t capacity,
	AutomatableModel* model,
	float offset,
	float minExt,
	float maxExt) noexcept
{
	if (!model) { return; }
	for (size_t i = 0; i < count; ++i)
	{
		if (buf[i].model == model)
		{
			buf[i].offset += offset;
			buf[i].minExtent += minExt;
			buf[i].maxExtent += maxExt;
			return;
		}
	}
	if (count < capacity)
	{
		buf[count++] = ModulatorRack::TargetAccum{model, offset, minExt, maxExt};
	}
}

} // namespace

// ============================================================================
// ModulatorRack
// ============================================================================

ModulatorRack::ModulatorRack(QObject* parent)
	: QObject(parent)
	, m_ownerTrack(qobject_cast<InstrumentTrack*>(parent))
{
	for (size_t i = 0; i < kMaxModulators; ++i)
	{
		m_liveOutputs[i].store(0.0f, std::memory_order_relaxed);
		m_scopeWriteIdx[i].store(0, std::memory_order_relaxed);
		for (auto& s : m_liveScopes[i])
		{
			s.store(0.0f, std::memory_order_relaxed);
		}
	}
	ModulationRouter::instance()->registerRack(this);
}

ModulatorRack::~ModulatorRack()
{
	if (auto* router = ModulationRouter::instance())
	{
		if (router->mappingRack() == this)
		{
			router->endMapping();
		}
		router->unregisterRack(this);
	}
	// Clear modulation offsets on any models we were driving
	for (const auto& r : m_routes)
	{
		if (r.target)
		{
			r.target->clearModulationState();
		}
	}
}

QString ModulatorRack::typeName(ModulatorType type)
{
	switch (type)
	{
		case ModulatorType::Lfo: return tr("LFO");
		case ModulatorType::Macro: return tr("Macro");
		case ModulatorType::EnvFollower: return tr("Env Follower");
		case ModulatorType::StepSeq: return tr("Step Seq");
		case ModulatorType::Random: return tr("Random");
		default: return tr("Modulator");
	}
}

QString ModulatorRack::typeKey(ModulatorType type)
{
	switch (type)
	{
		case ModulatorType::Lfo: return QStringLiteral("lfo");
		case ModulatorType::Macro: return QStringLiteral("macro");
		case ModulatorType::EnvFollower: return QStringLiteral("env_follower");
		case ModulatorType::StepSeq: return QStringLiteral("step");
		case ModulatorType::Random: return QStringLiteral("random");
		default: return QStringLiteral("lfo");
	}
}

ModulatorType ModulatorRack::typeFromKey(const QString& key)
{
	const QString k = key.trimmed().toLower();
	if (k == QStringLiteral("macro") || k == QStringLiteral("knob")) { return ModulatorType::Macro; }
	if (k == QStringLiteral("env_follower") || k == QStringLiteral("env") || k == QStringLiteral("follower") || k == QStringLiteral("sidechain"))
	{
		return ModulatorType::EnvFollower;
	}
	if (k == QStringLiteral("step") || k == QStringLiteral("step_seq") || k == QStringLiteral("stepseq"))
	{
		return ModulatorType::StepSeq;
	}
	if (k == QStringLiteral("random") || k == QStringLiteral("rand") || k == QStringLiteral("sh") || k == QStringLiteral("s&h"))
	{
		return ModulatorType::Random;
	}
	return ModulatorType::Lfo;
}

QStringList ModulatorRack::syncRateNames()
{
	return {
		QStringLiteral("1/32"),
		QStringLiteral("1/16"),
		QStringLiteral("1/8"),
		QStringLiteral("1/4"),
		QStringLiteral("1/2"),
		QStringLiteral("1 Bar"),
		QStringLiteral("2 Bars"),
		QStringLiteral("4 Bars"),
		QStringLiteral("8 Bars")
	};
}

double ModulatorRack::syncRateBeats(int index)
{
	static constexpr std::array<double, 9> kBeats = {
		0.125, 0.25, 0.5, 1.0, 2.0, 4.0, 8.0, 16.0, 32.0
	};
	return kBeats[static_cast<size_t>(std::clamp(index, 0, static_cast<int>(kBeats.size()) - 1))];
}

QStringList ModulatorRack::waveformNames()
{
	return {
		tr("Sine"),
		tr("Triangle"),
		tr("Saw Up"),
		tr("Saw Down"),
		tr("Square"),
		tr("S&H")
	};
}

ModulatorConfig ModulatorRack::sanitizeConfig(const ModulatorConfig& cfg)
{
	ModulatorConfig c = cfg;
	const int typeInt = std::clamp(static_cast<int>(c.type), 0, static_cast<int>(ModulatorType::Count) - 1);
	c.type = static_cast<ModulatorType>(typeInt);
	c.syncRateIndex = std::clamp(c.syncRateIndex, 0, 8);
	c.freeHz = std::clamp(c.freeHz, 0.05f, 30.0f);
	c.phaseDeg = std::clamp(c.phaseDeg, 0.0f, 360.0f);
	c.smooth = std::clamp(c.smooth, 0.0f, 1.0f);
	c.waveform = static_cast<ModLfoWaveform>(
		std::clamp(static_cast<int>(c.waveform), 0, static_cast<int>(ModLfoWaveform::Count) - 1));
	c.macroValue = std::clamp(c.macroValue, 0.0f, 1.0f);
	c.envSourceChannel = std::max(-1, c.envSourceChannel);
	c.envAttackMs = std::clamp(c.envAttackMs, 1.0f, 500.0f);
	c.envReleaseMs = std::clamp(c.envReleaseMs, 5.0f, 2000.0f);
	c.envGain = std::clamp(c.envGain, 0.25f, 4.0f);
	c.stepCount = std::clamp(c.stepCount, 2, 16);
	for (float& s : c.stepValues)
	{
		s = std::clamp(s, 0.0f, 1.0f);
	}
	if (c.randomSeed == 0) { c.randomSeed = 1337u; }
	return c;
}

QString ModulatorRack::buildTargetLabel(const AutomatableModel* target)
{
	if (!target) { return tr("Parameter"); }
	const QString pname = target->displayName().trimmed();
	QString parentName;
	if (auto* pm = target->parentModel())
	{
		parentName = pm->displayName().trimmed();
	}
	if (!parentName.isEmpty() && !pname.isEmpty() && parentName != pname)
	{
		return QStringLiteral("%1: %2").arg(parentName, pname);
	}
	return pname.isEmpty() ? tr("Parameter") : pname;
}

int ModulatorRack::indexOfModulator(uint32_t modId) const
{
	for (size_t i = 0; i < m_modulators.size(); ++i)
	{
		if (m_modulators[i].id == modId) { return static_cast<int>(i); }
	}
	return -1;
}

const ModulatorConfig* ModulatorRack::findModulator(uint32_t modId) const
{
	const int idx = indexOfModulator(modId);
	return idx >= 0 ? &m_modulators[static_cast<size_t>(idx)] : nullptr;
}

ModulatorRack::UndoSnapshot ModulatorRack::captureSnapshot() const
{
	return UndoSnapshot{m_modulators, m_routes};
}

void ModulatorRack::restoreSnapshot(const UndoSnapshot& snap)
{
	// Clear modulation on targets that are no longer routed
	for (const auto& r : m_routes)
	{
		if (r.target) { r.target->clearModulationState(); }
	}
	m_modulators = snap.modulators;
	m_routes = snap.routes;
	resolveTargetIds();
	std::erase_if(m_routes, [](const ModulatorRoute& r) {
		return r.target.isNull() && r.savedTargetId == 0 && r.savedTargetParam.isEmpty();
	});
	if (auto* router = ModulationRouter::instance();
		router && router->mappingRack() == this && !findModulator(router->mappingModId()))
	{
		router->endMapping();
	}
	syncConfigToRt(false);
	if (auto* router = ModulationRouter::instance())
	{
		router->updateVisualTimerState();
		router->notifyVisualRepaint();
	}
	emit rackChanged();
}

void ModulatorRack::recordUndo(const QString& label, UndoSnapshot before)
{
	if (!parent()) { return; }
	auto* journal = Engine::projectJournal();
	if (!journal || !journal->isJournalling() || journal->isApplyingHistory())
	{
		return;
	}

	QString fullLabel = label;
	if (auto* trk = qobject_cast<InstrumentTrack*>(parent()))
	{
		if (!trk->name().isEmpty())
		{
			fullLabel = QStringLiteral("%1 — %2").arg(label, trk->name());
		}
	}

	QPointer<ModulatorRack> self(this);
	UndoSnapshot after = captureSnapshot();
	journal->pushCommand(
		fullLabel,
		[self, before = std::move(before)]() {
			if (!self) { return; }
			self->restoreSnapshot(before);
		},
		[self, after = std::move(after)]() {
			if (!self) { return; }
			self->restoreSnapshot(after);
		},
		QStringLiteral("Mod"));
}

uint32_t ModulatorRack::addModulator(ModulatorType type)
{
	ModulatorConfig cfg;
	cfg.type = type;
	if (type == ModulatorType::Macro || type == ModulatorType::EnvFollower)
	{
		cfg.bipolar = false;
	}
	else if (type == ModulatorType::StepSeq)
	{
		cfg.bipolar = false;
		cfg.syncRateIndex = 1; // 1/16 default for rhythmic step modulation
	}
	else if (type == ModulatorType::Random)
	{
		cfg.smooth = 0.65f;
		cfg.syncRateIndex = 2; // 1/8
	}
	return addModulator(cfg);
}

uint32_t ModulatorRack::addModulator(const ModulatorConfig& config)
{
	if (m_modulators.size() >= kMaxModulators) { return 0; }
	UndoSnapshot before = captureSnapshot();
	ModulatorConfig sanitized = sanitizeConfig(config);
	sanitized.id = m_nextModId++;
	if (sanitized.name.trimmed().isEmpty())
	{
		int countOfType = 1;
		for (const auto& m : m_modulators)
		{
			if (m.type == sanitized.type) { ++countOfType; }
		}
		sanitized.name = QStringLiteral("%1 %2").arg(typeName(sanitized.type)).arg(countOfType);
	}
	m_modulators.push_back(sanitized);
	syncConfigToRt(false);
	recordUndo(tr("Add Modulator: %1").arg(sanitized.name), std::move(before));
	if (auto* router = ModulationRouter::instance()) { router->updateVisualTimerState(); }
	emit rackChanged();
	return sanitized.id;
}

bool ModulatorRack::removeModulator(size_t index)
{
	if (index >= m_modulators.size()) { return false; }
	UndoSnapshot before = captureSnapshot();
	const uint32_t modId = m_modulators[index].id;
	const QString modName = m_modulators[index].name;

	if (auto* router = ModulationRouter::instance();
		router && router->mappingRack() == this && router->mappingModId() == modId)
	{
		router->endMapping();
	}

	// Clear modulation on any targets formerly driven by this modulator
	for (const auto& r : m_routes)
	{
		if (r.modId == modId && r.target)
		{
			r.target->clearModulationState();
		}
	}

	m_routes.erase(
		std::remove_if(m_routes.begin(), m_routes.end(),
			[modId](const ModulatorRoute& r) { return r.modId == modId; }),
		m_routes.end());
	m_modulators.erase(m_modulators.begin() + static_cast<ptrdiff_t>(index));
	syncConfigToRt(false);
	recordUndo(tr("Remove Modulator: %1").arg(modName), std::move(before));
	if (auto* router = ModulationRouter::instance())
	{
		router->updateVisualTimerState();
		router->notifyVisualRepaint();
	}
	emit rackChanged();
	return true;
}

bool ModulatorRack::removeModulatorById(uint32_t modId)
{
	const int idx = indexOfModulator(modId);
	return idx >= 0 ? removeModulator(static_cast<size_t>(idx)) : false;
}

bool ModulatorRack::setModulatorConfig(size_t index, const ModulatorConfig& config, bool recordUndoStep)
{
	if (index >= m_modulators.size()) { return false; }
	UndoSnapshot before = recordUndoStep ? captureSnapshot() : UndoSnapshot{};
	ModulatorConfig sanitized = sanitizeConfig(config);
	sanitized.id = m_modulators[index].id;
	sanitized.type = m_modulators[index].type;
	if (sanitized.name.trimmed().isEmpty())
	{
		sanitized.name = m_modulators[index].name;
	}
	m_modulators[index] = sanitized;
	syncConfigToRt(false);
	if (recordUndoStep)
	{
		recordUndo(tr("Edit Modulator: %1").arg(sanitized.name), std::move(before));
	}
	emit rackChanged();
	return true;
}

bool ModulatorRack::setModulatorEnabled(size_t index, bool enabled)
{
	if (index >= m_modulators.size()) { return false; }
	if (m_modulators[index].enabled == enabled) { return true; }
	UndoSnapshot before = captureSnapshot();
	const QString modName = m_modulators[index].name;
	m_modulators[index].enabled = enabled;
	syncConfigToRt(false);
	recordUndo(enabled ? tr("Enable Modulator: %1").arg(modName) : tr("Bypass Modulator: %1").arg(modName),
		std::move(before));
	if (auto* router = ModulationRouter::instance()) { router->notifyVisualRepaint(); }
	emit rackChanged();
	return true;
}

bool ModulatorRack::setMacroValue(uint32_t modId, float value, bool recordUndoStep)
{
	const int idx = indexOfModulator(modId);
	if (idx < 0) { return false; }
	const float clamped = std::clamp(value, 0.0f, 1.0f);
	if (std::abs(m_modulators[static_cast<size_t>(idx)].macroValue - clamped) < 1e-5f)
	{
		return true;
	}
	UndoSnapshot before = recordUndoStep ? captureSnapshot() : UndoSnapshot{};
	m_modulators[static_cast<size_t>(idx)].macroValue = clamped;
	syncConfigToRt(false);
	if (recordUndoStep)
	{
		recordUndo(tr("Adjust %1").arg(m_modulators[static_cast<size_t>(idx)].name), std::move(before));
	}
	return true;
}

void ModulatorRack::clear(bool recordUndoStep)
{
	if (auto* router = ModulationRouter::instance(); router && router->mappingRack() == this)
	{
		router->endMapping();
	}
	if (m_modulators.empty() && m_routes.empty()) { return; }
	UndoSnapshot before = recordUndoStep ? captureSnapshot() : UndoSnapshot{};
	for (const auto& r : m_routes)
	{
		if (r.target) { r.target->clearModulationState(); }
	}
	m_modulators.clear();
	m_routes.clear();
	syncConfigToRt(true);
	if (recordUndoStep)
	{
		recordUndo(tr("Clear Modulators"), std::move(before));
	}
	if (auto* router = ModulationRouter::instance())
	{
		router->updateVisualTimerState();
		router->notifyVisualRepaint();
	}
	emit rackChanged();
}

bool ModulatorRack::setRoute(uint32_t modId, AutomatableModel* target, float depth, bool recordUndoStep)
{
	const int modIdx = indexOfModulator(modId);
	if (modIdx < 0 || !target) { return false; }

	const float clamped = std::clamp(depth, -1.0f, 1.0f);
	if (std::abs(clamped) < 0.005f)
	{
		return removeRoute(modId, target, recordUndoStep);
	}

	auto* track = qobject_cast<InstrumentTrack*>(parent());
	const QString relPath = track ? ParamPath::relativeToTrack(track, target) : QString();
	const QString canonPath = relPath.isEmpty() ? ParamPath::canonicalPath(target) : QString();
	const QString paramKey = !relPath.isEmpty()
		? relPath
		: (!canonPath.isEmpty()
			? canonPath
			: (!target->paramKey().isEmpty() ? target->paramKey() : target->displayName().trimmed()));

	UndoSnapshot before = recordUndoStep ? captureSnapshot() : UndoSnapshot{};
	bool updated = false;
	for (auto& r : m_routes)
	{
		if (r.modId == modId && r.target == target)
		{
			if (std::abs(r.depth - clamped) < 1e-4f) { return true; }
			r.depth = clamped;
			r.savedTargetId = target->id();
			r.savedTargetParam = paramKey;
			r.targetLabel = buildTargetLabel(target);
			updated = true;
			break;
		}
	}
	if (!updated)
	{
		if (m_routes.size() >= kMaxRoutes) { return false; }
		ModulatorRoute r;
		r.modId = modId;
		r.savedTargetId = target->id();
		r.savedTargetParam = paramKey;
		r.target = target;
		r.depth = clamped;
		r.targetLabel = buildTargetLabel(target);
		m_routes.push_back(std::move(r));
	}

	syncConfigToRt(false);
	if (recordUndoStep)
	{
		const QString modName = m_modulators[static_cast<size_t>(modIdx)].name;
		recordUndo(
			tr("Modulate %1 ← %2 (%3%)")
				.arg(buildTargetLabel(target), modName)
				.arg(static_cast<int>(std::lround(clamped * 100.0f))),
			std::move(before));
	}
	if (auto* router = ModulationRouter::instance())
	{
		router->updateVisualTimerState();
		router->notifyVisualRepaint();
	}
	emit rackChanged();
	return true;
}

bool ModulatorRack::removeRoute(uint32_t modId, AutomatableModel* target, bool recordUndoStep)
{
	if (!target) { return false; }
	auto it = std::find_if(m_routes.begin(), m_routes.end(),
		[modId, target](const ModulatorRoute& r) { return r.modId == modId && r.target == target; });
	if (it == m_routes.end()) { return false; }

	UndoSnapshot before = recordUndoStep ? captureSnapshot() : UndoSnapshot{};
	const QString tLabel = it->targetLabel;
	m_routes.erase(it);
	target->clearModulationState();
	syncConfigToRt(false);
	if (recordUndoStep)
	{
		recordUndo(tr("Unmap Modulation: %1").arg(tLabel), std::move(before));
	}
	if (auto* router = ModulationRouter::instance())
	{
		router->updateVisualTimerState();
		router->notifyVisualRepaint();
	}
	emit rackChanged();
	return true;
}

void ModulatorRack::removeRoutesForTarget(AutomatableModel* target, bool recordUndoStep)
{
	if (!target) { return; }
	const bool any = std::any_of(m_routes.begin(), m_routes.end(),
		[target](const ModulatorRoute& r) { return r.target == target; });
	if (!any) { return; }

	UndoSnapshot before = recordUndoStep ? captureSnapshot() : UndoSnapshot{};
	m_routes.erase(
		std::remove_if(m_routes.begin(), m_routes.end(),
			[target](const ModulatorRoute& r) { return r.target == target; }),
		m_routes.end());
	target->clearModulationState();
	syncConfigToRt(false);
	if (recordUndoStep)
	{
		recordUndo(tr("Clear Modulations: %1").arg(buildTargetLabel(target)), std::move(before));
	}
	if (auto* router = ModulationRouter::instance())
	{
		router->updateVisualTimerState();
		router->notifyVisualRepaint();
	}
	emit rackChanged();
}

float ModulatorRack::routeDepth(uint32_t modId, const AutomatableModel* target) const
{
	if (!target) { return 0.0f; }
	for (const auto& r : m_routes)
	{
		if (r.modId == modId && r.target == target) { return r.depth; }
	}
	return 0.0f;
}

bool ModulatorRack::hasRoute(uint32_t modId, const AutomatableModel* target) const
{
	if (!target) { return false; }
	for (const auto& r : m_routes)
	{
		if (r.modId == modId && r.target == target) { return true; }
	}
	return false;
}

std::vector<ModulatorRoute> ModulatorRack::routesForModulator(uint32_t modId) const
{
	std::vector<ModulatorRoute> out;
	for (const auto& r : m_routes)
	{
		if (r.modId == modId && r.target)
		{
			out.push_back(r);
		}
	}
	return out;
}

float ModulatorRack::liveOutput(size_t index) const noexcept
{
	if (index >= kMaxModulators) { return 0.0f; }
	return m_liveOutputs[index].load(std::memory_order_relaxed);
}

void ModulatorRack::copyLiveScope(size_t index, std::array<float, kScopeSamples>& out) const noexcept
{
	out.fill(0.0f);
	if (index >= kMaxModulators) { return; }
	const uint32_t head = m_scopeWriteIdx[index].load(std::memory_order_relaxed);
	for (size_t i = 0; i < kScopeSamples; ++i)
	{
		const size_t pos = (head + i) % kScopeSamples;
		out[i] = m_liveScopes[index][pos].load(std::memory_order_relaxed);
	}
}

void ModulatorRack::detachDestroyedModelRt(AutomatableModel* model) noexcept
{
	if (!model) { return; }
	std::lock_guard<std::mutex> lock(m_rtMutex);
	size_t write = 0;
	for (size_t i = 0; i < m_rtRouteCount; ++i)
	{
		if (m_rtRoutes[i].target != model)
		{
			m_rtRoutes[write++] = m_rtRoutes[i];
		}
	}
	m_rtRouteCount = write;
}

void ModulatorRack::detachDestroyedModelUi(AutomatableModel* model)
{
	if (!model) { return; }
	bool changed = false;
	for (auto it = m_routes.begin(); it != m_routes.end(); )
	{
		if (it->target.data() == model)
		{
			it = m_routes.erase(it);
			changed = true;
		}
		else
		{
			++it;
		}
	}
	if (changed)
	{
		emit rackChanged();
	}
}

void ModulatorRack::syncConfigToRt(bool resetRuntime)
{
	std::lock_guard<std::mutex> lock(m_rtMutex);

	std::array<RtModulator, kMaxModulators> nextMods{};
	const size_t newModCount = std::min(m_modulators.size(), kMaxModulators);

	for (size_t i = 0; i < newModCount; ++i)
	{
		const ModulatorConfig& cfg = m_modulators[i];
		bool preserved = false;
		if (!resetRuntime)
		{
			for (size_t j = 0; j < m_rtModCount; ++j)
			{
				if (m_rtMods[j].config.id == cfg.id && m_rtMods[j].config.type == cfg.type)
				{
					nextMods[i] = m_rtMods[j];
					const uint32_t prevSeed = nextMods[i].config.randomSeed;
					nextMods[i].config = cfg;
					if (prevSeed != cfg.randomSeed)
					{
						nextMods[i].rngState = cfg.randomSeed;
					}
					preserved = true;
					break;
				}
			}
		}
		if (!preserved)
		{
			nextMods[i] = RtModulator{};
			nextMods[i].config = cfg;
			nextMods[i].rngState = cfg.randomSeed;
			nextMods[i].heldRandom = randUnitBipolar(nextMods[i].rngState);
			nextMods[i].targetRandom = randUnitBipolar(nextMods[i].rngState);
			nextMods[i].smoothed = (cfg.type == ModulatorType::Macro) ? cfg.macroValue : 0.0f;
		}
	}

	m_rtMods = nextMods;
	m_rtModCount = newModCount;

	size_t rCount = 0;
	for (const auto& r : m_routes)
	{
		if (rCount >= kMaxRoutes || !r.target) { continue; }
		int mIdx = -1;
		for (size_t i = 0; i < newModCount; ++i)
		{
			if (m_rtMods[i].config.id == r.modId)
			{
				mIdx = static_cast<int>(i);
				break;
			}
		}
		if (mIdx < 0) { continue; }
		RtRoute rt;
		rt.modIndex = static_cast<uint8_t>(mIdx);
		rt.target = r.target.data();
		rt.depth = r.depth;
		rt.bipolar = m_rtMods[static_cast<size_t>(mIdx)].config.bipolar;
		m_rtRoutes[rCount++] = rt;
	}
	m_rtRouteCount = rCount;
}

void ModulatorRack::processPeriodRt(
	f_cnt_t frames,
	double bpm,
	sample_rate_t sampleRate,
	float trackAudioPeak,
	uint32_t noteTriggerCounter,
	TargetAccum* accumBuf,
	size_t& accumCount,
	size_t accumCapacity) noexcept
{
	std::unique_lock<std::mutex> lock(m_rtMutex, std::try_to_lock);
	if (!lock.owns_lock() || m_rtModCount == 0) { return; }

	const double sr = std::max(1000.0, static_cast<double>(sampleRate));
	const double dtSec = static_cast<double>(std::max<f_cnt_t>(1, frames)) / sr;
	const double safeBpm = std::clamp(bpm, 10.0, 999.0);
	const double beatsPerSec = safeBpm / 60.0;

	std::array<float, kMaxModulators> outputs{};
	std::array<bool, kMaxModulators> isBipolar{};

	for (size_t i = 0; i < m_rtModCount; ++i)
	{
		RtModulator& m = m_rtMods[i];
		const ModulatorConfig& cfg = m.config;
		isBipolar[i] = cfg.bipolar;

		if (!cfg.enabled)
		{
			outputs[i] = 0.0f;
			m_liveOutputs[i].store(0.0f, std::memory_order_relaxed);
			continue;
		}

		const bool noteRetriggered = cfg.noteRetrigger && (noteTriggerCounter != m.lastNoteTrigger);
		m.lastNoteTrigger = noteTriggerCounter;

		float rawOut = 0.0f;
		switch (cfg.type)
		{
			case ModulatorType::Lfo:
			{
				if (noteRetriggered)
				{
					m.phase = 0.0;
					m.heldRandom = randUnitBipolar(m.rngState);
				}
				const double cyclesPerSec = cfg.tempoSync
					? (beatsPerSec / syncRateBeats(cfg.syncRateIndex))
					: static_cast<double>(cfg.freeHz);
				const double prevPhase = m.phase;
				m.phase += cyclesPerSec * dtSec;
				if (m.phase >= 1.0)
				{
					m.phase -= std::floor(m.phase);
					m.heldRandom = randUnitBipolar(m.rngState);
				}
				else if (prevPhase == 0.0 && cfg.waveform == ModLfoWaveform::SampleAndHold)
				{
					m.heldRandom = randUnitBipolar(m.rngState);
				}
				const double pWithOffset = m.phase + static_cast<double>(cfg.phaseDeg) / 360.0;
				const float biVal = evalLfoWave(cfg.waveform, pWithOffset, m.heldRandom);
				rawOut = cfg.bipolar ? biVal : (biVal * 0.5f + 0.5f);
				break;
			}
			case ModulatorType::Macro:
			{
				rawOut = cfg.bipolar ? (cfg.macroValue * 2.0f - 1.0f) : cfg.macroValue;
				break;
			}
			case ModulatorType::EnvFollower:
			{
				float srcPeak = trackAudioPeak;
				if (cfg.envSourceChannel >= 0)
				{
					if (auto* mixer = Engine::mixer();
						mixer && cfg.envSourceChannel < mixer->numChannels())
					{
						if (auto* ch = mixer->mixerChannel(cfg.envSourceChannel))
						{
							srcPeak = std::max(ch->m_peakLeft, ch->m_peakRight);
						}
					}
				}
				const float scaled = std::clamp(srcPeak * cfg.envGain, 0.0f, 1.0f);
				const float tauMs = (scaled > m.envLevel) ? cfg.envAttackMs : cfg.envReleaseMs;
				const float coeff = 1.0f - std::exp(-static_cast<float>(dtSec * 1000.0) / std::max(0.5f, tauMs));
				m.envLevel += coeff * (scaled - m.envLevel);
				const float env = std::clamp(m.envLevel, 0.0f, 1.0f);
				if (cfg.envInvert)
				{
					rawOut = cfg.bipolar ? (1.0f - env * 2.0f) : -env;
				}
				else
				{
					rawOut = cfg.bipolar ? (env * 2.0f - 1.0f) : env;
				}
				break;
			}
			case ModulatorType::StepSeq:
			{
				if (noteRetriggered)
				{
					m.phase = 0.0;
					m.lastStepIndex = -1;
				}
				const double stepsPerSec = cfg.tempoSync
					? (beatsPerSec / syncRateBeats(cfg.syncRateIndex))
					: static_cast<double>(cfg.freeHz * 4.0f);
				m.phase += stepsPerSec * dtSec;
				const int totalSteps = std::clamp(cfg.stepCount, 2, 16);
				if (m.phase >= static_cast<double>(totalSteps))
				{
					m.phase = std::fmod(m.phase, static_cast<double>(totalSteps));
				}
				const int stepIdx = std::clamp(static_cast<int>(m.phase), 0, totalSteps - 1);
				m.lastStepIndex = stepIdx;
				const float stepVal = cfg.stepValues[static_cast<size_t>(stepIdx)];
				rawOut = cfg.bipolar ? (stepVal * 2.0f - 1.0f) : stepVal;
				break;
			}
			case ModulatorType::Random:
			{
				if (noteRetriggered)
				{
					m.phase = 0.0;
					m.heldRandom = m.targetRandom;
					m.targetRandom = randUnitBipolar(m.rngState);
				}
				const double ratePerSec = cfg.tempoSync
					? (beatsPerSec / syncRateBeats(cfg.syncRateIndex))
					: static_cast<double>(cfg.freeHz);
				m.phase += ratePerSec * dtSec;
				if (m.phase >= 1.0)
				{
					m.phase -= std::floor(m.phase);
					m.heldRandom = m.targetRandom;
					m.targetRandom = randUnitBipolar(m.rngState);
				}
				float biVal = m.heldRandom;
				if (cfg.smooth > 0.01f)
				{
					// Smooth cosine interpolation weighted by smooth factor
					const float t = static_cast<float>(0.5 - 0.5 * std::cos(m.phase * std::numbers::pi));
					const float interp = m.heldRandom + (m.targetRandom - m.heldRandom) * t;
					biVal = m.heldRandom + (interp - m.heldRandom) * cfg.smooth;
				}
				rawOut = cfg.bipolar ? biVal : (biVal * 0.5f + 0.5f);
				break;
			}
			default:
				break;
		}

		// Apply optional one-pole smoothing (except Random which already cosine-glides, and EnvFollower which has atk/rel)
		if (cfg.type == ModulatorType::Lfo || cfg.type == ModulatorType::StepSeq || cfg.type == ModulatorType::Macro)
		{
			const float sm = (cfg.type == ModulatorType::Macro) ? 0.15f : cfg.smooth;
			if (sm > 0.001f)
			{
				const float tauSec = 0.002f + sm * sm * 0.12f;
				const float alpha = 1.0f - std::exp(-static_cast<float>(dtSec) / tauSec);
				m.smoothed += alpha * (rawOut - m.smoothed);
				outputs[i] = m.smoothed;
			}
			else
			{
				m.smoothed = rawOut;
				outputs[i] = rawOut;
			}
		}
		else
		{
			m.smoothed = rawOut;
			outputs[i] = rawOut;
		}

		m_liveOutputs[i].store(outputs[i], std::memory_order_relaxed);
		const uint32_t wIdx = m_scopeWriteIdx[i].load(std::memory_order_relaxed);
		m_liveScopes[i][wIdx % kScopeSamples].store(outputs[i], std::memory_order_relaxed);
		m_scopeWriteIdx[i].store(wIdx + 1, std::memory_order_relaxed);
	}

	// Accumulate all active routes onto their targets
	for (size_t r = 0; r < m_rtRouteCount; ++r)
	{
		const RtRoute& rt = m_rtRoutes[r];
		if (!rt.target || rt.modIndex >= m_rtModCount) { continue; }
		const ModulatorConfig& mCfg = m_rtMods[rt.modIndex].config;
		if (!mCfg.enabled) { continue; }

		const float val = outputs[rt.modIndex];
		const float offset = val * rt.depth;
		float minExt = 0.0f;
		float maxExt = 0.0f;
		if (isBipolar[rt.modIndex])
		{
			const float mag = std::abs(rt.depth);
			minExt = -mag;
			maxExt = mag;
		}
		else if (mCfg.type == ModulatorType::EnvFollower && mCfg.envInvert)
		{
			// Unipolar ducking outputs [-1..0]: positive depth ducks downward, negative pushes upward
			if (rt.depth >= 0.0f) { minExt = -rt.depth; }
			else { maxExt = -rt.depth; }
		}
		else
		{
			if (rt.depth >= 0.0f) { maxExt = rt.depth; }
			else { minExt = rt.depth; }
		}
		accumulateTarget(accumBuf, accumCount, accumCapacity, rt.target, offset, minExt, maxExt);
	}
}

void ModulatorRack::saveSettings(QDomDocument& doc, QDomElement& parent) const
{
	if (m_modulators.empty()) { return; }
	QDomElement root = doc.createElement(QStringLiteral("modulators"));
	for (const auto& m : m_modulators)
	{
		QDomElement el = doc.createElement(QStringLiteral("modulator"));
		el.setAttribute(QStringLiteral("id"), static_cast<int>(m.id));
		el.setAttribute(QStringLiteral("type"), typeKey(m.type));
		el.setAttribute(QStringLiteral("enabled"), m.enabled ? 1 : 0);
		el.setAttribute(QStringLiteral("name"), m.name);
		el.setAttribute(QStringLiteral("sync"), m.tempoSync ? 1 : 0);
		el.setAttribute(QStringLiteral("rate"), m.syncRateIndex);
		el.setAttribute(QStringLiteral("hz"), static_cast<double>(m.freeHz));
		el.setAttribute(QStringLiteral("phase"), static_cast<double>(m.phaseDeg));
		el.setAttribute(QStringLiteral("smooth"), static_cast<double>(m.smooth));
		el.setAttribute(QStringLiteral("bipolar"), m.bipolar ? 1 : 0);
		el.setAttribute(QStringLiteral("retrigger"), m.noteRetrigger ? 1 : 0);
		el.setAttribute(QStringLiteral("waveform"), static_cast<int>(m.waveform));
		el.setAttribute(QStringLiteral("macro"), static_cast<double>(m.macroValue));
		el.setAttribute(QStringLiteral("env_src"), m.envSourceChannel);
		el.setAttribute(QStringLiteral("env_atk"), static_cast<double>(m.envAttackMs));
		el.setAttribute(QStringLiteral("env_rel"), static_cast<double>(m.envReleaseMs));
		el.setAttribute(QStringLiteral("env_gain"), static_cast<double>(m.envGain));
		el.setAttribute(QStringLiteral("env_inv"), m.envInvert ? 1 : 0);
		el.setAttribute(QStringLiteral("steps"), m.stepCount);
		el.setAttribute(QStringLiteral("seed"), static_cast<int>(m.randomSeed));

		QStringList stepStrs;
		stepStrs.reserve(16);
		for (float sv : m.stepValues)
		{
			stepStrs.append(QString::number(static_cast<double>(sv), 'f', 3));
		}
		el.setAttribute(QStringLiteral("step_vals"), stepStrs.join(QLatin1Char(',')));

		const auto* ownerTrack = qobject_cast<const InstrumentTrack*>(QObject::parent());
		for (const auto& r : m_routes)
		{
			if (r.modId != m.id) { continue; }
			const jo_id_t rawId = r.target ? r.target->id() : r.savedTargetId;
			QString targetParam = r.savedTargetParam;
			if (r.target)
			{
				const QString relPath = ownerTrack ? ParamPath::relativeToTrack(ownerTrack, r.target.data()) : QString();
				const QString canonPath = relPath.isEmpty() ? ParamPath::canonicalPath(r.target.data()) : QString();
				targetParam = !relPath.isEmpty()
					? relPath
					: (!canonPath.isEmpty()
						? canonPath
						: (!r.target->paramKey().isEmpty() ? r.target->paramKey() : r.target->displayName().trimmed()));
			}
			if (rawId == 0 && targetParam.isEmpty()) { continue; }
			QDomElement rel = doc.createElement(QStringLiteral("route"));
			if (rawId != 0)
			{
				rel.setAttribute(QStringLiteral("target_id"), static_cast<int>(ProjectJournal::idToSave(rawId)));
			}
			if (!targetParam.isEmpty())
			{
				rel.setAttribute(QStringLiteral("target_param"), targetParam);
			}
			rel.setAttribute(QStringLiteral("depth"), static_cast<double>(r.depth));
			rel.setAttribute(QStringLiteral("label"), r.targetLabel);
			el.appendChild(rel);
		}
		root.appendChild(el);
	}
	parent.appendChild(root);
}

void ModulatorRack::loadSettings(const QDomElement& element)
{
	if (auto* router = ModulationRouter::instance(); router && router->mappingRack() == this)
	{
		router->endMapping();
	}
	for (const auto& r : m_routes)
	{
		if (r.target) { r.target->clearModulationState(); }
	}
	m_modulators.clear();
	m_routes.clear();
	m_nextModId = 1;

	QDomElement root = element.tagName() == QStringLiteral("modulators")
		? element
		: element.firstChildElement(QStringLiteral("modulators"));
	if (root.isNull())
	{
		syncConfigToRt(true);
		emit rackChanged();
		return;
	}

	for (QDomElement el = root.firstChildElement(QStringLiteral("modulator"));
		!el.isNull() && m_modulators.size() < kMaxModulators;
		el = el.nextSiblingElement(QStringLiteral("modulator")))
	{
		ModulatorConfig cfg;
		cfg.type = typeFromKey(el.attribute(QStringLiteral("type"), QStringLiteral("lfo")));
		cfg.enabled = el.attribute(QStringLiteral("enabled"), QStringLiteral("1")).toInt() != 0;
		cfg.name = el.attribute(QStringLiteral("name"));
		cfg.tempoSync = el.attribute(QStringLiteral("sync"), QStringLiteral("1")).toInt() != 0;
		cfg.syncRateIndex = el.attribute(QStringLiteral("rate"), QStringLiteral("3")).toInt();
		cfg.freeHz = el.attribute(QStringLiteral("hz"), QStringLiteral("1.0")).toFloat();
		cfg.phaseDeg = el.attribute(QStringLiteral("phase"), QStringLiteral("0.0")).toFloat();
		cfg.smooth = el.attribute(QStringLiteral("smooth"), QStringLiteral("0.05")).toFloat();
		cfg.bipolar = el.attribute(QStringLiteral("bipolar"), QStringLiteral("1")).toInt() != 0;
		cfg.noteRetrigger = el.attribute(QStringLiteral("retrigger"), QStringLiteral("0")).toInt() != 0;
		cfg.waveform = static_cast<ModLfoWaveform>(el.attribute(QStringLiteral("waveform"), QStringLiteral("0")).toInt());
		cfg.macroValue = el.attribute(QStringLiteral("macro"), QStringLiteral("0.0")).toFloat();
		cfg.envSourceChannel = el.attribute(QStringLiteral("env_src"), QStringLiteral("-1")).toInt();
		cfg.envAttackMs = el.attribute(QStringLiteral("env_atk"), QStringLiteral("10.0")).toFloat();
		cfg.envReleaseMs = el.attribute(QStringLiteral("env_rel"), QStringLiteral("150.0")).toFloat();
		cfg.envGain = el.attribute(QStringLiteral("env_gain"), QStringLiteral("1.5")).toFloat();
		cfg.envInvert = el.attribute(QStringLiteral("env_inv"), QStringLiteral("0")).toInt() != 0;
		cfg.stepCount = el.attribute(QStringLiteral("steps"), QStringLiteral("8")).toInt();
		cfg.randomSeed = static_cast<uint32_t>(el.attribute(QStringLiteral("seed"), QStringLiteral("1337")).toInt());

		const QStringList stepStrs = el.attribute(QStringLiteral("step_vals")).split(QLatin1Char(','), Qt::SkipEmptyParts);
		for (int i = 0; i < std::min<int>(16, static_cast<int>(stepStrs.size())); ++i)
		{
			cfg.stepValues[static_cast<size_t>(i)] = stepStrs[i].toFloat();
		}

		cfg = sanitizeConfig(cfg);
		const uint32_t savedId = static_cast<uint32_t>(el.attribute(QStringLiteral("id"), QStringLiteral("0")).toInt());
		cfg.id = savedId > 0 ? savedId : m_nextModId++;
		m_nextModId = std::max(m_nextModId, cfg.id + 1);
		if (cfg.name.isEmpty()) { cfg.name = typeName(cfg.type); }
		m_modulators.push_back(cfg);

		for (QDomElement rel = el.firstChildElement(QStringLiteral("route"));
			!rel.isNull() && m_routes.size() < kMaxRoutes;
			rel = rel.nextSiblingElement(QStringLiteral("route")))
		{
			const jo_id_t savedTarget = static_cast<jo_id_t>(rel.attribute(QStringLiteral("target_id"), QStringLiteral("0")).toInt());
			const QString savedParam = rel.attribute(QStringLiteral("target_param")).trimmed();
			const QString label = rel.attribute(QStringLiteral("label")).trimmed();
			if (savedTarget == 0 && savedParam.isEmpty() && label.isEmpty()) { continue; }
			ModulatorRoute r;
			r.modId = cfg.id;
			r.savedTargetId = savedTarget;
			r.savedTargetParam = savedParam;
			r.depth = std::clamp(rel.attribute(QStringLiteral("depth"), QStringLiteral("0.35")).toFloat(), -1.0f, 1.0f);
			r.targetLabel = label;
			m_routes.push_back(std::move(r));
		}
	}

	resolveTargetIds();
	syncConfigToRt(true);
	if (auto* router = ModulationRouter::instance()) { router->updateVisualTimerState(); }
	emit rackChanged();
}

void ModulatorRack::resolveTargetIds()
{
	auto* journal = Engine::projectJournal();
	auto* track = qobject_cast<InstrumentTrack*>(parent());
	auto findModelByKey = [&](const QString& key) -> AutomatableModel* {
		if (key.isEmpty()) { return nullptr; }
		if (key.startsWith(QLatin1Char('@')))
		{
			if (auto* m = ParamPath::resolve(key)) { return m; }
		}
		if (!track) { return nullptr; }
		if (auto* m = ParamPath::resolveRelativeToTrack(track, key, false))
		{
			return m;
		}
		if (auto* inst = track->instrument()) { ParamPath::ensurePluginKeysDiscovered(inst); }
		if (auto* fxChain = track->audioBusHandle()->effects())
		{
			for (Effect* fx : fxChain->effects()) { ParamPath::ensurePluginKeysDiscovered(fx); }
		}
		const QString lower = key.toLower();
		auto searchSubtree = [&](QObject* rootObj) -> AutomatableModel* {
			if (!rootObj) { return nullptr; }
			const auto models = rootObj->findChildren<AutomatableModel*>();
			for (AutomatableModel* m : models)
			{
				if (!m) { continue; }
				if (!m->paramKey().isEmpty() && m->paramKey().toLower() == lower)
				{
					return m;
				}
			}
			for (AutomatableModel* m : models)
			{
				if (!m) { continue; }
				if (m->displayName().trimmed().toLower() == lower
					|| buildTargetLabel(m).toLower() == lower)
				{
					return m;
				}
			}
			return nullptr;
		};
		if (auto* inst = track->instrument())
		{
			if (auto* m = searchSubtree(inst)) { return m; }
		}
		if (auto* fxChain = track->audioBusHandle()->effects())
		{
			if (auto* m = searchSubtree(fxChain)) { return m; }
		}
		return searchSubtree(track);
	};

	bool anyResolved = false;
	for (auto& r : m_routes)
	{
		// Prefer track-relative ParamPath when savedTargetParam is an explicit hierarchical relative path
		// (e.g. inst.*, fx.<slot>.*, track.*, shaping.*) so Track::clone(), preset loads, and duplicate FX slots
		// always bind deterministically to this track's own parameter rather than a stale/source journal ID.
		const bool isExplicitRelPath = track && !r.savedTargetParam.isEmpty()
			&& (r.savedTargetParam.startsWith(QLatin1String("inst."), Qt::CaseInsensitive)
				|| r.savedTargetParam.startsWith(QLatin1String("fx."), Qt::CaseInsensitive)
				|| r.savedTargetParam.startsWith(QLatin1String("track."), Qt::CaseInsensitive)
				|| r.savedTargetParam.startsWith(QLatin1String("shaping."), Qt::CaseInsensitive));

		if (isExplicitRelPath && (!r.target || ParamPath::relativeToTrack(track, r.target.data()).isEmpty()))
		{
			if (auto* byRel = ParamPath::resolveRelativeToTrack(track, r.savedTargetParam, false))
			{
				r.target = byRel;
				r.savedTargetId = byRel->id();
				if (r.targetLabel.isEmpty()) { r.targetLabel = buildTargetLabel(byRel); }
				anyResolved = true;
			}
		}

		if (!r.target && r.savedTargetId != 0 && journal)
		{
			// Mirror AutomationClip::resolveAllIDs(): freshly loaded XML models have raw saved IDs
			// (without EO_ID_MSB), whereas existing in-memory models have EO_ID_MSB set.
			JournallingObject* jo = journal->journallingObject(r.savedTargetId);
			if (!dynamic_cast<AutomatableModel*>(jo))
			{
				jo = journal->journallingObject(ProjectJournal::idFromSave(r.savedTargetId));
			}
			if (!dynamic_cast<AutomatableModel*>(jo))
			{
				jo = journal->journallingObject(ProjectJournal::idToSave(r.savedTargetId));
			}
			if (auto* m = dynamic_cast<AutomatableModel*>(jo))
			{
				if (!isExplicitRelPath || !ParamPath::relativeToTrack(track, m).isEmpty())
				{
					r.target = m;
					if (r.targetLabel.isEmpty()) { r.targetLabel = buildTargetLabel(m); }
					anyResolved = true;
				}
			}
		}
		if (!r.target)
		{
			AutomatableModel* byParam = findModelByKey(r.savedTargetParam);
			if (!byParam && !r.targetLabel.isEmpty())
			{
				byParam = findModelByKey(r.targetLabel);
			}
			if (byParam)
			{
				r.target = byParam;
				r.savedTargetId = byParam->id();
				if (r.targetLabel.isEmpty()) { r.targetLabel = buildTargetLabel(byParam); }
				anyResolved = true;
			}
		}
	}
	if (anyResolved)
	{
		syncConfigToRt(false);
		if (auto* router = ModulationRouter::instance()) { router->updateVisualTimerState(); }
		emit rackChanged();
	}
}

// ============================================================================
// ModulationRouter
// ============================================================================

namespace
{
std::atomic<bool> s_routerDestroyed{false};
}

ModulationRouter* ModulationRouter::instance()
{
	if (s_routerDestroyed.load(std::memory_order_acquire))
	{
		return nullptr;
	}
	static ModulationRouter s_router;
	return &s_router;
}

ModulationRouter::ModulationRouter(QObject* parent)
	: QObject(parent)
{
	m_visualTimer.setInterval(33); // ~30 fps for live knob modulation arcs & scopes
	connect(&m_visualTimer, &QTimer::timeout, this, &ModulationRouter::modulationVisualTick);
	if (auto* app = QCoreApplication::instance())
	{
		connect(app, &QCoreApplication::aboutToQuit, this, [this]() {
			m_visualTimer.stop();
		});
	}
}

ModulationRouter::~ModulationRouter()
{
	s_routerDestroyed.store(true, std::memory_order_release);
	m_visualTimer.stop();
}

void ModulationRouter::registerRack(ModulatorRack* rack)
{
	if (!rack) { return; }
	std::lock_guard<std::mutex> lock(m_registryMutex);
	if (std::find(m_racks.begin(), m_racks.end(), rack) == m_racks.end())
	{
		m_racks.push_back(rack);
	}
}

void ModulationRouter::unregisterRack(ModulatorRack* rack)
{
	if (!rack) { return; }
	{
		std::lock_guard<std::mutex> lock(m_registryMutex);
		m_racks.erase(std::remove(m_racks.begin(), m_racks.end(), rack), m_racks.end());

		// Scrub any targets that were driven by this rack from m_prevActiveTargets immediately
		// so the RT thread can never dereference them if they are destroyed right after the rack.
		const size_t prevCount = m_prevActiveCount.load(std::memory_order_relaxed);
		if (prevCount > 0)
		{
			size_t write = 0;
			for (size_t i = 0; i < prevCount; ++i)
			{
				AutomatableModel* m = m_prevActiveTargets[i];
				bool ownedByRack = false;
				for (const auto& r : rack->routes())
				{
					if (r.target.data() == m) { ownedByRack = true; break; }
				}
				if (!ownedByRack)
				{
					m_prevActiveTargets[write++] = m;
				}
			}
			m_prevActiveCount.store(write, std::memory_order_release);
		}
	}
	updateVisualTimerState();
}

void ModulationRouter::unregisterModel(AutomatableModel* model)
{
	if (!model) { return; }
	// Lock-free fast-path: skip mutex & allocations only when no routes AND no tracked previous targets exist
	if (!m_hasAnyRoutes.load(std::memory_order_acquire)
		&& m_prevActiveCount.load(std::memory_order_acquire) == 0
		&& !model->hasActiveModulation())
	{
		return;
	}

	std::vector<QPointer<ModulatorRack>> racksCopy;
	{
		std::lock_guard<std::mutex> lock(m_registryMutex);
		const size_t prevCount = m_prevActiveCount.load(std::memory_order_relaxed);
		size_t write = 0;
		for (size_t i = 0; i < prevCount; ++i)
		{
			if (m_prevActiveTargets[i] != model)
			{
				m_prevActiveTargets[write++] = m_prevActiveTargets[i];
			}
		}
		m_prevActiveCount.store(write, std::memory_order_release);
		racksCopy.reserve(m_racks.size());
		for (ModulatorRack* rack : m_racks)
		{
			if (!rack) { continue; }
			// Phase 1 (under m_registryMutex -> m_rtMutex): strip RT pointer immediately (zero race window)
			rack->detachDestroyedModelRt(model);
			racksCopy.emplace_back(rack);
		}
	}
	// Phase 2 (outside m_registryMutex): update UI routes vector & emit rackChanged safely
	for (const auto& rack : racksCopy)
	{
		if (rack) { rack->detachDestroyedModelUi(model); }
	}
	updateVisualTimerState();
}

void ModulationRouter::resolveAllTargets()
{
	std::vector<QPointer<ModulatorRack>> racksCopy;
	{
		std::lock_guard<std::mutex> lock(m_registryMutex);
		racksCopy.reserve(m_racks.size());
		for (ModulatorRack* r : m_racks) { racksCopy.emplace_back(r); }
	}
	for (const auto& r : racksCopy)
	{
		if (r) { r->resolveTargetIds(); }
	}
	updateVisualTimerState();
}

void ModulationRouter::clearAllModulationStates()
{
	{
		std::lock_guard<std::mutex> lock(m_registryMutex);
		const size_t prevCount = m_prevActiveCount.load(std::memory_order_relaxed);
		for (size_t i = 0; i < prevCount; ++i)
		{
			if (m_prevActiveTargets[i])
			{
				m_prevActiveTargets[i]->clearModulationState();
			}
		}
		m_prevActiveCount.store(0, std::memory_order_release);
	}
	endMapping();
	updateVisualTimerState();
	notifyVisualRepaint();
}

void ModulationRouter::processAllPeriods(f_cnt_t frames, double bpm, sample_rate_t sampleRate) noexcept
{
	std::unique_lock<std::mutex> lock(m_registryMutex, std::try_to_lock);
	if (!lock.owns_lock()) { return; }

	size_t accumCount = 0;
	for (ModulatorRack* rack : m_racks)
	{
		if (!rack) { continue; }
		float trackPeak = 0.0f;
		uint32_t noteTriggers = 0;
		if (auto* trk = rack->ownerTrack())
		{
			trackPeak = trk->lastModAudioPeak();
			noteTriggers = trk->modNoteTriggerCounter();
		}
		rack->processPeriodRt(
			frames, bpm, sampleRate, trackPeak, noteTriggers,
			m_rtAccum.data(), accumCount, kMaxActiveTargets);
	}

	// Clear targets that were active last period but are no longer modulated
	const size_t prevCount = m_prevActiveCount.load(std::memory_order_relaxed);
	for (size_t p = 0; p < prevCount; ++p)
	{
		AutomatableModel* prevModel = m_prevActiveTargets[p];
		if (!prevModel) { continue; }
		bool stillActive = false;
		for (size_t c = 0; c < accumCount; ++c)
		{
			if (m_rtAccum[c].model == prevModel)
			{
				stillActive = true;
				break;
			}
		}
		if (!stillActive)
		{
			prevModel->clearModulationState();
		}
	}

	// Write fresh atomic modulation state to every active target model
	for (size_t i = 0; i < accumCount; ++i)
	{
		const auto& a = m_rtAccum[i];
		m_prevActiveTargets[i] = a.model;
		if (a.model)
		{
			a.model->setModulationState(
				std::clamp(a.offset, -1.0f, 1.0f),
				std::clamp(a.minExtent, -1.0f, 0.0f),
				std::clamp(a.maxExtent, 0.0f, 1.0f));
		}
	}
	m_prevActiveCount.store(accumCount, std::memory_order_release);
}

void ModulationRouter::beginMapping(ModulatorRack* rack, uint32_t modId)
{
	if (!rack || !rack->findModulator(modId))
	{
		endMapping();
		return;
	}
	if (m_mappingRack == rack && m_mappingModId == modId)
	{
		endMapping();
		return;
	}
	if (auto* imm = InteractionModeManager::instance())
	{
		const auto* cfg = rack->findModulator(modId);
		const QString desc = cfg ? tr("Modulator Mapping: %1").arg(cfg->name) : tr("Modulator Mapping");
		imm->enterMode(
			InteractionMode::ModulatorMapping,
			this,
			desc,
			[this]() { endMapping(); },
			rack->ownerTrack(),
			nullptr);
	}
	m_mappingRack = rack;
	m_mappingModId = modId;
	notifyVisualRepaint();
	emit mappingChanged();
}

void ModulationRouter::endMapping()
{
	if (m_mappingRack.isNull() && m_mappingModId == 0)
	{
		if (auto* imm = InteractionModeManager::instance())
		{
			imm->leaveMode(InteractionMode::ModulatorMapping, this);
		}
		return;
	}
	m_mappingRack.clear();
	m_mappingModId = 0;
	if (auto* imm = InteractionModeManager::instance())
	{
		imm->leaveMode(InteractionMode::ModulatorMapping, this);
	}
	notifyVisualRepaint();
	emit mappingChanged();
}

QString ModulationRouter::mappingModName() const
{
	if (!isMapping()) { return QString(); }
	if (const auto* cfg = m_mappingRack->findModulator(m_mappingModId))
	{
		return cfg->name;
	}
	return QString();
}

bool ModulationRouter::applyMappingToModel(AutomatableModel* target, float depth, bool recordUndoStep)
{
	if (!isMapping() || !target) { return false; }
	return m_mappingRack->setRoute(m_mappingModId, target, depth, recordUndoStep);
}

void ModulationRouter::notifyModelTweaked(AutomatableModel* target)
{
	if (!isMapping() || !target) { return; }
	// If user wiggles a knob inside a native CLAP plugin UI while Mapping Mode is active,
	// auto-map it with a clean +35% default depth if not already mapped!
	if (!m_mappingRack->hasRoute(m_mappingModId, target))
	{
		m_mappingRack->setRoute(m_mappingModId, target, 0.35f, true);
	}
}

void ModulationRouter::clearAllRoutesForTarget(AutomatableModel* target)
{
	if (!target) { return; }
	std::vector<QPointer<ModulatorRack>> racksCopy;
	{
		std::lock_guard<std::mutex> lock(m_registryMutex);
		racksCopy.reserve(m_racks.size());
		for (ModulatorRack* r : m_racks) { racksCopy.emplace_back(r); }
	}
	for (const auto& r : racksCopy)
	{
		if (r) { r->removeRoutesForTarget(target, true); }
	}
}

bool ModulationRouter::hasAnyRoutesForTarget(const AutomatableModel* target) const
{
	if (!target || !m_hasAnyRoutes.load(std::memory_order_acquire)) { return false; }
	std::lock_guard<std::mutex> lock(m_registryMutex);
	for (const ModulatorRack* r : m_racks)
	{
		if (!r) { continue; }
		for (const auto& rt : r->routes())
		{
			if (rt.target == target) { return true; }
		}
	}
	return false;
}

void ModulationRouter::notifyVisualRepaint()
{
	auto* app = QCoreApplication::instance();
	if (!app || s_routerDestroyed.load(std::memory_order_acquire)) { return; }
	if (QThread::currentThread() != app->thread())
	{
		QMetaObject::invokeMethod(this, &ModulationRouter::modulationVisualTick, Qt::QueuedConnection);
		return;
	}
	emit modulationVisualTick();
}

void ModulationRouter::updateVisualTimerState()
{
	bool anyModulators = false;
	bool anyRoutes = false;
	{
		std::lock_guard<std::mutex> lock(m_registryMutex);
		for (const ModulatorRack* r : m_racks)
		{
			if (!r) { continue; }
			if (!r->isEmpty()) { anyModulators = true; }
			if (r->routeCount() > 0) { anyRoutes = true; }
		}
	}
	m_hasAnyRoutes.store(anyRoutes, std::memory_order_release);

	auto* app = QCoreApplication::instance();
	if (!app || s_routerDestroyed.load(std::memory_order_acquire)) { return; }
	if (QThread::currentThread() != app->thread())
	{
		QMetaObject::invokeMethod(this, &ModulationRouter::updateVisualTimerState, Qt::QueuedConnection);
		return;
	}

	if (anyModulators && !m_visualTimer.isActive())
	{
		m_visualTimer.start();
	}
	else if (!anyModulators && m_visualTimer.isActive())
	{
		m_visualTimer.stop();
	}
}

} // namespace lmms
