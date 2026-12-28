/*
 * OpenLoopsRpcInternal.h - Shared internal includes and inline JSON-RPC helpers
 *
 * Copyright (c) 2026 OpenLoops Studio Contributors
 */

#ifndef OPENLOOPS_RPC_INTERNAL_H
#define OPENLOOPS_RPC_INTERNAL_H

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
#include "MidiClient.h"
#include "MidiClip.h"
#include "MidiFx.h"
#include "MidiPort.h"
#include "MidiRouter.h"
#include "Mixer.h"
#include "Note.h"
#include "ParamPath.h"
#include "PathUtil.h"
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

namespace lmms::rpc_detail
{

inline QJsonObject makeResult(const QJsonValue& id, const QJsonValue& result)
{
	QJsonObject resp;
	resp["jsonrpc"] = "2.0";
	resp["id"] = id;
	resp["result"] = result;
	return resp;
}

inline QJsonObject makeError(const QJsonValue& id, int code, const QString& message)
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

inline QString normalizeParamName(const QString& name)
{
	QString out = name.toLower();
	out.replace(QLatin1Char('_'), QLatin1Char(' '));
	out.replace(QLatin1Char('-'), QLatin1Char(' '));
	out.replace(QLatin1Char('/'), QLatin1Char(' '));
	return out.simplified();
}

} // namespace lmms::rpc_detail

#endif // OPENLOOPS_RPC_INTERNAL_H
