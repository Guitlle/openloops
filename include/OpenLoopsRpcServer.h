/*
 * OpenLoopsRpcServer.h - Local JSON-RPC 2.0 control server for live coding & scaffolding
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

#ifndef OPENLOOPS_RPC_SERVER_H
#define OPENLOOPS_RPC_SERVER_H

#include <QHash>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QObject>
#include <QString>

#include "lmms_export.h"

namespace lmms
{

class AutomatableModel;
class Effect;
class EffectChain;
class InstrumentTrack;
class MidiClient;
class MidiPort;
class MixerChannel;
class SampleClip;
class SampleTrack;

/**
 * Newline-delimited JSON-RPC 2.0 server over QLocalServer (Unix socket / named pipe).
 *
 * Designed as the thin command seam underneath:
 *  - High-level Python / FoxDot / Sonic Pi-style live-coding DSLs
 *  - External AI / MCP project scaffolding adapters
 *  - Automated headless testing
 */
class LMMS_EXPORT OpenLoopsRpcServer : public QObject
{
	Q_OBJECT
public:
	explicit OpenLoopsRpcServer(QObject* parent = nullptr);
	~OpenLoopsRpcServer() override;

	bool start(const QString& socketName = defaultSocketName());
	void stop();
	bool isListening() const { return m_server.isListening(); }
	QString fullServerName() const { return m_server.fullServerName(); }

	static QString defaultSocketName();

	//! Dispatch a single JSON-RPC request object (exposed for direct unit testing)
	QJsonObject dispatchRequest(const QJsonObject& request);

private slots:
	void onNewConnection();
	void onClientReadyRead();
	void onClientDisconnected();

private:
	QJsonObject handlePing(const QJsonObject& params);
	QJsonObject handleGetState(const QJsonObject& params);
	QJsonObject handleSetBpm(const QJsonObject& params);
	QJsonObject handlePlay(const QJsonObject& params);
	QJsonObject handleStop(const QJsonObject& params);
	QJsonObject handleAddTrack(const QJsonObject& params);
	QJsonObject handleSetPattern(const QJsonObject& params);
	QJsonObject handleSetPatternCode(const QJsonObject& params);
	QJsonObject handleGetPatternCode(const QJsonObject& params);
	QJsonObject handleBakePatternCode(const QJsonObject& params);
	QJsonObject handleListParams(const QJsonObject& params);
	QJsonObject handleSetParam(const QJsonObject& params);
	QJsonObject handleSetTrackMix(const QJsonObject& params);
	QJsonObject handleCreateMixerChannel(const QJsonObject& params);
	QJsonObject handleListMixer(const QJsonObject& params);
	QJsonObject handleSetMixerChannel(const QJsonObject& params);
	QJsonObject handleAddSend(const QJsonObject& params);
	QJsonObject handleRemoveSend(const QJsonObject& params);
	QJsonObject handleGetPdc(const QJsonObject& params);
	QJsonObject handleListGrooveStyles(const QJsonObject& params);
	QJsonObject handleGenerateGroove(const QJsonObject& params);
	QJsonObject handleListPlugins(const QJsonObject& params);
	QJsonObject handleFreezeTrack(const QJsonObject& params);
	QJsonObject handleUnfreezeTrack(const QJsonObject& params);
	QJsonObject handleRecordStatus(const QJsonObject& params);
	QJsonObject handleRecordStart(const QJsonObject& params);
	QJsonObject handleRecordStop(const QJsonObject& params);
	QJsonObject handleRecordSplitTake(const QJsonObject& params);
	QJsonObject handleRecordDumpRetro(const QJsonObject& params);
	QJsonObject handleTrackArm(const QJsonObject& params);
	QJsonObject handleTrackTakeLanes(const QJsonObject& params);
	QJsonObject handleTrackCompTake(const QJsonObject& params);
	QJsonObject handleClipAudioTools(const QJsonObject& params);
	QJsonObject handleConsolidate(const QJsonObject& params);
	QJsonObject handlePatternSteps(const QJsonObject& params);
	QJsonObject handleAddEffect(const QJsonObject& params);
	QJsonObject handleListEffects(const QJsonObject& params);
	QJsonObject handleSetEffectParam(const QJsonObject& params);
	QJsonObject handleRemoveEffect(const QJsonObject& params);
	QJsonObject handleSetAutomation(const QJsonObject& params);
	QJsonObject handleSaveProject(const QJsonObject& params);
	QJsonObject handleListMidiFx(const QJsonObject& params);
	QJsonObject handleAddMidiFx(const QJsonObject& params);
	QJsonObject handleSetMidiFx(const QJsonObject& params);
	QJsonObject handleRemoveMidiFx(const QJsonObject& params);
	QJsonObject handleMoveMidiFx(const QJsonObject& params);
	QJsonObject handleClearMidiFx(const QJsonObject& params);
	QJsonObject handleBakeMidiFx(const QJsonObject& params);
	QJsonObject handleUndo(const QJsonObject& params);
	QJsonObject handleRedo(const QJsonObject& params);
	QJsonObject handleUndoHistory(const QJsonObject& params);
	QJsonObject handleBeginUndoMacro(const QJsonObject& params);
	QJsonObject handleEndUndoMacro(const QJsonObject& params);
	QJsonObject handleListModulators(const QJsonObject& params);
	QJsonObject handleAddModulator(const QJsonObject& params);
	QJsonObject handleSetModulator(const QJsonObject& params);
	QJsonObject handleRemoveModulator(const QJsonObject& params);
	QJsonObject handleMapModulator(const QJsonObject& params);
	QJsonObject handleUnmapModulator(const QJsonObject& params);
	QJsonObject handleClearModulators(const QJsonObject& params);
	QJsonObject handleListPatterns(const QJsonObject& params);
	QJsonObject handleEnsurePattern(const QJsonObject& params);
	QJsonObject handleQueuePattern(const QJsonObject& params);
	QJsonObject handleCancelQueuedPattern(const QJsonObject& params);
	QJsonObject handleLoopDeckStatus(const QJsonObject& params);
	QJsonObject handleLoopDeckAdd(const QJsonObject& params);
	QJsonObject handleLoopDeckRemove(const QJsonObject& params);
	QJsonObject handleLoopDeckAction(const QJsonObject& params);
	QJsonObject handleLoopDeckCommitRetro(const QJsonObject& params);
	QJsonObject handleLoopDeckSetLayer(const QJsonObject& params);
	QJsonObject handleLoopDeckExportSong(const QJsonObject& params);
	QJsonObject handleLoopDeckState(const QJsonObject& params);
	QJsonObject handleLoopDeckMomentary(const QJsonObject& params);
	QJsonObject handleLoopDeckBindMidi(const QJsonObject& params);
	QJsonObject handleAddScriptTrack(const QJsonObject& params);
	QJsonObject handleListScriptTracks(const QJsonObject& params);
	QJsonObject handleAddScriptTrigger(const QJsonObject& params);
	QJsonObject handleRemoveScriptTrigger(const QJsonObject& params);
	QJsonObject handleRunScriptTrigger(const QJsonObject& params);
	QJsonObject handleListSampleTracks(const QJsonObject& params);
	QJsonObject handleAddSampleTrack(const QJsonObject& params);
	QJsonObject handleAddSampleClip(const QJsonObject& params);
	QJsonObject handleListClips(const QJsonObject& params);
	QJsonObject handleGetNotes(const QJsonObject& params);
	QJsonObject handleListAutomation(const QJsonObject& params);
	QJsonObject handleGetSelection(const QJsonObject& params);
	QJsonObject handleListAudioIo(const QJsonObject& params);
	QJsonObject handleApplyRoutingPreset(const QJsonObject& params);
	QJsonObject handleGetTelemetry(const QJsonObject& params);
	QJsonObject handleListMidiOutputs(const QJsonObject& params);
	QJsonObject handleSendMidiOut(const QJsonObject& params);
	QJsonObject handlePollMidiIn(const QJsonObject& params);

	InstrumentTrack* findInstrumentTrack(const QJsonValue& trackRef,
		bool preferPatternStore = false,
		bool* outInPatternStore = nullptr) const;
	SampleTrack* findSampleTrack(const QJsonValue& trackRef) const;
	QJsonObject serializeSampleClip(SampleClip* clip, int index) const;
	QJsonObject serializeSampleTrack(SampleTrack* track, int index) const;
	MixerChannel* findMixerChannel(const QJsonValue& channelRef) const;
	EffectChain* resolveEffectChain(const QJsonObject& params, QString* outTargetLabel = nullptr) const;
	Effect* findEffect(EffectChain* chain, const QJsonValue& effectRef) const;
	QList<AutomatableModel*> collectTrackParams(InstrumentTrack* track) const;
	QList<AutomatableModel*> collectEffectParams(Effect* effect) const;
	QList<AutomatableModel*> collectMixerChannelParams(MixerChannel* channel) const;
	static AutomatableModel* matchParam(const QList<AutomatableModel*>& models, const QJsonValue& paramRef);

	QLocalServer m_server;
	QString m_socketName;
	QHash<QLocalSocket*, QByteArray> m_buffers;
	QHash<QLocalSocket*, int> m_clientMacroDepth;
	QLocalSocket* m_activeClient = nullptr;
	MidiPort* m_rpcMidiOutPort = nullptr;
	MidiClient* m_rpcMidiOutClient = nullptr;
	QString m_rpcMidiOutSubscribedPort;
};

} // namespace lmms

#endif // OPENLOOPS_RPC_SERVER_H
