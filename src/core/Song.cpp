/*
 * Song.cpp - root of the model tree
 *
 * Copyright (c) 2004-2014 Tobias Doerffel <tobydox/at/users.sourceforge.net>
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

#include "Song.h"
#include <QTextStream>
#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QMessageBox>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <unordered_map>
#include <unordered_set>

#include <QMetaObject>
#include <QMutex>
#include <QMutexLocker>
#include <QPointer>

#include "AudioRecorder.h"
#include "AutomationTrack.h"
#include "AutomationTrackView.h"
#include "AutomationEditor.h"
#include "ConfigManager.h"
#include "ControllerRackView.h"
#include "ControllerConnection.h"
#include "EnvelopeAndLfoParameters.h"
#include "Mixer.h"
#include "MixerView.h"
#include "GuiApplication.h"
#include "ExportFilter.h"
#include "InstrumentTrack.h"
#include "InteractionModeManager.h"
#include "Keymap.h"
#include "LoopDeck.h"
#include "LoopStateClip.h"
#include "NotePlayHandle.h"
#include "MidiClip.h"
#include "MidiRouter.h"
#include "ModulatorRack.h"
#include "PatternEditor.h"
#include "PatternStore.h"
#include "PatternTrack.h"
#include "PianoRoll.h"
#include "ProjectJournal.h"
#include "ProjectNotes.h"
#include "FolderTrack.h"
#include "SampleTrack.h"
#include "Scale.h"
#include "SongEditor.h"
#include "PeakController.h"


namespace lmms
{

tick_t TimePos::s_ticksPerBar = DefaultTicksPerBar;

struct Song::AutomationRecordSession
{
	struct PendingPoint
	{
		QPointer<AutomatableModel> model;
		tick_t tick = 0;
		float invVal = 0.0f;
		Song::PlayMode playMode = Song::PlayMode::Song;
		int patternIndex = 0;
	};

	struct ActiveModelState
	{
		QPointer<AutomatableModel> model;
		float lastInvVal = 0.0f;
		tick_t lastSampledTick = -1;
		int64_t lastTouchMs = 0;
		bool held = false;
		bool fromMidi = false;
	};

	QMutex mutex;
	std::unordered_map<const AutomatableModel*, ActiveModelState> activeModels;
	std::vector<PendingPoint> pendingPoints;
	std::atomic<bool> flushScheduled{false};

	// Main-thread-only session tracking (cleared on Stop / Pause / Mode Off / clearProject)
	std::unordered_map<const AutomatableModel*, QPointer<AutomationClip>> activeClipByModel;
	std::unordered_map<const AutomationClip*, tick_t> lastWrittenTickByClip;
	std::unordered_set<const AutomationClip*> checkpointedClips;
	std::unordered_set<const AutomationTrack*> revealedLanes;
	std::vector<QPointer<AutomationClip>> modifiedClips;

	static int64_t nowMs()
	{
		using namespace std::chrono;
		return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
	}

	void clearMainThreadState()
	{
		activeClipByModel.clear();
		lastWrittenTickByClip.clear();
		checkpointedClips.clear();
		revealedLanes.clear();
		modifiedClips.clear();
	}
};



Song::Song() :
	TrackContainer(),
	m_globalAutomationTrack( dynamic_cast<AutomationTrack *>(
				Track::create( Track::Type::HiddenAutomation,
								this ) ) ),
	m_tempoModel( DefaultTempo, MinTempo, MaxTempo, this, tr( "Tempo" ) ),
	m_timeSigModel( this ),
	m_oldTicksPerBar( DefaultTicksPerBar ),
	m_masterVolumeModel( 100, 0, 200, this, tr( "Master volume" ) ),
	m_masterPitchModel( 0, -12, 12, this, tr( "Master pitch" ) ),
	m_nLoadingTrack( 0 ),
	m_fileName(),
	m_oldFileName(),
	m_modified( false ),
	m_loadOnLaunch( true ),
	m_recording( false ),
	m_exporting( false ),
	m_exportLoop( false ),
	m_renderBetweenMarkers( false ),
	m_playing( false ),
	m_paused( false ),
	m_savingProject( false ),
	m_loadingProject( false ),
	m_isCancelled( false ),
	m_playMode( PlayMode::None ),
	m_length( 0 ),
	m_midiClipToPlay( nullptr ),
	m_loopMidiClip( false ),
	m_loopRenderCount(1),
	m_loopRenderRemaining(1),
	m_oldAutomatedValues(),
	m_autoRecSession(std::make_unique<AutomationRecordSession>())
{
	m_tempoModel.setParamKey(QStringLiteral("bpm"));
	m_masterVolumeModel.setParamKey(QStringLiteral("mastervol"));
	m_masterPitchModel.setParamKey(QStringLiteral("masterpitch"));

	connect( &m_tempoModel, SIGNAL(dataChanged()),
			this, SLOT(setTempo()), Qt::DirectConnection );
	connect( &m_tempoModel, SIGNAL(dataUnchanged()),
			this, SLOT(setTempo()), Qt::DirectConnection );
	connect( &m_timeSigModel, SIGNAL(dataChanged()),
			this, SLOT(setTimeSignature()), Qt::DirectConnection );


	connect( Engine::audioEngine(), SIGNAL(sampleRateChanged()), this,
						SLOT(updateFramesPerTick()));

	connect( &m_masterVolumeModel, SIGNAL(dataChanged()),
			this, SLOT(masterVolumeChanged()), Qt::DirectConnection );
/*	connect( &m_masterPitchModel, SIGNAL(dataChanged()),
			this, SLOT(masterPitchChanged()));*/

	qRegisterMetaType<lmms::Note>( "lmms::Note" );
	setType( Type::Song );

	for (auto& scale : m_scales) {scale = std::make_shared<Scale>();}
	for (auto& keymap : m_keymaps) {keymap = std::make_shared<Keymap>();}

	// Aggregate the `positionJumped` signals from all the timelines into a single `playbackPositionJumped` signal for
	// other objects (sample tracks, LFOs, etc) to use.
	for (auto i = std::size_t{0}; i < static_cast<std::size_t>(PlayMode::Count); ++i)
	{
		const auto onPositionJumped = [this, playMode = static_cast<PlayMode>(i)] {
			// Only emit the signal when the song is actually playing and the active timeline jumps
			// This prevents LFOs from changing phase when the user drags the timeline while paused
			if (m_playing && m_playMode == playMode) { emit playbackPositionJumped(); }
		};

		connect(&m_timelines[i], &Timeline::positionJumped, this, onPositionJumped);
	}

	// Inform VST plugins if the user moved the play head
	connect(this, &Song::playbackPositionJumped, this, [this](){ m_vstSyncController.setPlaybackJumped(true); }, Qt::DirectConnection);
}




Song::~Song()
{
	m_playing = false;
	m_autoRecMode.store(static_cast<int>(AutomationRecordMode::Off), std::memory_order_release);
	if (m_autoRecSession)
	{
		QMutexLocker lock(&m_autoRecSession->mutex);
		m_autoRecSession->activeModels.clear();
		m_autoRecSession->pendingPoints.clear();
		m_autoRecSession->clearMainThreadState();
	}
	delete m_globalAutomationTrack;
	clearBundleExtractDir();
}

void Song::adoptBundleExtractDir(const QString& dir)
{
	if (m_bundleExtractDir == dir) { return; }
	clearBundleExtractDir();
	m_bundleExtractDir = dir;
}

void Song::clearBundleExtractDir()
{
	if (!m_bundleExtractDir.isEmpty())
	{
		QDir(m_bundleExtractDir).removeRecursively();
		m_bundleExtractDir.clear();
	}
}




void Song::masterVolumeChanged()
{
	Engine::audioEngine()->setMasterGain( m_masterVolumeModel.value() / 100.0f );
}




void Song::setTempo()
{
	Engine::audioEngine()->requestChangeInModel();
	const auto tempo = (bpm_t)m_tempoModel.value();
	PlayHandleList & playHandles = Engine::audioEngine()->playHandles();
	for (const auto& playHandle : playHandles)
	{
		auto nph = dynamic_cast<NotePlayHandle*>(playHandle);
		if( nph && !nph->isReleased() )
		{
			nph->lock();
			nph->resize( tempo );
			nph->unlock();
		}
	}
	Engine::audioEngine()->doneChangeInModel();

	Engine::updateFramesPerTick();

	m_vstSyncController.setTempo( tempo );

	emit tempoChanged( tempo );
}




void Song::setTimeSignature()
{
	TimePos::setTicksPerBar( ticksPerBar() );
	emit timeSignatureChanged( m_oldTicksPerBar, ticksPerBar() );
	emit dataChanged();
	m_oldTicksPerBar = ticksPerBar();

	m_vstSyncController.setTimeSignature(
		getTimeSigModel().getNumerator(), getTimeSigModel().getDenominator() );
}




void Song::savePlayStartPosition()
{
	getTimeline().setPlayStartPosition(getPlayPos());
}




void Song::processNextBuffer()
{
	// If nothing is playing, there is nothing to do
	if (!m_playing) { return; }

	// At the beginning of the song, we have to reset the LFOs
	if (m_playMode == PlayMode::Song && getPlayPos() == 0)
	{
		EnvelopeAndLfoParameters::instances()->reset();
	}

	TrackList trackList;
	int clipNum = -1; // The number of the clip that will be played

	// Determine the list of tracks to play and the clip number
	switch (m_playMode)
	{
		case PlayMode::Song:
			trackList = tracks();
			break;

		case PlayMode::Pattern:
			if (Engine::patternStore()->numOfPatterns() > 0)
			{
				const int overridePat = m_activePatternOverride.load(std::memory_order_acquire);
				clipNum = (overridePat >= 0 && overridePat < Engine::patternStore()->numOfPatterns())
					? overridePat
					: Engine::patternStore()->currentPattern();
				if (PatternTrack* pt = PatternTrack::findPatternTrack(clipNum))
				{
					trackList.push_back(pt);
				}
			}
			break;

		case PlayMode::MidiClip:
			if (m_midiClipToPlay)
			{
				clipNum = m_midiClipToPlay->getTrack()->getClipNum(m_midiClipToPlay);
				trackList.push_back(m_midiClipToPlay->getTrack());
			}
			break;

		default:
			return;
	}

	auto& timeline = getTimeline();

	// If the playback position is outside of the range [begin, end), move it to
	// begin and inform interested parties.
	// Returns true if the playback position was moved, else false.
	const auto enforceLoop = [this](const TimePos& begin, const TimePos& end)
	{
		if (getPlayPos() < begin || getPlayPos() >= end)
		{
			getTimeline().setTicks(begin.getTicks());
			return true;
		}
		return false;
	};

	const auto framesPerTick = std::max(1.0f, Engine::framesPerTick());
	const auto framesPerPeriod = Engine::audioEngine()->framesPerPeriod();

	f_cnt_t frameOffsetInPeriod = 0;

	// Parked Bar 1 Count-In pre-roll: hold Song timeline at recStartPos while ticking
	// audible metronome clicks, then start Song playback right on the downbeat.
	if (m_playMode == PlayMode::Song && m_recording && m_countInPreRollTicks > 0 && !m_exporting)
	{
		AudioRecorder* rec = Engine::audioEngine()->audioRecorder();
		if (!rec || !rec->isRecording())
		{
			m_countInPreRollTicks = 0;
			m_countInPreRollElapsedTicks = 0;
			m_countInPreRollFrameOffset = 0.0f;
		}
		else
		{
			while (frameOffsetInPeriod < framesPerPeriod && m_countInPreRollTicks > 0)
			{
				// Fire beat 1 immediately on tick 0 before advancing frames
				if (m_countInPreRollElapsedTicks == 0 && m_countInPreRollFrameOffset == 0.0f)
				{
					m_metronome.processTick(
						0, ticksPerBar(),
						m_timeSigModel.getNumerator(), frameOffsetInPeriod, true);
				}

				const f_cnt_t framesUntilNextPeriod = framesPerPeriod - frameOffsetInPeriod;
				const auto framesUntilNextTick = static_cast<f_cnt_t>(std::ceil(framesPerTick - m_countInPreRollFrameOffset));
				const auto framesToAdvance = std::min(framesUntilNextPeriod, std::max<f_cnt_t>(1, framesUntilNextTick));
				m_countInPreRollFrameOffset += framesToAdvance;
				frameOffsetInPeriod += framesToAdvance;

				while (m_countInPreRollFrameOffset >= framesPerTick && m_countInPreRollTicks > 0)
				{
					m_countInPreRollFrameOffset -= framesPerTick;
					++m_countInPreRollElapsedTicks;
					if (m_countInPreRollElapsedTicks >= m_countInPreRollTicks)
					{
						m_countInPreRollTicks = 0;
						m_countInPreRollElapsedTicks = 0;
						m_countInPreRollFrameOffset = 0.0f;
						timeline.setFrameOffset(0.0f);
						break;
					}
					m_metronome.processTick(
						m_countInPreRollElapsedTicks, ticksPerBar(),
						m_timeSigModel.getNumerator(), frameOffsetInPeriod, true);
				}
			}

			if (m_countInPreRollTicks > 0)
			{
				// Still inside parked count-in for the entire audio period; keep playhead parked
				return;
			}
		}
	}

	const auto loopEnabled = !m_exporting && timeline.loopEnabled();

	// Ensure playback begins within the loop if it is enabled
	if (loopEnabled) { enforceLoop(timeline.loopBegin(), timeline.loopEnd()); }

	while (frameOffsetInPeriod < framesPerPeriod)
	{
		auto frameOffsetInTick = timeline.frameOffset();

		// If a whole tick has elapsed, update the frame and tick count, and check any loops
		if (frameOffsetInTick >= framesPerTick)
		{
			// Transfer any whole ticks from the frame count to the tick count
			const auto elapsedTicks = static_cast<int>(frameOffsetInTick / framesPerTick);
			frameOffsetInTick -= elapsedTicks * framesPerTick;
			timeline.incrementTicks(elapsedTicks);
			timeline.setFrameOffset(frameOffsetInTick);

			// If we are playing a pattern track, or a MIDI clip with no loop enabled,
			// loop back to the beginning when we reach the end
			if (m_playMode == PlayMode::Pattern)
			{
				bool switchedPattern = false;
				if (m_queuedPatternIndex.load(std::memory_order_acquire) >= 0)
				{
					const int rem = m_queuedPatternRemainingTicks.fetch_sub(
						elapsedTicks, std::memory_order_acq_rel) - elapsedTicks;
					if (rem <= 0)
					{
						const int nextPat = m_queuedPatternIndex.exchange(-1, std::memory_order_acq_rel);
						if (nextPat >= 0 && nextPat < Engine::patternStore()->numOfPatterns())
						{
							m_activePatternOverride.store(nextPat, std::memory_order_release);
							timeline.setTicks(0);
							clipNum = nextPat;
							trackList.clear();
							if (PatternTrack* pt = PatternTrack::findPatternTrack(nextPat))
							{
								trackList.push_back(pt);
							}
							switchedPattern = true;
							QMetaObject::invokeMethod(this, [this, nextPat]() {
								Engine::patternStore()->setCurrentPattern(nextPat);
								int expected = nextPat;
								m_activePatternOverride.compare_exchange_strong(
									expected, -1, std::memory_order_acq_rel);
								emit queuedPatternChanged(-1);
							}, Qt::QueuedConnection);
						}
					}
				}
				if (!switchedPattern)
				{
					const bar_t patBars = std::max<bar_t>(1, Engine::patternStore()->lengthOfPattern(clipNum));
					enforceLoop(TimePos{0}, TimePos{patBars, 0});
				}
			}
			else if (m_playMode == PlayMode::MidiClip && m_loopMidiClip && !loopEnabled)
			{
				enforceLoop(-m_midiClipToPlay->startTimeOffset(), m_midiClipToPlay->length() - m_midiClipToPlay->startTimeOffset());
			}

			// Handle loop points, and inform VST plugins of the loop status
			if (loopEnabled || (m_loopRenderRemaining > 1 && getPlayPos() >= timeline.loopBegin()))
			{
				m_vstSyncController.startCycle(
					timeline.loopBegin().getTicks(), timeline.loopEnd().getTicks());

				// Loop if necessary, and decrement the remaining loops if we did
				const bool didLoopWrap = enforceLoop(timeline.loopBegin(), timeline.loopEnd());
				if (didLoopWrap && m_loopRenderRemaining > 1)
				{
					m_loopRenderRemaining--;
				}
				if (didLoopWrap && m_playMode == PlayMode::Song && m_recording)
				{
					if (AudioRecorder* rec = Engine::audioEngine()->audioRecorder(); rec && rec->isRecording())
					{
						rec->notifyLoopWrapRT(timeline.loopBegin().getTicks());
					}
				}
			}
			else
			{
				m_vstSyncController.stopCycle();
			}

			// Lock-free RT punch-in/out tick tracking during live audio recording
			if (m_playMode == PlayMode::Song && m_recording)
			{
				if (AudioRecorder* rec = Engine::audioEngine()->audioRecorder(); rec && rec->isRecording())
				{
					rec->updateTransportTickRT(getPlayPos().getTicks());
				}
			}
		}

		const f_cnt_t framesUntilNextPeriod = framesPerPeriod - frameOffsetInPeriod;
		const auto framesUntilNextTick = static_cast<f_cnt_t>(std::ceil(std::max(0.0f, framesPerTick - frameOffsetInTick)));

		// We want to proceed to the next buffer or tick, whichever is closer (always >= 1 frame)
		const auto framesToPlay = std::min(framesUntilNextPeriod, std::max<f_cnt_t>(1, framesUntilNextTick));

		if (frameOffsetInPeriod == 0)
		{
			// First frame of buffer: update VST sync position.
			// This must be done after we've corrected the frame/tick count,
			// but before actually playing any frames.
			m_vstSyncController.setAbsolutePosition(getPlayPos().getTicks()
				+ timeline.frameOffset() / static_cast<double>(framesPerTick));
			m_vstSyncController.update();
		}

		if (static_cast<f_cnt_t>(frameOffsetInTick) == 0)
		{
			// First frame of tick: process automation and play tracks
			processAutomations(trackList, getPlayPos(), framesToPlay);
			processMetronome(frameOffsetInPeriod);

			for (const auto track : trackList)
			{
				if (track)
				{
					track->play(getPlayPos(), framesToPlay, frameOffsetInPeriod, clipNum);
				}
			}
		}

		if (m_playMode == PlayMode::Song && m_loopStateTrackCount.load(std::memory_order_relaxed) > 0)
		{
			collectLoopStateSlicesRT(
				trackList,
				getPlayPos().getTicks(),
				frameOffsetInTick,
				framesPerTick,
				frameOffsetInPeriod,
				framesToPlay);
		}

		// Update frame counters
		frameOffsetInPeriod += framesToPlay;
		frameOffsetInTick += framesToPlay;
		timeline.setFrameOffset(frameOffsetInTick);
	}

	// Reset the jumped state after processing this buffer, since presumably it has now been handled.
	m_vstSyncController.setPlaybackJumped(false);
}

void Song::updateLoopStateSoloState()
{
	bool anySolo = false;
	if (m_loopStateTrackCount.load(std::memory_order_relaxed) > 0)
	{
		for (const Track* t : tracks())
		{
			if (t && t->type() == Track::Type::LoopState && t->isSolo())
			{
				anySolo = true;
				break;
			}
		}
	}
	m_hasSoloedLoopStateTrack.store(anySolo, std::memory_order_relaxed);
}

void Song::collectLoopStateSlicesRT(
	const TrackList& tracks,
	tick_t tickPos,
	float frameOffsetInTick,
	float framesPerTick,
	f_cnt_t frameOffsetInPeriod,
	f_cnt_t framesToPlay) noexcept
{
	auto* ae = Engine::audioEngine();
	auto* deck = ae ? ae->loopDeck() : nullptr;
	if (!deck || framesToPlay <= 0 || framesPerTick <= 0.0f) { return; }

	const double fpt = static_cast<double>(framesPerTick);
	const double segStartTick = static_cast<double>(tickPos) + static_cast<double>(frameOffsetInTick) / fpt;
	const double segEndTick = segStartTick + static_cast<double>(framesToPlay) / fpt;
	const int sigNum = std::max(1, m_timeSigModel.getNumerator());
	const double ticksPerBeat = std::max<double>(1.0,
		static_cast<double>(TimePos::ticksPerBar(m_timeSigModel)) / static_cast<double>(sigNum));

	for (Track* track : tracks)
	{
		if (!track || track->type() != Track::Type::LoopState || track->isMuted()) { continue; }

		// Find the latest-starting unmuted LoopStateClip overlapping [segStartTick, segEndTick)
		const LoopStateClip* activeClip = nullptr;
		double activeStartTick = -1.0;
		for (Clip* c : track->getClips())
		{
			if (!c || c->isMuted()) { continue; }
			const double cStart = static_cast<double>(c->startPosition().getTicks());
			const double cEnd = static_cast<double>(c->endPosition().getTicks());
			if (cEnd <= segStartTick || cStart >= segEndTick) { continue; }
			if (!activeClip || cStart >= activeStartTick)
			{
				activeClip = static_cast<const LoopStateClip*>(c);
				activeStartTick = cStart;
			}
		}
		if (!activeClip || activeClip->stateId() == 0) { continue; }

		const double cStart = static_cast<double>(activeClip->startPosition().getTicks());
		const double cEnd = static_cast<double>(activeClip->endPosition().getTicks());
		const double ovStart = std::max(segStartTick, cStart);
		const double ovEnd = std::min(segEndTick, cEnd);
		if (ovEnd <= ovStart + 1e-6) { continue; }

		const f_cnt_t f0 = std::clamp<f_cnt_t>(
			frameOffsetInPeriod + static_cast<f_cnt_t>(std::floor((ovStart - segStartTick) * fpt)),
			frameOffsetInPeriod,
			frameOffsetInPeriod + framesToPlay);
		const f_cnt_t f1 = std::clamp<f_cnt_t>(
			frameOffsetInPeriod + static_cast<f_cnt_t>(std::ceil((ovEnd - segStartTick) * fpt)),
			f0,
			frameOffsetInPeriod + framesToPlay);
		if (f1 <= f0) { continue; }

		const double cOff = static_cast<double>(activeClip->startTimeOffset().getTicks());
		TimelineSlice slice;
		slice.stateId = activeClip->stateId();
		slice.clipTag = activeClip->clipTag();
		// LMMS/OpenLoops convention: left-trimming/knife-splitting sets negative startTimeOffset,
		// so clip-internal position is (songTick - clipStart - startTimeOffset).
		slice.startBeat = std::max(0.0, (ovStart - cStart - cOff) / ticksPerBeat);
		slice.endBeat = std::max(slice.startBeat, (ovEnd - cStart - cOff) / ticksPerBeat);
		slice.frameStart = f0;
		slice.frameCount = f1 - f0;
		slice.clipStartAgeFrames = std::max(0.0, (ovStart - cStart) * fpt);
		slice.clipEndRemFrames = std::max(0.0, (cEnd - ovEnd) * fpt);
		deck->addTimelineSliceRT(slice);
		if (!m_exporting && ae->audioRecorder())
		{
			ae->audioRecorder()->recordFlowTagSliceRT(
				slice.clipTag,
				slice.stateId,
				static_cast<tick_t>(std::llround(ovStart)),
				static_cast<tick_t>(std::llround(ovEnd)));
		}
	}
}

void Song::removeOldAutomatedValue(AutomatableModel* am)
{
	// Get rid of object inside Song.m_oldAutomatedValues #8571
	m_oldAutomatedValues.remove(am);
}

void Song::processAutomations(const TrackList &tracklist, TimePos timeStart, f_cnt_t)
{
	AutomatedValueMap values;

	QSet<const AutomatableModel*> recordedModels;

	TrackContainer* container = this;
	int clipNum = -1;

	switch (m_playMode)
	{
	case PlayMode::Song:
		break;
	case PlayMode::Pattern:
	{
		if (tracklist.empty()) { return; }
		auto patternTrack = dynamic_cast<PatternTrack*>(tracklist.at(0));
		if (!patternTrack) { return; }
		container = Engine::patternStore();
		clipNum = patternTrack->patternIndex();
	}
		break;
	default:
		return;
	}

	values = container->automatedValuesAt(timeStart, clipNum);
	const TrackList& tracks = container->tracks();

	Track::clipVector clips;
	for (Track* track : tracks)
	{
		if (track->type() == Track::Type::Automation)
		{
			if (clipNum >= 0)
			{
				if (clipNum < track->numOfClips())
				{
					clips.push_back(track->getClip(clipNum));
				}
			}
			else
			{
				track->getClipsInRange(clips, 0, timeStart);
			}
		}
	}

	// Process legacy per-clip recording (now works in both Song and Pattern modes)
	const tick_t patLenTicks = (clipNum >= 0)
		? std::max<tick_t>(1, Engine::patternStore()->lengthOfPattern(clipNum) * TimePos::ticksPerBar())
		: 0;
	for (Clip* clip : clips)
	{
		auto p = dynamic_cast<AutomationClip *>(clip);
		if (!p || !p->isRecording()) { continue; }
		TimePos relTime = (clipNum >= 0)
			? TimePos(((timeStart.getTicks() % patLenTicks) + patLenTicks) % patLenTicks)
			: TimePos(timeStart - p->startPosition());
		if (relTime >= 0 && relTime < p->length())
		{
			const AutomatableModel* recordedModel = p->firstObject();
			p->recordValue(relTime, recordedModel->inverseScaledValue(recordedModel->value<float>()));
			recordedModels << recordedModel;
		}
	}

	// Process live Touch/Latch automation recording (zero overhead when mode == Off)
	const AutomationRecordMode recMode = automationRecordMode();
	if (recMode != AutomationRecordMode::Off && m_playing && !m_exporting && m_autoRecSession)
	{
		bool shouldScheduleFlush = false;
		const int64_t nowMs = AutomationRecordSession::nowMs();
		const tick_t sampleTick = (clipNum >= 0 && patLenTicks > 0)
			? (((timeStart.getTicks() % patLenTicks) + patLenTicks) % patLenTicks)
			: timeStart.getTicks();

		{
			QMutexLocker lock(&m_autoRecSession->mutex);
			for (auto it = m_autoRecSession->activeModels.begin(); it != m_autoRecSession->activeModels.end(); )
			{
				auto& state = it->second;
				AutomatableModel* m = state.model.data();
				if (!m)
				{
					it = m_autoRecSession->activeModels.erase(it);
					continue;
				}

				if (recMode == AutomationRecordMode::Touch && !state.held && (nowMs - state.lastTouchMs) > 300)
				{
					it = m_autoRecSession->activeModels.erase(it);
					continue;
				}

				recordedModels << m;

				const float rawLive = (state.fromMidi && m->controllerConnection())
					? m->controllerValue(0)
					: m->baseValue<float>();
				const float invVal = m->inverseScaledValue(rawLive);
				const bool valChanged = std::fabs(invVal - state.lastInvVal) > 1e-4f * std::max(1.0f, m->range());
				const bool tickAdvanced = (state.lastSampledTick < 0)
					|| (sampleTick != state.lastSampledTick && (valChanged || std::abs(sampleTick - state.lastSampledTick) >= 12));

				if (tickAdvanced)
				{
					state.lastInvVal = invVal;
					state.lastSampledTick = sampleTick;
					m_autoRecSession->pendingPoints.push_back({
						state.model,
						sampleTick,
						invVal,
						m_playMode,
						(clipNum >= 0) ? clipNum : 0
					});
					shouldScheduleFlush = true;
				}
				++it;
			}
		}

		if (shouldScheduleFlush && !m_autoRecSession->flushScheduled.exchange(true, std::memory_order_acq_rel))
		{
			QMetaObject::invokeMethod(this, "flushPendingAutomationPoints", Qt::QueuedConnection);
		}
	}

	// Checks if an automated model stopped being automated by automation clip
	// so we can move the control back to any connected controller again
	for (auto it = m_oldAutomatedValues.begin(); it != m_oldAutomatedValues.end(); it++)
	{
		AutomatableModel * am = it.key();
		if (!values.contains(am))
		{
			am->setUseControllerValue(true);
		}
	}
	m_oldAutomatedValues = values;

	// Apply values
	for (auto it = values.begin(); it != values.end(); it++)
	{
		AutomatableModel* model = it.key();
		bool isRecording = recordedModels.contains(model);
		model->setUseControllerValue(isRecording);

		if (!isRecording)
		{
			/* TODO
			 * Remove scaleValue() from here when automation editor's
			 * Y axis can be set to logarithmic, and automation clips store
			 * the actual values, and not the invertedScaledValue.
			 */
			model->setValue(model->scaledValue(it.value()), true);
		}
	}
}


void Song::setAutomationRecordMode(AutomationRecordMode mode)
{
	const int prev = m_autoRecMode.exchange(static_cast<int>(mode), std::memory_order_acq_rel);
	if (mode != AutomationRecordMode::Off)
	{
		m_lastActiveAutoRecMode = mode;
	}
	if (prev == static_cast<int>(mode))
	{
		return;
	}
	if (mode == AutomationRecordMode::Off)
	{
		finishAutomationRecordingSession();
	}
	emit automationRecordModeChanged(static_cast<int>(mode));
}


void Song::toggleAutomationRecord()
{
	if (isAutomationRecordEnabled())
	{
		setAutomationRecordMode(AutomationRecordMode::Off);
	}
	else
	{
		setAutomationRecordMode(m_lastActiveAutoRecMode == AutomationRecordMode::Off
			? AutomationRecordMode::Latch
			: m_lastActiveAutoRecMode);
	}
}


void Song::recordLiveAutomationTouch(AutomatableModel* model, float rawValue, bool fromMidiController)
{
	if (!model || !m_autoRecSession || !isAutomationRecordingActive())
	{
		return;
	}

	if (fromMidiController)
	{
		model->setUseControllerValue(true);
	}

	const PlayMode mode = m_playMode;
	int patIdx = 0;
	tick_t tick = getPlayPos(mode).getTicks();
	if (mode == PlayMode::Pattern)
	{
		auto* ps = Engine::patternStore();
		patIdx = ps ? ps->currentPattern() : 0;
		const tick_t patLen = ps ? std::max<tick_t>(1, ps->lengthOfPattern(patIdx) * TimePos::ticksPerBar()) : TimePos::ticksPerBar();
		tick = ((tick % patLen) + patLen) % patLen;
	}

	const float invVal = model->inverseScaledValue(rawValue);
	const int64_t nowMs = AutomationRecordSession::nowMs();

	{
		QMutexLocker lock(&m_autoRecSession->mutex);
		auto& state = m_autoRecSession->activeModels[model];
		state.model = model;
		state.lastInvVal = invVal;
		state.lastSampledTick = tick;
		state.lastTouchMs = nowMs;
		if (fromMidiController)
		{
			state.fromMidi = true;
		}
		m_autoRecSession->pendingPoints.push_back({
			QPointer<AutomatableModel>(model),
			tick,
			invVal,
			mode,
			patIdx
		});
	}

	if (!m_autoRecSession->flushScheduled.exchange(true, std::memory_order_acq_rel))
	{
		QMetaObject::invokeMethod(this, "flushPendingAutomationPoints", Qt::QueuedConnection);
	}
}


void Song::setAutomationModelHeld(AutomatableModel* model, bool held)
{
	if (!model || !m_autoRecSession) { return; }

	bool shouldFlushRelease = false;
	{
		QMutexLocker lock(&m_autoRecSession->mutex);
		auto it = m_autoRecSession->activeModels.find(model);
		if (held)
		{
			auto& state = m_autoRecSession->activeModels[model];
			state.model = model;
			state.held = true;
			state.lastTouchMs = AutomationRecordSession::nowMs();
		}
		else if (it != m_autoRecSession->activeModels.end())
		{
			it->second.held = false;
			if (automationRecordMode() == AutomationRecordMode::Touch)
			{
				// Write final release value then release control back to existing automation
				if (isAutomationRecordingActive())
				{
					const PlayMode mode = m_playMode;
					int patIdx = 0;
					tick_t tick = getPlayPos(mode).getTicks();
					if (mode == PlayMode::Pattern)
					{
						auto* ps = Engine::patternStore();
						patIdx = ps ? ps->currentPattern() : 0;
						const tick_t patLen = ps ? std::max<tick_t>(1, ps->lengthOfPattern(patIdx) * TimePos::ticksPerBar()) : TimePos::ticksPerBar();
						tick = ((tick % patLen) + patLen) % patLen;
					}
					const float invVal = model->inverseScaledValue(model->baseValue<float>());
					m_autoRecSession->pendingPoints.push_back({
						QPointer<AutomatableModel>(model),
						tick,
						invVal,
						mode,
						patIdx
					});
					shouldFlushRelease = true;
				}
				m_autoRecSession->activeModels.erase(it);
			}
		}
	}

	if (shouldFlushRelease && !m_autoRecSession->flushScheduled.exchange(true, std::memory_order_acq_rel))
	{
		QMetaObject::invokeMethod(this, "flushPendingAutomationPoints", Qt::QueuedConnection);
	}
}


void Song::flushPendingAutomationPoints()
{
	if (!m_autoRecSession) { return; }
	m_autoRecSession->flushScheduled.store(false, std::memory_order_release);

	std::vector<AutomationRecordSession::PendingPoint> batch;
	{
		QMutexLocker lock(&m_autoRecSession->mutex);
		batch.swap(m_autoRecSession->pendingPoints);
	}
	if (batch.empty()) { return; }

	bool anyModified = false;
	for (const auto& pt : batch)
	{
		AutomatableModel* model = pt.model.data();
		if (!model) { continue; }

		const bool isPattern = (pt.playMode == PlayMode::Pattern);
		TrackContainer* targetContainer = isPattern
			? static_cast<TrackContainer*>(Engine::patternStore())
			: static_cast<TrackContainer*>(this);
		if (!targetContainer) { continue; }

		Track* detectedOwner = AutomationClip::findOwnerTrackForModel(model);
		Track* owner = (detectedOwner && detectedOwner->trackContainer() == targetContainer)
			? detectedOwner
			: nullptr;

		AutomationTrack* lane = AutomationClip::ensureAutomationLaneForModel(
			model, owner, false, TimePos(0), TimePos(4, 0), targetContainer);
		if (!lane) { continue; }

		if (m_autoRecSession->revealedLanes.insert(lane).second)
		{
			if (owner) { owner->setAutomationLanesExpanded(true); }
			if (gui::getGUI() != nullptr)
			{
				gui::AutomationTrackView::revealAutomationLane(lane);
			}
		}

		AutomationClip* targetClip = nullptr;
		tick_t relTick = 0;

		if (isPattern)
		{
			auto* ps = Engine::patternStore();
			const int numPats = std::max(1, ps->numOfPatterns());
			if (lane->numOfClips() < numPats)
			{
				lane->createClipsForPattern(numPats - 1);
			}
			const int patIdx = std::clamp(pt.patternIndex, 0, std::max(0, lane->numOfClips() - 1));
			targetClip = dynamic_cast<AutomationClip*>(lane->getClip(patIdx));
			if (targetClip)
			{
				const tick_t patLen = std::max<tick_t>(1, ps->lengthOfPattern(patIdx) * TimePos::ticksPerBar());
				targetClip->setProgressionType(AutomationClip::ProgressionType::Linear);
				targetClip->addObject(model, false);
				if (targetClip->length() < patLen)
				{
					targetClip->changeLength(TimePos(patLen));
				}
				relTick = std::clamp<tick_t>(pt.tick, 0, patLen);
			}
		}
		else
		{
			// Song mode: reuse active recording clip for this model or an existing overlapping clip
			auto activeIt = m_autoRecSession->activeClipByModel.find(model);
			if (activeIt != m_autoRecSession->activeClipByModel.end() && activeIt->second)
			{
				AutomationClip* c = activeIt->second.data();
				if (c->getTrack() == lane
					&& pt.tick >= c->startPosition().getTicks()
					&& pt.tick <= c->endPosition().getTicks() + TimePos::ticksPerBar() * 2)
				{
					targetClip = c;
				}
			}

			if (!targetClip)
			{
				for (Clip* c : lane->getClips())
				{
					auto* ac = dynamic_cast<AutomationClip*>(c);
					if (!ac) { continue; }
					if (pt.tick >= ac->startPosition().getTicks() && pt.tick <= ac->endPosition().getTicks())
					{
						targetClip = ac;
						break;
					}
				}
			}

			if (!targetClip)
			{
				const TimePos clipStart = TimePos(pt.tick).toAbsoluteBar();
				targetClip = dynamic_cast<AutomationClip*>(lane->createClip(clipStart));
				if (targetClip)
				{
					targetClip->clear();
					targetClip->setProgressionType(AutomationClip::ProgressionType::Linear);
					targetClip->addObject(model, false);
					targetClip->setName(lane->name());
					targetClip->setAutoResize(false);
					const tick_t neededLen = std::max<tick_t>(
						TimePos::ticksPerBar(),
						TimePos(pt.tick - clipStart.getTicks() + 1).nextFullBar() * TimePos::ticksPerBar());
					targetClip->changeLength(TimePos(neededLen));
				}
			}

			if (targetClip)
			{
				targetClip->setProgressionType(AutomationClip::ProgressionType::Linear);
				targetClip->addObject(model, false);
				const tick_t clipStartTick = targetClip->startPosition().getTicks();
				relTick = std::max<tick_t>(0, pt.tick - clipStartTick);
				if (relTick >= targetClip->length().getTicks())
				{
					const tick_t grown = std::max<tick_t>(
						TimePos::ticksPerBar(),
						TimePos(relTick + 1).nextFullBar() * TimePos::ticksPerBar());
					targetClip->changeLength(TimePos(grown));
				}
				m_autoRecSession->activeClipByModel[model] = targetClip;
			}
		}

		if (!targetClip) { continue; }

		// Single Undo checkpoint per clip per recording pass
		if (m_autoRecSession->checkpointedClips.insert(targetClip).second)
		{
			targetClip->addJournalCheckPoint();
			m_autoRecSession->modifiedClips.push_back(targetClip);
		}

		// Overwrite sweep: remove stale nodes strictly between lastWrittenTick and relTick
		const tick_t adjustedRelTick = std::max<tick_t>(0, relTick - targetClip->startTimeOffset().getTicks());
		auto lastIt = m_autoRecSession->lastWrittenTickByClip.find(targetClip);
		if (lastIt != m_autoRecSession->lastWrittenTickByClip.end())
		{
			const tick_t prevTick = lastIt->second;
			if (adjustedRelTick > prevTick && (adjustedRelTick - prevTick) <= TimePos::ticksPerBar() * 2)
			{
				std::vector<int> staleTicks;
				for (auto mapIt = targetClip->getTimeMap().constBegin(); mapIt != targetClip->getTimeMap().constEnd(); ++mapIt)
				{
					const int t = mapIt.key();
					if (t > prevTick && t < adjustedRelTick)
					{
						staleTicks.push_back(t);
					}
				}
				if (!staleTicks.empty())
				{
					targetClip->deleteNodes(staleTicks);
				}
			}
		}

		targetClip->putValue(TimePos(adjustedRelTick), pt.invVal, false, true);
		m_autoRecSession->lastWrittenTickByClip[targetClip] = adjustedRelTick;
		anyModified = true;
	}

	if (anyModified)
	{
		setModified();
	}
}


void Song::finishAutomationRecordingSession()
{
	if (!m_autoRecSession) { return; }

	flushPendingAutomationPoints();

	{
		QMutexLocker lock(&m_autoRecSession->mutex);
		for (auto& [ptr, state] : m_autoRecSession->activeModels)
		{
			if (AutomatableModel* m = state.model.data())
			{
				m->setUseControllerValue(true);
			}
		}
		m_autoRecSession->activeModels.clear();
		m_autoRecSession->pendingPoints.clear();
	}

	// Gently simplify recorded curves so dense raw points become crisp editable nodes
	for (auto& clipPtr : m_autoRecSession->modifiedClips)
	{
		if (AutomationClip* clip = clipPtr.data())
		{
			if (clip->getTimeMap().size() >= 4)
			{
				clip->simplifyNodes(0.008f);
			}
		}
	}

	m_autoRecSession->clearMainThreadState();
}

void Song::setMetronomeActive(bool active)
{
	const bool prev = m_metronome.active();
	m_metronome.setActive(active);
	if (auto* ae = Engine::audioEngine(); ae && ae->loopDeck())
	{
		ae->loopDeck()->syncMetronomeFromSong(active);
	}
	if (prev != active)
	{
		emit metronomeChanged(active);
	}
}

void Song::processMetronome(size_t bufferOffset)
{
	const auto currentPlayMode = playMode();
	const auto supported = currentPlayMode == PlayMode::MidiClip
		|| currentPlayMode == PlayMode::Song
		|| currentPlayMode == PlayMode::Pattern;

	if (!supported || m_exporting) { return; }

	bool forceCountInClick = false;
	if (m_recording && currentPlayMode == PlayMode::Song)
	{
		if (m_countInEndTick >= 0)
		{
			if (currentTick() < m_countInEndTick)
			{
				forceCountInClick = true;
			}
			else
			{
				m_countInEndTick = -1;
			}
		}
		if (!forceCountInClick)
		{
			if (AudioRecorder* rec = Engine::audioEngine()->audioRecorder())
			{
				forceCountInClick = rec->isWaitingForPunchIn();
			}
		}
	}

	m_metronome.processTick(currentTick(), ticksPerBar(), m_timeSigModel.getNumerator(), bufferOffset, forceCountInClick);
}

void Song::setModified(bool value)
{
	if( !m_loadingProject && m_modified != value)
	{
		m_modified = value;
		emit modified();
	}
}

bool Song::isExportDone() const
{
	return !isExporting() || getPlayPos() >= m_exportSongEnd;
}

int Song::getExportProgress() const
{
	TimePos pos = getPlayPos();
    
	if (pos >= m_exportSongEnd)
	{
		return 100;
	}
	else if (pos <= m_exportSongBegin)
	{
		return 0;
	}
	else if (pos >= m_exportLoopEnd)
	{
		pos = (m_exportLoopBegin-m_exportSongBegin) + (m_exportLoopEnd - m_exportLoopBegin) *
			m_loopRenderCount + (pos - m_exportLoopEnd);
	}
	else if ( pos >= m_exportLoopBegin )
	{
		pos = (m_exportLoopBegin-m_exportSongBegin) + ((m_exportLoopEnd - m_exportLoopBegin) *
			(m_loopRenderCount - m_loopRenderRemaining)) + (pos - m_exportLoopBegin);
	}
	else
	{
		pos = (pos - m_exportSongBegin);
	}

	return (float)pos/(float)m_exportEffectiveLength*100.0f;
}

void Song::playSong()
{
	m_recording = false;
	m_countInPreRollTicks = 0;
	m_countInPreRollElapsedTicks = 0;
	m_countInPreRollFrameOffset = 0.0f;
	m_countInEndTick = -1;
	m_activePatternOverride.store(-1, std::memory_order_release);
	if (m_queuedPatternIndex.exchange(-1, std::memory_order_acq_rel) >= 0)
	{
		emit queuedPatternChanged(-1);
	}

	if( isStopped() == false )
	{
		stop();
	}
	if (auto* ae = Engine::audioEngine(); ae && ae->loopDeck())
	{
		ae->loopDeck()->stopAllLoops();
	}

	m_metronome.preloadSamples();

	m_playMode = PlayMode::Song;
	m_playing = true;
	m_paused = false;

	m_vstSyncController.setPlaybackState( true );

	savePlayStartPosition();

	emit playbackStateChanged();
}




void Song::record()
{
	playAndRecord();
}




void Song::playAndRecord()
{
	if (!isStopped())
	{
		stop();
	}
	if (auto* ae = Engine::audioEngine(); ae && ae->loopDeck())
	{
		ae->loopDeck()->stopAllLoops();
	}

	m_metronome.preloadSamples();

	// Find an armed SampleTrack, or automatically create and arm one for seamless playlist audio recording.
	SampleTrack* armedTrack = nullptr;
	int sampleTrackCount = 0;
	for (Track* t : tracks())
	{
		if (auto* st = dynamic_cast<SampleTrack*>(t))
		{
			++sampleTrackCount;
			if (!armedTrack && st->isRecordArmed())
			{
				armedTrack = st;
			}
		}
	}

	if (!armedTrack)
	{
		armedTrack = dynamic_cast<SampleTrack*>(Track::create(Track::Type::Sample, this));
		if (armedTrack)
		{
			armedTrack->setName(tr("Audio Rec %1").arg(sampleTrackCount + 1));
			armedTrack->setRecordArmed(true);
		}
	}

	const TimePos recStartPos = getPlayPos(PlayMode::Song);
	TimePos clipStartPos = recStartPos;
	AudioRecorder* rec = Engine::audioEngine()->audioRecorder();
	const auto& timeline = getTimeline(PlayMode::Song);
	const bool loopOn = timeline.loopEnabled();
	const int ciBars = rec ? rec->countInBars() : 0;

	bool armPunch = false;
	tick_t punchIn = 0;
	tick_t punchOut = 0;
	tick_t preRollHoldTicks = 0;
	tick_t countInEndTick = -1;

	if (rec && rec->isPunchInOutEnabled())
	{
		// Use explicit punch range if valid, else default to Song loop markers [loopBegin, loopEnd)
		const tick_t cfgIn = rec->punchInPos().getTicks();
		const tick_t cfgOut = rec->punchOutPos().getTicks();
		if (cfgOut > cfgIn && cfgIn >= 0)
		{
			punchIn = cfgIn;
			punchOut = cfgOut;
		}
		else if (timeline.loopEnd().getTicks() > timeline.loopBegin().getTicks())
		{
			punchIn = timeline.loopBegin().getTicks();
			punchOut = timeline.loopEnd().getTicks();
		}

		if (punchOut > punchIn)
		{
			armPunch = true;
			clipStartPos = TimePos(punchIn);
			if (recStartPos.getTicks() >= punchIn)
			{
				// Roll back playhead by countInBars (if set) for natural pre-roll before punch-in
				const tick_t preRoll = ciBars > 0 ? static_cast<tick_t>(ciBars) * TimePos::ticksPerBar() : 0;
				const tick_t targetTick = std::max<tick_t>(0, punchIn - preRoll);
				setPlayPos(targetTick, PlayMode::Song);
			}
		}
	}

	if (!armPunch && ciBars > 0)
	{
		const tick_t ciTicks = static_cast<tick_t>(ciBars) * TimePos::ticksPerBar();
		if (recStartPos.getTicks() >= ciTicks)
		{
			// True backing-track pre-roll: roll playhead back by ciBars so recording punches in right at recStartPos
			setPlayPos(recStartPos.getTicks() - ciTicks, PlayMode::Song);
			clipStartPos = recStartPos;
			countInEndTick = recStartPos.getTicks();
		}
		else
		{
			// Near song start (e.g., Bar 1): hold playhead parked at recStartPos during audible count-in
			// so playback and recording begin together and the recorded clip lands right on Bar 1.
			clipStartPos = recStartPos;
			preRollHoldTicks = ciTicks;
		}
	}

	// Start AudioRecorder BEFORE enabling Song playback so rec->isRecording() is already true
	// on the very first RT audio period (preventing processNextBuffer() from wiping m_countInPreRollTicks).
	bool recorderStarted = false;
	if (rec && !rec->isRecording())
	{
		if (armPunch)
		{
			// Punch window itself gates capture at punchIn -> suppress timer count-in so audio starts sample-accurately on punchIn
			const int savedCi = rec->countInBars();
			rec->setCountInBars(0);
			recorderStarted = rec->startRecording(armedTrack, clipStartPos, Engine::audioEngine()->inputSampleRate());
			rec->setCountInBars(savedCi);
			if (recorderStarted)
			{
				rec->armPunchWindow(punchIn, punchOut, !loopOn, getPlayPos(PlayMode::Song).getTicks());
			}
		}
		else
		{
			recorderStarted = rec->startRecording(armedTrack, clipStartPos, Engine::audioEngine()->inputSampleRate());
		}
	}
	else if (rec && rec->isRecording())
	{
		recorderStarted = true;
	}

	// Atomically publish playback + count-in state with respect to the RT audio thread
	Engine::audioEngine()->requestChangeInModel();
	m_playMode = PlayMode::Song;
	m_recording = recorderStarted;
	m_countInPreRollTicks = recorderStarted ? preRollHoldTicks : 0;
	m_countInPreRollElapsedTicks = 0;
	m_countInPreRollFrameOffset = 0.0f;
	m_countInEndTick = recorderStarted ? countInEndTick : -1;
	m_paused = false;
	m_playing = true;
	Engine::audioEngine()->doneChangeInModel();

	m_vstSyncController.setPlaybackState(true);
	savePlayStartPosition();
	emit playbackStateChanged();
}

void Song::clearRecordingFlag()
{
	if (!m_recording) { return; }
	m_recording = false;
	emit playbackStateChanged();
}




void Song::playPattern()
{
	if( isStopped() == false )
	{
		stop();
	}
	if (auto* ae = Engine::audioEngine(); ae && ae->loopDeck())
	{
		ae->loopDeck()->stopAllLoops();
	}

	m_playMode = PlayMode::Pattern;
	m_playing = true;
	m_paused = false;

	m_vstSyncController.setPlaybackState( true );

	savePlayStartPosition();

	emit playbackStateChanged();
}

void Song::queuePattern(int patternIndex, int quantizeTicks)
{
	auto* ps = Engine::patternStore();
	if (!ps || patternIndex < 0 || patternIndex >= ps->numOfPatterns())
	{
		return;
	}

	// Switch immediately if requested or if we are not actively playing in Pattern mode.
	if (quantizeTicks < 0 || !m_playing || m_playMode != PlayMode::Pattern)
	{
		m_activePatternOverride.store(-1, std::memory_order_release);
		const bool hadQueued = (m_queuedPatternIndex.exchange(-1, std::memory_order_acq_rel) >= 0);
		ps->setCurrentPattern(patternIndex);
		if (m_playing && m_playMode == PlayMode::Pattern)
		{
			getTimeline(PlayMode::Pattern).setTicks(0);
		}
		if (hadQueued)
		{
			emit queuedPatternChanged(-1);
		}
		return;
	}

	const int ticksPerBar = std::max(1, TimePos::ticksPerBar());
	const int curPat = (m_activePatternOverride.load(std::memory_order_acquire) >= 0)
		? m_activePatternOverride.load(std::memory_order_acquire)
		: ps->currentPattern();
	const int patLenTicks = std::max(ticksPerBar, static_cast<int>(ps->lengthOfPattern(curPat)) * ticksPerBar);
	const int curTick = std::max(0, static_cast<int>(getPlayPos(PlayMode::Pattern).getTicks()));

	int remaining = patLenTicks - (curTick % patLenTicks);
	if (quantizeTicks > 0)
	{
		remaining = quantizeTicks - (curTick % quantizeTicks);
	}
	if (remaining <= 0)
	{
		remaining = (quantizeTicks > 0) ? quantizeTicks : patLenTicks;
	}

	m_queuedPatternRemainingTicks.store(remaining, std::memory_order_relaxed);
	m_queuedPatternIndex.store(patternIndex, std::memory_order_release);
	emit queuedPatternChanged(patternIndex);
}

void Song::cancelQueuedPattern()
{
	if (m_queuedPatternIndex.exchange(-1, std::memory_order_acq_rel) >= 0)
	{
		emit queuedPatternChanged(-1);
	}
}




void Song::playMidiClip( const MidiClip* midiClipToPlay, bool loop )
{
	if( isStopped() == false )
	{
		stop();
	}

	m_midiClipToPlay = midiClipToPlay;
	m_loopMidiClip = loop;

	if( m_midiClipToPlay != nullptr )
	{
		m_playMode = PlayMode::MidiClip;
		m_playing = true;
		m_paused = false;
	}

	savePlayStartPosition();

	emit playbackStateChanged();
}




void Song::updateLength()
{
	if (m_loadingProject) { return; }

	m_length = 0;
	m_tracksMutex.lockForRead();
	for (auto track : tracks())
	{
		if (m_exporting && track->isMuted())
		{
			continue;
		}

		const bar_t cur = track->length();
		if( cur > m_length )
		{
			m_length = cur;
		}
	}
	m_tracksMutex.unlock();

	emit lengthChanged( m_length );
}




void Song::togglePause()
{
	// Pause/unpause only works when something is actually playing
	if (m_playMode == PlayMode::None)
	{
		return;
	}

	if( m_paused == true )
	{
		m_playing = true;
		m_paused = false;
	}
	else
	{
		m_playing = false;
		m_paused = true;
		Engine::audioEngine()->clear();
		finishAutomationRecordingSession();
	}

	m_vstSyncController.setPlaybackState( m_playing );

	emit playbackStateChanged();
}




void Song::stop()
{
	AudioRecorder* recorder = Engine::audioEngine()->audioRecorder();
	const bool recorderActive = recorder && recorder->isRecording();

	// do not stop/reset things again if we're stopped already
	if (m_playMode == PlayMode::None && !recorderActive)
	{
		return;
	}

	using gui::TimeLineWidget;

	// To avoid race conditions with the processing threads
	Engine::audioEngine()->requestChangeInModel();

	auto& timeline = getTimeline();
	m_paused = false;
	m_recording = false;
	m_playing = false;
	m_countInPreRollTicks = 0;
	m_countInPreRollElapsedTicks = 0;
	m_countInPreRollFrameOffset = 0.0f;
	m_countInEndTick = -1;
	m_activePatternOverride.store(-1, std::memory_order_release);
	if (m_queuedPatternIndex.exchange(-1, std::memory_order_acq_rel) >= 0)
	{
		emit queuedPatternChanged(-1);
	}

	switch (timeline.stopBehaviour())
	{
		case Timeline::StopBehaviour::BackToZero:
			if (m_playMode == PlayMode::MidiClip && m_midiClipToPlay != nullptr)
			{
				timeline.setTicks(std::max(0, -m_midiClipToPlay->startTimeOffset()));
			}
			else
			{
				timeline.setTicks(0);
			}
			break;

		case Timeline::StopBehaviour::BackToStart:
			if (timeline.playStartPosition() >= 0)
			{
				timeline.setTicks(timeline.playStartPosition().getTicks());

				timeline.setPlayStartPosition(-1);
			}
			break;

		case Timeline::StopBehaviour::KeepPosition:
			break;
	}

	getTimeline(PlayMode::None).setTicks(getPlayPos().getTicks());

	m_vstSyncController.setPlaybackState( m_exporting );
	m_vstSyncController.setAbsolutePosition(
		getPlayPos().getTicks()
		+ timeline.frameOffset()
		/ (double) Engine::framesPerTick() );

	// remove all note-play-handles that are active
	Engine::audioEngine()->clear();

	// Moves the control of the models that were processed on the last frame
	// back to their controllers.
	for (auto it = m_oldAutomatedValues.begin(); it != m_oldAutomatedValues.end(); it++)
	{
		AutomatableModel * am = it.key();
		am->setUseControllerValue(true);
	}
	m_oldAutomatedValues.clear();

	m_playMode = PlayMode::None;

	Engine::audioEngine()->doneChangeInModel();

	finishAutomationRecordingSession();

	if (recorderActive)
	{
		recorder->stopRecording(true);
	}

	emit stopped();
	emit playbackStateChanged();
}




void Song::startExport()
{
	stop();

	m_exporting = true;
	updateLength();

	auto& timeline = getTimeline(PlayMode::Song);

	if (m_renderBetweenMarkers)
	{
		m_exportSongBegin = m_exportLoopBegin = timeline.loopBegin();
		m_exportSongEnd = m_exportLoopEnd = timeline.loopEnd();

		timeline.setTicks(timeline.loopBegin().getTicks());
	}
	else
	{
		m_exportSongEnd = TimePos(m_length, 0);
        
		// Handle potentially ridiculous loop points gracefully.
		if (m_loopRenderCount > 1 && timeline.loopEnd() > m_exportSongEnd) 
		{
			m_exportSongEnd = timeline.loopEnd();
		}

		if (!m_exportLoop) 
			m_exportSongEnd += TimePos(1,0);
        
		m_exportSongBegin = TimePos(0,0);
		m_exportLoopBegin = timeline.loopBegin() < m_exportSongEnd && timeline.loopEnd() <= m_exportSongEnd
			? timeline.loopBegin()
			: TimePos{0};
		m_exportLoopEnd = timeline.loopBegin() < m_exportSongEnd && timeline.loopEnd() <= m_exportSongEnd
			? timeline.loopEnd()
			: TimePos{0};

		getTimeline(PlayMode::Song).setTicks(0);
	}

	m_exportEffectiveLength = (m_exportLoopBegin - m_exportSongBegin) + (m_exportLoopEnd - m_exportLoopBegin) 
		* m_loopRenderCount + (m_exportSongEnd - m_exportLoopEnd);
	m_loopRenderRemaining = m_loopRenderCount;

	playSong();

	m_vstSyncController.setPlaybackState( true );
}




void Song::stopExport()
{
	stop();
	m_exporting = false;

	m_vstSyncController.setPlaybackState( m_playing );
}




void Song::insertBar()
{
	m_tracksMutex.lockForRead();
	for (Track* track: tracks())
	{
		// FIXME journal batch of tracks instead of each track individually
		if (track->numOfClips() > 0) { track->addJournalCheckPoint(); }
		track->insertBar(getPlayPos(PlayMode::Song));
	}
	m_tracksMutex.unlock();
}




void Song::removeBar()
{
	m_tracksMutex.lockForRead();
	for (Track* track: tracks())
	{
		// FIXME journal batch of tracks instead of each track individually
		if (track->numOfClips() > 0) { track->addJournalCheckPoint(); }
		track->removeBar(getPlayPos(PlayMode::Song));
	}
	m_tracksMutex.unlock();
}




void Song::addPatternTrack()
{
	Track * t = Track::create(Track::Type::Pattern, this);
	Engine::patternStore()->setCurrentPattern(dynamic_cast<PatternTrack*>(t)->patternIndex());
}




void Song::addSampleTrack()
{
	( void )Track::create( Track::Type::Sample, this );
}




void Song::addAutomationTrack()
{
	( void )Track::create( Track::Type::Automation, this );
}

void Song::addFolderTrack()
{
	if (auto* ft = dynamic_cast<FolderTrack*>(Track::create(Track::Type::Folder, this)))
	{
		ft->ensureBusChannel();
	}
}

void Song::addScriptTrack()
{
	(void)Track::create(Track::Type::Script, this);
}




bpm_t Song::getTempo()
{
	return ( bpm_t )m_tempoModel.value();
}


AutomatedValueMap Song::automatedValuesAt(TimePos time, int clipNum) const
{
	auto trackList = TrackList{m_globalAutomationTrack};
	trackList.insert(trackList.end(), tracks().begin(), tracks().end());
	return TrackContainer::automatedValuesFromTracks(trackList, time, clipNum);
}




void Song::clearProject()
{
	using gui::getGUI;

	Engine::projectJournal()->setJournalling( false );

	if (auto* imm = InteractionModeManager::instance())
	{
		imm->notifyProjectReset();
	}

	if( m_playing )
	{
		stop();
	}
	setAutomationRecordMode(AutomationRecordMode::Off);
	clearBundleExtractDir();
	if (m_autoRecSession)
	{
		QMutexLocker lock(&m_autoRecSession->mutex);
		m_autoRecSession->activeModels.clear();
		m_autoRecSession->pendingPoints.clear();
		m_autoRecSession->clearMainThreadState();
	}

	for (auto i = std::size_t{0}; i < PlayModeCount; i++)
	{
		setPlayPos( 0, ( PlayMode )i );
	}


	Engine::audioEngine()->requestChangeInModel();

	if( getGUI() != nullptr && getGUI()->patternEditor() )
	{
		getGUI()->patternEditor()->m_editor->clearAllTracks();
	}
	if( getGUI() != nullptr && getGUI()->songEditor() )
	{
		getGUI()->songEditor()->m_editor->clearAllTracks();
	}
	if( getGUI() != nullptr && getGUI()->mixerView() )
	{
		getGUI()->mixerView()->clear();
	}
	QCoreApplication::sendPostedEvents();
	Engine::patternStore()->clearAllTracks();
	Engine::patternStore()->setSwingPercent(0.0f);
	clearAllTracks();
	ModulationRouter::instance()->clearAllModulationStates();
	if (auto* ae = Engine::audioEngine(); ae && ae->loopDeck())
	{
		ae->loopDeck()->clearAll();
	}
	if (auto* ae = Engine::audioEngine(); ae && ae->audioRecorder())
	{
		ae->audioRecorder()->resetInputStrip();
	}
	m_scriptStore.clear();
	m_activePatternOverride.store(-1, std::memory_order_release);
	if (m_queuedPatternIndex.exchange(-1, std::memory_order_acq_rel) >= 0)
	{
		emit queuedPatternChanged(-1);
	}

	Engine::mixer()->clear();

	if( getGUI() != nullptr && getGUI()->automationEditor() )
	{
		getGUI()->automationEditor()->setCurrentClip( nullptr );
	}

	if( getGUI() != nullptr && getGUI()->pianoRoll() )
	{
		getGUI()->pianoRoll()->reset();
	}

	m_tempoModel.reset();
	m_masterVolumeModel.reset();
	m_masterPitchModel.reset();
	m_timeSigModel.reset();

	// Clear the m_oldAutomatedValues AutomatedValueMap
	m_oldAutomatedValues.clear();

	AutomationClip::globalAutomationClip( &m_tempoModel )->clear();
	AutomationClip::globalAutomationClip( &m_masterVolumeModel )->
									clear();
	AutomationClip::globalAutomationClip( &m_masterPitchModel )->
									clear();

	Engine::audioEngine()->doneChangeInModel();

	if( getGUI() != nullptr && getGUI()->getProjectNotes() )
	{
		getGUI()->getProjectNotes()->clear();
	}

	removeAllControllers();

	emit dataChanged();

	Engine::projectJournal()->clearJournal();

	Engine::projectJournal()->setJournalling( true );
}




// create new file
void Song::createNewProject()
{

	QString defaultTemplate = ConfigManager::inst()->userTemplateDir()
						+ "default.mpt";


	if( QFile::exists( defaultTemplate ) )
	{
		createNewProjectFromTemplate( defaultTemplate );
		return;
	}

	defaultTemplate = ConfigManager::inst()->factoryProjectsDir()
						+ "templates/default.mpt";
	if( QFile::exists( defaultTemplate ) )
	{
		createNewProjectFromTemplate( defaultTemplate );
		return;
	}

	m_loadingProject = true;

	clearProject();

	Engine::projectJournal()->setJournalling( false );

	m_oldFileName = "";
	setProjectFileName("");

	auto tripleOscTrack = Track::create(Track::Type::Instrument, this);
	dynamic_cast<InstrumentTrack*>(tripleOscTrack)->loadInstrument("tripleoscillator");

	auto drumRackTrack = Track::create(Track::Type::Instrument, Engine::patternStore());
	dynamic_cast<InstrumentTrack*>(drumRackTrack)->loadInstrument("drumrack");

	Track::create( Track::Type::Sample, this );
	Track::create( Track::Type::Pattern, this );
	Track::create( Track::Type::Automation, this );

	m_tempoModel.setInitValue( DefaultTempo );
	m_timeSigModel.reset();
	m_masterVolumeModel.setInitValue( 100 );
	m_masterPitchModel.setInitValue( 0 );

	QCoreApplication::instance()->processEvents();

	m_loadingProject = false;
	updateLength();
	Engine::patternStore()->updateAfterTrackAdd();

	Engine::projectJournal()->setJournalling( true );

	QCoreApplication::sendPostedEvents();

	setModified(false);
	m_loadOnLaunch = false;
}




void Song::createNewProjectFromTemplate( const QString & templ )
{
	loadProject( templ );
	// clear file-name so that user doesn't overwrite template when
	// saving...
	m_oldFileName = "";
	setProjectFileName("");
	// update window title
	m_loadOnLaunch = false;

	// Focus the first Song InstrumentTrack (e.g. Grand Piano) so keyboards play it immediately
	for (Track* t : tracks())
	{
		if (auto* inst = dynamic_cast<InstrumentTrack*>(t))
		{
			MidiRouter::instance()->setFocusedTrack(inst);
			break;
		}
	}
}




// load given song
void Song::loadProject( const QString & fileName )
{
	using gui::getGUI;

	QDomNode node;

	m_loadingProject = true;

	Engine::projectJournal()->setJournalling( false );

	m_oldFileName = m_fileName;
	setProjectFileName(fileName);

	DataFile dataFile( m_fileName );

	bool cantLoadProject = false;
	// if file could not be opened, head-node is null and we create
	// new project
	if( dataFile.head().isNull() )
	{
		cantLoadProject = true;
	}
	else
	{
		// We check if plugins contain local paths to prevent malicious code being
		// added to project bundles and loaded with "local:" paths
		if (dataFile.hasLocalPlugins())
		{
			cantLoadProject = true;

			if (getGUI() != nullptr)
			{
				QMessageBox::critical(nullptr, tr("Aborting project load"),
					tr("Project file contains local paths to plugins, which could be used to "
						"run malicious code."));
			}
			else
			{
				QTextStream(stderr) << tr("Can't load project: "
					"Project file contains local paths to plugins.")
					<< Qt::endl;
			}
		}
	}

	if (cantLoadProject)
	{
		if( m_loadOnLaunch )
		{
			createNewProject();
		}
		setProjectFileName(m_oldFileName);
		m_loadingProject = false;
		Engine::projectJournal()->setJournalling( true );
		return;
	}

	m_oldFileName = m_fileName;

	clearProject();
	adoptBundleExtractDir(dataFile.takeExtractedBundleDir());

	clearErrors();

	Engine::audioEngine()->requestChangeInModel();

	// get the header information from the DOM
	m_tempoModel.loadSettings( dataFile.head(), "bpm" );
	m_timeSigModel.loadSettings( dataFile.head(), "timesig" );
	m_masterVolumeModel.loadSettings( dataFile.head(), "mastervol" );
	m_masterPitchModel.loadSettings( dataFile.head(), "masterpitch" );

	getTimeline(PlayMode::Song).setLoopEnabled(false);

	//Backward compatibility for LMMS <= 0.4.15
	PeakController::initGetControllerBySetting();

	// Load mixer first to be able to set the correct range for mixer channels
	node = dataFile.content().firstChildElement( Engine::mixer()->nodeName() );
	if( !node.isNull() )
	{
		Engine::mixer()->restoreState( node.toElement() );
		if( getGUI() != nullptr )
		{
			// refresh MixerView
			getGUI()->mixerView()->refreshDisplay();
		}
	}

	node = dataFile.content().firstChild();

	QDomNodeList tclist=dataFile.content().elementsByTagName("trackcontainer");
	m_nLoadingTrack=0;
	for( int i=0,n=tclist.count(); i<n; ++i )
	{
		QDomNode nd=tclist.at(i).firstChild();
		while(!nd.isNull())
		{
			if( nd.isElement() && nd.nodeName() == "track" )
			{
				++m_nLoadingTrack;
				if (static_cast<Track::Type>(nd.toElement().attribute("type").toInt()) == Track::Type::Pattern)
				{
					n += nd.toElement().elementsByTagName("patterntrack").at(0)
						.toElement().firstChildElement().childNodes().count();
				}
			}
			nd=nd.nextSibling();
		}
	}

	while( !node.isNull() && !isCancelled() )
	{
		if( node.isElement() )
		{
			if( node.nodeName() == "trackcontainer" )
			{
				( (JournallingObject *)( this ) )->restoreState( node.toElement() );
			}
			else if( node.nodeName() == "controllers" )
			{
				restoreControllerStates( node.toElement() );
			}
			else if (node.nodeName() == "scales")
			{
				restoreScaleStates(node.toElement());
			}
			else if (node.nodeName() == "keymaps")
			{
				restoreKeymapStates(node.toElement());
			}
			else if (node.nodeName() == "scripts")
			{
				m_scriptStore.loadSettings(node.toElement());
			}
			else if (node.nodeName() == "loopdeck")
			{
				if (auto* ae = Engine::audioEngine(); ae && ae->loopDeck())
				{
					ae->loopDeck()->loadSettings(node.toElement());
				}
			}
			else if (node.nodeName() == "audioinput")
			{
				if (auto* ae = Engine::audioEngine(); ae && ae->audioRecorder())
				{
					ae->audioRecorder()->loadSettings(node.toElement());
				}
			}
			else if( getGUI() != nullptr )
			{
				if( node.nodeName() == getGUI()->getControllerRackView()->nodeName() )
				{
					getGUI()->getControllerRackView()->restoreState( node.toElement() );
				}
				else if( node.nodeName() == getGUI()->pianoRoll()->nodeName() )
				{
					getGUI()->pianoRoll()->restoreState( node.toElement() );
				}
				else if( node.nodeName() == getGUI()->automationEditor()->m_editor->nodeName() )
				{
					getGUI()->automationEditor()->m_editor->restoreState( node.toElement() );
				}
				else if( node.nodeName() == getGUI()->getProjectNotes()->nodeName() )
				{
					 getGUI()->getProjectNotes()->SerializingObject::restoreState( node.toElement() );
				}
				else if (node.nodeName() == getTimeline(PlayMode::Song).nodeName())
				{
					getTimeline(PlayMode::Song).restoreState(node.toElement());
				}
			}
		}
		node = node.nextSibling();
	}

	// quirk for fixing projects with broken positions of Clips inside pattern tracks
	Engine::patternStore()->fixIncorrectPositions();

	// Connect controller links to their controllers
	// now that everything is loaded
	ControllerConnection::finalizeConnections();

	// Remove dummy controllers that was added for correct connections
	std::erase_if(m_controllers,
		[](Controller* c){return c->type() == Controller::ControllerType::Dummy;});

	// resolve all IDs so that autoModels are automated and modulated
	AutomationClip::resolveAllIDs();
	ModulationRouter::instance()->resolveAllTargets();
	if (auto* ae = Engine::audioEngine(); ae && ae->loopDeck())
	{
		ae->loopDeck()->resolveInstrumentTargets();
	}


	Engine::audioEngine()->doneChangeInModel();

	if (auto* ae = Engine::audioEngine(); ae && ae->loopDeck())
	{
		ae->loopDeck()->syncVirtualPatternTracks();
	}
	updateLoopStateSoloState();

	ConfigManager::inst()->addRecentlyOpenedProject( fileName );

	Engine::projectJournal()->setJournalling( true );

	emit projectLoaded();

	if( isCancelled() )
	{
		m_isCancelled = false;
		createNewProject();
		return;
	}

	if ( hasErrors())
	{
		if ( getGUI() != nullptr )
		{
			QMessageBox::warning( nullptr, tr("LMMS Error report"), errorSummary(),
							QMessageBox::Ok );
		}
		else
		{
			QTextStream(stderr) << Engine::getSong()->errorSummary() << Qt::endl;
		}
	}

	m_loadingProject = false;
	updateLength();
	setModified(false);
	m_loadOnLaunch = false;
}


// only save current song as filename and do nothing else
bool Song::saveProjectFile(const QString & filename, bool withResources, bool includeCustomSoundFonts)
{
	using gui::getGUI;

	// ensure property order in file is consistent across saves
#if QT_VERSION < QT_VERSION_CHECK(6, 6, 0)
	qSetGlobalQHashSeed(0);
#else
	QHashSeed::setDeterministicGlobalSeed();
#endif

	DataFile dataFile( DataFile::Type::SongProject );
	m_savingProject = true;

	m_tempoModel.saveSettings( dataFile, dataFile.head(), "bpm" );
	m_timeSigModel.saveSettings( dataFile, dataFile.head(), "timesig" );
	m_masterVolumeModel.saveSettings( dataFile, dataFile.head(), "mastervol" );
	m_masterPitchModel.saveSettings( dataFile, dataFile.head(), "masterpitch" );

	saveState( dataFile, dataFile.content() );

	Engine::mixer()->saveState( dataFile, dataFile.content() );
	if( getGUI() != nullptr )
	{
		getGUI()->getControllerRackView()->saveState( dataFile, dataFile.content() );
		getGUI()->pianoRoll()->saveState( dataFile, dataFile.content() );
		getGUI()->automationEditor()->m_editor->saveState( dataFile, dataFile.content() );
		getGUI()->getProjectNotes()->SerializingObject::saveState( dataFile, dataFile.content() );
		getTimeline(PlayMode::Song).saveState(dataFile, dataFile.content());
	}

	saveControllerStates( dataFile, dataFile.content() );

	saveScaleStates(dataFile, dataFile.content());
	saveKeymapStates(dataFile, dataFile.content());
	m_scriptStore.saveSettings(dataFile, dataFile.content());
	if (auto* ae = Engine::audioEngine(); ae && ae->loopDeck() && ae->loopDeck()->hasPersistentState())
	{
		ae->loopDeck()->saveSettings(dataFile, dataFile.content());
	}
	if (auto* ae = Engine::audioEngine(); ae && ae->audioRecorder())
	{
		ae->audioRecorder()->saveSettings(dataFile, dataFile.content());
	}

	m_savingProject = false;

	bool writeStatus = dataFile.writeFile(filename, withResources, includeCustomSoundFonts);

	// revert to a randomized global seed for Qt
#if QT_VERSION < QT_VERSION_CHECK(6, 6, 0)
	qSetGlobalQHashSeed(-1);
#else
	QHashSeed::resetRandomGlobalSeed();
#endif

	return writeStatus;
}



// Save the current song
bool Song::guiSaveProject()
{
	return guiSaveProjectAs(m_fileName);
}




// Save the current song with the given filename
bool Song::guiSaveProjectAs(const QString & filename)
{
	DataFile dataFile(DataFile::Type::SongProject);
	QString fileNameWithExtension = dataFile.nameWithExtension(filename);

	const bool withResources = m_saveOptions.saveAsProjectBundle.value();
	const bool includeCustomSf = withResources && m_saveOptions.includeCustomSoundFonts.value();

	bool const saveResult = saveProjectFile(fileNameWithExtension, withResources, includeCustomSf);

	// After saving, restore default save options.
	m_saveOptions.setDefaultOptions();

	const bool isSingleOlpFile = fileNameWithExtension.endsWith(QStringLiteral(".olp"), Qt::CaseInsensitive);
	if (saveResult && (!withResources || isSingleOlpFile))
	{
		setModified(false);
		setProjectFileName(fileNameWithExtension);
	}

	return saveResult;
}




void Song::saveControllerStates( QDomDocument & doc, QDomElement & element )
{
	// save settings of controllers
	QDomElement controllersNode = doc.createElement( "controllers" );
	element.appendChild( controllersNode );
	for (const auto& controller : m_controllers)
	{
		controller->saveState(doc, controllersNode);
	}
}




void Song::restoreControllerStates( const QDomElement & element )
{
	QDomNode node = element.firstChild();
	while( !node.isNull() && !isCancelled() )
	{
		Controller * c = Controller::create( node.toElement(), this );
		if (c) {addController(c);}
		else
		{
			// Fix indices to ensure correct connections
			m_controllers.push_back(Controller::create(Controller::ControllerType::Dummy, this));
		}

		node = node.nextSibling();
	}
}



void Song::removeAllControllers()
{
	while (m_controllers.size() != 0)
	{
		removeController(m_controllers.at(0));
	}

	m_controllers.clear();
}



void Song::saveScaleStates(QDomDocument &doc, QDomElement &element)
{
	QDomElement scalesNode = doc.createElement("scales");
	element.appendChild(scalesNode);

	for (const auto& scale : m_scales)
	{
		scale->saveState(doc, scalesNode);
	}
}


void Song::restoreScaleStates(const QDomElement &element)
{
	QDomNode node = element.firstChild();

	for (auto i = std::size_t{0}; i < MaxScaleCount && !node.isNull() && !isCancelled(); i++)
	{
		m_scales[i]->restoreState(node.toElement());
		node = node.nextSibling();
	}
	emit scaleListChanged(-1);
}


void Song::saveKeymapStates(QDomDocument &doc, QDomElement &element)
{
	QDomElement keymapsNode = doc.createElement("keymaps");
	element.appendChild(keymapsNode);

	for (const auto& keymap : m_keymaps)
	{
		keymap->saveState(doc, keymapsNode);
	}
}


void Song::restoreKeymapStates(const QDomElement &element)
{
	QDomNode node = element.firstChild();

	for (auto i = std::size_t{0}; i < MaxKeymapCount && !node.isNull() && !isCancelled(); i++)
	{
		m_keymaps[i]->restoreState(node.toElement());
		node = node.nextSibling();
	}
	emit keymapListChanged(-1);
}


void Song::exportProjectMidi(const std::filesystem::path& filePath) const
{
	// instantiate midi export plugin
	TrackContainer::TrackList const & tracks = this->tracks();
	TrackContainer::TrackList const & patternStoreTracks = Engine::patternStore()->tracks();

	ExportFilter *exf = dynamic_cast<ExportFilter *> (Plugin::instantiate("midiexport", nullptr, nullptr));
	if (exf)
	{
		exf->tryExport(tracks, patternStoreTracks, getTempo(), m_masterPitchModel.value(), filePath);
	}
	else
	{
		qDebug() << "failed to load midi export filter!";
	}

}



void Song::updateFramesPerTick()
{
	Engine::updateFramesPerTick();
}




void Song::setModified()
{
	setModified(true);
}

void Song::setProjectFileName(QString const & projectFileName)
{
	if (m_fileName != projectFileName)
	{
		m_fileName = projectFileName;
		emit projectFileNameChanged();
	}
}




void Song::addController( Controller * controller )
{
	const bool containsController = std::ranges::find(m_controllers, controller) != m_controllers.end();
	if (controller && !containsController)
	{
		m_controllers.push_back(controller);
		emit controllerAdded( controller );

		this->setModified();
	}
}




void Song::removeController( Controller * controller )
{
	auto it = std::ranges::find(m_controllers, controller);
	if (it != m_controllers.end())
	{
		m_controllers.erase(it);

		emit controllerRemoved( controller );
		delete controller;

		this->setModified();
	}
}




void Song::clearErrors()
{
	m_errors.clear();
}



void Song::collectError( const QString error )
{
	if (!m_errors.contains(error)) { m_errors[error] = 1; }
	else { m_errors[ error ]++; }
}



bool Song::hasErrors()
{
	return !(m_errors.isEmpty());
}



QString Song::errorSummary()
{
	QString errors;

	auto i = m_errors.constBegin();
	while (i != m_errors.constEnd())
	{
		errors.append( i.key() );
		if( i.value() > 1 )
		{
			errors.append( tr(" (repeated %1 times)").arg( i.value() ) );
		}
		errors.append("\n");
		++i;
	}

	errors.prepend( "\n\n" );
	errors.prepend( tr( "The following errors occurred while loading: " ) );

	return errors;
}

bool Song::isSavingProject() const {
	return m_savingProject;
}


std::shared_ptr<const Scale> Song::getScale(unsigned int index) const
{
	if (index >= MaxScaleCount) {index = 0;}

	return std::atomic_load(&m_scales[index]);
}


std::shared_ptr<const Keymap> Song::getKeymap(unsigned int index) const
{
	if (index >= MaxKeymapCount) {index = 0;}

	return std::atomic_load(&m_keymaps[index]);
}


void Song::setScale(unsigned int index, std::shared_ptr<Scale> newScale)
{
	if (index >= MaxScaleCount) {index = 0;}

	Engine::audioEngine()->requestChangeInModel();
	std::atomic_store(&m_scales[index], newScale);
	emit scaleListChanged(index);
	Engine::audioEngine()->doneChangeInModel();
}


void Song::setKeymap(unsigned int index, std::shared_ptr<Keymap> newMap)
{
	if (index >= MaxKeymapCount) {index = 0;}

	Engine::audioEngine()->requestChangeInModel();
	std::atomic_store(&m_keymaps[index], newMap);
	emit keymapListChanged(index);
	Engine::audioEngine()->doneChangeInModel();
}
} // namespace lmms
