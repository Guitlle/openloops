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
				s["pre_fader"] = r->isPreFader();
				s["pre_fx"] = r->isPreFx();
				s["tap"] = r->isPreFx()
					? QStringLiteral("pre_fx")
					: (r->isPreFader() ? QStringLiteral("pre_fader") : QStringLiteral("post_fader"));
				s["muted"] = r->isMuted();
				s["pan"] = static_cast<double>(r->pan());
				s["mono"] = r->isMono();
				s["pdc_delay_samples"] = static_cast<int>(r->pdcDelaySamples());
				sends.append(s);
			}
			QJsonObject obj;
			obj["index"] = i;
			obj["name"] = ch->m_name;
			obj["color"] = ch->color().has_value() ? ch->color()->name() : QString();
			obj["volume"] = static_cast<double>(ch->m_volumeModel.value());
			obj["pan"] = static_cast<double>(ch->m_panModel.value());
			obj["stereo_separation"] = static_cast<double>(ch->m_stereoWidthModel.value());
			obj["invert_phase"] = ch->m_invertPhaseModel.value();
			obj["swap_stereo"] = ch->m_swapStereoModel.value();
			obj["correlation"] = static_cast<double>(ch->stereoCorrelation());
			obj["muted"] = ch->m_muteModel.value();
			obj["external_output_pair"] = ch->externalOutputPair();
			obj["export_jack_port"] = ch->exportJackPort();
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
	if (params.contains("name"))
	{
		const QString newName = params.value("name").toString().trimmed();
		if (!newName.isEmpty())
		{
			ch->m_name = newName;
			if (ch->exportJackPort()) { mixer->syncExternalBusPorts(); }
		}
	}
	if (params.contains("color"))
	{
		const QColor col(params.value("color").toString().trimmed());
		if (col.isValid()) { ch->setColor(col); }
	}
	if (params.contains("volume")) { ch->m_volumeModel.setValue(static_cast<float>(params.value("volume").toDouble())); }
	if (params.contains("pan")) { ch->m_panModel.setValue(static_cast<float>(params.value("pan").toDouble())); }
	if (params.contains("stereo_separation")) { ch->m_stereoWidthModel.setValue(static_cast<float>(params.value("stereo_separation").toDouble())); }
	if (params.contains("invert_phase")) { ch->m_invertPhaseModel.setValue(params.value("invert_phase").toBool()); }
	if (params.contains("swap_stereo")) { ch->m_swapStereoModel.setValue(params.value("swap_stereo").toBool()); }
	if (params.contains("muted")) { ch->m_muteModel.setValue(params.value("muted").toBool()); }
	if (params.contains("external_output_pair")) { ch->setExternalOutputPair(params.value("external_output_pair").toInt(-1)); }
	if (params.contains("export_jack_port")) { ch->setExportJackPort(params.value("export_jack_port").toBool(false)); }

	QJsonObject res;
	res["index"] = chIdx;
	res["name"] = ch->m_name;
	res["color"] = ch->color().has_value() ? ch->color()->name() : QString();
	res["volume"] = static_cast<double>(ch->m_volumeModel.value());
	res["pan"] = static_cast<double>(ch->m_panModel.value());
	res["stereo_separation"] = static_cast<double>(ch->m_stereoWidthModel.value());
	res["invert_phase"] = ch->m_invertPhaseModel.value();
	res["swap_stereo"] = ch->m_swapStereoModel.value();
	res["muted"] = ch->m_muteModel.value();
	res["external_output_pair"] = ch->externalOutputPair();
	res["export_jack_port"] = ch->exportJackPort();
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
	const bool preFader = params.value("pre_fader").toBool(false);
	const bool preFx = params.value("pre_fx").toBool(false);
	const QString tapStr = params.value("tap").toString().trimmed().toLower();

	if (from < 0 || from >= mixer->numChannels() || to < 0 || to >= mixer->numChannels())
	{
		return QJsonObject{ {"_error", "Channel index out of range"} };
	}
	if (mixer->isInfiniteLoop(from, to))
	{
		return QJsonObject{ {"_error", "Send would create an infinite feedback loop"} };
	}

	MixerRoute* route = mixer->createChannelSend(from, to, amount, sidechain, preFader);
	if (!route) { return QJsonObject{ {"_error", "Failed to create send route"} }; }

	if (tapStr == QLatin1String("pre_fx") || preFx) { route->setTapPoint(MixerRoute::TapPoint::PreFx); }
	else if (tapStr == QLatin1String("pre_fader") || preFader) { route->setTapPoint(MixerRoute::TapPoint::PreFader); }
	else if (tapStr == QLatin1String("post_fader")) { route->setTapPoint(MixerRoute::TapPoint::PostFader); }

	if (params.contains("muted")) { route->setMuted(params.value("muted").toBool()); }
	if (params.contains("pan")) { route->setPan(static_cast<float>(params.value("pan").toDouble())); }
	if (params.contains("mono")) { route->setMono(params.value("mono").toBool()); }

	mixer->recalculateLatencyCompensation();

	QJsonObject res;
	res["from"] = from;
	res["to"] = to;
	res["amount"] = static_cast<double>(route->amount()->value());
	res["sidechain"] = route->isSidechain();
	res["pre_fader"] = route->isPreFader();
	res["pre_fx"] = route->isPreFx();
	res["tap"] = route->isPreFx()
		? QStringLiteral("pre_fx")
		: (route->isPreFader() ? QStringLiteral("pre_fader") : QStringLiteral("post_fader"));
	res["muted"] = route->isMuted();
	res["pan"] = static_cast<double>(route->pan());
	res["mono"] = route->isMono();
	res["pdc_delay_samples"] = static_cast<int>(route->pdcDelaySamples());
	res["total_latency_samples"] = static_cast<int>(mixer->totalLatencySamples());
	return res;
}

QJsonObject OpenLoopsRpcServer::handleListAudioIo(const QJsonObject&)
{
	auto* ae = Engine::audioEngine();
	auto* dev = ae ? ae->audioDev() : nullptr;

	const int outChannels = dev ? static_cast<int>(dev->outputChannels()) : 2;
	const int availPairs = std::max(1, outChannels / 2);

	QJsonArray pairs;
	for (int p = 0; p < MixerChannel::kMaxExternalOutputPairs; ++p)
	{
		QJsonObject po;
		po["pair"] = p;
		po["label"] = QStringLiteral("Out %1-%2").arg(p * 2 + 1).arg(p * 2 + 2);
		po["available"] = (p < availPairs);
		pairs.append(po);
	}

	QJsonArray regPorts;
	if (dev)
	{
		for (const QString& pn : dev->registeredBusPortNames())
		{
			regPorts.append(pn);
		}
	}

	QJsonObject res;
	res["audio_device"] = ae ? ae->audioDevName() : QString();
	res["sample_rate"] = dev ? static_cast<int>(dev->sampleRate()) : (ae ? static_cast<int>(ae->outputSampleRate()) : 44100);
	res["output_channels"] = outChannels;
	res["available_output_pairs"] = availPairs;
	res["max_output_pairs"] = MixerChannel::kMaxExternalOutputPairs;
	res["supports_capture"] = dev && dev->supportsCapture();
	res["supports_named_bus_ports"] = dev && dev->supportsNamedBusPorts();
	res["registered_bus_ports"] = regPorts;
	res["output_pairs"] = pairs;
	return res;
}

QJsonObject OpenLoopsRpcServer::handleApplyRoutingPreset(const QJsonObject& params)
{
	auto* mixer = Engine::mixer();
	if (!mixer) { return QJsonObject{ {"_error", QStringLiteral("Mixer unavailable")} }; }

	const QString preset = params.value("preset").toString().trimmed().toLower();
	auto ensureBus = [&](const QString& name, const QString& hexColor) -> int {
		for (int i = 1; i < mixer->numChannels(); ++i)
		{
			if (mixer->mixerChannel(i)->m_name.compare(name, Qt::CaseInsensitive) == 0)
			{
				if (!hexColor.isEmpty()) { mixer->mixerChannel(i)->setColor(QColor(hexColor)); }
				return i;
			}
		}
		const int idx = mixer->createChannel();
		MixerChannel* ch = mixer->mixerChannel(idx);
		ch->m_name = name;
		if (!hexColor.isEmpty()) { ch->setColor(QColor(hexColor)); }
		return idx;
	};

	QJsonObject created;
	if (preset == QLatin1String("studio_stereo"))
	{
		mixer->mixerChannel(0)->setExternalOutputPair(0);
	}
	else if (preset == QLatin1String("dj_main_cue"))
	{
		mixer->mixerChannel(0)->setExternalOutputPair(0);
		const int deckA = ensureBus(QStringLiteral("Deck A"), QStringLiteral("#4f8cff"));
		const int deckB = ensureBus(QStringLiteral("Deck B"), QStringLiteral("#ff6b4a"));
		const int cue = ensureBus(QStringLiteral("Cue"), QStringLiteral("#f5b731"));

		// Cue bus goes only to Out 3-4 / JACK Cue port, never to Master
		mixer->deleteChannelSend(cue, 0);
		mixer->mixerChannel(cue)->setExternalOutputPair(1);
		mixer->mixerChannel(cue)->setExportJackPort(true);

		// Decks route post-fader to Master and pre-fader (0.0 initially, ready to audition) to Cue
		mixer->createChannelSend(deckA, 0, 1.0f, false, false);
		mixer->createChannelSend(deckB, 0, 1.0f, false, false);
		mixer->createChannelSend(deckA, cue, 0.0f, false, true);
		mixer->createChannelSend(deckB, cue, 0.0f, false, true);

		created["deck_a"] = deckA;
		created["deck_b"] = deckB;
		created["cue"] = cue;
	}
	else if (preset == QLatin1String("live_click_iem"))
	{
		mixer->mixerChannel(0)->setExternalOutputPair(0);
		const int iem = ensureBus(QStringLiteral("IEM / Click"), QStringLiteral("#f5b731"));
		mixer->deleteChannelSend(iem, 0);
		mixer->mixerChannel(iem)->setExternalOutputPair(1);
		mixer->mixerChannel(iem)->setExportJackPort(true);
		created["iem_click"] = iem;
	}
	else if (preset == QLatin1String("stems_bus"))
	{
		const int stems = ensureBus(QStringLiteral("Stems"), QStringLiteral("#9b6bff"));
		const int vocals = ensureBus(QStringLiteral("Vocals"), QStringLiteral("#ff5588"));
		const int drums = ensureBus(QStringLiteral("Drums"), QStringLiteral("#ff8a3d"));
		const int bass = ensureBus(QStringLiteral("Bass"), QStringLiteral("#4f8cff"));
		const int other = ensureBus(QStringLiteral("Other"), QStringLiteral("#32d583"));

		for (int chIdx : {vocals, drums, bass, other})
		{
			mixer->deleteChannelSend(chIdx, 0);
			mixer->createChannelSend(chIdx, stems, 1.0f, false, false);
		}
		mixer->createChannelSend(stems, 0, 1.0f, false, false);

		created["stems"] = stems;
		created["vocals"] = vocals;
		created["drums"] = drums;
		created["bass"] = bass;
		created["other"] = other;
	}
	else
	{
		return QJsonObject{ {"_error", QStringLiteral("Unknown routing preset '%1'. Supported: studio_stereo, dj_main_cue, live_click_iem, stems_bus").arg(preset)} };
	}

	mixer->recalculateLatencyCompensation();
	mixer->syncExternalBusPorts();

	QJsonObject res;
	res["preset"] = preset;
	res["buses"] = created;
	res["channels"] = handleListMixer(QJsonObject{}).value("channels");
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

SampleTrack* OpenLoopsRpcServer::findSampleTrack(const QJsonValue& trackRef) const
{
	auto* song = Engine::getSong();
	if (!song) { return nullptr; }

	int sampleIdx = 0;
	if (trackRef.isDouble())
	{
		const int targetIdx = trackRef.toInt(-1);
		for (Track* t : song->tracks())
		{
			if (auto* st = dynamic_cast<SampleTrack*>(t))
			{
				if (sampleIdx == targetIdx) { return st; }
				++sampleIdx;
			}
		}
		return nullptr;
	}

	const QString name = trackRef.toString().trimmed();
	if (name.isEmpty()) { return nullptr; }
	for (Track* t : song->tracks())
	{
		if (auto* st = dynamic_cast<SampleTrack*>(t))
		{
			if (st->name().compare(name, Qt::CaseInsensitive) == 0) { return st; }
		}
	}
	return nullptr;
}

QJsonObject OpenLoopsRpcServer::serializeSampleClip(SampleClip* clip, int index) const
{
	QJsonObject obj;
	if (!clip) { return obj; }

	obj["index"] = index;
	obj["name"] = clip->getName();
	const QString rawFile = clip->sampleFile();
	obj["file_path"] = rawFile.isEmpty() ? QString() : PathUtil::toAbsolute(rawFile);
	obj["start_tick"] = static_cast<int>(clip->startPosition().getTicks());
	obj["start_bar"] = static_cast<double>(clip->startPosition().getTicks()) / static_cast<double>(DefaultTicksPerBar);
	obj["length_tick"] = static_cast<int>(clip->length().getTicks());
	obj["length_bars"] = static_cast<double>(clip->length().getTicks()) / static_cast<double>(DefaultTicksPerBar);
	obj["muted"] = clip->isMuted();
	obj["gain_db"] = static_cast<double>(clip->gainDb());
	obj["pitch_semitones"] = static_cast<double>(clip->pitchSemitones());
	obj["fade_in_ms"] = static_cast<double>(clip->fadeInMs());
	obj["fade_out_ms"] = static_cast<double>(clip->fadeOutMs());
	obj["take_lane"] = clip->takeLane();
	obj["warp_mode"] = static_cast<int>(clip->warpMode());
	obj["source_bpm"] = static_cast<double>(clip->sourceBpm());
	obj["color"] = clip->color().has_value() ? clip->color()->name() : QString();

	const auto& buf = clip->sample().buffer();
	const int sr = static_cast<int>(buf.sampleRate());
	const qint64 frames = static_cast<qint64>(buf.size());
	obj["sample_rate"] = sr;
	obj["frames"] = frames;
	obj["duration_sec"] = (sr > 0) ? (static_cast<double>(frames) / static_cast<double>(sr)) : 0.0;
	return obj;
}

QJsonObject OpenLoopsRpcServer::serializeSampleTrack(SampleTrack* track, int index) const
{
	QJsonObject obj;
	if (!track) { return obj; }

	obj["index"] = index;
	obj["name"] = track->name();
	obj["volume"] = static_cast<double>(track->volumeModel()->value());
	obj["pan"] = static_cast<double>(track->panningModel()->value());
	obj["muted"] = track->isMuted();
	obj["mixer_channel"] = track->mixerChannelModel()->value();
	obj["color"] = track->color().has_value() ? track->color()->name() : QString();
	obj["record_armed"] = track->isRecordArmed();
	obj["monitor_input"] = track->isMonitorInput();
	obj["auto_crossfade"] = track->autoCrossfadeEnabled();
	obj["comp_group"] = track->compGroup();
	obj["num_take_lanes"] = track->numTakeLanes();

	QJsonArray clipsArr;
	const auto& clips = track->getClips();
	for (size_t i = 0; i < clips.size(); ++i)
	{
		if (auto* sc = dynamic_cast<SampleClip*>(clips[i]))
		{
			clipsArr.append(serializeSampleClip(sc, static_cast<int>(i)));
		}
	}
	obj["clips"] = clipsArr;
	return obj;
}

QJsonObject OpenLoopsRpcServer::handleListSampleTracks(const QJsonObject& params)
{
	auto* song = Engine::getSong();
	if (!song) { return QJsonObject{ {"_error", QStringLiteral("Song not initialized")} }; }

	const bool hasFilter = params.contains("track") && !params.value("track").isNull();
	SampleTrack* filterTrack = hasFilter ? findSampleTrack(params.value("track")) : nullptr;
	if (hasFilter && !filterTrack)
	{
		return QJsonObject{ {"_error", QStringLiteral("SampleTrack not found")} };
	}

	QJsonArray arr;
	int sampleIdx = 0;
	for (Track* t : song->tracks())
	{
		if (auto* st = dynamic_cast<SampleTrack*>(t))
		{
			if (!filterTrack || st == filterTrack)
			{
				arr.append(serializeSampleTrack(st, sampleIdx));
			}
			++sampleIdx;
		}
	}

	QJsonObject res;
	res["sample_tracks"] = arr;
	res["count"] = arr.size();
	return res;
}

QJsonObject OpenLoopsRpcServer::handleAddSampleTrack(const QJsonObject& params)
{
	auto* song = Engine::getSong();
	if (!song) { return QJsonObject{ {"_error", QStringLiteral("Song not initialized")} }; }

	const QString name = params.value("name").toString(QStringLiteral("Audio")).trimmed();
	const bool reuse = params.value("reuse").toBool(true);

	SampleTrack* track = nullptr;
	bool reused = false;
	if (reuse && !name.isEmpty())
	{
		track = findSampleTrack(QJsonValue(name));
		if (track) { reused = true; }
	}

	if (!track)
	{
		track = dynamic_cast<SampleTrack*>(Track::create(Track::Type::Sample, song));
		if (!track) { return QJsonObject{ {"_error", QStringLiteral("Failed to create SampleTrack")} }; }
		if (!name.isEmpty()) { track->setName(name); }
	}

	if (params.contains("mixer_channel"))
	{
		if (auto* ch = findMixerChannel(params.value("mixer_channel")))
		{
			track->mixerChannelModel()->setValue(ch->index());
		}
		else if (params.value("mixer_channel").isDouble())
		{
			track->mixerChannelModel()->setValue(params.value("mixer_channel").toInt());
		}
	}
	if (params.contains("volume"))
	{
		track->volumeModel()->setValue(static_cast<float>(params.value("volume").toDouble()));
	}
	if (params.contains("pan"))
	{
		track->panningModel()->setValue(static_cast<float>(params.value("pan").toDouble()));
	}
	if (params.contains("muted"))
	{
		track->setMuted(params.value("muted").toBool());
	}
	if (params.contains("color"))
	{
		const QColor col(params.value("color").toString().trimmed());
		if (col.isValid()) { track->setColor(col); }
	}

	int sampleIdx = 0;
	for (Track* t : song->tracks())
	{
		if (t == track) { break; }
		if (t->type() == Track::Type::Sample) { ++sampleIdx; }
	}

	QJsonObject res = serializeSampleTrack(track, sampleIdx);
	res["reused"] = reused;
	return res;
}

QJsonObject OpenLoopsRpcServer::handleAddSampleClip(const QJsonObject& params)
{
	auto* song = Engine::getSong();
	if (!song) { return QJsonObject{ {"_error", QStringLiteral("Song not initialized")} }; }

	const QString rawPath = params.value("file_path").toString(params.value("path").toString()).trimmed();
	if (rawPath.isEmpty())
	{
		return QJsonObject{ {"_error", QStringLiteral("Missing required parameter: file_path")} };
	}
	const QFileInfo fi(rawPath);
	if (!fi.exists() || !fi.isFile())
	{
		return QJsonObject{ {"_error", QStringLiteral("Audio file not found: %1").arg(rawPath)} };
	}

	SampleTrack* track = findSampleTrack(params.value("track"));
	bool trackCreated = false;
	if (!track)
	{
		const bool createTrack = params.value("create_track").toBool(true);
		const QString trackName = params.value("track").toString().trimmed();
		if (createTrack && !trackName.isEmpty())
		{
			track = dynamic_cast<SampleTrack*>(Track::create(Track::Type::Sample, song));
			if (!track) { return QJsonObject{ {"_error", QStringLiteral("Failed to create SampleTrack")} }; }
			track->setName(trackName);
			trackCreated = true;
		}
		else
		{
			return QJsonObject{ {"_error", QStringLiteral("SampleTrack not found")} };
		}
	}

	tick_t startTick = 0;
	if (params.contains("start_tick"))
	{
		startTick = std::max<tick_t>(0, params.value("start_tick").toInt(0));
	}
	else if (params.contains("bar"))
	{
		const double bar = std::max(0.0, params.value("bar").toDouble(0.0));
		startTick = static_cast<tick_t>(std::llround(bar * static_cast<double>(DefaultTicksPerBar)));
	}

	auto* clip = dynamic_cast<SampleClip*>(track->createClip(TimePos(startTick)));
	if (!clip) { return QJsonObject{ {"_error", QStringLiteral("Failed to create SampleClip")} }; }

	clip->setSampleFile(fi.absoluteFilePath());
	clip->setAutoResize(true);
	clip->updateLength();

	if (params.contains("name"))
	{
		const QString clipName = params.value("name").toString().trimmed();
		if (!clipName.isEmpty()) { clip->setName(clipName); }
	}
	if (params.contains("muted")) { clip->setMuted(params.value("muted").toBool()); }
	if (params.contains("gain_db")) { clip->setGainDb(static_cast<float>(params.value("gain_db").toDouble())); }
	if (params.contains("pitch_semitones")) { clip->setPitchSemitones(static_cast<float>(params.value("pitch_semitones").toDouble())); }
	if (params.contains("take_lane")) { clip->setTakeLane(std::max(0, params.value("take_lane").toInt(0))); }
	if (params.contains("color"))
	{
		const QColor col(params.value("color").toString().trimmed());
		if (col.isValid()) { clip->setColor(col); }
	}
	if (params.contains("length_tick"))
	{
		const tick_t len = std::max<tick_t>(1, params.value("length_tick").toInt());
		clip->setAutoResize(false);
		clip->changeLength(TimePos(len));
	}
	else if (params.contains("bars"))
	{
		const double bars = std::max(0.0625, params.value("bars").toDouble(1.0));
		const tick_t len = static_cast<tick_t>(std::llround(bars * static_cast<double>(DefaultTicksPerBar)));
		clip->setAutoResize(false);
		clip->changeLength(TimePos(len));
	}

	track->updateAutoCrossfades();

	int clipIdx = -1;
	const auto& clips = track->getClips();
	for (size_t i = 0; i < clips.size(); ++i)
	{
		if (clips[i] == clip) { clipIdx = static_cast<int>(i); break; }
	}

	QJsonObject res = serializeSampleClip(clip, clipIdx);
	res["track"] = track->name();
	res["track_created"] = trackCreated;
	return res;
}

} // namespace lmms
