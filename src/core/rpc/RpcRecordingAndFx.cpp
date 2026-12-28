/*
 * RpcRecordingAndFx.cpp - JSON-RPC handlers for audio recording, takes, clip audio tools, FX chains & automation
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

QJsonObject OpenLoopsRpcServer::handleListAutomation(const QJsonObject& params)
{
	auto* song = Engine::getSong();
	if (!song) { return QJsonObject{ {"_error", QStringLiteral("Song not initialized")} }; }

	const QString trackFilter = params.value("track").toString().trimmed();
	const bool includeNodes = params.value("include_nodes").toBool(true);

	auto progressionName = [](AutomationClip::ProgressionType p) -> QString {
		switch (p)
		{
			case AutomationClip::ProgressionType::Discrete: return QStringLiteral("discrete");
			case AutomationClip::ProgressionType::CubicHermite: return QStringLiteral("cubic_hermite");
			case AutomationClip::ProgressionType::Linear:
			default: return QStringLiteral("linear");
		}
	};

	QJsonArray tracksArr;
	auto appendAutoTrack = [&](AutomationTrack* at, bool isGlobal) {
		if (!at) { return; }
		if (!trackFilter.isEmpty() && at->name().compare(trackFilter, Qt::CaseInsensitive) != 0)
		{
			return;
		}
		const auto& clips = at->getClips();
		if (isGlobal && clips.empty()) { return; }

		QJsonArray clipsArr;
		for (size_t i = 0; i < clips.size(); ++i)
		{
			auto* ac = dynamic_cast<AutomationClip*>(clips[i]);
			if (!ac) { continue; }

			QJsonObject co;
			co["clip_index"] = static_cast<int>(i);
			co["name"] = ac->name();
			co["start_tick"] = static_cast<int>(ac->startPosition().getTicks());
			co["start_bar"] = static_cast<double>(ac->startPosition().getTicks()) / static_cast<double>(DefaultTicksPerBar);
			co["length_tick"] = static_cast<int>(ac->length().getTicks());
			co["length_bars"] = static_cast<double>(ac->length().getTicks()) / static_cast<double>(DefaultTicksPerBar);
			co["muted"] = ac->isMuted();
			co["progression"] = progressionName(ac->progressionType());
			co["tension"] = static_cast<double>(ac->getTension());

			QJsonArray targetsArr;
			for (const auto& mPtr : ac->objects())
			{
				if (!mPtr) { continue; }
				QJsonObject to;
				to["name"] = mPtr->displayName();
				to["param_path"] = ParamPath::canonicalPath(mPtr.data());
				to["min"] = static_cast<double>(mPtr->minValue<float>());
				to["max"] = static_cast<double>(mPtr->maxValue<float>());
				to["value"] = static_cast<double>(mPtr->value<float>());
				targetsArr.append(to);
			}
			co["targets"] = targetsArr;

			const auto& tm = ac->getTimeMap();
			co["node_count"] = static_cast<int>(tm.size());
			if (includeNodes)
			{
				QJsonArray nodesArr;
				for (auto it = tm.constBegin(); it != tm.constEnd(); ++it)
				{
					QJsonObject no;
					no["tick"] = it.key();
					no["in_value"] = static_cast<double>(it.value().getInValue());
					no["out_value"] = static_cast<double>(it.value().getOutValue());
					nodesArr.append(no);
				}
				co["nodes"] = nodesArr;
			}
			clipsArr.append(co);
		}

		QJsonObject to;
		to["name"] = at->name();
		to["global"] = isGlobal;
		to["muted"] = at->isMuted();
		to["clips"] = clipsArr;
		tracksArr.append(to);
	};

	if (auto* globalAt = song->globalAutomationTrack())
	{
		appendAutoTrack(globalAt, true);
	}
	for (Track* t : song->tracks())
	{
		if (auto* at = dynamic_cast<AutomationTrack*>(t))
		{
			appendAutoTrack(at, false);
		}
	}

	QJsonObject res;
	res["automation_tracks"] = tracksArr;
	res["count"] = tracksArr.size();
	return res;
}

} // namespace lmms
