/*
 * InstrumentTrack.cpp - implementation of InstrumentTrack class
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
#include "InstrumentTrack.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QSet>

#include "AudioEngine.h"
#include "AutomationClip.h"
#include "ConfigManager.h"
#include "ControllerConnection.h"
#include "DataFile.h"
#include "GuiApplication.h"
#include "Mixer.h"
#include "InstrumentTrackView.h"
#include "Instrument.h"
#include "InteractionModeManager.h"
#include "Keymap.h"
#include "LoopDeck.h"
#include "MidiClient.h"
#include "MidiClip.h"
#include "MidiRouter.h"
#include "MixHelpers.h"
#include "PatternStore.h"
#include "PatternTrack.h"
#include "PianoRoll.h"
#include "Pitch.h"
#include "ProjectJournal.h"
#include "Song.h"

namespace lmms
{


InstrumentTrack::InstrumentTrack(TrackContainer* tc) :
	Track(Track::Type::Instrument, tc),
	MidiEventProcessor(),
	m_midiPort(tr("unnamed_track"), Engine::audioEngine()->midiClient(), this, this),
	m_notes(),
	m_sustainPedalPressed(false),
	m_silentBuffersProcessed(false),
	m_previewMode(false),
	m_baseNoteModel(0, 0, NumKeys - 1, this, tr("Base note")),
	m_firstKeyModel(0, 0, NumKeys - 1, this, tr("First note")),
	m_lastKeyModel(0, 0, NumKeys - 1, this, tr("Last note")),
	m_hasAutoMidiDev(false),
	m_volumeModel(DefaultVolume, MinVolume, MaxVolume, 0.1f, this, tr("Volume")),
	m_panningModel(DefaultPanning, PanningLeft, PanningRight, 0.1f, this, tr("Panning")),
	m_audioBusHandle(tr("unnamed_track"), true, &m_volumeModel, &m_panningModel, &m_mutedModel),
	m_pitchModel(0, MinPitchDefault, MaxPitchDefault, 1, this, tr("Pitch")),
	m_pitchRangeModel(1, 1, 60, this, tr("Pitch range")),
	m_mixerChannelModel(this),
	m_useMasterPitchModel(true, this, tr("Master pitch")),
	m_instrument(nullptr),
	m_soundShaping(this),
	m_midiFxChain(this),
	m_modulatorRack(this),
	m_livePitchUid(MidiLivePitchBus::allocateTrackUid()),
	m_piano(this),
	m_microtuner()
{
	m_pitchModel.setCenterValue( 0 );
	m_pitchModel.setStrictStepSize(true);
	m_panningModel.setCenterValue( DefaultPanning );
	m_baseNoteModel.setInitValue( DefaultKey );
	m_firstKeyModel.setInitValue(0);
	m_lastKeyModel.setInitValue(NumKeys - 1);

	m_volumeModel.setParamKey(QStringLiteral("vol"));
	m_panningModel.setParamKey(QStringLiteral("pan"));
	m_pitchModel.setParamKey(QStringLiteral("pitch"));
	m_pitchRangeModel.setParamKey(QStringLiteral("pitchrange"));
	m_mixerChannelModel.setParamKey(QStringLiteral("mixch"));
	m_baseNoteModel.setParamKey(QStringLiteral("basenote"));
	m_firstKeyModel.setParamKey(QStringLiteral("firstkey"));
	m_lastKeyModel.setParamKey(QStringLiteral("lastkey"));
	m_useMasterPitchModel.setParamKey(QStringLiteral("usemasterpitch"));

	for( int i = 0; i < NumKeys; ++i )
	{
		m_notes[i] = nullptr;
		m_runningMidiNotes[i] = 0;
	}


	// Initialize the m_midiCCEnabled variable, but it's actually going to be connected
	// to a LedButton
	m_midiCCEnable = std::make_unique<BoolModel>(false, nullptr, tr("Enable/Disable MIDI CC"));
	m_midiCCEnable->setParamKey(QStringLiteral("enablecc"));

	// Initialize the MIDI CC controller models and connect them to the method that processes
	// the midi cc events
	for (int i = 0; i < MidiControllerCount; ++i)
	{
		m_midiCCModel[i] = std::make_unique<FloatModel>(0.0f, 0.0f, 127.0f, 1.0f,
			nullptr, tr("CC Controller %1").arg(i));
		m_midiCCModel[i]->setParamKey(QStringLiteral("cc%1").arg(i));

		connect(m_midiCCModel[i].get(), &FloatModel::dataChanged,
			this, [this, i]{ processCCEvent(i); }, Qt::DirectConnection);
	}

	setName( tr( "Default preset" ) );

	connect(&m_baseNoteModel, SIGNAL(dataChanged()), this, SLOT(updateBaseNote()), Qt::DirectConnection);
	connect(&m_pitchModel, SIGNAL(dataChanged()), this, SLOT(updatePitch()), Qt::DirectConnection);
	connect(&m_pitchRangeModel, SIGNAL(dataChanged()), this, SLOT(updatePitchRange()), Qt::DirectConnection);
	connect(&m_mixerChannelModel, SIGNAL(dataChanged()), this, SLOT(updateMixerChannel()), Qt::DirectConnection);

	autoAssignMidiDevice(true);
}



bool InstrumentTrack::keyRangeImport() const
{
	return m_microtuner.enabled() && m_microtuner.keyRangeImport();
}


bool InstrumentTrack::isKeyMapped(int key) const
{
	if (key < firstKey() || key > lastKey()) {return false;}
	if (!m_microtuner.enabled()) {return true;}

	Song *song = Engine::getSong();
	if (!song) {return false;}

	return song->getKeymap(m_microtuner.currentKeymap())->getDegree(key) != -1;
}


int InstrumentTrack::firstKey() const
{
	if (keyRangeImport())
	{
		return Engine::getSong()->getKeymap(m_microtuner.currentKeymap())->getFirstKey();
	}
	else
	{
		return m_firstKeyModel.value();
	}
}


int InstrumentTrack::lastKey() const
{
	if (keyRangeImport())
	{
		return Engine::getSong()->getKeymap(m_microtuner.currentKeymap())->getLastKey();
	}
	else
	{
		return m_lastKeyModel.value();
	}
}


int InstrumentTrack::baseNote() const
{
	int mp = m_useMasterPitchModel.value() ? Engine::getSong()->masterPitch() : 0;

	if (keyRangeImport())
	{
		return Engine::getSong()->getKeymap(m_microtuner.currentKeymap())->getBaseKey() - mp;
	}
	else
	{
		return m_baseNoteModel.value() - mp;
	}
}


float InstrumentTrack::baseFreq() const
{
	if (m_microtuner.enabled())
	{
		return Engine::getSong()->getKeymap(m_microtuner.currentKeymap())->getBaseFreq();
	}
	else
	{
		return DefaultBaseFreq;
	}
}



InstrumentTrack::~InstrumentTrack()
{
	if (auto* imm = InteractionModeManager::instance())
	{
		imm->notifyTrackInvalidated(this);
	}
	MidiRouter::instance()->clearFocusedTrack(this);
	// De-assign midi device
	if (s_autoAssignedTrack == this)
	{
		if (m_hasAutoMidiDev)
		{
			autoAssignMidiDevice(false);
		}
		s_autoAssignedTrack = nullptr;
	}

	// Detach from LoopDeckEngine BEFORE silenceAllNotes() so the RT audio thread
	// cannot spawn new NotePlayHandles on this track mid-destruction.
	if (auto* ae = Engine::audioEngine(); ae && ae->loopDeck())
	{
		ae->loopDeck()->detachInstrumentTrack(this);
	}

	// kill all running notes and the iph
	silenceAllNotes( true );
	MidiLivePitchBus::unregisterTrack(m_livePitchUid);

	// now we're save deleting the instrument
	m_audioBusHandle.setInstrument(nullptr);
	if( m_instrument ) delete m_instrument;
}




void InstrumentTrack::processAudioBuffer( SampleFrame* buf, const f_cnt_t frames, NotePlayHandle* n )
{
	// we must not play the sound if this InstrumentTrack is muted —
	// except when a soloed LoopStateTrack (Virtual Pattern) is borrowing this
	// InstrumentTrack for its own MIDI loops (and NOT for this track's own Song/Pattern clips).
	const bool soloBypass = m_loopStateSoloBypass.load(std::memory_order_relaxed);
	const bool mutedForHandle = isMuted()
		&& (!soloBypass || (n && n->origin() != NotePlayHandle::Origin::MidiInput));
	if( mutedForHandle || ( Engine::getSong()->playMode() != Song::PlayMode::MidiClip &&
				n && n->isPatternTrackMuted() ) || ! m_instrument )
	{
		return;
	}

	// Test for silent input data if instrument provides a single stream only (i.e. driven by InstrumentPlayHandle)
	// We could do that in all other cases as well but the overhead for silence test is bigger than
	// what we potentially save. While playing a note, a NotePlayHandle-driven instrument will produce sound in
	// 99 of 100 cases so that test would be a waste of time.
	if (m_instrument->isSingleStreamed() && MixHelpers::isSilent(buf, frames))
	{
		// at least pass one silent buffer to allow
		if( m_silentBuffersProcessed )
		{
			// skip further processing
			return;
		}
		m_silentBuffersProcessed = true;
	}
	else
	{
		m_silentBuffersProcessed = false;
	}

	// get volume knob data
	static const float DefaultVolumeRatio = 1.0f / DefaultVolume;
	/*ValueBuffer * volBuf = m_volumeModel.valueBuffer();
	float v_scale = volBuf
		? 1.0f
		: getVolume() * DefaultVolumeRatio;*/

	// instruments using instrument-play-handles will call this method
	// without any knowledge about notes, so they pass NULL for n, which
	// is no problem for us since we just bypass the envelopes+LFOs
	if (!m_instrument->isSingleStreamed() && n != nullptr)
	{
		const f_cnt_t offset = n->noteOffset();
		m_soundShaping.processAudioBuffer( buf + offset, frames - offset, n );
		const float vol = ( (float) n->getVolume() * DefaultVolumeRatio );
		const panning_t pan = std::clamp(n->getPanning(), PanningLeft, PanningRight);
		StereoVolumeVector vv = panningToVolumeVector( pan, vol );
		for( f_cnt_t f = offset; f < frames; ++f )
		{
			for( int c = 0; c < 2; ++c )
			{
				buf[f][c] *= vv.vol[c];
			}
		}
	}
}




MidiEvent InstrumentTrack::applyMasterKey( const MidiEvent& event )
{
	MidiEvent copy( event );
	switch( event.type() )
	{
		case MidiNoteOn:
		case MidiNoteOff:
		case MidiKeyPressure:
			copy.setKey( masterKey( event.key() ) );
			break;
		case MidiMetaEvent:
			if (event.metaEvent() == MidiNotePanning || event.metaEvent() == MidiNoteTuning)
			{
				copy.setKey( masterKey( event.key() ) );
			}
			break;
		default:
			break;
	}
	return copy;
}




void InstrumentTrack::processCCEvent(int controller)
{
	// Does nothing if the LED is disabled
	if (!m_midiCCEnable->value()) { return; }

	auto channel = static_cast<uint8_t>(midiPort()->realOutputChannel());
	auto cc = static_cast<uint16_t>(controller);
	auto value = static_cast<uint16_t>(m_midiCCModel[controller]->value());

	// Process the MIDI CC event as an input event but with source set to Internal
	// so we can know LMMS generated the event, not a controller, and can process it during
	// the project export
	processInEvent(MidiEvent(MidiControlChange, channel, cc, value, nullptr, MidiEvent::Source::Internal));
}




void InstrumentTrack::processInEvent( const MidiEvent& event, const TimePos& time, f_cnt_t offset )
{
	if (Engine::getSong()->isExporting() && event.source() == MidiEvent::Source::External)
	{
		return;
	}

	if (auto* ae = Engine::audioEngine(); ae && ae->loopDeck() && ae->loopDeck()->isActiveRT())
	{
		ae->loopDeck()->captureLiveMidiRT(this, event);
	}

	bool eventHandled = false;

	switch( event.type() )
	{
		// we don't send MidiNoteOn, MidiNoteOff and MidiKeyPressure
		// events to instrument as NotePlayHandle will send them on its
		// own
		case MidiNoteOn:
			if( event.velocity() > 0 )
			{
				m_modNoteTriggerCounter.fetch_add(1, std::memory_order_relaxed);
				if (m_midiFxChain.hasEnabledDevices())
				{
					if (event.key() >= firstKey() && event.key() <= lastKey())
					{
						m_midiFxChain.pushLiveMidiEvent(
							MidiFxEvent::Type::NoteOn,
							event.key(),
							event.volume(midiPort()->baseVelocity()),
							DefaultPanning,
							offset);
					}
					eventHandled = true;
					break;
				}

				// Play live MIDI notes within configured bounds. If the same key is still active
				// (e.g. rapid e-drum rolls / double-kick faster than pad gate time), cleanly release
				// the previous handle first so strikes are never silently dropped.
				if (event.key() >= firstKey() && event.key() <= lastKey())
				{
					if (m_notes[event.key()] != nullptr)
					{
						Engine::audioEngine()->requestChangeInModel();
						if (m_notes[event.key()] != nullptr)
						{
							m_notes[event.key()]->noteOff( offset );
							if (isSustainPedalPressed() &&
								m_notes[event.key()]->origin() ==
								NotePlayHandle::Origin::MidiInput)
							{
								m_sustainedNotes << m_notes[event.key()];
							}
							m_notes[event.key()] = nullptr;
						}
						Engine::audioEngine()->doneChangeInModel();
					}

					NotePlayHandle* nph =
						NotePlayHandleManager::acquire(
								this, offset,
								std::numeric_limits<f_cnt_t>::max() / 2,
								Note(TimePos(), Engine::getSong()->getPlayPos(Engine::getSong()->playMode()),
										event.key(), event.volume(midiPort()->baseVelocity())),
								nullptr, event.channel(),
								NotePlayHandle::Origin::MidiInput);
					m_notes[event.key()] = nph;
					if( ! Engine::audioEngine()->addPlayHandle( nph ) )
					{
						m_notes[event.key()] = nullptr;
					}
				}
				eventHandled = true;
				break;
			}

		case MidiNoteOff:
			if( event.key() >= 0 && event.key() < NumKeys && m_notes[event.key()] != nullptr )
			{
				// do actual note off and remove internal reference to NotePlayHandle (which itself will
				// be deleted later automatically)
				Engine::audioEngine()->requestChangeInModel();
				m_notes[event.key()]->noteOff( offset );
				if (isSustainPedalPressed() &&
					m_notes[event.key()]->origin() ==
					NotePlayHandle::Origin::MidiInput)
				{
					m_sustainedNotes << m_notes[event.key()];
				}
				m_notes[event.key()] = nullptr;
				Engine::audioEngine()->doneChangeInModel();
			}
			if (hasPendingMidiFxWork() && event.key() >= 0 && event.key() < NumKeys)
			{
				m_midiFxChain.pushLiveMidiEvent(
					MidiFxEvent::Type::NoteOff,
					event.key(),
					DefaultVolume,
					DefaultPanning,
					offset);
			}
			eventHandled = true;
			break;

		case MidiKeyPressure:
			if( event.key() >= 0 && event.key() < NumKeys && m_notes[event.key()] != nullptr )
			{
				// setVolume() calls processOutEvent() with MidiKeyPressure so the
				// attached instrument will receive the event as well
				m_notes[event.key()]->setVolume( event.volume( midiPort()->baseVelocity() ) );
			}
			else if (instrument())
			{
				instrument()->handleMidiEvent(event, time, offset);
			}
			eventHandled = true;
			break;

		case MidiPitchBend:
			// updatePitch() is connected to m_pitchModel::dataChanged() which will send out
			// MidiPitchBend events
			m_pitchModel.setValue( m_pitchModel.minValue() + event.pitchBend() * m_pitchModel.range() / MidiMaxPitchBend );
			break;

		case MidiControlChange:
			if( event.controllerNumber() == MidiControllerSustain )
			{
				if( event.controllerValue() > MidiMaxControllerValue/2 )
				{
					m_sustainPedalPressed = true;
				}
				else if (isSustainPedalPressed())
				{
					for (NotePlayHandle* nph : m_sustainedNotes)
					{
						if (nph && nph->isReleased())
						{
							if( nph->origin() ==
								NotePlayHandle::Origin::MidiInput)
							{
								nph->setLength(
									TimePos( static_cast<f_cnt_t>(
									nph->totalFramesPlayed() /
									Engine::framesPerTick() ) ) );
								midiNoteOff( *nph );
							}
						}
					}
					m_sustainedNotes.clear();
					m_sustainPedalPressed = false;
				}
			}
			if( event.controllerNumber() == MidiControllerAllSoundOff ||
				event.controllerNumber() == MidiControllerAllNotesOff ||
				event.controllerNumber() == MidiControllerOmniOn ||
				event.controllerNumber() == MidiControllerOmniOff ||
				event.controllerNumber() == MidiControllerMonoOn ||
				event.controllerNumber() == MidiControllerPolyOn )
			{
				silenceAllNotes();
			}
			break;

		case MidiMetaEvent:
			// handle special cases such as note panning
			switch( event.metaEvent() )
			{
				case MidiNotePanning:
					if( event.key() >= 0 && event.key() < NumKeys && m_notes[event.key()] != nullptr )
					{
						eventHandled = true;
						m_notes[event.key()]->setPanning( event.panning() );
					}
					break;
				default:
					qWarning( "InstrumentTrack: unhandled MIDI meta event: %i", event.metaEvent() );
					break;
			}
			break;

		default:
			break;
	}

	// If the event wasn't handled, check if there's a loaded instrument and if so send the
	// event to it. If it returns false means the instrument didn't handle the event, so we trigger a warning.
	if (eventHandled == false && !(instrument() && instrument()->handleMidiEvent(event, time, offset)))
	{
		qWarning("InstrumentTrack: unhandled MIDI event %d", event.type());
	}

}




void InstrumentTrack::processOutEvent( const MidiEvent& event, const TimePos& time, f_cnt_t offset )
{
	// do nothing if we do not have an instrument instance (e.g. when loading settings)
	if( m_instrument == nullptr )
	{
		return;
	}

	const MidiEvent transposedEvent = applyMasterKey( event );
	const int key = transposedEvent.key();

	// If we have a selected output midi channel between 1-16, we will use that channel to handle the midi event.
	// But if our selected midi output channel is 0 ("--"), we will use the event channel instead.
	const auto handleEventOutputChannel = midiPort()->outputChannel() == 0
		? event.channel()
		: midiPort()->realOutputChannel();

	switch( event.type() )
	{
		case MidiNoteOn:
			m_midiNotesMutex.lock();
			m_piano.setKeyState( event.key(), true );	// event.key() = original key
			MidiLivePitchBus::publishNoteOn(m_livePitchUid, event.key());

			if( key >= 0 && key < NumKeys )
			{
				if( m_runningMidiNotes[key] > 0 )
				{
					m_instrument->handleMidiEvent( MidiEvent( MidiNoteOff, handleEventOutputChannel, key, 0 ), time, offset );
				}
				++m_runningMidiNotes[key];
				m_instrument->handleMidiEvent( MidiEvent( MidiNoteOn, handleEventOutputChannel, key, event.velocity() ), time, offset );

			}
			m_midiNotesMutex.unlock();
			emit newNote();
			break;

		case MidiNoteOff:
			m_midiNotesMutex.lock();
			m_piano.setKeyState( event.key(), false );	// event.key() = original key
			MidiLivePitchBus::publishNoteOff(m_livePitchUid, event.key());

			if( key >= 0 && key < NumKeys && --m_runningMidiNotes[key] <= 0 )
			{
				m_instrument->handleMidiEvent( MidiEvent( MidiNoteOff, handleEventOutputChannel, key, 0 ), time, offset );
			}
			m_midiNotesMutex.unlock();
			emit endNote();
			break;

		default:
			m_instrument->handleMidiEvent( transposedEvent, time, offset );
			break;
	}

	// if appropriate, midi-port does further routing
	m_midiPort.processOutEvent( event, time );
}




void InstrumentTrack::silenceAllNotes( bool removeIPH )
{
	m_midiNotesMutex.lock();
	for( int i = 0; i < NumKeys; ++i )
	{
		m_notes[i] = nullptr;
		m_runningMidiNotes[i] = 0;
	}
	m_midiNotesMutex.unlock();
	MidiLivePitchBus::clearTrack(m_livePitchUid);

	auto* ae = Engine::audioEngine();
	if (ae) { ae->requestChangeInModel(); }
	// invalidate all NotePlayHandles and PresetPreviewHandles linked to this track
	m_processHandles.clear();
	for (auto& slot : m_activeFxNotes)
	{
		slot.active = false;
		slot.tag = 0;
		slot.handle = nullptr;
	}
	m_hasActiveFxNotes.store(false, std::memory_order_release);
	m_midiFxPatternTrack = nullptr;
	m_midiFxChain.reset();

	if (ae)
	{
		auto flags = PlayHandle::Type::NotePlayHandle | PlayHandle::Type::PresetPreviewHandle;
		if( removeIPH )
		{
			flags |= PlayHandle::Type::InstrumentPlayHandle;
		}
		ae->removePlayHandlesOfTypes( this, flags );
		ae->doneChangeInModel();
	}
}

void InstrumentTrack::clearActiveFxNoteHandle(NotePlayHandle* nph)
{
	if (!nph) { return; }
	bool anyActive = false;
	for (auto& slot : m_activeFxNotes)
	{
		if (slot.active)
		{
			if (slot.handle == nph)
			{
				slot.active = false;
				slot.tag = 0;
				slot.handle = nullptr;
			}
			else
			{
				anyActive = true;
			}
		}
	}
	m_hasActiveFxNotes.store(anyActive, std::memory_order_release);
}

void InstrumentTrack::processMidiFxBlock(f_cnt_t frames)
{
	if (frames <= 0) { return; }

	if (!m_instrument)
	{
		for (auto& slot : m_activeFxNotes)
		{
			slot.active = false;
			slot.tag = 0;
			slot.handle = nullptr;
		}
		m_hasActiveFxNotes.store(false, std::memory_order_release);
		return;
	}

	if (!m_midiFxChain.hasEnabledDevices() && !m_midiFxChain.hasPendingClipCodeWork())
	{
		for (auto& slot : m_activeFxNotes)
		{
			if (slot.active && slot.handle != nullptr)
			{
				slot.handle->noteOff(0);
			}
			slot.active = false;
			slot.tag = 0;
			slot.handle = nullptr;
		}
		m_hasActiveFxNotes.store(false, std::memory_order_release);
		m_midiFxChain.reset();
		return;
	}

	std::array<MidiFxEvent, MidiFxChain::kMaxEventsPerBlock> events{};
	auto* song = Engine::getSong();
	const double bpm = static_cast<double>(song->getTempo());
	const double sampleRate = static_cast<double>(Engine::audioEngine()->outputSampleRate());
	const int currentBar = std::max(0, static_cast<int>(song->getPlayPos(song->playMode()).getBar()));
	const size_t count = m_midiFxChain.processBlock(frames, bpm, sampleRate, events.data(), events.size(), currentBar);

	// Track events whose NoteOn and NoteOff both fall inside this same block so we
	// pass exact short lengthFrames to NotePlayHandle (avoids premature m_released before play()).
	std::array<bool, MidiFxChain::kMaxEventsPerBlock> handledOff{};

	for (size_t i = 0; i < count; ++i)
	{
		const MidiFxEvent& ev = events[i];
		const f_cnt_t offset = std::clamp<f_cnt_t>(ev.frameOffset, 0, frames - 1);

		if (ev.type == MidiFxEvent::Type::NoteOn)
		{
			if (ev.key < firstKey() || ev.key > lastKey())
			{
				continue;
			}
			m_modNoteTriggerCounter.fetch_add(1, std::memory_order_relaxed);

			// Look ahead in this same block for a matching NoteOff for this tag
			f_cnt_t handleFrames = std::numeric_limits<f_cnt_t>::max() / 2;
			bool closesThisBlock = false;
			if (ev.tag != 0)
			{
				for (size_t j = i + 1; j < count; ++j)
				{
					if (!handledOff[j] && events[j].type == MidiFxEvent::Type::NoteOff && events[j].tag == ev.tag)
					{
						const f_cnt_t offOffset = std::clamp<f_cnt_t>(events[j].frameOffset, offset, frames - 1);
						handleFrames = std::max<f_cnt_t>(1, offOffset - offset);
						handledOff[j] = true;
						closesThisBlock = true;
						break;
					}
				}
			}

			Note note(
				TimePos(DefaultTicksPerBar / 16),
				TimePos(0),
				ev.key,
				static_cast<volume_t>(ev.volume),
				static_cast<panning_t>(ev.panning));
			NotePlayHandle* nph = NotePlayHandleManager::acquire(this, offset, handleFrames, note);
			if (m_midiFxPatternTrack)
			{
				nph->setPatternTrack(m_midiFxPatternTrack);
			}
			if (Engine::audioEngine()->addPlayHandle(nph))
			{
				if (!closesThisBlock)
				{
					for (auto& slot : m_activeFxNotes)
					{
						if (!slot.active)
						{
							slot.active = true;
							slot.tag = ev.tag;
							slot.key = ev.key;
							slot.handle = nph;
							break;
						}
					}
				}
			}
		}
		else
		{
			if (handledOff[i]) { continue; }
			for (auto& slot : m_activeFxNotes)
			{
				if (!slot.active) { continue; }
				if ((ev.tag != 0 && slot.tag == ev.tag) || (ev.tag == 0 && slot.key == ev.key))
				{
					if (slot.handle != nullptr)
					{
						slot.handle->noteOff(offset);
					}
					slot.active = false;
					slot.tag = 0;
					slot.handle = nullptr;
					break;
				}
			}
		}
	}

	bool anyActive = false;
	for (const auto& slot : m_activeFxNotes)
	{
		if (slot.active) { anyActive = true; break; }
	}
	m_hasActiveFxNotes.store(anyActive, std::memory_order_release);
}

int InstrumentTrack::bakeMidiFxToClip(MidiClip* clip, bool bypassChainAfter)
{
	if (!clip) { return 0; }

	const double bpm = static_cast<double>(Engine::getSong()->getTempo());
	const double sampleRate = static_cast<double>(Engine::audioEngine()->outputSampleRate());
	const std::vector<Note> baked = m_midiFxChain.bakeClip(*clip, bpm, sampleRate);

	ProjectJournal::ScopedMacro macro(
		Engine::projectJournal(),
		tr("Bake MIDI FX — %1").arg(name()),
		QStringLiteral("MIDI FX"));
	clip->addJournalCheckPoint(tr("Bake MIDI FX — %1").arg(name()), QStringLiteral("MIDI FX"));

	Engine::audioEngine()->requestChangeInModel();
	if (clip->isCodeMode())
	{
		clip->setCodeMode(false, false);
	}
	clip->clearNotes();
	for (const Note& n : baked)
	{
		clip->addNote(n, false);
	}
	clip->updateLength();
	Engine::audioEngine()->doneChangeInModel();

	if (bypassChainAfter)
	{
		m_midiFxChain.setAllEnabled(false);
	}

	return static_cast<int>(baked.size());
}




f_cnt_t InstrumentTrack::beatLen( NotePlayHandle * _n ) const
{
	if( m_instrument != nullptr )
	{
		const f_cnt_t len = m_instrument->beatLen( _n );
		if( len > 0 )
		{
			return len;
		}
	}
	return m_soundShaping.envFrames();
}




void InstrumentTrack::playNote( NotePlayHandle* n, SampleFrame* workingBuffer )
{
	// Note: under certain circumstances the working buffer is a nullptr.
	// These cases are triggered in PlayHandle::doProcessing when the play method is called with a nullptr.
	// TODO: Find out if we can skip processing at a higher level if the buffer is nullptr.

	if( n->isMasterNote() == false && m_instrument != nullptr )
	{
		// all is done, so now lets play the note!
		m_instrument->playNote( n, workingBuffer );

		// This is effectively the same as checking if workingBuffer is not a nullptr.
		// Calling processAudioBuffer with a nullptr leads to crashes. Hence the check.
		if (n->usesBuffer())
		{
			const f_cnt_t frames = n->framesLeftForCurrentPeriod();
			const f_cnt_t offset = n->noteOffset();
			processAudioBuffer(workingBuffer, frames + offset, n);
		}
	}
}




QString InstrumentTrack::instrumentName() const
{
	if( m_instrument != nullptr )
	{
		return m_instrument->displayName();
	}
	return QString();
}




void InstrumentTrack::deleteNotePluginData( NotePlayHandle* n )
{
	if( m_instrument != nullptr )
	{
		m_instrument->deleteNotePluginData( n );
	}
}




void InstrumentTrack::setName(const QString& new_name)
{
	Track::setName(new_name);
	m_midiPort.setName(name());
	m_audioBusHandle.setName(name());
}






void InstrumentTrack::updateBaseNote()
{
	Engine::audioEngine()->requestChangeInModel();
	for (const auto& processHandle : m_processHandles)
	{
		processHandle->setFrequencyUpdate();
	}
	Engine::audioEngine()->doneChangeInModel();
}




void InstrumentTrack::updatePitch()
{
	updateBaseNote();

	processOutEvent( MidiEvent( MidiPitchBend, midiPort()->realOutputChannel(), midiPitch() ) );
}




void InstrumentTrack::updatePitchRange()
{
	const int r = m_pitchRangeModel.value();
	m_pitchModel.setRange( MinPitchDefault * r, MaxPitchDefault * r );

	processOutEvent( MidiEvent( MidiControlChange, midiPort()->realOutputChannel(),
								MidiControllerRegisteredParameterNumberLSB, MidiPitchBendSensitivityRPN & 0x7F ) );
	processOutEvent( MidiEvent( MidiControlChange, midiPort()->realOutputChannel(),
								MidiControllerRegisteredParameterNumberMSB, ( MidiPitchBendSensitivityRPN >> 8 ) & 0x7F ) );
	processOutEvent( MidiEvent( MidiControlChange, midiPort()->realOutputChannel(), MidiControllerDataEntry, midiPitchRange() ) );
}




void InstrumentTrack::updateMixerChannel()
{
	m_audioBusHandle.setNextMixerChannel(m_mixerChannelModel.value());
}

int InstrumentTrack::masterKey( int _midi_key ) const
{

	int key = baseNote();
	return std::clamp(_midi_key - (key - DefaultKey), 0, NumKeys);
}




void InstrumentTrack::removeMidiPortNode( DataFile & _dataFile )
{
	QDomNodeList n = _dataFile.elementsByTagName( "midiport" );
	n.item( 0 ).parentNode().removeChild( n.item( 0 ) );
}




bool InstrumentTrack::play( const TimePos & _start, const f_cnt_t _frames,
							const f_cnt_t _offset, int _clip_num )
{
	if( ! m_instrument || ! tryLock() )
	{
		return false;
	}
	if (isMuted()
		&& Engine::getSong()
		&& Engine::getSong()->playMode() != Song::PlayMode::MidiClip
		&& Engine::getSong()->hasSoloedLoopStateTrack())
	{
		// When a Virtual Pattern (LoopStateTrack) is soloed, this InstrumentTrack
		// may have solo-bypass enabled to render the LoopState's MIDI loops; never
		// let this track's own Song Editor / Pattern clips fire notes into it.
		unlock();
		return false;
	}
	const float frames_per_tick = Engine::framesPerTick();

	clipVector clips;
	class PatternTrack * pattern_track = nullptr;
	if( _clip_num >= 0 )
	{
		Clip * clip = getClip( _clip_num );
		clips.push_back( clip );
		if (trackContainer() == Engine::patternStore())
		{
			pattern_track = PatternTrack::findPatternTrack(_clip_num);
		}
	}
	else
	{
		getClipsInRange( clips, _start, _start + static_cast<int>(
					_frames / frames_per_tick ) );
	}

	// Handle automation: detuning
	for (const auto& processHandle : m_processHandles)
	{
		processHandle->processTimePos(
			_start, m_pitchModel.value(), gui::getGUI() && gui::getGUI()->pianoRoll()->isRecording());
	}

	if ( clips.size() == 0 )
	{
		unlock();
		return false;
	}

	bool played_a_note = false;	// will be return variable

	for (const auto& clip : clips)
	{
		auto c = dynamic_cast<MidiClip*>(clip);
		// everything which is not a MIDI clip won't be played
		// A MIDI clip playing in the Piano Roll window will always play
		if (c == nullptr || (Engine::getSong()->playMode() != Song::PlayMode::MidiClip && clip->isMuted()))
		{
			continue;
		}
		TimePos cur_start = _start;
		if( _clip_num < 0 )
		{
			cur_start -= c->startPosition() + c->startTimeOffset();
		}

		// get all notes from the given clip...
		const NoteVector & notes = c->notes();
		// ...and set our index to zero
		auto nit = notes.begin();

		const bool isPatternClip = (_clip_num >= 0 && trackContainer() == Engine::patternStore());
		const bool isPatternBeatClip = (isPatternClip && c->type() == MidiClip::Type::BeatClip);
		const bool isPatternLoopClip = (isPatternClip && (c->type() == MidiClip::Type::BeatClip || c->isCodeMode()));
		const tick_t clipEndTick = isPatternLoopClip
			? std::max<tick_t>(1, c->stepLoopTicks())
			: static_cast<tick_t>(c->length() - c->startTimeOffset());
		const tick_t blockRelTick = isPatternLoopClip
			? cur_start.getTicks()
			: (cur_start.getTicks() + c->startTimeOffset().getTicks());
		const tick_t blockLenTicks = isPatternLoopClip
			? clipEndTick
			: std::max<tick_t>(1, c->length().getTicks());
		const f_cnt_t fptInt = std::max<f_cnt_t>(1, static_cast<f_cnt_t>(std::lround(frames_per_tick)));
		if (m_midiFxChain.hasEnabledPatternGenerator()
			&& blockRelTick >= 0 && blockRelTick < blockLenTicks)
		{
			m_midiFxPatternTrack = pattern_track;
			m_midiFxChain.pushClipTickSpan(
				blockRelTick,
				blockLenTicks,
				_offset,
				fptInt,
				reinterpret_cast<uintptr_t>(c));
			played_a_note = true;
		}
		if (c->isCodeMode())
		{
			if (blockRelTick >= 0 && blockRelTick < blockLenTicks)
			{
				const tick_t barTicks = std::max<tick_t>(1, TimePos::ticksPerBar());
				if ((blockRelTick % barTicks) == 0)
				{
					c->promoteQueuedCodeSnapshotRt();
				}
				if (const auto* snap = c->rtCodeSnapshot())
				{
					m_midiFxPatternTrack = pattern_track;
					m_midiFxChain.pushClipCodeTickSpan(
						snap,
						blockRelTick,
						blockLenTicks,
						_offset,
						fptInt,
						reinterpret_cast<uintptr_t>(c));
					played_a_note = true;
				}
			}
			continue;
		}

		const float swingPct = isPatternBeatClip ? Engine::patternStore()->swingPercent() : 0.0f;
		const tick_t stepSpan = isPatternBeatClip ? c->stepSpanTicks() : 0;
		const tick_t swingDelayTicks = (swingPct > 0.0f && stepSpan > 1)
			? static_cast<tick_t>(std::lround((static_cast<double>(swingPct) / 100.0) * (static_cast<double>(stepSpan) / 3.0)))
			: 0;

		// very effective algorithm for playing notes that are
		// posated within the current sample-frame

		if( cur_start > 0 )
		{
			// skip notes which end before start-bar (account for swing delay on step notes)
			while( nit != notes.end() && ( *nit )->endPos() + swingDelayTicks < cur_start )
			{
				++nit;
			}
		}

		// Collect slide notes starting at cur_start so regular notes starting on the
		// exact same tick are spawned first before slides attach to them.
		struct PendingSlide
		{
			int targetKey;
			int durationTicks;
		};
		std::vector<PendingSlide> pendingSlides;

		while (nit != notes.end() && (*nit)->pos() < clipEndTick)
		{
			const auto currentNote = *nit;
			tick_t effectivePos = currentNote->pos();
			if (isPatternBeatClip && swingDelayTicks > 0 && currentNote->type() == Note::Type::Step)
			{
				const int stepIdx = c->stepIndexForTick(currentNote->pos());
				if (stepIdx >= 0 && (stepIdx & 1) == 1)
				{
					effectivePos = std::min<tick_t>(effectivePos + swingDelayTicks, clipEndTick - 1);
				}
			}

			// Skip any notes not at the current time pos or not overlapping with the start.
			if (!(effectivePos == cur_start
				|| (cur_start == -c->startTimeOffset() && effectivePos < cur_start && (*nit)->endPos() > cur_start)))
			{
				++nit;
				continue;
			}

			// Calculate the overlap of the note over the clip end.
			const auto noteOverlap = std::max<tick_t>(0, (effectivePos + currentNote->length()) - clipEndTick);
			const int remainingTicks = std::max(1, static_cast<int>((effectivePos + currentNote->length()) - cur_start - noteOverlap));

			if (currentNote->isSlide())
			{
				pendingSlides.push_back(PendingSlide{ currentNote->key(), remainingTicks });
				++nit;
				continue;
			}

			// If the note is a Step Note, frames will be 0 so the NotePlayHandle
			// plays for the whole length of the sample
			const auto noteFrames = currentNote->type() == Note::Type::Step
				? 0
				: remainingTicks * frames_per_tick;

			m_modNoteTriggerCounter.fetch_add(1, std::memory_order_relaxed);

			if (m_midiFxChain.hasEnabledDevices())
			{
				m_midiFxPatternTrack = pattern_track;
				m_midiFxChain.pushSequencedNote(
					currentNote->key(),
					currentNote->getVolume(),
					currentNote->getPanning(),
					_offset,
					static_cast<f_cnt_t>(noteFrames),
					currentNote->type() == Note::Type::Step);
				played_a_note = true;
				++nit;
				continue;
			}

			NotePlayHandle* notePlayHandle = NotePlayHandleManager::acquire(this, _offset, noteFrames, *currentNote);
			notePlayHandle->setPatternTrack(pattern_track);
			// are we playing global song?
			if( _clip_num < 0 )
			{
				// then set song-global offset of clip in order to
				// properly perform the note detuning
				notePlayHandle->setSongGlobalParentOffset( c->startPosition() + c->startTimeOffset());
			}

			Engine::audioEngine()->addPlayHandle( notePlayHandle );
			played_a_note = true;
			++nit;
		}

		for (const auto& slide : pendingSlides)
		{
			for (const auto& processHandle : m_processHandles)
			{
				if (processHandle && !processHandle->isReleased())
				{
					processHandle->startSlide(slide.targetKey, _start, slide.durationTicks);
				}
			}
		}
	}
	unlock();
	return played_a_note;
}




Clip* InstrumentTrack::createClip(const TimePos & pos)
{
	auto p = new MidiClip(this);
	p->movePosition(pos);
	return p;
}




gui::TrackView* InstrumentTrack::createView( gui::TrackContainerView* tcv )
{
	return new gui::InstrumentTrackView( this, tcv );
}




void InstrumentTrack::saveTrackSpecificSettings(QDomDocument& doc, QDomElement& thisElement, bool presetMode)
{
	m_volumeModel.saveSettings( doc, thisElement, "vol" );
	m_panningModel.saveSettings( doc, thisElement, "pan" );
	m_pitchModel.saveSettings( doc, thisElement, "pitch" );
	m_pitchRangeModel.saveSettings( doc, thisElement, "pitchrange" );

	m_mixerChannelModel.saveSettings( doc, thisElement, "mixch" );
	m_baseNoteModel.saveSettings( doc, thisElement, "basenote" );
	m_firstKeyModel.saveSettings(doc, thisElement, "firstkey");
	m_lastKeyModel.saveSettings(doc, thisElement, "lastkey");
	m_useMasterPitchModel.saveSettings( doc, thisElement, "usemasterpitch");
	m_microtuner.saveSettings(doc, thisElement);

	// Save MIDI CC stuff
	m_midiCCEnable->saveSettings(doc, thisElement, "enablecc");
	QDomElement midiCC = doc.createElement("midicontrollers");
	thisElement.appendChild(midiCC);
	for (int i = 0; i < MidiControllerCount; ++i)
	{
		m_midiCCModel[i]->saveSettings(doc, midiCC, "cc" + QString::number(i));
	}

	if( m_instrument != nullptr )
	{
		QDomElement i = doc.createElement( "instrument" );
		i.setAttribute( "name", m_instrument->descriptor()->name );
		QDomElement ins = m_instrument->saveState( doc, i );
		if(m_instrument->key().isValid()) {
			ins.appendChild( m_instrument->key().saveXML( doc ) );
		}
		thisElement.appendChild( i );
	}
	m_soundShaping.saveState( doc, thisElement );
	m_midiFxChain.saveSettings(doc, thisElement);
	m_modulatorRack.saveSettings(doc, thisElement);

	// Save the midi port info if we are not in song saving mode, e.g. in
	// track cloning mode or if we are in song saving mode and the user
	// has chosen not to discard the MIDI connections.
	if (!Engine::getSong()->isSavingProject() ||
	    !Engine::getSong()->getSaveOptions().discardMIDIConnections.value())
	{
		// Only save the MIDI port information if we are not saving a preset.
		if (!presetMode)
		{
			m_midiPort.saveState(doc, thisElement);
		}
	}

	m_audioBusHandle.effects()->saveState(doc, thisElement);
}




void InstrumentTrack::loadTrackSpecificSettings( const QDomElement & thisElement )
{
	if (!m_previewMode)
	{
		if (auto* imm = InteractionModeManager::instance())
		{
			imm->notifyTrackPresetReloading(this);
		}
	}

	// don't delete instrument in preview mode if it's the same
	// we can't do this for other situations due to some issues with linked models
	bool reuseInstrument = m_previewMode && m_instrument && m_instrument->nodeName() == getSavedInstrumentName(thisElement);
	// remove the InstrumentPlayHandle if and only if we need to delete the instrument
	silenceAllNotes(!reuseInstrument);

	lock();

	m_volumeModel.loadSettings( thisElement, "vol" );
	m_panningModel.loadSettings( thisElement, "pan" );
	m_pitchRangeModel.loadSettings( thisElement, "pitchrange" );
	m_pitchModel.loadSettings( thisElement, "pitch" );
	m_mixerChannelModel.setRange( 0, Engine::mixer()->numChannels()-1 );
	if ( !m_previewMode )
	{
		m_mixerChannelModel.loadSettings( thisElement, "mixch" );
	}
	m_baseNoteModel.loadSettings( thisElement, "basenote" );
	m_firstKeyModel.loadSettings(thisElement, "firstkey");
	m_lastKeyModel.loadSettings(thisElement, "lastkey");
	m_useMasterPitchModel.loadSettings( thisElement, "usemasterpitch");
	m_microtuner.loadSettings(thisElement);

	// clear effect-chain, MIDI FX chain, and modulator rack just in case we load an old preset without FX-data
	m_audioBusHandle.effects()->clear();
	m_midiFxChain.clear();
	m_modulatorRack.clear(false);

	// We set MIDI CC enable to false so the knobs don't trigger MIDI CC events while
	// they are being loaded. After all knobs are loaded we load the right value of m_midiCCEnable.
	m_midiCCEnable->setValue(false);

	QDomNode node = thisElement.firstChild();
	while( !node.isNull() )
	{
		if( node.isElement() )
		{
			if( m_soundShaping.nodeName() == node.nodeName() )
			{
				m_soundShaping.restoreState( node.toElement() );
			}
			else if (node.nodeName() == QLatin1String("midifxchain"))
			{
				m_midiFxChain.loadSettings(node.toElement());
			}
			else if (node.nodeName() == QLatin1String("modulators"))
			{
				m_modulatorRack.loadSettings(node.toElement());
			}
			else if (node.nodeName() == QLatin1String("chordcreator")
				|| node.nodeName() == QLatin1String("arpeggiator"))
			{
				// Legacy LMMS note-stacking / arpeggiator XML elements superseded by <midifxchain>;
				// ignore them so the fallback below doesn't replace m_instrument with a DummyInstrument.
			}
			else if( m_midiPort.nodeName() == node.nodeName() )
			{
				m_midiPort.restoreState( node.toElement() );
			}
			else if (m_audioBusHandle.effects()->nodeName() == node.nodeName())
			{
				m_audioBusHandle.effects()->restoreState(node.toElement());
			}
			else if(node.nodeName() == "instrument")
			{
				using PluginKey = Plugin::Descriptor::SubPluginFeatures::Key;
				PluginKey key(node.toElement().elementsByTagName("key").item(0).toElement());

				if (reuseInstrument)
				{
					m_instrument->restoreState(node.firstChildElement());
				}
				else
				{
					m_audioBusHandle.setInstrument(nullptr);
					delete m_instrument;
					m_instrument = nullptr;
					m_instrument = Instrument::instantiate(
						node.toElement().attribute("name"), this, &key);
					m_audioBusHandle.setInstrument(m_instrument);
					m_instrument->restoreState(node.firstChildElement());
					emit instrumentChanged();
				}
			}
			else if (node.nodeName() == "midicontrollers")
			{
				for (int i = 0; i < MidiControllerCount; ++i)
				{
					m_midiCCModel[i]->loadSettings(node.toElement(), "cc" + QString::number(i));
				}
			}
			// compat code - if node-name doesn't match any known
			// one, we assume that it is an instrument-plugin
			// which we'll try to load
			else if(AutomationClip::classNodeName() != node.nodeName() &&
					ControllerConnection::classNodeName() != node.nodeName() &&
					!node.toElement().hasAttribute( "id" ))
			{
				m_audioBusHandle.setInstrument(nullptr);
				delete m_instrument;
				m_instrument = nullptr;
				m_instrument = Instrument::instantiate(
					node.nodeName(), this, nullptr, true);
				m_audioBusHandle.setInstrument(m_instrument);
				if (m_instrument->nodeName() == node.nodeName())
				{
					m_instrument->restoreState(node.toElement());
				}
				emit instrumentChanged();
			}
		}
		node = node.nextSibling();
	}

	// Load the right value of m_midiCCEnable
	m_midiCCEnable->loadSettings(thisElement, "enablecc");

	m_modulatorRack.resolveTargetIds();
	updatePitchRange();
	unlock();

	if (!m_previewMode && (!Engine::getSong() || !Engine::getSong()->isLoadingProject()))
	{
		AutomationClip::rebindTrackParameters(this);
	}
}




void InstrumentTrack::setPreviewMode( const bool value )
{
	m_previewMode = value;
}




void InstrumentTrack::replaceInstrument(DataFile dataFile)
{
	// loadSettings clears the mixer channel, so we save it here and set it back later
	int mixerChannel = mixerChannelModel()->value();

	InstrumentTrack::removeMidiPortNode(dataFile);
	
	//Replacing an instrument shouldn't change the solo/mute state.
	bool oldMute = isMuted();
	bool oldSolo = isSolo();
	bool oldMutedBeforeSolo = isMutedBeforeSolo();

	loadPreset(dataFile.content().toElement());
	
	setMuted(oldMute);
	setSolo(oldSolo);
	setMutedBeforeSolo(oldMutedBeforeSolo);
	
	m_mixerChannelModel.setValue(mixerChannel);
	Engine::getSong()->setModified();
}

QList<QPair<QString, QString>> InstrumentTrack::findPresetsForInstrument(const QString& pluginName)
{
	QList<QPair<QString, QString>> out;
	const QString target = pluginName.trimmed().toLower();
	if (target.isEmpty() || target == QLatin1String("clapinstrument")
		|| target == QLatin1String("vst3instrument") || target == QLatin1String("lv2instrument"))
	{
		return out;
	}

	QStringList searchRoots;
	if (auto* cfg = ConfigManager::inst())
	{
		searchRoots << cfg->userPresetsDir();
		searchRoots << cfg->factoryPresetsDir();
	}
	const QString appDir = QCoreApplication::applicationDirPath();
	searchRoots << QDir(appDir).filePath(QStringLiteral("../data/presets"));
	searchRoots << QDir::current().filePath(QStringLiteral("data/presets"));

	QSet<QString> seenNames;
	for (const QString& rootPath : searchRoots)
	{
		const QDir rootDir(rootPath);
		if (!rootDir.exists()) { continue; }

		// Match subdirectory case-insensitively (e.g. "tripleoscillator" -> "TripleOscillator", "lb302" -> "LB302")
		const QStringList subDirs = rootDir.entryList(QDir::Dirs | QDir::NoDotAndDotDot);
		for (const QString& sub : subDirs)
		{
			if (sub.toLower() != target) { continue; }
			const QDir presetDir(rootDir.filePath(sub));
			const QFileInfoList files = presetDir.entryInfoList(
				{QStringLiteral("*.xpf")}, QDir::Files | QDir::Readable, QDir::Name | QDir::IgnoreCase);
			for (const QFileInfo& fi : files)
			{
				const QString base = fi.completeBaseName();
				const QString key = base.toLower();
				if (seenNames.contains(key)) { continue; }
				seenNames.insert(key);
				out.append({base, fi.absoluteFilePath()});
			}
		}
	}

	std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) {
		return a.first.compare(b.first, Qt::CaseInsensitive) < 0;
	});
	return out;
}

bool InstrumentTrack::loadPresetFile(const QString& filePath, bool preserveTrackName)
{
	if (filePath.isEmpty() || !QFileInfo::exists(filePath))
	{
		return false;
	}
	DataFile dataFile(filePath);
	if (dataFile.type() != DataFile::Type::InstrumentTrackSettings)
	{
		return false;
	}

	const QString prevName = name();
	const QString presetName = QFileInfo(filePath).completeBaseName();
	addJournalCheckPoint(QStringLiteral("Load Preset: %1").arg(presetName), QStringLiteral("Instrument"));

	replaceInstrument(dataFile);
	if (preserveTrackName && !prevName.isEmpty())
	{
		setName(prevName);
	}
	return true;
}




QString InstrumentTrack::getSavedInstrumentName(const QDomElement &thisElement) const
{
	QDomElement elem = thisElement.firstChildElement("instrument");
	if (!elem.isNull())
	{
		return elem.attribute("name");
	}
	return "";
}




Instrument * InstrumentTrack::loadInstrument(const QString & _plugin_name,
	const Plugin::Descriptor::SubPluginFeatures::Key *key, bool keyFromDnd)
{
	if(keyFromDnd)
		Q_ASSERT(!key);

	if (!m_previewMode)
	{
		if (auto* imm = InteractionModeManager::instance())
		{
			imm->notifyTrackPresetReloading(this);
		}
	}

	silenceAllNotes( true );

	// Detach audio-thread play handles BEFORE acquiring InstrumentTrack::lock() to avoid
	// lock-order inversion with AudioEngine::requestChangeInModel() inside ~ClapInstrument().
	if (auto* ae = Engine::audioEngine())
	{
		ae->removePlayHandlesOfTypes(this,
			PlayHandle::Type::NotePlayHandle | PlayHandle::Type::InstrumentPlayHandle);
	}

	auto* journal = Engine::projectJournal();
	const bool wasJournalling = journal && journal->isJournalling();
	if (journal) { journal->setJournalling(false); }

	Instrument* oldInstrument = nullptr;
	lock();
	m_audioBusHandle.setInstrument(nullptr);
	oldInstrument = m_instrument;
	m_instrument = nullptr;
	unlock();

	delete oldInstrument;

	Instrument* newInstrument = Instrument::instantiate(_plugin_name, this,
					key, keyFromDnd);

	lock();
	m_instrument = newInstrument;
	m_audioBusHandle.setInstrument(m_instrument);
	unlock();

	if (m_instrument)
	{
		setName(m_instrument->displayName());
	}

	if (journal) { journal->setJournalling(wasJournalling); }

	if (!m_previewMode && (!Engine::getSong() || !Engine::getSong()->isLoadingProject()))
	{
		AutomationClip::rebindTrackParameters(this);
	}

	emit instrumentChanged();

	return m_instrument;
}



InstrumentTrack *InstrumentTrack::s_autoAssignedTrack = nullptr;

void InstrumentTrack::autoAssignMidiDevice(bool assign)
{
	if (assign)
	{
		s_autoAssignedTrack = this;
		MidiRouter::instance()->setFocusedTrack(this);
	}
	else if (s_autoAssignedTrack == this)
	{
		s_autoAssignedTrack = nullptr;
	}
	m_hasAutoMidiDev = false;
}


} // namespace lmms
