"""
openloops.py - Ergonomic Python live-coding & scaffolding DSL for OpenLoops Studio.

Hides raw JSON-RPC details behind a FoxDot / Sonic Pi-style interface:
  - Musical note names, scales, chords, step strings ("x...x...x...x..."),
    and Euclidean rhythm generators (euclid(5, 16))
  - Fuzzy normalized parameter control (bass.set(cutoff=0.35, res=0.7))
  - Works with both native OpenLoops instruments and CLAP synths
  - Zero external dependencies (Python standard library only)
"""

from __future__ import annotations

from contextlib import contextmanager
import json
import os
import re
import socket
import tempfile
from typing import Iterable, Sequence, Union

TICKS_PER_BAR = 192

_NOTE_OFFSETS = {
    "C": 0, "C#": 1, "DB": 1,
    "D": 2, "D#": 3, "EB": 3,
    "E": 4, "FB": 4, "E#": 5,
    "F": 5, "F#": 6, "GB": 6,
    "G": 7, "G#": 8, "AB": 8,
    "A": 9, "A#": 10, "BB": 10,
    "B": 11, "CB": 11,
}

_SCALES = {
    "major": [0, 2, 4, 5, 7, 9, 11],
    "minor": [0, 2, 3, 5, 7, 8, 10],
    "dorian": [0, 2, 3, 5, 7, 9, 10],
    "phrygian": [0, 1, 3, 5, 7, 8, 10],
    "phrygian_dom": [0, 1, 4, 5, 7, 8, 10],
    "phrygian_dominant": [0, 1, 4, 5, 7, 8, 10],
    "lydian": [0, 2, 4, 6, 7, 9, 11],
    "mixolydian": [0, 2, 4, 5, 7, 9, 10],
    "pentatonic_minor": [0, 3, 5, 7, 10],
    "pentatonic_major": [0, 2, 4, 7, 9],
    "harmonic_minor": [0, 2, 3, 5, 7, 8, 11],
    "blues": [0, 3, 5, 6, 7, 10],
    "whole_tone": [0, 2, 4, 6, 8, 10],
}

_CHORDS = {
    "maj": [0, 4, 7],
    "min": [0, 3, 7],
    "dim": [0, 3, 6],
    "aug": [0, 4, 8],
    "sus2": [0, 2, 7],
    "sus4": [0, 5, 7],
    "maj7": [0, 4, 7, 11],
    "min7": [0, 3, 7, 10],
    "dom7": [0, 4, 7, 10],
    "min9": [0, 3, 7, 10, 14],
    "maj9": [0, 4, 7, 11, 14],
}


def note(spec: Union[int, str]) -> int:
    """Convert a note name like 'F#3' or 'Bb2' into a MIDI key (C4 = 60)."""
    if isinstance(spec, int):
        return spec
    m = re.fullmatch(r"\s*([A-Ga-g][#bB]?)(-?\d+)\s*", spec)
    if not m:
        raise ValueError(f"Invalid note name: {spec!r}")
    name = m.group(1).upper()
    octave = int(m.group(2))
    return (octave + 1) * 12 + _NOTE_OFFSETS[name]


def scale(root: Union[int, str], kind: str = "minor", octaves: int = 1) -> list[int]:
    """Generate MIDI note numbers for a scale (e.g. scale('F2', 'minor'))."""
    r = note(root)
    intervals = _SCALES[kind.lower()]
    return [r + 12 * o + iv for o in range(octaves) for iv in intervals]


def scale_degree(root: Union[int, str], kind: str, degree: int) -> int:
    """Resolve a 0-based (possibly negative or multi-octave) scale degree to a MIDI key."""
    r = note(root)
    intervals = _SCALES[kind.lower()]
    n = len(intervals)
    oct_shift, idx = divmod(int(degree), n)
    return max(0, min(127, r + oct_shift * 12 + intervals[idx]))


class _PatternMeta(type):
    """Allow FoxDot-style P[0, 2, 4] slicing syntax in addition to P([0, 2, 4])."""

    def __getitem__(cls, items) -> "P":
        if isinstance(items, tuple):
            return cls(list(items))
        return cls([items])


class P(list, metaclass=_PatternMeta):
    """
    FoxDot-style composable scale-degree / note pattern helper.

    Examples:
        mel = (P[0, 2, 4, 7] + (0, 2)).in_scale("D3", "phrygian_dom")
        bass_line = P[0, 0, 3, 2].stutter(2).in_scale("D2", "minor")
    """

    def __add__(self, other) -> "P":
        if isinstance(other, int):
            return P([
                tuple(x + other for x in item) if isinstance(item, tuple) else item + other
                for item in self
            ])
        if isinstance(other, tuple):
            # FoxDot lace/chord addition: P[0, 3] + (0, 2, 4) -> [(0, 2, 4), (3, 5, 7)]
            return P([
                tuple((item if isinstance(item, int) else item[0]) + off for off in other)
                for item in self
            ])
        if isinstance(other, list):
            n = max(len(self), len(other))
            return P([self[i % len(self)] + other[i % len(other)] for i in range(n)])
        return NotImplemented

    def reverse(self) -> "P":
        return P(list(reversed(self)))

    def rotate(self, n: int = 1) -> "P":
        if not self:
            return P()
        k = n % len(self)
        return P(list(self[k:]) + list(self[:k]))

    def stutter(self, n: int = 2) -> "P":
        out = []
        for item in self:
            out.extend([item] * max(1, int(n)))
        return P(out)

    def in_scale(self, root: Union[int, str], kind: str = "minor") -> list:
        """Convert scale-degree pattern items (ints or chord tuples) into MIDI keys."""
        out = []
        for item in self:
            if isinstance(item, (list, tuple)):
                out.append([scale_degree(root, kind, d) for d in item])
            else:
                out.append(scale_degree(root, kind, item))
        return out


def chord(root: Union[int, str], quality: str = "min7") -> list[int]:
    """Generate MIDI note numbers for a chord (e.g. chord('F3', 'min7'))."""
    r = note(root)
    return [r + iv for iv in _CHORDS[quality.lower()]]


def euclid(pulses: int, steps: int, rotation: int = 0) -> str:
    """Bjorklund Euclidean rhythm as a step string (e.g. euclid(5, 16) -> 'x..x..x..x..x...')."""
    if steps <= 0:
        return ""
    pulses = max(0, min(pulses, steps))
    if pulses == 0:
        return "." * steps
    pattern = ["x" if ((i * pulses) % steps) < pulses else "." for i in range(steps)]
    if rotation:
        rot = rotation % steps
        pattern = pattern[-rot:] + pattern[:-rot]
    return "".join(pattern)


def _resolve_socket_path(socket_name: str) -> str:
    if os.path.isabs(socket_name) or os.sep in socket_name:
        return socket_name
    return os.path.join(tempfile.gettempdir(), socket_name)


class RpcError(RuntimeError):
    pass


class EffectProxy:
    """Ergonomic handle to an Effect slot on a MixerChannel or InstrumentTrack."""

    def __init__(
        self,
        studio: "Studio",
        effect: Union[int, str],
        *,
        channel: Union[int, str, None] = None,
        track: str | None = None,
        pattern: int | None = None,
        info: dict | None = None,
    ):
        self._studio = studio
        self.effect = effect
        self.channel = channel
        self.track = track
        self.pattern = pattern
        self.info = info or {}
        self.index: int | None = self.info.get("index")
        self.name: str = str(self.info.get("name", effect))

    def _target_payload(self) -> dict:
        payload: dict = {}
        if self.channel is not None:
            payload["channel"] = self.channel
        elif self.track is not None:
            payload["track"] = self.track
            if self.pattern is not None:
                payload["pattern"] = self.pattern
        return payload

    def params(self) -> list[dict]:
        """List automatable parameters on this effect slot."""
        res = self._studio.effects(
            channel=self.channel,
            track=self.track,
            pattern=self.pattern,
            include_params=True,
        )
        for fx in res.get("effects", []):
            if self.index is not None and fx.get("index") == self.index:
                return fx.get("params", [])
            if str(fx.get("name", "")).lower() == self.name.lower():
                return fx.get("params", [])
        return []

    def set(
        self,
        *,
        normalized: bool = False,
        enabled: bool | None = None,
        **kwargs: float,
    ) -> list[dict]:
        """
        Fuzzy-set parameters on this effect slot (native plugin units by default; pass normalized=True for 0..1).

        Example:
            comp.set(threshold=-18.0, ratio=4.0, attack=5.0)
            reverb.set(wet=0.35, enabled=True)
        """
        results = []
        if enabled is not None and not kwargs:
            results.append(
                self._studio.set_effect_param(
                    self.index if self.index is not None else self.effect,
                    channel=self.channel,
                    track=self.track,
                    pattern=self.pattern,
                    enabled=enabled,
                )
            )
            return results

        first = True
        for pname, val in kwargs.items():
            res = self._studio.set_effect_param(
                self.index if self.index is not None else self.effect,
                pname.replace("_", " "),
                float(val),
                channel=self.channel,
                track=self.track,
                pattern=self.pattern,
                normalized=normalized,
                enabled=enabled if first else None,
            )
            first = False
            results.append(res)
        return results

    def remove(self) -> dict:
        """Remove this effect from its FX chain."""
        return self._studio.remove_effect(
            self.index if self.index is not None else self.effect,
            channel=self.channel,
            track=self.track,
            pattern=self.pattern,
        )

    def automate(
        self,
        param: Union[int, str],
        points: Sequence[Union[tuple[float, float], dict]],
        *,
        bar: int = 0,
        bars: int | None = None,
        normalized: bool = False,
        curve: str = "linear",
        track_name: str | None = None,
        clear: bool = True,
    ) -> dict:
        """Create or update an AutomationClip targeting a parameter on this effect."""
        return self._studio.set_automation(
            param,
            points,
            channel=self.channel,
            track=self.track,
            pattern=self.pattern,
            effect=self.index if self.index is not None else self.effect,
            bar=bar,
            bars=bars,
            normalized=normalized,
            curve=curve,
            track_name=track_name,
            clear=clear,
        )


class MidiFxChainProxy:
    """
    FoxDot-style fluent builder for an InstrumentTrack's live RT-safe MIDI FX rack.

    Every method directly creates/updates the corresponding device card in the
    track's MIDI FX tab inside OpenLoops Studio.

    Example:
        (lead.midifx.clear()
            .scale("D", "phrygian_dom")
            .chord("diatonic_triad", strum_ms=12)
            .arp("1/16", direction="up_down", octaves=2)
            .every(4, "stutter", count=4, division="1/32", pan=80)
            .every(8, "echo", division="3/16", repeats=3, diatonic_shift=2, pan=70))
    """

    def __init__(self, studio: "Studio", track: str, *, pattern: int | None = None):
        self._studio = studio
        self.track = track
        self._pattern = pattern

    def _base_payload(self) -> dict:
        payload: dict = {"track": self.track}
        if self._pattern is not None:
            payload["pattern"] = int(self._pattern)
        return payload

    def list(self) -> list[dict]:
        """Return all MIDI FX devices currently loaded on this track."""
        return self._studio.call("list_midifx", self._base_payload())["devices"]

    def clear(self) -> "MidiFxChainProxy":
        """Remove all MIDI FX devices from this track."""
        self._studio.call("clear_midifx", self._base_payload())
        return self

    def add(self, fx_type: str, **kwargs) -> "MidiFxChainProxy":
        """Append a MIDI FX device of `fx_type` with inline parameters."""
        payload = self._base_payload()
        payload["type"] = fx_type
        payload.update(kwargs)
        self._studio.call("add_midifx", payload)
        return self

    def set(self, index: int, **kwargs) -> "MidiFxChainProxy":
        """Update parameters or enabled state on device at `index`."""
        payload = self._base_payload()
        payload["index"] = int(index)
        payload.update(kwargs)
        self._studio.call("set_midifx", payload)
        return self

    def remove(self, index: int) -> "MidiFxChainProxy":
        """Remove the MIDI FX device at `index`."""
        payload = self._base_payload()
        payload["index"] = int(index)
        self._studio.call("remove_midifx", payload)
        return self

    def move(self, from_index: int, to_index: int) -> "MidiFxChainProxy":
        """Reorder a MIDI FX device from `from_index` to `to_index`."""
        payload = self._base_payload()
        payload["from"] = int(from_index)
        payload["to"] = int(to_index)
        self._studio.call("move_midifx", payload)
        return self

    def scale(
        self,
        root: Union[str, int] = "C",
        scale: str = "minor",
        *,
        mode: str = "snap_nearest",
        **kwargs,
    ) -> "MidiFxChainProxy":
        """Add a Scale Lock device (also sets diatonic ScaleContext for downstream FX)."""
        return self.add("scale_lock", root=root, scale=scale, mode=mode, **kwargs)

    def chord(
        self,
        chord: str = "minor",
        *,
        inversion: int = 0,
        octaves: int = 1,
        strum_ms: float = 0.0,
        direction: str = "up",
        vel_ramp: float = 0.0,
        **kwargs,
    ) -> "MidiFxChainProxy":
        """Add a Chord & Strum device (supports chromatic & diatonic chords)."""
        return self.add(
            "chord_strum",
            chord=chord,
            inversion=inversion,
            octaves=octaves,
            strum_ms=strum_ms,
            direction=direction,
            vel_ramp=vel_ramp,
            **kwargs,
        )

    def arp(
        self,
        rate: str = "1/16",
        *,
        direction: str = "up",
        octaves: int = 1,
        gate: float = 80.0,
        swing: float = 0.0,
        ratchet: int = 1,
        accent: float = 15.0,
        **kwargs,
    ) -> "MidiFxChainProxy":
        """Add a tempo-synced Arpeggiator device."""
        return self.add(
            "arpeggiator",
            rate=rate,
            direction=direction,
            octaves=octaves,
            gate=gate,
            swing=swing,
            ratchet=ratchet,
            accent=accent,
            **kwargs,
        )

    def humanize(
        self,
        *,
        chance: float = 100.0,
        vel: float = 15.0,
        timing_ms: float = 0.0,
        pitch_range: int = 0,
        pitch_chance: float = 25.0,
        seed: int = 1337,
        **kwargs,
    ) -> "MidiFxChainProxy":
        """Add a deterministic seeded Probability & Humanize device."""
        return self.add(
            "probability_humanize",
            chance=chance,
            vel=vel,
            timing_ms=timing_ms,
            pitch_range=pitch_range,
            pitch_chance=pitch_chance,
            seed=seed,
            **kwargs,
        )

    def echo(
        self,
        division: str = "3/16",
        *,
        repeats: int = 3,
        decay: float = 68.0,
        pitch_shift: int = 0,
        diatonic: bool = False,
        pan: int = 50,
        **kwargs,
    ) -> "MidiFxChainProxy":
        """Add a tempo-synced Note Echo (FoxDot .offadd when diatonic=True)."""
        return self.add(
            "note_echo",
            division=division,
            repeats=repeats,
            decay=decay,
            pitch_shift=pitch_shift,
            diatonic=diatonic,
            pan=pan,
            **kwargs,
        )

    def stutter(
        self,
        count: int = 4,
        *,
        division: str = "1/16T",
        gate: float = 70.0,
        pitch_step: int = 0,
        diatonic: bool = False,
        pan: int = 70,
        vel_ramp: float = -15.0,
        **kwargs,
    ) -> "MidiFxChainProxy":
        """Add a FoxDot-style Stutter device (retriggers note with stereo ping-pong pan)."""
        return self.add(
            "stutter",
            count=count,
            division=division,
            gate=gate,
            pitch_step=pitch_step,
            diatonic=diatonic,
            pan=pan,
            vel_ramp=vel_ramp,
            **kwargs,
        )

    def follow(
        self,
        source: Union[str, "TrackProxy"],
        *,
        mode: str = "root",
        transpose: int = 0,
        **kwargs,
    ) -> "MidiFxChainProxy":
        """Add a FoxDot-style Follow Track device (`mode`: 'root', 'chord', or 'scale')."""
        src_name = source.name if isinstance(source, TrackProxy) else str(source)
        return self.add("follow", source=src_name, mode=mode, transpose=transpose, **kwargs)

    def pattern(
        self,
        notes: str = "0 2 4 <7 5>",
        *,
        dur: str = "1",
        oct: str = "0",
        vel: str = "100",
        rate: str = "1/8",
        root: str = "C",
        scale: str = "minor",
        base_oct: int = 4,
        gate: float = 80.0,
        swing: float = 0.0,
        input_mode: str = "auto",
        **kwargs,
    ) -> "MidiFxChainProxy":
        """Add a stackable Live Pattern mini-notation MIDI FX device."""
        return self.add(
            "pattern",
            notes=str(notes),
            dur=str(dur),
            oct=str(oct),
            vel=str(vel),
            rate=rate,
            root=root,
            scale=scale,
            base_oct=int(base_oct),
            gate=float(gate),
            swing=float(swing),
            input_mode=input_mode,
            **kwargs,
        )

    def every(
        self,
        interval: int,
        fx_type: str,
        *,
        on: int | None = None,
        when: str = "bar",
        **kwargs,
    ) -> "MidiFxChainProxy":
        """
        FoxDot-style cycle-scheduled MIDI FX device.

        Examples:
            lead.midifx.every(4, "stutter", count=4, division="1/32", pan=80)
            lead.midifx.every(4, "echo", when="notes", on=4, repeats=2, diatonic_shift=2)
        """
        return self.add(
            fx_type,
            when=when,
            every=int(interval),
            on=int(interval if on is None else on),
            **kwargs,
        )

    def bake(self, *, bypass: bool = True) -> dict:
        """Deterministically bake this track's MIDI FX chain into editable Piano Roll clips."""
        payload = self._base_payload()
        payload["bypass"] = bool(bypass)
        return self._studio.call("bake_midifx", payload)


class ModRackProxy:
    """
    Bitwig-style fluent builder for an InstrumentTrack's inline ModulatorRack.

    Every method creates/updates modulators and bipolar modulation routes directly
    in the track's collapsible MOD strip (with live knob modulation rings and
    native CLAP_EVENT_PARAM_MOD forwarding for CLAP instruments).

    Example:
        (lead.mod.clear()
            .lfo("1/8", waveform="sine")
            .map("cutoff", 0.35)
            .map("pan", -0.25)
            .macro(0.6, name="Energy")
            .map("res", 0.40)
            .env_follower(source=1, invert=True)
            .map("vol", 0.55))
    """

    def __init__(self, studio: "Studio", track: str, *, pattern: int | None = None):
        self._studio = studio
        self.track = track
        self._pattern = pattern
        self._last_index: int | None = None

    def _base_payload(self) -> dict:
        payload: dict = {"track": self.track}
        if self._pattern is not None:
            payload["pattern"] = int(self._pattern)
        return payload

    def list(self) -> list[dict]:
        """Return all modulators and their modulation routes on this track."""
        return self._studio.call("list_modulators", self._base_payload())["modulators"]

    def clear(self) -> "ModRackProxy":
        """Remove all modulators and routes from this track."""
        self._studio.call("clear_modulators", self._base_payload())
        self._last_index = None
        return self

    def add(self, mod_type: str, **kwargs) -> "ModRackProxy":
        """Append a modulator (`lfo`, `macro`, `env_follower`, `step`, `random`)."""
        payload = self._base_payload()
        payload["type"] = mod_type
        payload.update(kwargs)
        res = self._studio.call("add_modulator", payload)
        self._last_index = int(res.get("added_index", len(res.get("modulators", [])) - 1))
        return self

    def lfo(
        self,
        rate: Union[str, int] = "1/4",
        *,
        waveform: str = "sine",
        hz: float | None = None,
        phase: float = 0.0,
        smooth: float = 0.0,
        bipolar: bool = True,
        retrigger: bool = False,
        name: str | None = None,
        **kwargs,
    ) -> "ModRackProxy":
        """Add an LFO modulator (tempo-synced `rate` or free-running `hz`)."""
        opts: dict = {
            "waveform": waveform,
            "phase": float(phase),
            "smooth": float(smooth),
            "bipolar": bool(bipolar),
            "retrigger": bool(retrigger),
            **kwargs,
        }
        if hz is not None:
            opts["hz"] = float(hz)
            opts["sync"] = False
        else:
            opts["rate"] = rate
            opts["sync"] = True
        if name is not None:
            opts["name"] = name
        return self.add("lfo", **opts)

    def macro(
        self,
        value: float = 0.5,
        *,
        name: str | None = None,
        bipolar: bool = False,
        **kwargs,
    ) -> "ModRackProxy":
        """Add a Macro knob modulator (0..1 or -1..+1 when bipolar=True)."""
        opts: dict = {"value": float(value), "bipolar": bool(bipolar), **kwargs}
        if name is not None:
            opts["name"] = name
        return self.add("macro", **opts)

    def env_follower(
        self,
        *,
        source: int = -1,
        attack_ms: float = 5.0,
        release_ms: float = 120.0,
        gain: float = 1.5,
        invert: bool = False,
        name: str | None = None,
        **kwargs,
    ) -> "ModRackProxy":
        """Add an Audio Envelope Follower (-1 = self track, or mixer channel index for sidechain ducking)."""
        opts: dict = {
            "source": int(source),
            "attack_ms": float(attack_ms),
            "release_ms": float(release_ms),
            "gain": float(gain),
            "invert": bool(invert),
            **kwargs,
        }
        if name is not None:
            opts["name"] = name
        return self.add("env_follower", **opts)

    def step(
        self,
        values: Sequence[float] | None = None,
        *,
        rate: Union[str, int] = "1/16",
        steps: int | None = None,
        smooth: float = 0.0,
        bipolar: bool = False,
        retrigger: bool = False,
        name: str | None = None,
        **kwargs,
    ) -> "ModRackProxy":
        """Add a 2..16-step tempo-synced Modulation Step Sequencer."""
        opts: dict = {
            "rate": rate,
            "smooth": float(smooth),
            "bipolar": bool(bipolar),
            "retrigger": bool(retrigger),
            **kwargs,
        }
        if values is not None:
            opts["values"] = [float(v) for v in values]
            opts["steps"] = len(opts["values"])
        elif steps is not None:
            opts["steps"] = int(steps)
        if name is not None:
            opts["name"] = name
        return self.add("step", **opts)

    def random(
        self,
        rate: Union[str, int] = "1/8",
        *,
        smooth: float = 0.65,
        seed: int = 1337,
        bipolar: bool = True,
        name: str | None = None,
        **kwargs,
    ) -> "ModRackProxy":
        """Add a deterministic seeded Random / Smooth Drift modulator."""
        opts: dict = {
            "rate": rate,
            "smooth": float(smooth),
            "seed": int(seed),
            "bipolar": bool(bipolar),
            **kwargs,
        }
        if name is not None:
            opts["name"] = name
        return self.add("random", **opts)

    def set(self, index: int, **kwargs) -> "ModRackProxy":
        """Update parameters or enabled state on modulator at `index`."""
        payload = self._base_payload()
        payload["index"] = int(index)
        payload.update(kwargs)
        self._studio.call("set_modulator", payload)
        self._last_index = int(index)
        return self

    def remove(self, index: int) -> "ModRackProxy":
        """Remove modulator at `index` and all its routes."""
        payload = self._base_payload()
        payload["index"] = int(index)
        self._studio.call("remove_modulator", payload)
        if self._last_index == index:
            self._last_index = None
        return self

    def map(
        self,
        param: Union[str, int],
        depth: float = 0.35,
        *,
        index: int | None = None,
        target_track: Union[str, "TrackProxy", None] = None,
    ) -> "ModRackProxy":
        """Route modulator (`index`, or most recently added) to `param` with bipolar depth (-1..+1)."""
        payload = self._base_payload()
        idx = self._last_index if index is None else index
        if idx is not None:
            payload["index"] = int(idx)
        payload["param"] = param.replace("_", " ") if isinstance(param, str) else param
        payload["depth"] = float(depth)
        if target_track is not None:
            payload["target_track"] = (
                target_track.name if isinstance(target_track, TrackProxy) else str(target_track)
            )
        self._studio.call("map_modulator", payload)
        return self

    def unmap(
        self,
        param: Union[str, int],
        *,
        index: int | None = None,
        target_track: Union[str, "TrackProxy", None] = None,
    ) -> "ModRackProxy":
        """Remove a modulation route from modulator (`index` or latest) to `param`."""
        payload = self._base_payload()
        idx = self._last_index if index is None else index
        if idx is not None:
            payload["index"] = int(idx)
        payload["param"] = param.replace("_", " ") if isinstance(param, str) else param
        if target_track is not None:
            payload["target_track"] = (
                target_track.name if isinstance(target_track, TrackProxy) else str(target_track)
            )
        self._studio.call("unmap_modulator", payload)
        return self


class TrackProxy:
    """Ergonomic handle to an OpenLoops InstrumentTrack (native or CLAP)."""

    def __init__(self, studio: "Studio", name: str, *, pattern: int | None = None):
        self._studio = studio
        self.name = name
        self._pattern = pattern

    @property
    def midifx(self) -> MidiFxChainProxy:
        """FoxDot-style fluent proxy to this track's stackable MIDI FX rack."""
        return MidiFxChainProxy(self._studio, self.name, pattern=self._pattern)

    @property
    def mod(self) -> ModRackProxy:
        """Bitwig-style fluent proxy to this track's inline ModulatorRack."""
        return ModRackProxy(self._studio, self.name, pattern=self._pattern)

    def loop(
        self,
        notes: Union[int, str, Sequence[Union[int, str, Sequence[Union[int, str]]]]],
        steps: Union[str, Sequence[int]] = "x...x...x...x...",
        *,
        bar: int = 0,
        bars: int = 1,
        gate: float = 0.85,
        volume: int = 100,
        pattern: int | None = None,
    ) -> dict:
        """
        Write a rhythmic/melodic loop into a Piano Roll MidiClip (Song Editor or Pattern Editor).

        Examples:
            kick.loop("C3", steps="x...x...x...x...")
            bass.loop(scale("F2", "minor")[:4], steps=euclid(7, 16))
            pad.loop([chord("F3", "min7"), chord("Ab3", "maj7")], steps="x.......x.......")
            pat_bass.loop(scale("F2", "lydian"), steps=euclid(9, 16), bars=2, pattern=0)
        """
        if isinstance(notes, (int, str)):
            melody = [notes]
        else:
            melody = list(notes)

        if isinstance(steps, str):
            grid = [c for c in steps if not c.isspace()]
            active = [c not in (".", "-", "_", "0") for c in grid]
            accent = [c in ("X", "!", "*") for c in grid]
        else:
            active = [bool(x) for x in steps]
            accent = [False] * len(active)

        n_steps = max(1, len(active))
        total_ticks = bars * TICKS_PER_BAR
        step_ticks = total_ticks / n_steps
        note_len = max(1, int(round(step_ticks * gate)))

        note_objs = []
        melody_idx = 0
        for i, hit in enumerate(active):
            if not hit:
                continue
            item = melody[melody_idx % len(melody)]
            melody_idx += 1
            keys = [note(k) for k in item] if isinstance(item, (list, tuple)) else [note(item)]
            start = int(round(i * step_ticks))
            vel = min(200, int(volume * (1.25 if accent[i] else 1.0)))
            for k in keys:
                note_objs.append({
                    "key": k,
                    "start": start,
                    "length": note_len,
                    "volume": vel,
                })

        payload: dict = {
            "track": self.name,
            "bar": bar,
            "bars": bars,
            "notes": note_objs,
        }
        pat_idx = self._pattern if pattern is None else pattern
        if pat_idx is not None:
            payload["pattern"] = int(pat_idx)
        return self._studio.call("set_pattern", payload)

    def code(
        self,
        notes: str | None = None,
        *,
        dur: str | None = None,
        oct: str | None = None,
        vel: str | None = None,
        rate: str | int | None = None,
        root: str | int | None = None,
        scale: str | int | None = None,
        base_oct: int | None = None,
        gate: float | None = None,
        swing: float | None = None,
        enabled: bool = True,
        queue: bool = False,
        pattern: int | None = None,
        bar: int | None = None,
    ) -> dict:
        """Set this track's per-row `</>` Live-Code mini-notation."""
        pat_idx = self._pattern if pattern is None else pattern
        return self._studio.set_pattern_code(
            self.name,
            notes,
            pattern=pat_idx,
            bar=bar,
            dur=dur,
            oct=oct,
            vel=vel,
            rate=rate,
            root=root,
            scale=scale,
            base_oct=base_oct,
            gate=gate,
            swing=swing,
            enabled=enabled,
            queue=queue,
        )

    def get_code(self, *, pattern: int | None = None, bar: int | None = None) -> dict:
        """Read this track's `</>` Live-Code config & diagnostics."""
        pat_idx = self._pattern if pattern is None else pattern
        return self._studio.get_pattern_code(self.name, pattern=pat_idx, bar=bar)

    def bake_code(self, *, pattern: int | None = None, bar: int | None = None) -> dict:
        """Bake this track's `</>` Live-Code row into editable Piano Roll notes."""
        pat_idx = self._pattern if pattern is None else pattern
        return self._studio.bake_pattern_code(self.name, pattern=pat_idx, bar=bar)

    def notes(
        self,
        *,
        pattern: int | None = None,
        clip_index: int | None = None,
        bar: float | None = None,
    ) -> dict:
        """Read MIDI notes from a clip on this track."""
        pat_idx = self._pattern if pattern is None else pattern
        return self._studio.get_notes(self.name, pattern=pat_idx, clip_index=clip_index, bar=bar)

    def params(self, *, pattern: int | None = None) -> list[dict]:
        """List all automatable parameters on this track (native or CLAP)."""
        payload: dict = {"track": self.name}
        if self._pattern is not None:
            payload["pattern"] = int(self._pattern)
        pat_idx = self._pattern if pattern is None else pattern
        if pat_idx is not None:
            payload["pattern"] = int(pat_idx)
        return self._studio.call("list_params", payload)["params"]

    def set(self, *, normalized: bool = True, pattern: int | None = None, **kwargs: float) -> list[dict]:
        """
        Fuzzy-set parameters by name (normalized 0.0..1.0 by default for fast live coding).

        Example:
            bass.set(cutoff=0.4, res=0.75)
            synth.set(gain=0.3, normalized=False)
        """
        results = []
        pat_idx = self._pattern if pattern is None else pattern
        for pname, val in kwargs.items():
            payload: dict = {
                "track": self.name,
                "param": pname.replace("_", " "),
                "value": float(val),
                "normalized": normalized,
            }
            if pat_idx is not None:
                payload["pattern"] = int(pat_idx)
            res = self._studio.call("set_param", payload)
            results.append(res)
        return results

    def add_effect(self, effect: str, *, reuse: bool = True) -> EffectProxy:
        """Add (or reuse) an effect on this track's FX chain."""
        return self._studio.add_effect(
            effect, track=self.name, pattern=self._pattern, reuse=reuse
        )

    def effects(self, *, include_params: bool = True) -> list[dict]:
        """List effects on this track's FX chain."""
        return self._studio.effects(
            track=self.name, pattern=self._pattern, include_params=include_params
        )["effects"]

    def automate(
        self,
        param: Union[int, str],
        points: Sequence[Union[tuple[float, float], dict]],
        *,
        bar: int = 0,
        bars: int | None = None,
        normalized: bool = False,
        curve: str = "linear",
        track_name: str | None = None,
        clear: bool = True,
    ) -> dict:
        """Create or update an AutomationClip targeting a parameter on this track."""
        return self._studio.set_automation(
            param,
            points,
            track=self.name,
            pattern=self._pattern,
            bar=bar,
            bars=bars,
            normalized=normalized,
            curve=curve,
            track_name=track_name,
            clear=clear,
        )

    def mix(
        self,
        *,
        volume: float | None = None,
        pan: float | None = None,
        muted: bool | None = None,
        mixer_channel: int | None = None,
    ) -> dict:
        payload: dict = {"track": self.name}
        if self._pattern is not None:
            payload["pattern"] = int(self._pattern)
        if volume is not None:
            payload["volume"] = volume
        if pan is not None:
            payload["pan"] = pan
        if muted is not None:
            payload["muted"] = muted
        if mixer_channel is not None:
            payload["mixer_channel"] = mixer_channel
        return self._studio.call("set_track_mix", payload)

    def groove(
        self,
        style: str = "house",
        *,
        complexity: float = 0.5,
        intensity: float = 0.7,
        swing: float | None = None,
        humanize: float = 0.1,
        fill: float = 0.5,
        bars: int = 2,
        bar: int = 0,
        seed: int = 1,
        kick: bool = True,
        snare: bool = True,
        hats: bool = True,
        perc: bool = True,
    ) -> dict:
        """
        Generate a GarageBand-style drum groove directly into this track's MidiClip.

        Styles: "house", "hiphop", "trap", "rock", "breakbeat"
        Example:
            drums.groove("hiphop", complexity=0.65, intensity=0.8, swing=0.25, bars=4)
        """
        payload: dict = {
            "track": self.name,
            "style": style,
            "complexity": float(complexity),
            "intensity": float(intensity),
            "humanize": float(humanize),
            "fill": float(fill),
            "bars": int(bars),
            "bar": int(bar),
            "seed": int(seed),
            "kick": bool(kick),
            "snare": bool(snare),
            "hats": bool(hats),
            "perc": bool(perc),
        }
        if swing is not None:
            payload["swing"] = float(swing)
        return self._studio.call("generate_groove", payload)

    def freeze(
        self,
        *,
        tail_seconds: float = 0.5,
        bars: int = 0,
        include_mixer_fx: bool = True,
        output_dir: str = "",
    ) -> dict:
        """Non-destructively bounce this instrument track to a frozen SampleTrack WAV clip."""
        payload: dict = {
            "track": self.name,
            "tail_seconds": float(tail_seconds),
            "bars": int(bars),
            "include_mixer_fx": bool(include_mixer_fx),
        }
        if output_dir:
            payload["output_dir"] = output_dir
        return self._studio.call("freeze_track", payload)

    def unfreeze(self, *, remove_file: bool = False) -> dict:
        """Remove the frozen companion SampleTrack and unmute this instrument track."""
        return self._studio.call("unfreeze_track", {
            "track": self.name,
            "remove_file": bool(remove_file),
        })


class PatternProxy:
    """Ergonomic handle to a PatternStore pattern (for live coding & quantized switching)."""

    def __init__(self, studio: "Studio", index: int, name: str):
        self._studio = studio
        self.index = int(index)
        self.name = name

    def track(self, name: str) -> TrackProxy:
        """Target a Pattern Editor track inside this pattern."""
        return TrackProxy(self._studio, name, pattern=self.index)

    def ensure_track(self, name: str, instrument: str = "tripleoscillator") -> TrackProxy:
        """Create or reuse an instrument track in Pattern Editor and bind it to this pattern."""
        self._studio.call(
            "add_track",
            {"name": name, "instrument": instrument, "reuse": True, "target": "pattern"},
        )
        return TrackProxy(self._studio, name, pattern=self.index)

    def set_steps(
        self,
        track: str,
        steps: Union[str, Sequence[int]],
        *,
        notes: Union[int, str, Sequence[Union[int, str, Sequence[Union[int, str]]]]] = "C3",
        bars: int = 1,
        gate: float = 0.85,
        volume: int = 100,
    ) -> dict:
        """Replace a track's pattern steps/notes cleanly (idempotent on re-run)."""
        return self.track(track).loop(
            notes, steps=steps, bars=bars, gate=gate, volume=volume, pattern=self.index
        )

    def set_notes(
        self,
        track: str,
        notes: Union[int, str, Sequence[Union[int, str, Sequence[Union[int, str]]]]],
        *,
        steps: Union[str, Sequence[int]] = "x...x...x...x...",
        bars: int = 1,
        gate: float = 0.85,
        volume: int = 100,
    ) -> dict:
        """Replace a track's melodic notes in this pattern cleanly (idempotent on re-run)."""
        return self.track(track).loop(
            notes, steps=steps, bars=bars, gate=gate, volume=volume, pattern=self.index
        )

    def code(
        self,
        track: str,
        notes: str | None = None,
        *,
        dur: str | None = None,
        oct: str | None = None,
        vel: str | None = None,
        rate: str | int | None = None,
        root: str | int | None = None,
        scale: str | int | None = None,
        base_oct: int | None = None,
        gate: float | None = None,
        swing: float | None = None,
        enabled: bool = True,
        queue: bool = False,
    ) -> dict:
        """Set a track's per-row `</>` Live-Code mini-notation in this pattern."""
        return self._studio.set_pattern_code(
            track,
            notes,
            pattern=self.index,
            dur=dur,
            oct=oct,
            vel=vel,
            rate=rate,
            root=root,
            scale=scale,
            base_oct=base_oct,
            gate=gate,
            swing=swing,
            enabled=enabled,
            queue=queue,
        )

    def get_code(self, track: str) -> dict:
        """Read a track's per-row `</>` Live-Code config in this pattern."""
        return self._studio.get_pattern_code(track, pattern=self.index)

    def bake_code(self, track: str) -> dict:
        """Bake a track's `</>` Live-Code row into editable Piano Roll notes."""
        return self._studio.bake_pattern_code(track, pattern=self.index)

    def queue(self, *, quantize: Union[str, int] = "1 bar", play: bool = False) -> dict:
        """Queue this pattern to switch seamlessly on the next bar/beat/pattern boundary."""
        return self._studio.queue_pattern(self.index, quantize=quantize, play=play)


class ScriptTrackProxy:
    """Ergonomic handle to a Song Editor Python Trigger Track (ScriptTrack)."""

    def __init__(self, studio: "Studio", name: str):
        self._studio = studio
        self.name = name

    def trigger(
        self,
        bar: int,
        *,
        bars: int = 1,
        script: str | None = None,
        code: str | None = None,
        label: str | None = None,
        every: int = 0,
        lookahead: bool = True,
    ) -> dict:
        """Place or update a Python trigger clip at `bar` (0-indexed Song bar)."""
        payload: dict = {
            "track": self.name,
            "bar": int(bar),
            "bars": int(bars),
            "every": int(every),
            "lookahead": bool(lookahead),
        }
        if script is not None:
            payload["script"] = str(script)
        if code is not None:
            payload["code"] = str(code)
        if label is not None:
            payload["label"] = str(label)
        return self._studio.call("add_script_trigger", payload)

    def triggers(self) -> list[dict]:
        """List all trigger clips currently placed on this Python Track."""
        for t in self._studio.script_tracks():
            if t.get("name") == self.name:
                return t.get("triggers", [])
        return []

    def remove(self, bar: int) -> dict:
        """Remove the Python trigger clip starting at `bar`."""
        return self._studio.call("remove_script_trigger", {"track": self.name, "bar": int(bar)})

    def clear(self) -> dict:
        """Remove all Python trigger clips from this track."""
        return self._studio.call("remove_script_trigger", {"track": self.name, "clear": True})

    def run(self, bar: int) -> dict:
        """Execute the Python trigger clip at `bar` immediately."""
        return self._studio.call("run_script_trigger", {"track": self.name, "bar": int(bar)})


class Studio:
    """Connection to a running OpenLoops Studio instance via local JSON-RPC."""

    def __init__(self, socket_name: str | None = None, timeout: float = 5.0):
        name = socket_name or os.environ.get("OPENLOOPS_RPC_SOCKET", "openloops-rpc")
        self._path = _resolve_socket_path(name)
        self._sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self._sock.settimeout(timeout)
        try:
            self._sock.connect(self._path)
            self._rfile = self._sock.makefile("r", encoding="utf-8")
        except Exception:
            self._sock.close()
            raise
        self._next_id = 1

    def close(self) -> None:
        try:
            self._rfile.close()
        finally:
            self._sock.close()

    def __enter__(self) -> "Studio":
        return self

    def __exit__(self, *args) -> None:
        self.close()

    def call(self, method: str, params: dict | None = None) -> dict:
        req = {
            "jsonrpc": "2.0",
            "id": self._next_id,
            "method": method,
            "params": params or {},
        }
        self._next_id += 1
        wire = (json.dumps(req, separators=(",", ":")) + "\n").encode("utf-8")
        self._sock.sendall(wire)
        line = self._rfile.readline()
        if not line:
            raise RpcError("OpenLoops RPC connection closed")
        resp = json.loads(line)
        if "error" in resp:
            err = resp["error"]
            raise RpcError(f"RPC error {err.get('code')}: {err.get('message')}")
        return resp["result"]

    def ping(self) -> dict:
        return self.call("ping")

    def state(self) -> dict:
        return self.call("get_state")

    @property
    def bpm(self) -> int:
        return self.state()["bpm"]

    @bpm.setter
    def bpm(self, value: int) -> None:
        self.call("set_bpm", {"bpm": int(value)})

    def play(self) -> None:
        self.call("play")

    def stop(self) -> None:
        self.call("stop")

    def track(self, name: str, instrument: str = "tripleoscillator", *, reuse: bool = True) -> TrackProxy:
        """Create or reuse an instrument track (supports native names OR CLAP plugin IDs/names)."""
        self.call("add_track", {"name": name, "instrument": instrument, "reuse": reuse})
        return TrackProxy(self, name)

    def pattern_track(self, name: str, *, pattern: int = 0) -> TrackProxy:
        """Return a TrackProxy targeting an existing Pattern Editor track."""
        return TrackProxy(self, name, pattern=pattern)

    def set_pattern_code(
        self,
        track: str,
        notes: str | None = None,
        *,
        pattern: int | None = None,
        bar: int | None = None,
        dur: str | None = None,
        oct: str | None = None,
        vel: str | None = None,
        rate: str | int | None = None,
        root: str | int | None = None,
        scale: str | int | None = None,
        base_oct: int | None = None,
        gate: float | None = None,
        swing: float | None = None,
        enabled: bool = True,
        queue: bool = False,
    ) -> dict:
        """Enable/update a per-row `</>` Live-Code mini-notation clip on a track."""
        payload: dict = {"track": track, "enabled": bool(enabled), "queue": bool(queue)}
        if pattern is not None:
            payload["pattern"] = int(pattern)
        if bar is not None:
            payload["bar"] = int(bar)
        if notes is not None:
            payload["notes"] = str(notes)
        if dur is not None:
            payload["dur"] = str(dur)
        if oct is not None:
            payload["oct"] = str(oct)
        if vel is not None:
            payload["vel"] = str(vel)
        if rate is not None:
            payload["rate"] = rate
        if root is not None:
            payload["root"] = root
        if scale is not None:
            payload["scale"] = scale
        if base_oct is not None:
            payload["base_oct"] = int(base_oct)
        if gate is not None:
            payload["gate"] = float(gate)
        if swing is not None:
            payload["swing"] = float(swing)
        return self.call("set_pattern_code", payload)

    def get_pattern_code(
        self,
        track: str,
        *,
        pattern: int | None = None,
        bar: int | None = None,
    ) -> dict:
        """Read the current `</>` Live-Code mini-notation config & diagnostics from a track clip."""
        payload: dict = {"track": track}
        if pattern is not None:
            payload["pattern"] = int(pattern)
        if bar is not None:
            payload["bar"] = int(bar)
        return self.call("get_pattern_code", payload)

    def bake_pattern_code(
        self,
        track: str,
        *,
        pattern: int | None = None,
        bar: int | None = None,
    ) -> dict:
        """Bake a `</>` Live-Code clip into editable Piano Roll Note events."""
        payload: dict = {"track": track}
        if pattern is not None:
            payload["pattern"] = int(pattern)
        if bar is not None:
            payload["bar"] = int(bar)
        return self.call("bake_pattern_code", payload)

    def hush(self, *, unmute: bool = False) -> list[dict]:
        """FoxDot/Tidal-style hush(): mute (or unmute) all Pattern Editor instrument tracks atomically."""
        st = self.state()
        tracks = [t for t in st.get("pattern_tracks", []) if t.get("name")]
        if not tracks:
            return []
        results = []
        label = "Unmute All Tracks" if unmute else "Hush All Tracks"
        with self.undo_macro(label):
            for trk in tracks:
                results.append(self.call("set_track_mix", {
                    "track": trk["name"],
                    "pattern": st.get("current_pattern", 0),
                    "muted": not bool(unmute),
                }))
        return results

    def script_track(self, name: str = "Python Triggers", *, reuse: bool = True) -> "ScriptTrackProxy":
        """Create or reuse a Song Editor Python Trigger Track."""
        res = self.call("add_script_track", {"name": str(name), "reuse": bool(reuse)})
        return ScriptTrackProxy(self, res.get("name", name))

    def script_tracks(self) -> list[dict]:
        """List all Python Trigger Tracks and their timeline trigger clips."""
        return self.call("list_script_tracks").get("tracks", [])

    def add_effect(
        self,
        effect: str,
        *,
        channel: Union[int, str, None] = None,
        track: str | None = None,
        pattern: int | None = None,
        reuse: bool = True,
    ) -> EffectProxy:
        """Add (or reuse) a built-in or CLAP effect on a mixer channel or instrument track."""
        payload: dict = {"effect": effect, "reuse": bool(reuse)}
        if channel is not None:
            payload["channel"] = channel
        elif track is not None:
            payload["track"] = track
            if pattern is not None:
                payload["pattern"] = int(pattern)
        else:
            raise ValueError("Specify either channel=... or track=...")
        res = self.call("add_effect", payload)
        return EffectProxy(
            self,
            res.get("index", effect),
            channel=channel,
            track=track,
            pattern=pattern,
            info=res,
        )

    def effects(
        self,
        *,
        channel: Union[int, str, None] = None,
        track: str | None = None,
        pattern: int | None = None,
        include_params: bool = True,
    ) -> dict:
        """List effects on a mixer channel or instrument track."""
        payload: dict = {"include_params": bool(include_params)}
        if channel is not None:
            payload["channel"] = channel
        elif track is not None:
            payload["track"] = track
            if pattern is not None:
                payload["pattern"] = int(pattern)
        else:
            raise ValueError("Specify either channel=... or track=...")
        return self.call("list_effects", payload)

    def set_effect_param(
        self,
        effect: Union[int, str],
        param: Union[int, str, None] = None,
        value: float | None = None,
        *,
        channel: Union[int, str, None] = None,
        track: str | None = None,
        pattern: int | None = None,
        normalized: bool = False,
        enabled: bool | None = None,
    ) -> dict:
        """Set a parameter or enabled state on an effect slot."""
        payload: dict = {"effect": effect}
        if channel is not None:
            payload["channel"] = channel
        elif track is not None:
            payload["track"] = track
            if pattern is not None:
                payload["pattern"] = int(pattern)
        else:
            raise ValueError("Specify either channel=... or track=...")
        if param is not None:
            payload["param"] = param
            payload["value"] = float(0.0 if value is None else value)
            payload["normalized"] = bool(normalized)
        if enabled is not None:
            payload["enabled"] = bool(enabled)
        return self.call("set_effect_param", payload)

    def remove_effect(
        self,
        effect: Union[int, str],
        *,
        channel: Union[int, str, None] = None,
        track: str | None = None,
        pattern: int | None = None,
    ) -> dict:
        """Remove an effect slot from a mixer channel or instrument track."""
        payload: dict = {"effect": effect}
        if channel is not None:
            payload["channel"] = channel
        elif track is not None:
            payload["track"] = track
            if pattern is not None:
                payload["pattern"] = int(pattern)
        else:
            raise ValueError("Specify either channel=... or track=...")
        return self.call("remove_effect", payload)

    def set_automation(
        self,
        param: Union[int, str],
        points: Sequence[Union[tuple[float, float], dict]],
        *,
        track: str | None = None,
        channel: Union[int, str, None] = None,
        effect: Union[int, str, None] = None,
        pattern: int | None = None,
        bar: int = 0,
        bars: int | None = None,
        normalized: bool = False,
        curve: str = "linear",
        track_name: str | None = None,
        clear: bool = True,
    ) -> dict:
        """Create or update an AutomationClip targeting a track, effect, or mixer parameter."""
        pts = []
        for p in points:
            if isinstance(p, dict):
                pts.append(p)
            else:
                pts.append({"bar": float(p[0]), "value": float(p[1])})
        payload: dict = {
            "param": param,
            "points": pts,
            "bar": int(bar),
            "normalized": bool(normalized),
            "curve": str(curve),
            "clear": bool(clear),
        }
        if track is not None:
            payload["track"] = track
            if pattern is not None:
                payload["pattern"] = int(pattern)
        if channel is not None:
            payload["channel"] = channel
        if effect is not None:
            payload["effect"] = effect
        if bars is not None:
            payload["bars"] = int(bars)
        if track_name is not None:
            payload["track_name"] = track_name
        return self.call("set_automation", payload)

    def save(self, path: str, *, with_resources: bool = False) -> dict:
        """Save the current project to an OpenLoops project file (.olp / .mpt)."""
        return self.call("save_project", {
            "path": path,
            "with_resources": bool(with_resources),
        })

    def mixer(self) -> list[dict]:
        """List all mixer channels, routes, sidechains, and per-channel PDC latencies."""
        return self.call("list_mixer")["channels"]

    def add_channel(self, name: str | None = None) -> dict:
        """Create a new mixer channel and return {index, name}."""
        payload = {"name": name} if name else {}
        return self.call("create_mixer_channel", payload)

    def set_mixer_channel(
        self,
        channel: int,
        *,
        name: str | None = None,
        color: str | None = None,
        volume: float | None = None,
        pan: float | None = None,
        stereo_separation: float | None = None,
        invert_phase: bool | None = None,
        swap_stereo: bool | None = None,
        muted: bool | None = None,
        external_output_pair: int | None = None,
        export_jack_port: bool | None = None,
    ) -> dict:
        """Configure mixer channel properties, external hardware output pair (-1=internal, 0=Out 1-2, 1=Out 3-4...), and JACK port export."""
        payload: dict = {"channel": int(channel)}
        if name is not None:
            payload["name"] = name
        if color is not None:
            payload["color"] = color
        if volume is not None:
            payload["volume"] = float(volume)
        if pan is not None:
            payload["pan"] = float(pan)
        if stereo_separation is not None:
            payload["stereo_separation"] = float(stereo_separation)
        if invert_phase is not None:
            payload["invert_phase"] = bool(invert_phase)
        if swap_stereo is not None:
            payload["swap_stereo"] = bool(swap_stereo)
        if muted is not None:
            payload["muted"] = bool(muted)
        if external_output_pair is not None:
            payload["external_output_pair"] = int(external_output_pair)
        if export_jack_port is not None:
            payload["export_jack_port"] = bool(export_jack_port)
        return self.call("set_mixer_channel", payload)

    def send(
        self,
        from_ch: int,
        to_ch: int,
        amount: float = 1.0,
        *,
        sidechain: bool = False,
        pre_fader: bool = False,
        tap: str | None = None,
        muted: bool | None = None,
        pan: float | None = None,
        mono: bool | None = None,
    ) -> dict:
        """Create or update a mixer send (tap: 'post_fader'|'pre_fader'|'pre_fx', muted, pan -100..100, mono, sidechain)."""
        payload: dict = {
            "from": int(from_ch),
            "to": int(to_ch),
            "amount": float(amount),
            "sidechain": bool(sidechain),
            "pre_fader": bool(pre_fader),
        }
        if tap is not None:
            payload["tap"] = tap
        if muted is not None:
            payload["muted"] = bool(muted)
        if pan is not None:
            payload["pan"] = float(pan)
        if mono is not None:
            payload["mono"] = bool(mono)
        return self.call("add_send", payload)

    def sidechain(self, from_ch: int, to_ch: int, amount: float = 1.0) -> dict:
        """Route from_ch into to_ch's Aux 3/4 sidechain input with automatic PDC alignment."""
        return self.send(from_ch, to_ch, amount=amount, sidechain=True)

    def remove_send(self, from_ch: int, to_ch: int) -> dict:
        """Remove a mixer send between from_ch and to_ch."""
        return self.call("remove_send", {"from": int(from_ch), "to": int(to_ch)})

    def audio_io(self) -> dict:
        """Inspect active audio device, available hardware output pairs, and registered JACK bus ports."""
        return self.call("list_audio_io")

    def apply_routing_preset(self, preset: str) -> dict:
        """Apply a routing preset ('studio_stereo', 'dj_main_cue', 'live_click_iem', 'stems_bus')."""
        return self.call("apply_routing_preset", {"preset": preset})

    def pdc(self) -> dict:
        """Return full-graph Plugin Delay Compensation metrics (master total, channels, and buses)."""
        return self.call("get_pdc")

    def groove_styles(self) -> list[dict]:
        """List available GarageBand-style rhythm presets (id, name, suggested_bpm, default_swing)."""
        return self.call("list_groove_styles")["styles"]

    def plugins(self) -> dict:
        """List built-in instruments and discovered CLAP instruments & effects."""
        return self.call("list_plugins")

    def record_status(self) -> dict:
        """Return live audio capture status, input peaks, and active recording stats."""
        return self.call("record_status")

    def arm_track(self, track: str, *, armed: bool = True, monitor: bool = False) -> dict:
        """Arm or disarm a SampleTrack (creating it if needed) and configure live input monitoring."""
        return self.call("track_arm", {"track": track, "armed": bool(armed), "monitor": bool(monitor)})

    def record_start(
        self,
        *,
        track: str | None = None,
        input_gain_db: float | None = None,
        input_mode: int | None = None,
        count_in_bars: int | None = None,
        auto_threshold_db: float | None = None,
        latency_comp: bool | None = None,
        latency_offset_ms: float | None = None,
        loop_auto_takes: bool | None = None,
        punch_in_out: bool | None = None,
        punch_in_tick: int | None = None,
        punch_out_tick: int | None = None,
        output_dir: str | None = None,
    ) -> dict:
        """Start lock-free WAV recording onto an armed SampleTrack (optional count-in, auto-threshold, latency comp, loop auto-takes, & auto punch-in/out)."""
        payload: dict = {}
        if track is not None:
            payload["track"] = track
        if input_gain_db is not None:
            payload["input_gain_db"] = float(input_gain_db)
        if input_mode is not None:
            payload["input_mode"] = int(input_mode)
        if count_in_bars is not None:
            payload["count_in_bars"] = int(count_in_bars)
        if auto_threshold_db is not None:
            payload["auto_threshold_db"] = float(auto_threshold_db)
            payload["auto_threshold"] = True
        if latency_comp is not None:
            payload["latency_comp"] = bool(latency_comp)
        if latency_offset_ms is not None:
            payload["latency_offset_ms"] = float(latency_offset_ms)
        if loop_auto_takes is not None:
            payload["loop_auto_takes"] = bool(loop_auto_takes)
        if punch_in_out is not None:
            payload["punch_in_out"] = bool(punch_in_out)
        if punch_in_tick is not None:
            payload["punch_in_tick"] = int(punch_in_tick)
        if punch_out_tick is not None:
            payload["punch_out_tick"] = int(punch_out_tick)
        if output_dir is not None:
            payload["output_dir"] = output_dir
        return self.call("record_start", payload)

    def record_stop(self, *, create_clip: bool = True) -> dict:
        """Stop active WAV recording and optionally insert a SampleClip on the armed track."""
        return self.call("record_stop", {"create_clip": bool(create_clip)})

    def record_split_take(
        self, *, next_tick: int | None = None, mute_previous: bool = False, use_take_lanes: bool = True
    ) -> dict:
        """Finalize current recording take into a Take Lane clip and immediately begin the next take WAV."""
        payload: dict = {"mute_previous": bool(mute_previous), "use_take_lanes": bool(use_take_lanes)}
        if next_tick is not None:
            payload["next_tick"] = int(next_tick)
        return self.call("record_split_take", payload)

    def dump_retro_capture(
        self,
        *,
        track: str = "",
        seconds: float = 20.0,
        start_tick: int | None = None,
        output_dir: str = "",
    ) -> dict:
        """Dump the last `seconds` from the always-listening retrospective input buffer to a WAV clip."""
        payload: dict = {"seconds": float(seconds)}
        if track:
            payload["track"] = track
        if start_tick is not None:
            payload["start_tick"] = int(start_tick)
        if output_dir:
            payload["output_dir"] = output_dir
        return self.call("record_dump_retro", payload)

    def take_lanes(
        self,
        track: str,
        *,
        expanded: bool | None = None,
        solo_lane: int | None = None,
        auto_crossfade: bool | None = None,
    ) -> dict:
        """Inspect or configure Take Lanes and Automatic Crossfades on a SampleTrack."""
        payload: dict = {"track": track}
        if expanded is not None:
            payload["expanded"] = bool(expanded)
        if solo_lane is not None:
            payload["solo_lane"] = int(solo_lane)
        if auto_crossfade is not None:
            payload["auto_crossfade"] = bool(auto_crossfade)
        return self.call("track_take_lanes", payload)

    def comp_take(
        self,
        track: str,
        take_lane: int,
        *,
        start_bar: float = 0.0,
        end_bar: float = 1.0,
        crossfade_pad_ticks: int = 6,
    ) -> dict:
        """Swipe-comp [start_bar, end_bar) from take_lane onto Lane 0 (Main Comp Lane) with automatic crossfades."""
        return self.call("track_comp_take", {
            "track": track,
            "take_lane": int(take_lane),
            "start_bar": float(start_bar),
            "end_bar": float(end_bar),
            "crossfade_pad_ticks": int(crossfade_pad_ticks),
        })

    def clip_audio_tools(self, track: str, op: str = "analyze", *, clip_index: int = 0, **kwargs) -> dict:
        """Run audio clip analysis or non-destructive/offline tools (analyze, normalize, trim_silence, remove_dc, fit_bars, time_stretch, fit_tempo, pitch_shift, detect_transients, slice_transients, set_props)."""
        payload = {"track": track, "clip_index": int(clip_index), "op": op, **kwargs}
        return self.call("clip_audio_tools", payload)

    def consolidate(
        self,
        *,
        start_bar: int = 0,
        bars: int = 0,
        tail_seconds: float = 0.5,
        name: str = "Consolidated",
        mute_sources: bool = False,
        output_dir: str = "",
    ) -> dict:
        """Consolidate the active Song mix over [start_bar, start_bar + bars) to a WAV SampleClip on a new SampleTrack."""
        payload: dict = {
            "start_bar": int(start_bar),
            "bars": int(bars),
            "tail_seconds": float(tail_seconds),
            "name": name,
            "mute_sources": bool(mute_sources),
        }
        if output_dir:
            payload["output_dir"] = output_dir
        return self.call("consolidate", payload)

    def set_steps(
        self,
        track: str | int | None = None,
        *,
        pattern: int | None = None,
        ascii: str | None = None,
        steps: int | None = None,
        division: str | None = None,
        euclidean: tuple[int, int] | tuple[int, int, int] | dict | None = None,
        fill_every: int | None = None,
        offset: int = 0,
        rotate: int | None = None,
        humanize: bool | dict | None = None,
        swing: float | None = None,
        clear: bool = False,
    ) -> dict:
        """Configure a Pattern Editor step track (ASCII notation, polymeter steps, polyrhythm division, Euclidean, rotate, humanize, swing)."""
        payload: dict = {}
        if track is not None:
            payload["track"] = track
        if pattern is not None:
            payload["pattern"] = int(pattern)
        if ascii is not None:
            payload["ascii"] = str(ascii)
        if steps is not None:
            payload["steps"] = int(steps)
        if division is not None:
            payload["division"] = str(division)
        if euclidean is not None:
            if isinstance(euclidean, dict):
                payload["euclidean"] = euclidean
            else:
                hits = int(euclidean[0])
                n_steps = int(euclidean[1])
                rot = int(euclidean[2]) if len(euclidean) > 2 else 0
                payload["euclidean"] = {"hits": hits, "steps": n_steps, "rotation": rot}
        if fill_every is not None:
            payload["fill_every"] = int(fill_every)
            payload["offset"] = int(offset)
        if rotate is not None:
            payload["rotate"] = int(rotate)
        if humanize is not None:
            payload["humanize"] = humanize
        if swing is not None:
            payload["swing"] = float(swing)
        if clear:
            payload["clear"] = True
        return self.call("pattern_steps", payload)

    def set_pattern_swing(self, percent: float) -> dict:
        """Set global Pattern Editor swing percentage (0..100%)."""
        return self.call("pattern_steps", {"swing": float(percent)})

    def undo(self, steps: int = 1) -> dict:
        """Undo one or more global actions (up to 100 steps)."""
        return self.call("undo", {"steps": int(steps)})

    def redo(self, steps: int = 1) -> dict:
        """Redo one or more undone global actions."""
        return self.call("redo", {"steps": int(steps)})

    def undo_history(self, *, jump_to: int | None = None, clear: bool = False) -> dict:
        """Inspect global 100-step undo history, jump directly to a step, or clear it."""
        payload: dict = {}
        if jump_to is not None:
            payload["jump_to"] = int(jump_to)
        if clear:
            payload["clear"] = True
        return self.call("undo_history", payload)

    @contextmanager
    def undo_macro(self, label: str = "Script", category: str = "Script"):
        """Group all RPC mutations inside this block into a single Ctrl+Z undo step."""
        self.call("begin_undo_macro", {"label": label, "category": category})
        try:
            yield self
        finally:
            self.call("end_undo_macro")

    # ---- Live Pattern Queuing & Idempotent Upsert Helpers ----

    def list_patterns(self) -> list[dict]:
        """List all patterns in PatternStore with active/queued flags."""
        return self.call("list_patterns").get("patterns", [])

    def ensure_pattern(self, name: str) -> PatternProxy:
        """Return an existing PatternStore pattern by name, or create it once (idempotent)."""
        res = self.call("ensure_pattern", {"name": name})
        return PatternProxy(self, res["index"], res.get("name", name))

    def queue_pattern(
        self,
        pattern: Union[int, str],
        *,
        quantize: Union[str, int] = "1 bar",
        play: bool = False,
    ) -> dict:
        """
        Queue a pattern transition quantized to a musical boundary.

        quantize: '1 beat', '1 bar', '2 bars', '4 bars', '8 bars', 'end', 'immediate', or ticks.
        """
        return self.call(
            "queue_pattern",
            {"pattern": pattern, "quantize": quantize, "play": bool(play)},
        )

    def cancel_queued_pattern(self) -> dict:
        """Cancel any pending quantized pattern transition."""
        return self.call("cancel_queued_pattern")

    def ensure_track(
        self,
        name: str,
        instrument: str = "tripleoscillator",
        *,
        preset: str | None = None,
        target: str = "pattern",
        pattern: int | None = None,
    ) -> TrackProxy:
        """
        Create or reuse an instrument track by name without duplicating (idempotent).

        Defaults to target='pattern' (Pattern Editor) for live-coding workflows;
        pass target='song' to create in the Song Editor instead.
        Optionally pass preset='DirtyReece' to load a factory/user .xpf preset on creation.
        """
        use_pattern = (target == "pattern") or (pattern is not None)
        payload: dict = {
            "name": name,
            "instrument": instrument,
            "reuse": True,
            "target": "pattern" if use_pattern else "song",
        }
        if preset:
            payload["preset"] = preset
        self.call("add_track", payload)
        if use_pattern:
            return TrackProxy(self, name, pattern=0 if pattern is None else int(pattern))
        return TrackProxy(self, name)

    def ensure_effect(
        self,
        effect: str,
        *,
        channel: Union[int, str, None] = None,
        track: str | None = None,
        pattern: int | None = None,
    ) -> EffectProxy:
        """Insert or reuse an existing matching effect on a mixer channel or track (idempotent)."""
        return self.add_effect(
            effect, channel=channel, track=track, pattern=pattern, reuse=True
        )

    def ensure_modulator(
        self,
        track: str,
        mod_type: str = "lfo",
        *,
        name: str | None = None,
        pattern: int | None = None,
        **kwargs,
    ) -> dict:
        """Create or update an existing modulator on a track by name/type without duplicating."""
        base: dict = {"track": track}
        if pattern is not None:
            base["pattern"] = int(pattern)
        existing = self.call("list_modulators", base).get("modulators", [])
        match_idx = None
        for m in existing:
            if name and str(m.get("name", "")).lower() == name.lower():
                match_idx = m.get("index")
                break
            if not name and str(m.get("type", "")).lower() == mod_type.lower():
                match_idx = m.get("index")
                break
        if match_idx is not None:
            payload = dict(base, index=match_idx, **kwargs)
            if name is not None:
                payload["name"] = name
            return self.call("set_modulator", payload)
        payload = dict(base, type=mod_type, **kwargs)
        if name is not None:
            payload["name"] = name
        return self.call("add_modulator", payload)

    # ---- SampleTracks, Timeline Clips, Notes, Automation & Selection ----

    def sample_tracks(self, *, track: Union[str, int, None] = None) -> list[dict]:
        """List SampleTracks and their SampleClips (file paths, timing, gain, mixer channel)."""
        payload: dict = {}
        if track is not None:
            payload["track"] = track
        return self.call("list_sample_tracks", payload).get("sample_tracks", [])

    def add_sample_track(
        self,
        name: str = "Audio",
        *,
        reuse: bool = True,
        mixer_channel: Union[int, str, None] = None,
        color: str | None = None,
        volume: float | None = None,
        pan: float | None = None,
        muted: bool | None = None,
    ) -> dict:
        """Create or reuse a SampleTrack in the Song Editor."""
        payload: dict = {"name": name, "reuse": bool(reuse)}
        if mixer_channel is not None:
            payload["mixer_channel"] = mixer_channel
        if color is not None:
            payload["color"] = color
        if volume is not None:
            payload["volume"] = float(volume)
        if pan is not None:
            payload["pan"] = float(pan)
        if muted is not None:
            payload["muted"] = bool(muted)
        return self.call("add_sample_track", payload)

    def add_sample_clip(
        self,
        track: Union[str, int],
        file_path: str,
        *,
        bar: float | None = None,
        start_tick: int | None = None,
        bars: float | None = None,
        length_tick: int | None = None,
        name: str | None = None,
        muted: bool | None = None,
        gain_db: float | None = None,
        pitch_semitones: float | None = None,
        take_lane: int | None = None,
        color: str | None = None,
        create_track: bool = True,
    ) -> dict:
        """Place an audio file as a SampleClip on a SampleTrack (auto-creating the track if requested)."""
        payload: dict = {
            "track": track,
            "file_path": str(file_path),
            "create_track": bool(create_track),
        }
        if start_tick is not None:
            payload["start_tick"] = int(start_tick)
        elif bar is not None:
            payload["bar"] = float(bar)
        if length_tick is not None:
            payload["length_tick"] = int(length_tick)
        elif bars is not None:
            payload["bars"] = float(bars)
        if name is not None:
            payload["name"] = name
        if muted is not None:
            payload["muted"] = bool(muted)
        if gain_db is not None:
            payload["gain_db"] = float(gain_db)
        if pitch_semitones is not None:
            payload["pitch_semitones"] = float(pitch_semitones)
        if take_lane is not None:
            payload["take_lane"] = int(take_lane)
        if color is not None:
            payload["color"] = color
        return self.call("add_sample_clip", payload)

    def clips(
        self,
        *,
        track: str | None = None,
        clip_type: str = "all",
        scope: str = "song",
    ) -> list[dict]:
        """List timeline clips across Song or PatternStore tracks."""
        payload: dict = {"type": clip_type, "scope": scope}
        if track is not None:
            payload["track"] = track
        return self.call("list_clips", payload).get("clips", [])

    def get_notes(
        self,
        track: Union[str, int],
        *,
        pattern: int | None = None,
        clip_index: int | None = None,
        bar: float | None = None,
    ) -> dict:
        """Read all MIDI notes from a MidiClip on an InstrumentTrack."""
        payload: dict = {"track": track}
        if pattern is not None:
            payload["pattern"] = int(pattern)
        if clip_index is not None:
            payload["clip_index"] = int(clip_index)
        if bar is not None:
            payload["bar"] = float(bar)
        return self.call("get_notes", payload)

    def automation(
        self,
        *,
        track: str | None = None,
        include_nodes: bool = True,
    ) -> list[dict]:
        """List AutomationTracks, target parameters, and automation curve nodes."""
        payload: dict = {"include_nodes": bool(include_nodes)}
        if track is not None:
            payload["track"] = track
        return self.call("list_automation", payload).get("automation_tracks", [])

    def selection(self) -> dict:
        """Return currently selected Song Editor clips (empty list in headless mode)."""
        return self.call("get_selection")

    def telemetry(self, *, active_only: bool = False) -> dict:
        """Read live RT telemetry: musical clock/phase, active MIDI notes & detected chords per track, and mixer channel peaks."""
        return self.call("get_telemetry", {"active_only": bool(active_only)})

    def midi_outputs(self) -> dict:
        """List available writable MIDI output ports (useful for hardware pad LED feedback scripts)."""
        return self.call("list_midi_outputs", {})

    def send_midi_out(
        self,
        *,
        port: str | None = None,
        events: list[dict] | None = None,
        type: str | None = None,
        channel: int = 1,
        note: int | None = None,
        velocity: int | None = None,
        color: int | None = None,
        cc: int | None = None,
        value: int | None = None,
        program: int | None = None,
    ) -> dict:
        """Send one or a batch of MIDI events to a hardware MIDI output port (e.g. pad LEDs, transport lights)."""
        payload: dict = {}
        if port is not None:
            payload["port"] = port
        if events is not None:
            payload["events"] = list(events)
        else:
            payload["channel"] = int(channel)
            if type is not None:
                payload["type"] = type
            if note is not None:
                payload["note"] = int(note)
            if velocity is not None:
                payload["velocity"] = int(velocity)
            if color is not None:
                payload["color"] = int(color)
            if cc is not None:
                payload["cc"] = int(cc)
            if value is not None:
                payload["value"] = int(value)
            if program is not None:
                payload["program"] = int(program)
        return self.call("send_midi_out", payload)

    def set_pad_led(self, pad_note: int, color: int, *, port: str | None = None, channel: int = 1) -> dict:
        """Convenience helper for lighting a single hardware pad LED via NoteOn velocity/color index."""
        return self.send_midi_out(port=port, type="note_on", channel=channel, note=pad_note, color=color)

    def poll_midi_in(self, since_seq: int = 0, *, max_events: int = 64) -> dict:
        """Poll recent incoming external MIDI events (NoteOn/Off, CC, PitchBend, ProgramChange) for Project Scripts & controllers."""
        return self.call("poll_midi_in", {"since_seq": int(since_seq), "max_events": int(max_events)})

    @property
    def loopdeck(self) -> "LoopDeckHandle":
        """Live Phase-Ring Loop Deck controller (Audio & MIDI loops, peelable layers, Retro Commit, Print to Song)."""
        return LoopDeckHandle(self)


class LoopDeckHandle:
    """Fluent helper for controlling OpenLoops' opt-in live Loop Deck over RPC."""

    def __init__(self, studio: Studio):
        self._studio = studio

    def status(self) -> dict:
        return self._studio.call("loopdeck_status", {})

    def add(
        self,
        kind: str = "audio",
        name: str = "",
        bars: float | None = 4.0,
        length_beats: float | None = None,
        mixer_channel: int = 0,
        track: str | None = None,
    ) -> dict:
        params: dict = {"kind": kind, "mixer_channel": int(mixer_channel)}
        if name:
            params["name"] = name
        if length_beats is not None:
            params["length_beats"] = float(length_beats)
        elif bars is not None:
            params["bars"] = float(bars)
        if track is not None:
            params["track"] = track
        return self._studio.call("loopdeck_add", params)

    def remove(self, loop: int | str) -> dict:
        return self._studio.call("loopdeck_remove", {"loop": loop})

    def clear(self) -> dict:
        return self._studio.call("loopdeck_remove", {"all": True})

    def trigger(self, loop: int | str) -> dict:
        return self._studio.call("loopdeck_action", {"loop": loop, "action": "primary"})

    def mute(self, loop: int | str) -> dict:
        return self._studio.call("loopdeck_action", {"loop": loop, "action": "mute"})

    def stop(self, loop: int | str) -> dict:
        return self._studio.call("loopdeck_action", {"loop": loop, "action": "stop"})

    def undo_layer(self, loop: int | str) -> dict:
        return self._studio.call("loopdeck_action", {"loop": loop, "action": "undo_layer"})

    def configure(self, loop: int | str, **kwargs) -> dict:
        return self._studio.call("loopdeck_action", dict({"loop": loop, "action": "config"}, **kwargs))

    def set_quantize(self, quantize: str = "bar") -> dict:
        return self._studio.call("loopdeck_action", {"action": "set_quantize", "quantize": quantize})

    def set_clock(self, clock: str = "locked") -> dict:
        return self._studio.call("loopdeck_action", {"action": "set_clock", "clock": clock})

    def commit_retro(self, loop: int | str, bars: float = 4.0) -> dict:
        return self._studio.call("loopdeck_commit_retro", {"loop": loop, "bars": float(bars)})

    def set_layer(self, loop: int | str, layer_id: int, **kwargs) -> dict:
        return self._studio.call("loopdeck_set_layer", dict({"loop": loop, "layer_id": int(layer_id)}, **kwargs))

    def export_song(self, loop: int | str, start_bar: int = 0, take_lanes: bool = False, repeats: int = 1) -> dict:
        return self._studio.call("loopdeck_export_song", {
            "loop": loop,
            "start_bar": int(start_bar),
            "take_lanes": bool(take_lanes),
            "repeats": int(repeats),
        })

    def capture_state(self, name: str = "") -> dict:
        return self._studio.call("loopdeck_state", {"action": "capture", "name": name})

    def recall_state(self, state: int | str) -> dict:
        return self._studio.call("loopdeck_state", {"action": "recall", "state": state})

    def remove_state(self, state: int | str) -> dict:
        return self._studio.call("loopdeck_state", {"action": "remove", "state": state})

    def stamp_state(self, state: int | str, start_bar: int = 0, bars: int = 4) -> dict:
        return self._studio.call("loopdeck_state", {
            "action": "stamp_song",
            "state": state,
            "start_bar": int(start_bar),
            "bars": int(bars),
        })

    def set_momentary(self, modifier: str, active: bool = True) -> dict:
        return self._studio.call("loopdeck_momentary", {"modifier": modifier, "active": bool(active)})

    def bind_midi(
        self,
        target: str = "pedal",
        number: int = 64,
        is_note: bool = False,
        channel: int = -1,
        loop: int | str | None = None,
        target_id: int = 0,
    ) -> dict:
        params: dict = {
            "action": "add",
            "target": target,
            "number": int(number),
            "is_note": bool(is_note),
            "channel": int(channel),
        }
        if loop is not None:
            params["loop"] = loop
        if target_id:
            params["target_id"] = int(target_id)
        return self._studio.call("loopdeck_bind_midi", params)



