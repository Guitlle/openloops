/*
 * TrackFreezer.cpp - Non-destructive Track Freeze / Bounce-in-Place engine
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

#include "TrackFreezer.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <utility>
#include <vector>

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>

#include "AsyncAudioJob.h"
#include "AudioDevice.h"
#include "AudioEngine.h"
#include "Clip.h"
#include "ConfigManager.h"
#include "Engine.h"
#include "InstrumentTrack.h"
#include "PathUtil.h"
#include "SampleClip.h"
#include "SampleFrame.h"
#include "SampleTrack.h"
#include "Song.h"
#include "TimePos.h"
#include "Track.h"

namespace lmms
{

namespace
{

QString sanitizeFileStem(const QString& name)
{
	QString clean = name;
	clean.replace(QRegularExpression(QStringLiteral("[^A-Za-z0-9_\\-]+")), QStringLiteral("_"));
	clean = clean.trimmed();
	while (clean.startsWith('_')) { clean.remove(0, 1); }
	while (clean.endsWith('_')) { clean.chop(1); }
	if (clean.isEmpty()) { clean = QStringLiteral("track"); }
	return clean.left(48);
}

struct SavedTrackState
{
	Track* track = nullptr;
	bool muted = false;
	bool solo = false;
};

} // namespace

QString TrackFreezer::frozenTrackNameFor(const InstrumentTrack* track)
{
	if (!track) { return {}; }
	return track->name() + QStringLiteral(" [Frozen]");
}

SampleTrack* TrackFreezer::findFrozenTrack(const InstrumentTrack* track)
{
	if (!track || !track->trackContainer()) { return nullptr; }
	const QString expected = frozenTrackNameFor(track);
	for (Track* t : track->trackContainer()->tracks())
	{
		if (t && t->type() == Track::Type::Sample && t->name() == expected)
		{
			return dynamic_cast<SampleTrack*>(t);
		}
	}
	return nullptr;
}

bool TrackFreezer::isFrozen(const InstrumentTrack* track)
{
	return findFrozenTrack(track) != nullptr;
}

TrackFreezer::FreezeResult TrackFreezer::freezeTrack(InstrumentTrack* track)
{
	return freezeTrack(track, FreezeOptions{});
}

TrackFreezer::FreezeResult TrackFreezer::freezeTrack(InstrumentTrack* track, const FreezeOptions& opts)
{
	FreezeResult result;
	if (!track)
	{
		result.error = QStringLiteral("Null instrument track");
		return result;
	}

	Song* song = Engine::getSong();
	AudioEngine* ae = Engine::audioEngine();
	if (!song || !ae)
	{
		result.error = QStringLiteral("Audio engine or song is not initialized");
		return result;
	}
	if (track->trackContainer() != song)
	{
		result.error = QStringLiteral("Track freeze is only supported for Song-level instrument tracks");
		return result;
	}

	// Determine output directory and unique WAV path (unique name avoids stale SampleCache hits).
	QString outDir = opts.outputDir;
	if (outDir.isEmpty())
	{
		outDir = ConfigManager::inst()->workingDir() + QStringLiteral("/frozen");
	}
	if (!QDir().mkpath(outDir))
	{
		result.error = QStringLiteral("Failed to create freeze directory: %1").arg(outDir);
		return result;
	}

	const qint64 stamp = QDateTime::currentMSecsSinceEpoch();
	const QString wavPath = QDir(outDir).filePath(
		QStringLiteral("%1_%2.wav").arg(sanitizeFileStem(track->name())).arg(stamp));

	// Compute render length in frames from track clips (or explicit bars) + tail.
	tick_t endTick = 0;
	if (opts.bars > 0)
	{
		endTick = static_cast<tick_t>(opts.bars) * DefaultTicksPerBar;
	}
	else
	{
		for (const Clip* clip : track->getClips())
		{
			if (clip)
			{
				endTick = std::max<tick_t>(endTick, clip->endPosition().getTicks());
			}
		}
		if (endTick <= 0)
		{
			endTick = DefaultTicksPerBar;
		}
	}

	const sample_rate_t sr = ae->outputSampleRate();
	const double framesPerTick = static_cast<double>(Engine::framesPerTick(sr));
	const float clampedTail = std::clamp(opts.tailSeconds, 0.0f, 30.0f);
	const f_cnt_t contentFrames = static_cast<f_cnt_t>(std::ceil(static_cast<double>(endTick) * framesPerTick));
	const f_cnt_t tailFrames = static_cast<f_cnt_t>(std::ceil(static_cast<double>(clampedTail) * static_cast<double>(sr)));
	const f_cnt_t totalFrames = std::max<f_cnt_t>(ae->framesPerPeriod(), contentFrames + tailFrames);

	// Save track mute/solo states and mixer routing before offline bounce.
	std::vector<SavedTrackState> savedStates;
	savedStates.reserve(song->tracks().size());
	for (Track* t : song->tracks())
	{
		if (t)
		{
			savedStates.push_back({t, t->isMuted(), t->isSolo()});
		}
	}
	const int origMixerChannel = track->mixerChannelModel()->value();

	std::vector<SampleFrame> captured;
	captured.reserve(static_cast<size_t>(totalFrames));
	float peakAmp = 0.0f;

	// Stop live audio device thread so we have exclusive deterministic control of renderNextPeriod().
	AudioDevice* dev = ae->audioDev();
	if (dev) { dev->stopProcessing(); }
	song->stop();

	// Solo only the target track for offline capture (clear solo flags first to avoid cross-track side effects).
	for (const auto& st : savedStates)
	{
		st.track->setSolo(false);
	}
	for (const auto& st : savedStates)
	{
		st.track->setMuted(st.track != track);
	}

	if (!opts.includeMixerFx && origMixerChannel != 0)
	{
		track->mixerChannelModel()->setValue(0);
	}

	// Flush any pending clear signal or residual audio state before starting export.
	ae->clear();
	ae->renderNextPeriod();

	song->startExport();
	// Skip the initial empty double-buffered period (matches ProjectRenderer::run()).
	ae->renderNextPeriod();

	while (captured.size() < static_cast<size_t>(totalFrames))
	{
		const auto period = ae->renderNextPeriod();
		if (period.empty()) { break; }
		const size_t remaining = static_cast<size_t>(totalFrames) - captured.size();
		const size_t toCopy = std::min(remaining, period.size());
		for (size_t i = 0; i < toCopy; ++i)
		{
			const SampleFrame& f = period[i];
			captured.push_back(f);
			peakAmp = std::max(peakAmp, std::max(std::abs(f[0]), std::abs(f[1])));
		}
	}

	song->stopExport();
	ae->clear();
	ae->renderNextPeriod();

	// Restore mixer routing and all track mute/solo states before restarting live audio.
	if (!opts.includeMixerFx && origMixerChannel != 0)
	{
		track->mixerChannelModel()->setValue(origMixerChannel);
	}
	for (const auto& st : savedStates)
	{
		st.track->setSolo(false);
	}
	for (const auto& st : savedStates)
	{
		st.track->setMuted(st.muted);
	}
	for (const auto& st : savedStates)
	{
		if (st.solo) { st.track->setSolo(true); }
	}

	if (dev) { dev->startProcessing(); }
	ae->reclaimRetiredPlayHandles();

	if (captured.empty())
	{
		result.error = QStringLiteral("Offline render produced zero frames");
		return result;
	}

	const int renderedCount = static_cast<int>(captured.size());

	// Offload WAV serialization through AsyncJobManager / OfflineDspBounceJob.
	auto bounceJob = std::make_shared<OfflineDspBounceJob>(
		QStringLiteral("Freeze: %1").arg(track->name()),
		std::move(captured),
		sr,
		nullptr,
		wavPath);
	const uint64_t jobId = AsyncJobManager::instance()->submit(bounceJob);
	const bool finished = AsyncJobManager::instance()->waitForJob(jobId, 30000);
	if (!finished || bounceJob->status() != AsyncAudioJob::Status::Completed)
	{
		result.error = bounceJob->errorMessage().isEmpty()
			? QStringLiteral("Failed to write frozen WAV file")
			: bounceJob->errorMessage();
		return result;
	}

	// Create or update companion SampleTrack holding the frozen WAV clip.
	SampleTrack* frozenTrack = findFrozenTrack(track);
	if (frozenTrack)
	{
		frozenTrack->lock();
		frozenTrack->deleteClips();
		frozenTrack->unlock();
	}
	else
	{
		frozenTrack = dynamic_cast<SampleTrack*>(Track::create(Track::Type::Sample, song));
		if (!frozenTrack)
		{
			result.error = QStringLiteral("Failed to create companion SampleTrack");
			return result;
		}
		frozenTrack->setName(frozenTrackNameFor(track));
		if (track->color())
		{
			frozenTrack->setColor(track->color());
		}
	}

	const int targetChannel = opts.includeMixerFx ? 0 : origMixerChannel;
	frozenTrack->mixerChannelModel()->setValue(targetChannel);
	frozenTrack->setMuted(false);

	auto* sampleClip = dynamic_cast<SampleClip*>(frozenTrack->createClip(TimePos(0)));
	if (!sampleClip)
	{
		result.error = QStringLiteral("Failed to create SampleClip on frozen track");
		return result;
	}
	sampleClip->setSampleFile(wavPath);

	// Mute source InstrumentTrack so CPU is freed non-destructively.
	track->setMuted(true);
	song->setModified();

	result.ok = true;
	result.wavPath = wavPath;
	result.frozenTrackName = frozenTrack->name();
	result.renderedFrames = renderedCount;
	result.sampleRate = sr;
	result.peakAmplitude = peakAmp;
	result.mixerChannel = targetChannel;
	return result;
}

bool TrackFreezer::unfreezeTrack(InstrumentTrack* track, bool removeAudioFile)
{
	if (!track) { return false; }

	SampleTrack* frozenTrack = findFrozenTrack(track);
	if (!frozenTrack) { return false; }

	QStringList filesToRemove;
	if (removeAudioFile)
	{
		for (Clip* clip : frozenTrack->getClips())
		{
			if (auto* sc = dynamic_cast<SampleClip*>(clip))
			{
				if (!sc->sampleFile().isEmpty())
				{
					filesToRemove.push_back(PathUtil::toAbsolute(sc->sampleFile()));
				}
			}
		}
	}

	AudioEngine* ae = Engine::audioEngine();
	if (ae) { ae->requestChangeInModel(); }
	delete frozenTrack;
	if (ae) { ae->doneChangeInModel(); }

	track->setMuted(false);
	if (Song* song = Engine::getSong())
	{
		song->setModified();
	}

	for (const QString& path : filesToRemove)
	{
		if (QFileInfo::exists(path))
		{
			QFile::remove(path);
		}
	}

	return true;
}

TrackFreezer::FreezeResult TrackFreezer::consolidateRange(const ConsolidateOptions& opts)
{
	FreezeResult result;
	Song* song = Engine::getSong();
	AudioEngine* ae = Engine::audioEngine();
	if (!song || !ae)
	{
		result.error = QStringLiteral("Audio engine or song is not initialized");
		return result;
	}

	QString outDir = opts.outputDir;
	if (outDir.isEmpty())
	{
		outDir = ConfigManager::inst()->workingDir() + QStringLiteral("/consolidated");
	}
	if (!QDir().mkpath(outDir))
	{
		result.error = QStringLiteral("Failed to create consolidate directory: %1").arg(outDir);
		return result;
	}

	const int startBar = std::max(0, opts.startBar);
	int lengthBars = opts.bars;
	if (lengthBars <= 0)
	{
		tick_t maxTick = 0;
		for (const Track* t : song->tracks())
		{
			if (!t || t->isMuted()) { continue; }
			for (const Clip* c : t->getClips())
			{
				if (c) { maxTick = std::max<tick_t>(maxTick, c->endPosition().getTicks()); }
			}
		}
		const int endBar = std::max(startBar + 1, static_cast<int>((maxTick + DefaultTicksPerBar - 1) / DefaultTicksPerBar));
		lengthBars = std::max(1, endBar - startBar);
	}

	const sample_rate_t sr = ae->outputSampleRate();
	const double framesPerTick = static_cast<double>(Engine::framesPerTick(sr));
	const tick_t startTick = static_cast<tick_t>(startBar) * DefaultTicksPerBar;
	const tick_t endTick = static_cast<tick_t>(startBar + lengthBars) * DefaultTicksPerBar;
	const float clampedTail = std::clamp(opts.tailSeconds, 0.0f, 30.0f);

	const f_cnt_t skipFrames = static_cast<f_cnt_t>(std::llround(static_cast<double>(startTick) * framesPerTick));
	const f_cnt_t rangeFrames = static_cast<f_cnt_t>(std::ceil(static_cast<double>(endTick - startTick) * framesPerTick));
	const f_cnt_t tailFrames = static_cast<f_cnt_t>(std::ceil(static_cast<double>(clampedTail) * static_cast<double>(sr)));
	const f_cnt_t keepFrames = std::max<f_cnt_t>(ae->framesPerPeriod(), rangeFrames + tailFrames);
	const f_cnt_t totalRenderFrames = skipFrames + keepFrames;

	const QString trackLabel = opts.trackName.trimmed().isEmpty() ? QStringLiteral("Consolidated") : opts.trackName.trimmed();
	const qint64 stamp = QDateTime::currentMSecsSinceEpoch();
	const QString wavPath = QDir(outDir).filePath(
		QStringLiteral("%1_%2.wav").arg(sanitizeFileStem(trackLabel)).arg(stamp));

	std::vector<Track*> existingTracks;
	for (Track* t : song->tracks())
	{
		if (t) { existingTracks.push_back(t); }
	}

	std::vector<SampleFrame> captured;
	captured.reserve(static_cast<size_t>(keepFrames));
	float peakAmp = 0.0f;

	AudioDevice* dev = ae->audioDev();
	if (dev) { dev->stopProcessing(); }
	song->stop();

	ae->clear();
	ae->renderNextPeriod();

	song->startExport();
	ae->renderNextPeriod(); // Skip initial empty double-buffered period

	f_cnt_t renderedSoFar = 0;
	while (renderedSoFar < totalRenderFrames)
	{
		const auto period = ae->renderNextPeriod();
		if (period.empty()) { break; }
		for (size_t i = 0; i < period.size() && renderedSoFar < totalRenderFrames; ++i, ++renderedSoFar)
		{
			if (renderedSoFar >= skipFrames)
			{
				const SampleFrame& f = period[i];
				captured.push_back(f);
				peakAmp = std::max(peakAmp, std::max(std::abs(f[0]), std::abs(f[1])));
			}
		}
	}

	song->stopExport();
	ae->clear();
	ae->renderNextPeriod();

	if (dev) { dev->startProcessing(); }
	ae->reclaimRetiredPlayHandles();

	if (captured.empty())
	{
		result.error = QStringLiteral("Consolidation render produced zero frames");
		return result;
	}

	const int renderedCount = static_cast<int>(captured.size());
	auto bounceJob = std::make_shared<OfflineDspBounceJob>(
		QStringLiteral("Consolidate: %1").arg(trackLabel),
		std::move(captured),
		sr,
		nullptr,
		wavPath);
	const uint64_t jobId = AsyncJobManager::instance()->submit(bounceJob);
	const bool finished = AsyncJobManager::instance()->waitForJob(jobId, 30000);
	if (!finished || bounceJob->status() != AsyncAudioJob::Status::Completed)
	{
		result.error = bounceJob->errorMessage().isEmpty()
			? QStringLiteral("Failed to write consolidated WAV file")
			: bounceJob->errorMessage();
		return result;
	}

	auto* outTrack = dynamic_cast<SampleTrack*>(Track::create(Track::Type::Sample, song));
	if (!outTrack)
	{
		result.error = QStringLiteral("Failed to create consolidated SampleTrack");
		return result;
	}
	outTrack->setName(trackLabel);
	outTrack->mixerChannelModel()->setValue(0);
	outTrack->setMuted(false);

	auto* clip = dynamic_cast<SampleClip*>(outTrack->createClip(TimePos(startTick)));
	if (!clip)
	{
		result.error = QStringLiteral("Failed to create consolidated SampleClip");
		return result;
	}
	clip->setSampleFile(wavPath);

	if (opts.muteSourceTracks)
	{
		for (Track* t : existingTracks)
		{
			if (t && t != outTrack) { t->setMuted(true); }
		}
	}
	song->setModified();

	result.ok = true;
	result.wavPath = wavPath;
	result.frozenTrackName = outTrack->name();
	result.renderedFrames = renderedCount;
	result.sampleRate = sr;
	result.peakAmplitude = peakAmp;
	result.mixerChannel = 0;
	return result;
}

} // namespace lmms
