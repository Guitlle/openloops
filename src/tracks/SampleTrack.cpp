/*
 * SampleTrack.cpp - implementation of class SampleTrack, a track which
 *                   provides arrangement of samples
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

#include "SampleTrack.h"

#include <algorithm>
#include <cmath>
#include <unordered_map>
#include <vector>

#include <QDomElement>

#include "AudioRecorder.h"
#include "AudioTools.h"
#include "EffectChain.h"
#include "Mixer.h"
#include "panning.h"
#include "PatternStore.h"
#include "PatternTrack.h"
#include "SampleBuffer.h"
#include "SampleClip.h"
#include "SamplePlayHandle.h"
#include "SampleRecordHandle.h"
#include "SampleTrackView.h"
#include "Song.h"
#include "volume.h"


namespace lmms
{


SampleTrack::SampleTrack(TrackContainer* tc) :
	Track(Track::Type::Sample, tc),
	m_volumeModel(DefaultVolume, MinVolume, MaxVolume, 0.1f, this, tr("Volume")),
	m_panningModel(DefaultPanning, PanningLeft, PanningRight, 0.1f, this, tr("Panning")),
	m_recordArmedModel(false, this, tr("Record armed")),
	m_monitorInputModel(false, this, tr("Monitor input")),
	m_autoCrossfadeModel(true, this, tr("Auto-crossfade overlapping clips")),
	m_mixerChannelModel(this),
	m_audioBusHandle(tr("Sample track"), true, &m_volumeModel, &m_panningModel, &m_mutedModel),
	m_isPlaying(false)
{
	setName(tr("Sample track"));
	m_panningModel.setCenterValue(DefaultPanning);
	m_volumeModel.setParamKey(QStringLiteral("vol"));
	m_panningModel.setParamKey(QStringLiteral("pan"));
	m_recordArmedModel.setParamKey(QStringLiteral("record_armed"));
	m_monitorInputModel.setParamKey(QStringLiteral("monitor_input"));
	m_autoCrossfadeModel.setParamKey(QStringLiteral("auto_crossfade"));
	m_mixerChannelModel.setParamKey(QStringLiteral("mixch"));

	connect(&m_mixerChannelModel, SIGNAL(dataChanged()), this, SLOT(updateMixerChannel()));
	connect(&m_recordArmedModel, &BoolModel::dataChanged, this, &SampleTrack::updateLiveInputMonitoring);
	connect(&m_monitorInputModel, &BoolModel::dataChanged, this, &SampleTrack::updateLiveInputMonitoring);
	connect(&m_autoCrossfadeModel, &BoolModel::dataChanged, this, &SampleTrack::updateAutoCrossfades);
}




SampleTrack::~SampleTrack()
{
	Engine::audioEngine()->removePlayHandlesOfTypes( this, PlayHandle::Type::SamplePlayHandle );
}




bool SampleTrack::play( const TimePos & _start, const f_cnt_t _frames,
					const f_cnt_t _offset, int _clip_num )
{
	bool played_a_note = false; // will be return variable


	clipVector clips;
	class PatternTrack * pattern_track = nullptr;
	if( _clip_num >= 0 )
	{
		if (_clip_num >= numOfClips()) { return false; }
		auto sClip = dynamic_cast<SampleClip*>(getClip(_clip_num));
		if (!sClip) { return false; }

		const tick_t curTick = _start.getTicks();
		const bool patternWrapped = (_clip_num != m_lastPatternClipNum)
			|| (m_lastPatternTick >= 0 && curTick < m_lastPatternTick)
			|| (curTick == 0 && m_lastPatternTick != 0);
		m_lastPatternTick = curTick;
		m_lastPatternClipNum = _clip_num;

		if (patternWrapped && sClip->isPlaying())
		{
			Engine::audioEngine()->removePlayHandlesOfTypes(this, PlayHandle::Type::SamplePlayHandle);
			sClip->setIsPlaying(false);
			setPlaying(false);
		}
		else if (_start > sClip->length())
		{
			sClip->setIsPlaying(false);
			setPlaying(false);
		}
		if (sClip->isPlaying())
		{
			return false;
		}
		if (trackContainer() == Engine::patternStore())
		{
			const f_cnt_t sampleBufferLength = sClip->sample().sampleSize();
			if (sampleBufferLength <= 0) { return false; }

			const auto bufferFramesPerTick = Engine::framesPerTick(sClip->sample().sampleRate());
			const f_cnt_t sampleStart = static_cast<f_cnt_t>(bufferFramesPerTick * curTick);
			if (sampleStart >= sampleBufferLength) { return false; }

			const bar_t patBars = Engine::patternStore()->lengthOfPattern(_clip_num);
			const tick_t patTicks = std::max<tick_t>(TimePos::ticksPerBar(), patBars * TimePos::ticksPerBar());
			const f_cnt_t patFrames = static_cast<f_cnt_t>(bufferFramesPerTick * patTicks);
			const f_cnt_t playLength = std::min(sampleBufferLength, patFrames);

			pattern_track = PatternTrack::findPatternTrack(_clip_num);
			sClip->setSampleStartFrame(sampleStart);
			sClip->setSamplePlayLength(playLength);
			sClip->setIsPlaying(true);
			setPlaying(true);
		}
		clips.push_back(sClip);
	}
	else
	{
		// Auto-mute existing clips on this track while actively recording onto it
		// (preserve playback during pre-roll before punch-in or count-in for lead-in phrasing).
		if (AudioRecorder* rec = Engine::audioEngine()->audioRecorder();
			rec && rec->isRecording() && rec->targetTrack() == this
			&& !rec->isWaitingForPunchIn() && !rec->isInCountIn())
		{
			if (isPlaying())
			{
				Engine::audioEngine()->removePlayHandlesOfTypes(this, PlayHandle::Type::SamplePlayHandle);
				for (int i = 0; i < numOfClips(); ++i)
				{
					if (auto* sc = dynamic_cast<SampleClip*>(getClip(i)))
					{
						sc->setIsPlaying(false);
					}
				}
				setPlaying(false);
			}
			return false;
		}

		// Determine active lane when Take Lanes are present:
		// - If a specific lane is soloed, audition only that lane.
		// - Else if Lane 0 has comped clips, play Lane 0 (the active comp).
		// - Else if only Take Lanes (>0) exist, play the latest (highest) take lane instead of stacking all takes.
		int highestTakeLane = 0;
		bool hasCompLaneClips = false;
		for (int i = 0; i < numOfClips(); ++i)
		{
			if (auto* sc = dynamic_cast<SampleClip*>(getClip(i)))
			{
				if (sc->takeLane() > 0) { highestTakeLane = std::max(highestTakeLane, sc->takeLane()); }
				else { hasCompLaneClips = true; }
			}
		}
		const int activeLaneFilter = (m_soloTakeLane >= 0)
			? m_soloTakeLane
			: (highestTakeLane > 0 ? (hasCompLaneClips ? 0 : highestTakeLane) : -1);

		bool nowPlaying = false;
		for( int i = 0; i < numOfClips(); ++i )
		{
			Clip * clip = getClip( i );
			auto sClip = dynamic_cast<SampleClip*>(clip);
			if (!sClip) { continue; }
			if (activeLaneFilter >= 0 && sClip->takeLane() != activeLaneFilter)
			{
				sClip->setIsPlaying(false);
				continue;
			}

			if( _start >= sClip->startPosition() && _start < sClip->endPosition() )
			{
				if( sClip->isPlaying() == false && _start >= (sClip->startPosition() + sClip->startTimeOffset()) )
				{
					const double relStartTicks = static_cast<double>(_start - sClip->startPosition() - sClip->startTimeOffset());
					const double relOriginTicks = static_cast<double>(-sClip->startTimeOffset().getTicks());
					const double relEndTicks = static_cast<double>(sClip->endPosition() - sClip->startPosition() - sClip->startTimeOffset());
					f_cnt_t sampleStart = std::max<f_cnt_t>(0, static_cast<f_cnt_t>(std::llround(sClip->sourceFrameForTick(relStartTicks))));
					f_cnt_t clipOriginFrame = std::max<f_cnt_t>(0, static_cast<f_cnt_t>(std::llround(sClip->sourceFrameForTick(relOriginTicks))));
					f_cnt_t clipFrameLength = std::max<f_cnt_t>(0, static_cast<f_cnt_t>(std::llround(sClip->sourceFrameForTick(relEndTicks))));
					f_cnt_t sampleBufferLength = sClip->sample().sampleSize();
					//if the Clip smaller than the sample length we play only until Clip end
					//else we play the sample to the end but nothing more
					f_cnt_t samplePlayLength = clipFrameLength > sampleBufferLength ? sampleBufferLength : clipFrameLength;
					//we only play within the sampleBuffer limits
					if( sampleStart < sampleBufferLength )
					{
						sClip->setSampleStartFrame( sampleStart );
						sClip->sample().setFadeStartFrame( clipOriginFrame );
						sClip->setSamplePlayLength( samplePlayLength );
						clips.push_back( sClip );
						sClip->setIsPlaying( true );
						nowPlaying = true;
					}
				}
			}
			else
			{
				sClip->setIsPlaying( false );
			}
			nowPlaying = nowPlaying || sClip->isPlaying();
		}
		setPlaying(nowPlaying);
	}

	for (const auto& clip : clips)
	{
		auto st = dynamic_cast<SampleClip*>(clip);
		if( !st->isMuted() )
		{
			PlayHandle* handle;
			if( st->isRecord() )
			{
				if( !Engine::getSong()->isRecording() )
				{
					return played_a_note;
				}
				auto smpHandle = new SampleRecordHandle(st);
				handle = smpHandle;
			}
			else
			{
				auto smpHandle = new SamplePlayHandle(st);
				smpHandle->setPatternTrack(pattern_track);
				handle = smpHandle;
			}
			handle->setOffset( _offset );
			// send it to the audio engine
			Engine::audioEngine()->addPlayHandle( handle );
			played_a_note = true;
		}
	}

	return played_a_note;
}




gui::TrackView * SampleTrack::createView( gui::TrackContainerView* tcv )
{
	return new gui::SampleTrackView( this, tcv );
}




Clip * SampleTrack::createClip(const TimePos & pos)
{
	auto sClip = new SampleClip(this);
	sClip->movePosition(pos);
	return sClip;
}




void SampleTrack::saveTrackSpecificSettings(QDomDocument& doc, QDomElement& thisElem, bool /*presetMode*/)
{
	m_audioBusHandle.effects()->saveState(doc, thisElem);
	m_volumeModel.saveSettings(doc, thisElem, "vol");
	m_panningModel.saveSettings(doc, thisElem, "pan");
	m_mixerChannelModel.saveSettings(doc, thisElem, "mixch");
	m_recordArmedModel.saveSettings(doc, thisElem, "rec_armed");
	m_monitorInputModel.saveSettings(doc, thisElem, "rec_monitor");
	m_autoCrossfadeModel.saveSettings(doc, thisElem, "auto_crossfade");
	if (m_takeLanesExpanded) { thisElem.setAttribute("take_lanes_expanded", "1"); }
	if (m_compGroup > 0) { thisElem.setAttribute("comp_group", m_compGroup); }
}




void SampleTrack::loadTrackSpecificSettings(const QDomElement & thisElem)
{
	QDomNode node = thisElem.firstChild();
	m_audioBusHandle.effects()->clear();
	while(!node.isNull())
	{
		if (node.isElement())
		{
			if (m_audioBusHandle.effects()->nodeName() == node.nodeName())
			{
				m_audioBusHandle.effects()->restoreState(node.toElement());
			}
		}
		node = node.nextSibling();
	}
	m_volumeModel.loadSettings(thisElem, "vol");
	m_panningModel.loadSettings(thisElem, "pan");
	m_mixerChannelModel.setRange(0, Engine::mixer()->numChannels() - 1);
	m_mixerChannelModel.loadSettings(thisElem, "mixch");
	if (thisElem.hasAttribute("rec_armed")) { m_recordArmedModel.loadSettings(thisElem, "rec_armed"); }
	if (thisElem.hasAttribute("rec_monitor")) { m_monitorInputModel.loadSettings(thisElem, "rec_monitor"); }
	if (thisElem.hasAttribute("auto_crossfade")) { m_autoCrossfadeModel.loadSettings(thisElem, "auto_crossfade"); }
	m_takeLanesExpanded = thisElem.attribute("take_lanes_expanded", "0").toInt() != 0;
	m_compGroup = std::clamp(thisElem.attribute("comp_group", "0").toInt(), 0, kMaxCompGroups);
	updateLiveInputMonitoring();
	updateAutoCrossfades();
	emit compGroupChanged(m_compGroup);
	emit takeLanesChanged();
}




void SampleTrack::updateClips()
{
	Engine::audioEngine()->removePlayHandlesOfTypes( this, PlayHandle::Type::SamplePlayHandle );
	setPlayingClips( false );
	updateAutoCrossfades();
}




void SampleTrack::setPlayingClips( bool isPlaying )
{
	if (!isPlaying)
	{
		m_lastPatternTick = -1;
		m_lastPatternClipNum = -1;
	}
	for( int i = 0; i < numOfClips(); ++i )
	{
		Clip * clip = getClip( i );
		auto sClip = dynamic_cast<SampleClip*>(clip);
		sClip->setIsPlaying( isPlaying );
	}
}




void SampleTrack::updateMixerChannel()
{
	m_audioBusHandle.setNextMixerChannel(m_mixerChannelModel.value());
}

void SampleTrack::updateLiveInputMonitoring()
{
	const bool armed = m_recordArmedModel.value();
	const bool monitor = m_monitorInputModel.value();
	if (armed || monitor)
	{
		if (AudioEngine* ae = Engine::audioEngine())
		{
			if (AudioDevice* dev = ae->audioDev(); dev && !dev->supportsCapture())
			{
				dev->ensureCaptureReady();
			}
		}
	}
	m_audioBusHandle.setLiveInputMonitor(armed && monitor);
	emit recordArmedChanged(armed);
	emit monitorInputChanged(monitor);
}

void SampleTrack::updateAutoCrossfades()
{
	if (m_updatingCrossfades) { return; }
	m_updatingCrossfades = true;

	std::vector<SampleClip*> clips;
	clips.reserve(static_cast<size_t>(numOfClips()));
	for (int i = 0; i < numOfClips(); ++i)
	{
		if (auto* sc = dynamic_cast<SampleClip*>(getClip(i)))
		{
			clips.push_back(sc);
		}
	}

	if (!m_autoCrossfadeModel.value() || clips.size() < 2)
	{
		for (SampleClip* c : clips)
		{
			c->setAutoCrossfadeMs(0.0f, 0.0f);
		}
		m_updatingCrossfades = false;
		return;
	}

	std::vector<float> xfIn(clips.size(), 0.0f);
	std::vector<float> xfOut(clips.size(), 0.0f);

	for (size_t i = 0; i < clips.size(); ++i)
	{
		SampleClip* a = clips[i];
		if (a->isMuted()) { continue; }
		const tick_t aStart = a->startPosition().getTicks();
		const tick_t aEnd = a->endPosition().getTicks();
		if (aEnd <= aStart) { continue; }

		for (size_t j = i + 1; j < clips.size(); ++j)
		{
			SampleClip* b = clips[j];
			if (b->isMuted() || a->takeLane() != b->takeLane()) { continue; }
			const tick_t bStart = b->startPosition().getTicks();
			const tick_t bEnd = b->endPosition().getTicks();
			if (bEnd <= bStart) { continue; }

			const tick_t ovStart = std::max(aStart, bStart);
			const tick_t ovEnd = std::min(aEnd, bEnd);
			if (ovEnd <= ovStart) { continue; }

			const tick_t ovTicks = ovEnd - ovStart;
			const int sr = a->sample().sampleRate() > 0 ? a->sample().sampleRate() : 44100;
			const double ovFrames = static_cast<double>(ovTicks) * static_cast<double>(Engine::framesPerTick(sr));
			const float ovMs = static_cast<float>((ovFrames * 1000.0) / static_cast<double>(sr));

			if (aStart < bStart && aEnd < bEnd)
			{
				// Classic A -> B crossfade
				xfOut[i] = std::max(xfOut[i], ovMs);
				xfIn[j] = std::max(xfIn[j], ovMs);
			}
			else if (bStart < aStart && bEnd < aEnd)
			{
				// Classic B -> A crossfade
				xfOut[j] = std::max(xfOut[j], ovMs);
				xfIn[i] = std::max(xfIn[i], ovMs);
			}
		}
	}

	for (size_t i = 0; i < clips.size(); ++i)
	{
		clips[i]->setAutoCrossfadeMs(xfIn[i], xfOut[i]);
	}

	m_updatingCrossfades = false;
}

void SampleTrack::setTakeLanesExpanded(bool expanded, bool syncGroup)
{
	if (m_takeLanesExpanded != expanded)
	{
		m_takeLanesExpanded = expanded;
		emit takeLanesChanged();
	}
	if (syncGroup && m_compGroup > 0)
	{
		for (SampleTrack* peer : compGroupPeers())
		{
			if (peer && peer != this)
			{
				peer->setTakeLanesExpanded(expanded, false);
			}
		}
	}
}

int SampleTrack::numTakeLanes() const
{
	int maxLane = 0;
	for (const Clip* c : getClips())
	{
		if (const auto* sc = dynamic_cast<const SampleClip*>(c))
		{
			maxLane = std::max(maxLane, sc->takeLane());
		}
	}
	return maxLane;
}

bool SampleTrack::hasCompLaneClips() const
{
	for (const Clip* c : getClips())
	{
		if (const auto* sc = dynamic_cast<const SampleClip*>(c); sc && sc->takeLane() == 0)
		{
			return true;
		}
	}
	return false;
}

int SampleTrack::activeAudibleTakeLane() const
{
	if (m_soloTakeLane >= 0) { return m_soloTakeLane; }
	const int maxLane = numTakeLanes();
	if (maxLane == 0) { return 0; }
	return hasCompLaneClips() ? 0 : maxLane;
}

void SampleTrack::setSoloTakeLane(int lane, bool syncGroup)
{
	const int clamped = lane < 0 ? -1 : std::clamp(lane, 0, 32);
	if (m_soloTakeLane != clamped)
	{
		m_soloTakeLane = clamped;
		updateClips();
		emit takeLanesChanged();
	}
	if (syncGroup && m_compGroup > 0)
	{
		for (SampleTrack* peer : compGroupPeers())
		{
			if (peer && peer != this)
			{
				peer->setSoloTakeLane(clamped, false);
			}
		}
	}
}

void SampleTrack::setCompGroup(int group)
{
	const int clamped = std::clamp(group, 0, kMaxCompGroups);
	if (m_compGroup == clamped) { return; }
	m_compGroup = clamped;
	emit compGroupChanged(m_compGroup);
	if (Song* song = Engine::getSong()) { song->setModified(); }
}

std::vector<SampleTrack*> SampleTrack::compGroupPeers() const
{
	std::vector<SampleTrack*> peers;
	if (m_compGroup <= 0) { return peers; }
	const TrackContainer* tc = trackContainer();
	if (!tc) { return peers; }
	for (Track* t : tc->tracks())
	{
		if (auto* st = dynamic_cast<SampleTrack*>(t); st && st->compGroup() == m_compGroup)
		{
			peers.push_back(st);
		}
	}
	return peers;
}

SampleClip* SampleTrack::addTakeClip(const QString& wavPath, const TimePos& pos, int lane)
{
	int targetLane = lane;
	if (targetLane < 0)
	{
		int baseMax = numTakeLanes();
		if (m_compGroup > 0)
		{
			for (SampleTrack* peer : compGroupPeers())
			{
				if (peer) { baseMax = std::max(baseMax, peer->numTakeLanes()); }
			}
		}
		targetLane = baseMax + 1;
	}
	auto* clip = dynamic_cast<SampleClip*>(createClip(pos));
	if (!clip) { return nullptr; }
	clip->setSampleFile(wavPath);
	clip->setTakeLane(targetLane);
	clip->setDeclickMode(DeclickMode::Transient);
	emit takeLanesChanged();
	return clip;
}

SampleClip* SampleTrack::useWholeTakeLane(int takeLane, bool syncGroup)
{
	if (takeLane <= 0) { return nullptr; }

	tick_t minStart = std::numeric_limits<tick_t>::max();
	tick_t maxEnd = 0;
	for (int i = 0; i < numOfClips(); ++i)
	{
		auto* sc = dynamic_cast<SampleClip*>(getClip(i));
		if (!sc || sc->takeLane() != takeLane || sc->sample().sampleSize() == 0) { continue; }
		minStart = std::min(minStart, sc->startPosition().getTicks());
		maxEnd = std::max(maxEnd, sc->endPosition().getTicks());
	}

	SampleClip* promoted = nullptr;
	if (maxEnd > minStart)
	{
		// Clear solo so user hears their newly promoted Lane 0 comp immediately
		if (m_soloTakeLane >= 0) { m_soloTakeLane = -1; }
		promoted = compRegionFromTake(takeLane, TimePos(minStart), TimePos(maxEnd), 0, false);
	}

	if (syncGroup && m_compGroup > 0)
	{
		for (SampleTrack* peer : compGroupPeers())
		{
			if (peer && peer != this)
			{
				peer->useWholeTakeLane(takeLane, false);
			}
		}
	}
	return promoted;
}

void SampleTrack::flattenComp(bool syncGroup)
{
	const int takeCount = numTakeLanes();
	if (takeCount > 0)
	{
		if (!hasCompLaneClips())
		{
			const int activeLane = activeAudibleTakeLane();
			if (activeLane > 0)
			{
				useWholeTakeLane(activeLane, false);
			}
		}

		std::vector<SampleClip*> toDelete;
		for (int i = 0; i < numOfClips(); ++i)
		{
			if (auto* sc = dynamic_cast<SampleClip*>(getClip(i)); sc && sc->takeLane() > 0)
			{
				toDelete.push_back(sc);
			}
		}

		if (!toDelete.empty())
		{
			AudioEngine* ae = Engine::audioEngine();
			if (ae) { ae->requestChangeInModel(); }
			for (SampleClip* sc : toDelete)
			{
				delete sc;
			}
			if (ae) { ae->doneChangeInModel(); }
		}

		m_soloTakeLane = -1;
		m_takeLanesExpanded = false;
		updateClips();
		updateAutoCrossfades();
		emit takeLanesChanged();
		if (Song* song = Engine::getSong()) { song->setModified(); }
	}

	if (syncGroup && m_compGroup > 0)
	{
		for (SampleTrack* peer : compGroupPeers())
		{
			if (peer && peer != this)
			{
				peer->flattenComp(false);
			}
		}
	}
}

SampleClip* SampleTrack::compRegionFromTake(
	int takeLane, const TimePos& start, const TimePos& end, tick_t crossfadePadTicks, bool syncGroup)
{
	const tick_t selStart = start.getTicks();
	const tick_t selEnd = end.getTicks();
	if (takeLane <= 0 || selEnd <= selStart) { return nullptr; }

	// 1. Locate source clip on takeLane covering the largest overlap with [selStart, selEnd)
	SampleClip* srcClip = nullptr;
	tick_t bestOverlap = 0;
	for (int i = 0; i < numOfClips(); ++i)
	{
		auto* sc = dynamic_cast<SampleClip*>(getClip(i));
		if (!sc || sc->takeLane() != takeLane || sc->sample().sampleSize() == 0) { continue; }
		const tick_t ov = std::min(selEnd, sc->endPosition().getTicks())
			- std::max(selStart, sc->startPosition().getTicks());
		if (ov > bestOverlap)
		{
			bestOverlap = ov;
			srcClip = sc;
		}
	}
	if (!srcClip) { return nullptr; }

	const tick_t pad = std::max<tick_t>(0, crossfadePadTicks);
	const tick_t srcStart = srcClip->startPosition().getTicks();
	const tick_t srcEnd = srcClip->endPosition().getTicks();
	const tick_t extStart = std::max(srcStart, selStart - pad);
	const tick_t extEnd = std::min(srcEnd, selEnd + pad);
	if (extEnd <= extStart) { return nullptr; }

	const SampleBuffer& srcBuf = srcClip->sample().buffer();
	const int sr = srcBuf.sampleRate() > 0 ? srcBuf.sampleRate() : 44100;
	const double fpt = std::max(1.0, static_cast<double>(Engine::framesPerTick(sr)));

	auto tickToFrameInClip = [&](SampleClip* c, tick_t tick) -> f_cnt_t {
		const tick_t relTick = tick - c->startPosition().getTicks() - c->startTimeOffset().getTicks();
		if (relTick <= 0) { return 0; }
		const f_cnt_t raw = static_cast<f_cnt_t>(std::llround(static_cast<double>(relTick) * fpt));
		return std::min<f_cnt_t>(raw, static_cast<f_cnt_t>(c->sample().sampleSize()));
	};

	f_cnt_t f0 = tickToFrameInClip(srcClip, extStart);
	f_cnt_t f1 = tickToFrameInClip(srcClip, extEnd);
	if (f1 <= f0 + 16) { return nullptr; }
	f0 = AudioTools::findZeroCrossing(srcBuf, f0, 128);
	f1 = AudioTools::findZeroCrossing(srcBuf, f1, 128);
	if (f1 <= f0) { return nullptr; }

	auto compBuf = AudioTools::crop(srcBuf, f0, f1);

	// Snapshot source clip properties before mutating the track under the AudioEngine model lock
	const float srcGainDb = srcClip->gainDb();
	const float srcPitchSt = srcClip->pitchSemitones();
	const DeclickMode srcDeclick = srcClip->declickMode() == DeclickMode::None ? DeclickMode::Transient : srcClip->declickMode();

	SampleClip* compClip = nullptr;
	{
		const auto modelGuard = Engine::audioEngine()->requestChangesGuard();
		Engine::audioEngine()->removePlayHandlesOfTypes(this, PlayHandle::Type::SamplePlayHandle);
		setPlayingClips(false);

		// 2. Carve out [selStart, selEnd) on Lane 0 (Main Comp Lane) so adjacent takes never double-play
		std::vector<SampleClip*> lane0Clips;
		for (int i = 0; i < numOfClips(); ++i)
		{
			if (auto* sc = dynamic_cast<SampleClip*>(getClip(i)); sc && sc->takeLane() == 0)
			{
				lane0Clips.push_back(sc);
			}
		}

		for (SampleClip* existing : lane0Clips)
		{
			const tick_t cStart = existing->startPosition().getTicks();
			const tick_t cEnd = existing->endPosition().getTicks();
			if (cEnd <= selStart || cStart >= selEnd) { continue; }

			if (cStart >= selStart && cEnd <= selEnd)
			{
				// Completely covered by the new comp phrase -> remove cleanly
				delete existing;
			}
			else if (cStart < selStart && cEnd > selEnd)
			{
				// Split existing Lane 0 clip into left [cStart, selStart) and right [selEnd, cEnd)
				const SampleBuffer& eb = existing->sample().buffer();
				const f_cnt_t cutL = tickToFrameInClip(existing, selStart);
				const f_cnt_t cutR = tickToFrameInClip(existing, selEnd);
				const f_cnt_t totalF = static_cast<f_cnt_t>(eb.size());
				const float gDb = existing->gainDb();
				const float pSt = existing->pitchSemitones();
				const DeclickMode dc = existing->declickMode();

				if (cutR < totalF)
				{
					auto rightBuf = AudioTools::crop(eb, cutR, totalF);
					auto* rightClip = dynamic_cast<SampleClip*>(createClip(TimePos(selEnd)));
					if (rightClip)
					{
						rightClip->setSampleBuffer(rightBuf);
						rightClip->setStartTimeOffset(TimePos(0));
						rightClip->setTakeLane(0);
						rightClip->setGainDb(gDb);
						rightClip->setPitchSemitones(pSt);
						rightClip->setDeclickMode(dc);
						rightClip->setAutoResize(false);
						rightClip->changeLength(TimePos(cEnd - selEnd));
					}
				}
				if (cutL > 0)
				{
					existing->setSampleBuffer(AudioTools::crop(eb, 0, cutL));
					existing->setAutoResize(false);
					existing->changeLength(TimePos(selStart - cStart));
				}
				else
				{
					delete existing;
				}
			}
			else if (cStart < selStart && cEnd > selStart)
			{
				// Trim right side of existing clip at selStart
				const SampleBuffer& eb = existing->sample().buffer();
				const f_cnt_t cutL = tickToFrameInClip(existing, selStart);
				if (cutL > 0)
				{
					existing->setSampleBuffer(AudioTools::crop(eb, 0, cutL));
					existing->setAutoResize(false);
					existing->changeLength(TimePos(selStart - cStart));
				}
				else
				{
					delete existing;
				}
			}
			else if (cStart < selEnd && cEnd > selEnd)
			{
				// Trim left side of existing clip at selEnd
				const SampleBuffer& eb = existing->sample().buffer();
				const f_cnt_t cutR = tickToFrameInClip(existing, selEnd);
				const f_cnt_t totalF = static_cast<f_cnt_t>(eb.size());
				if (cutR < totalF)
				{
					existing->setSampleBuffer(AudioTools::crop(eb, cutR, totalF));
					existing->setStartTimeOffset(TimePos(0));
					existing->movePosition(TimePos(selEnd));
					existing->setAutoResize(false);
					existing->changeLength(TimePos(cEnd - selEnd));
				}
				else
				{
					delete existing;
				}
			}
		}

		// 3. Insert the comped phrase onto Lane 0 at extStart (overlaps by pad ticks -> auto-crossfaded!)
		compClip = dynamic_cast<SampleClip*>(createClip(TimePos(extStart)));
		if (compClip)
		{
			compClip->setSampleBuffer(compBuf);
			compClip->setTakeLane(0);
			compClip->setGainDb(srcGainDb);
			compClip->setPitchSemitones(srcPitchSt);
			compClip->setDeclickMode(srcDeclick);
			compClip->setAutoResize(false);
			compClip->changeLength(TimePos(extEnd - extStart));
		}
	}

	if (!compClip) { return nullptr; }

	updateAutoCrossfades();
	emit takeLanesChanged();
	if (Song* song = Engine::getSong()) { song->setModified(); }

	if (syncGroup && m_compGroup > 0)
	{
		for (SampleTrack* peer : compGroupPeers())
		{
			if (peer && peer != this)
			{
				peer->compRegionFromTake(takeLane, start, end, crossfadePadTicks, false);
			}
		}
	}
	return compClip;
}

} // namespace lmms
