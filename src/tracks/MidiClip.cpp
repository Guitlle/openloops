/*
 * MidiClip.cpp - implementation of class MidiClip, which holds notes
 *
 * Copyright (c) 2004-2014 Tobias Doerffel <tobydox/at/users.sourceforge.net>
 * Copyright (c) 2005-2007 Danny McRae <khjklujn/at/yahoo.com>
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

#include "MidiClip.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <random>
#include <QDomElement>

#include "GuiApplication.h"
#include "Instrument.h"
#include "InstrumentTrack.h"
#include "MidiClipView.h"
#include "PatternStore.h"
#include "PianoRoll.h"
#include "ProjectJournal.h"
#include "Song.h"



namespace lmms
{

MidiClip::MidiClip( InstrumentTrack * _instrument_track ) :
	Clip( _instrument_track ),
	m_instrumentTrack( _instrument_track ),
	m_clipType( Type::BeatClip ),
	m_steps( TimePos::stepsPerBar() ),
	m_stepDivision( StepDivision::Sixteenth )
{
	m_codeConfig.type = MidiFxType::Pattern;
	m_codeConfig.patternRate = 5; // 1 Bar (Cycle)
	m_codeConfig.patternInputMode = 1; // Fixed Root
	if (_instrument_track->trackContainer()	== Engine::patternStore())
	{
		resizeToFirstTrack();
	}
	init();
}




MidiClip::MidiClip( const MidiClip& other ) :
	Clip(other),
	m_instrumentTrack( other.m_instrumentTrack ),
	m_clipType( other.m_clipType ),
	m_steps( other.m_steps ),
	m_stepDivision( other.m_stepDivision ),
	m_codeInitialized( other.m_codeInitialized ),
	m_codeConfig( other.m_codeConfig ),
	m_cachedCodeLoopTicks( other.m_cachedCodeLoopTicks )
{
	for (const auto& note : other.m_notes)
	{
		m_notes.push_back(note->clone());
	}

	if (m_codeInitialized || other.isCodeMode())
	{
		syncCodeSnapshotToRt();
		m_codeMode.store(other.isCodeMode(), std::memory_order_release);
	}

	init();
}


MidiClip::~MidiClip()
{
	emit destroyedMidiClip( this );

	for (const auto& note : m_notes)
	{
		delete note;
	}

	m_notes.clear();
}




void MidiClip::resizeToFirstTrack()
{
	// Resize this track to be the same as existing tracks in the pattern
	const TrackContainer::TrackList & tracks =
		m_instrumentTrack->trackContainer()->tracks();
	for (const auto& track : tracks)
	{
		if (track->type() == Track::Type::Instrument)
		{
			if (track != m_instrumentTrack)
			{
				const auto& instrumentTrackClips = m_instrumentTrack->getClips();
				const auto currentClipIt = std::ranges::find(instrumentTrackClips, this);
				unsigned int currentClip = currentClipIt != instrumentTrackClips.end() ?
					std::distance(instrumentTrackClips.begin(), currentClipIt) : -1;
				if (currentClip < static_cast<unsigned int>(track->numOfClips()))
				{
					const auto* firstClip = static_cast<MidiClip*>(track->getClip(currentClip));
					const int perBar = std::max(1, TimePos::stepsPerBar());
					if (firstClip->m_stepDivision == StepDivision::Sixteenth
						&& firstClip->m_steps >= perBar
						&& (firstClip->m_steps % perBar) == 0)
					{
						m_steps = firstClip->m_steps;
					}
				}
			}
			break;
		}
	}
}




void MidiClip::init()
{
	connect(Engine::getSong(), &Song::timeSignatureChanged, this, &MidiClip::changeTimeSignature);
	if (getTrack()->trackContainer() != Engine::patternStore())
	{
		saveJournallingState(false);
		updateLength();
		restoreJournallingState();
	}
}




void MidiClip::updateLength()
{
	// If the clip hasn't already been manually resized, automatically resize it.
	if (getAutoResize())
	{
		const bool isPattern = m_instrumentTrack->trackContainer()->type() == TrackContainer::Type::Pattern;
		if (isPattern && (m_clipType == Type::BeatClip || isCodeMode()))
		{
			changeLength(beatClipLength());
			updatePatternTrack();
			return;
		}
		tick_t max_length = isPattern
			? static_cast<tick_t>(beatClipLength())
			: (isCodeMode() ? std::max<tick_t>(TimePos::ticksPerBar(), stepLoopTicks()) : TimePos::ticksPerBar());

		if (!isCodeMode())
		{
			for (const auto& note : m_notes)
			{
				if (note->length() > 0)
				{
					max_length = std::max<tick_t>(max_length, note->endPos());
				}
				else if (note->type() == Note::Type::Step)
				{
					max_length = std::max<tick_t>(max_length, note->pos() + 1);
				}
			}
		}
		changeLength( TimePos( max_length ).nextFullBar() *
							TimePos::ticksPerBar() );
		setStartTimeOffset(TimePos(0));
		updatePatternTrack();
	}
}




TimePos MidiClip::beatClipLength() const
{
	tick_t max_length = std::max<tick_t>(TimePos::ticksPerBar(), stepLoopTicks());
	if (isCodeMode())
	{
		return TimePos{max_length}.nextFullBar() * TimePos::ticksPerBar();
	}

	for (const auto& note : m_notes)
	{
		if (note->type() == Note::Type::Step)
		{
			max_length = std::max<tick_t>(max_length, note->pos() + 1);
		}
	}

	if (m_steps != stepsPerBar() || m_stepDivision != StepDivision::Sixteenth)
	{
		max_length = std::max<tick_t>(TimePos::ticksPerBar(), stepLoopTicks());
	}

	return TimePos{max_length}.nextFullBar() * TimePos::ticksPerBar();
}




Note * MidiClip::addNote( const Note & _new_note, const bool _quant_pos )
{
	auto new_note = _new_note.clone();
	if (_quant_pos && gui::getGUI()->pianoRoll())
	{
		new_note->quantizePos(gui::getGUI()->pianoRoll()->quantization());
	}

	instrumentTrack()->lock();
	m_notes.insert(std::ranges::upper_bound(m_notes, new_note, Note::lessThan), new_note);
	instrumentTrack()->unlock();

	checkType();
	updateLength();

	emit dataChanged();

	return new_note;
}




NoteVector::const_iterator MidiClip::removeNote(NoteVector::const_iterator it)
{
	instrumentTrack()->lock();
	delete *it;
	auto new_it = m_notes.erase(it);
	instrumentTrack()->unlock();

	checkType();
	updateLength();

	emit dataChanged();
	return new_it;
}

NoteVector::const_iterator MidiClip::removeNote(Note* note)
{
	instrumentTrack()->lock();

	auto it = std::ranges::find(m_notes, note);
	if (it != m_notes.end())
	{
		delete *it;
		it = m_notes.erase(it);
	}

	instrumentTrack()->unlock();

	checkType();
	updateLength();

	emit dataChanged();
	return it;
}


// Returns a pointer to the note at specified step, or nullptr if note doesn't exist
Note * MidiClip::noteAtStep(int step)
{
	return const_cast<Note*>(static_cast<const MidiClip*>(this)->noteAtStep(step));
}

const Note * MidiClip::noteAtStep(int step) const
{
	if (step < 0)
	{
		return nullptr;
	}
	const tick_t baseTick = stepTickPosition(step);
	for (const auto& note : m_notes)
	{
		if (note->pos() == baseTick && note->type() == Note::Type::Step)
		{
			return note;
		}
	}
	const int tol = maxStepShiftTicks();
	const Note* best = nullptr;
	tick_t bestDist = tol + 1;
	for (const auto& note : m_notes)
	{
		if (note->type() != Note::Type::Step)
		{
			continue;
		}
		const tick_t dist = std::abs(note->pos().getTicks() - baseTick);
		if (dist <= tol && dist < bestDist)
		{
			best = note;
			bestDist = dist;
		}
	}
	return best;
}



void MidiClip::rearrangeAllNotes()
{
	// sort notes by start time
	std::ranges::sort(m_notes, Note::lessThan);
}



void MidiClip::clearNotes()
{
	instrumentTrack()->lock();
	for (const auto& note : m_notes)
	{
		delete note;
	}
	m_notes.clear();
	instrumentTrack()->unlock();

	checkType();
	updateLength();
	emit dataChanged();
}




Note * MidiClip::addStepNote( int step )
{
	Note stepNote = Note(TimePos(stepSpanTicks()), TimePos(stepTickPosition(step)));
	stepNote.setType(Note::Type::Step);

	return addNote(stepNote, false);
}




void MidiClip::setStep( int step, bool enabled )
{
	if( enabled )
	{
		if ( !noteAtStep( step ) )
		{
			addStepNote( step );
		}
		return;
	}

	while( Note * note = noteAtStep( step ) )
	{
		removeNote( note );
	}
}



void MidiClip::reverseNotes(const NoteVector& notes)
{
	if (notes.empty()) { return; }

	addJournalCheckPoint();

	// Find the very first start position and the very last end position of all the notes.
	TimePos firstPos = (*std::ranges::min_element(notes, Note::lessThan))->pos();
	TimePos lastPos = (*std::ranges::max_element(notes, {}, [](const Note* n) { return n->endPos(); }))->endPos();

	for (auto note : notes)
	{
		TimePos newStart = lastPos - (note->pos() - firstPos) - note->length();
		note->setPos(newStart);
	}

	rearrangeAllNotes();
	emit dataChanged();
}



void MidiClip::splitNotes(const NoteVector& notes, TimePos pos)
{
	if (notes.empty()) { return; }

	// Snapshot because addNote() mutates m_notes (which callers often pass by reference)
	const NoteVector snapshot = notes;
	bool checkpointAdded = false;

	for (const auto& note : snapshot)
	{
		const int leftLength = pos.getTicks() - note->pos();
		const int rightLength = note->length() - leftLength;

		// Split out of bounds
		if (leftLength <= 0 || rightLength <= 0)
		{
			continue;
		}

		if (!checkpointAdded)
		{
			addJournalCheckPoint();
			checkpointAdded = true;
		}

		// Reduce note length
		note->setLength(leftLength);

		// Add new note with the remaining length (addNote() deep-clones detuning & slide state)
		Note newNote = Note(*note);
		newNote.setLength(rightLength);
		newNote.setPos(note->pos() + leftLength);

		addNote(newNote, false);
	}
}

void MidiClip::splitNotesAlongLine(const NoteVector notes, TimePos pos1, int key1, TimePos pos2, int key2, bool deleteShortEnds)
{
	if (notes.empty()) { return; }

	// Single-click slice (no vertical drag): slice matching notes on key1 at pos1
	if (key1 == key2)
	{
		if (pos1 != pos2) { return; }

		bool checkpointAdded = false;
		for (const auto& note : notes)
		{
			if (note->key() != key1) { continue; }
			if (note->pos() < pos1 && note->endPos() > pos1)
			{
				if (!checkpointAdded)
				{
					addJournalCheckPoint();
					checkpointAdded = true;
				}

				auto newNote1 = Note{*note};
				newNote1.setLength(pos1 - note->pos());

				auto newNote2 = Note{*note};
				newNote2.setPos(pos1);
				newNote2.setLength(note->endPos() - pos1);

				if (deleteShortEnds)
				{
					addNote(newNote1.length() >= newNote2.length() ? newNote1 : newNote2, false);
				}
				else
				{
					addNote(newNote1, false);
					addNote(newNote2, false);
				}

				removeNote(note);
			}
		}
		return;
	}

	const auto slope = 1.f * (pos2 - pos1) / (key2 - key1);
	const auto& [minKey, maxKey] = std::minmax(key1, key2);
	bool checkpointAdded = false;

	for (const auto& note : notes)
	{
		// Skip if the key is <= to minKey, since the line is drawn from the top of minKey to the top of maxKey, but only passes through maxKey - minKey - 1 total keys.
		if (note->key() <= minKey || note->key() > maxKey) { continue; }

		// Subtracting 0.5 to get the line's intercept at the "center" of the key, not the top.
		const TimePos keyIntercept = slope * (note->key() - 0.5 - key1) + pos1;
		if (note->pos() < keyIntercept && note->endPos() > keyIntercept)
		{
			if (!checkpointAdded)
			{
				addJournalCheckPoint();
				checkpointAdded = true;
			}

			auto newNote1 = Note{*note};
			newNote1.setLength(keyIntercept - note->pos());

			auto newNote2 = Note{*note};
			newNote2.setPos(keyIntercept);
			newNote2.setLength(note->endPos() - keyIntercept);

			if (deleteShortEnds)
			{
				addNote(newNote1.length() >= newNote2.length() ? newNote1 : newNote2, false);
			}
			else
			{
				addNote(newNote1, false);
				addNote(newNote2, false);
			}

			removeNote(note);
		}
	}
}



void MidiClip::setType( Type _new_clip_type )
{
	if( _new_clip_type == Type::BeatClip ||
				_new_clip_type == Type::MelodyClip )
	{
		m_clipType = _new_clip_type;
	}
}




void MidiClip::checkType()
{
	// If all notes are StepNotes, we have a BeatClip
	const auto beatClip = std::ranges::all_of(m_notes, [](auto note) { return note->type() == Note::Type::Step; });

	setType(beatClip ? Type::BeatClip : Type::MelodyClip);
}


void MidiClip::exportToXML(QDomDocument& doc, QDomElement& midiClipElement, bool onlySelectedNotes)
{
	midiClipElement.setAttribute("type", static_cast<int>(m_clipType));
	midiClipElement.setAttribute("name", name());
	midiClipElement.setAttribute("autoresize", QString::number(getAutoResize()));
	midiClipElement.setAttribute("off", startTimeOffset());
	
	if (const auto& c = color())
	{
		midiClipElement.setAttribute("color", c->name());
	}
	// as the target of copied/dragged MIDI clip is always an existing
	// MIDI clip, we must not store actual position, instead we store -1
	// which tells loadSettings() not to mess around with position
	if (midiClipElement.parentNode().nodeName() == "clipboard" ||
			midiClipElement.parentNode().nodeName() == "dnddata")
	{
		midiClipElement.setAttribute("pos", -1);
	}
	else
	{
		midiClipElement.setAttribute("pos", startPosition());
	}
	midiClipElement.setAttribute("muted", isMuted());
	midiClipElement.setAttribute("steps", m_steps);
	if (m_stepDivision != StepDivision::Sixteenth)
	{
		midiClipElement.setAttribute("step_div", static_cast<int>(m_stepDivision));
	}
	midiClipElement.setAttribute("len", length());

	// now save settings of all notes
	for (auto& note : m_notes)
	{
		if (!onlySelectedNotes || note->selected())
		{
			note->saveState(doc, midiClipElement);
		}
	}

	if (!onlySelectedNotes && (m_codeInitialized || isCodeMode()))
	{
		QDomElement codeEl = doc.createElement(QStringLiteral("livecode"));
		// NOTE: Do NOT set metadata="1" here — DataFile::cleanMetaNodes() strips
		// all metadata="1" nodes when writing .olp/.mmp/.mmpz/.mpt/.xpf files!
		codeEl.setAttribute(QStringLiteral("enabled"), isCodeMode() ? 1 : 0);
		codeEl.setAttribute(QStringLiteral("notes"), m_codeConfig.patternNotes);
		codeEl.setAttribute(QStringLiteral("dur"), m_codeConfig.patternDur);
		codeEl.setAttribute(QStringLiteral("oct"), m_codeConfig.patternOct);
		codeEl.setAttribute(QStringLiteral("vel"), m_codeConfig.patternVel);
		codeEl.setAttribute(QStringLiteral("rate"), m_codeConfig.patternRate);
		codeEl.setAttribute(QStringLiteral("root"), m_codeConfig.patternRoot);
		codeEl.setAttribute(QStringLiteral("scale"), m_codeConfig.patternScale);
		codeEl.setAttribute(QStringLiteral("base_oct"), m_codeConfig.patternBaseOctave);
		codeEl.setAttribute(QStringLiteral("gate"), static_cast<double>(m_codeConfig.patternGate));
		codeEl.setAttribute(QStringLiteral("swing"), static_cast<double>(m_codeConfig.patternSwing));
		midiClipElement.appendChild(codeEl);
	}
}


void MidiClip::saveSettings( QDomDocument & _doc, QDomElement & _this )
{
	exportToXML(_doc, _this);
}




void MidiClip::loadSettings( const QDomElement & _this )
{
	m_clipType = static_cast<Type>( _this.attribute( "type"
								).toInt() );
	setName( _this.attribute( "name" ) );

	if (_this.hasAttribute("color"))
	{
		setColor(QColor{_this.attribute("color")});
	}

	if( _this.attribute( "pos" ).toInt() >= 0 )
	{
		movePosition( _this.attribute( "pos" ).toInt() );
	}
	if (static_cast<bool>(_this.attribute("muted").toInt()) != isMuted())
	{
		toggleMute();
	}

	m_codeMode.store(false, std::memory_order_release);
	m_queuedCodeSnapshot.store(nullptr, std::memory_order_release);
	m_queuedCodePromoted.store(false, std::memory_order_release);
	m_codeInitialized = false;
	bool loadedCodeEnabled = false;

	clearNotes();

	QDomNode node = _this.firstChild();
	while( !node.isNull() )
	{
		if (node.isElement())
		{
			const QDomElement el = node.toElement();
			if (el.tagName() == QLatin1String("livecode"))
			{
				m_codeInitialized = true;
				loadedCodeEnabled = el.attribute(QStringLiteral("enabled"), QStringLiteral("0")).toInt() != 0;
				m_codeConfig.type = MidiFxType::Pattern;
				m_codeConfig.patternInputMode = 1;
				m_codeConfig.patternNotes = el.attribute(QStringLiteral("notes"), QStringLiteral("0 2 4 <7 5>"));
				m_codeConfig.patternDur = el.attribute(QStringLiteral("dur"), QStringLiteral("1"));
				m_codeConfig.patternOct = el.attribute(QStringLiteral("oct"), QStringLiteral("0"));
				m_codeConfig.patternVel = el.attribute(QStringLiteral("vel"), QStringLiteral("100"));
				m_codeConfig.patternRate = std::clamp(el.attribute(QStringLiteral("rate"), QStringLiteral("5")).toInt(), 0, 8);
				m_codeConfig.patternRoot = std::clamp(el.attribute(QStringLiteral("root"), QStringLiteral("0")).toInt(), 0, 11);
				m_codeConfig.patternScale = std::clamp(el.attribute(QStringLiteral("scale"), QStringLiteral("2")).toInt(), 0, 13);
				m_codeConfig.patternBaseOctave = std::clamp(el.attribute(QStringLiteral("base_oct"), QStringLiteral("4")).toInt(), 0, 7);
				m_codeConfig.patternGate = std::clamp(el.attribute(QStringLiteral("gate"), QStringLiteral("80")).toFloat(), 10.0f, 150.0f);
				m_codeConfig.patternSwing = std::clamp(el.attribute(QStringLiteral("swing"), QStringLiteral("0")).toFloat(), 0.0f, 75.0f);
			}
			else if (!el.attribute( "metadata" ).toInt())
			{
				auto n = new Note;
				n->restoreState( el );
				m_notes.push_back( n );
			}
		}
		node = node.nextSibling();
	}

	const int divVal = std::clamp(_this.attribute("step_div", "0").toInt(),
		static_cast<int>(StepDivision::Sixteenth),
		static_cast<int>(StepDivision::Septuplet));
	m_stepDivision = static_cast<StepDivision>(divVal);

	m_steps = _this.attribute( "steps" ).toInt();
	if( m_steps <= 0 )
	{
		m_steps = stepsPerBar();
	}

	checkType();

	if (m_codeInitialized)
	{
		syncCodeSnapshotToRt();
		m_codeMode.store(loadedCodeEnabled, std::memory_order_release);
	}

	int len = _this.attribute("len").toInt();
	if (len <= 0 || loadedCodeEnabled)
	{
		updateLength();
	}
	else
	{
		changeLength(len);
	}
	
	setAutoResize(_this.attribute("autoresize", "1").toInt());
	setStartTimeOffset(_this.attribute("off").toInt());

	emit codeChanged();
	emit dataChanged();
}




MidiClip *  MidiClip::previousMidiClip() const
{
	return adjacentMidiClipByOffset(-1);
}




MidiClip *  MidiClip::nextMidiClip() const
{
	return adjacentMidiClipByOffset(1);
}




MidiClip * MidiClip::adjacentMidiClipByOffset(int offset) const
{
	auto& clips = m_instrumentTrack->getClips();
	int clipNum = m_instrumentTrack->getClipNum(this) + offset;
	if (clipNum < 0 || static_cast<size_t>(clipNum) >= clips.size()) { return nullptr; }
	return dynamic_cast<MidiClip*>(clips[clipNum]);
}




void MidiClip::clear()
{
	addJournalCheckPoint();
	if (isCodeMode())
	{
		m_codeConfig.patternNotes.clear();
		syncCodeSnapshotToRt();
		updateLength();
		emit codeChanged();
		emit dataChanged();
		return;
	}
	clearNotes();
}




int MidiClip::stepsPerBarForDivision(StepDivision division)
{
	const int base16 = std::max(1, TimePos::stepsPerBar());
	switch (division)
	{
		case StepDivision::Eighth:           return std::max(1, base16 / 2);
		case StepDivision::EighthTriplet:    return std::max(1, (base16 * 3) / 4);
		case StepDivision::Sixteenth:        return base16;
		case StepDivision::SixteenthTriplet: return std::max(1, (base16 * 3) / 2);
		case StepDivision::ThirtySecond:     return std::max(1, base16 * 2);
		case StepDivision::Quintuplet:       return std::max(1, (base16 * 5) / 4);
		case StepDivision::Septuplet:        return std::max(1, (base16 * 7) / 4);
	}
	return base16;
}


int MidiClip::beatGroupSizeForDivision(StepDivision division)
{
	switch (division)
	{
		case StepDivision::Eighth:           return 2;
		case StepDivision::EighthTriplet:    return 3;
		case StepDivision::Sixteenth:        return 4;
		case StepDivision::SixteenthTriplet: return 6;
		case StepDivision::ThirtySecond:     return 4;
		case StepDivision::Quintuplet:       return 5;
		case StepDivision::Septuplet:        return 7;
	}
	return 4;
}


QString MidiClip::stepDivisionLabel(StepDivision division)
{
	switch (division)
	{
		case StepDivision::Eighth:           return QStringLiteral("1/8");
		case StepDivision::EighthTriplet:    return QStringLiteral("1/8T");
		case StepDivision::Sixteenth:        return QStringLiteral("1/16");
		case StepDivision::SixteenthTriplet: return QStringLiteral("1/16T");
		case StepDivision::ThirtySecond:     return QStringLiteral("1/32");
		case StepDivision::Quintuplet:       return QStringLiteral("5:4");
		case StepDivision::Septuplet:        return QStringLiteral("7:4");
	}
	return QStringLiteral("1/16");
}


MidiClip::StepDivision MidiClip::stepDivisionFromString(const QString& text, bool* ok)
{
	const QString norm = text.trimmed().toLower();
	auto setOk = [ok](bool v) { if (ok) { *ok = v; } };
	if (norm == "1/16" || norm == "16" || norm == "sixteenth") { setOk(true); return StepDivision::Sixteenth; }
	if (norm == "1/8" || norm == "8" || norm == "eighth") { setOk(true); return StepDivision::Eighth; }
	if (norm == "1/8t" || norm == "8t" || norm == "3:2" || norm == "triplet" || norm == "eighth_triplet") { setOk(true); return StepDivision::EighthTriplet; }
	if (norm == "1/16t" || norm == "16t" || norm == "3:4" || norm == "sixteenth_triplet") { setOk(true); return StepDivision::SixteenthTriplet; }
	if (norm == "1/32" || norm == "32" || norm == "thirtysecond") { setOk(true); return StepDivision::ThirtySecond; }
	if (norm == "5:4" || norm == "5" || norm == "quintuplet") { setOk(true); return StepDivision::Quintuplet; }
	if (norm == "7:4" || norm == "7" || norm == "septuplet") { setOk(true); return StepDivision::Septuplet; }
	setOk(false);
	return StepDivision::Sixteenth;
}


tick_t MidiClip::stepTickPosition(int step) const
{
	const int spb = stepsPerBarForDivision(m_stepDivision);
	const tick_t tpb = std::max<tick_t>(1, TimePos::ticksPerBar());
	if ((tpb % spb) == 0)
	{
		return static_cast<tick_t>(step) * (tpb / spb);
	}
	return static_cast<tick_t>(std::llround(static_cast<double>(step) * tpb / spb));
}


tick_t MidiClip::stepSpanTicks() const
{
	return std::max<tick_t>(1, stepTickPosition(1) - stepTickPosition(0));
}


tick_t MidiClip::stepLoopTicks() const
{
	if (isCodeMode())
	{
		return std::max<tick_t>(1, m_cachedCodeLoopTicks);
	}
	return std::max<tick_t>(1, stepTickPosition(std::max(1, m_steps)));
}


int MidiClip::maxStepShiftTicks() const
{
	const int spb = stepsPerBarForDivision(m_stepDivision);
	const tick_t tpb = std::max<tick_t>(1, TimePos::ticksPerBar());
	// Minimum gap between any two consecutive steps for this division
	const int minGap = static_cast<int>(tpb / spb);
	return std::clamp((minGap - 1) / 2, 0, 5);
}


int MidiClip::stepIndexForTick(tick_t tick) const
{
	if (tick < 0 || m_steps <= 0)
	{
		return -1;
	}
	const int spb = stepsPerBarForDivision(m_stepDivision);
	const tick_t tpb = std::max<tick_t>(1, TimePos::ticksPerBar());
	const int approx = static_cast<int>(std::llround(static_cast<double>(tick) * spb / tpb));
	const int lo = std::max(0, approx - 1);
	const int hi = std::min(m_steps - 1, approx + 1);
	const int tol = maxStepShiftTicks();
	int bestStep = -1;
	tick_t bestDist = tol + 1;
	for (int s = lo; s <= hi; ++s)
	{
		const tick_t dist = std::abs(tick - stepTickPosition(s));
		if (dist <= tol && dist < bestDist)
		{
			bestDist = dist;
			bestStep = s;
		}
	}
	return bestStep;
}


int MidiClip::stepShiftTicks(int step) const
{
	const Note* n = noteAtStep(step);
	if (!n)
	{
		return 0;
	}
	return static_cast<int>(n->pos().getTicks() - stepTickPosition(step));
}


void MidiClip::setStepShiftTicks(int step, int deltaTicks)
{
	Note* n = noteAtStep(step);
	if (!n)
	{
		return;
	}
	const int maxShift = maxStepShiftTicks();
	const int clampedDelta = std::clamp(deltaTicks, -maxShift, maxShift);
	const tick_t baseTick = stepTickPosition(step);
	const tick_t loopEnd = std::max<tick_t>(1, stepLoopTicks());
	const tick_t targetTick = std::clamp<tick_t>(baseTick + clampedDelta, 0, loopEnd - 1);
	if (n->pos().getTicks() == targetTick)
	{
		return;
	}
	instrumentTrack()->lock();
	n->setPos(TimePos(targetTick));
	rearrangeAllNotes();
	instrumentTrack()->unlock();
	emit dataChanged();
}


void MidiClip::setStepCount(int steps)
{
	const int clampedSteps = std::clamp(steps, 1, MaxPatternSteps);
	if (clampedSteps < m_steps)
	{
		for (int i = clampedSteps; i < m_steps; ++i)
		{
			setStep(i, false);
		}
	}
	m_steps = clampedSteps;
	updateLength();
	emit dataChanged();
}


void MidiClip::setStepDivision(StepDivision division, bool adaptStepsToBar)
{
	const int oldPerBar = stepsPerBarForDivision(m_stepDivision);
	const int newPerBar = stepsPerBarForDivision(division);
	if (division == m_stepDivision && !adaptStepsToBar)
	{
		return;
	}

	struct SavedStep
	{
		Note* note;
		int stepIdx;
		int shift;
	};
	std::vector<SavedStep> saved;
	for (int s = 0; s < m_steps; ++s)
	{
		if (Note* n = noteAtStep(s))
		{
			saved.push_back({n, s, stepShiftTicks(s)});
		}
	}

	addJournalCheckPoint();
	m_stepDivision = division;
	if (adaptStepsToBar && m_steps == oldPerBar && saved.empty())
	{
		m_steps = std::clamp(newPerBar, 1, MaxPatternSteps);
	}

	const int maxShift = maxStepShiftTicks();
	const tick_t span = stepSpanTicks();
	const tick_t loopEnd = std::max<tick_t>(1, stepLoopTicks());

	instrumentTrack()->lock();
	for (const auto& entry : saved)
	{
		if (entry.stepIdx >= m_steps) { continue; }
		const tick_t baseTick = stepTickPosition(entry.stepIdx);
		const int clampedShift = std::clamp(entry.shift, -maxShift, maxShift);
		const tick_t targetTick = std::clamp<tick_t>(baseTick + clampedShift, 0, loopEnd - 1);
		entry.note->setPos(TimePos(targetTick));
		entry.note->setLength(TimePos(span));
	}
	rearrangeAllNotes();
	instrumentTrack()->unlock();

	updateLength();
	emit dataChanged();
}


void MidiClip::fillEveryNSteps(int interval, int offset, volume_t velocity)
{
	const int stepInterval = std::max(1, interval);
	const int startOffset = std::clamp(offset, 0, std::max(0, m_steps - 1));
	const volume_t clampedVel = std::clamp(velocity, MinVolume, MaxVolume);

	addJournalCheckPoint();
	clearNotes();

	for (int s = startOffset; s < m_steps; s += stepInterval)
	{
		if (Note* n = addStepNote(s))
		{
			n->setVolume(clampedVel);
		}
	}
	updateLength();
	emit dataChanged();
}


void MidiClip::applyEuclidean(int hits, int steps, int rotation, volume_t velocity)
{
	const int n = std::clamp(steps, 1, MaxPatternSteps);
	const int k = std::clamp(hits, 0, n);
	const volume_t clampedVel = std::clamp(velocity, MinVolume, MaxVolume);

	addJournalCheckPoint();
	clearNotes();
	m_steps = n;

	if (k > 0)
	{
		for (int i = 0; i < n; ++i)
		{
			if (((i * k) % n) < k)
			{
				const int dest = ((i + rotation) % n + n) % n;
				if (Note* note = addStepNote(dest))
				{
					note->setVolume(clampedVel);
				}
			}
		}
	}

	updateLength();
	emit dataChanged();
}


void MidiClip::rotateSteps(int delta)
{
	if (m_steps <= 1)
	{
		return;
	}
	const int shift = ((delta % m_steps) + m_steps) % m_steps;
	if (shift == 0)
	{
		return;
	}

	struct StepProps
	{
		int destStep;
		int key;
		TimePos length;
		volume_t volume;
		panning_t panning;
		int microShift;
	};
	std::vector<StepProps> moved;
	for (int s = 0; s < m_steps; ++s)
	{
		if (const Note* n = noteAtStep(s))
		{
			moved.push_back({
				(s + shift) % m_steps,
				n->key(),
				n->length(),
				n->getVolume(),
				n->getPanning(),
				stepShiftTicks(s)
			});
		}
	}

	addJournalCheckPoint();
	clearNotes();

	const int maxShift = maxStepShiftTicks();
	const tick_t loopEnd = std::max<tick_t>(1, stepLoopTicks());

	for (const auto& item : moved)
	{
		if (Note* n = addStepNote(item.destStep))
		{
			n->setKey(item.key);
			n->setLength(item.length);
			n->setVolume(item.volume);
			n->setPanning(item.panning);
			const int clampedShift = std::clamp(item.microShift, -maxShift, maxShift);
			const tick_t targetTick = std::clamp<tick_t>(
				stepTickPosition(item.destStep) + clampedShift, 0, loopEnd - 1);
			n->setPos(TimePos(targetTick));
		}
	}

	instrumentTrack()->lock();
	rearrangeAllNotes();
	instrumentTrack()->unlock();
	emit dataChanged();
}


void MidiClip::humanizeSteps(int velocitySpread, int maxShiftTicks, uint32_t seed)
{
	const int spread = std::clamp(velocitySpread, 0, 80);
	const int shiftLim = std::clamp(maxShiftTicks, 0, maxStepShiftTicks());
	std::mt19937 rng(seed != 0 ? seed : std::random_device{}());
	std::uniform_int_distribution<int> velDist(-spread, spread);
	std::uniform_int_distribution<int> shiftDist(-shiftLim, shiftLim);

	bool changed = false;
	const tick_t loopEnd = std::max<tick_t>(1, stepLoopTicks());

	addJournalCheckPoint();
	instrumentTrack()->lock();
	for (int s = 0; s < m_steps; ++s)
	{
		Note* n = noteAtStep(s);
		if (!n) { continue; }
		if (spread > 0)
		{
			const int nextVel = std::clamp(static_cast<int>(n->getVolume()) + velDist(rng), 25, static_cast<int>(MaxVolume));
			n->setVolume(static_cast<volume_t>(nextVel));
			changed = true;
		}
		if (shiftLim > 0)
		{
			const int rawShift = shiftDist(rng);
			const tick_t baseTick = stepTickPosition(s);
			const tick_t minTick = (s == 0) ? 0 : std::max<tick_t>(0, baseTick - shiftLim);
			const tick_t targetTick = std::clamp<tick_t>(baseTick + rawShift, minTick, loopEnd - 1);
			n->setPos(TimePos(targetTick));
			changed = true;
		}
	}
	if (changed)
	{
		rearrangeAllNotes();
	}
	instrumentTrack()->unlock();

	if (changed)
	{
		emit dataChanged();
	}
}


QString MidiClip::toAsciiPattern(bool grouped) const
{
	QString out;
	const int groupSize = std::max(1, beatGroupSize());
	out.reserve(m_steps + (grouped ? m_steps / groupSize : 0));
	for (int s = 0; s < m_steps; ++s)
	{
		if (grouped && s > 0 && (s % groupSize) == 0)
		{
			out.append(QLatin1Char(' '));
		}
		const Note* n = noteAtStep(s);
		if (!n)
		{
			out.append(QLatin1Char('.'));
		}
		else if (n->getVolume() >= 120)
		{
			out.append(QLatin1Char('X'));
		}
		else if (n->getVolume() <= 65)
		{
			out.append(QLatin1Char('o'));
		}
		else
		{
			out.append(QLatin1Char('x'));
		}
	}
	return out;
}


bool MidiClip::applyAsciiPattern(const QString& text)
{
	struct Token
	{
		bool active;
		volume_t velocity;
	};
	std::vector<Token> tokens;
	tokens.reserve(static_cast<size_t>(text.size()));

	for (const QChar ch : text)
	{
		if (ch.isSpace() || ch == QLatin1Char('|') || ch == QLatin1Char(',') || ch == QLatin1Char('/'))
		{
			continue;
		}
		if (ch == QLatin1Char('X'))
		{
			tokens.push_back({true, static_cast<volume_t>(135)});
		}
		else if (ch == QLatin1Char('x') || ch == QLatin1Char('1') || ch == QLatin1Char('*'))
		{
			tokens.push_back({true, DefaultVolume});
		}
		else if (ch == QLatin1Char('o') || ch == QLatin1Char('O'))
		{
			tokens.push_back({true, static_cast<volume_t>(55)});
		}
		else if (ch == QLatin1Char('.') || ch == QLatin1Char('-') || ch == QLatin1Char('_') || ch == QLatin1Char('0'))
		{
			tokens.push_back({false, DefaultVolume});
		}
		if (static_cast<int>(tokens.size()) >= MaxPatternSteps)
		{
			break;
		}
	}

	if (tokens.empty())
	{
		return false;
	}

	addJournalCheckPoint();
	clearNotes();
	m_steps = static_cast<int>(tokens.size());

	for (int s = 0; s < m_steps; ++s)
	{
		if (tokens[static_cast<size_t>(s)].active)
		{
			if (Note* n = addStepNote(s))
			{
				n->setVolume(tokens[static_cast<size_t>(s)].velocity);
			}
		}
	}

	updateLength();
	emit dataChanged();
	return true;
}




void MidiClip::addSteps()
{
	m_steps = std::min(MaxPatternSteps, m_steps + stepsPerBar());
	updateLength();
	emit dataChanged();
}

void MidiClip::cloneSteps()
{
	const int oldLength = m_steps;
	const int newLength = std::min(MaxPatternSteps, m_steps * 2);
	if (newLength == oldLength)
	{
		return;
	}
	m_steps = newLength;
	const int maxShift = maxStepShiftTicks();
	const tick_t loopEnd = std::max<tick_t>(1, stepLoopTicks());
	for (int i = 0; i < oldLength && (oldLength + i) < m_steps; ++i)
	{
		Note* toCopy = noteAtStep(i);
		if (toCopy)
		{
			const int shift = stepShiftTicks(i);
			setStep(oldLength + i, true);
			Note* newNote = noteAtStep(oldLength + i);
			newNote->setKey(toCopy->key());
			newNote->setLength(toCopy->length());
			newNote->setPanning(toCopy->getPanning());
			newNote->setVolume(toCopy->getVolume());
			if (shift != 0)
			{
				const int clampedShift = std::clamp(shift, -maxShift, maxShift);
				newNote->setPos(TimePos(std::clamp<tick_t>(
					stepTickPosition(oldLength + i) + clampedShift, 0, loopEnd - 1)));
			}
		}
	}
	instrumentTrack()->lock();
	rearrangeAllNotes();
	instrumentTrack()->unlock();
	updateLength();
	emit dataChanged();
}




void MidiClip::removeSteps()
{
	const int n = stepsPerBar();
	if (n < m_steps)
	{
		const int newSteps = std::max(n, m_steps - n);
		for (int i = newSteps; i < m_steps; ++i)
		{
			setStep(i, false);
		}
		m_steps = newSteps;
		updateLength();
		emit dataChanged();
	}
}




gui::ClipView * MidiClip::createView( gui::TrackView * _tv )
{
	return new gui::MidiClipView( this, _tv );
}




void MidiClip::updatePatternTrack()
{
	if (getTrack()->trackContainer() == Engine::patternStore())
	{
		Engine::patternStore()->updatePatternTrack(this);
	}

	if (gui::getGUI() != nullptr
		&& gui::getGUI()->pianoRoll()
		&& gui::getGUI()->pianoRoll()->currentMidiClip() == this)
	{
		gui::getGUI()->pianoRoll()->update();
	}
}




bool MidiClip::empty()
{
	if (isCodeMode() && !m_codeConfig.patternNotes.trimmed().isEmpty())
	{
		return false;
	}
	for (const auto& note : m_notes)
	{
		if (note->length() != 0)
		{
			return false;
		}
	}
	return true;
}




void MidiClip::changeTimeSignature()
{
	TimePos last_pos = TimePos::ticksPerBar() - 1;
	for (const auto& note : m_notes)
	{
		if (note->length() < 0 && note->pos() > last_pos)
		{
			last_pos = note->pos() + TimePos::ticksPerBar() / TimePos::stepsPerBar();
		}
	}
	last_pos = last_pos.nextFullBar() * TimePos::ticksPerBar();
	m_steps = std::max<tick_t>(TimePos::stepsPerBar(),
				last_pos.getBar() * TimePos::stepsPerBar());
	if (m_codeInitialized)
	{
		syncCodeSnapshotToRt();
	}
	updateLength();
}


void MidiClip::initSmartDefaultCodeConfig()
{
	m_codeConfig = MidiFxDeviceConfig{};
	m_codeConfig.type = MidiFxType::Pattern;
	m_codeConfig.enabled = true;
	m_codeConfig.patternInputMode = 1; // Fixed Root
	m_codeConfig.patternRate = 5;      // 1 Bar (Cycle)
	m_codeConfig.patternGate = 80.0f;
	m_codeConfig.patternSwing = 0.0f;

	QString pluginKey;
	if (m_instrumentTrack != nullptr && m_instrumentTrack->instrument() != nullptr
		&& m_instrumentTrack->instrument()->descriptor() != nullptr)
	{
		pluginKey = QString::fromUtf8(m_instrumentTrack->instrument()->descriptor()->name).toLower();
	}
	const QString trackLower = (m_instrumentTrack != nullptr) ? m_instrumentTrack->name().toLower() : QString();

	if (pluginKey == QLatin1String("drumrack"))
	{
		m_codeConfig.patternNotes = QStringLiteral("bd ~ [~ bd] ~ | ~ sd ~ <sd [sd*2]> | hh*8");
		m_codeConfig.patternRoot = 0;        // C
		m_codeConfig.patternScale = 13;      // Chromatic / Drums
		m_codeConfig.patternBaseOctave = 2;  // C2 (36)
		m_codeConfig.patternGate = 85.0f;
	}
	else if (pluginKey == QLatin1String("kicker") || pluginKey == QLatin1String("audiofileprocessor")
		|| trackLower.contains(QLatin1String("kick")) || trackLower.contains(QLatin1String("snare"))
		|| trackLower.contains(QLatin1String("hat")) || trackLower.contains(QLatin1String("clap"))
		|| trackLower.contains(QLatin1String("perc")))
	{
		m_codeConfig.patternRoot = 9;        // A (A4 = 69 = DefaultKey)
		m_codeConfig.patternScale = 13;      // Chromatic / Drums
		m_codeConfig.patternBaseOctave = 4;
		m_codeConfig.patternGate = 85.0f;

		const bool hasStepHits = !m_notes.empty()
			&& std::ranges::all_of(m_notes, [](const Note* n) { return n->type() == Note::Type::Step; });
		if (hasStepHits && m_steps > 0)
		{
			QStringList stepTokens;
			stepTokens.reserve(m_steps);
			for (int s = 0; s < m_steps; ++s)
			{
				const Note* n = noteAtStep(s);
				if (!n) { stepTokens.push_back(QStringLiteral("~")); }
				else if (n->getVolume() >= 120) { stepTokens.push_back(QStringLiteral("X")); }
				else if (n->getVolume() <= 65) { stepTokens.push_back(QStringLiteral("o")); }
				else { stepTokens.push_back(QStringLiteral("x")); }
			}
			m_codeConfig.patternNotes = stepTokens.join(QLatin1Char(' '));
			const int bars = std::clamp((m_steps + std::max(1, stepsPerBar()) - 1) / std::max(1, stepsPerBar()), 1, 4);
			m_codeConfig.patternRate = (bars >= 4) ? 8 : (bars == 2 ? 6 : 5);
		}
		else
		{
			m_codeConfig.patternNotes = QStringLiteral("X ~ x ~ X ~ <x [x o]>");
		}
	}
	else
	{
		m_codeConfig.patternNotes = QStringLiteral("0 2 4 <7 5>");
		m_codeConfig.patternRoot = 0;        // C
		m_codeConfig.patternScale = 2;       // Minor
		m_codeConfig.patternBaseOctave = 4;  // C4 (60)
	}

	m_codeInitialized = true;
}


void MidiClip::syncCodeSnapshotToRt()
{
	m_codeConfig.type = MidiFxType::Pattern;
	m_codeConfig.patternInputMode = 1;
	m_codeConfig.patternRate = std::clamp(m_codeConfig.patternRate, 0, 8);
	m_codeConfig.patternRoot = std::clamp(m_codeConfig.patternRoot, 0, 11);
	m_codeConfig.patternScale = std::clamp(m_codeConfig.patternScale, 0, 13);
	m_codeConfig.patternBaseOctave = std::clamp(m_codeConfig.patternBaseOctave, 0, 7);
	m_codeConfig.patternGate = std::clamp(m_codeConfig.patternGate, 10.0f, 150.0f);
	m_codeConfig.patternSwing = std::clamp(m_codeConfig.patternSwing, 0.0f, 75.0f);

	QHash<QString, int> customMnemonics;
	if (m_instrumentTrack && m_instrumentTrack->instrument())
	{
		customMnemonics = m_instrumentTrack->instrument()->customLiveCodeMnemonics();
	}
	const QHash<QString, int>* customPtr = customMnemonics.isEmpty() ? nullptr : &customMnemonics;

	m_codeDiagnostics = MidiFxChain::validatePatternConfig(m_codeConfig, customPtr);

	MidiFxChain::CompiledMidiPattern compiled{};
	if (MidiFxChain::compilePatternForClip(m_codeConfig, compiled, nullptr, customPtr) && compiled.valid)
	{
		m_lastValidCompiledCode = compiled;
		m_hasValidCompiledCode = true;
		m_codePreviewHits = MidiFxChain::previewPatternPassHits(m_codeConfig, 0, customPtr);
		m_cachedCodeLoopTicks = MidiFxChain::computePatternLoopTicks(compiled, m_codeConfig.patternRate);
	}
	else if (!m_hasValidCompiledCode)
	{
		m_codePreviewHits.clear();
		m_cachedCodeLoopTicks = MidiFxChain::computePatternLoopTicks(compiled, m_codeConfig.patternRate);
	}

	auto snap = std::make_shared<MidiFxChain::ClipCodeSnapshot>();
	snap->revision = ++m_codeRevision;
	snap->compiled = m_hasValidCompiledCode ? m_lastValidCompiledCode : compiled;
	snap->patternRate = m_codeConfig.patternRate;
	snap->patternRoot = m_codeConfig.patternRoot;
	snap->patternScale = m_codeConfig.patternScale;
	snap->patternBaseOctave = m_codeConfig.patternBaseOctave;
	snap->patternGate = m_codeConfig.patternGate;
	snap->patternSwing = m_codeConfig.patternSwing;

	const auto* rawSnap = snap.get();
	m_codeSnapshotPool.publish(std::move(snap));
	m_rtCodeSnapshot.store(rawSnap, std::memory_order_release);
}


void MidiClip::setCodeMode(bool enabled, bool recordUndo)
{
	if (isCodeMode() == enabled && (!enabled || m_codeInitialized))
	{
		return;
	}
	if (recordUndo)
	{
		addJournalCheckPoint(
			enabled ? tr("Enable Live-Code Row") : tr("Switch Row to Grid"),
			QStringLiteral("Pattern"));
	}
	if (enabled && !m_codeInitialized)
	{
		initSmartDefaultCodeConfig();
	}
	if (m_codeInitialized)
	{
		syncCodeSnapshotToRt();
	}
	m_codeMode.store(enabled, std::memory_order_release);
	updateLength();
	emit codeChanged();
	emit dataChanged();
}


void MidiClip::setCodeConfig(const MidiFxDeviceConfig& cfg, bool recordUndo)
{
	if (recordUndo)
	{
		addJournalCheckPoint(tr("Edit Live-Code Settings"), QStringLiteral("Pattern"));
	}
	m_queuedCodeSnapshot.store(nullptr, std::memory_order_release);
	m_queuedCodePromoted.store(false, std::memory_order_release);
	const tick_t prevLoopTicks = m_cachedCodeLoopTicks;
	m_codeConfig = cfg;
	m_codeInitialized = true;
	syncCodeSnapshotToRt();
	if (isCodeMode() && m_cachedCodeLoopTicks != prevLoopTicks)
	{
		updateLength();
	}
	else if (isCodeMode())
	{
		updatePatternTrack();
	}
	emit codeChanged();
	emit dataChanged();
}


void MidiClip::setCodeNotesText(const QString& notesExpr, bool recordUndo)
{
	if (m_codeInitialized && m_codeConfig.patternNotes == notesExpr && !hasQueuedCode())
	{
		return;
	}
	if (!m_codeInitialized)
	{
		initSmartDefaultCodeConfig();
	}
	MidiFxDeviceConfig next = m_codeConfig;
	next.patternNotes = notesExpr;
	setCodeConfig(next, recordUndo);
}


bool MidiClip::queueCodeNotesText(const QString& notesExpr)
{
	if (!m_codeInitialized)
	{
		initSmartDefaultCodeConfig();
	}
	MidiFxDeviceConfig next = m_codeConfig;
	next.type = MidiFxType::Pattern;
	next.patternInputMode = 1;
	next.patternNotes = notesExpr;

	QHash<QString, int> customMnemonics;
	if (m_instrumentTrack && m_instrumentTrack->instrument())
	{
		customMnemonics = m_instrumentTrack->instrument()->customLiveCodeMnemonics();
	}
	const QHash<QString, int>* customPtr = customMnemonics.isEmpty() ? nullptr : &customMnemonics;

	const auto diag = MidiFxChain::validatePatternConfig(next, customPtr);
	MidiFxChain::CompiledMidiPattern compiled{};
	if (!diag.valid || !MidiFxChain::compilePatternForClip(next, compiled, nullptr, customPtr) || !compiled.valid)
	{
		m_codeDiagnostics = diag;
		emit codeChanged();
		return false;
	}

	auto snap = std::make_shared<MidiFxChain::ClipCodeSnapshot>();
	snap->revision = ++m_codeRevision;
	snap->compiled = compiled;
	snap->patternRate = std::clamp(next.patternRate, 0, 8);
	snap->patternRoot = std::clamp(next.patternRoot, 0, 11);
	snap->patternScale = std::clamp(next.patternScale, 0, 13);
	snap->patternBaseOctave = std::clamp(next.patternBaseOctave, 0, 7);
	snap->patternGate = std::clamp(next.patternGate, 10.0f, 150.0f);
	snap->patternSwing = std::clamp(next.patternSwing, 0.0f, 75.0f);

	const auto* rawSnap = snap.get();
	if (m_queuedCodeSnapshotOwner)
	{
		// Retire any previously queued snapshot via epoch-safe pool before replacing
		m_codeSnapshotPool.publish(std::move(m_queuedCodeSnapshotOwner));
	}
	m_queuedCodeSnapshotOwner = std::move(snap);
	m_queuedCodeConfig = next;
	m_codeDiagnostics = diag;
	m_queuedCodePromoted.store(false, std::memory_order_release);
	m_queuedCodeSnapshot.store(rawSnap, std::memory_order_release);

	emit codeChanged();
	return true;
}


void MidiClip::cancelQueuedCode()
{
	if (m_queuedCodeSnapshot.exchange(nullptr, std::memory_order_acq_rel) != nullptr)
	{
		m_queuedCodePromoted.store(false, std::memory_order_release);
		m_queuedCodeSnapshotOwner.reset();
		QHash<QString, int> customMnemonics;
		if (m_instrumentTrack && m_instrumentTrack->instrument())
		{
			customMnemonics = m_instrumentTrack->instrument()->customLiveCodeMnemonics();
		}
		const QHash<QString, int>* customPtr = customMnemonics.isEmpty() ? nullptr : &customMnemonics;
		m_codeDiagnostics = MidiFxChain::validatePatternConfig(m_codeConfig, customPtr);
		emit codeChanged();
	}
}


bool MidiClip::promoteQueuedCodeSnapshotRt() noexcept
{
	if (const auto* queued = m_queuedCodeSnapshot.exchange(nullptr, std::memory_order_acq_rel))
	{
		m_rtCodeSnapshot.store(queued, std::memory_order_release);
		m_queuedCodePromoted.store(true, std::memory_order_release);
		return true;
	}
	return false;
}


bool MidiClip::consumeQueuedCodePromotion()
{
	m_codeSnapshotPool.collect();
	if (!m_queuedCodePromoted.exchange(false, std::memory_order_acq_rel))
	{
		return false;
	}
	if (m_queuedCodeSnapshotOwner)
	{
		m_codeSnapshotPool.publish(std::move(m_queuedCodeSnapshotOwner));
	}
	addJournalCheckPoint(tr("Live-Code Bar Eval"), QStringLiteral("Pattern"));
	const tick_t prevLoopTicks = m_cachedCodeLoopTicks;
	m_codeConfig = m_queuedCodeConfig;
	m_codeInitialized = true;
	QHash<QString, int> customMnemonics;
	if (m_instrumentTrack && m_instrumentTrack->instrument())
	{
		customMnemonics = m_instrumentTrack->instrument()->customLiveCodeMnemonics();
	}
	const QHash<QString, int>* customPtr = customMnemonics.isEmpty() ? nullptr : &customMnemonics;
	m_codeDiagnostics = MidiFxChain::validatePatternConfig(m_codeConfig, customPtr);

	MidiFxChain::CompiledMidiPattern compiled{};
	if (MidiFxChain::compilePatternForClip(m_codeConfig, compiled, nullptr, customPtr) && compiled.valid)
	{
		m_lastValidCompiledCode = compiled;
		m_hasValidCompiledCode = true;
		m_codePreviewHits = MidiFxChain::previewPatternPassHits(m_codeConfig, 0, customPtr);
		m_cachedCodeLoopTicks = MidiFxChain::computePatternLoopTicks(compiled, m_codeConfig.patternRate);
	}
	if (isCodeMode() && m_cachedCodeLoopTicks != prevLoopTicks)
	{
		updateLength();
	}
	else if (isCodeMode())
	{
		updatePatternTrack();
	}
	emit codeChanged();
	emit dataChanged();
	return true;
}


QString MidiClip::codeScaleBadgeText() const
{
	const QStringList roots = MidiFxChain::noteRootNames();
	const QString rootStr = (m_codeConfig.patternRoot >= 0 && m_codeConfig.patternRoot < roots.size())
		? roots[m_codeConfig.patternRoot]
		: QStringLiteral("C");

	if (m_codeConfig.patternScale == 0)
	{
		return QStringLiteral("Follow·%1").arg(m_codeConfig.patternBaseOctave);
	}
	if (m_codeConfig.patternScale >= 13)
	{
		if (m_codeConfig.patternRoot == 0 && m_codeConfig.patternBaseOctave == 2)
		{
			return QStringLiteral("Drums");
		}
		if (m_codeConfig.patternRoot == 9 && m_codeConfig.patternBaseOctave == 4)
		{
			return QStringLiteral("Hit A4");
		}
		return QStringLiteral("%1%2 Chr").arg(rootStr).arg(m_codeConfig.patternBaseOctave);
	}

	static const char* const kShortScales[] = {
		"Maj", "Min", "HMin", "Dor", "Phr", "PhDom",
		"Lyd", "Mix", "PnMn", "PnMj", "Blu", "Whl"
	};
	const int idx = std::clamp(m_codeConfig.patternScale - 1, 0, 11);
	return QStringLiteral("%1 %2·%3")
		.arg(rootStr, QString::fromLatin1(kShortScales[idx]))
		.arg(m_codeConfig.patternBaseOctave);
}


QString MidiClip::codeRateBadgeText() const
{
	const QStringList shorts = MidiFxChain::patternRateShortNames();
	const int r = std::clamp(m_codeConfig.patternRate, 0, static_cast<int>(shorts.size()) - 1);
	return shorts[r];
}


int MidiClip::bakeCodeToNotes(bool recordUndo)
{
	if (!m_codeInitialized)
	{
		return 0;
	}
	const bool isPatternClip = (getTrack() != nullptr && getTrack()->trackContainer() == Engine::patternStore());
	const tick_t targetTicks = isPatternClip
		? std::max<tick_t>(1, m_cachedCodeLoopTicks)
		: std::max<tick_t>(DefaultTicksPerBar, length().getTicks());
	const double bpm = Engine::getSong() ? static_cast<double>(Engine::getSong()->getTempo()) : 120.0;
	const double sr = Engine::audioEngine() ? static_cast<double>(Engine::audioEngine()->outputSampleRate()) : 44100.0;

	const QHash<QString, int> customMnemonics =
		(m_instrumentTrack && m_instrumentTrack->instrument())
			? m_instrumentTrack->instrument()->customLiveCodeMnemonics()
			: QHash<QString, int>{};
	const QHash<QString, int>* customPtr = customMnemonics.isEmpty() ? nullptr : &customMnemonics;
	const std::vector<Note> baked = MidiFxChain::bakeStandaloneCodeConfig(m_codeConfig, targetTicks, bpm, sr, customPtr);

	if (recordUndo)
	{
		addJournalCheckPoint(tr("Convert Code Row to Notes"), QStringLiteral("Pattern"));
	}

	{
		auto guard = Engine::audioEngine()->requestChangesGuard();
		m_codeMode.store(false, std::memory_order_release);
		clearNotes();
		for (const Note& n : baked)
		{
			addNote(n, false);
		}
		updateLength();
	}
	emit codeChanged();
	emit dataChanged();
	return static_cast<int>(baked.size());
}


} // namespace lmms
