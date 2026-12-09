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
    "lydian": [0, 2, 4, 6, 7, 9, 11],
    "mixolydian": [0, 2, 4, 5, 7, 9, 10],
    "pentatonic_minor": [0, 3, 5, 7, 10],
    "pentatonic_major": [0, 2, 4, 7, 9],
    "harmonic_minor": [0, 2, 3, 5, 7, 8, 11],
    "blues": [0, 3, 5, 6, 7, 10],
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


class TrackProxy:
    """Ergonomic handle to an OpenLoops InstrumentTrack (native or CLAP)."""

    def __init__(self, studio: "Studio", name: str):
        self._studio = studio
        self.name = name

    def loop(
        self,
        notes: Union[int, str, Sequence[Union[int, str, Sequence[Union[int, str]]]]],
        steps: Union[str, Sequence[int]] = "x...x...x...x...",
        *,
        bar: int = 0,
        bars: int = 1,
        gate: float = 0.85,
        volume: int = 100,
    ) -> dict:
        """
        Write a rhythmic/melodic loop into a Piano Roll MidiClip.

        Examples:
            kick.loop("C3", steps="x...x...x...x...")
            bass.loop(scale("F2", "minor")[:4], steps=euclid(7, 16))
            pad.loop([chord("F3", "min7"), chord("Ab3", "maj7")], steps="x.......x.......")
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

        return self._studio.call("set_pattern", {
            "track": self.name,
            "bar": bar,
            "bars": bars,
            "notes": note_objs,
        })

    def params(self) -> list[dict]:
        """List all automatable parameters on this track (native or CLAP)."""
        return self._studio.call("list_params", {"track": self.name})["params"]

    def set(self, *, normalized: bool = True, **kwargs: float) -> list[dict]:
        """
        Fuzzy-set parameters by name (normalized 0.0..1.0 by default for fast live coding).

        Example:
            bass.set(cutoff=0.4, res=0.75)
            synth.set(gain=0.3, normalized=False)
        """
        results = []
        for pname, val in kwargs.items():
            res = self._studio.call("set_param", {
                "track": self.name,
                "param": pname.replace("_", " "),
                "value": float(val),
                "normalized": normalized,
            })
            results.append(res)
        return results

    def mix(
        self,
        *,
        volume: float | None = None,
        pan: float | None = None,
        muted: bool | None = None,
        mixer_channel: int | None = None,
    ) -> dict:
        payload: dict = {"track": self.name}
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


class Studio:
    """Connection to a running OpenLoops Studio instance via local JSON-RPC."""

    def __init__(self, socket_name: str | None = None, timeout: float = 5.0):
        name = socket_name or os.environ.get("OPENLOOPS_RPC_SOCKET", "openloops-rpc")
        self._path = _resolve_socket_path(name)
        self._sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self._sock.settimeout(timeout)
        self._sock.connect(self._path)
        self._rfile = self._sock.makefile("r", encoding="utf-8")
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
        volume: float | None = None,
        pan: float | None = None,
        stereo_separation: float | None = None,
        invert_phase: bool | None = None,
        swap_stereo: bool | None = None,
        muted: bool | None = None,
    ) -> dict:
        """Configure mixer channel volume, pan (-100..+100), stereo separation (-100..+100), polarity, L/R swap, and mute."""
        payload: dict = {"channel": int(channel)}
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
        return self.call("set_mixer_channel", payload)

    def send(self, from_ch: int, to_ch: int, amount: float = 1.0, *, sidechain: bool = False) -> dict:
        """Create or update a mixer send (set sidechain=True for Aux 3/4 sidechain routing)."""
        return self.call("add_send", {
            "from": int(from_ch),
            "to": int(to_ch),
            "amount": float(amount),
            "sidechain": bool(sidechain),
        })

    def sidechain(self, from_ch: int, to_ch: int, amount: float = 1.0) -> dict:
        """Route from_ch into to_ch's Aux 3/4 sidechain input with automatic PDC alignment."""
        return self.send(from_ch, to_ch, amount=amount, sidechain=True)

    def remove_send(self, from_ch: int, to_ch: int) -> dict:
        """Remove a mixer send between from_ch and to_ch."""
        return self.call("remove_send", {"from": int(from_ch), "to": int(to_ch)})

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

