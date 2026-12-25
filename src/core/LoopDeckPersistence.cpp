/*
 * LoopDeckPersistence.cpp - WAV layer I/O, XML persistence & instrument target resolution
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

#include "LoopDeckInternal.h"
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <sndfile.h>

namespace lmms
{

using namespace loopdeck_detail;

QString LoopDeckEngine::saveAudioLayerWav(
	uint32_t loopId,
	uint32_t layerId,
	const std::vector<SampleFrame>& samples,
	sample_rate_t sr) const
{
	if (samples.empty()) { return {}; }
	QString dir = ConfigManager::inst()->workingDir() + QStringLiteral("/recordings");
	if (!QDir().mkpath(dir)) { return {}; }

	const QString ts = QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_hhmmss_zzz"));
	const QString path = QStringLiteral("%1/loopdeck_%2_L%3_%4.wav")
		.arg(dir).arg(loopId).arg(layerId).arg(ts);

	SF_INFO sfInfo{};
	sfInfo.samplerate = static_cast<int>(sr > 0 ? sr : 48000);
	sfInfo.channels = 2;
	sfInfo.format = SF_FORMAT_WAV | SF_FORMAT_FLOAT;

	SNDFILE* sf = sf_open(path.toUtf8().constData(), SFM_WRITE, &sfInfo);
	if (!sf) { return {}; }

	std::vector<float> interleaved(samples.size() * 2);
	for (size_t i = 0; i < samples.size(); ++i)
	{
		interleaved[i * 2] = samples[i][0];
		interleaved[i * 2 + 1] = samples[i][1];
	}
	sf_writef_float(sf, interleaved.data(), static_cast<sf_count_t>(samples.size()));
	sf_close(sf);
	return path;
}

bool LoopDeckEngine::loadAudioLayerWav(
	const QString& path,
	std::vector<SampleFrame>& outSamples,
	sample_rate_t& outSr) const
{
	outSamples.clear();
	if (path.isEmpty() || !QFileInfo::exists(path)) { return false; }

	SF_INFO sfInfo{};
	SNDFILE* sf = sf_open(path.toUtf8().constData(), SFM_READ, &sfInfo);
	if (!sf || sfInfo.frames <= 0 || sfInfo.channels <= 0)
	{
		if (sf) { sf_close(sf); }
		return false;
	}

	outSr = static_cast<sample_rate_t>(sfInfo.samplerate > 0 ? sfInfo.samplerate : 48000);
	std::vector<float> raw(static_cast<size_t>(sfInfo.frames) * static_cast<size_t>(sfInfo.channels));
	const sf_count_t readFrames = sf_readf_float(sf, raw.data(), sfInfo.frames);
	sf_close(sf);
	if (readFrames <= 0) { return false; }

	outSamples.resize(static_cast<size_t>(readFrames));
	const int ch = sfInfo.channels;
	for (sf_count_t i = 0; i < readFrames; ++i)
	{
		const float l = raw[static_cast<size_t>(i * ch)];
		const float r = (ch >= 2) ? raw[static_cast<size_t>(i * ch + 1)] : l;
		outSamples[static_cast<size_t>(i)] = SampleFrame{l, r};
	}
	return true;
}

bool LoopDeckEngine::hasPersistentState() const
{
	std::lock_guard<std::mutex> lock(m_mutex);
	return !m_slots.empty() || !m_states.empty() || !m_midiBindings.empty()
		|| m_metronomeEnabled.load(std::memory_order_relaxed);
}

void LoopDeckEngine::saveSettings(QDomDocument& doc, QDomElement& parent) const
{
	std::lock_guard<std::mutex> lock(m_mutex);
	if (m_slots.empty() && m_states.empty() && m_midiBindings.empty()
		&& !m_metronomeEnabled.load(std::memory_order_relaxed))
	{
		return;
	}

	QDomElement root = doc.createElement(QStringLiteral("loopdeck"));
	root.setAttribute(QStringLiteral("quantize"), m_quantizeMode.load(std::memory_order_relaxed));
	root.setAttribute(QStringLiteral("capturemode"), m_captureMode.load(std::memory_order_relaxed));
	root.setAttribute(QStringLiteral("clockmode"), m_clockMode.load(std::memory_order_relaxed));
	root.setAttribute(QStringLiteral("metronome"), m_metronomeEnabled.load(std::memory_order_relaxed) ? 1 : 0);
	root.setAttribute(QStringLiteral("metronome_gain"), static_cast<double>(m_metronomeGain.load(std::memory_order_relaxed)));

	const QDir workDir(ConfigManager::inst()->workingDir());

	for (const auto& s : m_slots)
	{
		if (!s) { continue; }
		QDomElement le = doc.createElement(QStringLiteral("loop"));
		le.setAttribute(QStringLiteral("id"), static_cast<qulonglong>(s->cfg.id));
		le.setAttribute(QStringLiteral("name"), s->cfg.name);
		le.setAttribute(QStringLiteral("kind"), static_cast<int>(s->cfg.kind));
		le.setAttribute(QStringLiteral("mixerch"), s->cfg.mixerChannel);
		le.setAttribute(QStringLiteral("insttrack"),
			s->cfg.instrumentTrack ? s->cfg.instrumentTrack->name() : s->cfg.instrumentTrackName);
		le.setAttribute(QStringLiteral("lengthbeats"), s->cfg.lengthBeats);
		le.setAttribute(QStringLiteral("autolength"), s->cfg.autoLength ? 1 : 0);
		le.setAttribute(QStringLiteral("phaseoffset"), s->cfg.phaseOffsetBeats);
		le.setAttribute(QStringLiteral("steps"), s->cfg.stepsPerCycle);
		le.setAttribute(QStringLiteral("gain"), s->cfg.gain);
		le.setAttribute(QStringLiteral("reversed"), s->cfg.reversed ? 1 : 0);
		le.setAttribute(QStringLiteral("speed"), s->cfg.speedRatio);
		le.setAttribute(QStringLiteral("gate"), s->cfg.gateEnabled ? 1 : 0);
		le.setAttribute(QStringLiteral("gatesteps"), s->cfg.gateSteps);
		le.setAttribute(QStringLiteral("gatepulses"), s->cfg.gatePulses);
		le.setAttribute(QStringLiteral("gaterot"), s->cfg.gateRotation);
		le.setAttribute(QStringLiteral("gatedepth"), s->cfg.gateDepth);

		for (const auto& al : s->audioLayers)
		{
			QDomElement ae = doc.createElement(QStringLiteral("audiolayer"));
			ae.setAttribute(QStringLiteral("id"), static_cast<qulonglong>(al.id));
			ae.setAttribute(QStringLiteral("name"), al.name);
			QString storedPath = al.wavPath;
			if (!storedPath.isEmpty() && storedPath.startsWith(workDir.absolutePath()))
			{
				storedPath = workDir.relativeFilePath(storedPath);
			}
			ae.setAttribute(QStringLiteral("wav"), storedPath);
			ae.setAttribute(QStringLiteral("gain"), al.gain);
			ae.setAttribute(QStringLiteral("muted"), al.muted ? 1 : 0);
			ae.setAttribute(QStringLiteral("reversed"), al.reversed ? 1 : 0);
			ae.setAttribute(QStringLiteral("speed"), al.speedRatio);
			ae.setAttribute(QStringLiteral("phaseoffset"), al.phaseOffsetBeats);
			le.appendChild(ae);
		}

		for (const auto& ml : s->midiLayers)
		{
			QDomElement me = doc.createElement(QStringLiteral("midilayer"));
			me.setAttribute(QStringLiteral("id"), static_cast<qulonglong>(ml.id));
			me.setAttribute(QStringLiteral("name"), ml.name);
			me.setAttribute(QStringLiteral("muted"), ml.muted ? 1 : 0);
			me.setAttribute(QStringLiteral("phaseoffset"), ml.phaseOffsetBeats);
			for (const auto& n : ml.notes)
			{
				QDomElement ne = doc.createElement(QStringLiteral("note"));
				ne.setAttribute(QStringLiteral("beat"), n.startBeat);
				ne.setAttribute(QStringLiteral("len"), n.lengthBeats);
				ne.setAttribute(QStringLiteral("key"), n.key);
				ne.setAttribute(QStringLiteral("vel"), n.velocity);
				me.appendChild(ne);
			}
			le.appendChild(me);
		}

		for (const auto& pl : s->patternLayers)
		{
			QDomElement pe = doc.createElement(QStringLiteral("patternlayer"));
			pe.setAttribute(QStringLiteral("id"), static_cast<qulonglong>(pl.id));
			pe.setAttribute(QStringLiteral("name"), pl.name);
			pe.setAttribute(QStringLiteral("patternname"),
				pl.patternTrack ? pl.patternTrack->name() : pl.patternName);
			pe.setAttribute(QStringLiteral("patternindex"),
				pl.patternTrack ? pl.patternTrack->patternIndex() : pl.patternIndex);
			pe.setAttribute(QStringLiteral("muted"), pl.muted ? 1 : 0);
			pe.setAttribute(QStringLiteral("phaseoffset"), pl.phaseOffsetBeats);
			le.appendChild(pe);
		}

		root.appendChild(le);
	}

	// Phase 2: Save Latched Performance States
	if (!m_states.empty())
	{
		QDomElement statesEl = doc.createElement(QStringLiteral("states"));
		for (const auto& st : m_states)
		{
			QDomElement se = doc.createElement(QStringLiteral("state"));
			se.setAttribute(QStringLiteral("id"), static_cast<qulonglong>(st.id));
			se.setAttribute(QStringLiteral("name"), st.name);
			for (const auto& entry : st.loops)
			{
				QDomElement ee = doc.createElement(QStringLiteral("entry"));
				ee.setAttribute(QStringLiteral("loopid"), static_cast<qulonglong>(entry.loopId));
				ee.setAttribute(QStringLiteral("active"), entry.active ? 1 : 0);
				ee.setAttribute(QStringLiteral("stopped"), entry.stopped ? 1 : 0);
				ee.setAttribute(QStringLiteral("speed"), entry.speedRatio);
				ee.setAttribute(QStringLiteral("reversed"), entry.reversed ? 1 : 0);
				ee.setAttribute(QStringLiteral("gate"), entry.gateEnabled ? 1 : 0);
				for (const auto& ls : entry.layers)
				{
					QDomElement lse = doc.createElement(QStringLiteral("layer"));
					lse.setAttribute(QStringLiteral("layerid"), static_cast<qulonglong>(ls.layerId));
					lse.setAttribute(QStringLiteral("muted"), ls.muted ? 1 : 0);
					lse.setAttribute(QStringLiteral("gain"), ls.gain);
					ee.appendChild(lse);
				}
				se.appendChild(ee);
			}
			statesEl.appendChild(se);
		}
		root.appendChild(statesEl);
	}

	// Phase 2: Save MIDI / Footswitch Bindings
	if (!m_midiBindings.empty())
	{
		QDomElement bindEl = doc.createElement(QStringLiteral("bindings"));
		for (const auto& b : m_midiBindings)
		{
			QDomElement be = doc.createElement(QStringLiteral("binding"));
			be.setAttribute(QStringLiteral("channel"), b.channel);
			be.setAttribute(QStringLiteral("isnote"), b.isNote ? 1 : 0);
			be.setAttribute(QStringLiteral("number"), b.number);
			be.setAttribute(QStringLiteral("target"), static_cast<int>(b.target));
			be.setAttribute(QStringLiteral("targetid"), static_cast<qulonglong>(b.targetId));
			bindEl.appendChild(be);
		}
		root.appendChild(bindEl);
	}

	parent.appendChild(root);
}

void LoopDeckEngine::loadSettings(const QDomElement& elem)
{
	clearDeckStateOnly();
	if (elem.isNull())
	{
		emit flowPreviewChanged(false);
		emit metronomeChanged(false);
		emit statesChanged();
		emit midiBindingsChanged();
		emit deckChanged();
		return;
	}

	m_quantizeMode.store(elem.attribute(QStringLiteral("quantize"), QStringLiteral("2")).toInt(), std::memory_order_relaxed);
	m_captureMode.store(
		std::clamp(elem.attribute(QStringLiteral("capturemode"), QStringLiteral("2")).toInt(), 0, 2),
		std::memory_order_relaxed);
	m_clockMode.store(elem.attribute(QStringLiteral("clockmode"), QStringLiteral("0")).toInt(), std::memory_order_relaxed);
	m_metronomeEnabled.store(elem.attribute(QStringLiteral("metronome"), QStringLiteral("0")).toInt() != 0, std::memory_order_relaxed);
	m_metronomeGain.store(
		std::clamp(static_cast<float>(elem.attribute(QStringLiteral("metronome_gain"), QStringLiteral("0.65")).toDouble()), 0.0f, 1.5f),
		std::memory_order_relaxed);
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		refreshActiveFlagLocked();
	}

	const QDir workDir(ConfigManager::inst()->workingDir());
	std::unordered_map<uint32_t, uint32_t> loopIdMap;
	std::unordered_map<uint32_t, uint32_t> layerIdMap;
	std::unordered_map<uint32_t, uint32_t> stateIdMap;

	for (QDomElement le = elem.firstChildElement(QStringLiteral("loop")); !le.isNull();
		le = le.nextSiblingElement(QStringLiteral("loop")))
	{
		const uint32_t oldLoopId = static_cast<uint32_t>(le.attribute(QStringLiteral("id"), QStringLiteral("0")).toULongLong());
		const auto kind = static_cast<LoopKind>(le.attribute(QStringLiteral("kind"), QStringLiteral("0")).toInt());
		const QString name = le.attribute(QStringLiteral("name"));
		const double lenBeats = le.attribute(QStringLiteral("lengthbeats"), QStringLiteral("4")).toDouble();
		const int mixerCh = le.attribute(QStringLiteral("mixerch"), QStringLiteral("0")).toInt();
		const QString instName = le.attribute(QStringLiteral("insttrack"));

		const uint32_t lid = addLoop(kind, name, lenBeats, mixerCh, findInstrumentTrackByName(instName));
		if (lid == 0) { continue; }
		if (oldLoopId != 0) { loopIdMap[oldLoopId] = lid; }

		LoopSlotConfig cfg;
		if (getLoopConfig(lid, cfg))
		{
			cfg.instrumentTrackName = instName;
			cfg.autoLength = le.attribute(QStringLiteral("autolength"), QStringLiteral("1")).toInt() != 0;
			cfg.phaseOffsetBeats = le.attribute(QStringLiteral("phaseoffset"), QStringLiteral("0")).toDouble();
			cfg.stepsPerCycle = le.attribute(QStringLiteral("steps"), QStringLiteral("16")).toInt();
			cfg.gain = le.attribute(QStringLiteral("gain"), QStringLiteral("1")).toFloat();
			cfg.reversed = le.attribute(QStringLiteral("reversed"), QStringLiteral("0")).toInt() != 0;
			cfg.speedRatio = le.attribute(QStringLiteral("speed"), QStringLiteral("1")).toFloat();
			cfg.gateEnabled = le.attribute(QStringLiteral("gate"), QStringLiteral("0")).toInt() != 0;
			cfg.gateSteps = le.attribute(QStringLiteral("gatesteps"), QStringLiteral("8")).toInt();
			cfg.gatePulses = le.attribute(QStringLiteral("gatepulses"), QStringLiteral("5")).toInt();
			cfg.gateRotation = le.attribute(QStringLiteral("gaterot"), QStringLiteral("0")).toInt();
			cfg.gateDepth = le.attribute(QStringLiteral("gatedepth"), QStringLiteral("0.85")).toFloat();
			updateLoopConfig(lid, cfg);
		}

		for (QDomElement ae = le.firstChildElement(QStringLiteral("audiolayer")); !ae.isNull();
			ae = ae.nextSiblingElement(QStringLiteral("audiolayer")))
		{
			const uint32_t oldLayerId = static_cast<uint32_t>(ae.attribute(QStringLiteral("id"), QStringLiteral("0")).toULongLong());
			QString wavPath = ae.attribute(QStringLiteral("wav"));
			if (!wavPath.isEmpty())
			{
				if (wavPath.startsWith(PathUtil::basePrefix(PathUtil::Base::LocalDir))
					|| PathUtil::baseLookup(wavPath) != PathUtil::Base::Absolute)
				{
					wavPath = PathUtil::toAbsolute(wavPath);
				}
				else if (QFileInfo(wavPath).isRelative())
				{
					wavPath = workDir.absoluteFilePath(wavPath);
				}
			}
			std::vector<SampleFrame> samples;
			sample_rate_t sr = 48000;
			if (loadAudioLayerWav(wavPath, samples, sr))
			{
				const uint32_t layerId = addAudioLayerDirect(lid, std::move(samples), sr, ae.attribute(QStringLiteral("name")), false);
				if (layerId != 0)
				{
					if (oldLayerId != 0) { layerIdMap[oldLayerId] = layerId; }
					{
						std::lock_guard<std::mutex> lock(m_mutex);
						if (LoopSlot* s = findSlotLocked(lid))
						{
							for (auto& al : s->audioLayers)
							{
								if (al.id == layerId) { al.wavPath = wavPath; break; }
							}
						}
					}
					setLayerGain(lid, layerId, ae.attribute(QStringLiteral("gain"), QStringLiteral("1")).toFloat());
					setLayerMuted(lid, layerId, ae.attribute(QStringLiteral("muted"), QStringLiteral("0")).toInt() != 0);
					setLayerReversed(lid, layerId, ae.attribute(QStringLiteral("reversed"), QStringLiteral("0")).toInt() != 0);
					setLayerSpeed(lid, layerId, ae.attribute(QStringLiteral("speed"), QStringLiteral("1")).toFloat());
					setLayerPhaseOffset(lid, layerId, ae.attribute(QStringLiteral("phaseoffset"), QStringLiteral("0")).toDouble());
				}
			}
		}

		for (QDomElement me = le.firstChildElement(QStringLiteral("midilayer")); !me.isNull();
			me = me.nextSiblingElement(QStringLiteral("midilayer")))
		{
			const uint32_t oldLayerId = static_cast<uint32_t>(me.attribute(QStringLiteral("id"), QStringLiteral("0")).toULongLong());
			std::vector<MidiLoopNote> notes;
			for (QDomElement ne = me.firstChildElement(QStringLiteral("note")); !ne.isNull();
				ne = ne.nextSiblingElement(QStringLiteral("note")))
			{
				MidiLoopNote n;
				n.startBeat = ne.attribute(QStringLiteral("beat"), QStringLiteral("0")).toDouble();
				n.lengthBeats = ne.attribute(QStringLiteral("len"), QStringLiteral("0.25")).toDouble();
				n.key = ne.attribute(QStringLiteral("key"), QStringLiteral("60")).toInt();
				n.velocity = ne.attribute(QStringLiteral("vel"), QStringLiteral("100")).toInt();
				notes.push_back(n);
			}
			const uint32_t layerId = addMidiLayerDirect(lid, std::move(notes), me.attribute(QStringLiteral("name")));
			if (layerId != 0)
			{
				if (oldLayerId != 0) { layerIdMap[oldLayerId] = layerId; }
				if (me.attribute(QStringLiteral("muted"), QStringLiteral("0")).toInt() != 0)
				{
					setLayerMuted(lid, layerId, true);
				}
				setLayerPhaseOffset(lid, layerId, me.attribute(QStringLiteral("phaseoffset"), QStringLiteral("0")).toDouble());
			}
		}

		for (QDomElement pe = le.firstChildElement(QStringLiteral("patternlayer")); !pe.isNull();
			pe = pe.nextSiblingElement(QStringLiteral("patternlayer")))
		{
			const uint32_t oldLayerId = static_cast<uint32_t>(pe.attribute(QStringLiteral("id"), QStringLiteral("0")).toULongLong());
			const QString pName = pe.attribute(QStringLiteral("patternname"));
			const int pIdx = pe.attribute(QStringLiteral("patternindex"), QStringLiteral("0")).toInt();
			PatternTrack* foundPt = nullptr;
			for (PatternTrack* pt : availablePatternTracks())
			{
				if (pt && !pName.isEmpty() && pt->name() == pName)
				{
					foundPt = pt;
					break;
				}
			}
			if (!foundPt)
			{
				foundPt = PatternTrack::findPatternTrack(pIdx);
			}

			uint32_t layerId = 0;
			{
				std::lock_guard<std::mutex> lock(m_mutex);
				if (LoopSlot* s = findSlotLocked(lid); s && s->cfg.kind == LoopKind::Pattern)
				{
					layerId = m_nextLayerId++;
					PatternLoopLayer pl;
					pl.id = layerId;
					pl.name = pe.attribute(QStringLiteral("name"), pName);
					pl.patternName = pName;
					pl.patternIndex = pIdx;
					pl.patternTrack = foundPt;
					pl.muted = pe.attribute(QStringLiteral("muted"), QStringLiteral("0")).toInt() != 0;
					pl.phaseOffsetBeats = pe.attribute(QStringLiteral("phaseoffset"), QStringLiteral("0")).toDouble();
					s->patternLayers.push_back(std::move(pl));
					s->telLayerCount.store(static_cast<int>(s->patternLayers.size()), std::memory_order_relaxed);
				}
			}
			if (layerId != 0 && oldLayerId != 0)
			{
				layerIdMap[oldLayerId] = layerId;
			}
		}

		// Start restored loops cleanly stopped (ready to launch)
		stopLoop(lid);
	}

	// Phase 2: Restore Latched States (preserving saved state IDs so loaded Virtual Tracks & clips bind 1:1)
	if (QDomElement statesEl = elem.firstChildElement(QStringLiteral("states")); !statesEl.isNull())
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		for (QDomElement se = statesEl.firstChildElement(QStringLiteral("state")); !se.isNull();
			se = se.nextSiblingElement(QStringLiteral("state")))
		{
			const uint32_t oldStId = static_cast<uint32_t>(se.attribute(QStringLiteral("id"), QStringLiteral("0")).toULongLong());
			LoopDeckState st;
			if (oldStId != 0 && findStateLocked(oldStId) == nullptr)
			{
				st.id = oldStId;
				m_nextStateId = std::max(m_nextStateId, oldStId + 1u);
			}
			else
			{
				st.id = m_nextStateId++;
			}
			st.name = se.attribute(QStringLiteral("name"), QStringLiteral("State %1").arg(st.id));
			if (oldStId != 0) { stateIdMap[oldStId] = st.id; }
			for (QDomElement ee = se.firstChildElement(QStringLiteral("entry")); !ee.isNull();
				ee = ee.nextSiblingElement(QStringLiteral("entry")))
			{
				const uint32_t oldLid = static_cast<uint32_t>(ee.attribute(QStringLiteral("loopid"), QStringLiteral("0")).toULongLong());
				auto lIt = loopIdMap.find(oldLid);
				if (lIt == loopIdMap.end()) { continue; }
				LoopEntrySnapshot entry;
				entry.loopId = lIt->second;
				entry.active = ee.attribute(QStringLiteral("active"), QStringLiteral("1")).toInt() != 0;
				entry.stopped = ee.attribute(QStringLiteral("stopped"), QStringLiteral("0")).toInt() != 0;
				entry.speedRatio = ee.attribute(QStringLiteral("speed"), QStringLiteral("1")).toFloat();
				entry.reversed = ee.attribute(QStringLiteral("reversed"), QStringLiteral("0")).toInt() != 0;
				entry.gateEnabled = ee.attribute(QStringLiteral("gate"), QStringLiteral("0")).toInt() != 0;
				for (QDomElement lse = ee.firstChildElement(QStringLiteral("layer")); !lse.isNull();
					lse = lse.nextSiblingElement(QStringLiteral("layer")))
				{
					const uint32_t oldLay = static_cast<uint32_t>(lse.attribute(QStringLiteral("layerid"), QStringLiteral("0")).toULongLong());
					auto layIt = layerIdMap.find(oldLay);
					if (layIt == layerIdMap.end()) { continue; }
					LoopLayerSnapshot ls;
					ls.layerId = layIt->second;
					ls.muted = lse.attribute(QStringLiteral("muted"), QStringLiteral("0")).toInt() != 0;
					ls.gain = lse.attribute(QStringLiteral("gain"), QStringLiteral("1")).toFloat();
					entry.layers.push_back(ls);
				}
				st.loops.push_back(std::move(entry));
			}
			// Backwards-compat: older projects saved while transport was paused stored stopped=1, active=0
			// on every populated loop. Normalize those entries to active=1, stopped=0 so recalling them plays cleanly.
			bool anyPopulated = false;
			bool allPopulatedStopped = true;
			for (const auto& e : st.loops)
			{
				if (!e.layers.empty())
				{
					anyPopulated = true;
					if (!e.stopped || e.active)
					{
						allPopulatedStopped = false;
						break;
					}
				}
			}
			if (anyPopulated && allPopulatedStopped)
			{
				for (auto& e : st.loops)
				{
					if (!e.layers.empty())
					{
						e.active = true;
						e.stopped = false;
					}
				}
			}
			m_states.push_back(std::move(st));
		}
		m_loadedStateIdMap = stateIdMap;
	}

	// Phase 2: Restore MIDI / Footswitch Bindings
	if (QDomElement bindEl = elem.firstChildElement(QStringLiteral("bindings")); !bindEl.isNull())
	{
		for (QDomElement be = bindEl.firstChildElement(QStringLiteral("binding")); !be.isNull();
			be = be.nextSiblingElement(QStringLiteral("binding")))
		{
			LoopMidiBinding b;
			b.channel = be.attribute(QStringLiteral("channel"), QStringLiteral("-1")).toInt();
			b.isNote = be.attribute(QStringLiteral("isnote"), QStringLiteral("0")).toInt() != 0;
			b.number = be.attribute(QStringLiteral("number"), QStringLiteral("64")).toInt();
			b.target = static_cast<LoopBindingTarget>(be.attribute(QStringLiteral("target"), QStringLiteral("0")).toInt());
			const uint32_t rawTargetId = static_cast<uint32_t>(be.attribute(QStringLiteral("targetid"), QStringLiteral("0")).toULongLong());
			if (b.target == LoopBindingTarget::RecallState)
			{
				auto sIt = stateIdMap.find(rawTargetId);
				b.targetId = (sIt != stateIdMap.end()) ? sIt->second : rawTargetId;
			}
			else if (b.target == LoopBindingTarget::LoopPrimaryPedal
				|| b.target == LoopBindingTarget::LoopMute
				|| b.target == LoopBindingTarget::LoopCommitRetro)
			{
				auto lIt = loopIdMap.find(rawTargetId);
				b.targetId = (lIt != loopIdMap.end()) ? lIt->second : rawTargetId;
			}
			else
			{
				b.targetId = 0;
			}
			addMidiBinding(b);
		}
	}

	resolveInstrumentTargets();
	emit statesChanged();
	emit midiBindingsChanged();
	emit deckChanged();
}

void LoopDeckEngine::resolveInstrumentTargets()
{
	std::vector<InstrumentTrack*> resolved;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		for (auto& s : m_slots)
		{
			if (s && s->cfg.kind == LoopKind::Midi && !s->cfg.instrumentTrack && !s->cfg.instrumentTrackName.isEmpty())
			{
				InstrumentTrack* tr = findInstrumentTrackByName(s->cfg.instrumentTrackName);
				s->cfg.instrumentTrack = tr;
				if (tr) { resolved.push_back(tr); }
			}
			else if (s && s->cfg.kind == LoopKind::Pattern)
			{
				const auto allPats = availablePatternTracks();
				for (auto& pl : s->patternLayers)
				{
					if (!pl.patternTrack)
					{
						for (PatternTrack* pt : allPats)
						{
							if (pt && !pl.patternName.isEmpty() && pt->name() == pl.patternName)
							{
								pl.patternTrack = pt;
								break;
							}
						}
						if (!pl.patternTrack)
						{
							pl.patternTrack = PatternTrack::findPatternTrack(pl.patternIndex);
						}
					}
				}
			}
		}
	}
	for (InstrumentTrack* tr : resolved)
	{
		watchInstrumentTrack(tr);
	}
}


} // namespace lmms
