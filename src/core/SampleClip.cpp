/*
 * SampleClip.cpp
 *
 * Copyright (c) 2005-2014 Tobias Doerffel <tobydox/at/users.sourceforge.net>
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public
 * License along with this program (see COPYING); if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 *
 */
 
#include "SampleClip.h"

#include <algorithm>
#include <cmath>

#include <QDomElement>
#include <QFileInfo>

#include "PatternStore.h"
#include "PathUtil.h"
#include "SampleCache.h"
#include "SampleClipView.h"
#include "SampleTrack.h"
#include "Song.h"

namespace lmms
{

SampleClip::SampleClip(Track* _track, Sample sample, bool isPlaying):
	Clip(_track),
	m_sample(std::move(sample)),
	m_isPlaying(false),
	m_startFrameOffset(0)
{
	saveJournallingState( false );
	setSampleFile( "" );
	restoreJournallingState();

	// we need to receive bpm-change-events, because then we have to
	// change length of this Clip
	connect(Engine::getSong(), &Song::tempoChanged, this, &SampleClip::tempoChanged, Qt::DirectConnection);
	connect(Engine::getSong(), &Song::timeSignatureChanged, this, &SampleClip::updateLength);

	//playbutton clicked or space key / on Export Song set isPlaying to false
	connect( Engine::getSong(), SIGNAL(playbackStateChanged()),
			this, SLOT(playbackPositionChanged()), Qt::DirectConnection );
	//care about loops and jumps
	connect(Engine::getSong(), &Song::playbackPositionJumped,
			this, &SampleClip::playbackPositionChanged, Qt::DirectConnection);
	//care about mute Clips
	connect( this, SIGNAL(dataChanged()), this, SLOT(playbackPositionChanged()));
	//care about mute track
	connect( getTrack()->getMutedModel(), SIGNAL(dataChanged()),
			this, SLOT(playbackPositionChanged()), Qt::DirectConnection );
	//care about Clip position
	connect( this, SIGNAL(positionChanged()), this, SLOT(updateTrackClips()));

	updateTrackClips();
}

SampleClip::SampleClip(Track* track)
	: SampleClip(track, Sample(), false)
{
}

SampleClip::SampleClip(const SampleClip& orig) :
	Clip(orig),
	m_sample(orig.m_sample),
	m_sampleThumbnailCache(orig.m_sampleThumbnailCache),
	m_isPlaying(orig.m_isPlaying),
	m_startFrameOffset(orig.m_startFrameOffset),
	m_gainDb(orig.m_gainDb),
	m_pitchSemitones(orig.m_pitchSemitones),
	m_fadeInMs(orig.m_fadeInMs),
	m_fadeOutMs(orig.m_fadeOutMs),
	m_takeLane(orig.m_takeLane),
	m_fadeCurve(orig.m_fadeCurve),
	m_declickMode(orig.m_declickMode),
	m_invertPhase(orig.m_invertPhase),
	m_swapStereo(orig.m_swapStereo),
	m_monoSum(orig.m_monoSum),
	m_warpMode(orig.m_warpMode),
	m_lastActiveWarpMode(orig.m_lastActiveWarpMode),
	m_sourceBpm(orig.m_sourceBpm),
	m_sourceBpmSet(orig.m_sourceBpmSet),
	m_warpMarkers(orig.m_warpMarkers)
{
	saveJournallingState( false );
	setSampleFile( "" );
	restoreJournallingState();

	if (orig.m_nameSet) { setName(orig.getName()); }

	// we need to receive bpm-change-events, because then we have to
	// change length of this Clip
	connect(Engine::getSong(), &Song::tempoChanged, this, &SampleClip::tempoChanged, Qt::DirectConnection);
	connect( Engine::getSong(), SIGNAL(timeSignatureChanged(int,int)),
					this, SLOT(updateLength()));

	//playbutton clicked or space key / on Export Song set isPlaying to false
	connect( Engine::getSong(), SIGNAL(playbackStateChanged()),
			this, SLOT(playbackPositionChanged()), Qt::DirectConnection );
	//care about loops and jumps
	connect(Engine::getSong(), &Song::playbackPositionJumped,
			this, &SampleClip::playbackPositionChanged, Qt::DirectConnection);
	//care about mute Clips
	connect( this, SIGNAL(dataChanged()), this, SLOT(playbackPositionChanged()));
	//care about mute track
	connect( getTrack()->getMutedModel(), SIGNAL(dataChanged()),
			this, SLOT(playbackPositionChanged()), Qt::DirectConnection );
	//care about Clip position
	connect( this, SIGNAL(positionChanged()), this, SLOT(updateTrackClips()));

	applySampleProperties();
	updateTrackClips();
}




SampleClip::~SampleClip()
{
	auto sampletrack = dynamic_cast<SampleTrack*>(getTrack());
	if ( sampletrack )
	{
		sampletrack->updateClips();
	}
}




void SampleClip::changeLength( const TimePos & _length )
{
	Clip::changeLength(std::max(static_cast<int>(_length), 1));
	if (auto* sampletrack = dynamic_cast<SampleTrack*>(getTrack()))
	{
		sampletrack->updateAutoCrossfades();
	}
}



const QString& SampleClip::sampleFile() const
{
	return m_sample.sampleFile();
}

bool SampleClip::hasSampleFileLoaded(const QString & filename) const
{
	return m_sample.sampleFile() == filename;
}

void SampleClip::setSampleBuffer(std::shared_ptr<const SampleBuffer> sb)
{
	if (!sb) { return; }

	{
		const auto guard = Engine::audioEngine()->requestChangesGuard();
		const bool wasRev = m_sample.reversed();
		m_sample = Sample(std::move(sb));
		m_sample.setReversed(wasRev);
		applySampleProperties();
		m_sampleThumbnailCache = std::make_shared<const SampleThumbnailCache>(m_sample.buffer());
	}

	updateLength();
	emit sampleChanged();
	Engine::getSong()->setModified();
}

QString SampleClip::getName() const
{
	return m_name;
}

const QString& SampleClip::getNameRef() const
{
	return m_name;
}

void SampleClip::setSampleFile(const QString& sf)
{
	if (sf.isEmpty())
	{
		// If there is no sample, make the clip a bar long
		float nom = Engine::getSong()->getTimeSigModel().getNumerator();
		float den = Engine::getSong()->getTimeSigModel().getDenominator();
		changeLength(DefaultTicksPerBar * (nom / den));
	}
	else
	{
		const auto path = PathUtil::stringToPath(sf);

		// TODO: Return an error value back to the caller (via std::expected or our own polyfill)
		auto buffer = SampleCache::instance().fetchBuffer(path);
		if (!buffer) { return; }

		// TODO: Return an error value back to the caller (via std::expected or our own polyfill)
		auto thumbnailCache = SampleCache::instance().fetchThumbnailCache(path);
		if (!thumbnailCache) { return; }

		// Keep the trim of a manually resized clip
		if (getAutoResize()) { setStartTimeOffset(0); }

		{
			const auto guard = Engine::audioEngine()->requestChangesGuard();
			m_sample = Sample{std::move(buffer)};
			applySampleProperties();
			m_sampleThumbnailCache = std::move(thumbnailCache);
		}
		updateLength();

		fileChanged(m_sample.sampleFile());
	}

	emit sampleChanged();
	emit playbackPositionChanged();
}




void SampleClip::toggleRecord()
{
	m_recordModel.setValue( !m_recordModel.value() );
	emit dataChanged();
}




void SampleClip::playbackPositionChanged()
{
	Engine::audioEngine()->removePlayHandlesOfTypes( getTrack(), PlayHandle::Type::SamplePlayHandle );
	auto st = dynamic_cast<SampleTrack*>(getTrack());
	st->setPlayingClips( false );
}




void SampleClip::updateTrackClips()
{
	auto sampletrack = dynamic_cast<SampleTrack*>(getTrack());
	if( sampletrack)
	{
		sampletrack->updateClips();
	}
}




bool SampleClip::isPlaying() const
{
	return m_isPlaying;
}




void SampleClip::setIsPlaying(bool isPlaying)
{
	m_isPlaying = isPlaying;
}




void SampleClip::updateLength()
{
	// If the clip has already been manually resized, don't automatically resize it.
	if (getAutoResize())
	{
		if (getTrack()->trackContainer() == Engine::patternStore())
		{
			changeLength(TimePos::ticksPerBar() * Engine::patternStore()->lengthOfPattern(getTrack()->getClipNum(this)));
			return;
		}
		changeLength(sampleLength());
		setStartTimeOffset(0);
	}

	emit sampleChanged();
}


void SampleClip::tempoChanged()
{
	if (!isWarped())
	{
		Clip::setStartTimeOffset(std::round(1.0f * m_startFrameOffset / Engine::framesPerTick()));
	}
	applySampleProperties();
	updateLength();
	emit sampleChanged();
}

void SampleClip::setStartTimeOffset(const TimePos& startTimeOffset)
{
	m_startFrameOffset = startTimeOffset * Engine::framesPerTick();
	Clip::setStartTimeOffset(startTimeOffset);
}

double SampleClip::sourceFramesPerTick() const
{
	const double sr = m_sample.sampleRate() > 0 ? static_cast<double>(m_sample.sampleRate()) : 44100.0;
	if (isWarped() && m_sourceBpm > 1.0f)
	{
		// 4 beats = DefaultTicksPerBar (192 ticks -> 48 ticks per quarter-note beat)
		constexpr double ticksPerBeat = static_cast<double>(DefaultTicksPerBar) / 4.0;
		return (sr * 60.0) / (static_cast<double>(m_sourceBpm) * ticksPerBeat);
	}
	return Engine::framesPerTick(static_cast<sample_rate_t>(sr));
}

double SampleClip::sourceFrameForTick(double relTicks) const
{
	const sample_rate_t sr = m_sample.sampleRate() > 0 ? m_sample.sampleRate() : 44100;
	if (isWarped() && m_sourceBpm > 1.0f)
	{
		constexpr double ticksPerBeat = static_cast<double>(DefaultTicksPerBar) / 4.0;
		const double beat = relTicks / ticksPerBeat;
		return RealtimeStretcher::mapBeatToSourceFrame(
			beat, m_warpMarkers.data(), m_warpMarkers.size(),
			static_cast<double>(m_sourceBpm), sr);
	}
	return relTicks * Engine::framesPerTick(sr);
}

double SampleClip::tickForSourceFrame(double srcFrame) const
{
	const sample_rate_t sr = m_sample.sampleRate() > 0 ? m_sample.sampleRate() : 44100;
	if (isWarped() && m_sourceBpm > 1.0f)
	{
		constexpr double ticksPerBeat = static_cast<double>(DefaultTicksPerBar) / 4.0;
		const double beat = RealtimeStretcher::mapSourceFrameToBeat(
			srcFrame, m_warpMarkers.data(), m_warpMarkers.size(),
			static_cast<double>(m_sourceBpm), sr);
		return beat * ticksPerBeat;
	}
	const double fpt = Engine::framesPerTick(sr);
	return fpt > 0.0 ? (srcFrame / fpt) : 0.0;
}

TimePos SampleClip::sampleLength() const
{
	if (isWarped() && m_sourceBpm > 1.0f)
	{
		return static_cast<int>(std::lround(std::max(0.0, tickForSourceFrame(static_cast<double>(m_sample.sampleSize())))));
	}
	const double freqRatio = static_cast<double>(m_sample.frequency()) / static_cast<double>(DefaultBaseFreq);
	return static_cast<int>((static_cast<double>(m_sample.sampleSize()) * freqRatio)
		/ Engine::framesPerTick(m_sample.sampleRate()));
}




void SampleClip::setSampleStartFrame(f_cnt_t startFrame)
{
	m_sample.setStartFrame(startFrame);
}




void SampleClip::setSamplePlayLength(f_cnt_t length)
{
	m_sample.setEndFrame(length);
}

void SampleClip::applySampleProperties()
{
	m_sample.setAmplification(AudioTools::dbToLinear(m_gainDb));
	if (m_warpMode == WarpMode::Beats || m_warpMode == WarpMode::Tonal)
	{
		// RealtimeStretcher handles independent tempoRatio and pitchRatio
		m_sample.setFrequency(DefaultBaseFreq);
	}
	else if (m_warpMode == WarpMode::RePitch && m_sourceBpm > 1.0f)
	{
		const double projectBpm = Engine::getSong() ? static_cast<double>(Engine::getSong()->getTempo()) : 120.0;
		const double tempoStretch = static_cast<double>(m_sourceBpm) / std::max(1.0, projectBpm);
		const double pitchStretch = std::pow(2.0, -static_cast<double>(m_pitchSemitones) / 12.0);
		m_sample.setFrequency(static_cast<float>(DefaultBaseFreq * tempoStretch * pitchStretch));
	}
	else
	{
		// freqRatio = frequency / DefaultBaseFreq = 2^(-pitchSemitones / 12)
		const float freq = static_cast<float>(DefaultBaseFreq * std::pow(2.0, -static_cast<double>(m_pitchSemitones) / 12.0));
		m_sample.setFrequency(freq);
	}
	const double sr = m_sample.sampleRate() > 0 ? static_cast<double>(m_sample.sampleRate()) : 44100.0;
	const float effInMs = std::max(0.0f, effectiveFadeInMs());
	const float effOutMs = std::max(0.0f, effectiveFadeOutMs());
	m_sample.setFadeInFrames(static_cast<int>(std::lround(effInMs * 0.001 * sr)));
	m_sample.setFadeOutFrames(static_cast<int>(std::lround(effOutMs * 0.001 * sr)));
	// Equal-power / smooth S-curve crossfade when auto-crossfading overlapping clips
	const bool hasAutoXf = m_autoCrossfadeInMs > 0.0f || m_autoCrossfadeOutMs > 0.0f;
	m_sample.setFadeCurve(hasAutoXf ? FadeCurve::Smooth : m_fadeCurve);
	m_sample.setDeclickMode(m_declickMode);
	m_sample.setInvertPhase(m_invertPhase);
	m_sample.setSwapStereo(m_swapStereo);
	m_sample.setMonoSum(m_monoSum);
}

void SampleClip::setAutoCrossfadeMs(float inMs, float outMs)
{
	const float cIn = std::clamp(inMs, 0.0f, 60000.0f);
	const float cOut = std::clamp(outMs, 0.0f, 60000.0f);
	if (std::abs(m_autoCrossfadeInMs - cIn) < 1e-2f && std::abs(m_autoCrossfadeOutMs - cOut) < 1e-2f)
	{
		return;
	}
	m_autoCrossfadeInMs = cIn;
	m_autoCrossfadeOutMs = cOut;
	applySampleProperties();
	emit sampleChanged();
}

void SampleClip::setTakeLane(int lane)
{
	const int clamped = std::clamp(lane, 0, 32);
	if (m_takeLane == clamped) { return; }
	m_takeLane = clamped;
	emit takeLaneChanged(clamped);
	emit sampleChanged();
	if (auto* st = dynamic_cast<SampleTrack*>(getTrack()))
	{
		st->updateAutoCrossfades();
		emit st->takeLanesChanged();
	}
	if (Song* song = Engine::getSong()) { song->setModified(); }
}

void SampleClip::setGainDb(float db)
{
	const float clamped = std::clamp(db, -36.0f, 24.0f);
	if (std::abs(m_gainDb - clamped) < 1e-4f) { return; }
	m_gainDb = clamped;
	m_sample.setAmplification(AudioTools::dbToLinear(m_gainDb));
	emit sampleChanged();
	if (Song* song = Engine::getSong()) { song->setModified(); }
}

void SampleClip::setPitchSemitones(float semitones)
{
	const float clamped = std::clamp(semitones, -24.0f, 24.0f);
	if (std::abs(m_pitchSemitones - clamped) < 1e-4f) { return; }
	m_pitchSemitones = clamped;
	applySampleProperties();
	updateLength();
	emit sampleChanged();
	if (Song* song = Engine::getSong()) { song->setModified(); }
}

void SampleClip::setFadeInMs(float ms)
{
	const float clamped = std::clamp(ms, 0.0f, 60000.0f);
	if (std::abs(m_fadeInMs - clamped) < 1e-4f) { return; }
	m_fadeInMs = clamped;
	applySampleProperties();
	emit sampleChanged();
	if (Song* song = Engine::getSong()) { song->setModified(); }
}

void SampleClip::setFadeOutMs(float ms)
{
	const float clamped = std::clamp(ms, 0.0f, 60000.0f);
	if (std::abs(m_fadeOutMs - clamped) < 1e-4f) { return; }
	m_fadeOutMs = clamped;
	applySampleProperties();
	emit sampleChanged();
	if (Song* song = Engine::getSong()) { song->setModified(); }
}

void SampleClip::setFadeCurve(FadeCurve curve)
{
	if (m_fadeCurve == curve) { return; }
	m_fadeCurve = curve;
	applySampleProperties();
	emit sampleChanged();
	if (Song* song = Engine::getSong()) { song->setModified(); }
}

void SampleClip::setDeclickMode(DeclickMode mode)
{
	if (m_declickMode == mode) { return; }
	m_declickMode = mode;
	m_sample.setDeclickMode(mode);
	emit sampleChanged();
	if (Song* song = Engine::getSong()) { song->setModified(); }
}

void SampleClip::setInvertPhase(bool invert)
{
	if (m_invertPhase == invert) { return; }
	m_invertPhase = invert;
	m_sample.setInvertPhase(invert);
	emit sampleChanged();
	if (Song* song = Engine::getSong()) { song->setModified(); }
}

void SampleClip::setSwapStereo(bool swap)
{
	if (m_swapStereo == swap) { return; }
	m_swapStereo = swap;
	m_sample.setSwapStereo(swap);
	emit sampleChanged();
	if (Song* song = Engine::getSong()) { song->setModified(); }
}

void SampleClip::setMonoSum(bool mono)
{
	if (m_monoSum == mono) { return; }
	m_monoSum = mono;
	m_sample.setMonoSum(mono);
	emit sampleChanged();
	if (Song* song = Engine::getSong()) { song->setModified(); }
}

float SampleClip::normalizeGain(float targetDb)
{
	const auto stats = AudioTools::analyze(m_sample.buffer());
	if (stats.peakAmplitude <= 1e-6f)
	{
		return m_gainDb;
	}
	const float neededDb = std::clamp(targetDb - stats.peakDb, -36.0f, 24.0f);
	setGainDb(neededDb);
	return m_gainDb;
}

void SampleClip::resetAudioProperties()
{
	m_gainDb = 0.0f;
	m_pitchSemitones = 0.0f;
	m_fadeInMs = 0.0f;
	m_fadeOutMs = 0.0f;
	m_fadeCurve = FadeCurve::Smooth;
	m_declickMode = DeclickMode::None;
	m_invertPhase = false;
	m_swapStereo = false;
	m_monoSum = false;
	m_warpMode = WarpMode::Off;
	m_warpMarkers.clear();
	m_sample.setReversed(false);
	applySampleProperties();
	updateLength();
	emit sampleChanged();
	if (Song* song = Engine::getSong()) { song->setModified(); }
}

void SampleClip::setWarpMarkers(std::vector<WarpMarker> markers)
{
	std::sort(markers.begin(), markers.end(), [](const WarpMarker& a, const WarpMarker& b) {
		return a.sourceFrame < b.sourceFrame;
	});

	std::vector<WarpMarker> cleaned;
	cleaned.reserve(std::min(markers.size(), RealtimeStretcher::kMaxWarpMarkers));
	const f_cnt_t maxFrame = static_cast<f_cnt_t>(m_sample.sampleSize());
	for (const WarpMarker& m : markers)
	{
		if (cleaned.size() >= RealtimeStretcher::kMaxWarpMarkers) { break; }
		WarpMarker cm = m;
		cm.sourceFrame = std::clamp(cm.sourceFrame, f_cnt_t{0}, std::max<f_cnt_t>(0, maxFrame));
		cm.beatPos = std::max(0.0, cm.beatPos);
		if (!cleaned.empty())
		{
			if (cm.sourceFrame <= cleaned.back().sourceFrame) { continue; }
			if (cm.beatPos <= cleaned.back().beatPos + 1e-4)
			{
				cm.beatPos = cleaned.back().beatPos + 0.0625;
			}
		}
		cleaned.push_back(cm);
	}

	if (cleaned == m_warpMarkers) { return; }
	m_warpMarkers = std::move(cleaned);
	updateLength();
	emit sampleChanged();
	emit playbackPositionChanged();
	if (Song* song = Engine::getSong()) { song->setModified(); }
}

void SampleClip::addOrUpdateWarpMarker(f_cnt_t sourceFrame, double beatPos)
{
	std::vector<WarpMarker> next = m_warpMarkers;
	bool updated = false;
	for (auto& m : next)
	{
		if (std::abs(static_cast<long long>(m.sourceFrame) - static_cast<long long>(sourceFrame)) < 64)
		{
			m.sourceFrame = sourceFrame;
			m.beatPos = std::max(0.0, beatPos);
			updated = true;
			break;
		}
	}
	if (!updated)
	{
		next.push_back(WarpMarker{sourceFrame, std::max(0.0, beatPos)});
	}
	setWarpMarkers(std::move(next));
}

void SampleClip::removeWarpMarker(size_t index)
{
	if (index >= m_warpMarkers.size()) { return; }
	std::vector<WarpMarker> next = m_warpMarkers;
	next.erase(next.begin() + static_cast<ptrdiff_t>(index));
	setWarpMarkers(std::move(next));
}

void SampleClip::clearWarpMarkers()
{
	if (m_warpMarkers.empty()) { return; }
	m_warpMarkers.clear();
	updateLength();
	emit sampleChanged();
	emit playbackPositionChanged();
	if (Song* song = Engine::getSong()) { song->setModified(); }
}

void SampleClip::autoDetectWarpMarkers(float sensitivity)
{
	if (m_sample.buffer().empty()) { return; }
	if (!m_sourceBpmSet)
	{
		detectAndSetSourceBpm();
	}
	const sample_rate_t sr = m_sample.sampleRate() > 0 ? m_sample.sampleRate() : 44100;
	const f_cnt_t totalF = static_cast<f_cnt_t>(m_sample.sampleSize());
	const double bpm = std::clamp(static_cast<double>(m_sourceBpm), 20.0, 300.0);
	const double framesPerBeat = (static_cast<double>(sr) * 60.0) / bpm;
	const double totalBeats = framesPerBeat > 0.0 ? (static_cast<double>(totalF) / framesPerBeat) : 0.0;

	// Detect major transients and snap each strong downbeat/beat transient to its nearest quarter-beat grid
	const auto transients = AudioTools::detectTransients(m_sample.buffer(), sensitivity, 0.18f);
	std::vector<WarpMarker> markers;
	markers.push_back(WarpMarker{0, 0.0});

	for (f_cnt_t trFrame : transients)
	{
		if (trFrame <= static_cast<f_cnt_t>(framesPerBeat * 0.25)) { continue; }
		if (trFrame >= totalF - static_cast<f_cnt_t>(framesPerBeat * 0.25)) { continue; }
		const double rawBeat = static_cast<double>(trFrame) / framesPerBeat;
		// Quantize to nearest half-beat (0.5) so minor human drift snaps cleanly onto the beat grid
		const double snappedBeat = std::round(rawBeat * 2.0) * 0.5;
		if (snappedBeat <= markers.back().beatPos + 0.45) { continue; }
		if (markers.size() + 1 >= RealtimeStretcher::kMaxWarpMarkers) { break; }
		markers.push_back(WarpMarker{trFrame, snappedBeat});
	}

	const double endBeat = std::max(markers.back().beatPos + 0.5, std::round(totalBeats * 2.0) * 0.5);
	markers.push_back(WarpMarker{totalF, endBeat});

	if (!isWarped())
	{
		m_warpMode = m_lastActiveWarpMode;
		applySampleProperties();
	}
	setWarpMarkers(std::move(markers));
}

void SampleClip::setWarpMode(WarpMode mode)
{
	if (m_warpMode == mode) { return; }
	m_warpMode = mode;
	if (mode != WarpMode::Off)
	{
		m_lastActiveWarpMode = mode;
	}
	applySampleProperties();
	updateLength();
	emit sampleChanged();
	emit playbackPositionChanged();
	if (Song* song = Engine::getSong()) { song->setModified(); }
}

void SampleClip::setSourceBpm(float bpm)
{
	const float clamped = std::clamp(bpm, 20.0f, 300.0f);
	const bool changed = std::abs(m_sourceBpm - clamped) >= 1e-3f || !m_sourceBpmSet;
	m_sourceBpm = clamped;
	m_sourceBpmSet = true;
	if (!changed) { return; }
	applySampleProperties();
	updateLength();
	emit sampleChanged();
	emit playbackPositionChanged();
	if (Song* song = Engine::getSong()) { song->setModified(); }
}

float SampleClip::detectAndSetSourceBpm()
{
	if (m_sample.buffer().empty()) { return 0.0f; }
	const float detected = AudioTools::estimateBpm(m_sample.buffer());
	if (detected >= 20.0f && detected <= 300.0f)
	{
		setSourceBpm(detected);
		return m_sourceBpm;
	}
	return 0.0f;
}

void SampleClip::warpToProjectBpm(WarpMode mode)
{
	if (mode == WarpMode::Off)
	{
		setWarpMode(WarpMode::Off);
		return;
	}
	if (!m_sourceBpmSet)
	{
		const float detected = detectAndSetSourceBpm();
		if (detected <= 0.0f)
		{
			const float songBpm = Engine::getSong() ? static_cast<float>(Engine::getSong()->getTempo()) : 120.0f;
			setSourceBpm(songBpm);
		}
	}
	setWarpMode(mode);
}




void SampleClip::saveSettings( QDomDocument & _doc, QDomElement & _this )
{
	if( _this.parentNode().nodeName() == "clipboard" )
	{
		_this.setAttribute( "pos", -1 );
	}
	else
	{
		_this.setAttribute( "pos", startPosition() );
	}
	_this.setAttribute( "len", length() );
	_this.setAttribute( "muted", isMuted() );
	_this.setAttribute( "src", sampleFile() );
	_this.setAttribute( "off", startTimeOffset() );
	_this.setAttribute("autoresize", QString::number(getAutoResize()));
	if( sampleFile() == "" )
	{
		QString s;
		_this.setAttribute("data", m_sample.toBase64());
	}

	_this.setAttribute( "sample_rate", m_sample.sampleRate());
	if (const auto& c = color())
	{
		_this.setAttribute("color", c->name());
	}
	if (m_sample.reversed())
	{
		_this.setAttribute("reversed", "true");
	}
	if (std::abs(m_gainDb) > 1e-4f)
	{
		_this.setAttribute("gain_db", QString::number(m_gainDb, 'f', 3));
	}
	if (std::abs(m_pitchSemitones) > 1e-4f)
	{
		_this.setAttribute("pitch_st", QString::number(m_pitchSemitones, 'f', 3));
	}
	if (m_fadeInMs > 0.0f)
	{
		_this.setAttribute("fade_in_ms", QString::number(m_fadeInMs, 'f', 2));
	}
	if (m_fadeOutMs > 0.0f)
	{
		_this.setAttribute("fade_out_ms", QString::number(m_fadeOutMs, 'f', 2));
	}
	if (m_fadeCurve != FadeCurve::Smooth)
	{
		_this.setAttribute("fade_curve", static_cast<int>(m_fadeCurve));
	}
	if (m_declickMode != DeclickMode::None)
	{
		_this.setAttribute("declick_mode", static_cast<int>(m_declickMode));
	}
	if (m_invertPhase) { _this.setAttribute("invert_phase", "1"); }
	if (m_swapStereo) { _this.setAttribute("swap_stereo", "1"); }
	if (m_monoSum) { _this.setAttribute("mono_sum", "1"); }
	if (m_takeLane > 0) { _this.setAttribute("take_lane", m_takeLane); }
	if (m_warpMode != WarpMode::Off)
	{
		_this.setAttribute("warp_mode", static_cast<int>(m_warpMode));
	}
	if (m_sourceBpmSet || m_warpMode != WarpMode::Off)
	{
		_this.setAttribute("source_bpm", QString::number(m_sourceBpm, 'f', 2));
	}
	if (!m_warpMarkers.empty())
	{
		QStringList parts;
		parts.reserve(static_cast<int>(m_warpMarkers.size()));
		for (const auto& m : m_warpMarkers)
		{
			parts.append(QStringLiteral("%1:%2").arg(m.sourceFrame).arg(m.beatPos, 0, 'f', 4));
		}
		_this.setAttribute("warp_markers", parts.join(QLatin1Char(',')));
	}

	if (m_nameSet) // Only if it's changed from the filename
	{
		_this.setAttribute("name", m_name);
	}
}




void SampleClip::loadSettings( const QDomElement & _this )
{
	if( _this.attribute( "pos" ).toInt() >= 0 )
	{
		movePosition( _this.attribute( "pos" ).toInt() );
	}

	if (const auto srcFile = _this.attribute("src"); !srcFile.isEmpty())
	{
		if (QFileInfo(PathUtil::toAbsolute(srcFile)).exists())
		{
			setSampleFile(srcFile);
		}
		else { Engine::getSong()->collectError(QString("%1: %2").arg(tr("Sample not found"), srcFile)); }
	}

	if( sampleFile().isEmpty() && _this.hasAttribute( "data" ) )
	{
		auto sampleRate = _this.hasAttribute("sample_rate") ? _this.attribute("sample_rate").toInt() :
			Engine::audioEngine()->outputSampleRate();
		setSampleBuffer(SampleBuffer::fromBase64(_this.attribute("data"), sampleRate));
	}

	m_gainDb = std::clamp(_this.attribute("gain_db", "0").toFloat(), -36.0f, 24.0f);
	m_pitchSemitones = std::clamp(_this.attribute("pitch_st", "0").toFloat(), -24.0f, 24.0f);
	m_fadeInMs = std::clamp(_this.attribute("fade_in_ms", "0").toFloat(), 0.0f, 60000.0f);
	m_fadeOutMs = std::clamp(_this.attribute("fade_out_ms", "0").toFloat(), 0.0f, 60000.0f);
	m_takeLane = std::clamp(_this.attribute("take_lane", "0").toInt(), 0, 32);
	m_fadeCurve = static_cast<FadeCurve>(std::clamp(_this.attribute("fade_curve", "1").toInt(), 0, 2));
	m_declickMode = static_cast<DeclickMode>(std::clamp(_this.attribute("declick_mode", "0").toInt(), 0, 3));
	m_invertPhase = _this.attribute("invert_phase", "0").toInt() != 0;
	m_swapStereo = _this.attribute("swap_stereo", "0").toInt() != 0;
	m_monoSum = _this.attribute("mono_sum", "0").toInt() != 0;
	m_warpMode = static_cast<WarpMode>(std::clamp(_this.attribute("warp_mode", "0").toInt(), 0, 3));
	if (m_warpMode != WarpMode::Off) { m_lastActiveWarpMode = m_warpMode; }
	if (_this.hasAttribute("source_bpm"))
	{
		m_sourceBpm = std::clamp(_this.attribute("source_bpm", "120").toFloat(), 20.0f, 300.0f);
		m_sourceBpmSet = true;
	}
	else
	{
		m_sourceBpm = 120.0f;
		m_sourceBpmSet = false;
	}
	m_warpMarkers.clear();
	if (const QString wmStr = _this.attribute("warp_markers"); !wmStr.isEmpty())
	{
		std::vector<WarpMarker> parsed;
		for (const QString& token : wmStr.split(QLatin1Char(','), Qt::SkipEmptyParts))
		{
			const int sep = token.indexOf(QLatin1Char(':'));
			if (sep <= 0) { continue; }
			bool okF = false, okB = false;
			const f_cnt_t f = static_cast<f_cnt_t>(token.left(sep).toLongLong(&okF));
			const double b = token.mid(sep + 1).toDouble(&okB);
			if (okF && okB) { parsed.push_back(WarpMarker{f, b}); }
		}
		std::sort(parsed.begin(), parsed.end(), [](const WarpMarker& a, const WarpMarker& b) {
			return a.sourceFrame < b.sourceFrame;
		});
		for (const auto& m : parsed)
		{
			if (m_warpMarkers.size() >= RealtimeStretcher::kMaxWarpMarkers) { break; }
			if (!m_warpMarkers.empty()
				&& (m.sourceFrame <= m_warpMarkers.back().sourceFrame || m.beatPos <= m_warpMarkers.back().beatPos + 1e-6))
			{
				continue;
			}
			m_warpMarkers.push_back(m);
		}
	}
	applySampleProperties();

	changeLength( _this.attribute( "len" ).toInt() );
	setMuted( _this.attribute( "muted" ).toInt() );
	setStartTimeOffset( _this.attribute( "off" ).toInt() );

	/* Check if the clip has a user-defined length/offset to determine if we CAN enable autoresize.
	 *
	 * Fixes this bug:
	 * setAutoResize(true) does NOT immediatly change the length of the clip. If updateLength() is called later,
	 * like during a tempo change, the clip length will reset then. This happens on old projects that have no autoresize
	 * value, or projects that have been saved with an incorrect autoresize=1.
	 *
	 * TODO correct bug fix:
	 * Perform length check in getAutoResize() instead, and have setAutoResize() actually change the clip length.
	 * Though, this opens a can of compatibility worms when it comes to the Pattern editor...
	 */
	bool hasDefaultLength = startTimeOffset() == 0 && length() == sampleLength();
	setAutoResize(hasDefaultLength ? _this.attribute("autoresize", "1").toInt() : false);

	if (_this.hasAttribute("color"))
	{
		setColor(QColor{_this.attribute("color")});
	}

	if(_this.hasAttribute("reversed"))
	{
		m_sample.setReversed(true);
		emit wasReversed(); // tell SampleClipView to update the view
	}

	if (_this.hasAttribute("name"))
	{
		setName(_this.attribute("name"));
	}
}




gui::ClipView * SampleClip::createView( gui::TrackView * _tv )
{
	return new gui::SampleClipView( this, _tv );
}



void SampleClip::resetName()
{
	m_name = m_origName;
	m_nameSet = false;
}


void SampleClip::setName(const QString& name)
{
	m_name = name;
	m_nameSet = true;
}



void SampleClip::fileChanged(const QString& fileName)
{
	m_origName = PathUtil::cleanName(fileName);
	if (!m_nameSet)
	{
		// If file changed but name already modified, keep old name. (Prefer user-set over filename)
		m_name = m_origName;
	}
}


} // namespace lmms
