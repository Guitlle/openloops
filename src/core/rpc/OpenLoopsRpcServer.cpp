/*
 * OpenLoopsRpcServer.cpp - JSON-RPC 2.0 server lifecycle, request dispatch, transport, undo & lookup helpers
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

#include "ClipView.h"
#include "GuiApplication.h"
#include "SongEditor.h"

namespace lmms
{

using namespace rpc_detail;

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

	if (m_rpcMidiOutPort)
	{
		delete m_rpcMidiOutPort;
		m_rpcMidiOutPort = nullptr;
	}
	m_rpcMidiOutClient = nullptr;
	m_rpcMidiOutSubscribedPort.clear();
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
	if (method == "list_sample_tracks") { return dispatchMod(&OpenLoopsRpcServer::handleListSampleTracks); }
	if (method == "add_sample_track") { return dispatchMod(&OpenLoopsRpcServer::handleAddSampleTrack); }
	if (method == "add_sample_clip") { return dispatchMod(&OpenLoopsRpcServer::handleAddSampleClip); }
	if (method == "list_clips") { return dispatchMod(&OpenLoopsRpcServer::handleListClips); }
	if (method == "get_notes") { return dispatchMod(&OpenLoopsRpcServer::handleGetNotes); }
	if (method == "list_automation") { return dispatchMod(&OpenLoopsRpcServer::handleListAutomation); }
	if (method == "get_selection") { return dispatchMod(&OpenLoopsRpcServer::handleGetSelection); }
	if (method == "list_audio_io") { return dispatchMod(&OpenLoopsRpcServer::handleListAudioIo); }
	if (method == "apply_routing_preset") { return dispatchMod(&OpenLoopsRpcServer::handleApplyRoutingPreset); }
	if (method == "get_telemetry") { return dispatchMod(&OpenLoopsRpcServer::handleGetTelemetry); }
	if (method == "list_midi_outputs") { return dispatchMod(&OpenLoopsRpcServer::handleListMidiOutputs); }
	if (method == "send_midi_out") { return dispatchMod(&OpenLoopsRpcServer::handleSendMidiOut); }
	if (method == "poll_midi_in") { return dispatchMod(&OpenLoopsRpcServer::handlePollMidiIn); }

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
	if (auto* journal = Engine::projectJournal())
	{
		res["undo_index"] = journal->currentIndex();
		res["undo_count"] = journal->count();
	}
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
		res["project_path"] = song->projectFileName();

		const TimePos playPos = song->getPlayPos(Song::PlayMode::Song);
		res["playhead_tick"] = static_cast<int>(playPos.getTicks());
		res["playhead_bar"] = playPos.getBar();
		res["song_length_bars"] = song->length();

		const Timeline& tl = song->getTimeline(Song::PlayMode::Song);
		res["loop_enabled"] = tl.loopEnabled();
		res["loop_start_tick"] = static_cast<int>(tl.loopBegin().getTicks());
		res["loop_end_tick"] = static_cast<int>(tl.loopEnd().getTicks());

		if (auto* journal = Engine::projectJournal())
		{
			res["undo_index"] = journal->currentIndex();
			res["undo_count"] = journal->count();
		}

		QJsonArray tracks;
		QJsonArray sampleTracks;
		int idx = 0;
		int sampleIdx = 0;
		for (Track* t : song->tracks())
		{
			if (t->type() == Track::Type::Instrument)
			{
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
			else if (t->type() == Track::Type::Sample)
			{
				auto* st = static_cast<SampleTrack*>(t);
				sampleTracks.append(serializeSampleTrack(st, sampleIdx++));
			}
		}
		res["tracks"] = tracks;
		res["sample_tracks"] = sampleTracks;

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

QJsonObject OpenLoopsRpcServer::handleGetSelection(const QJsonObject&)
{
	QJsonObject res;
	QJsonArray selectedClips;
	auto* guiApp = gui::getGUI();
	auto* songEdWin = guiApp ? guiApp->songEditor() : nullptr;
	auto* songEd = songEdWin ? songEdWin->m_editor : nullptr;
	res["gui_available"] = (songEd != nullptr);

	if (songEd)
	{
		const auto objs = songEd->selectedObjects();
		for (gui::selectableObject* obj : objs)
		{
			auto* cv = dynamic_cast<gui::ClipView*>(obj);
			if (!cv) { continue; }
			Clip* c = cv->getClip();
			if (!c) { continue; }
			Track* t = c->getTrack();
			QJsonObject item;
			item["track"] = t ? t->name() : QString();
			QString trackType = QStringLiteral("other");
			if (t)
			{
				switch (t->type())
				{
					case Track::Type::Instrument: trackType = QStringLiteral("instrument"); break;
					case Track::Type::Sample: trackType = QStringLiteral("sample"); break;
					case Track::Type::Pattern: trackType = QStringLiteral("pattern"); break;
					case Track::Type::Automation: trackType = QStringLiteral("automation"); break;
					default: break;
				}
			}
			item["track_type"] = trackType;
			int clipIdx = -1;
			if (t)
			{
				const auto& clips = t->getClips();
				for (size_t i = 0; i < clips.size(); ++i)
				{
					if (clips[i] == c) { clipIdx = static_cast<int>(i); break; }
				}
			}
			item["clip_index"] = clipIdx;
			item["name"] = c->name();
			item["start_tick"] = static_cast<int>(c->startPosition().getTicks());
			item["start_bar"] = static_cast<double>(c->startPosition().getTicks()) / static_cast<double>(DefaultTicksPerBar);
			item["length_tick"] = static_cast<int>(c->length().getTicks());
			item["length_bars"] = static_cast<double>(c->length().getTicks()) / static_cast<double>(DefaultTicksPerBar);
			item["muted"] = c->isMuted();
			if (auto* sc = dynamic_cast<SampleClip*>(c))
			{
				const QString rawFile = sc->sampleFile();
				item["file_path"] = rawFile.isEmpty() ? QString() : PathUtil::toAbsolute(rawFile);
				item["take_lane"] = sc->takeLane();
			}
			else if (auto* mc = dynamic_cast<MidiClip*>(c))
			{
				item["note_count"] = static_cast<int>(mc->notes().size());
			}
			selectedClips.append(item);
		}
	}
	res["selected_clips"] = selectedClips;
	return res;
}

QJsonObject OpenLoopsRpcServer::handleGetTelemetry(const QJsonObject& params)
{
	QJsonObject res;
	auto* song = Engine::getSong();
	const bool activeOnly = params.value("active_only").toBool(false);

	if (song)
	{
		const int tsigNum = std::max(1, song->getTimeSigModel().getNumerator());
		const int tsigDenom = std::max(1, song->getTimeSigModel().getDenominator());
		const int ticksPerBar = std::max(1, TimePos::ticksPerBar(song->getTimeSigModel()));
		const double ticksPerBeat = static_cast<double>(ticksPerBar) / static_cast<double>(tsigNum);
		const TimePos playPos = song->getPlayPos(Song::PlayMode::Song);
		const int tick = static_cast<int>(playPos.getTicks());
		const int tickInBar = ((tick % ticksPerBar) + ticksPerBar) % ticksPerBar;
		const int beat = std::clamp(static_cast<int>(tickInBar / ticksPerBeat), 0, tsigNum - 1);
		const double beatPhase = std::clamp(std::fmod(static_cast<double>(tickInBar), ticksPerBeat) / ticksPerBeat, 0.0, 1.0);
		const double barPhase = std::clamp(static_cast<double>(tickInBar) / static_cast<double>(ticksPerBar), 0.0, 1.0);

		res["bpm"] = static_cast<int>(song->getTempo());
		res["is_playing"] = song->isPlaying();
		res["tick"] = tick;
		res["bar"] = playPos.getBar();
		res["beat"] = beat;
		res["beat_phase"] = beatPhase;
		res["bar_phase"] = barPhase;
		res["tsig_num"] = tsigNum;
		res["tsig_denom"] = tsigDenom;
	}
	if (auto* journal = Engine::projectJournal())
	{
		res["undo_index"] = journal->currentIndex();
	}

	struct ChordResult
	{
		QString name;
		QString root;
		QString quality;
	};
	auto detectChord = [](uint16_t pcMask, int lowestKey) -> ChordResult {
		static constexpr const char* kNoteNames[12] = {
			"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"
		};
		struct ChordTemplate { uint16_t mask; const char* suffix; const char* quality; };
		static constexpr ChordTemplate kTemplates[] = {
			// 4-note & 5-note chords first
			{ (1u<<0)|(1u<<4)|(1u<<7)|(1u<<11)|(1u<<2), "maj9", "maj9" },
			{ (1u<<0)|(1u<<3)|(1u<<7)|(1u<<10)|(1u<<2), "m9",   "min9" },
			{ (1u<<0)|(1u<<4)|(1u<<7)|(1u<<10)|(1u<<2), "9",    "dom9" },
			{ (1u<<0)|(1u<<4)|(1u<<7)|(1u<<11),         "maj7", "maj7" },
			{ (1u<<0)|(1u<<3)|(1u<<7)|(1u<<10),         "m7",   "min7" },
			{ (1u<<0)|(1u<<4)|(1u<<7)|(1u<<10),         "7",    "dom7" },
			{ (1u<<0)|(1u<<3)|(1u<<6)|(1u<<10),         "m7b5", "m7b5" },
			{ (1u<<0)|(1u<<3)|(1u<<6)|(1u<<9),          "dim7", "dim7" },
			{ (1u<<0)|(1u<<3)|(1u<<7)|(1u<<11),         "mMaj7","minMaj7" },
			{ (1u<<0)|(1u<<4)|(1u<<7)|(1u<<2),          "add9", "add9" },
			// Triads & power chords
			{ (1u<<0)|(1u<<4)|(1u<<7),                  "maj",  "maj" },
			{ (1u<<0)|(1u<<3)|(1u<<7),                  "m",    "min" },
			{ (1u<<0)|(1u<<3)|(1u<<6),                  "dim",  "dim" },
			{ (1u<<0)|(1u<<4)|(1u<<8),                  "aug",  "aug" },
			{ (1u<<0)|(1u<<2)|(1u<<7),                  "sus2", "sus2" },
			{ (1u<<0)|(1u<<5)|(1u<<7),                  "sus4", "sus4" },
			{ (1u<<0)|(1u<<7),                          "5",    "power" }
		};

		if (pcMask == 0) { return {}; }
		// Check lowest sounding pitch class first so root-position chords win over inversions
		const int prefRoot = (lowestKey >= 0) ? (lowestKey % 12) : 0;
		for (int pass = 0; pass < 12; ++pass)
		{
			const int r = (prefRoot + pass) % 12;
			if ((pcMask & (1u << r)) == 0) { continue; }
			uint16_t norm = 0;
			for (int pc = 0; pc < 12; ++pc)
			{
				if (pcMask & (1u << pc))
				{
					norm |= static_cast<uint16_t>(1u << ((pc - r + 12) % 12));
				}
			}
			for (const auto& tmpl : kTemplates)
			{
				if (norm == tmpl.mask)
				{
					const QString rootStr = QString::fromLatin1(kNoteNames[r]);
					return ChordResult{
						rootStr + QString::fromLatin1(tmpl.suffix),
						rootStr,
						QString::fromLatin1(tmpl.quality)
					};
				}
			}
		}
		return {};
	};

	uint64_t globalLo = 0;
	uint64_t globalHi = 0;
	QJsonArray tracksArr;

	auto collectFromContainer = [&](TrackContainer* tc, const QString& scope) {
		if (!tc) { return; }
		for (Track* t : tc->tracks())
		{
			if (!t || t->type() != Track::Type::Instrument) { continue; }
			auto* it = static_cast<InstrumentTrack*>(t);
			const MidiLivePitchSnapshot snap = MidiLivePitchBus::readSnapshot(it->livePitchUid());
			const bool hasNotes = (snap.activeMaskLo != 0 || snap.activeMaskHi != 0);
			if (activeOnly && !hasNotes) { continue; }

			globalLo |= snap.activeMaskLo;
			globalHi |= snap.activeMaskHi;

			QJsonArray notesArr;
			uint16_t pcMask = 0;
			int lowestKey = -1;
			for (int k = 0; k < 128; ++k)
			{
				const bool on = (k < 64)
					? ((snap.activeMaskLo & (uint64_t{1} << k)) != 0)
					: ((snap.activeMaskHi & (uint64_t{1} << (k - 64))) != 0);
				if (on)
				{
					notesArr.append(k);
					pcMask |= static_cast<uint16_t>(1u << (k % 12));
					if (lowestKey < 0) { lowestKey = k; }
				}
			}

			const ChordResult cr = detectChord(pcMask, lowestKey);
			QJsonObject to;
			to["name"] = it->name();
			to["scope"] = scope;
			to["active_notes"] = notesArr;
			to["last_root_key"] = snap.lastRootKey;
			to["chord"] = cr.name;
			to["chord_root"] = cr.root;
			to["chord_quality"] = cr.quality;
			tracksArr.append(to);
		}
	};

	collectFromContainer(song, QStringLiteral("song"));
	collectFromContainer(Engine::patternStore(), QStringLiteral("pattern"));

	QJsonArray globalNotesArr;
	uint16_t globalPcMask = 0;
	int globalLowest = -1;
	for (int k = 0; k < 128; ++k)
	{
		const bool on = (k < 64)
			? ((globalLo & (uint64_t{1} << k)) != 0)
			: ((globalHi & (uint64_t{1} << (k - 64))) != 0);
		if (on)
		{
			globalNotesArr.append(k);
			globalPcMask |= static_cast<uint16_t>(1u << (k % 12));
			if (globalLowest < 0) { globalLowest = k; }
		}
	}
	const ChordResult globalChord = detectChord(globalPcMask, globalLowest);
	res["global_active_notes"] = globalNotesArr;
	res["global_chord"] = globalChord.name;
	res["global_chord_root"] = globalChord.root;
	res["global_chord_quality"] = globalChord.quality;
	res["tracks"] = tracksArr;

	QJsonArray peaksArr;
	if (auto* mixer = Engine::mixer())
	{
		for (int i = 0; i < mixer->numChannels(); ++i)
		{
			const MixerChannel* ch = mixer->mixerChannel(i);
			QJsonObject po;
			po["index"] = i;
			po["name"] = ch->m_name;
			po["peak_l"] = static_cast<double>(ch->m_peakLeft);
			po["peak_r"] = static_cast<double>(ch->m_peakRight);
			po["muted"] = ch->m_muteModel.value();
			peaksArr.append(po);
		}
	}
	res["mixer_peaks"] = peaksArr;
	return res;
}

QJsonObject OpenLoopsRpcServer::handleListMidiOutputs(const QJsonObject&)
{
	QJsonObject res;
	QJsonArray outputs;
	MidiClient* client = Engine::audioEngine() ? Engine::audioEngine()->midiClient() : nullptr;
	res["available"] = (client != nullptr);
	res["is_raw"] = client ? client->isRaw() : false;

	if (client)
	{
		const QStringList ports = client->writablePorts();
		for (const QString& rawPort : ports)
		{
			QJsonObject po;
			po["port"] = rawPort;
			po["display_name"] = MidiPort::friendlyDeviceName(rawPort);
			po["key"] = MidiPort::canonicalDeviceKey(rawPort);
			po["is_internal"] = MidiPort::isInternalOrThroughPort(rawPort);
			outputs.append(po);
		}
	}
	res["outputs"] = outputs;
	return res;
}

QJsonObject OpenLoopsRpcServer::handleSendMidiOut(const QJsonObject& params)
{
	MidiClient* client = Engine::audioEngine() ? Engine::audioEngine()->midiClient() : nullptr;
	if (!client)
	{
		throw std::runtime_error("No MIDI client available");
	}

	QString targetPort;
	const QString requestedPort = params["port"].toString().trimmed();
	if (!client->isRaw())
	{
		const QStringList ports = client->writablePorts();
		if (requestedPort.isEmpty())
		{
			// Pick first non-internal writable port if none specified
			for (const QString& p : ports)
			{
				if (!MidiPort::isInternalOrThroughPort(p))
				{
					targetPort = p;
					break;
				}
			}
			if (targetPort.isEmpty() && !ports.isEmpty())
			{
				targetPort = ports.first();
			}
		}
		else
		{
			// Exact match first, then case-insensitive substring match
			for (const QString& p : ports)
			{
				if (p == requestedPort)
				{
					targetPort = p;
					break;
				}
			}
			if (targetPort.isEmpty())
			{
				for (const QString& p : ports)
				{
					if (p.contains(requestedPort, Qt::CaseInsensitive)
						|| MidiPort::friendlyDeviceName(p).contains(requestedPort, Qt::CaseInsensitive))
					{
						targetPort = p;
						break;
					}
				}
			}
		}
		if (targetPort.isEmpty())
		{
			throw std::runtime_error(
				QStringLiteral("Writable MIDI output port not found: %1").arg(requestedPort).toStdString());
		}
	}

	if (!m_rpcMidiOutPort || m_rpcMidiOutClient != client)
	{
		delete m_rpcMidiOutPort;
		m_rpcMidiOutPort = new MidiPort(
			QStringLiteral("OpenLoopsRpcMidiOut"),
			client,
			nullptr,
			nullptr,
			MidiPort::Mode::Output,
			true);
		m_rpcMidiOutClient = client;
		m_rpcMidiOutSubscribedPort.clear();
	}

	if (!client->isRaw() && m_rpcMidiOutSubscribedPort != targetPort)
	{
		if (!m_rpcMidiOutSubscribedPort.isEmpty())
		{
			m_rpcMidiOutPort->subscribeWritablePort(m_rpcMidiOutSubscribedPort, false);
		}
		m_rpcMidiOutPort->subscribeWritablePort(targetPort, true);
		m_rpcMidiOutSubscribedPort = targetPort;
	}

	QJsonArray events;
	if (params.contains("events") && params["events"].isArray())
	{
		events = params["events"].toArray();
	}
	else
	{
		events.append(params);
	}

	int sent = 0;
	for (const QJsonValue& evVal : events)
	{
		if (!evVal.isObject())
		{
			continue;
		}
		const QJsonObject evObj = evVal.toObject();
		const int ch1 = std::clamp(evObj["channel"].toInt(1), 1, 16);
		const int8_t ch = static_cast<int8_t>(ch1 - 1);

		QString typeStr = evObj["type"].toString().trimmed().toLower();
		if (typeStr.isEmpty())
		{
			if (evObj.contains("cc") || evObj.contains("controller"))
			{
				typeStr = QStringLiteral("cc");
			}
			else if (evObj.contains("program"))
			{
				typeStr = QStringLiteral("program_change");
			}
			else
			{
				typeStr = QStringLiteral("note_on");
			}
		}

		MidiEvent me;
		if (typeStr == "note_on" || typeStr == "noteon" || typeStr == "led")
		{
			const int key = std::clamp(evObj.contains("note") ? evObj["note"].toInt(0) : evObj["key"].toInt(0), 0, 127);
			const int vel = std::clamp(
				evObj.contains("color") ? evObj["color"].toInt(127)
				: (evObj.contains("velocity") ? evObj["velocity"].toInt(127) : evObj["value"].toInt(127)),
				0, 127);
			me = MidiEvent(MidiNoteOn, ch, static_cast<int16_t>(key), static_cast<int16_t>(vel));
		}
		else if (typeStr == "note_off" || typeStr == "noteoff")
		{
			const int key = std::clamp(evObj.contains("note") ? evObj["note"].toInt(0) : evObj["key"].toInt(0), 0, 127);
			const int vel = std::clamp(evObj["velocity"].toInt(0), 0, 127);
			me = MidiEvent(MidiNoteOff, ch, static_cast<int16_t>(key), static_cast<int16_t>(vel));
		}
		else if (typeStr == "cc" || typeStr == "control_change")
		{
			const int cc = std::clamp(evObj.contains("cc") ? evObj["cc"].toInt(0) : evObj["controller"].toInt(0), 0, 127);
			const int val = std::clamp(evObj["value"].toInt(0), 0, 127);
			me = MidiEvent(MidiControlChange, ch, static_cast<int16_t>(cc), static_cast<int16_t>(val));
		}
		else if (typeStr == "program_change" || typeStr == "program")
		{
			const int prog = std::clamp(evObj.contains("program") ? evObj["program"].toInt(0) : evObj["value"].toInt(0), 0, 127);
			me = MidiEvent(MidiProgramChange, ch, static_cast<int16_t>(prog), 0);
		}
		else if (typeStr == "pitch_bend" || typeStr == "pitchbend")
		{
			const int pb = std::clamp(evObj["value"].toInt(8192), 0, 16383);
			me = MidiEvent(MidiPitchBend, ch, static_cast<int16_t>(pb), 0);
		}
		else if (typeStr == "channel_pressure")
		{
			const int val = std::clamp(evObj["value"].toInt(0), 0, 127);
			me = MidiEvent(MidiChannelPressure, ch, static_cast<int16_t>(val), 0);
		}
		else if (typeStr == "key_pressure")
		{
			const int key = std::clamp(evObj.contains("note") ? evObj["note"].toInt(0) : evObj["key"].toInt(0), 0, 127);
			const int val = std::clamp(evObj["value"].toInt(0), 0, 127);
			me = MidiEvent(MidiKeyPressure, ch, static_cast<int16_t>(key), static_cast<int16_t>(val));
		}
		else
		{
			continue;
		}

		m_rpcMidiOutPort->processOutEvent(me, TimePos());
		++sent;
	}

	QJsonObject res;
	res["port"] = client->isRaw() ? QStringLiteral("(raw)") : targetPort;
	res["sent"] = sent;
	return res;
}

QJsonObject OpenLoopsRpcServer::handlePollMidiIn(const QJsonObject& params)
{
	const uint64_t sinceSeq = static_cast<uint64_t>(std::max<qint64>(0, params["since_seq"].toInteger(0)));
	const int maxEvents = std::clamp(params["max_events"].toInt(64), 1, static_cast<int>(MidiRouter::kMidiInRingCapacity));

	uint64_t latestSeq = 0;
	const QVector<MidiInEventRecord> recs = MidiRouter::instance()->pollIncomingEvents(sinceSeq, maxEvents, &latestSeq);

	QJsonArray eventsArr;
	for (const MidiInEventRecord& r : recs)
	{
		QJsonObject eo;
		eo["seq"] = static_cast<qint64>(r.sequence);
		eo["timestamp_ms"] = r.timestampMs;
		eo["channel"] = r.channel + 1; // 1..16
		eo["port"] = QString::fromUtf8(r.portName);

		switch (r.type)
		{
		case MidiNoteOn:
			eo["type"] = (r.data2 > 0) ? QStringLiteral("note_on") : QStringLiteral("note_off");
			eo["note"] = r.data1;
			eo["velocity"] = r.data2;
			break;
		case MidiNoteOff:
			eo["type"] = QStringLiteral("note_off");
			eo["note"] = r.data1;
			eo["velocity"] = r.data2;
			break;
		case MidiControlChange:
			eo["type"] = QStringLiteral("cc");
			eo["cc"] = r.data1;
			eo["value"] = r.data2;
			break;
		case MidiPitchBend:
			eo["type"] = QStringLiteral("pitch_bend");
			eo["value"] = r.data1;
			break;
		case MidiProgramChange:
			eo["type"] = QStringLiteral("program_change");
			eo["program"] = r.data1;
			break;
		case MidiChannelPressure:
			eo["type"] = QStringLiteral("channel_pressure");
			eo["value"] = r.data1;
			break;
		case MidiKeyPressure:
			eo["type"] = QStringLiteral("key_pressure");
			eo["note"] = r.data1;
			eo["value"] = r.data2;
			break;
		default:
			eo["type"] = QStringLiteral("other");
			eo["data1"] = r.data1;
			eo["data2"] = r.data2;
			break;
		}
		eventsArr.append(eo);
	}

	QJsonObject res;
	res["latest_seq"] = static_cast<qint64>(latestSeq);
	res["events"] = eventsArr;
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

} // namespace lmms
