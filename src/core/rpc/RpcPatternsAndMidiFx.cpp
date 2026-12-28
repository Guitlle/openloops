/*
 * RpcPatternsAndMidiFx.cpp - JSON-RPC handlers for patterns, step sequencer, pattern live-coding & MIDI FX chain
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

QJsonObject OpenLoopsRpcServer::handleListClips(const QJsonObject& params)
{
	auto* song = Engine::getSong();
	if (!song) { return QJsonObject{{"_error", QStringLiteral("Song not initialized")}}; }

	const QString scope = params.value("scope").toString(QStringLiteral("song")).trimmed().toLower();
	const bool inPatternStore = (scope == QLatin1String("pattern") || scope == QLatin1String("pattern_editor"));
	TrackContainer* container = inPatternStore ? static_cast<TrackContainer*>(Engine::patternStore())
		: static_cast<TrackContainer*>(song);
	if (!container) { return QJsonObject{{"_error", QStringLiteral("TrackContainer unavailable")}}; }

	const QString typeFilter = params.value("type").toString(QStringLiteral("all")).trimmed().toLower();
	const QString trackFilter = params.value("track").toString().trimmed();

	QJsonArray clipsArr;
	for (Track* t : container->tracks())
	{
		if (!t) { continue; }
		if (!trackFilter.isEmpty() && t->name().compare(trackFilter, Qt::CaseInsensitive) != 0)
		{
			continue;
		}

		QString trackType;
		switch (t->type())
		{
			case Track::Type::Instrument: trackType = QStringLiteral("instrument"); break;
			case Track::Type::Sample: trackType = QStringLiteral("sample"); break;
			case Track::Type::Pattern: trackType = QStringLiteral("pattern"); break;
			case Track::Type::Automation: trackType = QStringLiteral("automation"); break;
			default: continue;
		}

		if (typeFilter != QLatin1String("all"))
		{
			const bool matchMidi = (typeFilter == QLatin1String("midi") || typeFilter == QLatin1String("instrument"))
				&& t->type() == Track::Type::Instrument;
			const bool matchSample = (typeFilter == QLatin1String("sample") || typeFilter == QLatin1String("audio"))
				&& t->type() == Track::Type::Sample;
			const bool matchPattern = (typeFilter == QLatin1String("pattern"))
				&& t->type() == Track::Type::Pattern;
			const bool matchAuto = (typeFilter == QLatin1String("automation"))
				&& t->type() == Track::Type::Automation;
			if (!matchMidi && !matchSample && !matchPattern && !matchAuto) { continue; }
		}

		const auto& clips = t->getClips();
		for (size_t i = 0; i < clips.size(); ++i)
		{
			Clip* c = clips[i];
			if (!c) { continue; }

			QJsonObject obj;
			obj["track"] = t->name();
			obj["track_type"] = trackType;
			obj["scope"] = inPatternStore ? QStringLiteral("pattern") : QStringLiteral("song");
			obj["clip_index"] = static_cast<int>(i);
			obj["name"] = c->name();
			obj["start_tick"] = static_cast<int>(c->startPosition().getTicks());
			obj["start_bar"] = static_cast<double>(c->startPosition().getTicks()) / static_cast<double>(DefaultTicksPerBar);
			obj["length_tick"] = static_cast<int>(c->length().getTicks());
			obj["length_bars"] = static_cast<double>(c->length().getTicks()) / static_cast<double>(DefaultTicksPerBar);
			obj["muted"] = c->isMuted();
			obj["color"] = c->color().has_value() ? c->color()->name() : QString();

			if (auto* mc = dynamic_cast<MidiClip*>(c))
			{
				obj["note_count"] = static_cast<int>(mc->notes().size());
				obj["has_code"] = mc->isCodeMode();
				if (inPatternStore) { obj["pattern"] = static_cast<int>(i); }
			}
			else if (auto* sc = dynamic_cast<SampleClip*>(c))
			{
				const QString rawFile = sc->sampleFile();
				obj["file_path"] = rawFile.isEmpty() ? QString() : PathUtil::toAbsolute(rawFile);
				obj["gain_db"] = static_cast<double>(sc->gainDb());
				obj["take_lane"] = sc->takeLane();
			}
			else if (auto* pt = dynamic_cast<PatternTrack*>(t))
			{
				obj["pattern_index"] = pt->patternIndex();
			}
			else if (auto* ac = dynamic_cast<AutomationClip*>(c))
			{
				obj["node_count"] = static_cast<int>(ac->getTimeMap().size());
				QJsonArray targetNames;
				for (const auto& mPtr : ac->objects())
				{
					if (mPtr) { targetNames.append(mPtr->displayName()); }
				}
				obj["targets"] = targetNames;
			}

			clipsArr.append(obj);
		}
	}

	QJsonObject res;
	res["scope"] = inPatternStore ? QStringLiteral("pattern") : QStringLiteral("song");
	res["clips"] = clipsArr;
	res["count"] = clipsArr.size();
	return res;
}

QJsonObject OpenLoopsRpcServer::handleGetNotes(const QJsonObject& params)
{
	const bool hasPattern = params.contains("pattern") && !params.value("pattern").isNull();
	bool inPatternStore = false;
	InstrumentTrack* track = findInstrumentTrack(params.value("track"), hasPattern, &inPatternStore);
	if (!track) { return QJsonObject{{"_error", QStringLiteral("Track not found")}}; }

	MidiClip* clip = nullptr;
	int resolvedIndex = -1;

	if (inPatternStore)
	{
		int patIdx = 0;
		if (hasPattern) { patIdx = std::max(0, params.value("pattern").toInt(0)); }
		else if (auto* ps = Engine::patternStore()) { patIdx = std::max(0, ps->currentPattern()); }

		const auto& clips = track->getClips();
		if (patIdx < static_cast<int>(clips.size()))
		{
			clip = dynamic_cast<MidiClip*>(clips[static_cast<size_t>(patIdx)]);
			resolvedIndex = patIdx;
		}
	}
	else
	{
		const auto& clips = track->getClips();
		if (params.contains("bar") && !params.value("bar").isNull())
		{
			const tick_t targetTick = static_cast<tick_t>(
				std::llround(std::max(0.0, params.value("bar").toDouble(0.0)) * static_cast<double>(DefaultTicksPerBar)));
			for (size_t i = 0; i < clips.size(); ++i)
			{
				auto* mc = dynamic_cast<MidiClip*>(clips[i]);
				if (!mc) { continue; }
				const tick_t s = mc->startPosition().getTicks();
				const tick_t e = s + mc->length().getTicks();
				if (targetTick >= s && targetTick < e)
				{
					clip = mc;
					resolvedIndex = static_cast<int>(i);
					break;
				}
			}
		}
		else
		{
			const int clipIdx = std::max(0, params.value("clip_index").toInt(0));
			if (clipIdx < static_cast<int>(clips.size()))
			{
				clip = dynamic_cast<MidiClip*>(clips[static_cast<size_t>(clipIdx)]);
				resolvedIndex = clipIdx;
			}
		}
	}

	if (!clip)
	{
		return QJsonObject{{"_error", QStringLiteral("MidiClip not found on track")}};
	}

	QJsonArray notesArr;
	for (const Note* n : clip->notes())
	{
		if (!n) { continue; }
		QJsonObject no;
		no["key"] = n->key();
		no["pos_tick"] = static_cast<int>(n->pos().getTicks());
		no["length_tick"] = static_cast<int>(n->length().getTicks());
		no["volume"] = static_cast<int>(n->getVolume());
		no["panning"] = static_cast<int>(n->getPanning());
		no["slide"] = n->isSlide();
		no["type"] = (n->type() == Note::Type::Step) ? QStringLiteral("step") : QStringLiteral("regular");
		notesArr.append(no);
	}

	QJsonObject res;
	res["track"] = track->name();
	res["scope"] = inPatternStore ? QStringLiteral("pattern") : QStringLiteral("song");
	res["clip_index"] = resolvedIndex;
	res["start_tick"] = static_cast<int>(clip->startPosition().getTicks());
	res["length_tick"] = static_cast<int>(clip->length().getTicks());
	res["note_count"] = notesArr.size();
	res["notes"] = notesArr;
	return res;
}

} // namespace lmms
