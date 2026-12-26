/*
 * RpcTracksAndMixer.cpp - JSON-RPC handlers for tracks, parameters, mixer, PDC, grooves, plugins & track freeze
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

} // namespace lmms
