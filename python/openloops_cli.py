#!/usr/bin/env python3
"""
openloops-cli - Command-line controller for a running OpenLoops Studio instance.

Speaks directly to OpenLoops Studio's local JSON-RPC server (openloops-rpc) with
zero external dependencies. Designed for both interactive terminal workflows and
external scripting / AI tooling (pass --json for machine-readable output).

Examples:
  openloops-cli status
  openloops-cli bpm 128
  openloops-cli plugins
  openloops-cli track add Bass sine_synth
  openloops-cli pattern Bass --notes F2,Ab2,Bb2,C3 --euclid 7,16
  openloops-cli groove apply Drums hiphop --complexity 0.7 --intensity 0.8 --swing 0.25
  openloops-cli set Bass gain=0.4
  openloops-cli mixer sidechain 1 2
  openloops-cli pdc --json
"""

from __future__ import annotations

import argparse
import json
import os
import sys
from typing import Any

# Ensure sibling openloops.py is importable regardless of cwd or symlink invocation
_SCRIPT_DIR = os.path.dirname(os.path.realpath(__file__))
if _SCRIPT_DIR not in sys.path:
    sys.path.insert(0, _SCRIPT_DIR)

from openloops import RpcError, Studio, TrackProxy, chord, euclid, note, scale  # noqa: E402


def _emit(data: Any, *, as_json: bool, human_fn) -> None:
    if as_json:
        print(json.dumps(data, indent=2))
    else:
        human_fn(data)


def _parse_notes_arg(raw: str) -> list:
    """
    Parse a compact note/chord/scale expression:
      - Comma-separated notes: "F2,Ab2,Bb2,C3"
      - Chord token: "chord:F3:min7"
      - Scale token: "scale:F2:minor"
      - Inline chord brackets: "[F3+Ab3+C4],[Ab3+C4+Eb4]"
    """
    raw = raw.strip()
    if raw.startswith("scale:"):
        parts = raw.split(":")
        root = parts[1]
        kind = parts[2] if len(parts) > 2 else "minor"
        octaves = int(parts[3]) if len(parts) > 3 else 1
        return scale(root, kind, octaves=octaves)

    result = []
    for tok in raw.split(","):
        tok = tok.strip()
        if not tok:
            continue
        if tok.startswith("chord:"):
            parts = tok.split(":")
            root = parts[1]
            qual = parts[2] if len(parts) > 2 else "min7"
            result.append(chord(root, qual))
        elif tok.startswith("[") and tok.endswith("]"):
            inner = tok[1:-1]
            result.append([note(n.strip()) for n in inner.split("+") if n.strip()])
        elif "+" in tok:
            result.append([note(n.strip()) for n in tok.split("+") if n.strip()])
        else:
            result.append(note(tok))
    return result


def _parse_kv(pairs: list[str]) -> dict[str, float]:
    out: dict[str, float] = {}
    for item in pairs:
        if "=" not in item:
            raise ValueError(f"Expected key=value pair, got: {item!r}")
        k, v = item.split("=", 1)
        k = k.strip()
        if not k:
            raise ValueError(f"Empty parameter name in: {item!r}")
        out[k] = float(v.strip())
    return out


def _parse_mixed_kv(pairs: list[str]) -> dict[str, Any]:
    out: dict[str, Any] = {}
    for item in pairs:
        if "=" not in item:
            raise ValueError(f"Expected key=value pair, got: {item!r}")
        k, v = item.split("=", 1)
        k = k.strip()
        val = v.strip()
        if not k:
            raise ValueError(f"Empty parameter name in: {item!r}")
        low = val.lower()
        if low in ("true", "yes", "on"):
            out[k] = True
        elif low in ("false", "no", "off"):
            out[k] = False
        else:
            try:
                out[k] = int(val)
            except ValueError:
                try:
                    out[k] = float(val)
                except ValueError:
                    out[k] = val
    return out


def build_parser() -> argparse.ArgumentParser:
    p = argparse.ArgumentParser(
        prog="openloops-cli",
        description="Control a running OpenLoops Studio DAW session via local JSON-RPC.",
    )
    p.add_argument(
        "--socket",
        default=None,
        help="RPC socket name or absolute path (default: $OPENLOOPS_RPC_SOCKET or 'openloops-rpc')",
    )
    p.add_argument(
        "--timeout",
        type=float,
        default=5.0,
        help="RPC timeout in seconds (default: 5.0)",
    )
    p.add_argument(
        "--json",
        action="store_true",
        dest="as_json",
        help="Emit machine-readable JSON output",
    )

    sub = p.add_subparsers(dest="cmd", required=True)

    # ping
    sub.add_parser("ping", help="Check connectivity to OpenLoops Studio")

    # status
    sub.add_parser("status", help="Show BPM, transport state, tracks, and total PDC latency")

    # bpm
    p_bpm = sub.add_parser("bpm", help="Get or set project tempo (BPM)")
    p_bpm.add_argument("value", nargs="?", type=int, help="New BPM (omit to print current BPM)")

    # play / stop
    sub.add_parser("play", help="Start playback")
    sub.add_parser("stop", help="Stop playback")

    # plugins
    sub.add_parser("plugins", help="List built-in instruments and discovered CLAP plugins")

    # track
    p_track = sub.add_parser("track", help="Create tracks, adjust mix, or freeze/unfreeze")
    track_sub = p_track.add_subparsers(dest="track_cmd", required=True)

    p_tadd = track_sub.add_parser("add", help="Add or reuse an instrument track (native or CLAP)")
    p_tadd.add_argument("name", help="Track name")
    p_tadd.add_argument("instrument", nargs="?", default="tripleoscillator", help="Instrument or CLAP ID/name")
    p_tadd.add_argument("--no-reuse", action="store_true", help="Always create a new track even if name exists")

    p_tmix = track_sub.add_parser("mix", help="Set track volume, pan, mute, or mixer channel")
    p_tmix.add_argument("track", help="Track name")
    p_tmix.add_argument("--volume", type=float, default=None, help="Track volume (0..200)")
    p_tmix.add_argument("--pan", type=float, default=None, help="Track pan (-100..+100)")
    mute_grp = p_tmix.add_mutually_exclusive_group()
    mute_grp.add_argument("--mute", action="store_true", help="Mute track")
    mute_grp.add_argument("--unmute", action="store_true", help="Unmute track")
    p_tmix.add_argument("--channel", type=int, default=None, help="Destination mixer channel index")

    p_tfrz = track_sub.add_parser("freeze", help="Non-destructively bounce an instrument track to a frozen audio clip")
    p_tfrz.add_argument("track", help="Track name")
    p_tfrz.add_argument("--tail", type=float, default=0.5, help="Extra reverb/release tail in seconds (default 0.5)")
    p_tfrz.add_argument("--bars", type=int, default=0, help="Explicit render length in bars (0 = auto from clips)")
    p_tfrz.add_argument("--pre-mixer", action="store_true", help="Render pre-mixer and keep mixer channel FX live")
    p_tfrz.add_argument("--output-dir", default="", help="Optional directory for frozen WAV output")

    p_tufrz = track_sub.add_parser("unfreeze", help="Remove frozen audio track and unmute original instrument track")
    p_tufrz.add_argument("track", help="Track name")
    p_tufrz.add_argument("--remove-file", action="store_true", help="Also delete the frozen WAV file from disk")

    # pattern
    p_pat = sub.add_parser("pattern", help="Write a rhythmic/melodic loop into a track MidiClip")
    p_pat.add_argument("track", help="Track name")
    p_pat.add_argument("--notes", required=True, help="Notes/chords/scale (e.g. 'F2,Ab2,Bb2,C3' or 'scale:F2:minor')")
    step_grp = p_pat.add_mutually_exclusive_group()
    step_grp.add_argument("--steps", default=None, help="Step string (e.g. 'x...x...x...x...')")
    step_grp.add_argument("--euclid", default=None, help="Euclidean rhythm pulses,steps[,rot] (e.g. '5,16')")
    p_pat.add_argument("--bar", type=int, default=0, help="Start bar (0-indexed)")
    p_pat.add_argument("--bars", type=int, default=1, help="Loop length in bars")
    p_pat.add_argument("--gate", type=float, default=0.85, help="Note gate ratio (0.1..1.0)")
    p_pat.add_argument("--volume", type=int, default=100, help="Base note velocity (0..200)")
    p_pat.add_argument("--pattern", type=int, default=None, help="Target Pattern Editor pattern index (0-indexed)")

    # steps (Pattern Editor polymeter / polyrhythm / ASCII / Euclidean / Swing)
    p_steps = sub.add_parser("steps", help="Configure Pattern Editor step tracks (ASCII, polymeter, polyrhythm, Euclidean, swing)")
    p_steps.add_argument("track", nargs="?", default=None, help="Pattern track name or index (omit to list tracks or set global swing)")
    p_steps.add_argument("--pattern", type=int, default=None, help="Pattern index (default: current pattern)")
    p_steps.add_argument("--ascii", default=None, help="ASCII pattern (X=accent, x=hit, o=ghost, .=rest; e.g. 'X... x... o... x...')")
    p_steps.add_argument("--count", type=int, default=None, help="Polymetric step count (1..128)")
    p_steps.add_argument("--div", default=None, help="Polyrhythmic step division: 1/8, 1/8T, 1/16, 1/16T, 1/32, 5:4, 7:4")
    p_steps.add_argument("--euclid", default=None, help="Euclidean rhythm hits,steps[,rot] (e.g. '5,16' or '3,8,1')")
    p_steps.add_argument("--fill-every", type=int, default=None, help="Fill every N steps")
    p_steps.add_argument("--rotate", type=int, default=None, help="Rotate steps left (<0) or right (>0)")
    p_steps.add_argument("--humanize", action="store_true", help="Humanize velocity and micro-timing")
    p_steps.add_argument("--swing", type=float, default=None, help="Global Pattern Editor swing (0..100%%)")
    p_steps.add_argument("--clear", action="store_true", help="Clear all steps on the track")

    # groove
    p_grv = sub.add_parser("groove", help="GarageBand-style rhythm & groove generator")
    grv_sub = p_grv.add_subparsers(dest="groove_cmd", required=True)
    grv_sub.add_parser("styles", help="List available rhythm styles")

    p_gapply = grv_sub.add_parser("apply", help="Generate a groove into a track's MidiClip")
    p_gapply.add_argument("track", help="Track name")
    p_gapply.add_argument("style", help="Style id: house, hiphop, trap, rock, breakbeat")
    p_gapply.add_argument("--complexity", type=float, default=0.5, help="0.0 (Simple) .. 1.0 (Complex)")
    p_gapply.add_argument("--intensity", type=float, default=0.7, help="0.0 (Soft) .. 1.0 (Loud)")
    p_gapply.add_argument("--swing", type=float, default=None, help="Swing amount (0.0..0.6)")
    p_gapply.add_argument("--humanize", type=float, default=0.1, help="Humanize amount (0.0..1.0)")
    p_gapply.add_argument("--fill", type=float, default=0.5, help="Bar-end fill amount (0.0..1.0)")
    p_gapply.add_argument("--bars", type=int, default=2, help="Number of bars (1..8)")
    p_gapply.add_argument("--bar", type=int, default=0, help="Start bar (0-indexed)")
    p_gapply.add_argument("--seed", type=int, default=1, help="Variation seed")
    p_gapply.add_argument("--no-kick", action="store_true")
    p_gapply.add_argument("--no-snare", action="store_true")
    p_gapply.add_argument("--no-hats", action="store_true")
    p_gapply.add_argument("--no-perc", action="store_true")

    # params / set
    p_params = sub.add_parser("params", help="List automatable parameters on a track (native or CLAP)")
    p_params.add_argument("track", help="Track name")
    p_params.add_argument("--filter", default="", help="Filter parameter names by substring")
    p_params.add_argument("--pattern", type=int, default=None, help="Target Pattern Editor track")

    p_set = sub.add_parser("set", help="Fuzzy-set track/plugin parameters (normalized 0..1 by default)")
    p_set.add_argument("track", help="Track name")
    p_set.add_argument("assignments", nargs="+", help="key=value pairs (e.g. gain=0.4 cutoff=0.6)")
    p_set.add_argument("--raw", action="store_true", help="Send raw plugin units instead of normalized 0..1")
    p_set.add_argument("--pattern", type=int, default=None, help="Target Pattern Editor track")

    # fx (Mixer Channel & Track FX Chains)
    p_fx = sub.add_parser("fx", help="Manage FX chains on mixer channels or instrument tracks")
    fx_sub = p_fx.add_subparsers(dest="fx_cmd", required=True)

    def _add_fx_target_args(sp: argparse.ArgumentParser) -> None:
        tgt = sp.add_mutually_exclusive_group(required=True)
        tgt.add_argument("--channel", default=None, help="Mixer channel index or name (0=Master)")
        tgt.add_argument("--track", default=None, help="Instrument track name")
        sp.add_argument("--pattern", type=int, default=None, help="Target Pattern Editor track")

    p_fx_list = fx_sub.add_parser("list", help="List effects and parameters on a channel or track")
    _add_fx_target_args(p_fx_list)
    p_fx_list.add_argument("--no-params", action="store_true", help="Omit parameter lists")

    p_fx_add = fx_sub.add_parser("add", help="Add (or reuse) a built-in or CLAP effect")
    _add_fx_target_args(p_fx_add)
    p_fx_add.add_argument("effect", help="Built-in effect name (e.g. compressor, reverbsc, limiter) or CLAP ID/name")
    p_fx_add.add_argument("--no-reuse", action="store_true", help="Always append a new effect slot")

    p_fx_set = fx_sub.add_parser("set", help="Set parameters or enabled state on an effect slot")
    _add_fx_target_args(p_fx_set)
    p_fx_set.add_argument("effect", help="Effect slot index or name")
    p_fx_set.add_argument("assignments", nargs="*", help="key=value pairs (native plugin units by default)")
    p_fx_set.add_argument("--normalized", action="store_true", help="Interpret values as normalized 0..1")
    p_fx_set.add_argument("--enable", dest="enabled", action="store_true", default=None)
    p_fx_set.add_argument("--disable", dest="enabled", action="store_false")

    p_fx_rm = fx_sub.add_parser("rm", help="Remove an effect slot from a chain")
    _add_fx_target_args(p_fx_rm)
    p_fx_rm.add_argument("effect", help="Effect slot index or name")

    # auto (Automation Clips)
    p_auto = sub.add_parser("auto", help="Create or update an AutomationClip for a track, effect, or mixer parameter")
    p_auto.add_argument("--track", default=None, help="Target instrument track name")
    p_auto.add_argument("--channel", default=None, help="Target mixer channel index or name")
    p_auto.add_argument("--effect", default=None, help="Optional effect slot index or name on the target")
    p_auto.add_argument("--pattern", type=int, default=None, help="Target Pattern Editor track")
    p_auto.add_argument("--param", required=True, help="Target parameter name or index")
    p_auto.add_argument("--points", required=True, help="Comma-separated bar:value pairs (e.g. '0:0.15,4:0.95')")
    p_auto.add_argument("--bar", type=int, default=0, help="Clip start bar (0-indexed)")
    p_auto.add_argument("--bars", type=int, default=None, help="Clip length in bars (auto from points if omitted)")
    p_auto.add_argument("--normalized", action="store_true", help="Interpret point values as normalized 0..1")
    p_auto.add_argument("--curve", choices=["linear", "discrete", "cubic"], default="linear")
    p_auto.add_argument("--track-name", default=None, help="Optional AutomationTrack name")
    p_auto.add_argument("--no-clear", action="store_true", help="Append points without clearing existing nodes")

    # save (Project Save)
    p_save = sub.add_parser("save", help="Save the current project to an OpenLoops project file (.olp)")
    p_save.add_argument("path", help="Destination file path (.olp appended if omitted)")
    p_save.add_argument("--with-resources", action="store_true", help="Bundle external resources if supported")

    # mixer
    p_mix = sub.add_parser("mixer", help="Inspect or configure mixer channels, sends, and sidechains")
    mix_sub = p_mix.add_subparsers(dest="mixer_cmd", required=True)
    mix_sub.add_parser("list", help="List all mixer channels, sends, sidechains, and latencies")

    p_madd = mix_sub.add_parser("add", help="Create a new mixer channel")
    p_madd.add_argument("name", nargs="?", default=None, help="Optional channel name")

    p_msend = mix_sub.add_parser("send", help="Create or update a mixer send")
    p_msend.add_argument("from_ch", type=int, help="Source channel index")
    p_msend.add_argument("to_ch", type=int, help="Destination channel index")
    p_msend.add_argument("--amount", type=float, default=1.0, help="Send amount (0.0..1.0)")
    p_msend.add_argument("--sidechain", action="store_true", help="Route as sidechain-only (Aux 3/4)")
    p_msend.add_argument("--pre-fader", action="store_true", help="Tap signal pre-fader (ignores channel fader & mute, e.g. PFL Cue)")
    p_msend.add_argument("--tap", choices=["post_fader", "pre_fader", "pre_fx"], default=None, help="Explicit signal tap point")
    p_msend.add_argument("--muted", action="store_true", default=None, help="Mute this individual send (preserves level)")
    p_msend.add_argument("--unmuted", dest="muted", action="store_false", help="Unmute this individual send")
    p_msend.add_argument("--pan", type=float, default=None, help="Independent send pan (-100 L .. 0 C .. +100 R)")
    p_msend.add_argument("--mono", action="store_true", default=None, help="Mono-sum L+R on this send")
    p_msend.add_argument("--stereo", dest="mono", action="store_false", help="Stereo signal on this send")

    p_msc = mix_sub.add_parser("sidechain", help="Route a channel into another channel's Aux 3/4 sidechain")
    p_msc.add_argument("from_ch", type=int, help="Trigger/source channel index")
    p_msc.add_argument("to_ch", type=int, help="Target channel index")
    p_msc.add_argument("--amount", type=float, default=1.0, help="Sidechain send amount (0.0..1.0)")

    p_munsend = mix_sub.add_parser("unsend", help="Remove a mixer send")
    p_munsend.add_argument("from_ch", type=int)
    p_munsend.add_argument("to_ch", type=int)

    p_mset = mix_sub.add_parser("set", help="Set mixer channel properties, external output pair, or JACK port export")
    p_mset.add_argument("channel", type=int, help="Mixer channel index (0=Master)")
    p_mset.add_argument("--name", default=None, help="Rename bus/channel")
    p_mset.add_argument("--color", default=None, help="Bus color hex (e.g. #4f8cff)")
    p_mset.add_argument("--volume", type=float, default=None, help="Channel fader gain (0.0..2.0)")
    p_mset.add_argument("--pan", type=float, default=None, help="Pan (-100 L .. 0 C .. +100 R)")
    p_mset.add_argument("--sep", type=float, default=None, help="Stereo separation (-100 mono .. 0 normal .. +100 wide)")
    p_mset.add_argument("--invert-phase", action="store_true", default=None, help="Invert channel polarity")
    p_mset.add_argument("--no-invert-phase", dest="invert_phase", action="store_false", help="Restore normal polarity")
    p_mset.add_argument("--swap-lr", action="store_true", default=None, help="Swap Left and Right channels")
    p_mset.add_argument("--no-swap-lr", dest="swap_lr", action="store_false", help="Restore normal L/R channels")
    p_mset.add_argument("--mute", action="store_true", default=None, help="Mute channel")
    p_mset.add_argument("--unmute", dest="mute", action="store_false", help="Unmute channel")
    p_mset.add_argument("--ext-out-pair", type=int, default=None, help="External hardware output pair (-1=internal, 0=Out 1-2, 1=Out 3-4...)")
    p_mset.add_argument("--jack-port", action="store_true", default=None, help="Export named stereo JACK/PipeWire output port pair")
    p_mset.add_argument("--no-jack-port", dest="jack_port", action="store_false", help="Disable JACK output port export")

    mix_sub.add_parser("io", help="List audio device output pairs and registered JACK bus ports")
    p_mpreset = mix_sub.add_parser("preset", help="Apply a 1-click bus routing preset")
    p_mpreset.add_argument("preset", choices=["studio_stereo", "dj_main_cue", "live_click_iem", "stems_bus"], help="Routing preset name")

    # pdc
    sub.add_parser("pdc", help="Show full-graph Plugin Delay Compensation latencies")

    # record
    p_rec = sub.add_parser("record", help="Live audio recording and track arming controls")
    rec_sub = p_rec.add_subparsers(dest="rec_cmd", required=True)
    rec_sub.add_parser("status", help="Show live audio input & recording status")
    p_rarm = rec_sub.add_parser("arm", help="Arm or disarm a SampleTrack for audio recording")
    p_rarm.add_argument("track", help="SampleTrack name (created if missing)")
    p_rarm.add_argument("--disarm", action="store_true", help="Disarm instead of arming")
    p_rarm.add_argument("--monitor", action="store_true", help="Enable live input monitoring")
    p_rstart = rec_sub.add_parser("start", help="Start live WAV recording onto armed SampleTrack")
    p_rstart.add_argument("--track", default="", help="Optional SampleTrack name")
    p_rstart.add_argument("--gain", type=float, default=None, help="Input gain in dB (-24..+24)")
    p_rstart.add_argument("--mode", type=int, default=None, help="Input mode: 0=Stereo, 1=MonoL, 2=MonoR, 3=MonoSum")
    p_rstart.add_argument("--count-in", type=int, default=None, help="Count-in pre-roll bars (0..4)")
    p_rstart.add_argument("--auto-thresh", type=float, default=None, help="On-Input auto-trigger threshold in dBFS (e.g. -36)")
    p_rstart.add_argument("--latency-offset", type=float, default=None, help="Manual round-trip latency calibration offset (ms)")
    p_rstart.add_argument("--no-latency-comp", action="store_true", help="Disable automatic round-trip latency compensation")
    p_rstart.add_argument("--output-dir", default="", help="Optional WAV directory")
    p_rstop = rec_sub.add_parser("stop", help="Stop recording and insert WAV clip on track")
    p_rstop.add_argument("--no-clip", action="store_true", help="Do not create a SampleClip on the track")
    p_rsplit = rec_sub.add_parser("split-take", help="Finish current take WAV into a Take Lane and immediately begin next take")
    p_rsplit.add_argument("--mute-previous", action="store_true", help="Mute previous take clip")
    p_rsplit.add_argument("--no-take-lanes", action="store_true", help="Keep takes on Lane 0 instead of Take Lanes")
    p_rdump = rec_sub.add_parser("dump-retro", help="Retrospective Capture: dump last N seconds of unrecorded audio input to a WAV clip")
    p_rdump.add_argument("--track", default="", help="Target SampleTrack name")
    p_rdump.add_argument("--seconds", type=float, default=20.0, help="Seconds of rolling input buffer to dump (default 20)")
    p_rdump.add_argument("--output-dir", default="", help="Optional WAV directory")

    # comp (Take Lanes & Swipe Comping)
    p_comp = sub.add_parser("comp", help="Take Lanes, Swipe Comping, and Automatic Crossfades on SampleTracks")
    comp_sub = p_comp.add_subparsers(dest="comp_cmd", required=True)
    p_clanes = comp_sub.add_parser("lanes", help="Inspect or configure Take Lanes and Auto-Crossfade on a SampleTrack")
    p_clanes.add_argument("track", help="SampleTrack name")
    p_clanes.add_argument("--expand", action="store_true", default=None, help="Expand Take Lanes")
    p_clanes.add_argument("--collapse", dest="expand", action="store_false", help="Collapse Take Lanes")
    p_clanes.add_argument("--solo", type=int, default=None, help="Solo specific Take Lane (-1 to clear)")
    p_clanes.add_argument("--auto-xf", action="store_true", default=None, help="Enable automatic crossfades")
    p_clanes.add_argument("--no-auto-xf", dest="auto_xf", action="store_false", help="Disable automatic crossfades")
    p_cswipe = comp_sub.add_parser("swipe", help="Swipe-comp a bar range from a Take Lane onto Lane 0 (with auto-crossfades)")
    p_cswipe.add_argument("track", help="SampleTrack name")
    p_cswipe.add_argument("take_lane", type=int, help="Source Take Lane index (1..N)")
    p_cswipe.add_argument("start_bar", type=float, help="Start bar (0-indexed)")
    p_cswipe.add_argument("end_bar", type=float, help="End bar")

    # clip (audio clip tools)
    p_clip = sub.add_parser("clip", help="Audio clip analysis and non-destructive/offline audio tools")
    clip_sub = p_clip.add_subparsers(dest="clip_cmd", required=True)
    for cname, chelp in [
        ("analyze", "Analyze peak, RMS, and detected pitch of a SampleClip"),
        ("normalize", "Normalize clip gain to target dBFS (default -0.1)"),
        ("trim", "Trim leading/trailing silence from a SampleClip"),
        ("remove-dc", "Remove DC offset from a SampleClip"),
    ]:
        pc = clip_sub.add_parser(cname, help=chelp)
        pc.add_argument("track", help="SampleTrack name")
        pc.add_argument("--clip", type=int, default=0, help="Clip index (default 0)")
        if cname == "normalize":
            pc.add_argument("--target-db", type=float, default=-0.1, help="Target peak in dBFS")
        if cname == "trim":
            pc.add_argument("--threshold-db", type=float, default=-60.0, help="Silence threshold in dBFS")
    p_cfitb = clip_sub.add_parser("fit-bars", help="Pitch-preserving WSOLA stretch to exact number of bars")
    p_cfitb.add_argument("track", help="SampleTrack name")
    p_cfitb.add_argument("bars", type=float, help="Target length in bars (e.g. 0.5, 1, 2, 4)")
    p_cfitb.add_argument("--bpm", type=float, default=None, help="Optional target BPM (defaults to project BPM)")
    p_cfitb.add_argument("--clip", type=int, default=0, help="Clip index (default 0)")

    p_cstr = clip_sub.add_parser("stretch", help="Pitch-preserving WSOLA time-stretch by ratio (2.0 = twice as long)")
    p_cstr.add_argument("track", help="SampleTrack name")
    p_cstr.add_argument("ratio", type=float, help="Time-stretch ratio (0.25..4.0)")
    p_cstr.add_argument("--clip", type=int, default=0, help="Clip index (default 0)")

    p_cfitt = clip_sub.add_parser("fit-tempo", help="Pitch-preserving WSOLA stretch to match project or target BPM")
    p_cfitt.add_argument("track", help="SampleTrack name")
    p_cfitt.add_argument("--source-bpm", type=float, default=None, help="Source BPM (auto-detected if omitted)")
    p_cfitt.add_argument("--target-bpm", type=float, default=None, help="Target BPM (defaults to project BPM)")
    p_cfitt.add_argument("--clip", type=int, default=0, help="Clip index (default 0)")

    p_cpitch = clip_sub.add_parser("pitch-shift", help="Duration-preserving WSOLA pitch shift in semitones")
    p_cpitch.add_argument("track", help="SampleTrack name")
    p_cpitch.add_argument("semitones", type=float, help="Semitone shift (-24..+24)")
    p_cpitch.add_argument("--clip", type=int, default=0, help="Clip index (default 0)")

    p_ctrans = clip_sub.add_parser("transients", help="Detect percussive/musical transient frame positions")
    p_ctrans.add_argument("track", help="SampleTrack name")
    p_ctrans.add_argument("--sensitivity", type=float, default=0.5, help="Detection sensitivity (0.0..1.0)")
    p_ctrans.add_argument("--min-gap-ms", type=float, default=60.0, help="Minimum gap between transients (ms)")
    p_ctrans.add_argument("--clip", type=int, default=0, help="Clip index (default 0)")

    p_cslice = clip_sub.add_parser("slice", help="Auto-slice a SampleClip on its track at detected transients")
    p_cslice.add_argument("track", help="SampleTrack name")
    p_cslice.add_argument("--sensitivity", type=float, default=0.5, help="Detection sensitivity (0.0..1.0)")
    p_cslice.add_argument("--min-gap-ms", type=float, default=60.0, help="Minimum gap between slices (ms)")
    p_cslice.add_argument("--clip", type=int, default=0, help="Clip index (default 0)")

    p_cprops = clip_sub.add_parser("props", help="Set non-destructive gain, pitch, fades, or declick mode on a SampleClip")
    p_cprops.add_argument("track", help="SampleTrack name")
    p_cprops.add_argument("--clip", type=int, default=0, help="Clip index (default 0)")
    p_cprops.add_argument("--gain-db", type=float, default=None)
    p_cprops.add_argument("--pitch", type=float, default=None, help="Pitch shift in semitones (-24..+24)")
    p_cprops.add_argument("--fade-in", type=float, default=None, help="Fade-in duration in ms")
    p_cprops.add_argument("--fade-out", type=float, default=None, help="Fade-out duration in ms")
    p_cprops.add_argument("--declick", type=int, default=None, help="0=None, 1=Transient, 2=Generic, 3=Smooth")

    # consolidate
    p_cons = sub.add_parser("consolidate", help="Consolidate Song range to a WAV audio clip on a new SampleTrack")
    p_cons.add_argument("--start-bar", type=int, default=0, help="Start bar (0-indexed)")
    p_cons.add_argument("--bars", type=int, default=0, help="Length in bars (0=auto)")
    p_cons.add_argument("--tail", type=float, default=0.5, help="Extra reverb/delay tail in seconds")
    p_cons.add_argument("--name", default="Consolidated", help="Output SampleTrack name")
    p_cons.add_argument("--mute-sources", action="store_true", help="Mute existing tracks after consolidating")
    p_cons.add_argument("--output-dir", default="", help="Optional WAV directory")

    # midifx (stackable FoxDot-inspired MIDI FX rack)
    p_mfx = sub.add_parser("midifx", help="Manage stackable MIDI FX rack (pattern, scale, chord, arp, humanize, echo, stutter, follow, bake)")
    mfx_sub = p_mfx.add_subparsers(dest="mfx_cmd", required=True)

    p_mfx_list = mfx_sub.add_parser("list", help="List MIDI FX devices on a track")
    p_mfx_list.add_argument("track", help="Instrument track name")

    p_mfx_add = mfx_sub.add_parser("add", help="Add a MIDI FX device (pattern, scale, chord, arp, humanize, echo, stutter, follow)")
    p_mfx_add.add_argument("track", help="Instrument track name")
    p_mfx_add.add_argument("type", help="Device type (pattern, scale, chord, arp, humanize, echo, stutter, follow)")
    p_mfx_add.add_argument("params", nargs="*", help="Inline key=value parameters (e.g. root=D scale=phrygian_dom when=bar every=4)")

    p_mfx_set = mfx_sub.add_parser("set", help="Modify parameters on a MIDI FX device")
    p_mfx_set.add_argument("track", help="Instrument track name")
    p_mfx_set.add_argument("index", type=int, help="0-based device index")
    p_mfx_set.add_argument("params", nargs="+", help="key=value parameters (e.g. enabled=false ratchet=2)")

    p_mfx_rm = mfx_sub.add_parser("remove", help="Remove a MIDI FX device by index")
    p_mfx_rm.add_argument("track", help="Instrument track name")
    p_mfx_rm.add_argument("index", type=int, help="0-based device index")

    p_mfx_mv = mfx_sub.add_parser("move", help="Reorder a MIDI FX device")
    p_mfx_mv.add_argument("track", help="Instrument track name")
    p_mfx_mv.add_argument("from_index", type=int, help="Source index")
    p_mfx_mv.add_argument("to_index", type=int, help="Target index")

    p_mfx_clr = mfx_sub.add_parser("clear", help="Remove all MIDI FX devices from a track")
    p_mfx_clr.add_argument("track", help="Instrument track name")

    p_mfx_bake = mfx_sub.add_parser("bake", help="Bake MIDI FX chain into editable Piano Roll clips")
    p_mfx_bake.add_argument("track", help="Instrument track name")
    p_mfx_bake.add_argument("--no-bypass", action="store_true", help="Keep MIDI FX enabled after baking")

    # mod (Bitwig-style inline ModulatorRack)
    p_mod = sub.add_parser("mod", help="Manage Bitwig-style inline modulators (lfo, macro, env_follower, step, random)")
    mod_sub = p_mod.add_subparsers(dest="mod_cmd", required=True)

    p_mod_list = mod_sub.add_parser("list", help="List modulators and routes on a track")
    p_mod_list.add_argument("track", help="Instrument track name")

    p_mod_add = mod_sub.add_parser("add", help="Add a modulator (lfo, macro, env_follower, step, random)")
    p_mod_add.add_argument("track", help="Instrument track name")
    p_mod_add.add_argument("type", help="Modulator type (lfo, macro, env_follower, step, random)")
    p_mod_add.add_argument("params", nargs="*", help="Inline key=value parameters (e.g. rate=1/8 waveform=sine value=0.6)")

    p_mod_set = mod_sub.add_parser("set", help="Modify parameters on a modulator")
    p_mod_set.add_argument("track", help="Instrument track name")
    p_mod_set.add_argument("index", type=int, help="0-based modulator index")
    p_mod_set.add_argument("params", nargs="+", help="key=value parameters (e.g. enabled=false rate=1/4 value=0.8)")

    p_mod_rm = mod_sub.add_parser("remove", help="Remove a modulator by index")
    p_mod_rm.add_argument("track", help="Instrument track name")
    p_mod_rm.add_argument("index", type=int, help="0-based modulator index")

    p_mod_map = mod_sub.add_parser("map", help="Route a modulator to a parameter with bipolar depth (-1..+1)")
    p_mod_map.add_argument("track", help="Source modulator track name")
    p_mod_map.add_argument("index", type=int, help="0-based modulator index")
    p_mod_map.add_argument("param", help="Target parameter name (fuzzy match) or index")
    p_mod_map.add_argument("depth", type=float, help="Bipolar modulation depth (-1.0 .. +1.0)")
    p_mod_map.add_argument("--target-track", default=None, help="Optional different target instrument track")

    p_mod_unmap = mod_sub.add_parser("unmap", help="Remove a modulation route")
    p_mod_unmap.add_argument("track", help="Source modulator track name")
    p_mod_unmap.add_argument("index", type=int, help="0-based modulator index")
    p_mod_unmap.add_argument("param", help="Target parameter name or index")
    p_mod_unmap.add_argument("--target-track", default=None, help="Optional different target instrument track")

    p_mod_clr = mod_sub.add_parser("clear", help="Remove all modulators from a track")
    p_mod_clr.add_argument("track", help="Instrument track name")

    # undo / redo / history (global 100-step undo/redo timeline)
    p_undo = sub.add_parser("undo", help="Undo one or more global session actions (up to 100 steps)")
    p_undo.add_argument("steps", nargs="?", type=int, default=1, help="Number of steps to undo (default 1)")

    p_redo = sub.add_parser("redo", help="Redo one or more undone session actions")
    p_redo.add_argument("steps", nargs="?", type=int, default=1, help="Number of steps to redo (default 1)")

    p_hist = sub.add_parser("history", help="Inspect, jump to a step in, or clear the 100-step global undo history")
    p_hist.add_argument("--jump", type=int, default=None, help="Jump directly to step index (0 = initial state)")
    p_hist.add_argument("--clear", action="store_true", help="Clear undo history")

    # pattern-code (per-row `</>` Live-Code mini-notation)
    p_pcode = sub.add_parser("pattern-code", help="Set a track's per-row </> Live-Code mini-notation")
    p_pcode.add_argument("track", help="Instrument track name or index")
    p_pcode.add_argument("notes", nargs="?", default=None, help="Mini-notation expression (e.g. 'bd ~ sd ~ | hh*8')")
    p_pcode.add_argument("--pattern", type=int, default=None, help="Pattern index (default: current pattern)")
    p_pcode.add_argument("--bar", type=int, default=None, help="Song Editor bar index")
    p_pcode.add_argument("--dur", default=None, help="Duration pattern expression")
    p_pcode.add_argument("--oct", default=None, help="Octave offset pattern expression")
    p_pcode.add_argument("--vel", default=None, help="Velocity pattern expression")
    p_pcode.add_argument("--rate", default=None, help="Cycle/step rate (e.g. '1 bar', '2 bars', '1/8', '1/16')")
    p_pcode.add_argument("--root", default=None, help="Scale root (e.g. C, F#, Bb)")
    p_pcode.add_argument("--scale", default=None, help="Scale name (e.g. minor, phrygian_dom, drums, chromatic)")
    p_pcode.add_argument("--base-oct", type=int, default=None, help="Base octave (0..7)")
    p_pcode.add_argument("--gate", type=float, default=None, help="Gate percentage (10..150)")
    p_pcode.add_argument("--swing", type=float, default=None, help="Swing percentage (0..75)")
    p_pcode.add_argument("--queue", action="store_true", help="Queue hot-swap for next bar downbeat")
    p_pcode.add_argument("--disable", action="store_true", help="Switch row back to step grid / piano roll")

    p_pcode_get = sub.add_parser("pattern-code-get", help="Inspect a track's per-row </> Live-Code settings")
    p_pcode_get.add_argument("track", help="Instrument track name or index")
    p_pcode_get.add_argument("--pattern", type=int, default=None, help="Pattern index")
    p_pcode_get.add_argument("--bar", type=int, default=None, help="Song Editor bar index")

    p_pcode_bake = sub.add_parser("pattern-code-bake", help="Bake a track's </> Live-Code row into editable Piano Roll notes")
    p_pcode_bake.add_argument("track", help="Instrument track name or index")
    p_pcode_bake.add_argument("--pattern", type=int, default=None, help="Pattern index")
    p_pcode_bake.add_argument("--bar", type=int, default=None, help="Song Editor bar index")

    # script-track (Song Editor Python Trigger Tracks)
    p_st = sub.add_parser("script-track", help="Manage Song Editor Python Trigger Tracks & timeline trigger clips")
    st_sub = p_st.add_subparsers(dest="st_cmd", required=True)
    p_st_add = st_sub.add_parser("add", help="Create or reuse a Python Trigger Track")
    p_st_add.add_argument("name", nargs="?", default="Python Triggers", help="Track name")
    p_st_add.add_argument("--new", action="store_true", help="Always create a new track instead of reusing")
    st_sub.add_parser("list", help="List all Python Trigger Tracks and their clips")
    p_st_trig = st_sub.add_parser("trigger", help="Place or update a Python trigger clip on a bar")
    p_st_trig.add_argument("track", help="Python Trigger Track name")
    p_st_trig.add_argument("bar", type=int, help="Start bar (0-indexed)")
    p_st_trig.add_argument("--bars", type=int, default=1, help="Clip length in bars (default 1)")
    p_st_trig.add_argument("--script", default=None, help="Linked Project Script name or ID")
    p_st_trig.add_argument("--code", default=None, help="Inline Python code to execute")
    p_st_trig.add_argument("--label", default=None, help="Display label on clip")
    p_st_trig.add_argument("--every", type=int, default=0, help="Repeat every N bars while inside clip (0 = once)")
    p_st_trig.add_argument("--no-lookahead", action="store_true", help="Disable 1-beat lookahead")
    p_st_rm = st_sub.add_parser("remove", help="Remove a trigger clip at a specific bar")
    p_st_rm.add_argument("track", help="Python Trigger Track name")
    p_st_rm.add_argument("bar", type=int, help="Start bar of trigger clip")
    p_st_clr = st_sub.add_parser("clear", help="Clear all trigger clips from a Python Trigger Track")
    p_st_clr.add_argument("track", help="Python Trigger Track name")
    p_st_run = st_sub.add_parser("run", help="Execute a trigger clip immediately")
    p_st_run.add_argument("track", help="Python Trigger Track name")
    p_st_run.add_argument("bar", type=int, help="Start bar of trigger clip")

    # sample-track (audio tracks & clips)
    p_smp = sub.add_parser("sample-track", help="List/create SampleTracks and place SampleClips")
    smp_sub = p_smp.add_subparsers(dest="smp_cmd", required=True)
    p_smp_ls = smp_sub.add_parser("list", help="List SampleTracks and their SampleClips")
    p_smp_ls.add_argument("--track", help="Filter by SampleTrack name or index")
    p_smp_add = smp_sub.add_parser("add", help="Create or reuse a SampleTrack")
    p_smp_add.add_argument("name", help="SampleTrack name")
    p_smp_add.add_argument("--new", action="store_true", help="Always create a new track instead of reusing")
    p_smp_add.add_argument("--channel", help="Mixer channel index or name")
    p_smp_add.add_argument("--color", help="Track color hex (e.g. #4f8cff)")
    p_smp_add.add_argument("--volume", type=float, help="Track volume (0..200)")
    p_smp_add.add_argument("--pan", type=float, help="Track pan (-100..100)")
    p_smp_add.add_argument("--mute", action="store_true", help="Start muted")
    p_smp_clip = smp_sub.add_parser("add-clip", help="Place an audio file onto a SampleTrack")
    p_smp_clip.add_argument("track", help="SampleTrack name or index")
    p_smp_clip.add_argument("file_path", help="Path to audio file (.wav, .flac, .ogg, .mp3)")
    p_smp_clip.add_argument("--bar", type=float, default=0.0, help="Start bar (default: 0)")
    p_smp_clip.add_argument("--start-tick", type=int, help="Start tick (overrides --bar)")
    p_smp_clip.add_argument("--bars", type=float, help="Optional custom clip length in bars")
    p_smp_clip.add_argument("--name", help="Optional clip display name")
    p_smp_clip.add_argument("--gain-db", type=float, help="Clip gain in dB")
    p_smp_clip.add_argument("--pitch", type=float, help="Clip pitch shift in semitones")
    p_smp_clip.add_argument("--take-lane", type=int, help="Take lane index (0 = main)")
    p_smp_clip.add_argument("--color", help="Clip color hex")
    p_smp_clip.add_argument("--no-create-track", action="store_true", help="Fail if SampleTrack does not exist")

    # clips
    p_clips = sub.add_parser("clips", help="List timeline clips across Song or PatternStore tracks")
    p_clips.add_argument("--track", help="Filter by track name")
    p_clips.add_argument("--type", default="all", choices=["all", "midi", "sample", "pattern", "automation"], help="Clip/track type filter")
    p_clips.add_argument("--scope", default="song", choices=["song", "pattern"], help="Container scope (default: song)")

    # notes
    p_notes = sub.add_parser("notes", help="Read MIDI notes from a track clip")
    p_notes.add_argument("track", help="InstrumentTrack name or index")
    p_notes.add_argument("--pattern", type=int, help="PatternStore pattern index")
    p_notes.add_argument("--clip-index", type=int, help="Clip index on Song track (default: 0)")
    p_notes.add_argument("--bar", type=float, help="Select Song clip covering this bar")

    # automation-list
    p_autols = sub.add_parser("automation-list", help="List AutomationTracks, targets, and curve nodes")
    p_autols.add_argument("--track", help="Filter by AutomationTrack name")
    p_autols.add_argument("--no-nodes", action="store_true", help="Omit curve node points")

    # selection
    sub.add_parser("selection", help="Read currently selected Song Editor clips")

    # telemetry
    p_tel = sub.add_parser("telemetry", help="Read live beat phase, active MIDI notes, detected chords, and mixer peaks")
    p_tel.add_argument("--active-only", action="store_true", help="Only include tracks with currently sounding notes")

    # midi-out (hardware pad LEDs & MIDI output)
    p_mo = sub.add_parser("midi-out", help="List writable MIDI output ports or send MIDI/LED feedback events")
    mo_sub = p_mo.add_subparsers(dest="mo_cmd", required=True)
    mo_sub.add_parser("list", help="List writable MIDI output ports")
    p_mos = mo_sub.add_parser("send", help="Send a Note/LED or CC event to a MIDI output port")
    p_mos.add_argument("--port", default=None, help="Target writable MIDI port name or substring")
    p_mos.add_argument("--type", default=None, choices=["note_on", "note_off", "cc", "program_change", "pitch_bend"], help="MIDI message type")
    p_mos.add_argument("--channel", type=int, default=1, help="MIDI channel 1..16 (default: 1)")
    p_mos.add_argument("--note", type=int, default=None, help="MIDI note/pad number 0..127")
    p_mos.add_argument("--color", type=int, default=None, help="Pad LED color/velocity 0..127")
    p_mos.add_argument("--cc", type=int, default=None, help="MIDI CC number 0..127")
    p_mos.add_argument("--value", type=int, default=None, help="CC/velocity/program/pitch-bend value")

    # midi-in (poll recent incoming external MIDI events for scripts)
    p_mi = sub.add_parser("midi-in", help="Poll recent incoming external MIDI events (Notes, CCs, Program Change)")
    p_mi.add_argument("--since", type=int, default=0, help="Only return events with sequence > since (default: 0)")
    p_mi.add_argument("--max", type=int, default=64, help="Maximum number of events to return (default: 64)")

    # vj (bundled Three.js Auto-VJ & Live-Coding Toy)
    p_vj = sub.add_parser("vj", help="Launch the bundled Three.js Auto-VJ & Live-Coding web toy")
    p_vj.add_argument("--host", default="127.0.0.1", help="Bind host (default: 127.0.0.1)")
    p_vj.add_argument("--port", type=int, default=8787, help="Bind port (default: 8787)")
    p_vj.add_argument("--fps", type=float, default=30.0, help="Telemetry poll rate in Hz (default: 30)")
    p_vj.add_argument("--demo", action="store_true", help="Force built-in Demo Mode telemetry")
    p_vj.add_argument("--no-browser", action="store_true", help="Do not automatically open the browser")

    # rpc (raw escape hatch)
    p_rpc = sub.add_parser("rpc", help="Send a raw JSON-RPC method call")
    p_rpc.add_argument("method", help="JSON-RPC method name")
    p_rpc.add_argument("params_json", nargs="?", default="{}", help="JSON object of parameters")

    return p


def main(argv: list[str] | None = None) -> int:
    parser = build_parser()
    args = parser.parse_args(argv)

    if args.cmd == "vj":
        vj_dir = os.path.join(_SCRIPT_DIR, "vj_toy")
        if vj_dir not in sys.path:
            sys.path.insert(0, vj_dir)
        from server import run_server  # noqa: E402
        return run_server(
            host=args.host,
            port=args.port,
            fps=args.fps,
            socket_path=args.socket,
            force_demo=args.demo,
            open_browser=not args.no_browser,
        )

    try:
        with Studio(socket_name=args.socket, timeout=args.timeout) as studio:
            as_json = args.as_json

            if args.cmd == "ping":
                res = studio.ping()
                _emit(res, as_json=as_json, human_fn=lambda d: print(
                    f"pong ({d.get('app', 'OpenLoops Studio')} {d.get('version', '')})".strip()
                ))

            elif args.cmd == "status":
                st = studio.state()
                pdc = studio.pdc()
                combined = {**st, "pdc": {
                    "total_latency_samples": pdc.get("total_latency_samples", 0),
                    "total_latency_ms": pdc.get("total_latency_ms", 0.0),
                }}
                def _show_status(d: dict) -> None:
                    play_str = "PLAYING" if d.get("is_playing", d.get("playing")) else "STOPPED"
                    p = d["pdc"]
                    print(f"OpenLoops Studio | {play_str} | {d.get('bpm')} BPM | "
                          f"PDC: {p['total_latency_samples']} samples ({p['total_latency_ms']:.2f} ms)")
                    tracks = d.get("tracks", [])
                    if not tracks:
                        print("  (no tracks)")
                    for idx, t in enumerate(tracks):
                        mute = " [MUTE]" if t.get("muted") else ""
                        frz = " [FROZEN]" if t.get("frozen") else ""
                        print(f"  [{idx}] {t['name']} ({t.get('instrument', '?')}) -> ch {t.get('mixer_channel', 0)}{mute}{frz}")
                _emit(combined, as_json=as_json, human_fn=_show_status)

            elif args.cmd == "bpm":
                if args.value is None:
                    val = studio.bpm
                    _emit({"bpm": val}, as_json=as_json, human_fn=lambda d: print(f"{d['bpm']} BPM"))
                else:
                    res = studio.call("set_bpm", {"bpm": args.value})
                    _emit(res, as_json=as_json, human_fn=lambda d: print(f"BPM set to {d['bpm']}"))

            elif args.cmd == "play":
                res = studio.call("play")
                _emit(res, as_json=as_json, human_fn=lambda _: print("Playback started"))

            elif args.cmd == "stop":
                res = studio.call("stop")
                _emit(res, as_json=as_json, human_fn=lambda _: print("Playback stopped"))

            elif args.cmd == "plugins":
                res = studio.plugins()
                def _show_plugins(d: dict) -> None:
                    print(f"Built-in Instruments ({len(d['builtin_instruments'])}):")
                    for p in d["builtin_instruments"]:
                        print(f"  {p['name']:22s}  {p['display_name']}")
                    if "builtin_effects" in d:
                        print(f"\nBuilt-in Effects ({len(d['builtin_effects'])}):")
                        for p in d["builtin_effects"]:
                            print(f"  {p['name']:22s}  {p['display_name']}")
                    print(f"\nCLAP Instruments ({len(d['clap_instruments'])}):")
                    for p in d["clap_instruments"]:
                        print(f"  {p['id']:36s}  {p['name']} ({p['vendor']})")
                    print(f"\nCLAP Effects ({len(d['clap_effects'])}):")
                    for p in d["clap_effects"]:
                        print(f"  {p['id']:36s}  {p['name']} ({p['vendor']})")
                _emit(res, as_json=as_json, human_fn=_show_plugins)

            elif args.cmd == "track":
                if args.track_cmd == "add":
                    res = studio.call("add_track", {
                        "name": args.name,
                        "instrument": args.instrument,
                        "reuse": not args.no_reuse,
                    })
                    _emit(res, as_json=as_json, human_fn=lambda d: print(
                        f"Track '{d['name']}' ready ({d.get('instrument', args.instrument)})"
                    ))
                elif args.track_cmd == "mix":
                    muted = True if args.mute else (False if args.unmute else None)
                    res = TrackProxy(studio, args.track).mix(
                        volume=args.volume, pan=args.pan, muted=muted, mixer_channel=args.channel
                    )
                    _emit(res, as_json=as_json, human_fn=lambda d: print(
                        f"Track '{d['track']}': vol={d['volume']:.1f} pan={d['pan']:.1f} "
                        f"ch={d['mixer_channel']} muted={d['muted']}"
                    ))
                elif args.track_cmd == "freeze":
                    res = TrackProxy(studio, args.track).freeze(
                        tail_seconds=args.tail,
                        bars=args.bars,
                        include_mixer_fx=not args.pre_mixer,
                        output_dir=args.output_dir,
                    )
                    _emit(res, as_json=as_json, human_fn=lambda d: print(
                        f"Frozen '{d['track']}' -> '{d['frozen_track']}' "
                        f"({d['rendered_frames']} frames @ {d['sample_rate']} Hz, "
                        f"peak={d['peak_amplitude']:.3f}) [{d['wav_path']}]"
                    ))
                elif args.track_cmd == "unfreeze":
                    res = TrackProxy(studio, args.track).unfreeze(remove_file=args.remove_file)
                    _emit(res, as_json=as_json, human_fn=lambda d: print(
                        f"Unfroze '{d['track']}' (muted={d['muted']})"
                    ))

            elif args.cmd == "pattern":
                notes_list = _parse_notes_arg(args.notes)
                if args.euclid:
                    eparts = [int(x.strip()) for x in args.euclid.split(",")]
                    pulses, steps_n = eparts[0], eparts[1]
                    rot = eparts[2] if len(eparts) > 2 else 0
                    steps_spec = euclid(pulses, steps_n, rot)
                else:
                    steps_spec = args.steps or "x...x...x...x..."
                res = TrackProxy(studio, args.track, pattern=args.pattern).loop(
                    notes_list,
                    steps=steps_spec,
                    bar=args.bar,
                    bars=args.bars,
                    gate=args.gate,
                    volume=args.volume,
                )
                def _show_pattern(d: dict) -> None:
                    loc = f"pattern={d['pattern']}" if d.get("scope") == "pattern" else f"bar={d.get('bar', args.bar)}"
                    print(f"Wrote {d['note_count']} notes to '{d['track']}' ({loc}, bars={d['bars']})")
                _emit(res, as_json=as_json, human_fn=_show_pattern)

            elif args.cmd == "groove":
                if args.groove_cmd == "styles":
                    styles = studio.groove_styles()
                    def _show_styles(items: list[dict]) -> None:
                        for s in items:
                            print(f"  {s['id']:10s}  {s['name']:20s}  {s['suggested_bpm']:3d} BPM  "
                                  f"swing={s['default_swing']:.2f}  — {s['description']}")
                    _emit(styles, as_json=as_json, human_fn=_show_styles)
                elif args.groove_cmd == "apply":
                    res = TrackProxy(studio, args.track).groove(
                        args.style,
                        complexity=args.complexity,
                        intensity=args.intensity,
                        swing=args.swing,
                        humanize=args.humanize,
                        fill=args.fill,
                        bars=args.bars,
                        bar=args.bar,
                        seed=args.seed,
                        kick=not args.no_kick,
                        snare=not args.no_snare,
                        hats=not args.no_hats,
                        perc=not args.no_perc,
                    )
                    _emit(res, as_json=as_json, human_fn=lambda d: print(
                        f"Applied '{d['style_name']}' groove ({d['note_count']} hits, {d['bars']} bars) "
                        f"to '{d['track']}' (suggested {d['suggested_bpm']} BPM)"
                    ))

            elif args.cmd == "params":
                plist = TrackProxy(studio, args.track, pattern=args.pattern).params()
                flt = args.filter.lower()
                if flt:
                    plist = [x for x in plist if flt in x["name"].lower()]
                def _show_params(items: list[dict]) -> None:
                    for x in items:
                        print(f"  {x['name']:28s} = {x['value']:8.3f}  [{x['min']} .. {x['max']}]")
                _emit(plist, as_json=as_json, human_fn=_show_params)

            elif args.cmd == "set":
                kv = _parse_kv(args.assignments)
                res = TrackProxy(studio, args.track, pattern=args.pattern).set(normalized=not args.raw, **kv)
                def _show_set(items: list[dict]) -> None:
                    for x in items:
                        print(f"  {x['track']}::{x['param']} = {x['value']:.4f}")
                _emit(res, as_json=as_json, human_fn=_show_set)

            elif args.cmd == "fx":
                ch_ref = int(args.channel) if (args.channel is not None and args.channel.isdigit()) else args.channel
                if args.fx_cmd == "list":
                    res = studio.effects(
                        channel=ch_ref,
                        track=args.track,
                        pattern=args.pattern,
                        include_params=not args.no_params,
                    )
                    def _show_fx_list(d: dict) -> None:
                        print(f"FX Chain [{d['target']}] (enabled={d['chain_enabled']}, pdc={d['latency_samples']}smp):")
                        for fx in d.get("effects", []):
                            st = "ON" if fx["enabled"] else "OFF"
                            print(f"  [{fx['index']}] {fx['name']} ({fx['plugin']}) [{st}] wet={fx['wet']:.2f} pdc={fx['latency_samples']}smp")
                            for p in fx.get("params", []):
                                print(f"      {p['name']:28s} = {p['value']:8.3f}  [{p['min']} .. {p['max']}]")
                    _emit(res, as_json=as_json, human_fn=_show_fx_list)
                elif args.fx_cmd == "add":
                    proxy = studio.add_effect(
                        args.effect,
                        channel=ch_ref,
                        track=args.track,
                        pattern=args.pattern,
                        reuse=not args.no_reuse,
                    )
                    _emit(proxy.info, as_json=as_json, human_fn=lambda d: print(
                        f"FX [{d['index']}] '{d['name']}' on {d['target']} "
                        f"({'reused' if d.get('reused') else 'added'}, enabled={d['enabled']})"
                    ))
                elif args.fx_cmd == "set":
                    fx_ref = int(args.effect) if args.effect.isdigit() else args.effect
                    kv = _parse_kv(args.assignments) if args.assignments else {}
                    if not kv and args.enabled is None:
                        raise ValueError("Provide key=value assignments and/or --enable/--disable")
                    results = []
                    if not kv:
                        results.append(studio.set_effect_param(
                            fx_ref,
                            channel=ch_ref,
                            track=args.track,
                            pattern=args.pattern,
                            enabled=args.enabled,
                        ))
                    else:
                        first = True
                        for pname, val in kv.items():
                            results.append(studio.set_effect_param(
                                fx_ref,
                                pname.replace("_", " "),
                                val,
                                channel=ch_ref,
                                track=args.track,
                                pattern=args.pattern,
                                normalized=args.normalized,
                                enabled=args.enabled if first else None,
                            ))
                            first = False
                    def _show_fx_set(items: list[dict]) -> None:
                        for x in items:
                            if "param" in x:
                                print(f"  {x['target']}::{x['effect']}::{x['param']} = {x['value']:.4f}")
                            elif "enabled" in x:
                                print(f"  {x['target']}::{x['effect']} enabled={x['enabled']}")
                    _emit(results, as_json=as_json, human_fn=_show_fx_set)
                elif args.fx_cmd == "rm":
                    fx_ref = int(args.effect) if args.effect.isdigit() else args.effect
                    res = studio.remove_effect(
                        fx_ref,
                        channel=ch_ref,
                        track=args.track,
                        pattern=args.pattern,
                    )
                    _emit(res, as_json=as_json, human_fn=lambda d: print(
                        f"Removed '{d['removed']}' from {d['target']} ({d['remaining']} remaining)"
                    ))

            elif args.cmd == "auto":
                ch_ref = int(args.channel) if (args.channel is not None and args.channel.isdigit()) else args.channel
                fx_ref = int(args.effect) if (args.effect is not None and args.effect.isdigit()) else args.effect
                pts = []
                for tok in args.points.split(","):
                    tok = tok.strip()
                    if not tok:
                        continue
                    if ":" not in tok:
                        raise ValueError(f"Expected bar:value point, got '{tok}'")
                    b_str, v_str = tok.split(":", 1)
                    pts.append((float(b_str.strip()), float(v_str.strip())))
                res = studio.set_automation(
                    args.param,
                    pts,
                    track=args.track,
                    channel=ch_ref,
                    effect=fx_ref,
                    pattern=args.pattern,
                    bar=args.bar,
                    bars=args.bars,
                    normalized=args.normalized,
                    curve=args.curve,
                    track_name=args.track_name,
                    clear=not args.no_clear,
                )
                _emit(res, as_json=as_json, human_fn=lambda d: print(
                    f"Automation '{d['track_name']}' ({d['point_count']} pts, {d['curve']}, "
                    f"bar {d['bar']}..{d['bar'] + d['bars']}) -> {d['target']}::{d['param']}"
                ))

            elif args.cmd == "save":
                res = studio.save(args.path, with_resources=args.with_resources)
                _emit(res, as_json=as_json, human_fn=lambda d: print(
                    f"Saved project -> {d['path']}"
                ))

            elif args.cmd == "mixer":
                if args.mixer_cmd == "list":
                    chans = studio.mixer()
                    def _show_mixer(items: list[dict]) -> None:
                        for c in items:
                            def _send_tag(s: dict) -> str:
                                if s.get("sidechain"):
                                    return "SC"
                                if s.get("pre_fader"):
                                    return "PF"
                                return "Post"
                            sends_str = ", ".join(
                                f"->{s['to']}({_send_tag(s)} {s['amount']:.2f} pdc={s['pdc_delay_samples']})"
                                for s in c.get("sends", [])
                            ) or "(none)"
                            flags = []
                            if c.get("invert_phase"):
                                flags.append("Ø")
                            if c.get("swap_stereo"):
                                flags.append("⇄")
                            if c.get("muted"):
                                flags.append("MUTE")
                            ext_pair = c.get("external_output_pair", -1)
                            if ext_pair >= 0:
                                flags.append(f"Out {ext_pair * 2 + 1}-{ext_pair * 2 + 2}")
                            if c.get("export_jack_port"):
                                flags.append("JACK")
                            flag_str = f" [{' '.join(flags)}]" if flags else ""
                            pan = c.get("pan", 0.0)
                            sep = c.get("stereo_separation", 0.0)
                            print(f"  ch {c['index']:2d} {c['name']:14s} vol={c['volume']:.2f} "
                                  f"pan={pan:+5.0f}% sep={sep:+5.0f}% "
                                  f"pdc={c['output_latency_samples']:4d}smp{flag_str}  sends: {sends_str}")
                    _emit(chans, as_json=as_json, human_fn=_show_mixer)
                elif args.mixer_cmd == "add":
                    res = studio.add_channel(args.name)
                    _emit(res, as_json=as_json, human_fn=lambda d: print(
                        f"Created mixer channel {d['index']} ('{d['name']}')"
                    ))
                elif args.mixer_cmd == "set":
                    res = studio.set_mixer_channel(
                        args.channel,
                        name=args.name,
                        color=args.color,
                        volume=args.volume,
                        pan=args.pan,
                        stereo_separation=args.sep,
                        invert_phase=args.invert_phase,
                        swap_stereo=args.swap_lr,
                        muted=args.mute,
                        external_output_pair=args.ext_out_pair,
                        export_jack_port=args.jack_port,
                    )
                    _emit(res, as_json=as_json, human_fn=lambda d: print(
                        f"ch {d['index']} '{d['name']}': vol={d['volume']:.2f} "
                        f"pan={d['pan']:+.0f}% sep={d['stereo_separation']:+.0f}% "
                        f"ext_out={d.get('external_output_pair', -1)} jack={d.get('export_jack_port', False)} "
                        f"muted={d['muted']}"
                    ))
                elif args.mixer_cmd == "send":
                    res = studio.send(
                        args.from_ch,
                        args.to_ch,
                        amount=args.amount,
                        sidechain=args.sidechain,
                        pre_fader=args.pre_fader,
                        tap=args.tap,
                        muted=args.muted,
                        pan=args.pan,
                        mono=args.mono,
                    )
                    def _show_send(d: dict) -> None:
                        mode = "Sidechain Aux 3/4" if d["sidechain"] else d.get("tap", "post_fader")
                        extras = []
                        if d.get("muted"):
                            extras.append("MUTED")
                        if abs(float(d.get("pan", 0.0))) > 0.5:
                            extras.append(f"pan={d['pan']:+.0f}%")
                        if d.get("mono"):
                            extras.append("MONO")
                        extra_str = f" [{' '.join(extras)}]" if extras else ""
                        print(f"Send ch {d['from']} -> ch {d['to']} ({mode}) amount={d['amount']:.2f}{extra_str} pdc_delay={d['pdc_delay_samples']}smp")
                    _emit(res, as_json=as_json, human_fn=_show_send)
                elif args.mixer_cmd == "sidechain":
                    res = studio.sidechain(args.from_ch, args.to_ch, amount=args.amount)
                    _emit(res, as_json=as_json, human_fn=lambda d: print(
                        f"Sidechain ch {d['from']} -> ch {d['to']} (Aux 3/4) "
                        f"amount={d['amount']:.2f} pdc_delay={d['pdc_delay_samples']}smp"
                    ))
                elif args.mixer_cmd == "unsend":
                    res = studio.remove_send(args.from_ch, args.to_ch)
                    _emit(res, as_json=as_json, human_fn=lambda d: print(
                        f"Removed send ch {d['from']} -> ch {d['to']}"
                    ))
                elif args.mixer_cmd == "io":
                    res = studio.audio_io()
                    def _show_io(d: dict) -> None:
                        print(f"Audio Device: {d.get('audio_device')} ({d.get('sample_rate')} Hz, {d.get('output_channels')} ch out)")
                        print(f"  Capture: {d.get('supports_capture')} | Named JACK Bus Ports: {d.get('supports_named_bus_ports')}")
                        if d.get("registered_bus_ports"):
                            print(f"  Registered Bus Ports: {', '.join(d['registered_bus_ports'])}")
                    _emit(res, as_json=as_json, human_fn=_show_io)
                elif args.mixer_cmd == "preset":
                    res = studio.apply_routing_preset(args.preset)
                    _emit(res, as_json=as_json, human_fn=lambda d: print(
                        f"Applied routing preset '{d.get('preset')}' (buses={d.get('buses')})"
                    ))

            elif args.cmd == "pdc":
                res = studio.pdc()
                def _show_pdc(d: dict) -> None:
                    print(f"Total Master PDC: {d.get('total_latency_samples', 0)} samples "
                          f"({d.get('total_latency_ms', 0.0):.2f} ms @ {int(d.get('sample_rate', 44100))} Hz)")
                    for c in d.get("channels", []):
                        print(f"  ch {c['index']:2d} {c['name']:14s} arrival={c['input_arrival_samples']:4d} "
                              f"fx={c['fx_latency_samples']:4d} out={c['output_latency_samples']:4d}")
                    for b in d.get("buses", []):
                        if b.get("latency_samples", 0) > 0 or b.get("pdc_delay_samples", 0) > 0:
                            print(f"  bus {b['name']:16s} -> ch {b['mixer_channel']} "
                                  f"lat={b['latency_samples']:4d} comp_delay={b['pdc_delay_samples']:4d}")
                _emit(res, as_json=as_json, human_fn=_show_pdc)

            elif args.cmd == "record":
                if args.rec_cmd == "status":
                    res = studio.call("record_status")
                    _emit(res, as_json=as_json, human_fn=lambda d: print(
                        f"Recording: {'ACTIVE' if d['recording'] else 'IDLE'} | "
                        f"Device: {d['audio_device']} (capture={'yes' if d['supports_capture'] else 'no'}) | "
                        f"{d['seconds_recorded']:.2f}s ({d['frames_recorded']} frames)"
                    ))
                elif args.rec_cmd == "arm":
                    res = studio.call("track_arm", {
                        "track": args.track,
                        "armed": not args.disarm,
                        "monitor": args.monitor,
                    })
                    _emit(res, as_json=as_json, human_fn=lambda d: print(
                        f"Track '{d['track']}': armed={d['armed']} monitor={d['monitor']}"
                    ))
                elif args.rec_cmd == "start":
                    payload: dict[str, Any] = {}
                    if args.track:
                        payload["track"] = args.track
                    if args.gain is not None:
                        payload["input_gain_db"] = args.gain
                    if args.mode is not None:
                        payload["input_mode"] = args.mode
                    if args.count_in is not None:
                        payload["count_in_bars"] = args.count_in
                    if args.auto_thresh is not None:
                        payload["auto_threshold_db"] = args.auto_thresh
                        payload["auto_threshold"] = True
                    if args.no_latency_comp:
                        payload["latency_comp"] = False
                    if args.latency_offset is not None:
                        payload["latency_offset_ms"] = args.latency_offset
                    if args.output_dir:
                        payload["output_dir"] = args.output_dir
                    res = studio.call("record_start", payload)
                    _emit(res, as_json=as_json, human_fn=lambda d: print(
                        f"Recording started on '{d['track']}' (take #{d.get('take_number', 1)}) -> {d['wav_path']}"
                    ))
                elif args.rec_cmd == "stop":
                    res = studio.call("record_stop", {"create_clip": not args.no_clip})
                    _emit(res, as_json=as_json, human_fn=lambda d: print(
                        f"Recording stopped: ok={d['ok']} frames={d['frames_recorded']} wav={d['wav_path']}"
                    ))
                elif args.rec_cmd == "split-take":
                    res = studio.record_split_take(
                        mute_previous=args.mute_previous,
                        use_take_lanes=not args.no_take_lanes,
                    )
                    _emit(res, as_json=as_json, human_fn=lambda d: print(
                        f"Saved previous take ({d['previous_frames']} frames) -> started take #{d['take_number']} ({d['new_wav_path']})"
                    ))
                elif args.rec_cmd == "dump-retro":
                    res = studio.dump_retro_capture(
                        track=args.track,
                        seconds=args.seconds,
                        output_dir=args.output_dir,
                    )
                    _emit(res, as_json=as_json, human_fn=lambda d: print(
                        f"Dumped {d['frames_recorded']} frames @ {d['sample_rate']} Hz to '{d['track']}' [{d['wav_path']}]"
                    ))

            elif args.cmd == "comp":
                if args.comp_cmd == "lanes":
                    res = studio.take_lanes(
                        args.track,
                        expanded=args.expand,
                        solo_lane=args.solo,
                        auto_crossfade=args.auto_xf,
                    )
                    _emit(res, as_json=as_json, human_fn=lambda d: print(
                        f"Track '{d['track']}': {d['num_take_lanes']} take lane(s) | "
                        f"expanded={d['expanded']} solo={d['solo_lane']} auto_xf={d['auto_crossfade']}"
                    ))
                elif args.comp_cmd == "swipe":
                    res = studio.comp_take(
                        args.track,
                        args.take_lane,
                        start_bar=args.start_bar,
                        end_bar=args.end_bar,
                    )
                    _emit(res, as_json=as_json, human_fn=lambda d: print(
                        f"Comped Take {d['take_lane']} -> '{d['track']}' Lane 0 "
                        f"[{d['start_tick']}..{d['start_tick'] + d['length_ticks']}] "
                        f"(autoXF in={d['auto_xf_in_ms']:.1f}ms out={d['auto_xf_out_ms']:.1f}ms)"
                    ))

            elif args.cmd == "clip":
                op_map = {
                    "analyze": "analyze",
                    "normalize": "normalize",
                    "trim": "trim_silence",
                    "remove-dc": "remove_dc",
                    "fit-bars": "fit_bars",
                    "stretch": "time_stretch",
                    "fit-tempo": "fit_tempo",
                    "pitch-shift": "pitch_shift",
                    "transients": "detect_transients",
                    "slice": "slice_transients",
                    "props": "set_props",
                }
                payload = {"track": args.track, "clip_index": args.clip, "op": op_map[args.clip_cmd]}
                if args.clip_cmd == "normalize":
                    payload["target_db"] = args.target_db
                elif args.clip_cmd == "trim":
                    payload["threshold_db"] = args.threshold_db
                elif args.clip_cmd == "fit-bars":
                    payload["bars"] = args.bars
                    if args.bpm is not None:
                        payload["bpm"] = args.bpm
                elif args.clip_cmd == "stretch":
                    payload["ratio"] = args.ratio
                elif args.clip_cmd == "fit-tempo":
                    if args.source_bpm is not None:
                        payload["source_bpm"] = args.source_bpm
                    if args.target_bpm is not None:
                        payload["target_bpm"] = args.target_bpm
                elif args.clip_cmd == "pitch-shift":
                    payload["semitones"] = args.semitones
                elif args.clip_cmd in ("transients", "slice"):
                    payload["sensitivity"] = args.sensitivity
                    payload["min_gap_ms"] = args.min_gap_ms
                elif args.clip_cmd == "props":
                    if args.gain_db is not None:
                        payload["gain_db"] = args.gain_db
                    if args.pitch is not None:
                        payload["pitch_semitones"] = args.pitch
                    if args.fade_in is not None:
                        payload["fade_in_ms"] = args.fade_in
                    if args.fade_out is not None:
                        payload["fade_out_ms"] = args.fade_out
                    if args.declick is not None:
                        payload["declick_mode"] = args.declick
                res = studio.call("clip_audio_tools", payload)
                def _show_clip(d: dict) -> None:
                    extra = ""
                    if "transient_count" in d:
                        extra = f" transients={d['transient_count']}"
                    elif "slices_created" in d:
                        extra = f" slices={d['slices_created']}"
                    print(
                        f"Clip '{d['track']}'[{d['clip_index']}]: peak={d['peak_db']:.1f}dB rms={d['rms_db']:.1f}dB "
                        f"gain={d['gain_db']:+.1f}dB pitch={d['pitch_semitones']:+.1f}st "
                        f"note={d['detected_note']} ({d['detected_pitch_hz']:.1f} Hz){extra}"
                    )
                _emit(res, as_json=as_json, human_fn=_show_clip)

            elif args.cmd == "consolidate":
                res = studio.consolidate(
                    start_bar=args.start_bar,
                    bars=args.bars,
                    tail_seconds=args.tail,
                    name=args.name,
                    mute_sources=args.mute_sources,
                    output_dir=args.output_dir,
                )
                _emit(res, as_json=as_json, human_fn=lambda d: print(
                    f"Consolidated -> '{d['track']}' ({d['rendered_frames']} frames @ {d['sample_rate']} Hz, "
                    f"peak={d['peak_amplitude']:.3f}) [{d['wav_path']}]"
                ))

            elif args.cmd == "steps":
                eu = None
                if args.euclid:
                    parts = [int(p.strip()) for p in args.euclid.split(",")]
                    if len(parts) < 2:
                        raise ValueError("--euclid expects hits,steps[,rotation]")
                    eu = tuple(parts[:3])
                track_ref = int(args.track) if (args.track is not None and args.track.isdigit()) else args.track
                res = studio.set_steps(
                    track_ref,
                    pattern=args.pattern,
                    ascii=args.ascii,
                    steps=args.count,
                    division=args.div,
                    euclidean=eu,
                    fill_every=args.fill_every,
                    rotate=args.rotate,
                    humanize=True if args.humanize else None,
                    swing=args.swing,
                    clear=args.clear,
                )
                def _show_steps(d: dict) -> None:
                    if "tracks" in d:
                        print(f"Pattern {d['pattern']} (Swing {d['swing']:.0f}%):")
                        for t in d["tracks"]:
                            print(f"  [{t['index']}] {t['name']:<16} {t.get('steps', 0):>2}·{t.get('division', '1/16'):<5}  {t.get('ascii', '')}")
                    else:
                        print(
                            f"Pattern {d['pattern']} · '{d['track']}' ({d['steps']} steps · {d['division']} · "
                            f"loop={d['loop_ticks']}t · swing={d['swing']:.0f}%): {d['ascii']}"
                        )
                _emit(res, as_json=as_json, human_fn=_show_steps)

            elif args.cmd == "midifx":
                def _show_midifx(d: dict) -> None:
                    devs = d.get("devices", [])
                    header = f"MIDI FX '{d['track']}' ({len(devs)} device(s))"
                    if "baked_notes" in d:
                        header += f" — baked {d['baked_notes']} notes across {d['baked_clips']} clip(s)"
                    print(header + ":")
                    for dev in devs:
                        mark = "ON " if dev.get("enabled", True) else "OFF"
                        cond = ""
                        if dev.get("when", "always") != "always":
                            cond = f"  [when={dev['when']} {dev['on']}/{dev['every']}]"
                        print(f"  [{dev['index']}] ({mark}) {dev['name']} ({dev['type']}){cond}")

                if args.mfx_cmd == "list":
                    res = studio.call("list_midifx", {"track": args.track})
                elif args.mfx_cmd == "add":
                    payload = {"track": args.track, "type": args.type, **_parse_mixed_kv(args.params)}
                    res = studio.call("add_midifx", payload)
                elif args.mfx_cmd == "set":
                    payload = {"track": args.track, "index": args.index, **_parse_mixed_kv(args.params)}
                    res = studio.call("set_midifx", payload)
                elif args.mfx_cmd == "remove":
                    res = studio.call("remove_midifx", {"track": args.track, "index": args.index})
                elif args.mfx_cmd == "move":
                    res = studio.call("move_midifx", {"track": args.track, "from": args.from_index, "to": args.to_index})
                elif args.mfx_cmd == "clear":
                    res = studio.call("clear_midifx", {"track": args.track})
                elif args.mfx_cmd == "bake":
                    res = studio.call("bake_midifx", {"track": args.track, "bypass": not args.no_bypass})
                else:
                    raise ValueError(f"Unknown midifx subcommand: {args.mfx_cmd}")
                _emit(res, as_json=as_json, human_fn=_show_midifx)

            elif args.cmd == "mod":
                def _parse_mod_params(pairs: list[str]) -> dict[str, Any]:
                    parsed = _parse_mixed_kv(pairs)
                    if "values" in parsed and isinstance(parsed["values"], str):
                        parsed["values"] = [float(x.strip()) for x in parsed["values"].split(",") if x.strip()]
                    return parsed

                def _show_mods(d: dict) -> None:
                    mods = d.get("modulators", [])
                    print(f"Modulators '{d['track']}' ({len(mods)}):")
                    for m in mods:
                        mark = "ON " if m.get("enabled", True) else "OFF"
                        routes = m.get("routes", [])
                        r_str = ", ".join(f"{r['target']} ({r['depth'] * 100:+.0f}%)" for r in routes) or "unmapped"
                        print(f"  [{m['index']}] ({mark}) {m['name']} ({m['type']}) out={m.get('output', 0.0):+.2f} -> {r_str}")

                if args.mod_cmd == "list":
                    res = studio.call("list_modulators", {"track": args.track})
                elif args.mod_cmd == "add":
                    payload = {"track": args.track, "type": args.type, **_parse_mod_params(args.params)}
                    res = studio.call("add_modulator", payload)
                elif args.mod_cmd == "set":
                    payload = {"track": args.track, "index": args.index, **_parse_mod_params(args.params)}
                    res = studio.call("set_modulator", payload)
                elif args.mod_cmd == "remove":
                    res = studio.call("remove_modulator", {"track": args.track, "index": args.index})
                elif args.mod_cmd == "map":
                    payload = {
                        "track": args.track,
                        "index": args.index,
                        "param": args.param.replace("_", " "),
                        "depth": args.depth,
                    }
                    if args.target_track:
                        payload["target_track"] = args.target_track
                    res = studio.call("map_modulator", payload)
                elif args.mod_cmd == "unmap":
                    payload = {
                        "track": args.track,
                        "index": args.index,
                        "param": args.param.replace("_", " "),
                    }
                    if args.target_track:
                        payload["target_track"] = args.target_track
                    res = studio.call("unmap_modulator", payload)
                elif args.mod_cmd == "clear":
                    res = studio.call("clear_modulators", {"track": args.track})
                else:
                    raise ValueError(f"Unknown mod subcommand: {args.mod_cmd}")
                _emit(res, as_json=as_json, human_fn=_show_mods)

            elif args.cmd in ("undo", "redo", "history"):
                def _show_history(d: dict) -> None:
                    cur = d.get("current_index", 0)
                    cnt = d.get("count", 0)
                    max_s = d.get("max_steps", 100)
                    print(f"Undo History: step {cur}/{cnt} (max {max_s})")
                    if d.get("can_undo"):
                        print(f"  Next Undo: {d.get('undo_text', '')}")
                    if d.get("can_redo"):
                        print(f"  Next Redo: {d.get('redo_text', '')}")
                    if args.cmd == "history":
                        marker0 = "▶" if cur == 0 else " "
                        print(f"  {marker0} [ 0] Initial Session State")
                        for e in d.get("entries", []):
                            st = e.get("step", 0)
                            marker = "▶" if st == cur else (" " if st < cur else "·")
                            t_str = f"  {e['time']}" if e.get("time") else ""
                            cat = f"[{e['category']}] " if e.get("category") else ""
                            print(f"  {marker} [{st:>2}] {cat}{e.get('label', '')}{t_str}")

                if args.cmd == "undo":
                    res = studio.undo(steps=args.steps)
                elif args.cmd == "redo":
                    res = studio.redo(steps=args.steps)
                else:
                    res = studio.undo_history(jump_to=args.jump, clear=args.clear)
                _emit(res, as_json=as_json, human_fn=_show_history)

            elif args.cmd == "pattern-code":
                res = studio.set_pattern_code(
                    args.track,
                    args.notes,
                    pattern=args.pattern,
                    bar=args.bar,
                    dur=args.dur,
                    oct=args.oct,
                    vel=args.vel,
                    rate=args.rate,
                    root=args.root,
                    scale=args.scale,
                    base_oct=args.base_oct,
                    gate=args.gate,
                    swing=args.swing,
                    enabled=not args.disable,
                    queue=args.queue,
                )
                _emit(res, as_json=as_json, human_fn=lambda d: print(
                    f"{d.get('track')}: </> {'ON' if d.get('enabled') else 'OFF'}"
                    f"{' [QUEUED]' if d.get('queued') else ''} — {d.get('notes', '')} ({d.get('summary', '')})"
                ))

            elif args.cmd == "pattern-code-get":
                res = studio.get_pattern_code(args.track, pattern=args.pattern, bar=args.bar)
                _emit(res, as_json=as_json, human_fn=lambda d: print(
                    f"{d.get('track')}: </> {'ON' if d.get('enabled') else 'OFF'} "
                    f"{d.get('root', '')} {d.get('scale', '')} @ {d.get('rate', '')} — {d.get('notes', '')}"
                ))

            elif args.cmd == "pattern-code-bake":
                res = studio.bake_pattern_code(args.track, pattern=args.pattern, bar=args.bar)
                _emit(res, as_json=as_json, human_fn=lambda d: print(
                    f"{d.get('track')}: baked {d.get('baked_notes', 0)} note(s)"
                ))

            elif args.cmd == "script-track":
                if args.st_cmd == "add":
                    res = studio.call("add_script_track", {"name": args.name, "reuse": not args.new})
                    _emit(res, as_json=as_json, human_fn=lambda d: print(
                        f"Python Track '{d.get('name')}' ({'created' if d.get('created') else 'reused'}, {d.get('count', 0)} triggers)"
                    ))
                elif args.st_cmd == "list":
                    res = studio.call("list_script_tracks")
                    _emit(res, as_json=as_json, human_fn=lambda d: print(
                        "\n".join(
                            f"{t['name']} ({t['count']} triggers): "
                            + ", ".join(f"bar {c['bar']}:{c['label']}" for c in t.get("triggers", []))
                            for t in d.get("tracks", [])
                        ) or "(no Python trigger tracks)"
                    ))
                elif args.st_cmd == "trigger":
                    res = studio.script_track(args.track).trigger(
                        args.bar,
                        bars=args.bars,
                        script=args.script,
                        code=args.code,
                        label=args.label,
                        every=args.every,
                        lookahead=not args.no_lookahead,
                    )
                    _emit(res, as_json=as_json, human_fn=lambda d: print(
                        f"{d.get('track')} @ bar {d.get('bar')} ({d.get('bars')}b): {d.get('label')}"
                    ))
                elif args.st_cmd == "remove":
                    res = studio.call("remove_script_trigger", {"track": args.track, "bar": int(args.bar)})
                    _emit(res, as_json=as_json, human_fn=lambda d: print(
                        f"{d.get('track')}: removed {d.get('removed', 0)} trigger(s)"
                    ))
                elif args.st_cmd == "clear":
                    res = studio.call("remove_script_trigger", {"track": args.track, "clear": True})
                    _emit(res, as_json=as_json, human_fn=lambda d: print(
                        f"{d.get('track')}: cleared {d.get('removed', 0)} trigger(s)"
                    ))
                elif args.st_cmd == "run":
                    res = studio.call("run_script_trigger", {"track": args.track, "bar": int(args.bar)})
                    _emit(res, as_json=as_json, human_fn=lambda d: print(
                        f"{d.get('track')} @ bar {d.get('bar')}: {'launched' if d.get('ok') else 'failed'} ({d.get('label')})"
                    ))

            elif args.cmd == "sample-track":
                if args.smp_cmd == "list":
                    trk_ref = int(args.track) if (args.track is not None and args.track.isdigit()) else args.track
                    items = studio.sample_tracks(track=trk_ref)
                    def _show_smp_tracks(tracks: list[dict]) -> None:
                        if not tracks:
                            print("(no SampleTracks)")
                            return
                        for t in tracks:
                            print(f"[{t['index']}] {t['name']} (ch={t['mixer_channel']}, vol={t['volume']:.1f}, clips={len(t.get('clips', []))})")
                            for c in t.get("clips", []):
                                print(f"    clip[{c['index']}] bar={c['start_bar']:.2f} len={c['length_bars']:.2f}b gain={c['gain_db']:+.1f}dB file={c['file_path']}")
                    _emit(items, as_json=as_json, human_fn=_show_smp_tracks)
                elif args.smp_cmd == "add":
                    ch_ref = int(args.channel) if (args.channel is not None and args.channel.isdigit()) else args.channel
                    res = studio.add_sample_track(
                        args.name,
                        reuse=not args.new,
                        mixer_channel=ch_ref,
                        color=args.color,
                        volume=args.volume,
                        pan=args.pan,
                        muted=True if args.mute else None,
                    )
                    _emit(res, as_json=as_json, human_fn=lambda d: print(
                        f"SampleTrack [{d['index']}] '{d['name']}' ({'reused' if d.get('reused') else 'created'}, ch={d['mixer_channel']})"
                    ))
                elif args.smp_cmd == "add-clip":
                    trk_ref = int(args.track) if args.track.isdigit() else args.track
                    res = studio.add_sample_clip(
                        trk_ref,
                        args.file_path,
                        bar=args.bar,
                        start_tick=args.start_tick,
                        bars=args.bars,
                        name=args.name,
                        gain_db=args.gain_db,
                        pitch_semitones=args.pitch,
                        take_lane=args.take_lane,
                        color=args.color,
                        create_track=not args.no_create_track,
                    )
                    _emit(res, as_json=as_json, human_fn=lambda d: print(
                        f"Added clip[{d['index']}] on '{d['track']}' @ bar {d['start_bar']:.2f} ({d['length_bars']:.2f}b) <- {d['file_path']}"
                    ))

            elif args.cmd == "clips":
                items = studio.clips(track=args.track, clip_type=args.type, scope=args.scope)
                def _show_clips(clips_list: list[dict]) -> None:
                    if not clips_list:
                        print("(no clips)")
                        return
                    for c in clips_list:
                        extra = ""
                        if "note_count" in c:
                            extra = f" notes={c['note_count']}"
                        elif "file_path" in c:
                            extra = f" file={c['file_path']}"
                        elif "node_count" in c:
                            extra = f" nodes={c['node_count']}"
                        print(f"[{c['track_type']}] {c['track']} clip[{c['clip_index']}] bar={c['start_bar']:.2f} len={c['length_bars']:.2f}b{extra}")
                _emit(items, as_json=as_json, human_fn=_show_clips)

            elif args.cmd == "notes":
                trk_ref = int(args.track) if args.track.isdigit() else args.track
                res = studio.get_notes(trk_ref, pattern=args.pattern, clip_index=args.clip_index, bar=args.bar)
                def _show_notes(d: dict) -> None:
                    print(f"{d['track']} ({d['scope']} clip[{d['clip_index']}], {d['note_count']} notes):")
                    for n in d.get("notes", []):
                        print(f"  key={n['key']:3d} tick={n['pos_tick']:5d} len={n['length_tick']:4d} vol={n['volume']:3d} pan={n['panning']:4d}")
                _emit(res, as_json=as_json, human_fn=_show_notes)

            elif args.cmd == "automation-list":
                items = studio.automation(track=args.track, include_nodes=not args.no_nodes)
                def _show_auto(tracks: list[dict]) -> None:
                    if not tracks:
                        print("(no automation tracks)")
                        return
                    for t in tracks:
                        print(f"AutomationTrack '{t['name']}' (global={t['global']}, clips={len(t.get('clips', []))}):")
                        for c in t.get("clips", []):
                            tgts = ", ".join(x.get("param_path") or x.get("name", "") for x in c.get("targets", []))
                            print(f"  clip[{c['clip_index']}] bar={c['start_bar']:.2f} len={c['length_bars']:.2f}b ({c['progression']}, {c['node_count']} nodes) -> [{tgts}]")
                _emit(items, as_json=as_json, human_fn=_show_auto)

            elif args.cmd == "selection":
                res = studio.selection()
                def _show_sel(d: dict) -> None:
                    clips_sel = d.get("selected_clips", [])
                    print(f"GUI available: {d.get('gui_available', False)}, selected clips: {len(clips_sel)}")
                    for c in clips_sel:
                        extra = f" file={c['file_path']}" if "file_path" in c else ""
                        print(f"  [{c['track_type']}] {c['track']} clip[{c['clip_index']}] bar={c['start_bar']:.2f}{extra}")
                _emit(res, as_json=as_json, human_fn=_show_sel)

            elif args.cmd == "telemetry":
                res = studio.telemetry(active_only=args.active_only)
                def _show_tel(d: dict) -> None:
                    chord = d.get("global_chord") or "—"
                    print(f"{d.get('bpm')} BPM | {'PLAY' if d.get('is_playing') else 'STOP'} | "
                          f"bar={d.get('bar')} beat={d.get('beat')} phase={d.get('beat_phase', 0.0):.2f} | "
                          f"chord={chord} notes={d.get('global_active_notes', [])}")
                    for t in d.get("tracks", []):
                        if t.get("active_notes"):
                            print(f"  [{t['scope']}] {t['name']}: chord={t.get('chord') or '—'} notes={t['active_notes']}")
                _emit(res, as_json=as_json, human_fn=_show_tel)

            elif args.cmd == "midi-out":
                if args.mo_cmd == "list":
                    res = studio.midi_outputs()
                    def _show_mo(d: dict) -> None:
                        outs = d.get("outputs", [])
                        if not outs:
                            print("(no writable MIDI output ports)" if not d.get("is_raw") else "(raw MIDI output mode)")
                            return
                        for o in outs:
                            tag = " [internal]" if o.get("is_internal") else ""
                            print(f"  {o['display_name']}  ({o['port']}){tag}")
                    _emit(res, as_json=as_json, human_fn=_show_mo)
                elif args.mo_cmd == "send":
                    res = studio.send_midi_out(
                        port=args.port,
                        type=args.type,
                        channel=args.channel,
                        note=args.note,
                        color=args.color,
                        cc=args.cc,
                        value=args.value,
                    )
                    _emit(res, as_json=as_json, human_fn=lambda d: print(
                        f"Sent {d['sent']} MIDI event(s) -> {d['port']}"
                    ))

            elif args.cmd == "midi-in":
                res = studio.poll_midi_in(since_seq=args.since, max_events=args.max)
                def _show_mi(d: dict) -> None:
                    evs = d.get("events", [])
                    print(f"MIDI In (latest_seq={d.get('latest_seq', 0)}, {len(evs)} event(s)):")
                    for e in evs:
                        print(f"  #{e['seq']} ch={e['channel']} {e['type']} { {k: v for k, v in e.items() if k not in ('seq', 'timestamp_ms', 'channel', 'type')} }")
                _emit(res, as_json=as_json, human_fn=_show_mi)

            elif args.cmd == "rpc":
                payload = json.loads(args.params_json)
                if not isinstance(payload, dict):
                    raise ValueError("params_json must decode to a JSON object")
                res = studio.call(args.method, payload)
                print(json.dumps(res, indent=2))

        return 0
    except (RpcError, ValueError, OSError, json.JSONDecodeError) as exc:
        if args.as_json:
            print(json.dumps({"error": str(exc)}), file=sys.stderr)
        else:
            print(f"openloops-cli error: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
