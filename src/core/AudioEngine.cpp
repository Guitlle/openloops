/*
 * AudioEngine.cpp - device-independent audio engine for LMMS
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

#include "AudioEngine.h"

#include "MixHelpers.h"

#include "lmmsconfig.h"

#include "AudioEngineWorkerThread.h"
#include "AudioBusHandle.h"
#include "AudioRecorder.h"
#include "Hardware.h"
#include "InstrumentTrack.h"
#include "LoopDeck.h"
#include "MidiClip.h"
#include "MidiRouter.h"
#include "Mixer.h"
#include "PatternStore.h"
#include "Song.h"
#include "EnvelopeAndLfoParameters.h"
#include "ModulatorRack.h"
#include "NotePlayHandle.h"
#include "ConfigManager.h"

#include <QCoreApplication>
#include <QTimer>
#include <algorithm>

// platform-specific audio-interface-classes
#include "AudioAlsa.h"
#include "AudioJack.h"
#include "AudioSndio.h"
#include "AudioPortAudio.h"
#include "AudioPulseAudio.h"
#include "AudioSdl.h"
#include "AudioDummy.h"

// platform-specific midi-interface-classes
#include "MidiAlsaRaw.h"
#include "MidiAlsaSeq.h"
#include "MidiJack.h"
#include "MidiSndio.h"
#include "MidiWinMM.h"
#include "MidiApple.h"
#include "MidiDummy.h"

#include "BufferManager.h"

namespace lmms
{

using LocklessListElement = LocklessList<PlayHandle*>::Element;

static thread_local bool s_renderingThread = false;

AudioEngine::AudioEngine(bool renderOnly)
	: m_renderOnly(renderOnly)
	, m_framesPerAudioBuffer(std::clamp(
		static_cast<f_cnt_t>(ConfigManager::inst()->value("audioengine", "framesperaudiobuffer",
		QString::number(DEFAULT_BUFFER_SIZE)).toUInt()),
		MINIMUM_BUFFER_SIZE, MAXIMUM_BUFFER_SIZE))
	, m_framesPerPeriod(std::min(m_framesPerAudioBuffer, DEFAULT_BUFFER_SIZE))
	, m_baseSampleRate(
		std::max(ConfigManager::inst()->value("audioengine", "samplerate").toInt(), SUPPORTED_SAMPLERATES.front()))
	, m_inputRing(kInputRingCapacity, SampleFrame{0.0f, 0.0f})
	, m_currentInputPeriod(MAXIMUM_BUFFER_SIZE, SampleFrame{0.0f, 0.0f})
	, m_currentInputPeriodFrames(0)
	, m_audioRecorder(std::make_unique<AudioRecorder>())
	, m_loopDeck(std::make_unique<LoopDeckEngine>(m_framesPerPeriod))
	, m_outputBufferRead(nullptr)
	, m_outputBufferWrite(nullptr)
	, m_outputBufferReadIndex(0)
	, m_workers()
	, m_numWorkers(QThread::idealThreadCount() - 1)
	, m_newPlayHandles(PlayHandle::MaxNumber)
	, m_retiredPlayHandles(PlayHandle::MaxNumber)
	, m_masterGain(1.0f)
	, m_audioDev(nullptr)
	, m_oldAudioDev(nullptr)
	, m_audioDevStartFailed(false)
	, m_profiler()
	, m_clearSignal(false)
	, m_sanitizationEnabled(ConfigManager::inst()->value("audioengine", "sanitizemix", "1").toInt())
{
	BufferManager::init( m_framesPerPeriod );
	if (m_audioRecorder)
	{
		m_audioRecorder->prepareBuffers(m_framesPerPeriod);
	}
	m_outputBufferRead = std::make_unique<SampleFrame[]>(m_framesPerPeriod);
	m_outputBufferWrite = std::make_unique<SampleFrame[]>(m_framesPerPeriod);
	for (int p = 1; p < kMaxAuxOutputPairs; ++p)
	{
		m_auxOutputRead[p] = std::make_unique<SampleFrame[]>(m_framesPerPeriod);
		m_auxOutputWrite[p] = std::make_unique<SampleFrame[]>(m_framesPerPeriod);
	}


	for( int i = 0; i < m_numWorkers+1; ++i )
	{
		auto wt = new AudioEngineWorkerThread(this);
		if( i < m_numWorkers )
		{
			wt->start( QThread::TimeCriticalPriority );
		}
		m_workers.push_back( wt );
	}

	// Periodically drain PlayHandles retired on the RT audio thread and LoopDeck main-thread commits
	if (QCoreApplication::instance() != nullptr)
	{
		auto* reclaimTimer = new QTimer(this);
		reclaimTimer->setInterval(50);
		connect(reclaimTimer, &QTimer::timeout, this, [this]() {
			if (m_hasRetiredPlayHandles.exchange(false, std::memory_order_acq_rel))
			{
				reclaimRetiredPlayHandles();
			}
			if (m_loopDeck)
			{
				m_loopDeck->processPendingMainThreadEvents();
			}
			// Drain bar-quantized `</>` Live-Code promotions & retire old snapshots even when Pattern Editor is closed
			auto drainContainer = [](TrackContainer* tc) {
				if (!tc) { return; }
				for (Track* tr : tc->tracks())
				{
					if (!tr || tr->type() != Track::Type::Instrument) { continue; }
					for (Clip* cl : tr->getClips())
					{
						if (auto* mc = dynamic_cast<MidiClip*>(cl))
						{
							mc->consumeQueuedCodePromotion();
						}
					}
				}
			};
			drainContainer(Engine::getSong());
			drainContainer(Engine::patternStore());
		});
		reclaimTimer->start();
	}
}




AudioEngine::~AudioEngine()
{
	if (m_audioRecorder && m_audioRecorder->isRecording())
	{
		m_audioRecorder->stopRecording(false);
	}

	for( int w = 0; w < m_numWorkers; ++w )
	{
		m_workers[w]->quit();
	}

	AudioEngineWorkerThread::startAndWaitForJobs();

	for( int w = 0; w < m_numWorkers; ++w )
	{
		m_workers[w]->wait( 500 );
	}

	MidiRouter::instance()->detachClient();
	delete m_midiClient;
	delete m_audioDev;

	reclaimRetiredPlayHandles();
}




void AudioEngine::initDevices()
{
	bool success_ful = false;
	if( m_renderOnly ) {
		m_audioDev = new AudioDummy( success_ful, this );
		m_audioDevName = AudioDummy::name();
		m_midiClient = new MidiDummy;
		m_midiClientName = MidiDummy::name();
	} else {
		m_audioDev = tryAudioDevices();
		m_midiClient = tryMidiClients();
	}
	MidiRouter::instance()->loadConfig();
	MidiRouter::instance()->attachClient( m_midiClient );
	// Loading audio device may have changed the sample rate
	emit sampleRateChanged();
}

bool AudioEngine::criticalXRuns() const
{
	return cpuLoad() >= 99 && Engine::getSong()->isExporting() == false;
}




void AudioEngine::pushInputFrames( const SampleFrame* _ab, const f_cnt_t _frames )
{
	if (!_ab || _frames <= 0) { return; }

	const sample_rate_t outRate = outputSampleRate();
	const sample_rate_t capRate = (m_audioDev != nullptr && m_audioDev->captureSampleRate() > 0)
		? m_audioDev->captureSampleRate()
		: outRate;

	const size_t w = m_inputRingWrite.load(std::memory_order_relaxed);
	const size_t r = m_inputRingRead.load(std::memory_order_acquire);
	const size_t avail = kInputRingCapacity - (w - r);

	if (capRate == outRate || capRate <= 0 || outRate <= 0)
	{
		const size_t toWrite = std::min<size_t>(static_cast<size_t>(_frames), avail);
		for (size_t i = 0; i < toWrite; ++i)
		{
			m_inputRing[(w + i) & kInputRingMask] = _ab[i];
		}
		if (toWrite > 0)
		{
			m_inputRingWrite.store(w + toWrite, std::memory_order_release);
		}
		m_inputResamplePrev = _ab[_frames - 1];
		m_inputResampleHasPrev = true;
		m_inputResamplePos = 0.0;
		return;
	}

	// RT-safe linear resampling when hardware capture rate differs from outputSampleRate()
	// (e.g., 48 kHz USB mic into 44.1 kHz ALSA playback) so m_inputRing never drifts or clicks.
	const double step = static_cast<double>(capRate) / static_cast<double>(outRate);
	const double inCount = static_cast<double>(_frames);
	double pos = m_inputResamplePos;
	size_t written = 0;

	while (pos < inCount && written < avail)
	{
		const int idx = static_cast<int>(std::floor(pos));
		const float frac = static_cast<float>(pos - static_cast<double>(idx));
		SampleFrame s0 = (idx < 0)
			? (m_inputResampleHasPrev ? m_inputResamplePrev : _ab[0])
			: _ab[idx];
		SampleFrame s1 = (idx + 1 < static_cast<int>(_frames))
			? _ab[idx + 1]
			: _ab[_frames - 1];
		m_inputRing[(w + written) & kInputRingMask] = SampleFrame{
			s0[0] + (s1[0] - s0[0]) * frac,
			s0[1] + (s1[1] - s0[1]) * frac
		};
		++written;
		pos += step;
	}

	m_inputResamplePos = pos - inCount;
	m_inputResamplePrev = _ab[_frames - 1];
	m_inputResampleHasPrev = true;

	if (written > 0)
	{
		m_inputRingWrite.store(w + written, std::memory_order_release);
	}
}



void AudioEngine::renderStageNoteSetup()
{
	AudioEngineProfiler::Probe profilerProbe(m_profiler, AudioEngineProfiler::DetailType::NoteSetup);

	if( m_clearSignal )
	{
		m_clearSignal = false;
		clearInternal();
	}

	// remove all play-handles that have to be deleted and delete
	// them if they still exist...
	// maybe this algorithm could be optimized...
	ConstPlayHandleList::Iterator it_rem = m_playHandlesToRemove.begin();
	while( it_rem != m_playHandlesToRemove.end() )
	{
		auto it = std::ranges::find(m_playHandles, *it_rem);

		if( it != m_playHandles.end() )
		{
			(*it)->audioBusHandle()->removePlayHandle(*it);
			if((*it)->type() == PlayHandle::Type::NotePlayHandle)
			{
				NotePlayHandleManager::release((NotePlayHandle*)*it);
			}
			else
			{
				m_retiredPlayHandles.push(*it);
				m_hasRetiredPlayHandles.store(true, std::memory_order_release);
			}
			m_playHandles.erase(it);
		}

		it_rem = m_playHandlesToRemove.erase( it_rem );
	}

	swapBuffers();

	// prepare master mix (clear internal buffers etc.)
	Mixer * mixer = Engine::mixer();
	mixer->prepareMasterMix();

	// Reset per-block Song timeline slices before Song::processNextBuffer()
	if (m_loopDeck)
	{
		m_loopDeck->beginSongBlockRT();
	}

	// create play-handles for new notes, samples etc.
	Engine::getSong()->processNextBuffer();

	// Advance Loop Deck clock and inject MIDI loop notes before MIDI FX & modulators (zero latency)
	const bool isExporting = Engine::getSong() && Engine::getSong()->isExporting();
	const double blockBpm = Engine::getSong() ? static_cast<double>(Engine::getSong()->getTempo()) : 120.0;
	if (m_loopDeck && m_loopDeck->hasTimelineWorkRT())
	{
		m_loopDeck->processTimelineMidiBlockRT(framesPerPeriod(), blockBpm, outputSampleRate());
	}
	if (m_loopDeck && !isExporting && m_loopDeck->isActiveRT())
	{
		m_loopDeck->processMidiBlockRT(framesPerPeriod(), blockBpm, outputSampleRate());
	}
	if (!isExporting)
	{
		const bool songPlaying = Engine::getSong() && Engine::getSong()->isPlaying();
		MidiRouter::instance()->advanceMidiClockRT(framesPerPeriod(), outputSampleRate(), blockBpm, songPlaying);
	}

	// process RT-safe MIDI FX chains before draining m_newPlayHandles (zero latency)
	auto processTrackContainerMidiFx = [this](TrackContainer* container) {
		if (!container) { return; }
		for (Track* track : container->tracks())
		{
			if (track && track->type() == Track::Type::Instrument)
			{
				auto* it = static_cast<InstrumentTrack*>(track);
				if (it->hasPendingMidiFxWork())
				{
					it->processMidiFxBlock(framesPerPeriod());
				}
			}
		}
	};
	processTrackContainerMidiFx(Engine::getSong());
	processTrackContainerMidiFx(Engine::patternStore());

	// Update all inline per-track modulators (LFO, Macro, EnvFollower, StepSeq, Random)
	// before instruments, effects, and CLAP plugins render this block.
	ModulationRouter::instance()->processAllPeriods(framesPerPeriod(), blockBpm, outputSampleRate());

	// add all play-handles that have to be added
	for( LocklessListElement * e = m_newPlayHandles.popList(); e; )
	{
		m_playHandles += e->value;
		LocklessListElement * next = e->next;
		m_newPlayHandles.free( e );
		e = next;
	}
}



void AudioEngine::renderStageInstruments()
{
	AudioEngineProfiler::Probe profilerProbe(m_profiler, AudioEngineProfiler::DetailType::Instruments);

	AudioEngineWorkerThread::fillJobQueue(m_playHandles);
	AudioEngineWorkerThread::startAndWaitForJobs();
}



void AudioEngine::renderStageEffects()
{
	AudioEngineProfiler::Probe profilerProbe(m_profiler, AudioEngineProfiler::DetailType::Effects);

	// STAGE 2: process effects of all instrument- and sampletracks
	AudioEngineWorkerThread::fillJobQueue(m_audioBusHandles);
	AudioEngineWorkerThread::startAndWaitForJobs();

	// removed all play handles which are done
	for( PlayHandleList::Iterator it = m_playHandles.begin();
						it != m_playHandles.end(); )
	{
		if( ( *it )->affinityMatters() &&
			( *it )->affinity() != QThread::currentThread() )
		{
			++it;
			continue;
		}
		if( ( *it )->isFinished() )
		{
			(*it)->audioBusHandle()->removePlayHandle(*it);
			if((*it)->type() == PlayHandle::Type::NotePlayHandle)
			{
				NotePlayHandleManager::release((NotePlayHandle*)*it);
			}
			else
			{
				m_retiredPlayHandles.push(*it);
				m_hasRetiredPlayHandles.store(true, std::memory_order_release);
			}
			it = m_playHandles.erase(it);
		}
		else
		{
			++it;
		}
	}
}



void AudioEngine::renderStageMix()
{
	AudioEngineProfiler::Probe profilerProbe(m_profiler, AudioEngineProfiler::DetailType::Mixing);

	// Capture live audio into armed Loop Deck layers and mix active audio loops into target Mixer channels
	const bool isExporting = Engine::getSong() && Engine::getSong()->isExporting();
	if (m_loopDeck && !isExporting && m_loopDeck->isActiveRT())
	{
		const SampleFrame* monIn = (m_audioRecorder && m_audioRecorder->monitorFrames() >= m_framesPerPeriod)
			? m_audioRecorder->monitorBuffer()
			: m_currentInputPeriod.data();
		m_loopDeck->processAudioBlockRT(monIn, m_framesPerPeriod, outputSampleRate());
	}
	if (m_loopDeck && m_loopDeck->hasTimelineAudioRT())
	{
		const double blockBpm = Engine::getSong() ? static_cast<double>(Engine::getSong()->getTempo()) : 120.0;
		m_loopDeck->processTimelineAudioBlockRT(m_framesPerPeriod, blockBpm, outputSampleRate());
	}

	Mixer *mixer = Engine::mixer();
	mixer->masterMix(m_outputBufferWrite.get());

	// Direct live input monitoring from Mixer IN strip / Monitor Pill (skipped during offline export
	// or if an armed SampleTrack is already live-monitoring through its own bus to avoid doubling)
	if (!isExporting && m_audioRecorder && m_audioRecorder->isDirectMonitorEnabled())
	{
		bool trackMonitoring = false;
		for (const AudioBusHandle* bus : m_audioBusHandles)
		{
			if (bus && bus->liveInputMonitor())
			{
				trackMonitoring = true;
				break;
			}
		}
		if (!trackMonitoring)
		{
			const f_cnt_t monFrames = std::min(m_framesPerPeriod, m_audioRecorder->monitorFrames());
			const SampleFrame* monBuf = m_audioRecorder->monitorBuffer();
			if (monFrames > 0 && monBuf)
			{
				MixHelpers::add(m_outputBufferWrite.get(), monBuf, monFrames);
			}
		}
	}

	MixHelpers::multiply(m_outputBufferWrite.get(), m_masterGain, m_framesPerPeriod);

	emit nextAudioBuffer(m_outputBufferRead.get());

	// and trigger LFOs
	EnvelopeAndLfoParameters::instances()->trigger();
	Controller::triggerFrameCounter();
	AutomatableModel::incrementPeriodCounter();
}



std::span<const SampleFrame> AudioEngine::renderNextPeriod()
{
	const auto lock = std::lock_guard{m_changeMutex};

	m_profiler.startPeriod();
	s_renderingThread = true;

	renderStageNoteSetup();     // STAGE 0: clear old play handles and buffers, setup new play handles
	renderStageInstruments();   // STAGE 1: run and render all play handles
	renderStageEffects();       // STAGE 2: process effects of all instrument- and sampletracks
	renderStageMix();           // STAGE 3: do master mix in mixer

	s_renderingThread = false;
	m_profiler.finishPeriod(outputSampleRate(), m_framesPerPeriod);
	m_outputBufferReadIndex = 0;

	return {m_outputBufferRead.get(), m_framesPerPeriod};
}

void AudioEngine::swapBuffers()
{
	// Drain one period of captured audio from the lock-free input ringbuffer
	const size_t origRead = m_inputRingRead.load(std::memory_order_relaxed);
	size_t r = origRead;
	const size_t w = m_inputRingWrite.load(std::memory_order_acquire);
	size_t avail = w - r;

	// Cap stale capture backlog (e.g., from startup stalls or clock drift) with enough jitter headroom
	// for larger ALSA/PipeWire capture periods (e.g., 1024 frames) so normal capture callbacks never
	// hard-skip or starve the next playback period into zero-fill clicks.
	const size_t period = static_cast<size_t>(m_framesPerPeriod);
	const size_t maxBacklog = std::max<size_t>(period * 16, 4096);
	if (avail > maxBacklog)
	{
		const size_t targetKeep = std::min<size_t>(maxBacklog / 2, period * 4);
		r = w - targetKeep;
		avail = targetKeep;
	}

	const size_t toRead = std::min<size_t>(avail, period);

	for (size_t i = 0; i < toRead; ++i)
	{
		m_currentInputPeriod[i] = m_inputRing[(r + i) & kInputRingMask];
	}
	if (toRead < period)
	{
		zeroSampleFrames(m_currentInputPeriod.data() + toRead,
			static_cast<f_cnt_t>(period - toRead));
	}
	if (r + toRead != origRead)
	{
		m_inputRingRead.store(r + toRead, std::memory_order_release);
	}
	m_currentInputPeriodFrames = m_framesPerPeriod;

	if (m_audioRecorder)
	{
		Song* song = Engine::getSong();
		const bool songRunning = song && song->isPlaying() && song->playMode() == Song::PlayMode::Song;
		if (songRunning)
		{
			const tick_t t = song->getPlayPos(Song::PlayMode::Song).getTicks();
			const int sigNum = std::max(1, song->getTimeSigModel().getNumerator());
			const double tpb = std::max<double>(1.0,
				static_cast<double>(TimePos::ticksPerBar(song->getTimeSigModel())) / static_cast<double>(sigNum));
			m_audioRecorder->setRetroClockContextRT(static_cast<double>(t) / tpb, static_cast<int32_t>(t), true);
		}
		else if (m_loopDeck)
		{
			m_audioRecorder->setRetroClockContextRT(m_loopDeck->masterBeat(), -1, false);
		}
		m_audioRecorder->captureBlock(m_currentInputPeriod.data(), m_framesPerPeriod);
	}

	std::swap(m_outputBufferRead, m_outputBufferWrite);
	zeroSampleFrames(m_outputBufferWrite.get(), m_framesPerPeriod);
	for (int p = 1; p < kMaxAuxOutputPairs; ++p)
	{
		std::swap(m_auxOutputRead[p], m_auxOutputWrite[p]);
		if (m_auxOutputWrite[p])
		{
			zeroSampleFrames(m_auxOutputWrite[p].get(), m_framesPerPeriod);
		}
	}
	if (auto* mixer = Engine::mixer())
	{
		mixer->swapBusOutputBuffers();
	}
}

void AudioEngine::clear()
{
	m_clearSignal = true;
}




void AudioEngine::clearNewPlayHandles()
{
	requestChangeInModel();
	for( LocklessListElement * e = m_newPlayHandles.popList(); e; )
	{
		LocklessListElement * next = e->next;
		m_newPlayHandles.free( e );
		e = next;
	}
	doneChangeInModel();
}



// removes all play-handles. this is necessary, when the song is stopped ->
// all remaining notes etc. would be played until their end
void AudioEngine::clearInternal()
{
	// TODO: m_midiClient->noteOffAll();
	for (auto ph : m_playHandles)
	{
		if (ph->type() != PlayHandle::Type::InstrumentPlayHandle)
		{
			m_playHandlesToRemove.push_back(ph);
		}
	}
}

void AudioEngine::doSetAudioDevice( AudioDevice * _dev )
{
	// TODO: Use shared_ptr here in the future.
	// Currently, this is safe, because this is only called by
	// ProjectRenderer, and after ProjectRenderer calls this function,
	// it does not access the old device anymore.
	if( m_audioDev != m_oldAudioDev ) {delete m_audioDev;}

	if( _dev )
	{
		m_audioDev = _dev;
	}
	else
	{
		printf("[AudioEngine] reloading audio device from config...\n");
		m_audioDev = tryAudioDevices();
	}
}

void AudioEngine::setAudioDevice(AudioDevice* _dev, bool startNow)
{
	stopProcessing();

	doSetAudioDevice( _dev );

	emit qualitySettingsChanged();
	emit sampleRateChanged();

	if (startNow) { startProcessing(); }
}




void AudioEngine::storeAudioDevice()
{
	if( !m_oldAudioDev )
	{
		m_oldAudioDev = m_audioDev;
	}
}




void AudioEngine::restoreAudioDevice()
{
	if( m_oldAudioDev && m_audioDev != m_oldAudioDev )
	{
		stopProcessing();
		delete m_audioDev;

		m_audioDev = m_oldAudioDev;
		emit sampleRateChanged();

		startProcessing();
	}
	m_oldAudioDev = nullptr;
}




void AudioEngine::removeAudioBusHandle(AudioBusHandle* busHandle)
{
	requestChangeInModel();

	if (auto it = std::ranges::find(m_audioBusHandles, busHandle); it != m_audioBusHandles.end())
	{
		m_audioBusHandles.erase(it);
	}
	doneChangeInModel();
}


bool AudioEngine::addPlayHandle( PlayHandle* handle )
{
	// Only add play handles if we have the CPU capacity to process them.
	// Instrument play handles are not added during playback, but when the
	// associated instrument is created, so add those unconditionally.
	if (handle->type() == PlayHandle::Type::InstrumentPlayHandle || !criticalXRuns())
	{
		m_newPlayHandles.push( handle );
		handle->audioBusHandle()->addPlayHandle(handle);
		return true;
	}

	if( handle->type() == PlayHandle::Type::NotePlayHandle )
	{
		NotePlayHandleManager::release( (NotePlayHandle*)handle );
	}
	else if (s_renderingThread)
	{
		m_retiredPlayHandles.push(handle);
		m_hasRetiredPlayHandles.store(true, std::memory_order_release);
	}
	else
	{
		delete handle;
	}

	return false;
}


void AudioEngine::removePlayHandle(PlayHandle * ph)
{
	if (!ph) { return; }
	requestChangeInModel();

	// Verify handle is still live in m_newPlayHandles or m_playHandles before dereferencing it
	bool isRegistered = false;
	for (LocklessListElement* e = m_newPlayHandles.first(); e; e = e->next)
	{
		if (e->value == ph) { isRegistered = true; break; }
	}
	if (!isRegistered)
	{
		isRegistered = (std::ranges::find(m_playHandles, ph) != m_playHandles.end());
	}
	if (!isRegistered)
	{
		doneChangeInModel();
		return;
	}

	// check thread affinity as we must not delete play-handles
	// which were created in a thread different than the audio engine thread
	if (ph->affinityMatters() && ph->affinity() == QThread::currentThread())
	{
		ph->audioBusHandle()->removePlayHandle(ph);
		bool removedFromList = false;
		// Check m_newPlayHandles first because doing it the other way around
		// creates a race condition
		for( LocklessListElement * e = m_newPlayHandles.first(),
				* ePrev = nullptr; e; ePrev = e, e = e->next )
		{
			if (e->value == ph)
			{
				if( ePrev )
				{
					ePrev->next = e->next;
				}
				else
				{
					m_newPlayHandles.setFirst( e->next );
				}
				m_newPlayHandles.free( e );
				removedFromList = true;
				break;
			}
		}
		// Now check m_playHandles
		if (auto it = std::ranges::find(m_playHandles, ph); it != m_playHandles.end())
		{
			m_playHandles.erase(it);
			removedFromList = true;
		}
		// Only deleting PlayHandles that were actually found in the list
		// "fixes crash when previewing a preset under high load"
		// (See tobydox's 2008 commit 4583e48)
		if ( removedFromList )
		{
			if (ph->type() == PlayHandle::Type::NotePlayHandle)
			{
				NotePlayHandleManager::release(dynamic_cast<NotePlayHandle*>(ph));
			}
			else if (s_renderingThread)
			{
				m_retiredPlayHandles.push(ph);
				m_hasRetiredPlayHandles.store(true, std::memory_order_release);
			}
			else { delete ph; }
		}
	}
	else
	{
		m_playHandlesToRemove.push_back(ph);
	}
	doneChangeInModel();
}




void AudioEngine::removePlayHandlesOfTypes(Track * track, PlayHandle::Types types)
{
	requestChangeInModel();

	// Also purge queued-but-not-yet-active handles (e.g. InstrumentPlayHandle for a track deleted
	// before the next audio period) to prevent dangling PlayHandle use-after-free on render.
	for (LocklessListElement* e = m_newPlayHandles.first(), *ePrev = nullptr; e; )
	{
		LocklessListElement* next = e->next;
		PlayHandle* ph = e->value;
		if (ph && ph->isFromTrack(track) && (ph->type() & types))
		{
			ph->audioBusHandle()->removePlayHandle(ph);
			if (ePrev) { ePrev->next = next; }
			else { m_newPlayHandles.setFirst(next); }
			m_newPlayHandles.free(e);
			if (ph->type() == PlayHandle::Type::NotePlayHandle)
			{
				NotePlayHandleManager::release(static_cast<NotePlayHandle*>(ph));
			}
			else if (s_renderingThread)
			{
				m_retiredPlayHandles.push(ph);
				m_hasRetiredPlayHandles.store(true, std::memory_order_release);
			}
			else { delete ph; }
		}
		else
		{
			ePrev = e;
		}
		e = next;
	}

	PlayHandleList::Iterator it = m_playHandles.begin();
	while( it != m_playHandles.end() )
	{
		if ((*it)->isFromTrack(track) && ((*it)->type() & types))
		{
			(*it)->audioBusHandle()->removePlayHandle(*it);
			if((*it)->type() == PlayHandle::Type::NotePlayHandle)
			{
				NotePlayHandleManager::release((NotePlayHandle*)*it);
			}
			else if (s_renderingThread)
			{
				m_retiredPlayHandles.push(*it);
				m_hasRetiredPlayHandles.store(true, std::memory_order_release);
			}
			else delete *it;
			it = m_playHandles.erase(it);
		}
		else
		{
			++it;
		}
	}

	// Purge any matching stale entries from m_playHandlesToRemove so a pooled NotePlayHandle
	// address recycled on a subsequent block cannot be spuriously deleted (ABA bug).
	ConstPlayHandleList::Iterator remIt = m_playHandlesToRemove.begin();
	while (remIt != m_playHandlesToRemove.end())
	{
		if (*remIt && (*remIt)->isFromTrack(track) && ((*remIt)->type() & types))
		{
			remIt = m_playHandlesToRemove.erase(remIt);
		}
		else
		{
			++remIt;
		}
	}
	doneChangeInModel();
}


void AudioEngine::reclaimRetiredPlayHandles()
{
	if (s_renderingThread) { return; }
	m_hasRetiredPlayHandles.store(false, std::memory_order_relaxed);
	for (LocklessListElement* e = m_retiredPlayHandles.popList(); e; )
	{
		PlayHandle* ph = e->value;
		LocklessListElement* next = e->next;
		m_retiredPlayHandles.free(e);
		delete ph;
		e = next;
	}
}


void AudioEngine::requestChangeInModel()
{
	if (s_renderingThread) { return; }
	m_changeMutex.lock();
}

void AudioEngine::doneChangeInModel()
{
	if (s_renderingThread) { return; }
	m_changeMutex.unlock();
	if (m_hasRetiredPlayHandles.load(std::memory_order_acquire))
	{
		reclaimRetiredPlayHandles();
	}
}

bool AudioEngine::isAudioDevNameValid(QString name)
{
#ifdef LMMS_HAVE_SDL
	if (name == AudioSdl::name())
	{
		return true;
	}
#endif


#ifdef LMMS_HAVE_ALSA
	if (name == AudioAlsa::name())
	{
		return true;
	}
#endif


#ifdef LMMS_HAVE_PULSEAUDIO
	if (name == AudioPulseAudio::name())
	{
		return true;
	}
#endif

#ifdef LMMS_HAVE_SNDIO
	if (name == AudioSndio::name())
	{
		return true;
	}
#endif

#ifdef LMMS_HAVE_JACK
	if (name == AudioJack::name())
	{
		return true;
	}
#endif


#ifdef LMMS_HAVE_PORTAUDIO
	if (name == AudioPortAudio::name())
	{
		return true;
	}
#endif


	if (name == AudioDummy::name())
	{
		return true;
	}

	return false;
}

bool AudioEngine::isMidiDevNameValid(QString name)
{
#ifdef LMMS_HAVE_ALSA
	if (name == MidiAlsaSeq::name() || name == MidiAlsaRaw::name())
	{
		return true;
	}
#endif

#ifdef LMMS_HAVE_JACK
	if (name == MidiJack::name())
	{
		return true;
	}
#endif

#ifdef LMMS_HAVE_SNDIO
	if (name == MidiSndio::name())
	{
		return true;
	}
#endif

#ifdef LMMS_HAVE_WINMM
	if (name == MidiWinMM::name())
	{
		return true;
	}
#endif

#ifdef LMMS_BUILD_APPLE
    if (name == MidiApple::name())
    {
		return true;
    }
#endif

    if (name == MidiDummy::name())
    {
		return true;
    }

	return false;
}

AudioDevice * AudioEngine::tryAudioDevices()
{
	bool success_ful = false;
	const QString raw_dev_name = ConfigManager::inst()->value( "audioengine", "audiodev" );
	QString dev_name = raw_dev_name;
	if( !isAudioDevNameValid( dev_name ) )
	{
		dev_name = "";
	}
	printf("[AudioEngine] init: config audiodev='%s' (valid='%s')\n",
		raw_dev_name.toUtf8().constData(), dev_name.toUtf8().constData());

	m_audioDevStartFailed = false;

	if (dev_name == AudioDummy::name())
	{
		printf("[AudioEngine] using explicitly configured Dummy backend\n");
		m_audioDevName = AudioDummy::name();
		return new AudioDummy(success_ful, this);
	}

	auto tryByName = [&](const QString& target) -> AudioDevice* {
		AudioDevice* dev = nullptr;
#ifdef LMMS_HAVE_SDL
		if (target == AudioSdl::name())
		{
			dev = new AudioSdl(success_ful, this);
			if (success_ful) { m_audioDevName = AudioSdl::name(); printf("[AudioEngine] using '%s'\n", m_audioDevName.toUtf8().constData()); return dev; }
			delete dev;
		}
#endif
#ifdef LMMS_HAVE_ALSA
		if (target == AudioAlsa::name())
		{
			dev = new AudioAlsa(success_ful, this);
			if (success_ful) { m_audioDevName = AudioAlsa::name(); printf("[AudioEngine] using '%s'\n", m_audioDevName.toUtf8().constData()); return dev; }
			delete dev;
		}
#endif
#ifdef LMMS_HAVE_PULSEAUDIO
		if (target == AudioPulseAudio::name())
		{
			dev = new AudioPulseAudio(success_ful, this);
			if (success_ful) { m_audioDevName = AudioPulseAudio::name(); printf("[AudioEngine] using '%s'\n", m_audioDevName.toUtf8().constData()); return dev; }
			delete dev;
		}
#endif
#ifdef LMMS_HAVE_SNDIO
		if (target == AudioSndio::name())
		{
			dev = new AudioSndio(success_ful, this);
			if (success_ful) { m_audioDevName = AudioSndio::name(); printf("[AudioEngine] using '%s'\n", m_audioDevName.toUtf8().constData()); return dev; }
			delete dev;
		}
#endif
#ifdef LMMS_HAVE_JACK
		if (target == AudioJack::name())
		{
			dev = new AudioJack(success_ful, this);
			if (success_ful) { m_audioDevName = AudioJack::name(); printf("[AudioEngine] using '%s'\n", m_audioDevName.toUtf8().constData()); return dev; }
			delete dev;
		}
#endif
#ifdef LMMS_HAVE_PORTAUDIO
		if (target == AudioPortAudio::name())
		{
			dev = new AudioPortAudio(success_ful, this);
			if (success_ful) { m_audioDevName = AudioPortAudio::name(); printf("[AudioEngine] using '%s'\n", m_audioDevName.toUtf8().constData()); return dev; }
			delete dev;
		}
#endif
		printf("[AudioEngine] backend '%s' failed to initialize\n", target.toUtf8().constData());
		return nullptr;
	};

	// Try the user's configured backend first; if it fails, fall back through other real
	// audio backends before resorting to AudioDummy.
	if (!dev_name.isEmpty())
	{
		if (AudioDevice* dev = tryByName(dev_name)) { return dev; }
	}

	const QStringList fallbackOrder = {
#ifdef LMMS_HAVE_SDL
		AudioSdl::name(),
#endif
#ifdef LMMS_HAVE_ALSA
		AudioAlsa::name(),
#endif
#ifdef LMMS_HAVE_PULSEAUDIO
		AudioPulseAudio::name(),
#endif
#ifdef LMMS_HAVE_SNDIO
		AudioSndio::name(),
#endif
#ifdef LMMS_HAVE_JACK
		AudioJack::name(),
#endif
#ifdef LMMS_HAVE_PORTAUDIO
		AudioPortAudio::name(),
#endif
	};

	for (const QString& candidate : fallbackOrder)
	{
		if (candidate == dev_name) { continue; }
		if (AudioDevice* dev = tryByName(candidate)) { return dev; }
	}

	printf( "No audio-driver working - falling back to dummy-audio-"
		"driver\nYou can render your songs and listen to the output "
		"files...\n" );

	m_audioDevStartFailed = true;
	m_audioDevName = AudioDummy::name();

	return new AudioDummy( success_ful, this );
}




MidiClient * AudioEngine::tryMidiClients()
{
	QString client_name = ConfigManager::inst()->value( "audioengine", "mididev" );
	if( !isMidiDevNameValid( client_name ) )
	{
		client_name = "";
	}

#ifdef LMMS_HAVE_ALSA
	if( client_name == MidiAlsaSeq::name() || client_name == "" )
	{
		auto malsas = new MidiAlsaSeq;
		if( malsas->isRunning() )
		{
			m_midiClientName = MidiAlsaSeq::name();
			return malsas;
		}
		delete malsas;
	}

	if( client_name == MidiAlsaRaw::name() || client_name == "" )
	{
		auto malsar = new MidiAlsaRaw;
		if( malsar->isRunning() )
		{
			m_midiClientName = MidiAlsaRaw::name();
			return malsar;
		}
		delete malsar;
	}
#endif

#ifdef LMMS_HAVE_JACK
	if( client_name == MidiJack::name() || client_name == "" )
	{
		auto mjack = new MidiJack;
		if( mjack->isRunning() )
		{
			m_midiClientName = MidiJack::name();
			return mjack;
		}
		delete mjack;
	}
#endif

#ifdef LMMS_HAVE_SNDIO
	if( client_name == MidiSndio::name() || client_name == "" )
	{
		MidiSndio * msndio = new MidiSndio;
		if( msndio->isRunning() )
		{
			m_midiClientName = MidiSndio::name();
			return msndio;
		}
		delete msndio;
	}
#endif

#ifdef LMMS_HAVE_WINMM
	if( client_name == MidiWinMM::name() || client_name == "" )
	{
		MidiWinMM * mwmm = new MidiWinMM;
//		if( moss->isRunning() )
		{
			m_midiClientName = MidiWinMM::name();
			return mwmm;
		}
		delete mwmm;
	}
#endif

#ifdef LMMS_BUILD_APPLE
    printf( "trying midi apple...\n" );
    if( client_name == MidiApple::name() || client_name == "" )
    {
        MidiApple * mapple = new MidiApple;
        m_midiClientName = MidiApple::name();
        printf( "Returning midi apple\n" );
        return mapple;
    }
    printf( "midi apple didn't work: client_name=%s\n", client_name.toUtf8().constData());
#endif

	if(client_name != MidiDummy::name())
	{
		if (client_name.isEmpty())
		{
			printf("Unknown MIDI-client. ");
		}
		else
		{
			printf("Couldn't create %s MIDI-client. ", client_name.toUtf8().constData());
		}
		printf("Will use dummy-MIDI-client.\n");
	}

	m_midiClientName = MidiDummy::name();

	return new MidiDummy;
}

} // namespace lmms
