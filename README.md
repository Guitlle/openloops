<p align="center">
  <img src="data/openloops-logo.svg" alt="OpenLoops Studio Logo" width="96" height="96" />
</p>

# OpenLoops Studio

[![OpenLoops Studio CI](https://github.com/Guitlle/openloops/actions/workflows/ci.yml/badge.svg)](https://github.com/Guitlle/openloops/actions/workflows/ci.yml)

**OpenLoops Studio** is a lean, modernized, open-source pattern-based Digital Audio Workstation forked from [LMMS](https://lmms.io) (`master` / post-`1.3.0-alpha.2`).

## Vision

OpenLoops aims to be a fast, modern, scriptable open-source evolution of LMMS's pattern-based and Piano Roll workflow:

1. **Lean Qt 6 / C++20 Core:** Strips ~70k+ LOC of legacy plugins, bundled LADSPA suites, Qt 5 compatibility, Wine/VST2 bridges, and redundant submodules from LMMS `master` so the core DAW stays fast to build and easy to refactor.
2. **Native CLAP Hosting & Content Manager:** Built-in CLAP instrument & effect hosting (`ClapInstrument`, `ClapEffect`) with lock-free RT event queues, sample-accurate automation, polyphonic note expressions, multi-bus sidechaining, and a manifest-driven **Content & Plugin Manager** (`Tools → Content & Plugin Manager...`) for starter SoundFonts and open CLAP plugins.
3. **Full-Graph DAG PDC, Sidechaining, Track Freeze & RT Safety:** Automatic full-graph Plugin Delay Compensation across Instruments, Track FX, Mixer DAG, and Aux 3/4 sidechain sends, lock-free RT PlayHandle retirement, `AsyncAudioJob` offline DSP bouncing, and non-destructive **Track Freeze / Bounce-in-Place** (`TrackFreezer`, track gear menu, RPC, and CLI).
4. **Rhythm & Groove Designer:** GarageBand-style 2D X/Y Feel Pad (`Tools → Rhythm & Groove Designer...`) with 5 starter styles (`house`, `hiphop`, `trap`, `rock`, `breakbeat`), live preview, swing, humanization, and bar-end fills writing editable MIDI clips.
5. **Scriptability & CLI (`openloops-rpc`, `openloops-cli`, Python SDK):** Local JSON-RPC 2.0 server, zero-dependency FoxDot-style Python live-coding SDK (`python/openloops.py`), and `openloops-cli` for direct terminal scripting and external AI/automation tooling — with zero AI or Python runtime bloat inside the C++ DAW binary.

## Curated Built-in Plugins (35)

* **Instruments (9):** `DrumRack` (16-Pad Multi-Sample Drum Machine with Starter Kits & Choke Groups), `AudioFileProcessor` (Sampler), `SlicerT` (Slicer), `TripleOscillator`, `Kicker`, `Sf2Player`, `Lb302`, `Monstro`, `ClapInstrument`
* **Effects & Meters (22):** `ParametricEq` (8-band Visual Parametric EQ), `Limiter` (4x True-Peak Lookahead Brickwall Limiter, Soft Clip / Warm Sat, PDC & ITU-R BS.1770 LUFS Meter), `SoftClipper` (1x–8x Oversampled 5-Curve Clipper & Tape/Tube Saturator), `StereoUtility` (Gain, Pan, Width, 24 dB/oct Mono-Bass, Allpass Widener, Phase, M/S & Correlation), `AutoFilter` (ZDF SVF Filter with Drive, LFO & Envelope Follower), `ChorusFlanger` (4-in-1 Chorus, Flanger, 6-Stage Phaser & 4-Tap Dimension Expander), `GrooveShaper` (Volume Ducking/Gate w/ Aux 3/4 Trigger & Half-Time / Tape Stop Time Shaper), `LoFiColor` (5-Module Retro Texture: Wobble, Vinyl/Tape Noise, Bit/SR Crush, Drive, Tone & Space), `NoiseGate` (Noise Gate & Expander with Hysteresis, SC HPF & Aux 3/4 External Sidechain), `TransientShaper` (Dual-Envelope Attack/Sustain Transient Processor), `Compressor` (with Aux 3/4 External Sidechain), `ReverbSC` (with Pre-Delay, Low-Cut, Width & Ducking), `Delay` (with Ping-Pong, Feedback HP/LP & Ducking), `Eq`, `LOMM`, `SlewDistortion`, `FrequencyShifter`, `Dispersion`, `PeakControllerEffect`, `Oscilloscope`, `SpectrumAnalyzer`, `ClapEffect`
* **I/O & Open Formats (4):** `MidiImport`, `MidiExport`, `Lv2Instrument`, `Lv2Effect`

## Building & Testing (Qt 6 + C++20)

Zero CMake flags are required for the lean Qt 6 build:

```bash
cmake -B build -G Ninja
cmake --build build
QT_QPA_PLATFORM=offscreen ctest --test-dir build/tests --output-on-failure
```

## CLI & Live Coding (`openloops-cli` / `python/openloops.py`)

With OpenLoops Studio running, control the session from any terminal or script (add `--json` on any command for machine-readable output):

```bash
./openloops-cli status
./openloops-cli bpm 126
./openloops-cli plugins
./openloops-cli track add Drums sf2player
./openloops-cli groove apply Drums hiphop --complexity 0.7 --intensity 0.8 --swing 0.25 --bars 4
./openloops-cli track add Bass sine_synth
./openloops-cli pattern Bass --notes F2,Ab2,Bb2,C3 --euclid 7,16
./openloops-cli set Bass gain=0.4
./openloops-cli track freeze Bass
./openloops-cli track unfreeze Bass
./openloops-cli mixer sidechain 1 2
./openloops-cli pdc --json
```

## Roadmap

* **`v0.1.0-alpha.1` (Released on `main`):** Lean Qt 6 fork, native **CLAP** host (lock-free RT queues, sample-accurate automation, polyphonic note expressions, multi-bus sidechaining), 8-band **Visual Parametric EQ** with off-RT-thread FFT spectrum, **Content & Plugin Manager**, **Rhythm & Groove Designer**, non-destructive **Track Freeze / Bounce-in-Place**, **`openloops-rpc` + `openloops-cli` + Python SDK**, full-graph **DAG PDC**, RT-safe `PlayHandle` retirement, and **`AsyncAudioJob`** bounce seam (16/16 CTest suites green, 0 compiler warnings).
* **`v0.1.0-alpha.2`:** VST3 host adapter, Clang `-DWANT_RTSAN=ON` CI verification, and GPU-accelerated Piano Roll / waveform polish.
* **`v0.2.0-alpha.1`:** Self-contained `.olp` project bundles, lock-free Playlist audio recording, and modern Piano Roll workflow upgrades.

## License & Attribution

OpenLoops Studio is forked from **LMMS** (Copyright © 2008–2026 LMMS Developers) and is licensed under the **GNU General Public License v2.0 or later** (see `LICENSE.txt`), compatible with GPL-3.0. LMMS maintainers and contributors are warmly welcome to cherry-pick any fixes, engine improvements, or plugins from OpenLoops Studio back upstream.
