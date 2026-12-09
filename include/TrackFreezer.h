/*
 * TrackFreezer.h - Non-destructive Track Freeze / Bounce-in-Place engine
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

#ifndef OPENLOOPS_TRACK_FREEZER_H
#define OPENLOOPS_TRACK_FREEZER_H

#include <QString>

#include "LmmsTypes.h"
#include "lmms_export.h"

namespace lmms
{

class InstrumentTrack;
class SampleTrack;

/**
 * Non-destructive Track Freeze / Bounce-in-Place service.
 *
 * Renders an InstrumentTrack (its synth + track FX, and optionally its assigned
 * MixerChannel FX) offline to a 32-bit float WAV file via OfflineDspBounceJob on
 * AsyncJobManager, creates (or updates) a companion SampleTrack named
 * "<TrackName> [Frozen]" holding a SampleClip at tick 0, and mutes the source
 * InstrumentTrack so CPU is freed without losing MIDI notes or plugin state.
 *
 * Unfreezing removes the companion SampleTrack and restores the source track's
 * unmuted state.
 */
class LMMS_EXPORT TrackFreezer
{
public:
	struct FreezeOptions
	{
		//! Directory to store frozen WAV files (empty -> <workingDir>/frozen).
		QString outputDir;
		//! Extra tail rendered after the last clip ends (seconds, 0..30).
		float tailSeconds = 0.5f;
		//! Explicit render length in bars (0 = infer from track clips, min 1 bar).
		int bars = 0;
		//! If true, freeze through the track's assigned mixer channel and route
		//! the frozen SampleTrack to Master (0) to avoid double-applying FX.
		//! If false, render pre-mixer and route the frozen SampleTrack to the
		//! track's original mixer channel so mixer FX remain live.
		bool includeMixerFx = true;
	};

	struct FreezeResult
	{
		bool ok = false;
		QString error;
		QString wavPath;
		QString frozenTrackName;
		int renderedFrames = 0;
		sample_rate_t sampleRate = 0;
		float peakAmplitude = 0.0f;
		int mixerChannel = 0;
	};

	struct ConsolidateOptions
	{
		//! Starting bar (0-indexed) of the range to consolidate.
		int startBar = 0;
		//! Number of bars to consolidate (0 = infer from Song length, min 1 bar).
		int bars = 0;
		//! Extra tail rendered after the range ends (seconds, 0..30).
		float tailSeconds = 0.5f;
		//! Directory to store consolidated WAV files (empty -> <workingDir>/consolidated).
		QString outputDir;
		//! Name of the created consolidated SampleTrack.
		QString trackName = QStringLiteral("Consolidated");
		//! Optionally mute all existing unmuted tracks after consolidation.
		bool muteSourceTracks = false;
	};

	static QString frozenTrackNameFor(const InstrumentTrack* track);
	static SampleTrack* findFrozenTrack(const InstrumentTrack* track);
	static bool isFrozen(const InstrumentTrack* track);

	static FreezeResult freezeTrack(InstrumentTrack* track);
	static FreezeResult freezeTrack(InstrumentTrack* track, const FreezeOptions& opts);
	static bool unfreezeTrack(InstrumentTrack* track, bool removeAudioFile = false);

	//! Consolidate the active Song mix (all unmuted tracks + mixer FX) over [startBar, startBar + bars) to a WAV SampleClip.
	static FreezeResult consolidateRange(const ConsolidateOptions& opts);
};

} // namespace lmms

#endif // OPENLOOPS_TRACK_FREEZER_H
