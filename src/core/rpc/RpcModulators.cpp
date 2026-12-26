/*
 * RpcModulators.cpp - JSON-RPC handlers for inline per-track ModulatorRack & modulation routing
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

#include "OpenLoopsRpcInternal.h"

namespace lmms
{

using namespace rpc_detail;

namespace
{

int parseModRateIndex(const QJsonValue& val, int fallback)
{
	if (val.isDouble()) { return std::clamp(val.toInt(fallback), 0, 8); }
	const QString s = val.toString().trimmed().toLower();
	if (s.isEmpty()) { return fallback; }
	const QStringList names = ModulatorRack::syncRateNames();
	for (int i = 0; i < names.size(); ++i)
	{
		if (names[i].toLower() == s || names[i].toLower().replace(' ', '_') == s)
		{
			return i;
		}
	}
	if (s == QStringLiteral("1bar") || s == QStringLiteral("bar")) { return 5; }
	if (s == QStringLiteral("2bars") || s == QStringLiteral("2bar")) { return 6; }
	if (s == QStringLiteral("4bars") || s == QStringLiteral("4bar")) { return 7; }
	if (s == QStringLiteral("8bars") || s == QStringLiteral("8bar")) { return 8; }
	return fallback;
}

ModLfoWaveform parseModWaveform(const QJsonValue& val, ModLfoWaveform fallback)
{
	if (val.isDouble())
	{
		return static_cast<ModLfoWaveform>(
			std::clamp(val.toInt(static_cast<int>(fallback)), 0, static_cast<int>(ModLfoWaveform::Count) - 1));
	}
	const QString s = val.toString().trimmed().toLower();
	if (s == QStringLiteral("sine") || s == QStringLiteral("sin")) { return ModLfoWaveform::Sine; }
	if (s == QStringLiteral("triangle") || s == QStringLiteral("tri")) { return ModLfoWaveform::Triangle; }
	if (s == QStringLiteral("saw") || s == QStringLiteral("saw_up") || s == QStringLiteral("ramp")) { return ModLfoWaveform::SawUp; }
	if (s == QStringLiteral("saw_down") || s == QStringLiteral("sawdown")) { return ModLfoWaveform::SawDown; }
	if (s == QStringLiteral("square") || s == QStringLiteral("sq")) { return ModLfoWaveform::Square; }
	if (s == QStringLiteral("sh") || s == QStringLiteral("s&h") || s == QStringLiteral("sample_and_hold")) { return ModLfoWaveform::SampleAndHold; }
	return fallback;
}

void applyModulatorParams(ModulatorConfig& cfg, const QJsonObject& p)
{
	if (p.contains("enabled")) { cfg.enabled = p.value("enabled").toBool(cfg.enabled); }
	if (p.contains("name")) { cfg.name = p.value("name").toString(cfg.name); }
	if (p.contains("sync")) { cfg.tempoSync = p.value("sync").toBool(cfg.tempoSync); }
	if (p.contains("rate"))
	{
		cfg.tempoSync = true;
		cfg.syncRateIndex = parseModRateIndex(p.value("rate"), cfg.syncRateIndex);
	}
	if (p.contains("hz"))
	{
		cfg.tempoSync = false;
		cfg.freeHz = static_cast<float>(p.value("hz").toDouble(cfg.freeHz));
	}
	if (p.contains("phase")) { cfg.phaseDeg = static_cast<float>(p.value("phase").toDouble(cfg.phaseDeg)); }
	if (p.contains("smooth")) { cfg.smooth = static_cast<float>(p.value("smooth").toDouble(cfg.smooth)); }
	if (p.contains("bipolar")) { cfg.bipolar = p.value("bipolar").toBool(cfg.bipolar); }
	if (p.contains("retrigger")) { cfg.noteRetrigger = p.value("retrigger").toBool(cfg.noteRetrigger); }
	if (p.contains("waveform")) { cfg.waveform = parseModWaveform(p.value("waveform"), cfg.waveform); }
	if (p.contains("value")) { cfg.macroValue = static_cast<float>(p.value("value").toDouble(cfg.macroValue)); }
	if (p.contains("source")) { cfg.envSourceChannel = p.value("source").toInt(cfg.envSourceChannel); }
	if (p.contains("attack_ms")) { cfg.envAttackMs = static_cast<float>(p.value("attack_ms").toDouble(cfg.envAttackMs)); }
	if (p.contains("release_ms")) { cfg.envReleaseMs = static_cast<float>(p.value("release_ms").toDouble(cfg.envReleaseMs)); }
	if (p.contains("gain")) { cfg.envGain = static_cast<float>(p.value("gain").toDouble(cfg.envGain)); }
	if (p.contains("invert")) { cfg.envInvert = p.value("invert").toBool(cfg.envInvert); }
	if (p.contains("steps") && p.value("steps").isDouble()) { cfg.stepCount = p.value("steps").toInt(cfg.stepCount); }
	if (p.contains("values") && p.value("values").isArray())
	{
		const QJsonArray arr = p.value("values").toArray();
		const int n = std::clamp(static_cast<int>(arr.size()), 2, 16);
		cfg.stepCount = n;
		for (int i = 0; i < n; ++i)
		{
			cfg.stepValues[static_cast<size_t>(i)] = static_cast<float>(std::clamp(arr[i].toDouble(0.0), 0.0, 1.0));
		}
	}
	if (p.contains("seed")) { cfg.randomSeed = static_cast<uint32_t>(p.value("seed").toInt(static_cast<int>(cfg.randomSeed))); }
}

QJsonObject serializeModulatorRack(InstrumentTrack* track)
{
	QJsonObject res;
	res["track"] = track->name();
	auto* rack = track->modulatorRack();
	QJsonArray modsArr;
	const auto& mods = rack->modulators();
	for (size_t i = 0; i < mods.size(); ++i)
	{
		const auto& m = mods[i];
		QJsonObject o;
		o["index"] = static_cast<int>(i);
		o["id"] = static_cast<int>(m.id);
		o["type"] = ModulatorRack::typeKey(m.type);
		o["name"] = m.name;
		o["enabled"] = m.enabled;
		o["bipolar"] = m.bipolar;
		o["output"] = static_cast<double>(rack->liveOutput(i));
		if (m.type == ModulatorType::Lfo)
		{
			o["waveform"] = ModulatorRack::waveformNames().value(static_cast<int>(m.waveform));
			o["rate"] = ModulatorRack::syncRateNames().value(m.syncRateIndex);
			o["sync"] = m.tempoSync;
			o["hz"] = static_cast<double>(m.freeHz);
			o["smooth"] = static_cast<double>(m.smooth);
			o["retrigger"] = m.noteRetrigger;
		}
		else if (m.type == ModulatorType::Macro)
		{
			o["value"] = static_cast<double>(m.macroValue);
		}
		else if (m.type == ModulatorType::EnvFollower)
		{
			o["source"] = m.envSourceChannel;
			o["attack_ms"] = static_cast<double>(m.envAttackMs);
			o["release_ms"] = static_cast<double>(m.envReleaseMs);
			o["gain"] = static_cast<double>(m.envGain);
			o["invert"] = m.envInvert;
		}
		else if (m.type == ModulatorType::StepSeq)
		{
			o["rate"] = ModulatorRack::syncRateNames().value(m.syncRateIndex);
			o["steps"] = m.stepCount;
			o["smooth"] = static_cast<double>(m.smooth);
			QJsonArray vals;
			for (int s = 0; s < m.stepCount; ++s) { vals.append(static_cast<double>(m.stepValues[static_cast<size_t>(s)])); }
			o["values"] = vals;
		}
		else if (m.type == ModulatorType::Random)
		{
			o["rate"] = ModulatorRack::syncRateNames().value(m.syncRateIndex);
			o["smooth"] = static_cast<double>(m.smooth);
			o["seed"] = static_cast<int>(m.randomSeed);
		}

		QJsonArray routesArr;
		for (const auto& rt : rack->routesForModulator(m.id))
		{
			QJsonObject ro;
			ro["target"] = rt.targetLabel;
			ro["depth"] = static_cast<double>(rt.depth);
			routesArr.append(ro);
		}
		o["routes"] = routesArr;
		modsArr.append(o);
	}
	res["modulators"] = modsArr;
	res["count"] = static_cast<int>(mods.size());
	return res;
}

} // namespace

QJsonObject OpenLoopsRpcServer::handleListModulators(const QJsonObject& params)
{
	const bool preferPat = params.contains("pattern");
	auto* track = findInstrumentTrack(params.value("track"), preferPat);
	if (!track) { return QJsonObject{{"_error", QStringLiteral("Track not found")}}; }
	return serializeModulatorRack(track);
}

QJsonObject OpenLoopsRpcServer::handleAddModulator(const QJsonObject& params)
{
	const bool preferPat = params.contains("pattern");
	auto* track = findInstrumentTrack(params.value("track"), preferPat);
	if (!track) { return QJsonObject{{"_error", QStringLiteral("Track not found")}}; }

	const ModulatorType type = ModulatorRack::typeFromKey(params.value("type").toString(QStringLiteral("lfo")));
	ModulatorConfig cfg;
	cfg.type = type;
	if (type == ModulatorType::Macro || type == ModulatorType::EnvFollower || type == ModulatorType::StepSeq)
	{
		cfg.bipolar = false;
	}
	if (type == ModulatorType::StepSeq) { cfg.syncRateIndex = 1; }
	if (type == ModulatorType::Random) { cfg.smooth = 0.65f; cfg.syncRateIndex = 2; }
	applyModulatorParams(cfg, params);

	const uint32_t id = track->modulatorRack()->addModulator(cfg);
	if (id == 0)
	{
		return QJsonObject{{"_error", QStringLiteral("Modulator rack is full (max %1)").arg(ModulatorRack::kMaxModulators)}};
	}

	QJsonObject res = serializeModulatorRack(track);
	res["added_index"] = static_cast<int>(track->modulatorRack()->modulatorCount() - 1);
	res["added_id"] = static_cast<int>(id);
	return res;
}

QJsonObject OpenLoopsRpcServer::handleSetModulator(const QJsonObject& params)
{
	const bool preferPat = params.contains("pattern");
	auto* track = findInstrumentTrack(params.value("track"), preferPat);
	if (!track) { return QJsonObject{{"_error", QStringLiteral("Track not found")}}; }

	auto* rack = track->modulatorRack();
	const int idx = params.value("index").toInt(-1);
	if (idx < 0 || static_cast<size_t>(idx) >= rack->modulatorCount())
	{
		return QJsonObject{{"_error", QStringLiteral("Invalid modulator index: %1").arg(idx)}};
	}

	ModulatorConfig cfg = rack->modulators()[static_cast<size_t>(idx)];
	applyModulatorParams(cfg, params);
	rack->setModulatorConfig(static_cast<size_t>(idx), cfg, true);
	return serializeModulatorRack(track);
}

QJsonObject OpenLoopsRpcServer::handleRemoveModulator(const QJsonObject& params)
{
	const bool preferPat = params.contains("pattern");
	auto* track = findInstrumentTrack(params.value("track"), preferPat);
	if (!track) { return QJsonObject{{"_error", QStringLiteral("Track not found")}}; }

	const int idx = params.value("index").toInt(-1);
	if (idx < 0 || !track->modulatorRack()->removeModulator(static_cast<size_t>(idx)))
	{
		return QJsonObject{{"_error", QStringLiteral("Invalid modulator index: %1").arg(idx)}};
	}
	return serializeModulatorRack(track);
}

QJsonObject OpenLoopsRpcServer::handleMapModulator(const QJsonObject& params)
{
	const bool preferPat = params.contains("pattern");
	auto* track = findInstrumentTrack(params.value("track"), preferPat);
	if (!track) { return QJsonObject{{"_error", QStringLiteral("Track not found")}}; }

	auto* rack = track->modulatorRack();
	int idx = params.value("index").toInt(-1);
	if (idx < 0 && rack->modulatorCount() > 0)
	{
		idx = static_cast<int>(rack->modulatorCount() - 1);
	}
	if (idx < 0 || static_cast<size_t>(idx) >= rack->modulatorCount())
	{
		return QJsonObject{{"_error", QStringLiteral("Invalid modulator index: %1").arg(idx)}};
	}

	InstrumentTrack* targetTrack = params.contains("target_track")
		? findInstrumentTrack(params.value("target_track"), preferPat)
		: track;
	if (!targetTrack) { return QJsonObject{{"_error", QStringLiteral("Target track not found")}}; }

	const QJsonValue paramVal = params.value("param");
	AutomatableModel* target = nullptr;
	if (params.contains("path") && params.value("path").isString())
	{
		target = ParamPath::resolve(params.value("path").toString());
	}
	if (!target && paramVal.isString())
	{
		target = ParamPath::resolveRelativeToTrack(targetTrack, paramVal.toString(), false);
	}
	if (!target)
	{
		target = matchParam(collectTrackParams(targetTrack), paramVal);
	}
	if (!target)
	{
		return QJsonObject{{"_error", QStringLiteral("Parameter not found: %1").arg(paramVal.toVariant().toString())}};
	}

	const float depth = static_cast<float>(std::clamp(params.value("depth").toDouble(0.35), -1.0, 1.0));
	const uint32_t modId = rack->modulators()[static_cast<size_t>(idx)].id;
	rack->setRoute(modId, target, depth, true);
	return serializeModulatorRack(track);
}

QJsonObject OpenLoopsRpcServer::handleUnmapModulator(const QJsonObject& params)
{
	const bool preferPat = params.contains("pattern");
	auto* track = findInstrumentTrack(params.value("track"), preferPat);
	if (!track) { return QJsonObject{{"_error", QStringLiteral("Track not found")}}; }

	auto* rack = track->modulatorRack();
	const int idx = params.value("index").toInt(static_cast<int>(rack->modulatorCount()) - 1);
	if (idx < 0 || static_cast<size_t>(idx) >= rack->modulatorCount())
	{
		return QJsonObject{{"_error", QStringLiteral("Invalid modulator index: %1").arg(idx)}};
	}

	InstrumentTrack* targetTrack = params.contains("target_track")
		? findInstrumentTrack(params.value("target_track"), preferPat)
		: track;
	if (!targetTrack) { return QJsonObject{{"_error", QStringLiteral("Target track not found")}}; }

	const QJsonValue paramVal = params.value("param");
	AutomatableModel* target = nullptr;
	if (params.contains("path") && params.value("path").isString())
	{
		target = ParamPath::resolve(params.value("path").toString());
	}
	if (!target && paramVal.isString())
	{
		target = ParamPath::resolveRelativeToTrack(targetTrack, paramVal.toString(), false);
	}
	if (!target)
	{
		target = matchParam(collectTrackParams(targetTrack), paramVal);
	}
	if (!target)
	{
		return QJsonObject{{"_error", QStringLiteral("Parameter not found: %1").arg(paramVal.toVariant().toString())}};
	}

	const uint32_t modId = rack->modulators()[static_cast<size_t>(idx)].id;
	rack->removeRoute(modId, target, true);
	return serializeModulatorRack(track);
}

QJsonObject OpenLoopsRpcServer::handleClearModulators(const QJsonObject& params)
{
	const bool preferPat = params.contains("pattern");
	auto* track = findInstrumentTrack(params.value("track"), preferPat);
	if (!track) { return QJsonObject{{"_error", QStringLiteral("Track not found")}}; }
	track->modulatorRack()->clear();
	return serializeModulatorRack(track);
}

} // namespace lmms
