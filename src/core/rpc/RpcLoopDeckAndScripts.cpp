/*
 * RpcLoopDeckAndScripts.cpp - JSON-RPC handlers for LoopDeck live looper & Python ScriptTrigger tracks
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

QString loopStateName(LoopTransportState st)
{
	switch (st)
	{
		case LoopTransportState::Empty: return QStringLiteral("empty");
		case LoopTransportState::ArmedRecord: return QStringLiteral("armed");
		case LoopTransportState::Recording: return QStringLiteral("recording");
		case LoopTransportState::Playing: return QStringLiteral("playing");
		case LoopTransportState::Overdubbing: return QStringLiteral("overdubbing");
		case LoopTransportState::Muted: return QStringLiteral("muted");
		case LoopTransportState::Stopped: return QStringLiteral("stopped");
	}
	return QStringLiteral("empty");
}

uint32_t resolveLoopId(LoopDeckEngine* deck, const QJsonValue& ref)
{
	if (!deck) { return 0; }
	if (ref.isDouble())
	{
		return static_cast<uint32_t>(ref.toInt(0));
	}
	const QString name = ref.toString();
	if (name.isEmpty()) { return 0; }
	for (uint32_t id : deck->loopIds())
	{
		LoopSlotConfig cfg;
		if (deck->getLoopConfig(id, cfg) && cfg.name.compare(name, Qt::CaseInsensitive) == 0)
		{
			return id;
		}
	}
	return 0;
}

} // namespace

QJsonObject OpenLoopsRpcServer::handleLoopDeckStatus(const QJsonObject&)
{
	auto* ae = Engine::audioEngine();
	auto* deck = ae ? ae->loopDeck() : nullptr;
	if (!deck) { return QJsonObject{{"_error", QStringLiteral("LoopDeckEngine unavailable")}}; }

	QJsonArray loopsArr;
	for (uint32_t id : deck->loopIds())
	{
		LoopSlotConfig cfg;
		if (!deck->getLoopConfig(id, cfg)) { continue; }
		const auto tel = deck->telemetry(id);
		QJsonObject lo;
		lo["id"] = static_cast<int>(cfg.id);
		lo["name"] = cfg.name;
		lo["kind"] = (cfg.kind == LoopKind::Audio) ? QStringLiteral("audio") : QStringLiteral("midi");
		lo["state"] = loopStateName(tel.state);
		lo["phase"] = static_cast<double>(tel.phase);
		lo["length_beats"] = cfg.lengthBeats;
		lo["steps"] = cfg.stepsPerCycle;
		lo["mixer_channel"] = cfg.mixerChannel;
		lo["track"] = cfg.instrumentTrack ? cfg.instrumentTrack->name() : cfg.instrumentTrackName;
		lo["speed"] = static_cast<double>(cfg.speedRatio);
		lo["reversed"] = cfg.reversed;
		lo["gate_enabled"] = cfg.gateEnabled;
		lo["gate_steps"] = cfg.gateSteps;
		lo["gate_pulses"] = cfg.gatePulses;

		QJsonArray layersArr;
		if (cfg.kind == LoopKind::Audio)
		{
			std::vector<AudioLoopLayer> layers;
			deck->getAudioLayers(id, layers);
			for (const auto& l : layers)
			{
				layersArr.append(QJsonObject{
					{"id", static_cast<int>(l.id)},
					{"name", l.name},
					{"muted", l.muted},
					{"gain", static_cast<double>(l.gain)},
					{"reversed", l.reversed},
					{"speed", static_cast<double>(l.speedRatio)},
					{"frames", l.samples ? static_cast<int>(l.samples->size()) : 0}
				});
			}
		}
		else
		{
			std::vector<MidiLoopLayer> layers;
			deck->getMidiLayers(id, layers);
			for (const auto& l : layers)
			{
				layersArr.append(QJsonObject{
					{"id", static_cast<int>(l.id)},
					{"name", l.name},
					{"muted", l.muted},
					{"notes", static_cast<int>(l.notes.size())}
				});
			}
		}
		lo["layers"] = layersArr;
		loopsArr.append(lo);
	}

	QJsonArray statesArr;
	for (const auto& st : deck->states())
	{
		statesArr.append(QJsonObject{
			{"id", static_cast<int>(st.id)},
			{"name", st.name},
			{"loop_entries", static_cast<int>(st.loops.size())}
		});
	}

	QJsonArray bindingsArr;
	for (const auto& b : deck->midiBindings())
	{
		bindingsArr.append(QJsonObject{
			{"id", static_cast<int>(b.id)},
			{"channel", b.channel},
			{"is_note", b.isNote},
			{"number", b.number},
			{"target", static_cast<int>(b.target)},
			{"target_id", static_cast<int>(b.targetId)}
		});
	}

	QJsonObject out;
	out["active"] = deck->isActiveRT();
	out["quantize"] = static_cast<int>(deck->quantizeMode());
	out["clock_mode"] = static_cast<int>(deck->clockMode());
	out["printing_to_song"] = deck->isPrintToSongEnabled();
	out["master_beat"] = deck->masterBeat();
	out["active_state_id"] = static_cast<int>(deck->activeStateId());
	out["queued_state_id"] = static_cast<int>(deck->queuedStateId());
	out["momentary"] = QJsonObject{
		{"fill", deck->isMomentaryActive(LoopMomentaryModifier::Fill)},
		{"wash", deck->isMomentaryActive(LoopMomentaryModifier::Wash)},
		{"tape_stop", deck->isMomentaryActive(LoopMomentaryModifier::TapeStop)}
	};
	out["loops"] = loopsArr;
	out["states"] = statesArr;
	out["bindings"] = bindingsArr;
	return out;
}

QJsonObject OpenLoopsRpcServer::handleLoopDeckAdd(const QJsonObject& params)
{
	auto* ae = Engine::audioEngine();
	auto* deck = ae ? ae->loopDeck() : nullptr;
	if (!deck) { return QJsonObject{{"_error", QStringLiteral("LoopDeckEngine unavailable")}}; }

	const QString kindStr = params.value("kind").toString(QStringLiteral("audio")).toLower();
	const LoopKind kind = (kindStr == QStringLiteral("midi")) ? LoopKind::Midi : LoopKind::Audio;
	const QString name = params.value("name").toString();
	const int mixerCh = params.value("mixer_channel").toInt(0);

	double lenBeats = params.value("length_beats").toDouble(-1.0);
	if (lenBeats <= 0.0)
	{
		const double bars = params.value("bars").toDouble(4.0);
		lenBeats = bars * static_cast<double>(deck->beatsPerBar());
	}

	InstrumentTrack* targetTrack = nullptr;
	if (kind == LoopKind::Midi && params.contains("track"))
	{
		targetTrack = findInstrumentTrack(params.value("track"));
	}

	const uint32_t id = deck->addLoop(kind, name, lenBeats, mixerCh, targetTrack);
	if (id == 0) { return QJsonObject{{"_error", QStringLiteral("Failed to add loop (deck full)")}}; }

	LoopSlotConfig cfg;
	deck->getLoopConfig(id, cfg);
	QJsonObject out;
	out["id"] = static_cast<int>(id);
	out["name"] = cfg.name;
	out["kind"] = (cfg.kind == LoopKind::Audio) ? QStringLiteral("audio") : QStringLiteral("midi");
	out["length_beats"] = cfg.lengthBeats;
	return out;
}

QJsonObject OpenLoopsRpcServer::handleLoopDeckRemove(const QJsonObject& params)
{
	auto* ae = Engine::audioEngine();
	auto* deck = ae ? ae->loopDeck() : nullptr;
	if (!deck) { return QJsonObject{{"_error", QStringLiteral("LoopDeckEngine unavailable")}}; }

	if (params.value("all").toBool(false))
	{
		deck->clearAll();
		return QJsonObject{{"cleared", true}};
	}

	const uint32_t id = resolveLoopId(deck, params.value("loop"));
	if (id == 0 || !deck->removeLoop(id))
	{
		return QJsonObject{{"_error", QStringLiteral("Loop not found")}};
	}
	return QJsonObject{{"removed", static_cast<int>(id)}};
}

QJsonObject OpenLoopsRpcServer::handleLoopDeckAction(const QJsonObject& params)
{
	auto* ae = Engine::audioEngine();
	auto* deck = ae ? ae->loopDeck() : nullptr;
	if (!deck) { return QJsonObject{{"_error", QStringLiteral("LoopDeckEngine unavailable")}}; }

	const QString act = params.value("action").toString().toLower();
	if (act == QStringLiteral("set_quantize"))
	{
		const QString q = params.value("quantize").toString().toLower();
		LoopQuantizeMode mode = LoopQuantizeMode::Bar;
		if (q == QStringLiteral("free")) { mode = LoopQuantizeMode::Free; }
		else if (q == QStringLiteral("beat")) { mode = LoopQuantizeMode::Beat; }
		else if (q == QStringLiteral("cycle")) { mode = LoopQuantizeMode::Cycle; }
		deck->setQuantizeMode(mode);
		return QJsonObject{{"quantize", static_cast<int>(mode)}};
	}
	if (act == QStringLiteral("set_clock"))
	{
		const QString c = params.value("clock").toString().toLower();
		const LoopClockMode mode = (c == QStringLiteral("free") || c == QStringLiteral("auto"))
			? LoopClockMode::FreeFirstLoopSetsBpm
			: LoopClockMode::LockedToSong;
		deck->setClockMode(mode);
		return QJsonObject{{"clock_mode", static_cast<int>(mode)}};
	}
	if (act == QStringLiteral("print_start"))
	{
		deck->setPrintToSongEnabled(true);
		return QJsonObject{{"printing_to_song", true}};
	}
	if (act == QStringLiteral("print_stop"))
	{
		auto res = deck->finishPrintToSong();
		return QJsonObject{{"printing_to_song", false}, {"ok", res.ok}, {"clips_created", res.clipsCreated}, {"message", res.message}};
	}

	const uint32_t id = resolveLoopId(deck, params.value("loop"));
	if (id == 0) { return QJsonObject{{"_error", QStringLiteral("Loop not found")}}; }

	bool ok = false;
	if (act == QStringLiteral("primary") || act == QStringLiteral("trigger") || act == QStringLiteral("record") || act == QStringLiteral("overdub"))
	{
		ok = deck->triggerPrimaryAction(id);
	}
	else if (act == QStringLiteral("mute")) { ok = deck->toggleMute(id); }
	else if (act == QStringLiteral("stop")) { ok = deck->stopLoop(id); }
	else if (act == QStringLiteral("clear")) { ok = deck->clearLoop(id); }
	else if (act == QStringLiteral("undo_layer")) { ok = deck->undoLastLayer(id); }
	else if (act == QStringLiteral("config"))
	{
		LoopSlotConfig cfg;
		if (deck->getLoopConfig(id, cfg))
		{
			if (params.contains("speed")) { cfg.speedRatio = static_cast<float>(params.value("speed").toDouble(1.0)); }
			if (params.contains("reversed")) { cfg.reversed = params.value("reversed").toBool(); }
			if (params.contains("gate_enabled")) { cfg.gateEnabled = params.value("gate_enabled").toBool(); }
			if (params.contains("gate_steps")) { cfg.gateSteps = params.value("gate_steps").toInt(8); }
			if (params.contains("gate_pulses")) { cfg.gatePulses = params.value("gate_pulses").toInt(5); }
			if (params.contains("length_beats")) { cfg.lengthBeats = params.value("length_beats").toDouble(cfg.lengthBeats); }
			ok = deck->updateLoopConfig(id, cfg);
		}
	}
	else
	{
		return QJsonObject{{"_error", QStringLiteral("Unknown loopdeck action: %1").arg(act)}};
	}

	const auto tel = deck->telemetry(id);
	return QJsonObject{{"ok", ok}, {"id", static_cast<int>(id)}, {"state", loopStateName(tel.state)}};
}

QJsonObject OpenLoopsRpcServer::handleLoopDeckCommitRetro(const QJsonObject& params)
{
	auto* ae = Engine::audioEngine();
	auto* deck = ae ? ae->loopDeck() : nullptr;
	if (!deck) { return QJsonObject{{"_error", QStringLiteral("LoopDeckEngine unavailable")}}; }

	const uint32_t id = resolveLoopId(deck, params.value("loop"));
	if (id == 0) { return QJsonObject{{"_error", QStringLiteral("Loop not found")}}; }

	const double bars = params.value("bars").toDouble(4.0);
	const bool ok = deck->commitRetrospective(id, bars);
	return QJsonObject{{"ok", ok}, {"id", static_cast<int>(id)}, {"bars", bars}};
}

QJsonObject OpenLoopsRpcServer::handleLoopDeckSetLayer(const QJsonObject& params)
{
	auto* ae = Engine::audioEngine();
	auto* deck = ae ? ae->loopDeck() : nullptr;
	if (!deck) { return QJsonObject{{"_error", QStringLiteral("LoopDeckEngine unavailable")}}; }

	const uint32_t id = resolveLoopId(deck, params.value("loop"));
	const uint32_t layerId = static_cast<uint32_t>(params.value("layer_id").toInt(0));
	if (id == 0 || layerId == 0) { return QJsonObject{{"_error", QStringLiteral("Loop or layer_id missing")}}; }

	bool ok = true;
	if (params.value("remove").toBool(false))
	{
		ok = deck->removeLayer(id, layerId);
	}
	else
	{
		if (params.contains("muted")) { ok = ok && deck->setLayerMuted(id, layerId, params.value("muted").toBool()); }
		if (params.contains("gain")) { ok = ok && deck->setLayerGain(id, layerId, static_cast<float>(params.value("gain").toDouble(1.0))); }
		if (params.contains("reversed")) { ok = ok && deck->setLayerReversed(id, layerId, params.value("reversed").toBool()); }
		if (params.contains("speed")) { ok = ok && deck->setLayerSpeed(id, layerId, static_cast<float>(params.value("speed").toDouble(1.0))); }
	}
	return QJsonObject{{"ok", ok}, {"id", static_cast<int>(id)}, {"layer_id", static_cast<int>(layerId)}};
}

QJsonObject OpenLoopsRpcServer::handleLoopDeckExportSong(const QJsonObject& params)
{
	auto* ae = Engine::audioEngine();
	auto* deck = ae ? ae->loopDeck() : nullptr;
	if (!deck) { return QJsonObject{{"_error", QStringLiteral("LoopDeckEngine unavailable")}}; }

	const uint32_t id = resolveLoopId(deck, params.value("loop"));
	if (id == 0) { return QJsonObject{{"_error", QStringLiteral("Loop not found")}}; }

	const int startBar = params.value("start_bar").toInt(0);
	const bool takeLanes = params.value("take_lanes").toBool(false);
	const int repeats = params.value("repeats").toInt(1);
	const TimePos pos(std::max(0, startBar) * DefaultTicksPerBar);

	const auto res = deck->exportLoopToSong(id, pos, takeLanes, repeats);
	return QJsonObject{
		{"ok", res.ok},
		{"clips_created", res.clipsCreated},
		{"message", res.message}
	};
}

QJsonObject OpenLoopsRpcServer::handleLoopDeckState(const QJsonObject& params)
{
	auto* ae = Engine::audioEngine();
	auto* deck = ae ? ae->loopDeck() : nullptr;
	if (!deck) { return QJsonObject{{"_error", QStringLiteral("LoopDeckEngine unavailable")}}; }

	auto resolveStateId = [&](const QJsonValue& ref) -> uint32_t {
		if (ref.isDouble()) { return static_cast<uint32_t>(ref.toInt(0)); }
		const QString n = ref.toString();
		for (const auto& st : deck->states())
		{
			if (st.name.compare(n, Qt::CaseInsensitive) == 0) { return st.id; }
		}
		return 0;
	};

	const QString act = params.value("action").toString(QStringLiteral("capture")).toLower();
	if (act == QStringLiteral("capture"))
	{
		const uint32_t id = deck->captureState(params.value("name").toString());
		return QJsonObject{{"ok", id != 0}, {"id", static_cast<int>(id)}};
	}
	const uint32_t stId = resolveStateId(params.value("state"));
	if (stId == 0) { return QJsonObject{{"_error", QStringLiteral("State not found")}}; }

	if (act == QStringLiteral("recall"))
	{
		const bool ok = deck->recallState(stId);
		return QJsonObject{
			{"ok", ok},
			{"active_state_id", static_cast<int>(deck->activeStateId())},
			{"queued_state_id", static_cast<int>(deck->queuedStateId())}
		};
	}
	if (act == QStringLiteral("update"))
	{
		return QJsonObject{{"ok", deck->updateStateFromCurrent(stId)}, {"id", static_cast<int>(stId)}};
	}
	if (act == QStringLiteral("rename"))
	{
		return QJsonObject{{"ok", deck->renameState(stId, params.value("name").toString())}, {"id", static_cast<int>(stId)}};
	}
	if (act == QStringLiteral("remove"))
	{
		return QJsonObject{{"ok", deck->removeState(stId)}, {"id", static_cast<int>(stId)}};
	}
	if (act == QStringLiteral("stamp_song"))
	{
		const int startBar = params.value("start_bar").toInt(0);
		const int bars = params.value("bars").toInt(4);
		const auto res = deck->stampStateToSong(stId, TimePos(std::max(0, startBar) * DefaultTicksPerBar), bars);
		return QJsonObject{{"ok", res.ok}, {"clips_created", res.clipsCreated}, {"message", res.message}};
	}
	return QJsonObject{{"_error", QStringLiteral("Unknown state action: %1").arg(act)}};
}

QJsonObject OpenLoopsRpcServer::handleLoopDeckMomentary(const QJsonObject& params)
{
	auto* ae = Engine::audioEngine();
	auto* deck = ae ? ae->loopDeck() : nullptr;
	if (!deck) { return QJsonObject{{"_error", QStringLiteral("LoopDeckEngine unavailable")}}; }

	const QString modStr = params.value("modifier").toString().toLower();
	LoopMomentaryModifier mod = LoopMomentaryModifier::Fill;
	if (modStr == QStringLiteral("wash")) { mod = LoopMomentaryModifier::Wash; }
	else if (modStr == QStringLiteral("tape_stop") || modStr == QStringLiteral("tapestop")) { mod = LoopMomentaryModifier::TapeStop; }
	else if (modStr != QStringLiteral("fill"))
	{
		return QJsonObject{{"_error", QStringLiteral("Unknown momentary modifier: %1").arg(modStr)}};
	}

	const bool active = params.value("active").toBool(true);
	deck->setMomentaryModifier(mod, active);
	return QJsonObject{{"ok", true}, {"modifier", modStr}, {"active", active}};
}

QJsonObject OpenLoopsRpcServer::handleLoopDeckBindMidi(const QJsonObject& params)
{
	auto* ae = Engine::audioEngine();
	auto* deck = ae ? ae->loopDeck() : nullptr;
	if (!deck) { return QJsonObject{{"_error", QStringLiteral("LoopDeckEngine unavailable")}}; }

	const QString act = params.value("action").toString(QStringLiteral("add")).toLower();
	if (act == QStringLiteral("clear"))
	{
		deck->clearMidiBindings();
		return QJsonObject{{"ok", true}};
	}
	if (act == QStringLiteral("remove"))
	{
		const uint32_t bid = static_cast<uint32_t>(params.value("binding_id").toInt(0));
		return QJsonObject{{"ok", deck->removeMidiBinding(bid)}};
	}
	if (act == QStringLiteral("cancel_learn"))
	{
		deck->cancelMidiLearn();
		return QJsonObject{{"ok", true}};
	}

	const QString tStr = params.value("target").toString(QStringLiteral("pedal")).toLower();
	LoopBindingTarget target = LoopBindingTarget::LoopPrimaryPedal;
	if (tStr == QStringLiteral("mute")) { target = LoopBindingTarget::LoopMute; }
	else if (tStr == QStringLiteral("commit")) { target = LoopBindingTarget::LoopCommitRetro; }
	else if (tStr == QStringLiteral("state")) { target = LoopBindingTarget::RecallState; }
	else if (tStr == QStringLiteral("fill")) { target = LoopBindingTarget::MomentaryFill; }
	else if (tStr == QStringLiteral("wash")) { target = LoopBindingTarget::MomentaryWash; }
	else if (tStr == QStringLiteral("tape_stop")) { target = LoopBindingTarget::MomentaryTapeStop; }
	else if (tStr == QStringLiteral("print")) { target = LoopBindingTarget::TogglePrintToSong; }

	uint32_t targetId = static_cast<uint32_t>(params.value("target_id").toInt(0));
	if (targetId == 0 && params.contains("loop"))
	{
		targetId = resolveLoopId(deck, params.value("loop"));
	}

	if (act == QStringLiteral("learn"))
	{
		deck->beginMidiLearn(target, targetId);
		return QJsonObject{{"ok", true}, {"learning", true}};
	}

	LoopMidiBinding b;
	b.channel = params.value("channel").toInt(-1);
	b.isNote = params.value("is_note").toBool(false);
	b.number = params.value("number").toInt(64);
	b.target = target;
	b.targetId = targetId;
	const uint32_t id = deck->addMidiBinding(b);
	return QJsonObject{{"ok", id != 0}, {"id", static_cast<int>(id)}};
}

namespace
{

ScriptTrack* findScriptTrack(const QJsonValue& ref)
{
	auto* song = Engine::getSong();
	if (!song) { return nullptr; }
	const QString wantName = ref.toString().trimmed();
	int idx = 0;
	for (Track* t : song->tracks())
	{
		auto* st = dynamic_cast<ScriptTrack*>(t);
		if (!st) { continue; }
		if (ref.isDouble() && idx == ref.toInt(-1)) { return st; }
		if (!wantName.isEmpty() && st->name().compare(wantName, Qt::CaseInsensitive) == 0) { return st; }
		if (ref.isNull() || ref.isUndefined()) { return st; }
		++idx;
	}
	return nullptr;
}

QJsonObject serializeScriptClip(const ScriptClip* sc)
{
	QJsonObject o;
	o["bar"] = sc->startPosition().getBar();
	o["bars"] = std::max(1, sc->length().getBar());
	o["label"] = sc->displayLabel();
	o["name"] = sc->name();
	o["script_id"] = sc->scriptId();
	o["script_name"] = sc->scriptName();
	o["code"] = sc->inlineCode();
	o["every"] = sc->repeatEveryBars();
	o["lookahead"] = sc->lookaheadBeat();
	o["muted"] = sc->isMuted();
	o["errored"] = sc->lastRunErrored();
	if (sc->lastRunErrored()) { o["error"] = sc->lastErrorText(); }
	return o;
}

QJsonObject serializeScriptTrack(const ScriptTrack* st)
{
	QJsonObject o;
	o["name"] = st->name();
	o["muted"] = st->isMuted();
	QJsonArray triggers;
	for (Clip* c : st->getClips())
	{
		if (auto* sc = dynamic_cast<ScriptClip*>(c))
		{
			triggers.append(serializeScriptClip(sc));
		}
	}
	o["triggers"] = triggers;
	o["count"] = triggers.size();
	return o;
}

} // namespace

QJsonObject OpenLoopsRpcServer::handleAddScriptTrack(const QJsonObject& params)
{
	auto* song = Engine::getSong();
	if (!song) { return QJsonObject{{"_error", "Song not initialized"}}; }

	const QString name = params.value("name").toString(QStringLiteral("Python Triggers")).trimmed();
	const bool reuse = params.value("reuse").toBool(true);
	if (reuse && !name.isEmpty())
	{
		if (auto* existing = findScriptTrack(name))
		{
			QJsonObject res = serializeScriptTrack(existing);
			res["ok"] = true;
			res["created"] = false;
			return res;
		}
	}

	auto* st = dynamic_cast<ScriptTrack*>(Track::create(Track::Type::Script, song));
	if (!st) { return QJsonObject{{"_error", "Failed to create ScriptTrack"}}; }
	if (!name.isEmpty()) { st->setName(name); }
	song->setModified();

	QJsonObject res = serializeScriptTrack(st);
	res["ok"] = true;
	res["created"] = true;
	return res;
}

QJsonObject OpenLoopsRpcServer::handleListScriptTracks(const QJsonObject& /*params*/)
{
	auto* song = Engine::getSong();
	QJsonArray arr;
	if (song)
	{
		for (Track* t : song->tracks())
		{
			if (auto* st = dynamic_cast<ScriptTrack*>(t))
			{
				arr.append(serializeScriptTrack(st));
			}
		}
	}
	return QJsonObject{{"ok", true}, {"tracks", arr}, {"count", arr.size()}};
}

QJsonObject OpenLoopsRpcServer::handleAddScriptTrigger(const QJsonObject& params)
{
	auto* song = Engine::getSong();
	if (!song) { return QJsonObject{{"_error", "Song not initialized"}}; }

	ScriptTrack* st = findScriptTrack(params.value("track"));
	if (!st)
	{
		const QString trName = params.value("track").toString(QStringLiteral("Python Triggers")).trimmed();
		st = dynamic_cast<ScriptTrack*>(Track::create(Track::Type::Script, song));
		if (!st) { return QJsonObject{{"_error", "Failed to create ScriptTrack"}}; }
		if (!trName.isEmpty()) { st->setName(trName); }
	}

	const int bar = std::max(0, params.value("bar").toInt(0));
	const int bars = std::max(1, params.value("bars").toInt(1));
	const QString scriptRef = params.value("script").toString();
	const QString inlineCode = params.value("code").toString();
	const QString label = params.value("label").toString();
	const int every = std::clamp(params.value("every").toInt(0), 0, 64);
	const bool lookahead = params.value("lookahead").toBool(true);

	ScriptClip* sc = st->addTriggerClip(bar, bars, scriptRef, inlineCode, label, every, lookahead, true);
	if (!sc) { return QJsonObject{{"_error", "Failed to create ScriptClip"}}; }
	song->setModified();

	QJsonObject res = serializeScriptClip(sc);
	res["ok"] = true;
	res["track"] = st->name();
	return res;
}

QJsonObject OpenLoopsRpcServer::handleRemoveScriptTrigger(const QJsonObject& params)
{
	ScriptTrack* st = findScriptTrack(params.value("track"));
	if (!st) { return QJsonObject{{"_error", "ScriptTrack not found"}}; }

	int removed = 0;
	if (params.value("clear").toBool(false))
	{
		st->addJournalCheckPoint(tr("Clear Python Triggers"), QStringLiteral("Script"));
		if (auto* ae = Engine::audioEngine()) { ae->requestChangeInModel(); }
		const auto clips = st->getClips();
		for (Clip* c : clips)
		{
			if (c)
			{
				delete c;
				++removed;
			}
		}
		if (auto* ae = Engine::audioEngine()) { ae->doneChangeInModel(); }
	}
	else
	{
		const int bar = std::max(0, params.value("bar").toInt(0));
		if (ScriptClip* sc = st->triggerAtBar(bar))
		{
			st->addJournalCheckPoint(tr("Remove Python Trigger"), QStringLiteral("Script"));
			if (auto* ae = Engine::audioEngine()) { ae->requestChangeInModel(); }
			delete sc;
			if (auto* ae = Engine::audioEngine()) { ae->doneChangeInModel(); }
			removed = 1;
		}
	}

	if (removed > 0)
	{
		if (auto* song = Engine::getSong()) { song->setModified(); }
	}
	return QJsonObject{{"ok", true}, {"track", st->name()}, {"removed", removed}};
}

QJsonObject OpenLoopsRpcServer::handleRunScriptTrigger(const QJsonObject& params)
{
	ScriptTrack* st = findScriptTrack(params.value("track"));
	if (!st) { return QJsonObject{{"_error", "ScriptTrack not found"}}; }

	const int bar = std::max(0, params.value("bar").toInt(0));
	ScriptClip* sc = st->triggerAtBar(bar);
	if (!sc) { return QJsonObject{{"_error", QStringLiteral("No Python trigger at bar %1").arg(bar)}}; }

	const bool launched = sc->executeNow();
	QJsonObject res = serializeScriptClip(sc);
	res["ok"] = launched;
	res["track"] = st->name();
	return res;
}

} // namespace lmms
