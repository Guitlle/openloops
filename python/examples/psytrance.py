"""
Full-On Psytrance live-coding arrangement for OpenLoops Studio (142 BPM, F Phrygian Dominant).

Demonstrates OpenLoops' Python SDK & JSON-RPC 2.0 server:
  - 7-track 32-bar arrangement (Intro -> Drop 1 -> Psychedelic Breakdown -> Peak Drop 2)
  - Tuned Kicker psy-kick (340 Hz -> F1 43.65 Hz) + Lb302 rolling K-B-B-B 16th bassline
  - DrumRack hats/claps/snare-roll build-ups + stereo-panned laser zaps
  - Squelchy Phrygian Dominant Lb302 acid lead, TripleOscillator FM alien stabs,
    Monstro hypnotic arpeggio, and dark F-Phrygian drone pad
  - Dedicated mixer channels, mono-centered low end, wide stereo leads, and Aux 3/4 sidechain

Usage (while OpenLoops Studio is running):
    python3 python/examples/psytrance.py
    python3 python/examples/psytrance.py --render /tmp/psytrance_out --no-play
"""

from __future__ import annotations

import argparse
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(__file__), ".."))
from openloops import Studio, TICKS_PER_BAR, chord, euclid, note

# DrumRack default Electronic kit GM pad map (Base Note 36 = C2)
PAD_RIM = 37        # C#2 - rim01
PAD_SNARE = 38      # D2  - snare_electro01
PAD_CLAP = 39       # D#2 - clap01
PAD_CH = 42         # F#2 - hihat_closed01
PAD_OH = 46         # A#2 - hihat_opened01
PAD_CRASH = 48      # C3  - crash01
PAD_SHAKER = 49     # C#3 - shaker01
PAD_RIDE = 50       # D3  - ride01
PAD_ZAP = 51        # D#3 - zap01

# F Phrygian Dominant: F, Gb, A, Bb, C, Db, Eb
PHRYG_DOM_2 = ["F2", "Gb2", "A2", "Bb2", "C3", "Db3", "Eb3"]
PHRYG_DOM_3 = ["F3", "Gb3", "A3", "Bb3", "C4", "Db4", "Eb4"]
PHRYG_DOM_4 = ["F4", "Gb4", "A4", "Bb4", "C5", "Db5", "Eb5"]

STEP_16 = TICKS_PER_BAR // 16  # 12 ticks per 16th note


def put_notes(studio: Studio, track_name: str, bar: int, bars: int, notes: list[dict]) -> dict:
    """Write an explicit list of note events (key, start, length, volume, pan) to a MidiClip."""
    return studio.call("set_pattern", {
        "track": track_name,
        "bar": bar,
        "bars": bars,
        "notes": notes,
    })


def make_four_on_floor_kick(bars: int, *, drop_last_beat: bool = False) -> list[dict]:
    """4-on-the-floor psytrance kick hits (quarter notes)."""
    notes: list[dict] = []
    for b in range(bars):
        beats = 3 if (drop_last_beat and b == bars - 1) else 4
        for q in range(beats):
            notes.append({
                "key": note("C3"),
                "start": b * TICKS_PER_BAR + q * (TICKS_PER_BAR // 4),
                "length": STEP_16 * 2,
                "volume": 120 if q == 0 else 112,
                "pan": 0,
            })
    return notes


def make_rolling_bass(
    bars: int,
    *,
    root: str = "F1",
    octave_bounce: bool = False,
    turnaround: bool = True,
) -> list[dict]:
    """
    Signature psytrance K-B-B-B rolling 16th-note bassline.
    Skips beat downbeats (step % 4 == 0) so the kick transient stays completely clean,
    with velocity contour (ghost -> push -> drive) for maximum forward roll.
    """
    notes: list[dict] = []
    base_key = note(root)
    # Velocity contour across the three 16ths after each kick hit
    sub_vels = {1: 88, 2: 108, 3: 118}

    for b in range(bars):
        bar_root = base_key
        if turnaround and b == bars - 1:
            # Classic Phrygian tension lift in the final bar (Gb on beats 3-4, Eb on last beat)
            bar_shifts = [0, 0, 1, -2]
        elif turnaround and b == bars - 2:
            bar_shifts = [0, 0, 0, 1]
        else:
            bar_shifts = [0, 0, 0, 0]

        for step in range(16):
            sub = step % 4
            if sub == 0:
                continue  # Leave pocket for the kick!
            beat = step // 4
            k = bar_root + bar_shifts[beat]
            if octave_bounce and sub == 3 and (beat % 2 == 1):
                k += 12  # Punchy octave jump on offbeat anticipations
            notes.append({
                "key": k,
                "start": b * TICKS_PER_BAR + step * STEP_16,
                "length": int(STEP_16 * 0.72),
                "volume": sub_vels[sub],
                "pan": 0,
            })
    return notes


def make_psy_drums(
    bars: int,
    *,
    crash_start: bool = False,
    with_clap: bool = True,
    with_open_hat: bool = True,
    with_ride: bool = False,
    with_zaps: bool = True,
    snare_build_last_bar: bool = False,
) -> list[dict]:
    """Driving psytrance percussion: 16th hats, off-beat open hat, claps, zaps, and snare rolls."""
    notes: list[dict] = []
    for b in range(bars):
        base = b * TICKS_PER_BAR
        if crash_start and b == 0:
            notes.append({"key": PAD_CRASH, "start": base, "length": STEP_16 * 8, "volume": 105, "pan": -15})

        for step in range(16):
            t = base + step * STEP_16
            # Crisp 16th closed hats with galloping accent
            if step % 2 == 1 or step % 4 == 0:
                ch_vel = 68 if (step % 4 == 0) else (84 if (step % 4 == 2) else 56)
                notes.append({"key": PAD_CH, "start": t, "length": STEP_16, "volume": ch_vel, "pan": 18})

            # Driving off-beat open hi-hat on the "&" of every beat
            if with_open_hat and step % 4 == 2:
                notes.append({"key": PAD_OH, "start": t, "length": STEP_16 * 2, "volume": 92, "pan": -22})

            # Crisp shaker on 16th upbeats
            if step % 2 == 1:
                notes.append({"key": PAD_SHAKER, "start": t, "length": STEP_16, "volume": 48, "pan": -35 if step % 4 == 1 else 35})

            # Snappy clap/snare backbeat on beats 2 & 4
            if with_clap and step in (4, 12):
                notes.append({"key": PAD_CLAP, "start": t, "length": STEP_16 * 2, "volume": 98, "pan": 0})

            # Peak-drop driving off-beat ride
            if with_ride and step % 4 == 2:
                notes.append({"key": PAD_RIDE, "start": t, "length": STEP_16 * 2, "volume": 65, "pan": 28})

        # Stereo psytrance laser zaps on syncopated turnaround hits
        if with_zaps and b % 2 == 1:
            notes.append({"key": PAD_ZAP, "start": base + 11 * STEP_16, "length": STEP_16 * 2, "volume": 88, "pan": -70})
            notes.append({"key": PAD_ZAP, "start": base + 14 * STEP_16, "length": STEP_16 * 2, "volume": 96, "pan": 70})

        # Classic 8th -> 16th -> 32nd snare/clap build-up on the final bar
        if snare_build_last_bar and b == bars - 1:
            # Beats 1-2: 8th notes
            for s in range(0, 8, 2):
                vel = 75 + s * 4
                notes.append({"key": PAD_SNARE, "start": base + s * STEP_16, "length": STEP_16, "volume": vel, "pan": -10})
            # Beat 3: 16th notes
            for s in range(8, 12):
                vel = 95 + (s - 8) * 6
                notes.append({"key": PAD_SNARE, "start": base + s * STEP_16, "length": STEP_16, "volume": vel, "pan": 10})
            # Beat 4: 32nd-note rush into the drop!
            for s32 in range(8):
                vel = 115 + s32 * 5
                notes.append({
                    "key": PAD_SNARE,
                    "start": base + 12 * STEP_16 + s32 * (STEP_16 // 2),
                    "length": STEP_16 // 2,
                    "volume": min(155, vel),
                    "pan": -25 if s32 % 2 == 0 else 25,
                })
    return notes


def make_acid_303(bars: int, *, high_energy: bool = False) -> list[dict]:
    """Hypnotic Phrygian Dominant 303 acid line with accented slides & call-and-response."""
    phrase_a = [
        (0, "F2", 120, 1.15),
        (2, "Gb2", 92, 0.70),
        (3, "F2", 105, 0.80),
        (6, "A2", 125, 1.20),
        (7, "Bb2", 95, 0.70),
        (10, "C3", 130, 1.10),
        (11, "Db3", 100, 0.75),
        (13, "A2", 112, 0.85),
        (14, "Gb2", 122, 1.15),
    ]
    phrase_b = [
        (0, "F2", 118, 0.85),
        (3, "C3", 128, 1.15),
        (4, "Db3", 96, 0.70),
        (6, "Eb3", 132, 1.25),
        (8, "Db3", 102, 0.75),
        (10, "C3", 115, 0.90),
        (11, "A2", 126, 1.20),
        (14, "Gb2", 118, 0.90),
        (15, "F2", 135, 1.10),
    ]
    notes: list[dict] = []
    oct_shift = 12 if high_energy else 0
    for b in range(bars):
        base = b * TICKS_PER_BAR
        phrase = phrase_a if (b % 2 == 0) else phrase_b
        for step, pitch, vel, gate in phrase:
            notes.append({
                "key": note(pitch) + oct_shift,
                "start": base + step * STEP_16,
                "length": max(4, int(STEP_16 * gate)),
                "volume": vel,
                "pan": -20 if (step % 4 < 2) else 20,
            })
    return notes


def make_fm_squelch(bars: int, *, density: int = 5) -> list[dict]:
    """Euclidean FM alien squelch stabs bouncing across the stereo field."""
    grid = euclid(density, 16, rotation=1)
    pitches = ["F3", "Gb3", "C4", "A3", "Db4", "Eb4", "Gb4"]
    notes: list[dict] = []
    idx = 0
    for b in range(bars):
        base = b * TICKS_PER_BAR
        for step, ch in enumerate(grid):
            if ch == ".":
                continue
            p = pitches[(idx + b) % len(pitches)]
            pan = -65 if (idx % 2 == 0) else 65
            notes.append({
                "key": note(p),
                "start": base + step * STEP_16,
                "length": int(STEP_16 * 0.55),
                "volume": 105 if (idx % 3 == 0) else 85,
                "pan": pan,
            })
            idx += 1
    return notes


def make_psy_arp(bars: int) -> list[dict]:
    """Rolling 16th-note Phrygian Dominant trance arpeggio with hypnotic stereo motion."""
    seq = [
        "F3", "C4", "Gb3", "A3",
        "F4", "Db4", "C4", "A3",
        "Gb3", "C4", "Eb4", "Db4",
        "C4", "A3", "Gb3", "F3",
    ]
    notes: list[dict] = []
    for b in range(bars):
        base = b * TICKS_PER_BAR
        transpose = 12 if (b % 4 == 3) else 0
        for step, p in enumerate(seq):
            pan = int(((step % 8) - 3.5) * 18)  # Smooth L -> R ping-pong sweep
            vel = 96 if (step % 4 == 0) else (80 if (step % 2 == 0) else 64)
            notes.append({
                "key": note(p) + transpose,
                "start": base + step * STEP_16,
                "length": int(STEP_16 * 0.65),
                "volume": vel,
                "pan": pan,
            })
    return notes


def build_psytrance(
    studio: Studio,
    *,
    bpm: int = 142,
    render_dir: str = "",
    play: bool = True,
) -> dict:
    """Build the full 32-bar Full-On Psytrance session in OpenLoops Studio."""
    studio.stop()
    studio.bpm = bpm

    # 1. Create instruments
    kick = studio.track("Psy Kick", "kicker")
    bass = studio.track("Rolling Bass", "lb302")
    drums = studio.track("Psy Drums", "drumrack")
    acid = studio.track("Acid 303", "lb302")
    squelch = studio.track("FM Squelch", "tripleoscillator")
    arp = studio.track("Psy Arp", "monstro")
    drone = studio.track("Dark Drone", "tripleoscillator")

    # 2. Sound Design (using exact native parameter names)
    # Tight, laser-transient Psy Kick tuned to F1 (43.65 Hz)
    kick.set(
        normalized=False,
        start_from_note=0,
        start_frequency=340.0,
        end_frequency=43.65,
        length=160.0,
        frequency_slope=0.042,
        envelope_slope=0.22,
        click=0.65,
        start_distortion=2.2,
        end_distortion=0.35,
        gain=0.85,
    )

    # Plucky, aggressive 24dB/oct Rolling Psytrance Bass (sawtooth)
    bass.set(
        normalized=False,
        waveform=8,              # TB-303 Sawtooth
        vcf_cutoff_frequency=0.28,
        vcf_resonance=0.32,
        vcf_envelope_mod=0.72,
        vcf_envelope_decay=0.14,
        distortion=0.22,
        slide=0,
    )
    bass.set(normalized=False, **{"24db/oct filter": 1})

    # Squelchy Phrygian Dominant 303 Acid Lead
    acid.set(
        normalized=False,
        waveform=8,              # TB-303 Sawtooth
        vcf_cutoff_frequency=0.58,
        vcf_resonance=1.02,
        vcf_envelope_mod=0.82,
        vcf_envelope_decay=0.32,
        distortion=0.35,
        slide=1,
        slide_decay=0.45,
    )
    acid.set(normalized=False, **{"24db/oct filter": 1})

    # FM Alien Squelch Stabs (TripleOscillator FM + PM metallic timbre)
    squelch.set(
        normalized=False,
        osc_1_wave_shape=2,            # Saw
        osc_2_wave_shape=0,            # Sine modulator
        osc_3_wave_shape=3,            # Square metallic top
        modulation_type_1=4,           # FrequencyModulation (Osc1 <- Osc2)
        modulation_type_2=0,           # PhaseModulation (Osc2 <- Osc3)
        osc_1_volume=55,
        osc_2_volume=45,
        osc_3_volume=28,
        osc_2_coarse_detuning=7,       # Fifth FM ratio for alien harmonics
        osc_3_coarse_detuning=19,      # Octave + fifth metallic overtone
        **{"osc 1 stereo phase-detuning": 45},
    )

    # Hypnotic Detuned Psytrance Arp (Monstro)
    arp.set(
        normalized=False,
        osc_1_volume=34,
        osc_2_volume=30,
        osc_3_volume=22,
        osc_1_pulse_width=24,
        osc_1_stereo_phase_offset=35,
        osc_2_stereo_phase_offset=-35,
        **{"osc 3 sub-oscillator mix": -40},
    )

    # Dark F-Phrygian Atmospheric Drone Pad (TripleOscillator detuned MoogSaw/Saw)
    drone.set(
        normalized=False,
        osc_1_wave_shape=4,            # MoogSaw
        osc_2_wave_shape=2,            # Saw
        osc_3_wave_shape=1,            # Triangle sub body
        modulation_type_1=2,           # SignalMix
        modulation_type_2=2,           # SignalMix
        osc_1_volume=26,
        osc_2_volume=22,
        osc_3_volume=18,
        osc_1_fine_detuning_left=-14,
        osc_1_fine_detuning_right=14,
        osc_2_coarse_detuning=7,       # Fifth harmonic pad layer
        osc_3_coarse_detuning=-12,     # Sub octave
        **{"osc 1 stereo phase-detuning": 90},
    )

    # 3. Mixer Channels (idempotent reuse), Gain Staging, Stereo Field & Aux 3/4 Sidechain
    existing_channels = {ch["name"]: ch["index"] for ch in studio.mixer()}

    def ensure_channel(ch_name: str) -> int:
        if ch_name in existing_channels:
            return existing_channels[ch_name]
        idx = studio.add_channel(ch_name)["index"]
        existing_channels[ch_name] = idx
        return idx

    ch_kick = ensure_channel("Psy Kick")
    ch_bass = ensure_channel("Rolling Bass")
    ch_drums = ensure_channel("Psy Drums")
    ch_acid = ensure_channel("Acid 303")
    ch_squelch = ensure_channel("FM Squelch")
    ch_arp = ensure_channel("Psy Arp")
    ch_drone = ensure_channel("Dark Drone")

    kick.mix(volume=72, mixer_channel=ch_kick)
    bass.mix(volume=60, mixer_channel=ch_bass)
    drums.mix(volume=58, mixer_channel=ch_drums)
    acid.mix(volume=42, mixer_channel=ch_acid)
    squelch.mix(volume=34, mixer_channel=ch_squelch)
    arp.mix(volume=36, mixer_channel=ch_arp)
    drone.mix(volume=28, mixer_channel=ch_drone)

    # Lock Kick & Rolling Bass dead-center mono; widen leads/arp/drone with clean master headroom
    studio.set_mixer_channel(ch_kick, volume=0.58, stereo_separation=-100.0)
    studio.set_mixer_channel(ch_bass, volume=0.50, stereo_separation=-100.0)
    studio.set_mixer_channel(ch_drums, volume=0.52, stereo_separation=18.0)
    studio.set_mixer_channel(ch_acid, volume=0.40, stereo_separation=25.0)
    studio.set_mixer_channel(ch_squelch, volume=0.34, stereo_separation=45.0)
    studio.set_mixer_channel(ch_arp, volume=0.36, stereo_separation=50.0)
    studio.set_mixer_channel(ch_drone, volume=0.30, stereo_separation=65.0)

    # Route Psy Kick -> Aux 3/4 Sidechain on Bass, Acid, and Drone
    studio.sidechain(ch_kick, ch_bass, amount=1.0)
    studio.sidechain(ch_kick, ch_acid, amount=0.8)
    studio.sidechain(ch_kick, ch_drone, amount=1.0)

    # 4. 32-Bar Arrangement
    # --- SECTION A: Intro & Build (Bars 0-7) ---
    # Bars 0-3: Dark atmospheric drone + sparse FM zaps + teasing closed hats
    drone.loop(
        [chord("F2", "sus2"), ["F2", "Gb2", "C3"]],
        steps="x.......x.......",
        bar=0,
        bars=4,
        gate=0.98,
        volume=85,
    )
    put_notes(studio, "FM Squelch", bar=0, bars=4, notes=make_fm_squelch(4, density=3))
    put_notes(
        studio,
        "Psy Drums",
        bar=0,
        bars=4,
        notes=make_psy_drums(4, with_clap=False, with_open_hat=False, with_zaps=True),
    )

    # Bars 4-7: Kick & Rolling Bass enter, snare roll in bar 7 into Drop 1
    put_notes(studio, "Psy Kick", bar=4, bars=4, notes=make_four_on_floor_kick(4, drop_last_beat=True))
    put_notes(studio, "Rolling Bass", bar=4, bars=4, notes=make_rolling_bass(4, octave_bounce=False))
    put_notes(
        studio,
        "Psy Drums",
        bar=4,
        bars=4,
        notes=make_psy_drums(4, with_clap=True, with_open_hat=False, snare_build_last_bar=True),
    )
    put_notes(studio, "FM Squelch", bar=4, bars=4, notes=make_fm_squelch(4, density=5))

    # --- SECTION B: Full-On Drop 1 (Bars 8-15) ---
    put_notes(studio, "Psy Kick", bar=8, bars=8, notes=make_four_on_floor_kick(8))
    put_notes(studio, "Rolling Bass", bar=8, bars=8, notes=make_rolling_bass(8, octave_bounce=False))
    put_notes(
        studio,
        "Psy Drums",
        bar=8,
        bars=8,
        notes=make_psy_drums(8, crash_start=True, with_clap=True, with_open_hat=True, with_zaps=True),
    )
    put_notes(studio, "Acid 303", bar=8, bars=8, notes=make_acid_303(8, high_energy=False))
    put_notes(studio, "FM Squelch", bar=8, bars=8, notes=make_fm_squelch(8, density=5))
    drone.loop(
        [["F2", "C3", "F3"], ["Gb2", "Db3", "F3"]],
        steps="x.......x.......",
        bar=8,
        bars=8,
        gate=0.95,
        volume=65,
    )

    # --- SECTION C: Psychedelic Acid Breakdown & Escalating Build (Bars 16-23) ---
    drone.loop(
        [["F2", "Gb2", "C3", "F3"], ["Eb2", "Bb2", "Db3", "F3"]],
        steps="x.......x.......",
        bar=16,
        bars=8,
        gate=0.98,
        volume=92,
    )
    put_notes(studio, "Psy Arp", bar=16, bars=8, notes=make_psy_arp(8))
    put_notes(studio, "Acid 303", bar=16, bars=8, notes=make_acid_303(8, high_energy=False))
    put_notes(studio, "FM Squelch", bar=20, bars=4, notes=make_fm_squelch(4, density=7))
    put_notes(studio, "Psy Kick", bar=22, bars=2, notes=make_four_on_floor_kick(2, drop_last_beat=True))
    put_notes(
        studio,
        "Psy Drums",
        bar=20,
        bars=4,
        notes=make_psy_drums(4, with_clap=False, with_open_hat=False, with_zaps=True, snare_build_last_bar=True),
    )

    # --- SECTION D: Peak Full-On Drop 2 (Bars 24-31) ---
    put_notes(studio, "Psy Kick", bar=24, bars=8, notes=make_four_on_floor_kick(8))
    put_notes(studio, "Rolling Bass", bar=24, bars=8, notes=make_rolling_bass(8, octave_bounce=True))
    put_notes(
        studio,
        "Psy Drums",
        bar=24,
        bars=8,
        notes=make_psy_drums(
            8,
            crash_start=True,
            with_clap=True,
            with_open_hat=True,
            with_ride=True,
            with_zaps=True,
        ),
    )
    put_notes(studio, "Acid 303", bar=24, bars=8, notes=make_acid_303(8, high_energy=True))
    put_notes(studio, "FM Squelch", bar=24, bars=8, notes=make_fm_squelch(8, density=7))
    put_notes(studio, "Psy Arp", bar=24, bars=8, notes=make_psy_arp(8))
    drone.loop(
        [["F2", "C3", "F3"], ["Gb2", "Db3", "F3"]],
        steps="x.......x.......",
        bar=24,
        bars=8,
        gate=0.95,
        volume=70,
    )

    result = {
        "bpm": bpm,
        "bars": 32,
        "tracks": len(studio.state()["tracks"]),
        "mixer_channels": len(studio.mixer()),
        "pdc": studio.pdc(),
    }

    if render_dir:
        os.makedirs(render_dir, exist_ok=True)
        result["consolidated"] = studio.consolidate(
            start_bar=0,
            bars=32,
            tail_seconds=1.0,
            name="Psytrance_142BPM_Mix",
            output_dir=render_dir,
        )

    if play:
        studio.play()

    return result


def main() -> None:
    parser = argparse.ArgumentParser(description="Build a 32-bar 142 BPM Full-On Psytrance track in OpenLoops Studio.")
    parser.add_argument("--socket", default=None, help="OpenLoops RPC socket name or path")
    parser.add_argument("--bpm", type=int, default=142, help="Tempo in BPM (default: 142)")
    parser.add_argument("--render", default="", help="Optional output directory to consolidate/bounce the 32-bar WAV mix")
    parser.add_argument("--no-play", action="store_true", help="Build the arrangement without starting playback")
    args = parser.parse_args()

    with Studio(socket_name=args.socket, timeout=60.0) as s:
        print("Connected:", s.ping())
        info = build_psytrance(s, bpm=args.bpm, render_dir=args.render, play=not args.no_play)
        print(
            f"Psytrance track ready! {info['bpm']} BPM | {info['bars']} bars | "
            f"{info['tracks']} tracks | {info['mixer_channels']} mixer channels"
        )
        if "consolidated" in info:
            print("Consolidated WAV:", info["consolidated"])


if __name__ == "__main__":
    main()
