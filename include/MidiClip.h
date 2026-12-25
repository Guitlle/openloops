/*
 * MidiClip.h - declaration of class MidiClip, which contains all information
 *              about a clip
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

#ifndef LMMS_MIDI_CLIP_H
#define LMMS_MIDI_CLIP_H

#include <array>
#include <atomic>
#include <memory>
#include <vector>

#include "Clip.h"
#include "MidiFx.h"
#include "Note.h"
#include "rt/RtPrimitives.h"


namespace lmms
{


class InstrumentTrack;

namespace gui
{
class MidiClipView;
}


class LMMS_EXPORT MidiClip : public Clip
{
	Q_OBJECT
public:
	enum class Type
	{
		BeatClip,
		MelodyClip
	} ;

	enum class StepDivision : int
	{
		Sixteenth = 0,        //!< 1/16  (16 steps / 4/4 bar)
		Eighth = 1,           //!< 1/8   ( 8 steps / 4/4 bar)
		EighthTriplet = 2,    //!< 1/8T  (12 steps / 4/4 bar — 3:2 polyrhythm)
		SixteenthTriplet = 3, //!< 1/16T (24 steps / 4/4 bar — 3:4 rolls)
		ThirtySecond = 4,     //!< 1/32  (32 steps / 4/4 bar)
		Quintuplet = 5,       //!< 5:4   (20 steps / 4/4 bar — 5:4 polyrhythm)
		Septuplet = 6         //!< 7:4   (28 steps / 4/4 bar — 7:4 polyrhythm)
	};

	static constexpr int MaxPatternSteps = 128;

	MidiClip( InstrumentTrack* instrumentTrack );
	~MidiClip() override;

	void init();

	void updateLength() override;

	// note management
	Note * addNote( const Note & _new_note, const bool _quant_pos = true );

	NoteVector::const_iterator removeNote(NoteVector::const_iterator it);
	NoteVector::const_iterator removeNote(Note* note);

	Note * noteAtStep( int _step );
	const Note * noteAtStep( int _step ) const;

	void rearrangeAllNotes();
	void clearNotes();

	inline const NoteVector & notes() const
	{
		return m_notes;
	}

	Note * addStepNote( int step );
	void setStep( int step, bool enabled );

	//! Horizontally flip the positions of the given notes.
	void reverseNotes(const NoteVector& notes);

	// Split the list of notes on the given position
	void splitNotes(const NoteVector& notes, TimePos pos);

	// Split the list of notes along a line
	void splitNotesAlongLine(const NoteVector notes, TimePos pos1, int key1, TimePos pos2, int key2, bool deleteShortEnds);

	// clip-type stuff
	inline Type type() const
	{
		return m_clipType;
	}


	// next/previous track based on position in the containing track
	MidiClip * previousMidiClip() const;
	MidiClip * nextMidiClip() const;

	// settings-management
	void exportToXML(QDomDocument& doc, QDomElement& midiClipElement, bool onlySelectedNotes = false);
	void saveSettings( QDomDocument & _doc, QDomElement & _parent ) override;
	void loadSettings( const QDomElement & _this ) override;
	inline QString nodeName() const override
	{
		return "midiclip";
	}

	inline InstrumentTrack * instrumentTrack() const
	{
		return m_instrumentTrack;
	}

	bool empty();


	gui::ClipView * createView( gui::TrackView * _tv ) override;

	MidiClip* clone() override
	{
		return new MidiClip(*this);
	}


	using Model::dataChanged;

	inline int stepCount() const
	{
		return m_steps;
	}
	void setStepCount(int steps);

	inline StepDivision stepDivision() const
	{
		return m_stepDivision;
	}
	void setStepDivision(StepDivision division, bool adaptStepsToBar = false);

	static int stepsPerBarForDivision(StepDivision division);
	static int beatGroupSizeForDivision(StepDivision division);
	static QString stepDivisionLabel(StepDivision division);
	static StepDivision stepDivisionFromString(const QString& text, bool* ok = nullptr);

	int stepsPerBar() const { return stepsPerBarForDivision(m_stepDivision); }
	int beatGroupSize() const { return beatGroupSizeForDivision(m_stepDivision); }
	tick_t stepTickPosition(int step) const;
	tick_t stepSpanTicks() const;
	tick_t stepLoopTicks() const;
	int maxStepShiftTicks() const;
	int stepIndexForTick(tick_t tick) const;

	int stepShiftTicks(int step) const;
	void setStepShiftTicks(int step, int deltaTicks);

	// Pattern step generators & transforms
	void fillEveryNSteps(int interval, int offset = 0, volume_t velocity = DefaultVolume);
	void applyEuclidean(int hits, int steps, int rotation = 0, volume_t velocity = DefaultVolume);
	void rotateSteps(int delta);
	void humanizeSteps(int velocitySpread = 16, int maxShiftTicks = 2, uint32_t seed = 0);

	// ASCII step notation (X = accent, x = normal, o = ghost, . = rest)
	QString toAsciiPattern(bool grouped = true) const;
	bool applyAsciiPattern(const QString& text);

	// Per-row `</>` Live-Code mini-notation mode (shares unified PatternEngine with Live Pattern MIDI FX)
	bool isCodeMode() const noexcept
	{
		return m_codeMode.load(std::memory_order_acquire);
	}
	void setCodeMode(bool enabled, bool recordUndo = true);
	bool hasInitializedCode() const noexcept { return m_codeInitialized; }
	const MidiFxDeviceConfig& codeConfig() const { return m_codeConfig; }
	void setCodeConfig(const MidiFxDeviceConfig& cfg, bool recordUndo = false);
	void setCodeNotesText(const QString& notesExpr, bool recordUndo = false);
	bool queueCodeNotesText(const QString& notesExpr);
	bool hasQueuedCode() const noexcept
	{
		return m_queuedCodeSnapshot.load(std::memory_order_acquire) != nullptr;
	}
	QString queuedCodeNotesText() const
	{
		return hasQueuedCode() ? m_queuedCodeConfig.patternNotes : QString();
	}
	void cancelQueuedCode();
	//! Audio-thread safe: atomically promotes a bar-queued code snapshot on bar downbeat.
	bool promoteQueuedCodeSnapshotRt() noexcept;
	//! GUI-thread: syncs m_codeConfig/diagnostics/preview after RT promotion; returns true if promoted.
	bool consumeQueuedCodePromotion();
	const MidiFxChain::PatternDiagnostics& codeDiagnostics() const { return m_codeDiagnostics; }
	const std::vector<MidiFxChain::PreviewHit>& codePreviewHits() const { return m_codePreviewHits; }
	QString codeScaleBadgeText() const;
	QString codeRateBadgeText() const;
	const MidiFxChain::ClipCodeSnapshot* rtCodeSnapshot() noexcept
	{
		m_codeSnapshotPool.advanceEpochRT();
		return m_rtCodeSnapshot.load(std::memory_order_acquire);
	}
	//! Bakes the current `</>` Live-Code pattern into editable Note events and switches to Piano Roll / Step mode.
	int bakeCodeToNotes(bool recordUndo = true);

public slots:
	void addSteps();
	void cloneSteps();
	void removeSteps();
	void clear();

protected:
	MidiClip( const MidiClip& other );
	void updatePatternTrack();

protected slots:
	void changeTimeSignature();


private:
	TimePos beatClipLength() const;

	void setType( Type _new_clip_type );
	void checkType();

	void resizeToFirstTrack();
	void initSmartDefaultCodeConfig();
	void syncCodeSnapshotToRt();

	InstrumentTrack * m_instrumentTrack;

	Type m_clipType;

	// data-stuff
	NoteVector m_notes;
	int m_steps;
	StepDivision m_stepDivision;

	// Per-clip `</>` Live-Code state
	std::atomic<bool> m_codeMode{false};
	bool m_codeInitialized = false;
	MidiFxDeviceConfig m_codeConfig{};
	MidiFxDeviceConfig m_queuedCodeConfig{};
	tick_t m_cachedCodeLoopTicks = DefaultTicksPerBar;
	MidiFxChain::PatternDiagnostics m_codeDiagnostics{};
	std::vector<MidiFxChain::PreviewHit> m_codePreviewHits;
	MidiFxChain::CompiledMidiPattern m_lastValidCompiledCode{};
	bool m_hasValidCompiledCode = false;
	uint64_t m_codeRevision = 0;
	rt::Snapshot<MidiFxChain::ClipCodeSnapshot> m_codeSnapshotPool;
	std::shared_ptr<const MidiFxChain::ClipCodeSnapshot> m_queuedCodeSnapshotOwner;
	std::atomic<const MidiFxChain::ClipCodeSnapshot*> m_rtCodeSnapshot{nullptr};
	std::atomic<const MidiFxChain::ClipCodeSnapshot*> m_queuedCodeSnapshot{nullptr};
	std::atomic<bool> m_queuedCodePromoted{false};

	MidiClip * adjacentMidiClipByOffset(int offset) const;

	friend class gui::MidiClipView;


signals:
	void codeChanged();
	void destroyedMidiClip( lmms::MidiClip* );
} ;


} // namespace lmms

#endif // LMMS_MIDI_CLIP_H
