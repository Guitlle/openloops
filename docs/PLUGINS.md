# OpenLoops Studio — Built-in Plugin Reference (41+ Built-in Plugins)

OpenLoops Studio ships with **41+ lean, curated built-in plugins** (12 Instruments, 27 Effects & Meters, 4 I/O & Open Formats) engineered for zero audio-thread allocations, zero locks in DSP loops, and small binary footprints.

---

## Quick Overview

| Category | Plugins |
| :--- | :--- |
| **Instruments (12)** | `WaveForge`, `MultiSampler`, `DrumRack`, `AudioFileProcessor`, `SlicerT`, `TripleOscillator`, `Kicker`, `Sf2Player`, `Lb302`, `Monstro`, `ClapInstrument`, `Vst3Instrument` |
| **Dynamics (6)** | `Limiter`, `Compressor`, `NoiseGate`, `DeEsser`, `TransientShaper`, `LOMM` |
| **EQ & Filters (3)** | `ParametricEq`, `AutoFilter`, `Eq` |
| **Saturation & Lo-Fi (3)** | `SoftClipper`, `LoFiColor`, `SlewDistortion` |
| **Time, Space & Modulation (6)** | `Vocoder`, `ReverbSC`, `Delay`, `ChorusFlanger`, `FrequencyShifter`, `Dispersion` |
| **Stereo, Rhythm & Control (4)** | `StereoStage`, `StereoUtility`, `GrooveShaper`, `PeakControllerEffect` |
| **Meters, Tuner & Open Hosts (9)** | `Tuner`, `Oscilloscope`, `SpectrumAnalyzer`, `ClapEffect`, `Vst3Effect`, `Lv2Instrument`, `Lv2Effect`, `MidiImport`, `MidiExport` |

---

## Instruments

### `WaveForge` — Flagship Dual-Engine Wavetable, Granular & Linear Sampler Synthesizer
![WaveForge UI](images/waveforge-ui.png)
* **Dual-Engine Oscillators (OSC A & OSC B):** Switch each oscillator independently between:
  * **`WT` (Band-Limited Wavetable):** Mip-mapped wavetables with real-time phase/spectral warp (`Bend`, `Asym`, `Sync`, `PWM`, `Wavefold`, `Quantize`), cross-osc FM (`Osc B → Osc A`), Ring/AM modulation, drag-and-drop `.wav` wavetable slicing, and an interactive **Harmonic Partial Bar Editor**.
  * **`GRN` (Granular Synthesis):** Polyphonic cloud granular engine with factory sample picker, automatic YIN root-pitch detection, density/size/position/jitter/spray controls, and smooth Hann-windowed wrap handling.
  * **`SMP` (Linear Sampler & Vinyl Scrub):** Direct sample playback with directional/scrubbed playhead (`Pos` dynamics, loop/one-shot/reverse), up to `200%` osc level, and dedicated **`SAMPLE`** tab featuring horizontal zoom, start/end trim handles, audible preview, **`+24 dB` slice gain**, and 1-click **Auto-Normalize**.
* **Sub, Noise & True Stereo Unison:** Clean Sub oscillator (with Direct Out / Filter Bypass), Noise/Attack transient layer, and 1–8 voice stereo unison per oscillator (`Detune`, `Spread`, `Blend`, `Phase Random`).
* **Per-Voice Modulation & Wave Sequencer:** 3 per-voice Envelopes (`Amp` + 2 curved Mod Envs), 2 per-voice LFOs (`Retrig`/`Free`, tempo-sync, S&H), Compact Mod Matrix (Velocity, Keytrack, Mod Wheel, Aftertouch, Envs, LFOs, 4 Named Macros), **2D Morph Pad** (automatable `X`/`Y`), and a **Wave Sequencer** supporting both discrete bars and **Breakpoint Spline (MSEG) Curve** mode.
* **Expressive Filter & Microtuning:** Multimode ZDF filter (`LP12/24`, `BP`, `HP`, `Notch`) plus `Comb +/-` and `Vowel Formant`, pre/post Drive (`Soft`, `Tube`, `Fold`), Mono/Legato/Glide + configurable Pitch Bend Range, and built-in + **Scala `.scl` Microtuning**.
* **66 Factory Presets:** Covers Contemporary DnB / Psytrance / Dubstep, Reimagined Classics, Cory Henry B3/Lingus & Jacob Collier Djesse harmonies, Jordan Rudess high-gain solo leads (`51–54`), Aphex Twin (`55–60`, with `LoFiColor` & Syro `.scl`), Granular (`43–50`), and Linear Sampler / Vinyl Scrub (`61–66`).

### `MultiSampler` — Native SFZ & Low-Latency Acoustic E-Drum Instrument
![MultiSampler DrumKit](images/multisampler-drumkit.png)
* **SFZ Engine:** Loads open-licensed studio SFZ libraries (Velocity Layers, Round-Robin groups, choke/exclusive groups, FLAC/WAV streaming) — install starter libraries like **AVL Drumkits** and **jRhodes** in 1 click from the **Content Manager**.
* **Interactive Zone Map Editor & SFZ Export:** Inspect, edit key/velocity ranges, audition zones, and export custom `.sfz` instruments directly from the Qt 6 UI.
* **Plug-and-Play E-Drum Mode:** Hardened low-latency MIDI path for connecting electronic drum kits directly.

### `DrumRack` — 8-Bank (128-Pad) Drum Machine & Breakbeat Slicer {#drumrack}
* **Architecture:** `IsSingleStreamed` 32-voice polyphonic sampler with lock-free trigger queue, wait-free sample buffer swapping, and cubic Hermite pitch resampling.
* **MIDI Mapping:** 16 pads mapped sequentially starting at **Base MIDI Note** (default `36` = GM `C2`–`D#3`, configurable `0–112`). Pads are laid out in classic bottom-to-top 4×4 order (Pads 01–04 on bottom row, Pads 13–16 on top row).
* **Factory Starter Kits (1-click in header):**
  * **Electronic** (`kick01`, `rim01`, `snare_electro01`, `clap01`, hats, toms, crash, ride, zap)
  * **Acoustic** (`bassdrum_acoustic01`, `sidestick01`, `snare_acoustic01`, acoustic hats/toms/cymbals)
  * **Hip-Hop / Lo-Fi** (`kick_hiphop01`, `nasty_rim01`, `snare_hiphop01`, `snare_muffled01`, shakers, hats)
* **Per-Pad Controls:**
  * **Vol** (`-48..+12 dB`), **Pan** (`-1..+1`, constant-power), **Pitch** (`-24..+24 st`), **Decay** (`20–5000 ms`, logarithmic; `5000 ms` plays full one-shot; lower values hold 5 ms for transient punch then decay smoothly).
  * **Per-Pad Mixer FX Channel Routing:** Route any individual pad directly to its own Mixer Channel (`0 = Track`, `1..N = Mixer Channel`) so Kick, Snare, and Hats can use independent EQ, compression, and sidechain sends from a single `DrumRack`.
  * **8 Banks (128 Pads) & `</>` Mnemonics:** Paginated across **Banks A–H** (`16` pads per bank) with unique per-pad `</>` tokens (`bd`, `sd`, `ch`, `oh`, `cp`, `b1..h16`, plus custom tokens) for Pattern Live-Coding and Groove Designer.
  * **Pad Sampler & Breakbeat Slicer:** Draggable **Start/End** waveform trim, **`REV`** reverse, **`GATE`** vs One-Shot, **`ATK`**, bipolar LP/HP **`FILT`**, right-click Copy/Paste/Swap, and one-click **Slice Breakbeat Into Bank** (beat-locked 16-slice chop for classic Jungle/DnB).
  * **Choke Group** (`Off`, `Group 1–4`): Triggering any pad in a choke group fades out active voices in the same group over 3 ms (zero clicks). Starter kits pre-assign Closed Hat (07), Pedal Hat (09), and Open Hat (11) to `Group 1`.
  * **Mute** toggle, **Load...** / **Clear** / **Hit** buttons, plus drag-and-drop audio files directly onto any pad (from OS file manager or OpenLoops File Browser).
  * **Velocity audition:** Clicking higher on a pad auditions louder; double-clicking opens the file picker.
* **Global Controls:** **Master Gain** (`-24..+12 dB`), **Base Note** (`0–112`).

### Other Built-in Instruments
* **`AudioFileProcessor`** — Single-sample chromatic sampler with loop points, start/end trim, and reverse.
* **`SlicerT`** — Spectral-flux transient loop slicer mapped chromatically across keys with tempo sync, cosine fade-out, deep horizontal zoom, panning, and interactive minimap for long songs/loops.
* **`TripleOscillator`** — Classic 3-oscillator subtractive/FM/PM/AM synthesizer.
* **`Kicker`** — Pitch-envelope percussive kick & sub-bass synthesizer.
* **`Sf2Player`** — SoundFont2 (`.sf2` / `.sf3`) player powered by FluidSynth.
* **`Lb302`** — Monophonic acid bassline synthesizer with slide, accent, and 2-pole/3-pole resonant filter.
* **`Monstro`** — 3-oscillator modular synthesizer with modulation matrix.
* **`ClapInstrument`** — Native CLAP instrument host with sample-accurate automation, O(active) parameter sync, polyphonic note expressions, non-destructive **`CLAP_EVENT_PARAM_MOD`** modulation forwarding, FTZ/DAZ denormal protection, and a built-in searchable preset selector (`CLAP_PRESET_DISCOVERY` + `CLAP_EXT_PRESET_LOAD` + `.clapstate`).
* **`Vst3Instrument`** *(Linux)* — Native Linux VST3 instrument host with crash-isolated plugin scanning (`openloops-vst3-scanner`), non-blocking RT event/param queues, FTZ/DAZ denormal protection, `IMidiMapping` CC/pitch-bend support, embedded X11 / floating XWayland native `IPlugView` GUI hosting, and searchable `Vst3PresetBar`.

---

## Dynamics Effects

### `Limiter` — True-Peak Lookahead Brickwall Limiter & LUFS Meter
* **PDC Latency:** Automatically reports lookahead + oversampling latency (`latencySamples()`) to OpenLoops' full-graph DAG PDC.
* **DSP Highlights:** `O(1)` monotonic-deque sliding-window peak lookahead, 4× `hiir` SSE2 True-Peak oversampling, dual-stage Auto-Release, and ITU-R BS.1770 Momentary/Short-Term/Integrated LUFS + True-Peak metering with scrolling GR/LUFS graph.
* **Parameters:**
  * **Input Gain** (`-12..+24 dB`, default `0 dB`)
  * **Ceiling** (`-24..0 dB`, default `-0.3 dB`)
  * **Release** (`5–1000 ms`, default `80 ms`)
  * **Lookahead** (`0–10 ms`, default `2.0 ms`)
  * **Mode** (`Transparent`, `Soft Clip`, `Warm Sat`)
  * **Auto Release** (`On`/`Off`, default `On`)
  * **True Peak (4x)** (`On`/`Off`, default `On`)

### `Compressor` — Full-Featured Dynamics Processor *(Upgraded with Aux 3/4 Sidechain)*
* **Aux 3/4 External Sidechain:** Enable **`EXT SC 3/4`** in the sidechain section to drive gain reduction from another mixer channel routed via Aux 3/4 sidechain send (`openloops-cli mixer sidechain <src> <dst>`). The external key passes through the Compressor's Tilt EQ, Mid/Side, Peak/RMS, Lookahead, and Stereo Link stages. Default is `Off` for 100% backward compatibility with older projects.
* **Key Controls:** Threshold (`-60..0 dB`), Ratio (`1:1–20:1`), Attack (`0.005–250 ms`), Release (`1–2500 ms`), Auto Attack/Release, Knee (`0–96 dB`), Hold (`0–500 ms`), Range, RMS/Peak mode, Feedback mode, 20 ms Lookahead, Tilt EQ, Left/Right or Mid/Side processing, Stereo Link modes, Auto Makeup, Delta Audition, and Parallel Mix (`0–100%`).

### `NoiseGate` — Noise Gate & Downward Expander
* **Aux 3/4 External Sidechain:** Supported via **`External Sidechain (Aux 3/4)`** toggle.
* **Parameters:**
  * **Threshold** (`-80..0 dB`, default `-36 dB`), **Hysteresis** (`0–12 dB`, default `4 dB`)
  * **Floor** (`-80..0 dB`, default `-60 dB`), **Ratio** (`1:1–20:1`, default `20:1`)
  * **Attack** (`0.1–50 ms`), **Hold** (`0–500 ms`), **Release** (`10–1000 ms`)
  * **SC HPF** (`20–500 Hz`, default `80 Hz`) to prevent low-end rumble from falsely opening the gate.

### `DeEsser` — Zero-Latency Split-Band & Wide-Band Vocal De-Esser
* Controls harsh vocal sibilance (`S`/`T`/`SH`) with zero lookahead latency.
* **Modes:** **Split-Band** (attenuates only the sibilant frequency band while preserving warmth) and **Wide-Band** (transparently ducks full signal on sibilance bursts).
* **Parameters:** **Frequency** (`2–12 kHz`), **Threshold**, **Range**, **Attack / Release**, and **Listen / Sibilance Audition** to solo the detector band.

### `TransientShaper` — Dual-Envelope Attack/Sustain Processor
* Shapes punch and room/tail energy independently of signal level (ideal for drums, acoustic guitars, and synth plucks).
* **Parameters:**
  * **Attack** (`-100..+100%`), **Sustain** (`-100..+100%`)
  * **Attack Speed** (`2–40 ms`, default `12 ms`), **Release** (`30–500 ms`, default `160 ms`)
  * **Output Gain** (`-12..+12 dB`), **Soft Clip** safety limiter toggle (default `On`).

### `LOMM (OTT)` — Multiband Upward/Downward Compressor
* Classic 3-band OTT-style upward/downward dynamics processor for aggressive sound design and bus energy (searchable as `LOMM` or `OTT`, CLI key `lomm` / `ott`).
* **9 Built-in Factory Presets** (selectable in the bottom Preset bar or scriptable via `Preset` parameter `0..8`):
  * `0` **Classic OTT (Default)**, `1` **Subtle Glue (25% OTT)**, `2` **Hyper-Crisp Synth / Lead**, `3` **Tight Sub & Rolling Bass**, `4` **Punchy Drum Bus**, `5` **Vocal Presence & Air**, `6` **Mid/Side Wide Enhancer**, `7` **Upward-Only Exciter**, `8` **Clean Slate (Init)**.

---

## EQ & Filters

### `ParametricEq` — 8-Band Dynamic & Mid/Side Visual Parametric EQ
* **8 freely assignable bands** (Bell, Low Shelf, High Shelf, High Pass, Low Pass, Notch, Band Pass, and **Tilt Shelf**) with **12 / 24 / 36 / 48 dB/oct** slopes and interactive vector response curves.
* **Per-Band Dynamic EQ:** Independent sidechain detector per band with **Range** (`-18..+18 dB` downward compression or upward expansion), **Threshold** (`-60..0 dB`), **Speed** (`Fast / Medium / Slow`), live animated dynamic gain ribbons on the graph, and a real-time dB reduction/expansion meter (`Shift+Wheel` on any node adjusts Dynamic Range directly).
* **Per-Band Stereo Placement:** Route any band to **Stereo**, **Mid**, **Side**, **Left**, or **Right** (with `M`/`S`/`L`/`R` node badges and a dashed violet Side composite curve).
* **Resonance Hunter (Solo Audition):** Hold `Alt+Drag` on any node — or toggle **Solo** — to audition only that band's isolated frequency slice while sweeping.
* **Musical Pitch Ruler & Note Snap:** Bottom piano/octave strip (`C1..C9`), live nearest-note readout (`260.0 Hz · C4`), and `♪` Note-Snap (`Ctrl+Drag`) to lock frequencies to exact chromatic semitones.
* **Modern Mixing Polish:** Global **Scale** (`-100..200%`, including full curve inversion), loudness-matched **Auto-Gain**, and an off-RT-thread Pre/Post FFT analyzer with **4.5 dB/oct Pink Tilt**, **Peak Hold**, and **Freeze**.
* Performance-optimized: bands start disabled by default and flat static bands auto-bypass cleanly; legacy LMMS `Eq` remains available separately for classic presets and `.mmpz` compatibility.

![OpenLoops Dynamic Visual Parametric EQ](images/parametric_eq.png)

### `AutoFilter` — Resonant ZDF SVF with Drive, LFO & Envelope Follower
* Zero-Delay-Feedback State Variable Filter for warm analog sweeps, auto-wah, and rhythmic filter modulation.
* **Parameters:**
  * **Filter Type** (6 modes: LP12, LP24, HP12, HP24, BP, Notch)
  * **Cutoff** (`20–20000 Hz`, default `2000 Hz`), **Resonance** (`0–98%`), **Drive** (`0–24 dB`)
  * **LFO Rate** (`0.05–20 Hz`), **LFO Depth** (`-100..+100%`), **LFO Shape** (`Sine`, `Triangle`, `Saw`, `Square`)
  * **Env Depth** (`-100..+100%`) — bidirectional envelope follower for classic upward or inverted auto-wah.

### `Eq` — 8-Band Classic Graphic/Parametric EQ
* Compact fixed-band EQ with built-in input/output faders and spectrum display.

---

## Saturation & Lo-Fi Color

### `SoftClipper` — Oversampled 8-Curve Clipper & Saturator
* **DSP Highlights:** Selectable **1× / 2× / 4× / 8×** `hiir` SSE2 halfband oversampling (default 2×) eliminates aliasing on aggressive drum bus clipping, with post-clip DC blocker and guaranteed ceiling clamp. Includes live transfer-curve + clipped-waveform visualizer.
* **Airwindows Character Modes (MIT, by Chris Johnson):** Adds **`PurestDrive`** (slew-sensitive sine harmonic warmth), **`Mackity`** (90s console preamp overdrive with pre/post filtering), and **`ClipOnly2`** (slew-smoothing mastering peak clipper) alongside the 5 core waveshapers.
* **Parameters:**
  * **Drive** (`-12..+24 dB`), **Ceiling** (`-24..0 dB`, default `-0.1 dB`)
  * **Curve** (8 shapes: `Soft (Tanh)`, `Hard Brickwall`, `Cubic`, `Tube (Asym)`, `Analog Tape`, `PurestDrive (Airwindows)`, `Mackity Crunch (Airwindows)`, `ClipOnly2 (Airwindows)`), **Knee** (`0–1`)
  * **Oversampling** (`1x`, `2x`, `4x`, `8x`), **Output Gain** (`-24..+12 dB`), **Auto Gain**, **Mix** (`0–100%`).

### `LoFiColor` — 5-Module Retro Texture Processor
* All-in-one vintage tape, vinyl, and retro sampler texture effect with **5 one-click presets** (`Warm Tape`, `Dusty Vinyl`, `8-Bit Sampler`, `VHS Dream`, `Telephone`) and per-module signal flow:
  1. **Wobble:** **Wobble** (`0–100%`), **Wobble Rate** (`0.2–8.0 Hz`), **Flutter** (`0–100%`) pitch instability.
  2. **Noise:** **Vinyl / Tape Noise** (`0–100%`) with **Noise Follow** (`On`/`Off`) envelope gate so noise stays completely silent when no audio is playing.
  3. **Crush:** **Bit Depth** (`2–16 bit`) and **Downsample** (`1×–32×` sample-and-hold decimation).
  4. **Drive:** **Drive** (`0–100%`) asymmetric analog warmth with DC blocker.
  5. **Tone & Space:** **High-Pass** (`20–2000 Hz`), **Low-Pass** (`800–20000 Hz`), **Space** (`0–100%` vintage room), **Mix** (`0–100%`), and **Output Gain** (`-18..+12 dB`).

### `Ps1Spu` — PlayStation 1 SPU Hardware Texture & Reverb {#ps1-spu}
* Faithful emulation of the Sony PS1 SPU audio chip for 90s Jungle/DnB, Liquid, and atmospheric game soundtracks (*Gran Turismo*, *Wipeout*, *Ape Escape*, *Silent Hill*):
  * **Gaussian Resampler (`8–44.1 kHz`):** 4-point SPU Gaussian interpolation for warm, non-harsh vintage rolloff (unlike brittle zero-order hold).
  * **4-Bit Predictive ADPCM Grit:** Authentic PS1 BRR block quantization crunch (`0–100%`).
  * **22.05 kHz Half-Rate SPU Hardware Reverb:** 6 classic console modes (`Off`, `Room`, `Studio`, `Hall`, `SpaceEcho`, `Delay`) with **Depth**, **Feedback**, and **Phase Wide** stereo inversion, plus 6 built-in presets.

### `SlewDistortion` — Slew-Rate Limiting Distortion
* High-frequency slew-rate clipping for gritty analog-op-amp overdrive.

---

## Time, Space & Modulation

### `Vocoder` — 32-Band Spectral Vocoder & Harmonizer
![Vocoder UI](images/vocoder-ui.png)
* **Carrier & Modulator Routing:** Use the built-in **Internal Carrier Synth** (polyphonic saw/pulse/noise + one-click **Maj9 / Min9** jazz chord voicings) or send any external synth/instrument via **Aux 3/4** sidechain routing (`Track → Aux 3/4`) to vocode vocals, drums, or guitars.
* **Controls:** Selectable band bank (16/32 bands), **Formant Shift**, **Attack / Release**, **Unvoiced Sibilance**, **Dry/Wet**, live YIN pitch-tracking readout, and real-time spectral band visualizer.

### `Delay` — Modernized Studio Stereo / Dual L/R / Ping-Pong Delay
* **Sync & Timing:** Tempo-syncable **Delay Time** with **Straight, Dotted, and Triplet** divisions, independent **Dual L/R** timing, **Ping-Pong** cross-feedback, and an interactive dark Qt 6 **Tap Visualizer**.
* **Character & Shaping:** Selectable **Digital / Tape / BBD** character modes, calibrated stereo LFO modulation, **HP** (`20–2000 Hz`) & **LP** (`500–20000 Hz`) feedback damping, **Ducking** (`0–100%`), and **12 Studio Presets**.

### `ReverbSC` — Multi-Mode Studio Reverb *(Sean Costello FDN + Airwindows MIT)*
* **4 Selectable Reverb Engines** (all sharing Pre-Delay, DC Block, Low-Cut HPF, Stereo Width, and Input Ducking; defaults to `Classic FDN` for 100% backward compatibility):
  * **Classic FDN (Costello):** Lush 8-delay Feedback Delay Network reverb by Sean Costello.
  * **Galactic (Airwindows, MIT):** 12-delay Householder ambient/space reverb with quadrature stereo vibrato by Chris Johnson.
  * **Plate A (Airwindows, MIT):** Vintage EMT-style 5×5 Householder studio plate reverb with early-reflection allpass diffusion by Chris Johnson.
  * **ClearCoat (Airwindows, MIT):** Crisp 16-delay 4×4 Householder studio room/hall ambience with SubTight low-end control by Chris Johnson.
* **Core Controls (top row):** **Mode**, **Input** (`-60..+15 dB`), **Size** (`0–1`), **Color** (`100–15000 Hz` tone damping), **Output** (`-60..+15 dB`).
* **Shaping Controls (bottom row):**
  * **Pre-Dly** (`0–150 ms`, default `0 ms`): Separates dry transients from reverb bloom.
  * **LowCut** (`20–800 Hz`, default `20 Hz`): 12 dB/oct Butterworth high-pass filter on the wet reverb tail.
  * **Width** (`0–200%`, default `100%`): Mid/Side stereo width (`0%` = pure mono reverb, `200%` = extra-wide).
  * **Duck** (`0–100%`, default `0%`): Smoothly ducks the reverb wash under the dry signal.

### `ChorusFlanger` — 4-in-1 Modulation & Dimension Suite
* **Modes:** `Chorus`, `Flanger`, `6-Stage Phaser`, and `4-Tap Dimension Expander`.
* **Parameters:** **Rate** (`0.05–10 Hz`), **Depth** (`0–100%`), **Feedback / Size** (`-95..+95%`), **Stereo Spread** (`0–180°`), **Tone** (`800–20000 Hz` wet LP damping), **Mix** (`0–100%`). Uses cubic Hermite delay interpolation for artifact-free modulation.

### `FrequencyShifter` & `Dispersion`
* **`FrequencyShifter`** — Linear Hz frequency shifting (Hilbert transform) for metallic percussion and stereo detune effects.
* **`Dispersion`** — Cascaded allpass phase disperser for punchy laser-style transient smearing and bass design.

---

## Stereo, Rhythm & Control

### `StereoStage` — Flagship 4-Band LR4 Imager, Stereoizer & 2D Stage Panner
![StereoStage UI](images/stereostage-ui.png)
* **4-Band Linkwitz-Riley (LR4) Multiband Imager:** Independently widen or narrow Sub/Low, Low-Mid, High-Mid, and Air bands with zero crossover phase ripple.
* **Modern Stereoizer & 2D Stage Panner:** Mono-compatible decorrelation widener plus an interactive **2D Stage Panner** (Left/Right + Front/Depth positioning) with live vectorscope/correlation readout.

### `StereoUtility` — Gain Staging, Mono-Bass & Correlation Utility
* Essential mix-prep utility for every channel or master bus.
* **Parameters:**
  * **Gain** (`-60..+24 dB`), **Pan** (`-100..+100%`), **Stereo Width** (`0–200%`)
  * **Mono Bass** (`0–500 Hz`): 24 dB/oct Side high-pass filter that centers low frequencies without collapsing highs.
  * **Stereo Widener** (`0–100%`): Mono-compatible 4-stage allpass decorrelation widener (collapses cleanly to mono).
  * **Invert L**, **Invert R**, **Swap L/R**, **Mute**, **Listen Mode** (`Stereo`, `Mono`, `Mid`, `Side`), and live correlation meter.

### `GrooveShaper` — Volume Ducking/Gate & Time Shaper
* **Aux 3/4 Trigger:** Optional **Sidechain Trigger** resets the volume shaper envelope whenever an Aux 3/4 kick/key pulse arrives.
* **Volume Shaper:** Drawable 16-node curve synced to host BPM (`1/4`, `1/2`, `1 Bar`, `2 Bars`) with one-click presets (`Sidechain Pump`, `Tight Duck`, `Trance Gate`, `Ramp Up`, `Flat`), **Volume Depth** (`0–100%`), and **Smooth** (`0.5–30 ms`).
* **Time Shaper (6 modes):** `Off`, `Half-Time` (0.5× pitch/speed drop), `Tape Stop`, `Reverse`, `Stutter`, `Scratch` with independent **Time Mix** (`0–100%`).

### `PeakControllerEffect`
* Extracts an audio channel's amplitude envelope as an internal controller signal for modulating any automatable parameter across the project.

---

## Meters, Tuner, I/O & Open Plugin Formats

* **`Tuner`** — Zero-latency real-time chromatic YIN pitch tuner with analog needle + cents readout, configurable A4 calibration (`415–465 Hz`), and silent mute-while-tuning switch.
* **`Oscilloscope`** — Real-time stereo waveform visualizer.
* **`SpectrumAnalyzer`** — Real-time FFT frequency analyzer.
* **`ClapEffect`** — Native CLAP audio effect host with full-graph PDC, multi-bus Aux 3/4 sidechain support, and a built-in searchable preset selector (`CLAP_PRESET_DISCOVERY` + `CLAP_EXT_PRESET_LOAD` + universal `.clapstate` user presets).
* **`Vst3Effect`** *(Linux)* — Native Linux VST3 audio effect host supporting single- and split-component plugins, full-graph PDC latency reporting, embedded X11 / floating XWayland `IPlugView` GUI hosting, fallback parameter knob grid, and searchable `Vst3PresetBar` (factory programs + `.vstpreset` files).
* **`Lv2Instrument` / `Lv2Effect`** — Open-standard LV2 instrument and effect hosting via `lilv`.
* **`MidiImport` / `MidiExport`** — Standard MIDI file (`.mid`) import and export.
