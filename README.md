<p align="center">
  <img src="data/openloops-logo.svg" alt="OpenLoops Studio Logo" width="96" height="96" />
</p>

# OpenLoops Studio

[![OpenLoops Studio CI](https://github.com/Guitlle/openloops/actions/workflows/ci.yml/badge.svg)](https://github.com/Guitlle/openloops/actions/workflows/ci.yml)

**OpenLoops Studio** is a lean, modernized, open-source pattern-based Digital Audio Workstation forked from [LMMS](https://lmms.io) (`master` / post-`1.3.0-alpha.2`).

> **Quick Links:** [📖 **User Guide & Workflows**](docs/WORKFLOWS.md) · [🎛️ **Plugins & Bundled Synths**](docs/PLUGINS.md) · [🐍 **CLI & Python Scripting**](docs/CLI_AND_SCRIPTING.md) · [🧱 **Architecture & Testing**](docs/ARCHITECTURE.md) · [⬇️ **Download Linux Releases**](https://github.com/Guitlle/openloops/releases)

## Vision

OpenLoops aims to be a fast, modern, scriptable open-source evolution of LMMS's pattern-based and Piano Roll workflow:

1. **Lean Qt 6 / C++20 Core & `.olp` Projects:** Strips ~70k+ LOC of legacy plugins, bundled LADSPA suites, Qt 5 compatibility, Wine/VST2 bridges, and redundant submodules from LMMS `master`, using `.olp` as the default format with one-way LMMS `.mmp`/`.mmpz` import.
2. **Flagship Native Synths, Samplers & Studio FX:**
   * **`WaveForge`** — Dual-engine Wavetable (`WT`), Granular (`GRN`), and Linear Sampler / Vinyl Scrub (`SMP`) synthesizer with 66 factory presets, 3 per-voice Envelopes + 2 LFOs + Mod Matrix, 2D Morph Pad, Wave Sequencer with Breakpoint Spline (MSEG) Curve mode, `SAMPLE` zoom/trim/normalize editor, 4 Named Macros, ZDF/Comb/Vowel Formant filter, and Scala `.scl` microtuning.
   * **`MultiSampler`** — Native SFZ / velocity-layer / round-robin acoustic instrument & low-latency e-drum sampler with interactive Zone Map Editor, SFZ Export, and 1-click Content Manager SFZ packs (AVL Drumkits, jRhodes, etc.).
   * **`Vocoder`**, **`StereoStage`** (4-band LR4 imager + 2D stage panner), modernized **`Delay`** (Dotted/Triplet BPM sync, Dual L/R, Digital/Tape/BBD, Tap Visualizer), and **`SlicerT`** (deep horizontal zoom & minimap).
3. **Unified Live-Coding (`</>` Pattern Editor + `Live Pattern` MIDI FX + Python Trigger Tracks):** Per-row `</>` mini-notation directly inside the Pattern Editor (parallel `|` drum layers, GM mnemonics `bd sd hh oh cp`, `[subdiv]`, `<alt>`, `(0,2,4)` chords, `0(3,8)` Euclid, `?` probability, `/N` slow multi-cycle, `'`/`^`/`` ` `` inline octaves), phase-locked **`Live` / `Bar`** quantized hot-swap, 1-click **`Capture </>`** snapshots into **Project Scripts**, and first-class Song Editor **Python Trigger Tracks (`+ Py`)** with clickable **`▶`** Run Now, recurring `Every N bars` blocks, and 1-beat lookahead.
4. **Bitwig-Style Inline Modulators & FoxDot-Inspired MIDI FX:** Collapsible per-track **`MOD`** drawer (LFO, Macro, Env Follower, Step Seq, Random) with glowing **`⊕`** click-drag mapping onto any knob or Mixer Fader, live cyan/amber knob arcs, and native non-destructive **`CLAP_EVENT_PARAM_MOD`**; plus a stackable 8-device **`MIDI FX`** rack (`Live Pattern`, `Scale Lock`, `Chord & Strum`, `Arpeggiator`, `Probability & Humanize`, `Note Echo`, `Stutter`, `Follow Track`) with `When` cycle gates and 1-click **Bake to MIDI**.
5. **Live Performance Loop Deck, Flow Ribbon & Polar Layer Grid:** Opt-in, zero-overhead live audio & MIDI looper with circular Phase Rings, peelable overdub layers (movable between loops and live-editable in the Audio Editor), **Flow Ribbon** rolling idea capture with intact overlapping section tags and **Align as Played** extraction to any Loop or Song Track, concentric **Polar Layer Grid** (`Polar Sync`) for drag-to-slip layer alignment, Latched States mapped 1-to-1 to live-linked **Song Editor Virtual Pattern** rows, Momentary FX (`Fill`, `Wash`, `Tape Stop`), MIDI footswitch gestures, and distraction-free **Stage Mode (`F11`)** with Silent Tuner.
6. **Global 100-Step Undo/Redo, Polymetric Pattern Editor & Groove Designer:** Unified 100-step session undo/redo with toolbar pill & dockable `Undo History` panel (`Ctrl+Shift+H`), modern vector step sequencer with per-track polymeter (`1..128` steps), polyrhythm, global swing, inline Step Graph / Live-Code Companion drawer, and the 8-style **Rhythm & Groove Designer**.
7. **Dedicated Mixer `IN` Strip, RT-Safe Recording, Comping & Clip Editor:** Pinned pre-capture **Mixer `IN` channel strip** (DC Offset Removal, Rumble HPF, Phase Invert, Gain, Direct Monitor, Auto + Custom Latency Offset, and full Input FX chain) paired with live **`IN` Monitor Pills** in Song Editor and Loop Deck; multi-backend zero-restart Input Device hot-swap (ALSA/JACK/PortAudio/SDL), Take Lanes & Swipe Comping, Auto-Crossfades, Auto Punch-In/Out, Retrospective Capture, audible Bar 1 Count-In, WSOLA Time-Stretch/Pitch-Shift, Transient Auto-Slice, and unified 100-step undoable Audio Clip Editor.
8. **Audio Routing Matrix, Native CLAP & Linux VST3 Hosting, DAG PDC & External-App RPC:** Opt-in visual **Audio Routing Matrix** (`I/O` in Mixer) with 3-stage per-send tap points (`Pre-FX`, `Pre-Fader` PFL Cue, `Post-Fader`), per-send Mute/Pan/Mono, Connection Inspector popover, multi-channel hardware output pairs (`Out 1–2`..`Out 15–16`), dynamic named PipeWire/JACK bus ports (`bus_<idx>_<name>_L/R`), and 1-click routing presets (`dj_main_cue`, `live_click_iem`, `stems_bus`); zero-XRUN CLAP & Linux VST3 instrument/effect hosting with preset browsers, full-graph DAG PDC & Aux 3/4 sidechain sends, non-destructive **Track Freeze**, 1-click **Content & Plugin Manager**, plus local JSON-RPC 2.0 (`openloops-rpc` with full read introspection, `SampleTrack` audio import, and bus I/O control), `openloops-cli`, and zero-dependency Python SDK (`python/openloops.py`).

## Screenshots

### Unified Live-Coding: Per-Row `</>` Pattern Editor, `Capture </>` Scripts & Python Trigger Tracks
| Per-Row `</>` Live-Code (`Bar` / `Live` Hot-Swap) | Project Scripts `Capture </>` Snapshot |
| :---: | :---: |
| ![Pattern Editor Live-Code](docs/images/pattern-livecode.png) | ![Project Scripts Capture](docs/images/scripts-panel-capture.png) |

![Song Editor Python Trigger Track](docs/images/python-trigger-track.png)

### Flagship `WaveForge` Synth (WT / GRN / SMP) & `MultiSampler` SFZ + `Vocoder` / `StereoStage`
| `WaveForge` Dual-Engine Wavetable / Granular / Sampler | `WaveForge` `SAMPLE` Zoom / Trim / Normalize Editor |
| :---: | :---: |
| ![WaveForge UI](docs/images/waveforge-ui.png) | ![WaveForge Sample Editor](docs/images/waveforge-sample-editor.png) |

| `MultiSampler` SFZ Drum Kit & Zone Map Editor | `Vocoder` (32-Band + Aux 3/4) & `StereoStage` (4-Band Imager) |
| :---: | :---: |
| ![MultiSampler DrumKit](docs/images/multisampler-drumkit.png) | ![Vocoder UI](docs/images/vocoder-ui.png) |

### Full-Width Main Stage, Bottom Mixer Drawer (`F9`) & KDE-Style Exposé Overview (`F10`)
| Full-Width Main Stage + `F9` Mixer Drawer | KDE-Style `F10` Exposé Overview & Live Search |
| :---: | :---: |
| ![Main Stage and Mixer Drawer](docs/images/mixer_drawer.png) | ![KDE Exposé Overview](docs/images/expose_overview.png) |

### Take Lanes & Multi-Track Comp Groups (`G1..G4`)
![Take Lanes and Multi-Track Comp Groups](docs/images/takes_comp_groups.png)

### Live Performance Loop Deck (Flow Ribbon, Overlapping State Tags & Polar Layer Grid)
![OpenLoops Studio Loop Deck](docs/images/loop_deck.png)

### Real-Time Elastic Audio Warp Markers & Collapsible Folder / Bus Tracks
| Elastic Audio Warp Markers & Beat Ruler | Collapsible Song Editor Folder / Bus Tracks |
| :---: | :---: |
| ![Elastic Audio Warp Markers](docs/images/warp-markers-editor.png) | ![Collapsible Folder and Bus Tracks](docs/images/folder-bus-tracks.png) |

### Piano Roll Scale Snap & Bundled Chiptune CLAP Pack (Upgraded Generic CLAP UI)
| Piano Roll Scale Snap, Strum & Velocity Ramp | Bundled Chiptune CLAP Pack (`123 KB`, Zero Deps) |
| :---: | :---: |
| ![Piano Roll Scale Snap](docs/images/pianoroll-scale-snap.png) | ![Bundled Chiptune CLAP UI](docs/images/chiptune-clap-ui.png) |

### Song Editor Virtual Pattern Rows & Pinned Mixer `IN` Pre-Capture Strip
| Song Editor Virtual Pattern States & `IN` Pill | Mixer Pinned `IN` Strip & Input FX Chain |
| :---: | :---: |
| ![Song Editor Loop States](docs/images/loop_state_song.png) | ![Mixer Input Strip](docs/images/mixer_input_strip.png) |

## Curated Built-in Plugins (41+ Built-in + Bundled Chiptune CLAP Pack)

* **Instruments (12 + 4 Bundled Chiptune CLAPs):** `WaveForge` (Flagship Dual-Engine Wavetable / Granular / Linear Sampler Synth w/ 66 Presets, 2D Morph Pad, MSEG Wave Sequencer, Sample Editor & Scala `.scl` Microtuning), `MultiSampler` (Native SFZ / Velocity-Layer / Round-Robin Sampler w/ Zone Map Editor & Low-Latency E-Drum Mode), `DrumRack` (16-Pad Multi-Sample Drum Machine w/ Starter Kits, Choke Groups & Per-Pad Mixer FX Routing), `AudioFileProcessor` (Sampler), `SlicerT` (Transient Loop Slicer w/ Deep Zoom & Minimap), `TripleOscillator`, `Kicker`, `Sf2Player`, `Lb302`, `Monstro`, `ClapInstrument`, `Vst3Instrument` — plus bundled zero-dependency `openloops-chiptune.clap` (`OpenLoops NES`, `OpenLoops FreeBoy`, `OpenLoops SID`, `OpenLoops Sfxr` w/ 27 factory presets) and bundled release synths (`OB-Xf` w/ 488 patches, `Dexed` w/ 32 DX7 voices, `FluidMono` SF2).
* **Effects & Meters (27):** `Vocoder` (32-Band Spectral Vocoder & Harmonizer w/ Aux 3/4 Carrier/Modulator & Internal Synth w/ Maj9/Min9 Chords), `StereoStage` (4-Band LR4 Multiband Imager, Modern Stereoizer & 2D Stage Panner), `ParametricEq` (8-band Visual Parametric EQ), `Limiter` (4x True-Peak Lookahead Brickwall Limiter, Soft Clip / Warm Sat, PDC & ITU-R BS.1770 LUFS Meter), `SoftClipper` (1x–8x Oversampled 8-Curve Clipper & Saturator with Airwindows MIT modes), `StereoUtility` (Gain, Pan, Width, 24 dB/oct Mono-Bass, Allpass Widener, Phase, M/S & Correlation), `AutoFilter` (ZDF SVF Filter with Drive, LFO & Envelope Follower), `ChorusFlanger` (4-in-1 Chorus, Flanger, 6-Stage Phaser & 4-Tap Dimension Expander), `GrooveShaper` (Volume Ducking/Gate w/ Aux 3/4 Trigger & Half-Time / Tape Stop Time Shaper), `LoFiColor` (5-Module Retro Texture: Wobble, Vinyl/Tape Noise, Bit/SR Crush, Drive, Tone & Space), `NoiseGate` (Noise Gate & Expander with Hysteresis, SC HPF & Aux 3/4 External Sidechain), `DeEsser` (Zero-Latency Split-Band & Wide-Band Vocal De-Esser w/ Sibilance Audition), `TransientShaper` (Dual-Envelope Attack/Sustain Transient Processor), `Tuner` (Zero-Latency YIN Chromatic Pitch Tuner w/ A4 Calibration & Silent Mute), `Compressor` (with Aux 3/4 External Sidechain), `ReverbSC` (Sean Costello FDN + Airwindows MIT `Galactic` / `Plate A` / `ClearCoat`, Pre-Delay, Low-Cut, Width & Ducking), `Delay` (Modernized Studio Delay w/ Dotted/Triplet BPM Sync, Dual L/R, Digital/Tape/BBD Character, Ping-Pong, Ducking & 12 Presets), `LOMM` (3-band OTT Upward/Downward Multiband Compressor w/ 9 Factory Presets), `Eq`, `SlewDistortion`, `FrequencyShifter`, `Dispersion`, `PeakControllerEffect`, `Oscilloscope`, `SpectrumAnalyzer`, `ClapEffect`, `Vst3Effect`.
* **I/O & Open Formats (4):** `MidiImport`, `MidiExport`, `Lv2Instrument`, `Lv2Effect`

## Download (Pre-Release Binaries)

Pre-built Linux x86_64 packages (`.AppImage`, portable `.tar.gz`, and `SHA256SUMS.txt`) are published automatically on [GitHub Releases](https://github.com/Guitlle/openloops/releases):

```bash
# Run the universal Linux AppImage (bundles Qt 6, all plugins, bundled synths, and assets)
chmod +x OpenLoops-Studio-0.3.0-alpha.1-linux-x86_64.AppImage
./OpenLoops-Studio-0.3.0-alpha.1-linux-x86_64.AppImage
```

Or extract the portable `.tar.gz` archive (uses your system Qt 6 & audio libraries) and run `./bin/openloops` (plus `./bin/openloops-cli`).

## Documentation

| Document | Contents |
| :--- | :--- |
| [CHANGELOG.md](CHANGELOG.md) | Complete list of new plugins, workflow tools, engine upgrades, and fixes since forking LMMS |
| [docs/PLUGINS.md](docs/PLUGINS.md) | Reference guide for all built-in instruments & effects (`WaveForge`, `MultiSampler`, `Vocoder`, `StereoStage`, `Delay`, `DrumRack`, etc.), parameters, PDC, and Aux 3/4 sidechain support |
| [docs/WORKFLOWS.md](docs/WORKFLOWS.md) | Producer guide (with screenshots): Unified `</>` Live-Coding & `Capture </>`, Song Editor Python Trigger Tracks, WaveForge Sound Design, Take Lanes & Multi-Track Comp Groups, Loop Deck & Flow Ribbon, Mixer `IN` Strip, Inline Modulators, MIDI FX Rack, Global 100-Step Undo, Pattern Editor, Groove Designer & CLAP/VST3 |
| [docs/CLI_AND_SCRIPTING.md](docs/CLI_AND_SCRIPTING.md) | Full `openloops-cli` (`pattern-code`, `script-track`, `midifx`, `mod`, `loopdeck`), Python live-coding SDK (`python/openloops.py`), examples (`python/examples/`), and JSON-RPC 2.0 protocol reference |
| [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) | Developer guide: Qt 6 / C++20 build, headless CTest workflow, Clang 20 RealtimeSanitizer (`-DWANT_RTSAN=ON`), RT-safety rules, Loop Deck & Input DSP subsystems, DAG PDC, Linux packaging, and plugin authoring |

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
./openloops-cli bpm 128
./openloops-cli track add Drums drumrack
./openloops-cli pattern-code Drums "bd ~ [~ bd?] ~ | ~ sd ~ <sd [sd*2]> | hh*8?0.85" --scale drums --rate "1 bar"
./openloops-cli track add Lead waveforge
./openloops-cli pattern-code Lead "0 2 4 <7 5>/2 [4 2] 0' <2 0\`>" --root F --scale minor --rate "1 bar" --queue
./openloops-cli script-track add "Live Arrangement"
./openloops-cli script-track trigger "Live Arrangement" 8 --bars 8 --every 2 --script "Live-Code Breakbeat + Acid Mutation"
./openloops-cli midifx add Lead scale root=F scale=minor
./openloops-cli mod add Lead lfo rate=1/8 waveform=sine
./openloops-cli mod map Lead 0 cutoff 0.35
./openloops-cli history
./openloops-cli pdc --json
```

See [docs/CLI_AND_SCRIPTING.md](docs/CLI_AND_SCRIPTING.md) and runnable scripts in [python/examples/](python/examples/) (`acid_jam.py`, `psytrance.py`) for the full command and Python SDK reference.

## Roadmap

* **`v0.1.0-alpha.1`:** Initial lean Qt 6 / C++20 fork, native CLAP host, 8-band Visual `ParametricEq`, full-graph DAG PDC, Track Freeze, Groove Designer, Content Manager, and `openloops-rpc` / `openloops-cli` / Python SDK.
* **`v0.1.0-alpha.2`:** **37 curated built-in plugins**, **Pattern Editor Overhaul**, **RT-safe Live Audio Recording, Comping & Audio Clip Editor**, **pure `QSplitter`/`QTabWidget` Studio Workspace & Wayland polish**, **Automation Tier 1 & 2**, **Piano Roll Slide & Slice**, and **automated Linux AppImage & `.tar.gz` release packaging** (29/29 CTest suites).
* **`v0.1.0-alpha.3`:** **Live Performance Loop Deck** (circular Phase Rings, Flow Ribbon with overlapping section tags & Align-as-Played extraction to any Loop or Song Track, concentric Polar Layer Grid, Latched States ↔ Song Editor Virtual Pattern rows, Momentary FX, Stage Mode & Silent Tuner, MIDI footswitch gestures), **Pinned Mixer `IN` Pre-Capture Strip & Live Monitor Pills** (vertical volume fader, Mute, DC removal, HPF, Phase, Input FX chain, Latency Comp), **Bitwig-Style Inline Modulator System** (LFO, Macro, Env Follower, Step Seq, Random, live cyan/amber knob & fader rings, native `CLAP_EVENT_PARAM_MOD`, `track.mod`), **Global 100-Step Undo/Redo & Dockable `Undo History`**, **FoxDot-Inspired Stackable MIDI FX Rack & Bake-to-MIDI**, **CLAP & Linux VST3 Hosting + Preset Browsers & 1-Click Starter Catalog** (crash-isolated VST3 scanner, embedded X11 / XWayland `IPlugView` + `IRunLoop` UIs, `.vstpreset` & `IUnitInfo` programs, live Touch/Latch automation recording, collapsible automation lanes), **Dynamic EQ / Mid-Side `ParametricEq`**, **8-style Groove Designer**, **`DrumRack` Per-Pad Mixer Routing**, **`LOMM (OTT)` 9 Factory Presets & Aux 3/4 Sidechain**, and **`.olp` default project format** (**35/35** CTest suites green, 0 compiler warnings).
* **`v0.2.0-alpha.1`:** **Modernized Dark UI/UX & Workspace Overhaul** (unified responsive dark Mixer Console, Full-Width Main Stage + `F9` bottom Mixer drawer, unclipped top toolbar with `Tools ▾`, `📌` Pin + `F12` Hide All floating windows, and KDE-style `F10` / hot-corner **Exposé Overview** with live search), **Take Lanes UX Overhaul & Multi-Track Comp Groups (`G1..G4`)** (pixel-aligned 32 px lane headers with `Use`, `S` Solo, `Flat`, synchronized take numbering, phase-locked multi-track swipe comping, and active audible take display when collapsed), **Self-Contained ZIP `.olp` Project Bundles** (auto-bundled audio & Loop Deck layers, opt-in *"Include custom SoundFonts (.sf2/.sf3)"*, `openloops makebundle`), **Bundled Starter Synths & SoundFont** (Dexed, OB-Xf, Fluid Mono GM default for `Sf2Player` + enhanced `Sf2Player` ADSR/Filter/LFO/Reverb/Chorus), **Plug-and-Play MIDI Routing & Per-Device Track/Remote Roles**, **`/ T-1 / T / T+1 /` Loop Deck Retrospective Overdub**, and **Clang 20 RealtimeSanitizer (`-DWANT_RTSAN=ON`) CI Verification** (**37/37** CTest suites green, 0 compiler warnings; official releases target Linux, with macOS/Windows packaging left to the community).

## License & Attribution

OpenLoops Studio is forked from **LMMS** (Copyright © 2008–2026 LMMS Developers) and is licensed under the **GNU General Public License v2.0 or later** (see `LICENSE.txt`), compatible with GPL-3.0. Selected DSP algorithms in `ReverbSC` and `SoftClipper` are adapted from **Airwindows** by Chris Johnson under the MIT License (see `THIRD_PARTY_LICENSES.md`). LMMS maintainers and contributors are warmly welcome to cherry-pick any fixes, engine improvements, or plugins from OpenLoops Studio back upstream.
