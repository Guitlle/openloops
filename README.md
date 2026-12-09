<p align="center">
  <img src="data/openloops-logo.svg" alt="OpenLoops Studio Logo" width="96" height="96" />
</p>

# OpenLoops Studio

[![OpenLoops Studio CI](https://github.com/Guitlle/openloops/actions/workflows/ci.yml/badge.svg)](https://github.com/Guitlle/openloops/actions/workflows/ci.yml)

**OpenLoops Studio** is a lean, modernized, open-source pattern-based Digital Audio Workstation forked from [LMMS](https://lmms.io) (`master` / post-`1.3.0-alpha.2`).

## Vision

OpenLoops aims to be a fast, modern, scriptable open-source evolution of LMMS's pattern-based and Piano Roll workflow:

1. **Lean Qt 6 / C++20 Core:** Strips ~70k+ LOC of legacy plugins, bundled LADSPA suites, Qt 5 compatibility, Wine/VST2 bridges, and redundant submodules from LMMS `master` so the core DAW stays fast to build and easy to refactor.
2. **Polymetric Pattern Editor & Groove Designer:** Modern vector step sequencer with per-track polymeter (`1..128` steps), polyrhythmic divisions (`1/8`..`1/32`, `5:4`, `7:4`), global swing, Euclidean/Fill/Rotate/Humanize tools, ASCII step notation, inline Step Graph Editor (`Velocity`/`Pan`/`Pitch`/`Shift`), and the 2D X/Y **Rhythm & Groove Designer**.
3. **RT-Safe Audio Recording, Comping & Clip Editor:** Live multi-backend capture with zero-restart Input Device hot-swap (ALSA/JACK/PortAudio/SDL), Take Lanes & Swipe Comping, Auto-Crossfades, Auto Punch-In/Out, Retrospective Capture, audible Bar 1 Count-In, WSOLA Time-Stretch/Pitch-Shift, Transient Auto-Slice, and a 100-step undoable Audio Clip Editor.
4. **Native CLAP Hosting, Full-Graph DAG PDC & Track Freeze:** Built-in CLAP instrument & effect hosting (`ClapInstrument`, `ClapEffect`), automatic full-graph Plugin Delay Compensation across Instruments, Track FX, Mixer DAG, and Aux 3/4 sidechain sends, non-destructive **Track Freeze / Bounce-in-Place**, and a manifest-driven **Content & Plugin Manager**.
5. **Scriptability & CLI (`openloops-rpc`, `openloops-cli`, Python SDK):** Local JSON-RPC 2.0 server, zero-dependency Python live-coding SDK (`python/openloops.py`), and `openloops-cli` for direct terminal scripting and external AI/automation tooling — with zero Python runtime bloat inside the C++ DAW binary.

## Curated Built-in Plugins (37)

* **Instruments (9):** `DrumRack` (16-Pad Multi-Sample Drum Machine with Starter Kits & Choke Groups), `AudioFileProcessor` (Sampler), `SlicerT` (Slicer), `TripleOscillator`, `Kicker`, `Sf2Player`, `Lb302`, `Monstro`, `ClapInstrument`
* **Effects & Meters (24):** `ParametricEq` (8-band Visual Parametric EQ), `Limiter` (4x True-Peak Lookahead Brickwall Limiter, Soft Clip / Warm Sat, PDC & ITU-R BS.1770 LUFS Meter), `SoftClipper` (1x–8x Oversampled 8-Curve Clipper & Saturator with Airwindows MIT modes), `StereoUtility` (Gain, Pan, Width, 24 dB/oct Mono-Bass, Allpass Widener, Phase, M/S & Correlation), `AutoFilter` (ZDF SVF Filter with Drive, LFO & Envelope Follower), `ChorusFlanger` (4-in-1 Chorus, Flanger, 6-Stage Phaser & 4-Tap Dimension Expander), `GrooveShaper` (Volume Ducking/Gate w/ Aux 3/4 Trigger & Half-Time / Tape Stop Time Shaper), `LoFiColor` (5-Module Retro Texture: Wobble, Vinyl/Tape Noise, Bit/SR Crush, Drive, Tone & Space), `NoiseGate` (Noise Gate & Expander with Hysteresis, SC HPF & Aux 3/4 External Sidechain), `DeEsser` (Zero-Latency Split-Band & Wide-Band Vocal De-Esser w/ Sibilance Audition), `TransientShaper` (Dual-Envelope Attack/Sustain Transient Processor), `Tuner` (Zero-Latency YIN Chromatic Pitch Tuner w/ A4 Calibration & Silent Mute), `Compressor` (with Aux 3/4 External Sidechain), `ReverbSC` (Sean Costello FDN + Airwindows MIT `Galactic` / `Plate A` / `ClearCoat`, Pre-Delay, Low-Cut, Width & Ducking), `Delay` (with Ping-Pong, Feedback HP/LP & Ducking), `Eq`, `LOMM`, `SlewDistortion`, `FrequencyShifter`, `Dispersion`, `PeakControllerEffect`, `Oscilloscope`, `SpectrumAnalyzer`, `ClapEffect`
* **I/O & Open Formats (4):** `MidiImport`, `MidiExport`, `Lv2Instrument`, `Lv2Effect`

## Download (Pre-Release Binaries)

Pre-built Linux x86_64 packages (`.AppImage`, portable `.tar.gz`, and `SHA256SUMS.txt`) are published automatically on [GitHub Releases](https://github.com/Guitlle/openloops/releases):

```bash
# Run the universal Linux AppImage (bundles Qt 6, all 37 plugins, and assets)
chmod +x OpenLoops-Studio-0.1.0-alpha.2-linux-x86_64.AppImage
./OpenLoops-Studio-0.1.0-alpha.2-linux-x86_64.AppImage
```

Or extract the portable `.tar.gz` archive (uses your system Qt 6 & audio libraries) and run `./bin/openloops` (plus `./bin/openloops-cli`).

## Documentation

| Document | Contents |
| :--- | :--- |
| [CHANGELOG.md](CHANGELOG.md) | Complete list of new plugins, workflow tools, engine upgrades, and fixes since forking LMMS |
| [docs/PLUGINS.md](docs/PLUGINS.md) | Reference guide for all 37 built-in instruments, effects, parameters, PDC, and Aux 3/4 sidechain support |
| [docs/WORKFLOWS.md](docs/WORKFLOWS.md) | Producer guide: Pattern Editor overhaul, live recording & comping, Audio Clip Tools (WSOLA/transients), Automation Tier 1 & 2, Track Freeze, Sidechain & CLAP |
| [docs/CLI_AND_SCRIPTING.md](docs/CLI_AND_SCRIPTING.md) | Full `openloops-cli`, Python live-coding SDK (`python/openloops.py`), and JSON-RPC 2.0 protocol reference |
| [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) | Developer guide: Qt 6 / C++20 build, 29-suite headless CTest workflow, RT-safety rules, DAG PDC, Linux packaging, and plugin authoring |

## Building & Testing (Qt 6 + C++20)

Zero CMake flags are required for the lean Qt 6 build:

```bash
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"
QT_QPA_PLATFORM=offscreen ctest --test-dir build/tests --output-on-failure
```

To package a Linux AppImage locally (requires `patchelf` & internet access to fetch `linuxdeploy`):

```bash
cpack --config build/CPackConfig.cmake
```

## CLI & Live Coding (`openloops-cli` / `python/openloops.py`)

With OpenLoops Studio running, control the session from any terminal or script (add `--json` on any command for machine-readable output):

```bash
./openloops-cli status
./openloops-cli bpm 126
./openloops-cli plugins
./openloops-cli track add Drums drumrack
./openloops-cli groove apply Drums hiphop --complexity 0.7 --intensity 0.8 --swing 0.25 --bars 4
./openloops-cli steps Kick --ascii "X...x...X..ox..." --count 16 --div 1/16 --swing 24
./openloops-cli track add Bass lb302
./openloops-cli pattern Bass --notes F2,Ab2,Bb2,C3 --euclid 7,16
./openloops-cli set Bass cutoff=0.45
./openloops-cli track freeze Bass
./openloops-cli mixer sidechain 1 2
./openloops-cli pdc --json
```

See [docs/CLI_AND_SCRIPTING.md](docs/CLI_AND_SCRIPTING.md) for the full command and Python SDK reference.

## Roadmap

* **`v0.1.0-alpha.1`:** Initial lean Qt 6 / C++20 fork, native CLAP host, 8-band Visual `ParametricEq`, full-graph DAG PDC, Track Freeze, Groove Designer, Content Manager, and `openloops-rpc` / `openloops-cli` / Python SDK.
* **`v0.1.0-alpha.2` (Current):** **37 curated built-in plugins** (incl. `DrumRack`, `Limiter` + LUFS, `SoftClipper` & `ReverbSC` with Airwindows MIT modes, `StereoUtility`, `AutoFilter`, `ChorusFlanger`, `GrooveShaper`, `LoFiColor`, `NoiseGate`, `DeEsser`, `TransientShaper`, `Tuner`, upgraded `Delay` & `Compressor`), **Pattern Editor Overhaul** (polymeter, polyrhythm, global swing, Euclidean, ASCII steps, inline Step Graph Editor), **RT-safe Live Audio Recording, Comping & 100-Step Audio Clip Editor** (zero-restart ALSA/JACK/PortAudio/SDL hot-swap, Take Lanes, Swipe Comping, Auto-Crossfades, Punch-In/Out, Retrospective Capture, audible Bar 1 count-in, WSOLA stretch/pitch), **pure `QSplitter`/`QTabWidget` Studio Workspace & Wayland polish**, **Automation Tier 1 & 2**, **Piano Roll Slide & Slice**, and **automated Linux AppImage & `.tar.gz` release packaging** (29/29 CTest suites green, 0 compiler warnings).
* **`v0.1.0-alpha.3`:** VST3 host adapter, Clang `-DWANT_RTSAN=ON` CI verification, and macOS/Windows release packaging.
* **`v0.2.0-alpha.1`:** Self-contained `.olp` project bundles and expanded multi-track comping workflows.

## License & Attribution

OpenLoops Studio is forked from **LMMS** (Copyright © 2008–2026 LMMS Developers) and is licensed under the **GNU General Public License v2.0 or later** (see `LICENSE.txt`), compatible with GPL-3.0. Selected DSP algorithms in `ReverbSC` and `SoftClipper` are adapted from **Airwindows** by Chris Johnson under the MIT License (see `THIRD_PARTY_LICENSES.md`). LMMS maintainers and contributors are warmly welcome to cherry-pick any fixes, engine improvements, or plugins from OpenLoops Studio back upstream.
