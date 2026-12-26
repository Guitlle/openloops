/*
 * OpenLoopsRpcServer.cpp - Local JSON-RPC 2.0 control server for live coding & scaffolding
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

#include "OpenLoopsRpcServer.h"

#include <algorithm>
#include <cmath>

#include <QDebug>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>

#include "AudioBusHandle.h"
#include "AudioDevice.h"
#include "AudioEngine.h"
#include "AudioRecorder.h"
#include "AudioTools.h"
#include "AutomatableModel.h"
#include "AutomationClip.h"
#include "AutomationTrack.h"
#include "ClapManager.h"
#include "DataFile.h"
#include "Effect.h"
#include "EffectChain.h"
#include "Engine.h"
#include "GrooveGenerator.h"
#include "Instrument.h"
#include "InstrumentTrack.h"
#include "LoopDeck.h"
#include "MidiClip.h"
#include "MidiFx.h"
#include "Mixer.h"
#include "Note.h"
#include "ParamPath.h"
#include "PatternStore.h"
#include "PatternTrack.h"
#include "Plugin.h"
#include "PluginFactory.h"
#include "ProjectJournal.h"
#include "SampleClip.h"
#include "SampleTrack.h"
#include "ScriptTrack.h"
#include "Song.h"
#include "Track.h"
#include "TrackFreezer.h"
#include "lmmsversion.h"

namespace lmms
{

namespace
{

QJsonObject makeResult(const QJsonValue& id, const QJsonValue& result)
{
	QJsonObject resp;
	resp["jsonrpc"] = "2.0";
	resp["id"] = id;
	resp["result"] = result;
	return resp;
}

QJsonObject makeError(const QJsonValue& id, int code, const QString& message)
{
	QJsonObject err;
	err["code"] = code;
	err["message"] = message;
	QJsonObject resp;
	resp["jsonrpc"] = "2.0";
	resp["id"] = id;
	resp["error"] = err;
	return resp;
}

QString normalizeParamName(const QString& name)
{
	QString out = name.toLower();
	out.replace(QLatin1Char('_'), QLatin1Char(' '));
	out.replace(QLatin1Char('-'), QLatin1Char(' '));
	out.replace(QLatin1Char('/'), QLatin1Char(' '));
	return out.simplified();
}

} // namespace

OpenLoopsRpcServer::OpenLoopsRpcServer(QObject* parent)
	: QObject(parent)
{
	connect(&m_server, &QLocalServer::newConnection,
		this, &OpenLoopsRpcServer::onNewConnection);
}

OpenLoopsRpcServer::~OpenLoopsRpcServer()
{
	stop();
}

QString OpenLoopsRpcServer::defaultSocketName()
{
	const QByteArray env = qgetenv("OPENLOOPS_RPC_SOCKET");
	if (!env.isEmpty())
	{
		return QString::fromLocal8Bit(env);
	}
	return QStringLiteral("openloops-rpc");
}

bool OpenLoopsRpcServer::start(const QString& socketName)
{
	stop();
	m_socketName = socketName;
	QLocalServer::removeServer(m_socketName);
	m_server.setSocketOptions(QLocalServer::UserAccessOption);

	if (!m_server.listen(m_socketName))
	{
		qWarning() << "OpenLoops RPC: Failed to listen on" << m_socketName
				   << ":" << m_server.errorString();
		return false;
	}
	qDebug() << "OpenLoops RPC listening on" << m_server.fullServerName();
	return true;
}

void OpenLoopsRpcServer::stop()
{
	if (auto* journal = Engine::projectJournal())
	{
		for (auto it = m_clientMacroDepth.begin(); it != m_clientMacroDepth.end(); ++it)
		{
			for (int d = it.value(); d > 0; --d)
			{
				journal->endMacro();
			}
		}
	}
	m_clientMacroDepth.clear();
	m_activeClient = nullptr;

	for (auto it = m_buffers.begin(); it != m_buffers.end(); ++it)
	{
		if (QLocalSocket* sock = it.key())
		{
			sock->disconnect(this);
			sock->close();
			sock->deleteLater();
		}
	}
	m_buffers.clear();

	if (m_server.isListening())
	{
		m_server.close();
	}
	if (!m_socketName.isEmpty())
	{
		QLocalServer::removeServer(m_socketName);
		m_socketName.clear();
	}
}

void OpenLoopsRpcServer::onNewConnection()
{
	while (QLocalSocket* client = m_server.nextPendingConnection())
	{
		m_buffers.insert(client, QByteArray());
		connect(client, &QLocalSocket::readyRead,
			this, &OpenLoopsRpcServer::onClientReadyRead);
		connect(client, &QLocalSocket::disconnected,
			this, &OpenLoopsRpcServer::onClientDisconnected);
	}
}

void OpenLoopsRpcServer::onClientReadyRead()
{
	auto* client = qobject_cast<QLocalSocket*>(sender());
	if (!client) { return; }

	constexpr qsizetype kMaxRpcBufferBytes = 4 * 1024 * 1024;
	QByteArray& buf = m_buffers[client];
	buf.append(client->readAll());
	if (buf.size() > kMaxRpcBufferBytes)
	{
		const QJsonObject resp = makeError(QJsonValue::Null, -32600,
			QStringLiteral("Request exceeds maximum buffer size (4 MiB)"));
		QByteArray wire = QJsonDocument(resp).toJson(QJsonDocument::Compact);
		wire.append('\n');
		client->write(wire);
		client->flush();
		buf.clear();
		client->disconnectFromServer();
		return;
	}

	int nlIdx = -1;
	while ((nlIdx = buf.indexOf('\n')) != -1)
	{
		const QByteArray line = buf.left(nlIdx).trimmed();
		buf.remove(0, nlIdx + 1);
		if (line.isEmpty()) { continue; }

		QJsonParseError parseErr{};
		const QJsonDocument doc = QJsonDocument::fromJson(line, &parseErr);
		QJsonObject resp;
		if (parseErr.error != QJsonParseError::NoError || !doc.isObject())
		{
			resp = makeError(QJsonValue::Null, -32700,
				QStringLiteral("Parse error: %1").arg(parseErr.errorString()));
		}
		else
		{
			m_activeClient = client;
			resp = dispatchRequest(doc.object());
			m_activeClient = nullptr;
		}

		QByteArray wire = QJsonDocument(resp).toJson(QJsonDocument::Compact);
		wire.append('\n');
		client->write(wire);
		client->flush();
	}
}

void OpenLoopsRpcServer::onClientDisconnected()
{
	auto* client = qobject_cast<QLocalSocket*>(sender());
	if (!client) { return; }
	const int leakedMacros = m_clientMacroDepth.take(client);
	if (leakedMacros > 0)
	{
		if (auto* journal = Engine::projectJournal())
		{
			for (int d = 0; d < leakedMacros; ++d)
			{
				journal->endMacro();
			}
		}
	}
	if (m_activeClient == client) { m_activeClient = nullptr; }
	m_buffers.remove(client);
	client->deleteLater();
}

QJsonObject OpenLoopsRpcServer::dispatchRequest(const QJsonObject& request)
{
	const QJsonValue id = request.value("id");
	const QString method = request.value("method").toString();
	const QJsonObject params = request.value("params").toObject();

	if (method == "ping") { return makeResult(id, handlePing(params)); }
	if (method == "get_state") { return makeResult(id, handleGetState(params)); }
	if (method == "set_bpm") { return makeResult(id, handleSetBpm(params)); }
	if (method == "play") { return makeResult(id, handlePlay(params)); }
	if (method == "stop") { return makeResult(id, handleStop(params)); }
	if (method == "add_track")
	{
		const QJsonObject res = handleAddTrack(params);
		if (res.contains("_error")) { return makeError(id, -32000, res["_error"].toString()); }
		return makeResult(id, res);
	}
	if (method == "set_pattern")
	{
		const QJsonObject res = handleSetPattern(params);
		if (res.contains("_error")) { return makeError(id, -32000, res["_error"].toString()); }
		return makeResult(id, res);
	}
	if (method == "set_pattern_code")
	{
		const QJsonObject res = handleSetPatternCode(params);
		if (res.contains("_error")) { return makeError(id, -32000, res["_error"].toString()); }
		return makeResult(id, res);
	}
	if (method == "get_pattern_code")
	{
		const QJsonObject res = handleGetPatternCode(params);
		if (res.contains("_error")) { return makeError(id, -32000, res["_error"].toString()); }
		return makeResult(id, res);
	}
	if (method == "bake_pattern_code")
	{
		const QJsonObject res = handleBakePatternCode(params);
		if (res.contains("_error")) { return makeError(id, -32000, res["_error"].toString()); }
		return makeResult(id, res);
	}
	if (method == "list_params")
	{
		const QJsonObject res = handleListParams(params);
		if (res.contains("_error")) { return makeError(id, -32000, res["_error"].toString()); }
		return makeResult(id, res);
	}
	if (method == "set_param")
	{
		const QJsonObject res = handleSetParam(params);
		if (res.contains("_error")) { return makeError(id, -32000, res["_error"].toString()); }
		return makeResult(id, res);
	}
	if (method == "set_track_mix")
	{
		const QJsonObject res = handleSetTrackMix(params);
		if (res.contains("_error")) { return makeError(id, -32000, res["_error"].toString()); }
		return makeResult(id, res);
	}
	if (method == "create_mixer_channel")
	{
		const QJsonObject res = handleCreateMixerChannel(params);
		if (res.contains("_error")) { return makeError(id, -32000, res["_error"].toString()); }
		return makeResult(id, res);
	}
	if (method == "list_mixer") { return makeResult(id, handleListMixer(params)); }
	if (method == "set_mixer_channel")
	{
		const QJsonObject res = handleSetMixerChannel(params);
		if (res.contains("_error")) { return makeError(id, -32000, res["_error"].toString()); }
		return makeResult(id, res);
	}
	if (method == "add_send")
	{
		const QJsonObject res = handleAddSend(params);
		if (res.contains("_error")) { return makeError(id, -32000, res["_error"].toString()); }
		return makeResult(id, res);
	}
	if (method == "remove_send")
	{
		const QJsonObject res = handleRemoveSend(params);
		if (res.contains("_error")) { return makeError(id, -32000, res["_error"].toString()); }
		return makeResult(id, res);
	}
	if (method == "get_pdc") { return makeResult(id, handleGetPdc(params)); }
	if (method == "list_groove_styles") { return makeResult(id, handleListGrooveStyles(params)); }
	if (method == "list_plugins") { return makeResult(id, handleListPlugins(params)); }
	if (method == "generate_groove")
	{
		const QJsonObject res = handleGenerateGroove(params);
		if (res.contains("_error")) { return makeError(id, -32000, res["_error"].toString()); }
		return makeResult(id, res);
	}
	if (method == "freeze_track")
	{
		const QJsonObject res = handleFreezeTrack(params);
		if (res.contains("_error")) { return makeError(id, -32000, res["_error"].toString()); }
		return makeResult(id, res);
	}
	if (method == "unfreeze_track")
	{
		const QJsonObject res = handleUnfreezeTrack(params);
		if (res.contains("_error")) { return makeError(id, -32000, res["_error"].toString()); }
		return makeResult(id, res);
	}
	if (method == "record_status") { return makeResult(id, handleRecordStatus(params)); }
	if (method == "record_start")
	{
		const QJsonObject res = handleRecordStart(params);
		if (res.contains("_error")) { return makeError(id, -32000, res["_error"].toString()); }
		return makeResult(id, res);
	}
	if (method == "record_stop")
	{
		const QJsonObject res = handleRecordStop(params);
		if (res.contains("_error")) { return makeError(id, -32000, res["_error"].toString()); }
		return makeResult(id, res);
	}
	if (method == "record_split_take")
	{
		const QJsonObject res = handleRecordSplitTake(params);
		if (res.contains("_error")) { return makeError(id, -32000, res["_error"].toString()); }
		return makeResult(id, res);
	}
	if (method == "record_dump_retro")
	{
		const QJsonObject res = handleRecordDumpRetro(params);
		if (res.contains("_error")) { return makeError(id, -32000, res["_error"].toString()); }
		return makeResult(id, res);
	}
	if (method == "track_arm")
	{
		const QJsonObject res = handleTrackArm(params);
		if (res.contains("_error")) { return makeError(id, -32000, res["_error"].toString()); }
		return makeResult(id, res);
	}
	if (method == "track_take_lanes")
	{
		const QJsonObject res = handleTrackTakeLanes(params);
		if (res.contains("_error")) { return makeError(id, -32000, res["_error"].toString()); }
		return makeResult(id, res);
	}
	if (method == "track_comp_take")
	{
		const QJsonObject res = handleTrackCompTake(params);
		if (res.contains("_error")) { return makeError(id, -32000, res["_error"].toString()); }
		return makeResult(id, res);
	}
	if (method == "clip_audio_tools")
	{
		const QJsonObject res = handleClipAudioTools(params);
		if (res.contains("_error")) { return makeError(id, -32000, res["_error"].toString()); }
		return makeResult(id, res);
	}
	if (method == "consolidate")
	{
		const QJsonObject res = handleConsolidate(params);
		if (res.contains("_error")) { return makeError(id, -32000, res["_error"].toString()); }
		return makeResult(id, res);
	}
	if (method == "pattern_steps")
	{
		const QJsonObject res = handlePatternSteps(params);
		if (res.contains("_error")) { return makeError(id, -32000, res["_error"].toString()); }
		return makeResult(id, res);
	}
	if (method == "add_effect")
	{
		const QJsonObject res = handleAddEffect(params);
		if (res.contains("_error")) { return makeError(id, -32000, res["_error"].toString()); }
		return makeResult(id, res);
	}
	if (method == "list_effects")
	{
		const QJsonObject res = handleListEffects(params);
		if (res.contains("_error")) { return makeError(id, -32000, res["_error"].toString()); }
		return makeResult(id, res);
	}
	if (method == "set_effect_param")
	{
		const QJsonObject res = handleSetEffectParam(params);
		if (res.contains("_error")) { return makeError(id, -32000, res["_error"].toString()); }
		return makeResult(id, res);
	}
	if (method == "remove_effect")
	{
		const QJsonObject res = handleRemoveEffect(params);
		if (res.contains("_error")) { return makeError(id, -32000, res["_error"].toString()); }
		return makeResult(id, res);
	}
	if (method == "set_automation")
	{
		const QJsonObject res = handleSetAutomation(params);
		if (res.contains("_error")) { return makeError(id, -32000, res["_error"].toString()); }
		return makeResult(id, res);
	}
	if (method == "save_project")
	{
		const QJsonObject res = handleSaveProject(params);
		if (res.contains("_error")) { return makeError(id, -32000, res["_error"].toString()); }
		return makeResult(id, res);
	}
	if (method == "list_midifx")
	{
		const QJsonObject res = handleListMidiFx(params);
		if (res.contains("_error")) { return makeError(id, -32000, res["_error"].toString()); }
		return makeResult(id, res);
	}
	if (method == "add_midifx")
	{
		const QJsonObject res = handleAddMidiFx(params);
		if (res.contains("_error")) { return makeError(id, -32000, res["_error"].toString()); }
		return makeResult(id, res);
	}
	if (method == "set_midifx")
	{
		const QJsonObject res = handleSetMidiFx(params);
		if (res.contains("_error")) { return makeError(id, -32000, res["_error"].toString()); }
		return makeResult(id, res);
	}
	if (method == "remove_midifx")
	{
		const QJsonObject res = handleRemoveMidiFx(params);
		if (res.contains("_error")) { return makeError(id, -32000, res["_error"].toString()); }
		return makeResult(id, res);
	}
	if (method == "move_midifx")
	{
		const QJsonObject res = handleMoveMidiFx(params);
		if (res.contains("_error")) { return makeError(id, -32000, res["_error"].toString()); }
		return makeResult(id, res);
	}
	if (method == "clear_midifx")
	{
		const QJsonObject res = handleClearMidiFx(params);
		if (res.contains("_error")) { return makeError(id, -32000, res["_error"].toString()); }
		return makeResult(id, res);
	}
	if (method == "bake_midifx")
	{
		const QJsonObject res = handleBakeMidiFx(params);
		if (res.contains("_error")) { return makeError(id, -32000, res["_error"].toString()); }
		return makeResult(id, res);
	}
	if (method == "undo") { return makeResult(id, handleUndo(params)); }
	if (method == "redo") { return makeResult(id, handleRedo(params)); }
	if (method == "undo_history") { return makeResult(id, handleUndoHistory(params)); }
	if (method == "begin_undo_macro") { return makeResult(id, handleBeginUndoMacro(params)); }
	if (method == "end_undo_macro") { return makeResult(id, handleEndUndoMacro(params)); }
	auto dispatchMod = [&](QJsonObject (OpenLoopsRpcServer::*fn)(const QJsonObject&)) {
		const QJsonObject res = (this->*fn)(params);
		if (res.contains("_error")) { return makeError(id, -32000, res["_error"].toString()); }
		return makeResult(id, res);
	};
	if (method == "list_modulators") { return dispatchMod(&OpenLoopsRpcServer::handleListModulators); }
	if (method == "add_modulator") { return dispatchMod(&OpenLoopsRpcServer::handleAddModulator); }
	if (method == "set_modulator") { return dispatchMod(&OpenLoopsRpcServer::handleSetModulator); }
	if (method == "remove_modulator") { return dispatchMod(&OpenLoopsRpcServer::handleRemoveModulator); }
	if (method == "map_modulator") { return dispatchMod(&OpenLoopsRpcServer::handleMapModulator); }
	if (method == "unmap_modulator") { return dispatchMod(&OpenLoopsRpcServer::handleUnmapModulator); }
	if (method == "clear_modulators") { return dispatchMod(&OpenLoopsRpcServer::handleClearModulators); }
	if (method == "list_patterns") { return dispatchMod(&OpenLoopsRpcServer::handleListPatterns); }
	if (method == "ensure_pattern") { return dispatchMod(&OpenLoopsRpcServer::handleEnsurePattern); }
	if (method == "queue_pattern") { return dispatchMod(&OpenLoopsRpcServer::handleQueuePattern); }
	if (method == "cancel_queued_pattern") { return dispatchMod(&OpenLoopsRpcServer::handleCancelQueuedPattern); }
	if (method == "loopdeck_status") { return dispatchMod(&OpenLoopsRpcServer::handleLoopDeckStatus); }
	if (method == "loopdeck_add") { return dispatchMod(&OpenLoopsRpcServer::handleLoopDeckAdd); }
	if (method == "loopdeck_remove") { return dispatchMod(&OpenLoopsRpcServer::handleLoopDeckRemove); }
	if (method == "loopdeck_action") { return dispatchMod(&OpenLoopsRpcServer::handleLoopDeckAction); }
	if (method == "loopdeck_commit_retro") { return dispatchMod(&OpenLoopsRpcServer::handleLoopDeckCommitRetro); }
	if (method == "loopdeck_set_layer") { return dispatchMod(&OpenLoopsRpcServer::handleLoopDeckSetLayer); }
	if (method == "loopdeck_export_song") { return dispatchMod(&OpenLoopsRpcServer::handleLoopDeckExportSong); }
	if (method == "loopdeck_state") { return dispatchMod(&OpenLoopsRpcServer::handleLoopDeckState); }
	if (method == "loopdeck_momentary") { return dispatchMod(&OpenLoopsRpcServer::handleLoopDeckMomentary); }
	if (method == "loopdeck_bind_midi") { return dispatchMod(&OpenLoopsRpcServer::handleLoopDeckBindMidi); }
	if (method == "add_script_track") { return dispatchMod(&OpenLoopsRpcServer::handleAddScriptTrack); }
	if (method == "list_script_tracks") { return dispatchMod(&OpenLoopsRpcServer::handleListScriptTracks); }
	if (method == "add_script_trigger") { return dispatchMod(&OpenLoopsRpcServer::handleAddScriptTrigger); }
	if (method == "remove_script_trigger") { return dispatchMod(&OpenLoopsRpcServer::handleRemoveScriptTrigger); }
	if (method == "run_script_trigger") { return dispatchMod(&OpenLoopsRpcServer::handleRunScriptTrigger); }

	return makeError(id, -32601, QStringLiteral("Unknown method: %1").arg(method));
}

// ============================================================================
// Method Handlers
// ============================================================================

QJsonObject OpenLoopsRpcServer::handlePing(const QJsonObject&)
{
	QJsonObject res;
	res["pong"] = true;
	res["app"] = QStringLiteral("OpenLoops Studio");
	res["version"] = QStringLiteral(LMMS_VERSION);
	return res;
}

QJsonObject OpenLoopsRpcServer::handleGetState(const QJsonObject&)
{
	QJsonObject res;
	auto* song = Engine::getSong();
	if (song)
	{
		res["bpm"] = static_cast<int>(song->getTempo());
		res["is_playing"] = song->isPlaying();
		res["ticks_per_bar"] = DefaultTicksPerBar;
		res["tsig_num"] = song->getTimeSigModel().getNumerator();
		res["tsig_denom"] = song->getTimeSigModel().getDenominator();

		QJsonArray tracks;
		int idx = 0;
		for (Track* t : song->tracks())
		{
			if (t->type() != Track::Type::Instrument) { continue; }
			auto* it = static_cast<InstrumentTrack*>(t);
			QJsonObject obj;
			obj["index"] = idx++;
			obj["name"] = it->name();
			obj["instrument"] = it->instrument() ? it->instrument()->nodeName() : QString();
			obj["volume"] = it->volumeModel()->value();
			obj["pan"] = it->panningModel()->value();
			obj["muted"] = it->isMuted();
			obj["frozen"] = TrackFreezer::isFrozen(it);
			obj["mixer_channel"] = it->mixerChannelModel()->value();
			tracks.append(obj);
		}
		res["tracks"] = tracks;

		if (auto* ps = Engine::patternStore())
		{
			QJsonArray patTracks;
			int pIdx = 0;
			for (Track* t : ps->tracks())
			{
				if (t->type() != Track::Type::Instrument) { continue; }
				auto* it = static_cast<InstrumentTrack*>(t);
				QJsonObject obj;
				obj["index"] = pIdx++;
				obj["name"] = it->name();
				obj["instrument"] = it->instrument() ? it->instrument()->nodeName() : QString();
				obj["volume"] = it->volumeModel()->value();
				obj["pan"] = it->panningModel()->value();
				obj["muted"] = it->isMuted();
				obj["mixer_channel"] = it->mixerChannelModel()->value();
				patTracks.append(obj);
			}
			res["pattern_tracks"] = patTracks;
			res["current_pattern"] = ps->currentPattern();
			res["queued_pattern"] = song->queuedPattern();
		}
	}

	QJsonArray clapPlugins;
	if (auto* mgr = Engine::getClapManager())
	{
		for (const auto& [id, info] : mgr->plugins())
		{
			QJsonObject p;
			p["id"] = QString::fromStdString(id);
			p["name"] = QString::fromStdString(info.name);
			p["vendor"] = QString::fromStdString(info.vendor);
			p["type"] = info.isInstrument() ? "instrument" : "effect";
			clapPlugins.append(p);
		}
	}
	res["clap_plugins"] = clapPlugins;
	return res;
}

QJsonObject OpenLoopsRpcServer::handleSetBpm(const QJsonObject& params)
{
	auto* song = Engine::getSong();
	if (song && params.contains("bpm"))
	{
		const int bpm = std::clamp(params["bpm"].toInt(120), 10, 999);
		song->tempoModel().setValue(bpm);
	}
	QJsonObject res;
	res["bpm"] = song ? static_cast<int>(song->getTempo()) : 120;
	return res;
}

QJsonObject OpenLoopsRpcServer::handlePlay(const QJsonObject&)
{
	if (auto* song = Engine::getSong())
	{
		song->playSong();
	}
	return QJsonObject{ {"is_playing", true} };
}

QJsonObject OpenLoopsRpcServer::handleStop(const QJsonObject&)
{
	if (auto* song = Engine::getSong())
	{
		song->stop();
	}
	return QJsonObject{ {"is_playing", false} };
}

QJsonObject OpenLoopsRpcServer::handleAddTrack(const QJsonObject& params)
{
	auto* song = Engine::getSong();
	if (!song) { return QJsonObject{ {"_error", "Song not initialized"} }; }

	const QString name = params.value("name").toString("Track");
	const QString instQuery = params.value("instrument").toString("tripleoscillator");
	const QString target = params.value("target").toString(params.value("scope").toString("song")).trimmed().toLower();
	const bool inPatternStore = (target == QLatin1String("pattern") || target == QLatin1String("pattern_editor")
		|| params.value("in_pattern").toBool(false));

	TrackContainer* container = song;
	if (inPatternStore)
	{
		auto* ps = Engine::patternStore();
		if (!ps) { return QJsonObject{ {"_error", "PatternStore not initialized"} }; }
		if (ps->numOfPatterns() == 0)
		{
			Track::create(Track::Type::Pattern, song);
			ps->updateComboBox();
		}
		container = ps;
	}

	// Reuse existing track with same name in the target container if requested (idempotent live coding!)
	if (params.value("reuse").toBool(true))
	{
		bool foundInPat = false;
		if (InstrumentTrack* existing = findInstrumentTrack(name, inPatternStore, &foundInPat);
			existing && foundInPat == inPatternStore)
		{
			QJsonObject res;
			res["name"] = existing->name();
			res["reused"] = true;
			res["scope"] = inPatternStore ? QStringLiteral("pattern") : QStringLiteral("song");
			res["instrument"] = existing->instrument() ? existing->instrument()->nodeName() : QString();
			return res;
		}
	}

	auto* track = static_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, container));
	if (!track) { return QJsonObject{ {"_error", "Failed to create InstrumentTrack"} }; }

	// Check if instQuery matches a discovered CLAP instrument (exact ID or fuzzy name)
	QString matchedClapId;
	if (auto* clapMgr = Engine::getClapManager())
	{
		if (const auto* exact = clapMgr->getPluginInfo(instQuery.toStdString());
			exact && exact->isInstrument())
		{
			matchedClapId = QString::fromStdString(exact->id);
		}
		else
		{
			const QString qLower = instQuery.toLower();
			for (const auto& [cid, info] : clapMgr->plugins())
			{
				if (!info.isInstrument()) { continue; }
				const QString idQ = QString::fromStdString(cid).toLower();
				const QString nameQ = QString::fromStdString(info.name).toLower();
				if (idQ.contains(qLower) || nameQ.contains(qLower))
				{
					matchedClapId = QString::fromStdString(cid);
					break;
				}
			}
		}
	}

	Instrument* loaded = nullptr;
	if (!matchedClapId.isEmpty())
	{
		Plugin::Descriptor::SubPluginFeatures::Key key;
		key.name = matchedClapId;
		key.attributes["id"] = matchedClapId;
		loaded = track->loadInstrument("clapinstrument", &key);
	}
	else
	{
		loaded = track->loadInstrument(instQuery);
	}

	track->setName(name);

	// Optional native .xpf preset loading (exact or fuzzy match in factory/user presets)
	QString loadedPresetName;
	const QString presetQuery = params.value("preset").toString().trimmed();
	if (!presetQuery.isEmpty() && loaded && matchedClapId.isEmpty())
	{
		const auto presets = InstrumentTrack::findPresetsForInstrument(loaded->nodeName());
		const QString needle = presetQuery.toLower();
		QString bestPath;
		for (const auto& [pName, pPath] : presets)
		{
			if (pName.compare(presetQuery, Qt::CaseInsensitive) == 0)
			{
				bestPath = pPath;
				loadedPresetName = pName;
				break;
			}
			if (bestPath.isEmpty() && pName.toLower().contains(needle))
			{
				bestPath = pPath;
				loadedPresetName = pName;
			}
		}
		if (!bestPath.isEmpty())
		{
			if (!track->loadPresetFile(bestPath, /*preserveTrackName=*/true))
			{
				loadedPresetName.clear();
			}
		}
	}

	QJsonObject res;
	res["name"] = track->name();
	res["reused"] = false;
	res["scope"] = inPatternStore ? QStringLiteral("pattern") : QStringLiteral("song");
	res["loaded"] = loaded != nullptr;
	res["instrument"] = track->instrument() ? track->instrument()->nodeName() : QString();
	if (!matchedClapId.isEmpty()) { res["clap_id"] = matchedClapId; }
	if (!loadedPresetName.isEmpty()) { res["preset"] = loadedPresetName; }
	return res;
}

QJsonObject OpenLoopsRpcServer::handleSetPattern(const QJsonObject& params)
{
	const bool hasPatternParam = params.contains("pattern") && !params.value("pattern").isNull();
	bool inPatternStore = false;
	InstrumentTrack* track = findInstrumentTrack(params.value("track"), hasPatternParam, &inPatternStore);
	if (!track)
	{
		return QJsonObject{ {"_error", "Track not found"} };
	}

	const int bar = std::max(0, params.value("bar").toInt(0));
	const int bars = std::max(1, params.value("bars").toInt(1));
	MidiClip* clip = nullptr;
	int patternIdx = -1;

	if (inPatternStore)
	{
		auto* ps = Engine::patternStore();
		if (!ps) { return QJsonObject{ {"_error", "PatternStore not initialized"} }; }
		patternIdx = params.value("pattern").isDouble()
			? std::max(0, params.value("pattern").toInt(ps->currentPattern()))
			: ps->currentPattern();
		if (patternIdx >= track->numOfClips())
		{
			track->createClipsForPattern(patternIdx);
		}
		clip = dynamic_cast<MidiClip*>(track->getClip(patternIdx));
	}
	else
	{
		const TimePos clipPos(bar, 0);
		for (Clip* c : track->getClips())
		{
			if (c->startPosition() == clipPos)
			{
				clip = dynamic_cast<MidiClip*>(c);
				break;
			}
		}
		if (!clip)
		{
			clip = dynamic_cast<MidiClip*>(track->createClip(clipPos));
		}
	}

	if (!clip)
	{
		return QJsonObject{ {"_error", "Failed to create MidiClip"} };
	}

	clip->clearNotes();

	const QJsonArray notesArr = params.value("notes").toArray();
	int added = 0;
	for (const QJsonValue& nv : notesArr)
	{
		if (!nv.isObject()) { continue; }
		const QJsonObject no = nv.toObject();
		const int key = std::clamp(no.value("key").toInt(DefaultKey), 0, NumKeys - 1);
		const int startTicks = std::max(0, no.value("start").toInt(0));
		const int lengthTicks = std::max(1, no.value("length").toInt(DefaultTicksPerBar / 16));
		const int vol = std::clamp<int>(no.value("volume").toInt(DefaultVolume), 0, static_cast<int>(MaxVolume));
		const int pan = std::clamp<int>(no.value("pan").toInt(DefaultPanning), static_cast<int>(PanningLeft), static_cast<int>(PanningRight));

		Note note(TimePos(lengthTicks), TimePos(startTicks), key, vol, pan);
		clip->addNote(note, false);
		++added;
	}

	clip->changeLength(TimePos(bars, 0));

	if (auto* song = Engine::getSong())
	{
		song->setModified();
	}

	QJsonObject res;
	res["track"] = track->name();
	res["scope"] = inPatternStore ? QStringLiteral("pattern") : QStringLiteral("song");
	if (inPatternStore) { res["pattern"] = patternIdx; }
	else { res["bar"] = bar; }
	res["bars"] = bars;
	res["note_count"] = added;
	return res;
}

QJsonObject OpenLoopsRpcServer::handleListParams(const QJsonObject& params)
{
	const bool preferPattern = params.contains("pattern") && !params.value("pattern").isNull();
	InstrumentTrack* track = findInstrumentTrack(params.value("track"), preferPattern);
	if (!track) { return QJsonObject{ {"_error", "Track not found"} }; }

	const auto models = collectTrackParams(track);
	QJsonArray arr;
	for (int i = 0; i < models.size(); ++i)
	{
		AutomatableModel* m = models[i];
		QJsonObject p;
		p["index"] = i;
		p["name"] = m->displayName();
		if (!m->paramKey().isEmpty())
		{
			p["key"] = m->paramKey();
		}
		const QString rel = ParamPath::relativeToTrack(track, m);
		if (!rel.isEmpty())
		{
			p["path"] = rel;
		}
		p["value"] = static_cast<double>(m->value<float>());
		p["min"] = static_cast<double>(m->minValue<float>());
		p["max"] = static_cast<double>(m->maxValue<float>());
		arr.append(p);
	}

	QJsonObject res;
	res["track"] = track->name();
	if (!track->uid().isEmpty())
	{
		res["track_uid"] = track->uid();
	}
	res["params"] = arr;
	return res;
}

QJsonObject OpenLoopsRpcServer::handleSetParam(const QJsonObject& params)
{
	if (params.contains("path") && params.value("path").isString())
	{
		const QString pathStr = params.value("path").toString().trimmed();
		AutomatableModel* target = ParamPath::resolve(pathStr);
		if (!target)
		{
			return QJsonObject{ {"_error", QStringLiteral("Parameter path not found: %1").arg(pathStr)} };
		}
		const double rawVal = params.value("value").toDouble(0.0);
		const bool normalized = params.value("normalized").toBool(false);
		const float minV = target->minValue<float>();
		const float maxV = target->maxValue<float>();
		const float applied = normalized
			? minV + static_cast<float>(std::clamp(rawVal, 0.0, 1.0)) * (maxV - minV)
			: std::clamp(static_cast<float>(rawVal), minV, maxV);
		target->setValue(applied);

		QJsonObject res;
		res["path"] = ParamPath::canonicalPath(target);
		res["param"] = !target->displayName().isEmpty() ? target->displayName() : target->paramKey();
		res["value"] = static_cast<double>(target->value<float>());
		return res;
	}

	const bool preferPattern = params.contains("pattern") && !params.value("pattern").isNull();
	InstrumentTrack* track = findInstrumentTrack(params.value("track"), preferPattern);
	if (!track) { return QJsonObject{ {"_error", "Track not found"} }; }

	const QJsonValue paramRef = params.value("param");
	AutomatableModel* target = paramRef.isString()
		? ParamPath::resolveRelativeToTrack(track, paramRef.toString(), false)
		: nullptr;
	if (!target)
	{
		const auto models = collectTrackParams(track);
		target = matchParam(models, paramRef);
	}

	if (!target)
	{
		return QJsonObject{ {"_error", QStringLiteral("Parameter not found: %1").arg(paramRef.toVariant().toString())} };
	}

	const double rawVal = params.value("value").toDouble(0.0);
	const bool normalized = params.value("normalized").toBool(false);
	const float minV = target->minValue<float>();
	const float maxV = target->maxValue<float>();
	const float applied = normalized
		? minV + static_cast<float>(std::clamp(rawVal, 0.0, 1.0)) * (maxV - minV)
		: std::clamp(static_cast<float>(rawVal), minV, maxV);

	target->setValue(applied);

	QJsonObject res;
	res["track"] = track->name();
	res["param"] = target->displayName();
	res["value"] = static_cast<double>(target->value<float>());
	return res;
}

QJsonObject OpenLoopsRpcServer::handleSetTrackMix(const QJsonObject& params)
{
	const bool preferPat = params.contains("pattern") || params.value("target").toString() == QLatin1String("pattern");
	InstrumentTrack* track = findInstrumentTrack(params.value("track"), preferPat);
	if (!track) { return QJsonObject{ {"_error", "Track not found"} }; }

	if (params.contains("volume"))
	{
		track->volumeModel()->setValue(static_cast<float>(params["volume"].toDouble()));
	}
	if (params.contains("pan"))
	{
		track->panningModel()->setValue(static_cast<float>(params["pan"].toDouble()));
	}
	if (params.contains("muted"))
	{
		track->setMuted(params["muted"].toBool());
	}
	if (params.contains("mixer_channel"))
	{
		track->mixerChannelModel()->setValue(params["mixer_channel"].toInt());
	}

	QJsonObject res;
	res["track"] = track->name();
	res["volume"] = track->volumeModel()->value();
	res["pan"] = track->panningModel()->value();
	res["muted"] = track->isMuted();
	res["mixer_channel"] = track->mixerChannelModel()->value();
	return res;
}

QJsonObject OpenLoopsRpcServer::handleCreateMixerChannel(const QJsonObject& params)
{
	auto* mixer = Engine::mixer();
	if (!mixer) { return QJsonObject{ {"_error", "Mixer unavailable"} }; }

	const int idx = mixer->createChannel();
	const QString name = params.value("name").toString().trimmed();
	if (!name.isEmpty())
	{
		mixer->mixerChannel(idx)->m_name = name;
	}
	mixer->recalculateLatencyCompensation();

	QJsonObject res;
	res["index"] = idx;
	res["name"] = mixer->mixerChannel(idx)->m_name;
	return res;
}

QJsonObject OpenLoopsRpcServer::handleListMixer(const QJsonObject&)
{
	auto* mixer = Engine::mixer();
	QJsonArray channels;
	if (mixer)
	{
		mixer->recalculateLatencyCompensation();
		for (int i = 0; i < mixer->numChannels(); ++i)
		{
			const MixerChannel* ch = mixer->mixerChannel(i);
			QJsonArray sends;
			for (MixerRoute* r : ch->m_sends)
			{
				QJsonObject s;
				s["to"] = r->receiverIndex();
				s["amount"] = static_cast<double>(r->amount()->value());
				s["sidechain"] = r->isSidechain();
				s["pdc_delay_samples"] = static_cast<int>(r->pdcDelaySamples());
				sends.append(s);
			}
			QJsonObject obj;
			obj["index"] = i;
			obj["name"] = ch->m_name;
			obj["volume"] = static_cast<double>(ch->m_volumeModel.value());
			obj["pan"] = static_cast<double>(ch->m_panModel.value());
			obj["stereo_separation"] = static_cast<double>(ch->m_stereoWidthModel.value());
			obj["invert_phase"] = ch->m_invertPhaseModel.value();
			obj["swap_stereo"] = ch->m_swapStereoModel.value();
			obj["correlation"] = static_cast<double>(ch->stereoCorrelation());
			obj["muted"] = ch->m_muteModel.value();
			obj["fx_latency_samples"] = static_cast<int>(ch->m_fxChain.latencySamples());
			obj["input_arrival_samples"] = static_cast<int>(ch->inputArrivalLatencySamples());
			obj["output_latency_samples"] = static_cast<int>(ch->outputLatencySamples());
			obj["sends"] = sends;
			channels.append(obj);
		}
	}
	return QJsonObject{ {"channels", channels} };
}

QJsonObject OpenLoopsRpcServer::handleSetMixerChannel(const QJsonObject& params)
{
	auto* mixer = Engine::mixer();
	const int chIdx = params.value("channel").toInt(-1);
	if (!mixer || chIdx < 0 || chIdx >= mixer->numChannels())
	{
		return QJsonObject{ {"_error", QStringLiteral("Invalid mixer channel index")} };
	}

	MixerChannel* ch = mixer->mixerChannel(chIdx);
	if (params.contains("volume")) { ch->m_volumeModel.setValue(static_cast<float>(params.value("volume").toDouble())); }
	if (params.contains("pan")) { ch->m_panModel.setValue(static_cast<float>(params.value("pan").toDouble())); }
	if (params.contains("stereo_separation")) { ch->m_stereoWidthModel.setValue(static_cast<float>(params.value("stereo_separation").toDouble())); }
	if (params.contains("invert_phase")) { ch->m_invertPhaseModel.setValue(params.value("invert_phase").toBool()); }
	if (params.contains("swap_stereo")) { ch->m_swapStereoModel.setValue(params.value("swap_stereo").toBool()); }
	if (params.contains("muted")) { ch->m_muteModel.setValue(params.value("muted").toBool()); }

	QJsonObject res;
	res["index"] = chIdx;
	res["name"] = ch->m_name;
	res["volume"] = static_cast<double>(ch->m_volumeModel.value());
	res["pan"] = static_cast<double>(ch->m_panModel.value());
	res["stereo_separation"] = static_cast<double>(ch->m_stereoWidthModel.value());
	res["invert_phase"] = ch->m_invertPhaseModel.value();
	res["swap_stereo"] = ch->m_swapStereoModel.value();
	res["muted"] = ch->m_muteModel.value();
	return res;
}

QJsonObject OpenLoopsRpcServer::handleAddSend(const QJsonObject& params)
{
	auto* mixer = Engine::mixer();
	if (!mixer) { return QJsonObject{ {"_error", "Mixer unavailable"} }; }

	const int from = params.value("from").toInt(-1);
	const int to = params.value("to").toInt(-1);
	const float amount = std::clamp(static_cast<float>(params.value("amount").toDouble(1.0)), 0.0f, 1.0f);
	const bool sidechain = params.value("sidechain").toBool(false);

	if (from < 0 || from >= mixer->numChannels() || to < 0 || to >= mixer->numChannels())
	{
		return QJsonObject{ {"_error", "Channel index out of range"} };
	}
	if (mixer->isInfiniteLoop(from, to))
	{
		return QJsonObject{ {"_error", "Send would create an infinite feedback loop"} };
	}

	MixerRoute* route = mixer->createChannelSend(from, to, amount, sidechain);
	if (!route) { return QJsonObject{ {"_error", "Failed to create send route"} }; }

	mixer->recalculateLatencyCompensation();

	QJsonObject res;
	res["from"] = from;
	res["to"] = to;
	res["amount"] = static_cast<double>(route->amount()->value());
	res["sidechain"] = route->isSidechain();
	res["pdc_delay_samples"] = static_cast<int>(route->pdcDelaySamples());
	res["total_latency_samples"] = static_cast<int>(mixer->totalLatencySamples());
	return res;
}

QJsonObject OpenLoopsRpcServer::handleRemoveSend(const QJsonObject& params)
{
	auto* mixer = Engine::mixer();
	if (!mixer) { return QJsonObject{ {"_error", "Mixer unavailable"} }; }

	const int from = params.value("from").toInt(-1);
	const int to = params.value("to").toInt(-1);
	if (from < 0 || from >= mixer->numChannels() || to < 0 || to >= mixer->numChannels())
	{
		return QJsonObject{ {"_error", "Channel index out of range"} };
	}

	mixer->deleteChannelSend(from, to);
	mixer->recalculateLatencyCompensation();

	QJsonObject res;
	res["removed"] = true;
	res["from"] = from;
	res["to"] = to;
	res["total_latency_samples"] = static_cast<int>(mixer->totalLatencySamples());
	return res;
}

QJsonObject OpenLoopsRpcServer::handleGetPdc(const QJsonObject&)
{
	auto* mixer = Engine::mixer();
	auto* ae = Engine::audioEngine();
	const double sr = ae ? static_cast<double>(ae->outputSampleRate()) : 44100.0;

	QJsonObject res;
	res["sample_rate"] = sr;

	if (mixer)
	{
		mixer->recalculateLatencyCompensation();
		const int totalSamples = static_cast<int>(mixer->totalLatencySamples());
		res["total_latency_samples"] = totalSamples;
		res["total_latency_ms"] = sr > 0.0 ? (static_cast<double>(totalSamples) * 1000.0 / sr) : 0.0;

		QJsonArray chArr;
		for (int i = 0; i < mixer->numChannels(); ++i)
		{
			const MixerChannel* ch = mixer->mixerChannel(i);
			QJsonObject c;
			c["index"] = i;
			c["name"] = ch->m_name;
			c["input_arrival_samples"] = static_cast<int>(ch->inputArrivalLatencySamples());
			c["fx_latency_samples"] = static_cast<int>(ch->m_fxChain.latencySamples());
			c["output_latency_samples"] = static_cast<int>(ch->outputLatencySamples());
			c["direct_pdc_delay_samples"] = static_cast<int>(ch->directPdcDelaySamples());
			chArr.append(c);
		}
		res["channels"] = chArr;
	}

	if (ae)
	{
		QJsonArray busArr;
		for (const AudioBusHandle* bus : ae->audioBusHandles())
		{
			if (!bus) { continue; }
			QJsonObject b;
			b["name"] = bus->name();
			b["mixer_channel"] = bus->nextMixerChannel();
			b["latency_samples"] = static_cast<int>(bus->latencySamples());
			b["pdc_delay_samples"] = static_cast<int>(bus->pdcDelaySamples());
			busArr.append(b);
		}
		res["buses"] = busArr;
	}

	return res;
}

QJsonObject OpenLoopsRpcServer::handleListGrooveStyles(const QJsonObject&)
{
	QJsonArray arr;
	for (const auto& info : GrooveGenerator::styles())
	{
		QJsonObject o;
		o["id"] = info.id;
		o["name"] = info.displayName;
		o["description"] = info.description;
		o["suggested_bpm"] = info.suggestedBpm;
		o["default_swing"] = static_cast<double>(info.defaultSwing);
		arr.append(o);
	}
	return QJsonObject{ {"styles", arr} };
}

QJsonObject OpenLoopsRpcServer::handleGenerateGroove(const QJsonObject& params)
{
	InstrumentTrack* track = findInstrumentTrack(params.value("track"));
	if (!track) { return QJsonObject{ {"_error", "Track not found"} }; }

	GrooveParams gp;
	const QString styleId = params.value("style").toString(QStringLiteral("house"));
	bool styleFound = false;
	gp.style = GrooveGenerator::styleFromId(styleId, &styleFound);
	const auto info = GrooveGenerator::styleInfo(gp.style);

	gp.complexity = static_cast<float>(params.value("complexity").toDouble(0.5));
	gp.intensity = static_cast<float>(params.value("intensity").toDouble(0.7));
	gp.swing = static_cast<float>(params.value("swing").toDouble(static_cast<double>(info.defaultSwing)));
	gp.humanize = static_cast<float>(params.value("humanize").toDouble(0.1));
	gp.fillAmount = static_cast<float>(params.value("fill").toDouble(0.5));
	gp.bars = params.value("bars").toInt(2);
	gp.seed = static_cast<uint32_t>(std::max(1, params.value("seed").toInt(1)));
	gp.enableKick = params.value("kick").toBool(true);
	gp.enableSnare = params.value("snare").toBool(true);
	gp.enableHats = params.value("hats").toBool(true);
	gp.enablePerc = params.value("perc").toBool(true);

	const int startBar = std::max(0, params.value("bar").toInt(0));
	const int noteCount = GrooveGenerator::applyToTrack(track, gp, startBar);

	QJsonObject res;
	res["track"] = track->name();
	res["style"] = info.id;
	res["style_name"] = info.displayName;
	res["suggested_bpm"] = info.suggestedBpm;
	res["bars"] = std::clamp(gp.bars, 1, 8);
	res["note_count"] = noteCount;
	return res;
}

QJsonObject OpenLoopsRpcServer::handleListPlugins(const QJsonObject&)
{
	QJsonArray builtinInst;
	for (const Plugin::Descriptor* d : getPluginFactory()->descriptors(Plugin::Type::Instrument))
	{
		if (!d || !d->name) { continue; }
		QJsonObject o;
		o["name"] = QString::fromUtf8(d->name);
		o["display_name"] = d->displayName ? QString::fromUtf8(d->displayName) : o["name"].toString();
		builtinInst.append(o);
	}

	QJsonArray builtinFx;
	for (const Plugin::Descriptor* d : getPluginFactory()->descriptors(Plugin::Type::Effect))
	{
		if (!d || !d->name) { continue; }
		QJsonObject o;
		o["name"] = QString::fromUtf8(d->name);
		o["display_name"] = d->displayName ? QString::fromUtf8(d->displayName) : o["name"].toString();
		builtinFx.append(o);
	}

	QJsonArray clapInst;
	QJsonArray clapFx;
	if (auto* mgr = Engine::getClapManager())
	{
		for (const auto& [id, info] : mgr->plugins())
		{
			QJsonObject o;
			o["id"] = QString::fromStdString(info.id);
			o["name"] = QString::fromStdString(info.name);
			o["vendor"] = QString::fromStdString(info.vendor);
			o["version"] = QString::fromStdString(info.version);
			if (info.isInstrument()) { clapInst.append(o); }
			else { clapFx.append(o); }
		}
	}

	QJsonObject res;
	res["builtin_instruments"] = builtinInst;
	res["builtin_effects"] = builtinFx;
	res["clap_instruments"] = clapInst;
	res["clap_effects"] = clapFx;
	return res;
}

QJsonObject OpenLoopsRpcServer::handleFreezeTrack(const QJsonObject& params)
{
	auto* track = findInstrumentTrack(params.value("track"));
	if (!track)
	{
		QJsonObject err;
		err["_error"] = QStringLiteral("Track not found");
		return err;
	}

	TrackFreezer::FreezeOptions opts;
	opts.outputDir = params.value("output_dir").toString();
	opts.tailSeconds = static_cast<float>(params.value("tail_seconds").toDouble(0.5));
	opts.bars = params.value("bars").toInt(0);
	opts.includeMixerFx = params.value("include_mixer_fx").toBool(true);

	const auto fr = TrackFreezer::freezeTrack(track, opts);
	if (!fr.ok)
	{
		QJsonObject err;
		err["_error"] = fr.error;
		return err;
	}

	QJsonObject res;
	res["track"] = track->name();
	res["frozen_track"] = fr.frozenTrackName;
	res["wav_path"] = fr.wavPath;
	res["rendered_frames"] = fr.renderedFrames;
	res["sample_rate"] = static_cast<int>(fr.sampleRate);
	res["peak_amplitude"] = static_cast<double>(fr.peakAmplitude);
	res["mixer_channel"] = fr.mixerChannel;
	res["frozen"] = true;
	return res;
}

QJsonObject OpenLoopsRpcServer::handleUnfreezeTrack(const QJsonObject& params)
{
	auto* track = findInstrumentTrack(params.value("track"));
	if (!track)
	{
		QJsonObject err;
		err["_error"] = QStringLiteral("Track not found");
		return err;
	}

	const bool removeFile = params.value("remove_file").toBool(false);
	if (!TrackFreezer::unfreezeTrack(track, removeFile))
	{
		QJsonObject err;
		err["_error"] = QStringLiteral("Track is not currently frozen");
		return err;
	}

	QJsonObject res;
	res["track"] = track->name();
	res["frozen"] = false;
	res["muted"] = track->isMuted();
	return res;
}

QJsonObject OpenLoopsRpcServer::handleRecordStatus(const QJsonObject&)
{
	QJsonObject res;
	AudioEngine* ae = Engine::audioEngine();
	AudioRecorder* rec = ae ? ae->audioRecorder() : nullptr;
	res["supports_capture"] = ae && ae->audioDev() && ae->audioDev()->supportsCapture();
	res["audio_device"] = ae ? ae->audioDevName() : QString{};
	res["recording"] = rec && rec->isRecording();
	res["in_count_in"] = rec && rec->isInCountIn();
	res["waiting_for_input"] = rec && rec->isWaitingForInput();
	res["count_in_bars"] = rec ? rec->countInBars() : 0;
	res["count_in_beats_remaining"] = rec ? rec->countInBeatsRemaining() : 0;
	res["auto_threshold"] = rec && rec->isAutoThresholdEnabled();
	res["auto_threshold_db"] = rec ? static_cast<double>(rec->autoThresholdDb()) : -36.0;
	res["latency_comp_enabled"] = rec && rec->isLatencyCompEnabled();
	res["latency_offset_ms"] = rec ? static_cast<double>(rec->latencyOffsetMs()) : 0.0;
	res["latency_comp_frames"] = (rec && ae) ? static_cast<int>(rec->effectiveLatencyCompFrames(ae->inputSampleRate())) : 0;
	res["loop_auto_takes"] = rec && rec->isLoopAutoTakeLanes();
	res["punch_in_out"] = rec && rec->isPunchInOutEnabled();
	res["punch_in_tick"] = rec ? static_cast<int>(rec->punchInPos().getTicks()) : -1;
	res["punch_out_tick"] = rec ? static_cast<int>(rec->punchOutPos().getTicks()) : -1;
	res["waiting_for_punch_in"] = rec && rec->isWaitingForPunchIn();
	res["punch_active"] = rec && rec->isPunchActive();
	res["retro_enabled"] = rec && rec->isRetroCaptureEnabled();
	res["retro_available_seconds"] = rec ? rec->retroAvailableSeconds() : 0.0;
	res["take_number"] = rec ? rec->takeNumber() : 1;
	res["frames_recorded"] = rec ? static_cast<int>(rec->framesRecorded()) : 0;
	res["dropped_frames"] = rec ? static_cast<int>(rec->droppedFrames()) : 0;
	res["seconds_recorded"] = rec ? rec->recordedSeconds() : 0.0;
	res["input_gain_db"] = rec ? static_cast<double>(rec->inputGainDb()) : 0.0;
	res["input_mode"] = rec ? static_cast<int>(rec->inputChannelMode()) : 0;
	res["input_peak_left"] = rec ? static_cast<double>(rec->inputPeakLeft()) : 0.0;
	res["input_peak_right"] = rec ? static_cast<double>(rec->inputPeakRight()) : 0.0;
	res["wav_path"] = rec ? rec->currentWavPath() : QString{};
	return res;
}

QJsonObject OpenLoopsRpcServer::handleTrackArm(const QJsonObject& params)
{
	Song* song = Engine::getSong();
	if (!song)
	{
		QJsonObject err;
		err["_error"] = QStringLiteral("No active song");
		return err;
	}

	const QString trackName = params.value("track").toString();
	SampleTrack* target = nullptr;
	for (Track* t : song->tracks())
	{
		if (auto* st = dynamic_cast<SampleTrack*>(t))
		{
			if (trackName.isEmpty() || st->name().compare(trackName, Qt::CaseInsensitive) == 0)
			{
				target = st;
				break;
			}
		}
	}

	if (!target)
	{
		target = dynamic_cast<SampleTrack*>(Track::create(Track::Type::Sample, song));
		if (!target)
		{
			QJsonObject err;
			err["_error"] = QStringLiteral("Failed to create audio track");
			return err;
		}
		target->setName(trackName.isEmpty() ? QStringLiteral("Audio Rec 1") : trackName);
	}

	if (params.contains("armed")) { target->setRecordArmed(params.value("armed").toBool(true)); }
	else { target->setRecordArmed(true); }

	if (params.contains("monitor")) { target->setMonitorInput(params.value("monitor").toBool(false)); }

	QJsonObject res;
	res["track"] = target->name();
	res["armed"] = target->isRecordArmed();
	res["monitor"] = target->isMonitorInput();
	return res;
}

QJsonObject OpenLoopsRpcServer::handleRecordStart(const QJsonObject& params)
{
	AudioEngine* ae = Engine::audioEngine();
	AudioRecorder* rec = ae ? ae->audioRecorder() : nullptr;
	Song* song = Engine::getSong();
	if (!rec || !song)
	{
		QJsonObject err;
		err["_error"] = QStringLiteral("Audio recorder not initialized");
		return err;
	}

	if (params.contains("input_gain_db")) { rec->setInputGainDb(static_cast<float>(params.value("input_gain_db").toDouble(0.0))); }
	if (params.contains("input_mode")) { rec->setInputChannelMode(static_cast<InputChannelMode>(params.value("input_mode").toInt(0))); }
	if (params.contains("count_in_bars")) { rec->setCountInBars(params.value("count_in_bars").toInt(0)); }
	if (params.contains("latency_comp")) { rec->setLatencyCompEnabled(params.value("latency_comp").toBool(true)); }
	if (params.contains("latency_offset_ms")) { rec->setLatencyOffsetMs(static_cast<float>(params.value("latency_offset_ms").toDouble(0.0))); }
	if (params.contains("loop_auto_takes")) { rec->setLoopAutoTakeLanes(params.value("loop_auto_takes").toBool(true)); }
	if (params.contains("punch_in_out")) { rec->setPunchInOutEnabled(params.value("punch_in_out").toBool(false)); }
	if (params.contains("punch_in_tick") && params.contains("punch_out_tick"))
	{
		rec->setPunchRange(TimePos(params.value("punch_in_tick").toInt(-1)), TimePos(params.value("punch_out_tick").toInt(-1)));
	}
	if (params.contains("auto_threshold_db"))
	{
		rec->setAutoThresholdDb(static_cast<float>(params.value("auto_threshold_db").toDouble(-36.0)));
		rec->setAutoThresholdEnabled(params.value("auto_threshold").toBool(true));
	}
	else if (params.contains("auto_threshold"))
	{
		rec->setAutoThresholdEnabled(params.value("auto_threshold").toBool(false));
	}

	SampleTrack* target = nullptr;
	const QString trackName = params.value("track").toString();
	for (Track* t : song->tracks())
	{
		if (auto* st = dynamic_cast<SampleTrack*>(t))
		{
			if (!trackName.isEmpty() && st->name().compare(trackName, Qt::CaseInsensitive) == 0)
			{
				target = st;
				break;
			}
			if (trackName.isEmpty() && st->isRecordArmed())
			{
				target = st;
				break;
			}
		}
	}

	if (!target)
	{
		target = dynamic_cast<SampleTrack*>(Track::create(Track::Type::Sample, song));
		if (target)
		{
			target->setName(trackName.isEmpty() ? QStringLiteral("Audio Rec 1") : trackName);
			target->setRecordArmed(true);
		}
	}

	const QString outputDir = params.value("output_dir").toString();
	const TimePos startPos(params.value("start_tick").toInt(song->getPlayPos(Song::PlayMode::Song).getTicks()));
	if (!rec->startRecording(target, startPos, ae->inputSampleRate(), outputDir))
	{
		QJsonObject err;
		err["_error"] = QStringLiteral("Failed to start audio recording");
		return err;
	}

	QJsonObject res;
	res["recording"] = true;
	res["track"] = target ? target->name() : QString{};
	res["wav_path"] = rec->currentWavPath();
	res["count_in_bars"] = rec->countInBars();
	res["auto_threshold"] = rec->isAutoThresholdEnabled();
	res["take_number"] = rec->takeNumber();
	return res;
}

QJsonObject OpenLoopsRpcServer::handleRecordStop(const QJsonObject& params)
{
	AudioEngine* ae = Engine::audioEngine();
	AudioRecorder* rec = ae ? ae->audioRecorder() : nullptr;
	if (!rec)
	{
		QJsonObject err;
		err["_error"] = QStringLiteral("Audio recorder not initialized");
		return err;
	}

	const bool createClip = params.value("create_clip").toBool(true);
	const RecordingResult rr = rec->stopRecording(createClip);

	QJsonObject res;
	res["ok"] = rr.ok;
	res["wav_path"] = rr.wavPath;
	res["frames_recorded"] = static_cast<int>(rr.framesRecorded);
	res["dropped_frames"] = static_cast<int>(rr.droppedFrames);
	res["sample_rate"] = static_cast<int>(rr.sampleRate);
	res["created_clip"] = rr.createdClip != nullptr;
	if (!rr.error.isEmpty()) { res["error"] = rr.error; }
	return res;
}

QJsonObject OpenLoopsRpcServer::handleRecordSplitTake(const QJsonObject& params)
{
	AudioEngine* ae = Engine::audioEngine();
	AudioRecorder* rec = ae ? ae->audioRecorder() : nullptr;
	Song* song = Engine::getSong();
	if (!rec || !rec->isRecording())
	{
		return QJsonObject{ {"_error", QStringLiteral("Recorder is not active")} };
	}

	const TimePos nextPos(params.value("next_tick").toInt(song ? song->getPlayPos(Song::PlayMode::Song).getTicks() : 0));
	const bool mutePrev = params.value("mute_previous").toBool(false);
	const bool useTakeLanes = params.value("use_take_lanes").toBool(true);
	const RecordingResult prev = rec->splitTake(nextPos, mutePrev, useTakeLanes);

	QJsonObject res;
	res["previous_ok"] = prev.ok;
	res["previous_wav_path"] = prev.wavPath;
	res["previous_frames"] = static_cast<int>(prev.framesRecorded);
	res["take_number"] = rec->takeNumber();
	res["new_wav_path"] = rec->currentWavPath();
	return res;
}

QJsonObject OpenLoopsRpcServer::handleRecordDumpRetro(const QJsonObject& params)
{
	AudioEngine* ae = Engine::audioEngine();
	AudioRecorder* rec = ae ? ae->audioRecorder() : nullptr;
	Song* song = Engine::getSong();
	if (!rec || !song)
	{
		return QJsonObject{ {"_error", QStringLiteral("Audio recorder not initialized")} };
	}

	SampleTrack* target = nullptr;
	const QString trackName = params.value("track").toString();
	if (!trackName.isEmpty())
	{
		for (Track* t : song->tracks())
		{
			if (auto* st = dynamic_cast<SampleTrack*>(t); st && st->name().compare(trackName, Qt::CaseInsensitive) == 0)
			{
				target = st;
				break;
			}
		}
	}

	const double maxSec = params.value("seconds").toDouble(20.0);
	const TimePos startPos(params.value("start_tick").toInt(song->getPlayPos(Song::PlayMode::Song).getTicks()));
	const QString outputDir = params.value("output_dir").toString();
	const RecordingResult rr = rec->dumpRetrospectiveCapture(target, maxSec, startPos, outputDir);
	if (!rr.ok)
	{
		return QJsonObject{ {"_error", rr.error} };
	}

	QJsonObject res;
	res["ok"] = true;
	res["track"] = rr.track ? rr.track->name() : QString{};
	res["wav_path"] = rr.wavPath;
	res["frames_recorded"] = static_cast<int>(rr.framesRecorded);
	res["sample_rate"] = static_cast<int>(rr.sampleRate);
	return res;
}

QJsonObject OpenLoopsRpcServer::handleTrackTakeLanes(const QJsonObject& params)
{
	Song* song = Engine::getSong();
	if (!song) { return QJsonObject{ {"_error", QStringLiteral("No active song")} }; }

	const QString trackName = params.value("track").toString();
	SampleTrack* track = nullptr;
	for (Track* t : song->tracks())
	{
		if (auto* st = dynamic_cast<SampleTrack*>(t))
		{
			if (trackName.isEmpty() || st->name().compare(trackName, Qt::CaseInsensitive) == 0)
			{
				track = st;
				break;
			}
		}
	}
	if (!track) { return QJsonObject{ {"_error", QStringLiteral("SampleTrack not found")} }; }

	if (params.contains("expanded")) { track->setTakeLanesExpanded(params.value("expanded").toBool()); }
	if (params.contains("solo_lane")) { track->setSoloTakeLane(params.value("solo_lane").toInt(-1)); }
	if (params.contains("auto_crossfade")) { track->setAutoCrossfadeEnabled(params.value("auto_crossfade").toBool(true)); }

	QJsonObject res;
	res["track"] = track->name();
	res["num_take_lanes"] = track->numTakeLanes();
	res["expanded"] = track->takeLanesExpanded();
	res["solo_lane"] = track->soloTakeLane();
	res["auto_crossfade"] = track->autoCrossfadeEnabled();
	res["clip_count"] = track->numOfClips();
	return res;
}

QJsonObject OpenLoopsRpcServer::handleTrackCompTake(const QJsonObject& params)
{
	Song* song = Engine::getSong();
	if (!song) { return QJsonObject{ {"_error", QStringLiteral("No active song")} }; }

	const QString trackName = params.value("track").toString();
	SampleTrack* track = nullptr;
	for (Track* t : song->tracks())
	{
		if (auto* st = dynamic_cast<SampleTrack*>(t))
		{
			if (trackName.isEmpty() || st->name().compare(trackName, Qt::CaseInsensitive) == 0)
			{
				track = st;
				break;
			}
		}
	}
	if (!track) { return QJsonObject{ {"_error", QStringLiteral("SampleTrack not found")} }; }

	const int takeLane = params.value("take_lane").toInt(1);
	const tick_t startTick = params.contains("start_tick")
		? static_cast<tick_t>(params.value("start_tick").toInt(0))
		: static_cast<tick_t>(std::llround(params.value("start_bar").toDouble(0.0) * DefaultTicksPerBar));
	const tick_t endTick = params.contains("end_tick")
		? static_cast<tick_t>(params.value("end_tick").toInt(DefaultTicksPerBar))
		: static_cast<tick_t>(std::llround(params.value("end_bar").toDouble(1.0) * DefaultTicksPerBar));
	const tick_t padTicks = static_cast<tick_t>(params.value("crossfade_pad_ticks").toInt(6));

	SampleClip* comped = track->compRegionFromTake(takeLane, TimePos(startTick), TimePos(endTick), padTicks);
	if (!comped)
	{
		return QJsonObject{ {"_error", QStringLiteral("No audio found on take lane %1 in requested range").arg(takeLane)} };
	}

	QJsonObject res;
	res["ok"] = true;
	res["track"] = track->name();
	res["take_lane"] = takeLane;
	res["start_tick"] = static_cast<int>(comped->startPosition().getTicks());
	res["length_ticks"] = static_cast<int>(comped->length().getTicks());
	res["auto_xf_in_ms"] = static_cast<double>(comped->autoCrossfadeInMs());
	res["auto_xf_out_ms"] = static_cast<double>(comped->autoCrossfadeOutMs());
	return res;
}

QJsonObject OpenLoopsRpcServer::handleClipAudioTools(const QJsonObject& params)
{
	Song* song = Engine::getSong();
	if (!song)
	{
		QJsonObject err;
		err["_error"] = QStringLiteral("No active song");
		return err;
	}

	const QString trackName = params.value("track").toString();
	const int clipIndex = params.value("clip_index").toInt(0);
	SampleTrack* track = nullptr;
	for (Track* t : song->tracks())
	{
		if (auto* st = dynamic_cast<SampleTrack*>(t))
		{
			if (trackName.isEmpty() || st->name().compare(trackName, Qt::CaseInsensitive) == 0)
			{
				track = st;
				break;
			}
		}
	}
	if (!track || clipIndex < 0 || clipIndex >= static_cast<int>(track->getClips().size()))
	{
		QJsonObject err;
		err["_error"] = QStringLiteral("Sample track or clip not found");
		return err;
	}

	auto* clip = dynamic_cast<SampleClip*>(track->getClip(clipIndex));
	if (!clip)
	{
		QJsonObject err;
		err["_error"] = QStringLiteral("Target clip is not a SampleClip");
		return err;
	}

	const QString op = params.value("op").toString(QStringLiteral("analyze")).toLower();
	QJsonArray transientsArr;
	int slicesCreated = 0;

	if (op == "normalize")
	{
		const float targetDb = static_cast<float>(params.value("target_db").toDouble(-0.1));
		clip->normalizeGain(targetDb);
	}
	else if (op == "trim_silence")
	{
		const float threshDb = static_cast<float>(params.value("threshold_db").toDouble(-60.0));
		clip->setSampleBuffer(AudioTools::trimSilence(clip->sample().buffer(), threshDb, 64));
	}
	else if (op == "remove_dc")
	{
		clip->setSampleBuffer(AudioTools::removeDcOffset(clip->sample().buffer()));
	}
	else if (op == "fit_bars")
	{
		const double bars = params.value("bars").toDouble(1.0);
		const double bpm = params.value("bpm").toDouble(static_cast<double>(song->getTempo()));
		const int num = song->getTimeSigModel().getNumerator();
		const int den = song->getTimeSigModel().getDenominator();
		clip->setSampleBuffer(AudioTools::fitToBars(clip->sample().buffer(), bars, bpm, num, den));
		clip->setAutoResize(true);
		clip->updateLength();
	}
	else if (op == "time_stretch")
	{
		const double ratio = params.value("ratio").toDouble(1.0);
		clip->setSampleBuffer(AudioTools::timeStretch(clip->sample().buffer(), ratio));
		clip->setAutoResize(true);
		clip->updateLength();
	}
	else if (op == "fit_tempo")
	{
		const double srcBpm = params.value("source_bpm").toDouble(AudioTools::estimateBpm(clip->sample().buffer()));
		const double dstBpm = params.value("target_bpm").toDouble(static_cast<double>(song->getTempo()));
		if (srcBpm > 1.0)
		{
			clip->setSampleBuffer(AudioTools::fitToTempo(clip->sample().buffer(), srcBpm, dstBpm));
			clip->setAutoResize(true);
			clip->updateLength();
		}
	}
	else if (op == "pitch_shift")
	{
		const float semitones = static_cast<float>(params.value("semitones").toDouble(0.0));
		clip->setSampleBuffer(AudioTools::pitchShiftPreserveDuration(clip->sample().buffer(), semitones));
	}
	else if (op == "detect_transients")
	{
		const float sens = static_cast<float>(params.value("sensitivity").toDouble(0.5));
		const float minGapMs = static_cast<float>(params.value("min_gap_ms").toDouble(60.0));
		const auto markers = AudioTools::detectTransients(clip->sample().buffer(), sens, minGapMs);
		for (f_cnt_t m : markers)
		{
			transientsArr.append(static_cast<qint64>(m));
		}
	}
	else if (op == "slice_transients")
	{
		const float sens = static_cast<float>(params.value("sensitivity").toDouble(0.5));
		const float minGapMs = static_cast<float>(params.value("min_gap_ms").toDouble(60.0));
		slicesCreated = AudioTools::sliceAtTransients(clip, sens, minGapMs);
	}
	else if (op == "set_props")
	{
		if (params.contains("gain_db")) { clip->setGainDb(static_cast<float>(params.value("gain_db").toDouble())); }
		if (params.contains("pitch_semitones")) { clip->setPitchSemitones(static_cast<float>(params.value("pitch_semitones").toDouble())); }
		if (params.contains("fade_in_ms")) { clip->setFadeInMs(static_cast<float>(params.value("fade_in_ms").toDouble())); }
		if (params.contains("fade_out_ms")) { clip->setFadeOutMs(static_cast<float>(params.value("fade_out_ms").toDouble())); }
		if (params.contains("declick_mode")) { clip->setDeclickMode(static_cast<DeclickMode>(params.value("declick_mode").toInt())); }
		if (params.contains("invert_phase")) { clip->setInvertPhase(params.value("invert_phase").toBool()); }
		if (params.contains("swap_stereo")) { clip->setSwapStereo(params.value("swap_stereo").toBool()); }
		if (params.contains("mono_sum")) { clip->setMonoSum(params.value("mono_sum").toBool()); }
	}

	const AudioStats stats = AudioTools::analyze(clip->sample().buffer());
	const PitchEstimate pitch = AudioTools::estimatePitch(clip->sample().buffer());
	QJsonObject res;
	res["track"] = track->name();
	res["clip_index"] = clipIndex;
	res["gain_db"] = static_cast<double>(clip->gainDb());
	res["pitch_semitones"] = static_cast<double>(clip->pitchSemitones());
	res["fade_in_ms"] = static_cast<double>(clip->fadeInMs());
	res["fade_out_ms"] = static_cast<double>(clip->fadeOutMs());
	res["declick_mode"] = static_cast<int>(clip->declickMode());
	res["peak_db"] = static_cast<double>(stats.peakDb);
	res["rms_db"] = static_cast<double>(stats.rmsDb);
	res["frames"] = static_cast<int>(stats.numFrames);
	res["detected_pitch_hz"] = pitch.valid ? static_cast<double>(pitch.frequencyHz) : 0.0;
	res["detected_note"] = pitch.valid ? pitch.noteName : QStringLiteral("--");
	if (op == "detect_transients")
	{
		res["transients"] = transientsArr;
		res["transient_count"] = transientsArr.size();
	}
	if (op == "slice_transients")
	{
		res["slices_created"] = slicesCreated;
	}
	return res;
}

QJsonObject OpenLoopsRpcServer::handleConsolidate(const QJsonObject& params)
{
	TrackFreezer::ConsolidateOptions opts;
	opts.startBar = params.value("start_bar").toInt(0);
	opts.bars = params.value("bars").toInt(0);
	opts.tailSeconds = static_cast<float>(params.value("tail_seconds").toDouble(0.5));
	opts.outputDir = params.value("output_dir").toString();
	if (params.contains("name") && !params.value("name").toString().isEmpty())
	{
		opts.trackName = params.value("name").toString();
	}
	opts.muteSourceTracks = params.value("mute_sources").toBool(false);

	const TrackFreezer::FreezeResult fr = TrackFreezer::consolidateRange(opts);
	if (!fr.ok)
	{
		return QJsonObject{ {"_error", fr.error} };
	}

	QJsonObject res;
	res["ok"] = true;
	res["track"] = fr.frozenTrackName;
	res["wav_path"] = fr.wavPath;
	res["rendered_frames"] = fr.renderedFrames;
	res["sample_rate"] = static_cast<int>(fr.sampleRate);
	res["peak_amplitude"] = static_cast<double>(fr.peakAmplitude);
	return res;
}

QJsonObject OpenLoopsRpcServer::handlePatternSteps(const QJsonObject& params)
{
	PatternStore* ps = Engine::patternStore();
	if (!ps)
	{
		return QJsonObject{ {"_error", "PatternStore unavailable"} };
	}

	if (params.contains("swing"))
	{
		ps->setSwingPercent(static_cast<float>(params.value("swing").toDouble(0.0)));
	}

	const int patternIdx = std::max(0, params.value("pattern").toInt(ps->currentPattern()));

	QList<InstrumentTrack*> patTracks;
	for (Track* t : ps->tracks())
	{
		if (t->type() == Track::Type::Instrument)
		{
			patTracks.append(static_cast<InstrumentTrack*>(t));
		}
	}

	// If no track is specified, return swing + summary of all pattern tracks
	if (!params.contains("track") || params.value("track").isNull())
	{
		QJsonArray tracksArr;
		for (int i = 0; i < patTracks.size(); ++i)
		{
			InstrumentTrack* it = patTracks[i];
			QJsonObject obj;
			obj["index"] = i;
			obj["name"] = it->name();
			if (patternIdx < it->numOfClips())
			{
				if (const auto* mc = dynamic_cast<MidiClip*>(it->getClip(patternIdx)))
				{
					obj["steps"] = mc->stepCount();
					obj["division"] = MidiClip::stepDivisionLabel(mc->stepDivision());
					obj["loop_ticks"] = static_cast<int>(mc->stepLoopTicks());
					obj["ascii"] = mc->toAsciiPattern(true);
				}
			}
			tracksArr.append(obj);
		}
		QJsonObject res;
		res["pattern"] = patternIdx;
		res["swing"] = static_cast<double>(ps->swingPercent());
		res["tracks"] = tracksArr;
		return res;
	}

	// Resolve target track inside PatternStore
	InstrumentTrack* target = nullptr;
	const QJsonValue trackRef = params.value("track");
	if (trackRef.isDouble())
	{
		const int idx = trackRef.toInt(-1);
		if (idx >= 0 && idx < patTracks.size()) { target = patTracks[idx]; }
	}
	else if (trackRef.isString())
	{
		const QString needle = trackRef.toString().trimmed();
		for (InstrumentTrack* it : patTracks)
		{
			if (it->name().compare(needle, Qt::CaseInsensitive) == 0)
			{
				target = it;
				break;
			}
		}
	}
	if (!target)
	{
		return QJsonObject{ {"_error", "Pattern track not found"} };
	}

	if (patternIdx >= target->numOfClips())
	{
		target->createClipsForPattern(patternIdx);
	}
	auto* clip = dynamic_cast<MidiClip*>(target->getClip(patternIdx));
	if (!clip)
	{
		return QJsonObject{ {"_error", "Failed to access pattern MidiClip"} };
	}

	if (params.contains("division"))
	{
		bool ok = false;
		const auto div = MidiClip::stepDivisionFromString(params.value("division").toString(), &ok);
		if (!ok)
		{
			return QJsonObject{ {"_error", QStringLiteral("Invalid step division: %1").arg(params.value("division").toString())} };
		}
		clip->setStepDivision(div, false);
	}

	if (params.contains("steps"))
	{
		clip->setStepCount(params.value("steps").toInt(clip->stepCount()));
	}

	if (params.value("clear").toBool(false))
	{
		clip->clear();
	}

	if (params.contains("fill_every"))
	{
		const int interval = std::max(1, params.value("fill_every").toInt(4));
		const int offset = std::max(0, params.value("offset").toInt(0));
		clip->fillEveryNSteps(interval, offset);
	}

	if (params.contains("euclidean") && params.value("euclidean").isObject())
	{
		const QJsonObject eu = params.value("euclidean").toObject();
		const int steps = eu.value("steps").toInt(clip->stepCount());
		const int hits = eu.value("hits").toInt(4);
		const int rotation = eu.value("rotation").toInt(0);
		const volume_t vel = static_cast<volume_t>(std::clamp(eu.value("velocity").toInt(static_cast<int>(DefaultVolume)),
			static_cast<int>(MinVolume), static_cast<int>(MaxVolume)));
		clip->applyEuclidean(hits, steps, rotation, vel);
	}

	if (params.contains("ascii"))
	{
		const QString asciiStr = params.value("ascii").toString();
		if (!clip->applyAsciiPattern(asciiStr))
		{
			return QJsonObject{ {"_error", "Invalid or empty ASCII step pattern"} };
		}
	}

	if (params.contains("rotate"))
	{
		clip->rotateSteps(params.value("rotate").toInt(0));
	}

	if (params.contains("humanize"))
	{
		if (params.value("humanize").isBool() && params.value("humanize").toBool())
		{
			clip->humanizeSteps(16, 2, 0);
		}
		else if (params.value("humanize").isObject())
		{
			const QJsonObject hu = params.value("humanize").toObject();
			const int spread = hu.value("velocity").toInt(16);
			const int maxShift = hu.value("shift").toInt(2);
			const uint32_t seed = static_cast<uint32_t>(std::max(0, hu.value("seed").toInt(0)));
			clip->humanizeSteps(spread, maxShift, seed);
		}
	}

	if (auto* song = Engine::getSong())
	{
		song->setModified();
	}

	QJsonObject res;
	res["track"] = target->name();
	res["pattern"] = patternIdx;
	res["steps"] = clip->stepCount();
	res["division"] = MidiClip::stepDivisionLabel(clip->stepDivision());
	res["loop_ticks"] = static_cast<int>(clip->stepLoopTicks());
	res["ascii"] = clip->toAsciiPattern(true);
	res["swing"] = static_cast<double>(ps->swingPercent());
	return res;
}

QJsonObject OpenLoopsRpcServer::handleAddEffect(const QJsonObject& params)
{
	QString targetLabel;
	EffectChain* chain = resolveEffectChain(params, &targetLabel);
	if (!chain)
	{
		return QJsonObject{ {"_error", "Target mixer channel or track not found"} };
	}

	const QString fxQuery = params.value("effect").toString().trimmed();
	if (fxQuery.isEmpty())
	{
		return QJsonObject{ {"_error", "Missing required parameter: effect"} };
	}

	// Resolve built-in effect descriptor or CLAP effect ID
	QString builtinPluginName;
	QString matchedClapId;
	const QString normQuery = normalizeParamName(fxQuery);

	for (const Plugin::Descriptor* d : getPluginFactory()->descriptors(Plugin::Type::Effect))
	{
		if (!d || !d->name) { continue; }
		const QString pName = QString::fromUtf8(d->name);
		const QString dName = d->displayName ? QString::fromUtf8(d->displayName) : pName;
		if (pName.compare(fxQuery, Qt::CaseInsensitive) == 0
			|| normalizeParamName(pName) == normQuery
			|| normalizeParamName(dName) == normQuery)
		{
			builtinPluginName = pName;
			break;
		}
	}

	if (builtinPluginName.isEmpty())
	{
		if (auto* clapMgr = Engine::getClapManager())
		{
			if (const auto* exact = clapMgr->getPluginInfo(fxQuery.toStdString());
				exact && !exact->isInstrument())
			{
				matchedClapId = QString::fromStdString(exact->id);
			}
			else
			{
				const QString qLower = fxQuery.toLower();
				for (const auto& [cid, info] : clapMgr->plugins())
				{
					if (info.isInstrument()) { continue; }
					const QString idQ = QString::fromStdString(cid).toLower();
					const QString nameQ = QString::fromStdString(info.name).toLower();
					if (idQ.contains(qLower) || nameQ.contains(qLower))
					{
						matchedClapId = QString::fromStdString(cid);
						break;
					}
				}
			}
		}
	}

	if (builtinPluginName.isEmpty() && matchedClapId.isEmpty())
	{
		// Fuzzy substring fallback against built-in effects
		for (const Plugin::Descriptor* d : getPluginFactory()->descriptors(Plugin::Type::Effect))
		{
			if (!d || !d->name) { continue; }
			const QString pName = QString::fromUtf8(d->name);
			const QString dName = d->displayName ? QString::fromUtf8(d->displayName) : pName;
			if (normalizeParamName(pName).contains(normQuery) || normalizeParamName(dName).contains(normQuery))
			{
				builtinPluginName = pName;
				break;
			}
		}
	}

	if (builtinPluginName.isEmpty() && matchedClapId.isEmpty())
	{
		return QJsonObject{ {"_error", QStringLiteral("Effect plugin not found: %1").arg(fxQuery)} };
	}

	// Idempotent reuse when requested (default true)
	if (params.value("reuse").toBool(true))
	{
		const auto& existing = chain->effects();
		for (size_t i = 0; i < existing.size(); ++i)
		{
			Effect* fx = existing[i];
			if (!fx) { continue; }
			const QString existingKey = fx->descriptor() && fx->descriptor()->name
				? QString::fromUtf8(fx->descriptor()->name)
				: QString();
			const QString existingName = fx->displayName();
			const bool matches = !builtinPluginName.isEmpty()
				? (existingKey.compare(builtinPluginName, Qt::CaseInsensitive) == 0)
				: (normalizeParamName(existingName).contains(normQuery)
					|| existingName.compare(matchedClapId, Qt::CaseInsensitive) == 0);
			if (matches)
			{
				QJsonObject res;
				res["target"] = targetLabel;
				res["index"] = static_cast<int>(i);
				res["name"] = existingName;
				res["plugin"] = existingKey;
				res["enabled"] = fx->isEnabled();
				res["reused"] = true;
				return res;
			}
		}
	}

	Effect* fx = nullptr;
	if (!matchedClapId.isEmpty())
	{
		Plugin::Descriptor::SubPluginFeatures::Key key;
		key.name = matchedClapId;
		key.attributes["id"] = matchedClapId;
		fx = Effect::instantiate("clapeffect", chain, &key);
	}
	else
	{
		Plugin::Descriptor::SubPluginFeatures::Key key;
		key.name = builtinPluginName;
		fx = Effect::instantiate(builtinPluginName, chain, &key);
	}

	if (!fx || !fx->isOkay())
	{
		delete fx;
		return QJsonObject{ {"_error", QStringLiteral("Failed to instantiate effect: %1").arg(fxQuery)} };
	}

	chain->appendEffect(fx);
	if (auto* mixer = Engine::mixer())
	{
		mixer->recalculateLatencyCompensation();
	}
	if (auto* song = Engine::getSong())
	{
		song->setModified();
	}

	QJsonObject res;
	res["target"] = targetLabel;
	res["index"] = static_cast<int>(chain->effects().size()) - 1;
	res["name"] = fx->displayName();
	res["plugin"] = fx->descriptor() && fx->descriptor()->name
		? QString::fromUtf8(fx->descriptor()->name)
		: builtinPluginName;
	if (!matchedClapId.isEmpty()) { res["clap_id"] = matchedClapId; }
	res["enabled"] = fx->isEnabled();
	res["latency_samples"] = static_cast<int>(fx->latencySamples());
	res["reused"] = false;
	return res;
}

QJsonObject OpenLoopsRpcServer::handleListEffects(const QJsonObject& params)
{
	QString targetLabel;
	EffectChain* chain = resolveEffectChain(params, &targetLabel);
	if (!chain)
	{
		return QJsonObject{ {"_error", "Target mixer channel or track not found"} };
	}

	const bool includeParams = params.value("include_params").toBool(true);
	QJsonArray arr;
	const auto& effects = chain->effects();
	for (size_t i = 0; i < effects.size(); ++i)
	{
		Effect* fx = effects[i];
		if (!fx) { continue; }
		QJsonObject o;
		o["index"] = static_cast<int>(i);
		o["name"] = fx->displayName();
		o["plugin"] = fx->descriptor() && fx->descriptor()->name
			? QString::fromUtf8(fx->descriptor()->name)
			: QString();
		o["enabled"] = fx->isEnabled();
		o["wet"] = static_cast<double>(fx->wetLevel());
		o["latency_samples"] = static_cast<int>(fx->latencySamples());

		if (includeParams)
		{
			QJsonArray pArr;
			const auto models = collectEffectParams(fx);
			for (int pi = 0; pi < models.size(); ++pi)
			{
				AutomatableModel* m = models[pi];
				QJsonObject po;
				po["index"] = pi;
				po["name"] = m->displayName();
				po["value"] = static_cast<double>(m->value<float>());
				po["min"] = static_cast<double>(m->minValue<float>());
				po["max"] = static_cast<double>(m->maxValue<float>());
				pArr.append(po);
			}
			o["params"] = pArr;
		}
		arr.append(o);
	}

	QJsonObject res;
	res["target"] = targetLabel;
	res["chain_enabled"] = chain->isEnabled();
	res["latency_samples"] = static_cast<int>(chain->latencySamples());
	res["effects"] = arr;
	return res;
}

QJsonObject OpenLoopsRpcServer::handleSetEffectParam(const QJsonObject& params)
{
	QString targetLabel;
	EffectChain* chain = resolveEffectChain(params, &targetLabel);
	if (!chain)
	{
		return QJsonObject{ {"_error", "Target mixer channel or track not found"} };
	}

	Effect* fx = findEffect(chain, params.value("effect"));
	if (!fx)
	{
		return QJsonObject{ {"_error", QStringLiteral("Effect not found: %1").arg(params.value("effect").toVariant().toString())} };
	}

	QJsonObject res;
	res["target"] = targetLabel;
	res["effect"] = fx->displayName();

	bool updated = false;
	if (params.contains("enabled"))
	{
		fx->setEnabled(params.value("enabled").toBool(true));
		res["enabled"] = fx->isEnabled();
		updated = true;
	}

	if (params.contains("param") && !params.value("param").isNull())
	{
		const auto models = collectEffectParams(fx);
		const QJsonValue paramRef = params.value("param");
		AutomatableModel* target = matchParam(models, paramRef);
		if (!target)
		{
			return QJsonObject{ {"_error", QStringLiteral("Effect parameter not found: %1").arg(paramRef.toVariant().toString())} };
		}

		const double rawVal = params.value("value").toDouble(0.0);
		const bool normalized = params.value("normalized").toBool(false);
		const float minV = target->minValue<float>();
		const float maxV = target->maxValue<float>();
		const float applied = normalized
			? minV + static_cast<float>(std::clamp(rawVal, 0.0, 1.0)) * (maxV - minV)
			: std::clamp(static_cast<float>(rawVal), minV, maxV);

		target->setValue(applied);
		res["param"] = target->displayName();
		res["value"] = static_cast<double>(target->value<float>());
		updated = true;
	}

	if (!updated)
	{
		return QJsonObject{ {"_error", "Provide either 'param' (+ 'value') or 'enabled'"} };
	}

	if (auto* mixer = Engine::mixer())
	{
		mixer->recalculateLatencyCompensation();
	}
	if (auto* song = Engine::getSong())
	{
		song->setModified();
	}
	return res;
}

QJsonObject OpenLoopsRpcServer::handleRemoveEffect(const QJsonObject& params)
{
	QString targetLabel;
	EffectChain* chain = resolveEffectChain(params, &targetLabel);
	if (!chain)
	{
		return QJsonObject{ {"_error", "Target mixer channel or track not found"} };
	}

	Effect* fx = findEffect(chain, params.value("effect"));
	if (!fx)
	{
		return QJsonObject{ {"_error", QStringLiteral("Effect not found: %1").arg(params.value("effect").toVariant().toString())} };
	}

	const QString removedName = fx->displayName();
	chain->removeEffect(fx);
	delete fx;

	if (auto* mixer = Engine::mixer())
	{
		mixer->recalculateLatencyCompensation();
	}
	if (auto* song = Engine::getSong())
	{
		song->setModified();
	}

	QJsonObject res;
	res["target"] = targetLabel;
	res["removed"] = removedName;
	res["remaining"] = static_cast<int>(chain->effects().size());
	return res;
}

QJsonObject OpenLoopsRpcServer::handleSetAutomation(const QJsonObject& params)
{
	auto* song = Engine::getSong();
	if (!song) { return QJsonObject{ {"_error", "Song not initialized"} }; }

	// Resolve target AutomatableModel:
	// 1) Effect param if "effect" is provided (on mixer channel or track)
	// 2) Instrument/track param if "track" is provided
	// 3) Mixer channel strip param if "channel" is provided
	AutomatableModel* targetModel = nullptr;
	QString targetLabel;
	const QJsonValue paramRef = params.value("param");

	if (params.contains("path") && params.value("path").isString())
	{
		const QString pathStr = params.value("path").toString().trimmed();
		targetModel = ParamPath::resolve(pathStr);
		targetLabel = pathStr;
	}
	else if (params.contains("effect") && !params.value("effect").isNull())
	{
		QString chainLabel;
		EffectChain* chain = resolveEffectChain(params, &chainLabel);
		if (!chain) { return QJsonObject{ {"_error", "Target mixer channel or track not found"} }; }
		Effect* fx = findEffect(chain, params.value("effect"));
		if (!fx) { return QJsonObject{ {"_error", "Target effect not found"} }; }
		targetModel = matchParam(collectEffectParams(fx), paramRef);
		targetLabel = QStringLiteral("%1 / %2").arg(chainLabel, fx->displayName());
	}
	else if (params.contains("track") && !params.value("track").isNull())
	{
		const bool preferPattern = params.contains("pattern") && !params.value("pattern").isNull();
		InstrumentTrack* track = findInstrumentTrack(params.value("track"), preferPattern);
		if (!track) { return QJsonObject{ {"_error", "Track not found"} }; }
		if (paramRef.isString())
		{
			targetModel = ParamPath::resolveRelativeToTrack(track, paramRef.toString(), false);
		}
		if (!targetModel)
		{
			targetModel = matchParam(collectTrackParams(track), paramRef);
		}
		targetLabel = track->name();
	}
	else if (params.contains("channel") && !params.value("channel").isNull())
	{
		MixerChannel* ch = findMixerChannel(params.value("channel"));
		if (!ch) { return QJsonObject{ {"_error", "Mixer channel not found"} }; }
		targetModel = matchParam(collectMixerChannelParams(ch), paramRef);
		targetLabel = ch->m_name;
	}
	else
	{
		return QJsonObject{ {"_error", "Specify target via 'path', 'track', 'channel', or ('track'/'channel' + 'effect')"} };
	}

	if (!targetModel)
	{
		return QJsonObject{ {"_error", QStringLiteral("Parameter not found: %1").arg(paramRef.toVariant().toString())} };
	}

	const QJsonArray pointsArr = params.value("points").toArray();
	if (pointsArr.isEmpty())
	{
		return QJsonObject{ {"_error", "Missing or empty 'points' array"} };
	}

	const int startBar = std::max(0, params.value("bar").toInt(0));
	const bool normalized = params.value("normalized").toBool(false);
	const QString autoTrackName = params.value("track_name").toString().trimmed().isEmpty()
		? QStringLiteral("Auto: %1 - %2").arg(targetLabel, targetModel->displayName())
		: params.value("track_name").toString().trimmed();

	// Reuse existing AutomationTrack with the same name if present
	AutomationTrack* autoTrack = nullptr;
	for (Track* t : song->tracks())
	{
		if (t->type() == Track::Type::Automation
			&& t->name().compare(autoTrackName, Qt::CaseInsensitive) == 0)
		{
			autoTrack = static_cast<AutomationTrack*>(t);
			break;
		}
	}
	if (!autoTrack)
	{
		autoTrack = static_cast<AutomationTrack*>(Track::create(Track::Type::Automation, song));
		if (!autoTrack) { return QJsonObject{ {"_error", "Failed to create AutomationTrack"} }; }
		autoTrack->setName(autoTrackName);
	}

	const TimePos clipPos(startBar, 0);
	AutomationClip* clip = nullptr;
	for (Clip* c : autoTrack->getClips())
	{
		if (c->startPosition() == clipPos)
		{
			clip = dynamic_cast<AutomationClip*>(c);
			break;
		}
	}
	if (!clip)
	{
		clip = dynamic_cast<AutomationClip*>(autoTrack->createClip(clipPos));
	}
	if (!clip) { return QJsonObject{ {"_error", "Failed to create AutomationClip"} }; }

	if (params.value("clear").toBool(true))
	{
		clip->clear();
	}
	clip->addObject(targetModel, true);

	const QString curve = params.value("curve").toString("linear").toLower().trimmed();
	if (curve == "discrete" || curve == "step")
	{
		clip->setProgressionType(AutomationClip::ProgressionType::Discrete);
	}
	else if (curve == "cubic" || curve == "hermite" || curve == "smooth")
	{
		clip->setProgressionType(AutomationClip::ProgressionType::CubicHermite);
	}
	else
	{
		clip->setProgressionType(AutomationClip::ProgressionType::Linear);
	}

	const float minV = targetModel->minValue<float>();
	const float maxV = targetModel->maxValue<float>();
	int maxTick = 0;
	int pointCount = 0;

	for (const QJsonValue& pv : pointsArr)
	{
		if (!pv.isObject()) { continue; }
		const QJsonObject po = pv.toObject();
		int tick = 0;
		if (po.contains("tick"))
		{
			tick = std::max(0, po.value("tick").toInt(0));
		}
		else
		{
			const double barOffset = std::max(0.0, po.value("bar").toDouble(0.0));
			tick = static_cast<int>(std::llround(barOffset * DefaultTicksPerBar));
		}

		const double rawVal = po.value("value").toDouble(0.0);
		const float applied = normalized
			? minV + static_cast<float>(std::clamp(rawVal, 0.0, 1.0)) * (maxV - minV)
			: std::clamp(static_cast<float>(rawVal), minV, maxV);

		clip->putValue(TimePos(tick), applied, false, true);
		maxTick = std::max(maxTick, tick);
		++pointCount;
	}

	const int autoBars = std::max(1, (maxTick + DefaultTicksPerBar - 1) / DefaultTicksPerBar);
	const int bars = params.contains("bars") ? std::max(1, params.value("bars").toInt(autoBars)) : autoBars;
	clip->changeLength(TimePos(bars, 0));
	song->setModified();

	QJsonObject res;
	res["track_name"] = autoTrack->name();
	res["target"] = targetLabel;
	res["param"] = targetModel->displayName();
	res["bar"] = startBar;
	res["bars"] = bars;
	res["curve"] = curve;
	res["point_count"] = pointCount;
	return res;
}

QJsonObject OpenLoopsRpcServer::handleSaveProject(const QJsonObject& params)
{
	auto* song = Engine::getSong();
	if (!song) { return QJsonObject{ {"_error", "Song not initialized"} }; }

	const QString rawPath = params.value("path").toString().trimmed();
	if (rawPath.isEmpty())
	{
		return QJsonObject{ {"_error", "Missing required parameter: path"} };
	}

	const QFileInfo fi(rawPath);
	const QString absInput = fi.absoluteFilePath();
	QDir().mkpath(fi.absolutePath());

	DataFile df(DataFile::Type::SongProject);
	const QString resolvedPath = df.nameWithExtension(absInput);

	const bool withResources = params.value("with_resources").toBool(false);
	const bool ok = song->saveProjectFile(resolvedPath, withResources);
	if (!ok)
	{
		return QJsonObject{ {"_error", QStringLiteral("Failed to save project file: %1").arg(resolvedPath)} };
	}

	QJsonObject res;
	res["saved"] = true;
	res["path"] = resolvedPath;
	return res;
}

// ============================================================================
// Helpers
// ============================================================================

InstrumentTrack* OpenLoopsRpcServer::findInstrumentTrack(const QJsonValue& trackRef,
	bool preferPatternStore,
	bool* outInPatternStore) const
{
	if (outInPatternStore) { *outInPatternStore = false; }

	auto searchContainer = [&](TrackContainer* tc) -> InstrumentTrack*
	{
		if (!tc) { return nullptr; }
		QList<InstrumentTrack*> instTracks;
		for (Track* t : tc->tracks())
		{
			if (t->type() == Track::Type::Instrument)
			{
				instTracks.append(static_cast<InstrumentTrack*>(t));
			}
		}

		if (trackRef.isDouble())
		{
			const int idx = trackRef.toInt(-1);
			return (idx >= 0 && idx < instTracks.size()) ? instTracks[idx] : nullptr;
		}
		if (trackRef.isString())
		{
			const QString needle = trackRef.toString().trimmed();
			for (InstrumentTrack* it : instTracks)
			{
				if (it->name().compare(needle, Qt::CaseInsensitive) == 0)
				{
					return it;
				}
			}
		}
		return nullptr;
	};

	if (preferPatternStore)
	{
		if (InstrumentTrack* found = searchContainer(Engine::patternStore()))
		{
			if (outInPatternStore) { *outInPatternStore = true; }
			return found;
		}
		return nullptr;
	}

	if (InstrumentTrack* found = searchContainer(Engine::getSong()))
	{
		return found;
	}
	if (InstrumentTrack* found = searchContainer(Engine::patternStore()))
	{
		if (outInPatternStore) { *outInPatternStore = true; }
		return found;
	}
	return nullptr;
}

MixerChannel* OpenLoopsRpcServer::findMixerChannel(const QJsonValue& channelRef) const
{
	auto* mixer = Engine::mixer();
	if (!mixer) { return nullptr; }

	if (channelRef.isDouble())
	{
		const int idx = channelRef.toInt(-1);
		if (idx >= 0 && idx < mixer->numChannels())
		{
			return mixer->mixerChannel(idx);
		}
		return nullptr;
	}
	if (channelRef.isString())
	{
		const QString needle = channelRef.toString().trimmed();
		bool ok = false;
		const int asInt = needle.toInt(&ok);
		if (ok && asInt >= 0 && asInt < mixer->numChannels())
		{
			return mixer->mixerChannel(asInt);
		}
		for (int i = 0; i < mixer->numChannels(); ++i)
		{
			MixerChannel* ch = mixer->mixerChannel(i);
			if (ch && ch->m_name.compare(needle, Qt::CaseInsensitive) == 0)
			{
				return ch;
			}
		}
	}
	return nullptr;
}

EffectChain* OpenLoopsRpcServer::resolveEffectChain(const QJsonObject& params, QString* outTargetLabel) const
{
	if (params.contains("channel") && !params.value("channel").isNull())
	{
		if (MixerChannel* ch = findMixerChannel(params.value("channel")))
		{
			if (outTargetLabel)
			{
				*outTargetLabel = QStringLiteral("mixer:%1 (%2)").arg(ch->index()).arg(ch->m_name);
			}
			return &ch->m_fxChain;
		}
		return nullptr;
	}
	if (params.contains("track") && !params.value("track").isNull())
	{
		const bool preferPattern = params.contains("pattern") && !params.value("pattern").isNull();
		if (InstrumentTrack* track = findInstrumentTrack(params.value("track"), preferPattern))
		{
			if (outTargetLabel)
			{
				*outTargetLabel = QStringLiteral("track:%1").arg(track->name());
			}
			return track->audioBusHandle()->effects();
		}
	}
	return nullptr;
}

Effect* OpenLoopsRpcServer::findEffect(EffectChain* chain, const QJsonValue& effectRef) const
{
	if (!chain) { return nullptr; }
	const auto& effects = chain->effects();

	if (effectRef.isDouble())
	{
		const int idx = effectRef.toInt(-1);
		return (idx >= 0 && idx < static_cast<int>(effects.size())) ? effects[idx] : nullptr;
	}
	if (effectRef.isString())
	{
		const QString needle = effectRef.toString().trimmed();
		bool ok = false;
		const int asInt = needle.toInt(&ok);
		if (ok && asInt >= 0 && asInt < static_cast<int>(effects.size()))
		{
			return effects[asInt];
		}

		const QString normNeedle = normalizeParamName(needle);
		// Exact match on plugin key or display name first
		for (Effect* fx : effects)
		{
			if (!fx) { continue; }
			const QString key = fx->descriptor() && fx->descriptor()->name
				? QString::fromUtf8(fx->descriptor()->name)
				: QString();
			if (normalizeParamName(fx->displayName()) == normNeedle
				|| normalizeParamName(key) == normNeedle)
			{
				return fx;
			}
		}
		// Substring match fallback
		for (Effect* fx : effects)
		{
			if (!fx) { continue; }
			const QString key = fx->descriptor() && fx->descriptor()->name
				? QString::fromUtf8(fx->descriptor()->name)
				: QString();
			if (normalizeParamName(fx->displayName()).contains(normNeedle)
				|| normalizeParamName(key).contains(normNeedle))
			{
				return fx;
			}
		}
	}
	return nullptr;
}

QList<AutomatableModel*> OpenLoopsRpcServer::collectTrackParams(InstrumentTrack* track) const
{
	QList<AutomatableModel*> result;
	if (!track) { return result; }

	if (Instrument* inst = track->instrument())
	{
		ParamPath::ensurePluginKeysDiscovered(inst);
		const auto children = inst->findChildren<AutomatableModel*>();
		for (AutomatableModel* m : children)
		{
			if (m && (!m->displayName().isEmpty() || !m->paramKey().isEmpty()))
			{
				result.append(m);
			}
		}
	}
	// Always expose track-level volume/pan/pitch as well
	result.append(track->volumeModel());
	result.append(track->panningModel());
	result.append(track->pitchModel());
	return result;
}

QList<AutomatableModel*> OpenLoopsRpcServer::collectEffectParams(Effect* effect) const
{
	QList<AutomatableModel*> result;
	if (!effect) { return result; }

	ParamPath::ensurePluginKeysDiscovered(effect);
	const auto children = effect->findChildren<AutomatableModel*>();
	for (AutomatableModel* m : children)
	{
		if (m && (!m->displayName().isEmpty() || !m->paramKey().isEmpty()))
		{
			result.append(m);
		}
	}
	return result;
}

QList<AutomatableModel*> OpenLoopsRpcServer::collectMixerChannelParams(MixerChannel* channel) const
{
	QList<AutomatableModel*> result;
	if (!channel) { return result; }

	result.append(&channel->m_volumeModel);
	result.append(&channel->m_panModel);
	result.append(&channel->m_stereoWidthModel);
	result.append(&channel->m_muteModel);
	result.append(&channel->m_soloModel);
	result.append(&channel->m_invertPhaseModel);
	result.append(&channel->m_swapStereoModel);
	return result;
}

AutomatableModel* OpenLoopsRpcServer::matchParam(const QList<AutomatableModel*>& models,
	const QJsonValue& paramRef)
{
	if (paramRef.isDouble())
	{
		const int idx = paramRef.toInt(-1);
		return (idx >= 0 && idx < models.size()) ? models[idx] : nullptr;
	}
	if (paramRef.isString())
	{
		const QString raw = paramRef.toString().trimmed();
		const QString rawLower = raw.toLower();
		const QString needle = normalizeParamName(raw);
		if (needle.isEmpty()) { return nullptr; }

		// 1. Exact stable paramKey match (case-insensitive)
		for (AutomatableModel* m : models)
		{
			if (m && !m->paramKey().isEmpty() && m->paramKey().toLower() == rawLower)
			{
				return m;
			}
		}
		// 2. Normalized stable paramKey match
		for (AutomatableModel* m : models)
		{
			if (m && !m->paramKey().isEmpty() && normalizeParamName(m->paramKey()) == needle)
			{
				return m;
			}
		}
		// 3. Exact normalized displayName match
		for (AutomatableModel* m : models)
		{
			if (m && normalizeParamName(m->displayName()) == needle)
			{
				return m;
			}
		}
		// 4. Substring normalized match fallback (paramKey or displayName)
		for (AutomatableModel* m : models)
		{
			if (m && (!m->paramKey().isEmpty() && normalizeParamName(m->paramKey()).contains(needle)))
			{
				return m;
			}
		}
		for (AutomatableModel* m : models)
		{
			if (m && normalizeParamName(m->displayName()).contains(needle))
			{
				return m;
			}
		}
	}
	return nullptr;
}

namespace
{

int parseNoteRoot(const QJsonValue& v, int fallback)
{
	if (v.isDouble()) { return ((v.toInt(fallback) % 12) + 12) % 12; }
	if (!v.isString()) { return fallback; }
	const QString s = v.toString().trimmed().toUpper();
	if (s == "C") { return 0; }
	if (s == "C#" || s == "DB") { return 1; }
	if (s == "D") { return 2; }
	if (s == "D#" || s == "EB") { return 3; }
	if (s == "E") { return 4; }
	if (s == "F") { return 5; }
	if (s == "F#" || s == "GB") { return 6; }
	if (s == "G") { return 7; }
	if (s == "G#" || s == "AB") { return 8; }
	if (s == "A") { return 9; }
	if (s == "A#" || s == "BB") { return 10; }
	if (s == "B") { return 11; }
	return fallback;
}

int parseEnumValue(const QJsonValue& v, const QStringList& keys, int fallback)
{
	if (v.isDouble()) { return v.toInt(fallback); }
	if (!v.isString()) { return fallback; }
	const QString needle = normalizeParamName(v.toString());
	for (int i = 0; i < keys.size(); ++i)
	{
		if (normalizeParamName(keys[i]) == needle) { return i; }
	}
	for (int i = 0; i < keys.size(); ++i)
	{
		if (normalizeParamName(keys[i]).contains(needle)) { return i; }
	}
	return fallback;
}

void applyMidiFxParams(MidiFxDeviceConfig& cfg, const QJsonObject& obj)
{
	if (obj.contains("enabled")) { cfg.enabled = obj["enabled"].toBool(cfg.enabled); }

	// Cycle condition ("when", "every", "on")
	if (obj.contains("when") || obj.contains("cond_mode"))
	{
		const QJsonValue v = obj.contains("when") ? obj["when"] : obj["cond_mode"];
		if (v.isDouble()) { cfg.condMode = v.toInt(cfg.condMode); }
		else if (v.isString())
		{
			const QString s = normalizeParamName(v.toString());
			if (s == "always" || s == "0") { cfg.condMode = 0; }
			else if (s.contains("note")) { cfg.condMode = 1; }
			else if (s.contains("bar") || s.contains("cycle")) { cfg.condMode = 2; }
		}
	}
	if (obj.contains("every") || obj.contains("cond_interval"))
	{
		const QJsonValue v = obj.contains("every") ? obj["every"] : obj["cond_interval"];
		cfg.condInterval = v.toInt(cfg.condInterval);
		if (cfg.condMode == 0 && !obj.contains("when") && !obj.contains("cond_mode"))
		{
			cfg.condMode = 2; // default `every=4` -> Bar 4 of 4 (FoxDot bar cycle)
		}
		if (!obj.contains("on") && !obj.contains("cond_offset"))
		{
			cfg.condOffset = cfg.condInterval;
		}
	}
	if (obj.contains("on") || obj.contains("cond_offset"))
	{
		const QJsonValue v = obj.contains("on") ? obj["on"] : obj["cond_offset"];
		cfg.condOffset = v.toInt(cfg.condOffset);
	}

	switch (cfg.type)
	{
		case MidiFxType::ScaleLock:
			if (obj.contains("root")) { cfg.scaleRoot = parseNoteRoot(obj["root"], cfg.scaleRoot); }
			if (obj.contains("scale"))
			{
				const QString s = normalizeParamName(obj["scale"].toString());
				if (s == "phrygian dom") { cfg.scaleType = 5; }
				else if (s == "pent min") { cfg.scaleType = 8; }
				else if (s == "pent maj") { cfg.scaleType = 9; }
				else { cfg.scaleType = parseEnumValue(obj["scale"], MidiFxChain::scaleNames(), cfg.scaleType); }
			}
			if (obj.contains("mode") || obj.contains("scale_mode"))
			{
				const QJsonValue v = obj.contains("mode") ? obj["mode"] : obj["scale_mode"];
				cfg.scaleMode = parseEnumValue(v, {"snap nearest", "snap up", "snap down", "filter out"}, cfg.scaleMode);
			}
			break;
		case MidiFxType::ChordStrum:
			if (obj.contains("chord"))
			{
				const QString s = normalizeParamName(obj["chord"].toString());
				if (s == "maj") { cfg.chordType = 1; }
				else if (s == "min") { cfg.chordType = 2; }
				else if (s == "dim") { cfg.chordType = 5; }
				else if (s == "aug") { cfg.chordType = 6; }
				else if (s == "maj7") { cfg.chordType = 7; }
				else if (s == "min7") { cfg.chordType = 8; }
				else if (s == "dom7") { cfg.chordType = 9; }
				else if (s == "min9") { cfg.chordType = 10; }
				else if (s == "maj9") { cfg.chordType = 11; }
				else if (s == "power" || s == "power5") { cfg.chordType = 0; }
				else { cfg.chordType = parseEnumValue(obj["chord"], MidiFxChain::chordNames(), cfg.chordType); }
			}
			if (obj.contains("inversion")) { cfg.chordInversion = obj["inversion"].toInt(cfg.chordInversion); }
			if (obj.contains("octaves")) { cfg.chordOctaves = obj["octaves"].toInt(cfg.chordOctaves); }
			if (obj.contains("strum_ms")) { cfg.strumMs = static_cast<float>(obj["strum_ms"].toDouble(cfg.strumMs)); }
			if (obj.contains("direction") || obj.contains("strum_dir"))
			{
				const QJsonValue v = obj.contains("direction") ? obj["direction"] : obj["strum_dir"];
				cfg.strumDirection = parseEnumValue(v, {"up", "down", "alternate"}, cfg.strumDirection);
			}
			if (obj.contains("vel_ramp") || obj.contains("velocity_ramp"))
			{
				const QJsonValue v = obj.contains("vel_ramp") ? obj["vel_ramp"] : obj["velocity_ramp"];
				cfg.velocityRamp = static_cast<float>(v.toDouble(cfg.velocityRamp));
			}
			break;
		case MidiFxType::Arpeggiator:
			if (obj.contains("rate")) { cfg.arpRate = parseEnumValue(obj["rate"], MidiFxChain::arpRateNames(), cfg.arpRate); }
			if (obj.contains("direction") || obj.contains("dir"))
			{
				const QJsonValue v = obj.contains("direction") ? obj["direction"] : obj["dir"];
				cfg.arpDirection = parseEnumValue(v, MidiFxChain::arpDirectionNames(), cfg.arpDirection);
			}
			if (obj.contains("octaves")) { cfg.arpOctaves = obj["octaves"].toInt(cfg.arpOctaves); }
			if (obj.contains("gate")) { cfg.arpGate = static_cast<float>(obj["gate"].toDouble(cfg.arpGate)); }
			if (obj.contains("swing")) { cfg.arpSwing = static_cast<float>(obj["swing"].toDouble(cfg.arpSwing)); }
			if (obj.contains("ratchet")) { cfg.arpRatchet = obj["ratchet"].toInt(cfg.arpRatchet); }
			if (obj.contains("accent")) { cfg.arpAccent = static_cast<float>(obj["accent"].toDouble(cfg.arpAccent)); }
			break;
		case MidiFxType::ProbabilityHumanize:
			if (obj.contains("chance")) { cfg.probChance = static_cast<float>(obj["chance"].toDouble(cfg.probChance)); }
			if (obj.contains("vel") || obj.contains("vel_jitter"))
			{
				const QJsonValue v = obj.contains("vel") ? obj["vel"] : obj["vel_jitter"];
				cfg.humanizeVelPct = static_cast<float>(v.toDouble(cfg.humanizeVelPct));
			}
			if (obj.contains("timing_ms")) { cfg.humanizeTimingMs = static_cast<float>(obj["timing_ms"].toDouble(cfg.humanizeTimingMs)); }
			if (obj.contains("pitch_range")) { cfg.pitchRandRange = obj["pitch_range"].toInt(cfg.pitchRandRange); }
			if (obj.contains("pitch_chance")) { cfg.pitchRandChance = static_cast<float>(obj["pitch_chance"].toDouble(cfg.pitchRandChance)); }
			if (obj.contains("seed")) { cfg.randomSeed = static_cast<uint32_t>(obj["seed"].toInt(static_cast<int>(cfg.randomSeed))); }
			break;
		case MidiFxType::NoteEcho:
			if (obj.contains("division") || obj.contains("div"))
			{
				const QJsonValue v = obj.contains("division") ? obj["division"] : obj["div"];
				cfg.echoDivision = parseEnumValue(v, {"1/16", "1/8T", "1/8", "3/16", "1/4", "3/8"}, cfg.echoDivision);
			}
			if (obj.contains("repeats")) { cfg.echoRepeats = obj["repeats"].toInt(cfg.echoRepeats); }
			if (obj.contains("decay")) { cfg.echoDecayPct = static_cast<float>(obj["decay"].toDouble(cfg.echoDecayPct)); }
			if (obj.contains("pitch_shift") || obj.contains("diatonic_shift"))
			{
				if (obj.contains("diatonic_shift"))
				{
					cfg.echoPitchShift = obj["diatonic_shift"].toInt(cfg.echoPitchShift);
					cfg.echoDiatonic = true;
				}
				else
				{
					cfg.echoPitchShift = obj["pitch_shift"].toInt(cfg.echoPitchShift);
				}
			}
			if (obj.contains("diatonic")) { cfg.echoDiatonic = obj["diatonic"].toBool(cfg.echoDiatonic); }
			if (obj.contains("pan") || obj.contains("pan_spread"))
			{
				const QJsonValue v = obj.contains("pan") ? obj["pan"] : obj["pan_spread"];
				cfg.echoPanSpread = v.toInt(cfg.echoPanSpread);
			}
			break;
		case MidiFxType::Stutter:
			if (obj.contains("division") || obj.contains("div") || obj.contains("rate"))
			{
				const QJsonValue v = obj.contains("division") ? obj["division"]
					: (obj.contains("div") ? obj["div"] : obj["rate"]);
				cfg.stutterDivision = parseEnumValue(v, MidiFxChain::stutterDivisionNames(), cfg.stutterDivision);
			}
			if (obj.contains("count") || obj.contains("hits"))
			{
				const QJsonValue v = obj.contains("count") ? obj["count"] : obj["hits"];
				cfg.stutterCount = v.toInt(cfg.stutterCount);
			}
			if (obj.contains("gate")) { cfg.stutterGate = static_cast<float>(obj["gate"].toDouble(cfg.stutterGate)); }
			if (obj.contains("pitch_step") || obj.contains("diatonic_step"))
			{
				if (obj.contains("diatonic_step"))
				{
					cfg.stutterPitchStep = obj["diatonic_step"].toInt(cfg.stutterPitchStep);
					cfg.stutterDiatonic = true;
				}
				else
				{
					cfg.stutterPitchStep = obj["pitch_step"].toInt(cfg.stutterPitchStep);
				}
			}
			if (obj.contains("diatonic")) { cfg.stutterDiatonic = obj["diatonic"].toBool(cfg.stutterDiatonic); }
			if (obj.contains("pan") || obj.contains("pan_spread"))
			{
				const QJsonValue v = obj.contains("pan") ? obj["pan"] : obj["pan_spread"];
				cfg.stutterPanSpread = v.toInt(cfg.stutterPanSpread);
			}
			if (obj.contains("vel_ramp")) { cfg.stutterVelRamp = static_cast<float>(obj["vel_ramp"].toDouble(cfg.stutterVelRamp)); }
			break;
		case MidiFxType::Follow:
			if (obj.contains("source"))
			{
				cfg.followTrackName = obj["source"].toString();
				cfg.followTrackUid = 0;
			}
			if (obj.contains("mode"))
			{
				cfg.followMode = parseEnumValue(obj["mode"], {"root", "chord", "scale"}, cfg.followMode);
			}
			if (obj.contains("transpose")) { cfg.followTranspose = obj["transpose"].toInt(cfg.followTranspose); }
			break;
		case MidiFxType::Pattern:
			if (obj.contains("notes") || obj.contains("degrees") || obj.contains("pattern"))
			{
				const QJsonValue v = obj.contains("notes") ? obj["notes"]
					: (obj.contains("degrees") ? obj["degrees"] : obj["pattern"]);
				cfg.patternNotes = v.toString(cfg.patternNotes);
			}
			if (obj.contains("dur")) { cfg.patternDur = obj["dur"].toString(cfg.patternDur); }
			if (obj.contains("oct")) { cfg.patternOct = obj["oct"].toString(cfg.patternOct); }
			if (obj.contains("vel")) { cfg.patternVel = obj["vel"].toString(cfg.patternVel); }
			if (obj.contains("rate"))
			{
				const QString s = normalizeParamName(obj["rate"].toString());
				if (s == "1 bar" || s == "bar" || s == "cycle") { cfg.patternRate = 5; }
				else if (s == "2 bars" || s == "2 bar") { cfg.patternRate = 6; }
				else if (s == "1/2 bar" || s == "half bar") { cfg.patternRate = 7; }
				else { cfg.patternRate = parseEnumValue(obj["rate"], MidiFxChain::patternRateNames(), cfg.patternRate); }
			}
			if (obj.contains("root")) { cfg.patternRoot = parseNoteRoot(obj["root"], cfg.patternRoot); }
			if (obj.contains("scale"))
			{
				const QString s = normalizeParamName(obj["scale"].toString());
				if (s == "upstream" || s == "inherit") { cfg.patternScale = 0; }
				else if (s == "chromatic") { cfg.patternScale = 13; }
				else if (s == "phrygian dom") { cfg.patternScale = 6; }
				else if (s == "pent min") { cfg.patternScale = 9; }
				else if (s == "pent maj") { cfg.patternScale = 10; }
				else { cfg.patternScale = parseEnumValue(obj["scale"], MidiFxChain::patternScaleNames(), cfg.patternScale); }
			}
			if (obj.contains("base_oct") || obj.contains("octave"))
			{
				const QJsonValue v = obj.contains("base_oct") ? obj["base_oct"] : obj["octave"];
				cfg.patternBaseOctave = v.toInt(cfg.patternBaseOctave);
			}
			if (obj.contains("gate")) { cfg.patternGate = static_cast<float>(obj["gate"].toDouble(cfg.patternGate)); }
			if (obj.contains("swing")) { cfg.patternSwing = static_cast<float>(obj["swing"].toDouble(cfg.patternSwing)); }
			if (obj.contains("input") || obj.contains("input_mode"))
			{
				const QJsonValue v = obj.contains("input") ? obj["input"] : obj["input_mode"];
				cfg.patternInputMode = parseEnumValue(v, {"auto", "fixed", "layer"}, cfg.patternInputMode);
			}
			break;
		default:
			break;
	}
}

QJsonObject serializeMidiFxDevice(size_t index, const MidiFxDeviceConfig& cfg)
{
	QJsonObject d;
	d["index"] = static_cast<int>(index);
	d["id"] = static_cast<int>(cfg.id);
	d["type"] = MidiFxChain::typeKey(cfg.type);
	d["name"] = MidiFxChain::typeName(cfg.type);
	d["enabled"] = cfg.enabled;
	d["when"] = (cfg.condMode == 0) ? QStringLiteral("always")
		: (cfg.condMode == 1 ? QStringLiteral("notes") : QStringLiteral("bar"));
	d["every"] = cfg.condInterval;
	d["on"] = cfg.condOffset;

	switch (cfg.type)
	{
		case MidiFxType::ScaleLock:
			d["root"] = MidiFxChain::noteRootNames().value(cfg.scaleRoot);
			d["scale"] = MidiFxChain::scaleNames().value(cfg.scaleType);
			d["mode"] = cfg.scaleMode;
			break;
		case MidiFxType::ChordStrum:
			d["chord"] = MidiFxChain::chordNames().value(cfg.chordType);
			d["inversion"] = cfg.chordInversion;
			d["octaves"] = cfg.chordOctaves;
			d["strum_ms"] = static_cast<double>(cfg.strumMs);
			d["direction"] = cfg.strumDirection;
			d["vel_ramp"] = static_cast<double>(cfg.velocityRamp);
			break;
		case MidiFxType::Arpeggiator:
			d["rate"] = MidiFxChain::arpRateNames().value(cfg.arpRate);
			d["direction"] = MidiFxChain::arpDirectionNames().value(cfg.arpDirection);
			d["octaves"] = cfg.arpOctaves;
			d["gate"] = static_cast<double>(cfg.arpGate);
			d["swing"] = static_cast<double>(cfg.arpSwing);
			d["ratchet"] = cfg.arpRatchet;
			d["accent"] = static_cast<double>(cfg.arpAccent);
			break;
		case MidiFxType::ProbabilityHumanize:
			d["chance"] = static_cast<double>(cfg.probChance);
			d["vel_jitter"] = static_cast<double>(cfg.humanizeVelPct);
			d["timing_ms"] = static_cast<double>(cfg.humanizeTimingMs);
			d["pitch_range"] = cfg.pitchRandRange;
			d["pitch_chance"] = static_cast<double>(cfg.pitchRandChance);
			d["seed"] = static_cast<int>(cfg.randomSeed);
			break;
		case MidiFxType::NoteEcho:
			d["division"] = MidiFxChain::echoDivisionNames().value(cfg.echoDivision);
			d["repeats"] = cfg.echoRepeats;
			d["decay"] = static_cast<double>(cfg.echoDecayPct);
			d["pitch_shift"] = cfg.echoPitchShift;
			d["diatonic"] = cfg.echoDiatonic;
			d["pan_spread"] = cfg.echoPanSpread;
			break;
		case MidiFxType::Stutter:
			d["division"] = MidiFxChain::stutterDivisionNames().value(cfg.stutterDivision);
			d["count"] = cfg.stutterCount;
			d["gate"] = static_cast<double>(cfg.stutterGate);
			d["pitch_step"] = cfg.stutterPitchStep;
			d["diatonic"] = cfg.stutterDiatonic;
			d["pan_spread"] = cfg.stutterPanSpread;
			d["vel_ramp"] = static_cast<double>(cfg.stutterVelRamp);
			break;
		case MidiFxType::Follow:
			d["source"] = cfg.followTrackName;
			d["mode"] = MidiFxChain::followModeNames().value(cfg.followMode);
			d["transpose"] = cfg.followTranspose;
			break;
		case MidiFxType::Pattern:
		{
			const auto diag = MidiFxChain::validatePatternConfig(cfg);
			d["notes"] = cfg.patternNotes;
			d["dur"] = cfg.patternDur;
			d["oct"] = cfg.patternOct;
			d["vel"] = cfg.patternVel;
			d["rate"] = MidiFxChain::patternRateNames().value(cfg.patternRate);
			d["root"] = MidiFxChain::noteRootNames().value(cfg.patternRoot);
			d["scale"] = MidiFxChain::patternScaleNames().value(cfg.patternScale);
			d["base_oct"] = cfg.patternBaseOctave;
			d["gate"] = static_cast<double>(cfg.patternGate);
			d["swing"] = static_cast<double>(cfg.patternSwing);
			d["input_mode"] = MidiFxChain::patternInputModeNames().value(cfg.patternInputMode);
			d["valid"] = diag.valid;
			d["summary"] = diag.summary;
			break;
		}
		default:
			break;
	}
	return d;
}

QJsonObject serializeMidiFxChain(InstrumentTrack* track)
{
	QJsonObject res;
	res["track"] = track->name();
	QJsonArray arr;
	const auto& devices = track->midiFxChain()->devices();
	for (size_t i = 0; i < devices.size(); ++i)
	{
		arr.append(serializeMidiFxDevice(i, devices[i]));
	}
	res["devices"] = arr;
	res["count"] = static_cast<int>(devices.size());
	res["has_enabled"] = track->midiFxChain()->hasEnabledDevices();
	return res;
}

} // namespace

QJsonObject OpenLoopsRpcServer::handleListMidiFx(const QJsonObject& params)
{
	const bool preferPat = params.contains("pattern");
	auto* track = findInstrumentTrack(params.value("track"), preferPat);
	if (!track) { return QJsonObject{{"_error", QStringLiteral("Track not found")}}; }
	return serializeMidiFxChain(track);
}

QJsonObject OpenLoopsRpcServer::handleAddMidiFx(const QJsonObject& params)
{
	const bool preferPat = params.contains("pattern");
	auto* track = findInstrumentTrack(params.value("track"), preferPat);
	if (!track) { return QJsonObject{{"_error", QStringLiteral("Track not found")}}; }

	const QString typeStr = params.value("type").toString();
	if (typeStr.trimmed().isEmpty())
	{
		return QJsonObject{{"_error", QStringLiteral("Missing required 'type' parameter")}};
	}

	MidiFxDeviceConfig cfg;
	cfg.type = MidiFxChain::typeFromKey(typeStr);
	applyMidiFxParams(cfg, params);

	const uint32_t id = track->midiFxChain()->addDevice(cfg);
	if (id == 0)
	{
		return QJsonObject{{"_error", QStringLiteral("MIDI FX chain is full (max %1 devices)").arg(MidiFxChain::kMaxDevices)}};
	}
	track->midiFxChain()->resolveFollowTargets();

	QJsonObject res = serializeMidiFxChain(track);
	res["added_index"] = static_cast<int>(track->midiFxChain()->deviceCount() - 1);
	return res;
}

QJsonObject OpenLoopsRpcServer::handleSetMidiFx(const QJsonObject& params)
{
	const bool preferPat = params.contains("pattern");
	auto* track = findInstrumentTrack(params.value("track"), preferPat);
	if (!track) { return QJsonObject{{"_error", QStringLiteral("Track not found")}}; }

	const int idx = params.value("index").toInt(-1);
	if (idx < 0 || static_cast<size_t>(idx) >= track->midiFxChain()->deviceCount())
	{
		return QJsonObject{{"_error", QStringLiteral("Invalid MIDI FX device index: %1").arg(idx)}};
	}

	MidiFxDeviceConfig cfg = track->midiFxChain()->devices()[static_cast<size_t>(idx)];
	applyMidiFxParams(cfg, params);
	track->midiFxChain()->setDeviceConfig(static_cast<size_t>(idx), cfg);
	track->midiFxChain()->resolveFollowTargets();
	return serializeMidiFxChain(track);
}

QJsonObject OpenLoopsRpcServer::handleRemoveMidiFx(const QJsonObject& params)
{
	const bool preferPat = params.contains("pattern");
	auto* track = findInstrumentTrack(params.value("track"), preferPat);
	if (!track) { return QJsonObject{{"_error", QStringLiteral("Track not found")}}; }

	const int idx = params.value("index").toInt(-1);
	if (idx < 0 || !track->midiFxChain()->removeDevice(static_cast<size_t>(idx)))
	{
		return QJsonObject{{"_error", QStringLiteral("Invalid MIDI FX device index: %1").arg(idx)}};
	}
	return serializeMidiFxChain(track);
}

QJsonObject OpenLoopsRpcServer::handleMoveMidiFx(const QJsonObject& params)
{
	const bool preferPat = params.contains("pattern");
	auto* track = findInstrumentTrack(params.value("track"), preferPat);
	if (!track) { return QJsonObject{{"_error", QStringLiteral("Track not found")}}; }

	const int fromIdx = params.value("from").toInt(-1);
	const int toIdx = params.value("to").toInt(-1);
	if (fromIdx < 0 || toIdx < 0
		|| !track->midiFxChain()->moveDevice(static_cast<size_t>(fromIdx), static_cast<size_t>(toIdx)))
	{
		return QJsonObject{{"_error", QStringLiteral("Invalid move indices: %1 -> %2").arg(fromIdx).arg(toIdx)}};
	}
	return serializeMidiFxChain(track);
}

QJsonObject OpenLoopsRpcServer::handleClearMidiFx(const QJsonObject& params)
{
	const bool preferPat = params.contains("pattern");
	auto* track = findInstrumentTrack(params.value("track"), preferPat);
	if (!track) { return QJsonObject{{"_error", QStringLiteral("Track not found")}}; }

	track->midiFxChain()->clear();
	return serializeMidiFxChain(track);
}

QJsonObject OpenLoopsRpcServer::handleBakeMidiFx(const QJsonObject& params)
{
	const bool preferPat = params.contains("pattern");
	auto* track = findInstrumentTrack(params.value("track"), preferPat);
	if (!track) { return QJsonObject{{"_error", QStringLiteral("Track not found")}}; }

	const bool bypass = params.value("bypass").toBool(true);
	const bool hasPatternGen = track->midiFxChain()->hasEnabledPatternGenerator();
	const bool isPatternTrack = (track->trackContainer() == Engine::patternStore());
	const int curPat = params.contains("pattern")
		? params.value("pattern").toInt(0)
		: (isPatternTrack && Engine::patternStore() ? Engine::patternStore()->currentPattern() : -1);

	int totalNotes = 0;
	int bakedClips = 0;
	{
		ProjectJournal::ScopedMacro macro(
			Engine::projectJournal(),
			tr("Bake MIDI FX — %1").arg(track->name()),
			QStringLiteral("MIDI FX"));
		const auto& clips = track->getClips();
		for (size_t ci = 0; ci < clips.size(); ++ci)
		{
			auto* mc = dynamic_cast<MidiClip*>(clips[ci]);
			if (!mc) { continue; }
			const bool hasNotes = !mc->notes().empty();
			const bool canBakeEmpty = hasPatternGen && !mc->isMuted()
				&& (!isPatternTrack || static_cast<int>(ci) == curPat);
			if (hasNotes || canBakeEmpty)
			{
				totalNotes += track->bakeMidiFxToClip(mc, false);
				++bakedClips;
			}
		}
		if (bypass && bakedClips > 0)
		{
			track->midiFxChain()->setAllEnabled(false);
		}
	}

	QJsonObject res = serializeMidiFxChain(track);
	res["baked_clips"] = bakedClips;
	res["baked_notes"] = totalNotes;
	res["bypassed"] = (bypass && bakedClips > 0);
	return res;
}

namespace
{

MidiClip* resolveClipForTrack(
	const QJsonObject& params,
	InstrumentTrack* track,
	bool inPatternStore,
	int& outPatternIdx,
	int& outBar,
	bool createIfMissing,
	QString* outError)
{
	if (!track)
	{
		if (outError) { *outError = QStringLiteral("Track not found"); }
		return nullptr;
	}

	const bool hasPatternParam = params.contains("pattern") && !params.value("pattern").isNull();
	outBar = std::max(0, params.value("bar").toInt(0));
	outPatternIdx = -1;
	MidiClip* clip = nullptr;

	if (inPatternStore)
	{
		auto* ps = Engine::patternStore();
		if (!ps)
		{
			if (outError) { *outError = QStringLiteral("PatternStore not initialized"); }
			return nullptr;
		}
		outPatternIdx = hasPatternParam
			? std::max(0, params.value("pattern").toInt(ps->currentPattern()))
			: ps->currentPattern();
		if (outPatternIdx >= track->numOfClips())
		{
			if (!createIfMissing)
			{
				if (outError) { *outError = QStringLiteral("Pattern index out of range"); }
				return nullptr;
			}
			track->createClipsForPattern(outPatternIdx);
		}
		clip = dynamic_cast<MidiClip*>(track->getClip(outPatternIdx));
	}
	else
	{
		const TimePos clipPos(outBar, 0);
		for (Clip* c : track->getClips())
		{
			if (c->startPosition() == clipPos)
			{
				clip = dynamic_cast<MidiClip*>(c);
				break;
			}
		}
		if (!clip && createIfMissing)
		{
			clip = dynamic_cast<MidiClip*>(track->createClip(clipPos));
		}
	}

	if (!clip && outError)
	{
		*outError = QStringLiteral("MidiClip not found");
	}
	return clip;
}

QJsonObject serializeClipCodeState(
	const InstrumentTrack* track,
	const MidiClip* clip,
	bool inPatternStore,
	int patternIdx,
	int bar)
{
	const auto& cfg = clip->codeConfig();
	const auto& diag = clip->codeDiagnostics();
	QJsonObject res;
	res["ok"] = true;
	res["track"] = track ? track->name() : QString();
	res["scope"] = inPatternStore ? QStringLiteral("pattern") : QStringLiteral("song");
	if (inPatternStore) { res["pattern"] = patternIdx; }
	else { res["bar"] = bar; }
	res["enabled"] = clip->isCodeMode();
	res["queued"] = clip->hasQueuedCode();
	if (clip->hasQueuedCode()) { res["queued_notes"] = clip->queuedCodeNotesText(); }
	res["notes"] = cfg.patternNotes;
	res["dur"] = cfg.patternDur;
	res["oct"] = cfg.patternOct;
	res["vel"] = cfg.patternVel;
	res["rate"] = MidiFxChain::patternRateNames().value(cfg.patternRate);
	res["root"] = MidiFxChain::noteRootNames().value(cfg.patternRoot);
	res["scale"] = MidiFxChain::patternScaleNames().value(cfg.patternScale);
	res["base_oct"] = cfg.patternBaseOctave;
	res["gate"] = static_cast<double>(cfg.patternGate);
	res["swing"] = static_cast<double>(cfg.patternSwing);
	res["valid"] = diag.valid;
	res["summary"] = diag.summary;
	if (!diag.valid) { res["error"] = diag.error; }
	res["cycle_passes"] = diag.cyclePasses;
	res["layers"] = diag.layerCount;
	return res;
}

} // namespace

QJsonObject OpenLoopsRpcServer::handleSetPatternCode(const QJsonObject& params)
{
	const bool hasPatternParam = params.contains("pattern") && !params.value("pattern").isNull();
	const bool hasBarParam = params.contains("bar") && !params.value("bar").isNull();
	const bool preferPattern = hasPatternParam || (!hasBarParam && params.value("target").toString() != "song");
	bool inPatternStore = false;
	InstrumentTrack* track = findInstrumentTrack(params.value("track"), preferPattern, &inPatternStore);
	int patternIdx = -1;
	int bar = 0;
	QString err;
	MidiClip* clip = resolveClipForTrack(params, track, inPatternStore, patternIdx, bar, true, &err);
	if (!clip)
	{
		return QJsonObject{ {"_error", err} };
	}

	const bool enableCode = params.value("enabled").toBool(true);
	if (!enableCode)
	{
		clip->setCodeMode(false, true);
		if (auto* song = Engine::getSong()) { song->setModified(); }
		return serializeClipCodeState(track, clip, inPatternStore, patternIdx, bar);
	}

	if (!clip->hasInitializedCode())
	{
		clip->setCodeMode(true, false);
	}

	MidiFxDeviceConfig cfg = clip->codeConfig();
	cfg.type = MidiFxType::Pattern;
	cfg.patternInputMode = 1;

	bool notesProvided = false;
	QString notesStr = cfg.patternNotes;
	if (params.contains("notes") || params.contains("code") || params.contains("pattern_notes"))
	{
		const QJsonValue v = params.contains("notes") ? params["notes"]
			: (params.contains("code") ? params["code"] : params["pattern_notes"]);
		notesStr = v.toString(cfg.patternNotes);
		cfg.patternNotes = notesStr;
		notesProvided = true;
	}

	bool nonNotesChanged = false;
	if (params.contains("dur")) { cfg.patternDur = params["dur"].toString(cfg.patternDur); nonNotesChanged = true; }
	if (params.contains("oct")) { cfg.patternOct = params["oct"].toString(cfg.patternOct); nonNotesChanged = true; }
	if (params.contains("vel")) { cfg.patternVel = params["vel"].toString(cfg.patternVel); nonNotesChanged = true; }
	if (params.contains("rate"))
	{
		const QString s = normalizeParamName(params["rate"].toString());
		if (s == "1 bar" || s == "bar" || s == "cycle" || s == "1b") { cfg.patternRate = 5; }
		else if (s == "2 bars" || s == "2 bar" || s == "2b") { cfg.patternRate = 6; }
		else if (s == "1/2 bar" || s == "half bar" || s == "1/2b") { cfg.patternRate = 7; }
		else { cfg.patternRate = parseEnumValue(params["rate"], MidiFxChain::patternRateNames(), cfg.patternRate); }
		nonNotesChanged = true;
	}
	if (params.contains("scale"))
	{
		const QString s = normalizeParamName(params["scale"].toString());
		if (s == "drums" || s == "drum" || s == "gm")
		{
			cfg.patternRoot = 0;
			cfg.patternScale = 13;
			cfg.patternBaseOctave = 2;
		}
		else if (s == "upstream" || s == "inherit" || s == "follow") { cfg.patternScale = 0; }
		else if (s == "chromatic") { cfg.patternScale = 13; }
		else if (s == "phrygian dom") { cfg.patternScale = 6; }
		else if (s == "pent min") { cfg.patternScale = 9; }
		else if (s == "pent maj") { cfg.patternScale = 10; }
		else { cfg.patternScale = parseEnumValue(params["scale"], MidiFxChain::patternScaleNames(), cfg.patternScale); }
		nonNotesChanged = true;
	}
	if (params.contains("root"))
	{
		cfg.patternRoot = parseNoteRoot(params["root"], cfg.patternRoot);
		nonNotesChanged = true;
	}
	if (params.contains("base_oct") || params.contains("octave"))
	{
		const QJsonValue v = params.contains("base_oct") ? params["base_oct"] : params["octave"];
		cfg.patternBaseOctave = std::clamp(v.toInt(cfg.patternBaseOctave), 0, 7);
		nonNotesChanged = true;
	}
	if (params.contains("gate"))
	{
		cfg.patternGate = std::clamp(static_cast<float>(params["gate"].toDouble(cfg.patternGate)), 10.0f, 150.0f);
		nonNotesChanged = true;
	}
	if (params.contains("swing"))
	{
		cfg.patternSwing = std::clamp(static_cast<float>(params["swing"].toDouble(cfg.patternSwing)), 0.0f, 75.0f);
		nonNotesChanged = true;
	}

	const bool wantQueue = params.value("queue").toBool(false);
	const bool playing = Engine::getSong() && Engine::getSong()->isPlaying();
	if (wantQueue && playing && notesProvided && !nonNotesChanged && clip->isCodeMode())
	{
		clip->queueCodeNotesText(notesStr);
	}
	else
	{
		clip->setCodeConfig(cfg, true);
		clip->setCodeMode(true, false);
	}

	if (auto* song = Engine::getSong())
	{
		song->setModified();
	}
	return serializeClipCodeState(track, clip, inPatternStore, patternIdx, bar);
}

QJsonObject OpenLoopsRpcServer::handleGetPatternCode(const QJsonObject& params)
{
	const bool hasPatternParam = params.contains("pattern") && !params.value("pattern").isNull();
	const bool hasBarParam = params.contains("bar") && !params.value("bar").isNull();
	const bool preferPattern = hasPatternParam || (!hasBarParam && params.value("target").toString() != "song");
	bool inPatternStore = false;
	InstrumentTrack* track = findInstrumentTrack(params.value("track"), preferPattern, &inPatternStore);
	int patternIdx = -1;
	int bar = 0;
	QString err;
	MidiClip* clip = resolveClipForTrack(params, track, inPatternStore, patternIdx, bar, false, &err);
	if (!clip)
	{
		return QJsonObject{ {"_error", err} };
	}
	return serializeClipCodeState(track, clip, inPatternStore, patternIdx, bar);
}

QJsonObject OpenLoopsRpcServer::handleBakePatternCode(const QJsonObject& params)
{
	const bool hasPatternParam = params.contains("pattern") && !params.value("pattern").isNull();
	const bool hasBarParam = params.contains("bar") && !params.value("bar").isNull();
	const bool preferPattern = hasPatternParam || (!hasBarParam && params.value("target").toString() != "song");
	bool inPatternStore = false;
	InstrumentTrack* track = findInstrumentTrack(params.value("track"), preferPattern, &inPatternStore);
	int patternIdx = -1;
	int bar = 0;
	QString err;
	MidiClip* clip = resolveClipForTrack(params, track, inPatternStore, patternIdx, bar, false, &err);
	if (!clip)
	{
		return QJsonObject{ {"_error", err} };
	}
	const int baked = clip->bakeCodeToNotes(true);
	if (auto* song = Engine::getSong())
	{
		song->setModified();
	}
	QJsonObject res;
	res["ok"] = true;
	res["track"] = track->name();
	res["scope"] = inPatternStore ? QStringLiteral("pattern") : QStringLiteral("song");
	if (inPatternStore) { res["pattern"] = patternIdx; }
	else { res["bar"] = bar; }
	res["baked_notes"] = baked;
	res["enabled"] = clip->isCodeMode();
	return res;
}

namespace
{

QJsonObject serializeUndoHistory(const ProjectJournal* journal)
{
	QJsonObject res;
	if (!journal)
	{
		res["count"] = 0;
		res["current_index"] = 0;
		res["can_undo"] = false;
		res["can_redo"] = false;
		res["max_steps"] = ProjectJournal::MAX_UNDO_STATES;
		res["entries"] = QJsonArray{};
		return res;
	}
	res["count"] = journal->count();
	res["current_index"] = journal->currentIndex();
	res["can_undo"] = journal->canUndo();
	res["can_redo"] = journal->canRedo();
	res["undo_text"] = journal->undoText();
	res["redo_text"] = journal->redoText();
	res["max_steps"] = ProjectJournal::MAX_UNDO_STATES;
	QJsonArray entries;
	for (int i = 0; i < journal->count(); ++i)
	{
		const UndoHistoryEntryInfo info = journal->entryInfo(i);
		QJsonObject e;
		e["step"] = i + 1;
		e["label"] = info.label;
		e["category"] = info.category;
		e["time"] = info.timestamp.isValid() ? info.timestamp.toString(QStringLiteral("HH:mm:ss")) : QString();
		entries.append(e);
	}
	res["entries"] = entries;
	return res;
}

} // namespace

QJsonObject OpenLoopsRpcServer::handleUndo(const QJsonObject& params)
{
	auto* journal = Engine::projectJournal();
	const int steps = std::clamp(params.value("steps").toInt(1), 1, ProjectJournal::MAX_UNDO_STATES);
	if (journal && journal->canUndo())
	{
		if (steps == 1)
		{
			journal->undo();
		}
		else
		{
			journal->jumpTo(journal->currentIndex() - steps);
		}
	}
	return serializeUndoHistory(journal);
}

QJsonObject OpenLoopsRpcServer::handleRedo(const QJsonObject& params)
{
	auto* journal = Engine::projectJournal();
	const int steps = std::clamp(params.value("steps").toInt(1), 1, ProjectJournal::MAX_UNDO_STATES);
	if (journal && journal->canRedo())
	{
		if (steps == 1)
		{
			journal->redo();
		}
		else
		{
			journal->jumpTo(journal->currentIndex() + steps);
		}
	}
	return serializeUndoHistory(journal);
}

QJsonObject OpenLoopsRpcServer::handleUndoHistory(const QJsonObject& params)
{
	auto* journal = Engine::projectJournal();
	if (journal)
	{
		if (params.value("clear").toBool(false))
		{
			journal->clearJournal();
		}
		else if (params.contains("jump_to"))
		{
			journal->jumpTo(params.value("jump_to").toInt(journal->currentIndex()));
		}
	}
	return serializeUndoHistory(journal);
}

QJsonObject OpenLoopsRpcServer::handleBeginUndoMacro(const QJsonObject& params)
{
	auto* journal = Engine::projectJournal();
	const QString label = params.value("label").toString(QStringLiteral("Script"));
	const QString category = params.value("category").toString(QStringLiteral("Script"));
	if (journal)
	{
		journal->beginMacro(label, category);
		if (m_activeClient)
		{
			m_clientMacroDepth[m_activeClient] = m_clientMacroDepth.value(m_activeClient, 0) + 1;
		}
	}
	QJsonObject out;
	out["ok"] = (journal != nullptr);
	out["label"] = label;
	out["category"] = category;
	return out;
}

QJsonObject OpenLoopsRpcServer::handleEndUndoMacro(const QJsonObject&)
{
	auto* journal = Engine::projectJournal();
	if (journal)
	{
		journal->endMacro();
		if (m_activeClient)
		{
			const int cur = m_clientMacroDepth.value(m_activeClient, 0);
			if (cur > 1) { m_clientMacroDepth[m_activeClient] = cur - 1; }
			else { m_clientMacroDepth.remove(m_activeClient); }
		}
	}
	return serializeUndoHistory(journal);
}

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

namespace
{

int parseQuantizeTicks(const QJsonValue& val)
{
	const int ticksPerBar = std::max(1, TimePos::ticksPerBar());
	const int ticksPerBeat = std::max(1, ticksPerBar / std::max(1, Engine::getSong()->getTimeSigModel().getNumerator()));

	if (val.isDouble())
	{
		return val.toInt(ticksPerBar);
	}
	const QString s = val.toString().trimmed().toLower();
	if (s.isEmpty() || s == QLatin1String("1 bar") || s == QLatin1String("bar") || s == QLatin1String("1bar"))
	{
		return ticksPerBar;
	}
	if (s == QLatin1String("immediate") || s == QLatin1String("now") || s == QLatin1String("none"))
	{
		return -1;
	}
	if (s == QLatin1String("end") || s == QLatin1String("pattern") || s == QLatin1String("end_of_pattern"))
	{
		return 0;
	}
	if (s == QLatin1String("1 beat") || s == QLatin1String("beat") || s == QLatin1String("1beat"))
	{
		return ticksPerBeat;
	}
	if (s == QLatin1String("2 bars") || s == QLatin1String("2bars"))
	{
		return ticksPerBar * 2;
	}
	if (s == QLatin1String("4 bars") || s == QLatin1String("4bars"))
	{
		return ticksPerBar * 4;
	}
	if (s == QLatin1String("8 bars") || s == QLatin1String("8bars"))
	{
		return ticksPerBar * 8;
	}
	return ticksPerBar;
}

int resolvePatternIndex(const QJsonValue& val)
{
	auto* ps = Engine::patternStore();
	if (!ps) { return -1; }
	const int count = ps->numOfPatterns();
	if (val.isDouble())
	{
		const int idx = val.toInt(-1);
		return (idx >= 0 && idx < count) ? idx : -1;
	}
	const QString needle = val.toString().trimmed();
	if (needle.isEmpty()) { return -1; }
	for (int i = 0; i < count; ++i)
	{
		if (PatternTrack* pt = PatternTrack::findPatternTrack(i))
		{
			if (pt->name().compare(needle, Qt::CaseInsensitive) == 0)
			{
				return i;
			}
		}
	}
	bool ok = false;
	const int parsed = needle.toInt(&ok);
	if (ok && parsed >= 0 && parsed < count) { return parsed; }
	return -1;
}

} // namespace

QJsonObject OpenLoopsRpcServer::handleListPatterns(const QJsonObject&)
{
	auto* ps = Engine::patternStore();
	auto* song = Engine::getSong();
	if (!ps || !song) { return QJsonObject{{"_error", QStringLiteral("PatternStore unavailable")}}; }

	const int count = ps->numOfPatterns();
	const int current = ps->currentPattern();
	const int queued = song->queuedPattern();

	QJsonArray arr;
	for (int i = 0; i < count; ++i)
	{
		PatternTrack* pt = PatternTrack::findPatternTrack(i);
		QJsonObject item;
		item["index"] = i;
		item["name"] = pt ? pt->name() : QStringLiteral("Pattern %1").arg(i);
		item["length_bars"] = static_cast<int>(ps->lengthOfPattern(i));
		item["active"] = (i == current);
		item["queued"] = (i == queued);
		arr.append(item);
	}

	QJsonObject out;
	out["patterns"] = arr;
	out["current"] = current;
	out["queued"] = queued;
	return out;
}

QJsonObject OpenLoopsRpcServer::handleEnsurePattern(const QJsonObject& params)
{
	auto* ps = Engine::patternStore();
	auto* song = Engine::getSong();
	if (!ps || !song) { return QJsonObject{{"_error", QStringLiteral("PatternStore unavailable")}}; }

	const QString name = params.value("name").toString().trimmed();
	if (!name.isEmpty())
	{
		const int existing = resolvePatternIndex(name);
		if (existing >= 0)
		{
			PatternTrack* pt = PatternTrack::findPatternTrack(existing);
			QJsonObject out;
			out["index"] = existing;
			out["name"] = pt ? pt->name() : name;
			out["created"] = false;
			out["length_bars"] = static_cast<int>(ps->lengthOfPattern(existing));
			return out;
		}
	}

	auto* pt = dynamic_cast<PatternTrack*>(Track::create(Track::Type::Pattern, song));
	if (!pt)
	{
		return QJsonObject{{"_error", QStringLiteral("Failed to create PatternTrack")}};
	}
	if (!name.isEmpty())
	{
		pt->setName(name);
	}
	ps->updateComboBox();
	const int idx = pt->patternIndex();

	QJsonObject out;
	out["index"] = idx;
	out["name"] = pt->name();
	out["created"] = true;
	out["length_bars"] = static_cast<int>(ps->lengthOfPattern(idx));
	return out;
}

QJsonObject OpenLoopsRpcServer::handleQueuePattern(const QJsonObject& params)
{
	auto* ps = Engine::patternStore();
	auto* song = Engine::getSong();
	if (!ps || !song) { return QJsonObject{{"_error", QStringLiteral("PatternStore unavailable")}}; }

	const int idx = resolvePatternIndex(params.value("pattern"));
	if (idx < 0)
	{
		return QJsonObject{{"_error", QStringLiteral("Pattern not found")}};
	}

	const int qTicks = parseQuantizeTicks(params.value("quantize"));
	const bool startPlay = params.value("play").toBool(false);
	if (startPlay && (!song->isPlaying() || song->playMode() != Song::PlayMode::Pattern))
	{
		ps->setCurrentPattern(idx);
		song->playPattern();
	}
	else
	{
		song->queuePattern(idx, qTicks);
	}

	PatternTrack* pt = PatternTrack::findPatternTrack(idx);
	QJsonObject out;
	out["pattern"] = idx;
	out["name"] = pt ? pt->name() : QStringLiteral("Pattern %1").arg(idx);
	out["current"] = ps->currentPattern();
	out["queued"] = song->queuedPattern();
	out["quantize_ticks"] = qTicks;
	return out;
}

QJsonObject OpenLoopsRpcServer::handleCancelQueuedPattern(const QJsonObject&)
{
	auto* song = Engine::getSong();
	auto* ps = Engine::patternStore();
	if (!song || !ps) { return QJsonObject{{"_error", QStringLiteral("Song unavailable")}}; }
	song->cancelQueuedPattern();
	QJsonObject out;
	out["current"] = ps->currentPattern();
	out["queued"] = song->queuedPattern();
	return out;
}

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
