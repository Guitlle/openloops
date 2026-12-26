/*
 * ParamPath.h - Stable hierarchical parameter addressing & resolution for OpenLoops Studio
 *
 * Copyright (c) 2026 OpenLoops Studio Contributors
 *
 * Provides deterministic, human-readable parameter paths alongside legacy `jo_id_t`
 * so AutomationClips, ModulatorRack routes, InstrumentCodeView, and RPC/Python scripts
 * survive preset switches, Undo/Redo, track renames, and project reloads:
 *
 *  Track-relative paths:
 *    - track.<key>                 (e.g. track.vol, track.pan, track.pitch)
 *    - shaping.<key>               (e.g. shaping.fcut, shaping.elcut.att)
 *    - inst.<plugin>.<key>         (e.g. inst.waveforge.filter_cutoff, inst.drumrack.pad0_pitch)
 *    - fx.<slot>.<plugin>.<key>    (e.g. fx.0.stereostage.width, fx.1.delay.feedback)
 *
 *  Project-absolute canonical paths:
 *    - @track:<trackUid>/<relPath> (e.g. @track:8f3a1c2b90e4d17a/inst.waveforge.filter_cutoff)
 *    - @mixer:<ch>/<relPath>       (e.g. @mixer:2/volume, @mixer:0/fx.0.parametriceq.gain0)
 *    - @song/<key>                 (e.g. @song/bpm, @song/mastervol, @song/masterpitch)
 *
 *  Human / script aliases:
 *    - "<TrackName>/<relOrKey>"    (e.g. "Lead/inst.waveforge.filter_cutoff", "Lead/filter_cutoff")
 */

#ifndef OPENLOOPS_PARAM_PATH_H
#define OPENLOOPS_PARAM_PATH_H

#include <QString>

#include <vector>

#include "lmms_export.h"

class QObject;

namespace lmms
{

class AutomatableModel;
class Effect;
class EffectChain;
class Instrument;
class MixerChannel;
class Track;

struct LMMS_EXPORT ParamEntry
{
	QString relativePath;   // e.g. "inst.waveforge.filter_cutoff" or "fx.0.delay.feedback"
	QString canonicalPath;  // e.g. "@track:8f3a1c2b90e4d17a/inst.waveforge.filter_cutoff"
	QString key;            // leaf key, e.g. "filter_cutoff"
	AutomatableModel* model = nullptr;
};

namespace ParamPath
{

//! Ensures legacy Instrument / Effect child models have populated `paramKey()` via XML schema discovery.
LMMS_EXPORT void ensurePluginKeysDiscovered(QObject* pluginOrControls);

//! Returns lowercase plugin slug for an Instrument (e.g. "waveforge", "tripleoscillator", "drumrack").
LMMS_EXPORT QString instrumentSlug(const Instrument* inst);

//! Returns lowercase plugin slug for an Effect (e.g. "delay", "stereostage", "vocoder").
LMMS_EXPORT QString effectSlug(const Effect* fx);

//! Builds a deterministic track-relative path for `model` under `track` (empty if `model` does not belong to `track`).
LMMS_EXPORT QString relativeToTrack(const Track* track, const AutomatableModel* model);

//! Builds a deterministic mixer-channel-relative path for `model` under `channel` (e.g. "volume", "fx.0.delay.feedback").
LMMS_EXPORT QString relativeToMixerChannel(const MixerChannel* channel, const AutomatableModel* model);

//! Builds the project-absolute canonical path (`@track:<uid>/...`, `@mixer:<ch>/...`, `@song/...`) for `model`.
LMMS_EXPORT QString canonicalPath(const AutomatableModel* model);

//! Finds a Track across Song and PatternStore by its persistent `Track::uid()`.
LMMS_EXPORT Track* findTrackByUid(const QString& uid);

//! Finds a Track across Song and PatternStore by human name (case-insensitive).
LMMS_EXPORT Track* findTrackByName(const QString& name);

/**
 * Resolves a track-relative path (or legacy flat parameter key / display label) on `track`.
 *
 * @param track                       Target track
 * @param relPathOrLegacyKey          e.g. "inst.waveforge.filter_cutoff", "fx.1.delay.feedback", "track.vol", or legacy "filter_cutoff"
 * @param allowCrossInstrumentKeyMatch When false (default), `inst.<plugin>.<key>` requires `<plugin>` to match the current instrument slug
 */
LMMS_EXPORT AutomatableModel* resolveRelativeToTrack(
	Track* track,
	const QString& relPathOrLegacyKey,
	bool allowCrossInstrumentKeyMatch = false);

//! Resolves a mixer-channel-relative path (or legacy key / display name) on `channel`.
LMMS_EXPORT AutomatableModel* resolveRelativeToMixerChannel(
	MixerChannel* channel,
	const QString& relPathOrKey);

/**
 * Resolves a project-absolute canonical path (`@track:<uid>/...`, `@mixer:<ch>/...`, `@song/...`)
 * OR a human script alias (`"Lead/inst.waveforge.filter_cutoff"`, `"Lead/filter_cutoff"`, `"Lead:filter_cutoff"`).
 */
LMMS_EXPORT AutomatableModel* resolve(const QString& pathOrAlias);

//! Enumerates all addressable parameters on `track` (or only the loaded `Instrument`'s parameters when `instrumentOnly == true`).
LMMS_EXPORT std::vector<ParamEntry> listTrackParameters(Track* track, bool instrumentOnly = false);

} // namespace ParamPath

} // namespace lmms

#endif // OPENLOOPS_PARAM_PATH_H
