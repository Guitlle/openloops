# WaveForge Synthesizer — Complete Sound Design Guide

**WaveForge** is OpenLoops Studio's flagship dual-engine synthesizer combining **Band-Limited Wavetables**, **Dual Granular Clouds**, **Linear Sample Playback**, a **2D Morph Pad**, an **8-Step Breakpoint Wave Sequencer**, a **Multi-Mode ZDF Filter**, and an **8-Slot Per-Voice Mod Matrix** with **4 Performance Macros**.

---

## Oscillators (OSC A & OSC B) {#oscillators}

Each oscillator can switch independently between three engines:
- **WT (Wavetable):** Scans smoothly across 6 factory banks (*Basic Morph, Analog Warm, Vocal Formants, FM Glass, Acid Growl, Chiptune Retro*) or any custom WAV/harmonic table.
- **GRN (Granular):** Spawns overlapping stereo micro-grains from bundled acoustic/percussion samples or your own audio files.
- **SMP (Linear Sampler):** Plays samples cleanly without graininess in *1-Shot, Loop, Ping-Pong, Reverse,* or *Scrub* mode (great for vinyl scratches, velocity-mapped acoustic attacks, and melodic slicing).

### Key Oscillator Knobs Explained
| Knob | What You Hear When You Turn It |
|---|---|
| **POS** | Scans through the wavetable frames (WT), sets the grain playhead position (GRN), or sets the sample start/scrub position (SMP). |
| **WARP** | Applies the selected phase/spectral warp mode to bend, fold, or FM-modulate the waveform. |
| **Warp Modes** | **PWM** (pulse width hollowing), **Bend** (stretches wave symmetry), **Sync** (hard-sync screaming overtones), **Fold** (West-Coast wavefolder grit), **Formant** (vowel resonance), **FM B→A** (OSC B frequency-modulates OSC A for bells/growls), **RM B→A** (ring-mod metallic/VCS3 tones), **Asym** (warm even-harmonic asymmetry), **Quant** (retro bit-stepped crunch). |
| **UNISON / DETUNE** | Stacks up to 7 detuned copies of the oscillator for huge Supersaws, Reeses, and pads. |
| **SPREAD** | Pans unison voices across the stereo field (`0%` = mono punch, `100%` = wide stereo). |
| **BLEND** | Balances the center voice against the detuned side voices (lower = stronger center fundamental). |
| **PH RND** | Randomizes oscillator start phase on each note. Keep at **`0%`** for tight, phase-locked Psytrance/808 basses; raise to **`100%`** for lush pads and supersaws. |
| **EDGE (GRN)** | Shapes the grain window softness (`0%` = smooth Hann bell; `100%` = harder flat-top Tukey window that preserves punch & transient body). |
| **Sample Zoom / Pitch / Gain** | Click the waveform display to open the zoomable sample slice view with draggable Start/End trim, fine pitch shift, and gain trim. |

---

## Filter, Drive & KeyTrack {#filter}

WaveForge uses a Zero-Delay Feedback (ZDF) filter with 9 modes: **LP12, LP24, HP12, HP24, BP12, Notch, Formant, Comb+, Comb-**.

| Knob | What You Hear When You Turn It |
|---|---|
| **CUTOFF** | Main brightness/tone frequency (`20 Hz – 20 kHz`). |
| **RES** | Boosts frequencies right at the cutoff point (acid squelch, metallic comb ringing, vocal formant bite). |
| **DRIVE & PRE/POST** | Adds saturation (*Soft*, *Tube*, or *Fold*). **PRE** drives into the filter for warm analog compression; **POST** drives after the filter for aggressive modern neuro/dubstep distortion. |
| **KEYTRK** | Tracks the filter cutoff to the MIDI note you play, pivoted around **C4** (`100%` = cutoff doubles every octave — essential for playable pitched noise and resonant Comb+ melodies). |
| **ENV AMT** | How much **Env 2 (Mod Env)** pushes the filter cutoff open on each note attack (positive = bright pluck/acid; negative = inverted swell). |
| **SUB / NOISE BYPASS** | Routes the Sub oscillator or Noise generator *around* the filter directly to the output for clean, chest-rattling low end under heavily filtered mids. |

---

## 2D Morph Pad & Wave Sequencer {#morph}

- **Morph X / Y Pad:** Simultaneously blends OSC A/B positions, crossfade balance, and warp/filter offsets in one 2D gesture.
- **Wave Sequencer (`WSEQ`):** An 8-step tempo-synced pattern or continuous **Breakpoint Curve** that can animate `OSC A+B Pos`, `OSC A Pos`, `Morph X`, or `Filter Cutoff` — ideal for rhythmic psytrance grids, vinyl breakbeat scrubbing, and Wavestation-style evolving pads.

---

## Per-Voice Mod Matrix & Macros {#mod-matrix}

WaveForge has **8 per-voice modulation slots** (`Source → Destination` with bipolar `-100% to +100%` depth) plus **4 named Performance Macros (`M1`–`M4`)**.

- **Sources:** `Env 1 (Amp)`, `Env 2 (Mod)`, `Env 3`, `LFO 1`, `LFO 2`, `Velocity`, `Keytrack`, `ModWheel (CC1)`, `Aftertouch`, `Macro 1–4`, `MW×LFO1` (classic mod-wheel vibrato!), `AT×LFO1`.
- **Destinations:** `A Pos`, `B Pos`, `A Warp`, `B Warp`, `Pitch`, `A Ptch`, `B Ptch`, `Cutoff`, `Res`, `Drive`, `Detune`, `Mrph X`, `Mrph Y`, `Pan`, `Level`, `Noise`, `Sub`, **`LFO1 R`**, and **`LFO2 R`**.
- **Pro Tip — Modular LFO Rate Modulation:** Route **`LFO 2 → LFO1 R`** for organic accelerating/decelerating neuro wobbles, **`Env 3 → LFO1 R`** for ratcheting club risers, or **`Macro 1 → LFO1 R`** for a live wobble-speed knob!

---

## 36 Flagship Macro-Driven Presets {#presets}

Every factory preset has **all 4 Macros (`M1`–`M4`) named and wired** so turning `M1` smoothly morphs the patch into a second character:

- **Utility & Basses (`01–06`, `25–26`, `35`):** *Init Wavetable, Infected Mushroom Psy Bass, Noisia Neuro Reese & Sub, Riddim & Dubstep Monster, Classic 303 & UKG Bass, Funk Slap Bass & Sub, Metro 808 Sub & Glide, Deep House & M1 Organ Bass, Herbie Chameleon Funk Synth*.
- **Leads, Arps & Solos (`07–11`, `27`, `29`, `34`):** *Infected Mushroom FM Grid & Zaps, Jordan Rudess Liquid Shred, Cory Henry Lingus Moog, Aphex Twin Acid & Comb Pluck, Rave Hoover & Chiptune Lead, Deadmau5 Supersaw & Pluck, Daft Punk Techno Rolling Arp, Giorgio Moroder Phased Sequence*.
- **Keys, Organs & Plucks (`12–15`, `28`, `30`, `36`):** *Felt Piano & Analog Silk, Hammond B3 & Prog Shred Organ, DX7 Crystal Rhodes & Bell, Steel & Pizzicato Hybrid Pluck, Boards of Canada Tape Poly, Afro Marimba & Kalimba Mallet, Chick Corea Suitcase Rhodes*.
- **Pads, Brass, Strings & Sound Design (`16–24`, `31–33`):** *Aphex SAW II Tape Pad, LTJ Bukem PS1 Juno Pad, Jacob Collier Djesse Choir, Vangelis Blade Runner Brass, Cinematic Strings & Violin Halo, Celestial Bell & Chime Cloud, Glitch Break & Vinyl Scrubber, Foghorn & DnB Brass Stab, Color Bass Melodic Chord, Hans Zimmer Dark Drone & Braam, Club Riser/Sweep & Psy FX, Pink Floyd Machine VCS3 Drone*.
