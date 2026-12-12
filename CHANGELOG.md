# Changelog

All notable changes in **OpenLoops Studio** (forked from LMMS `master` / post-`1.3.0-alpha.2`) are documented here.

---

## [Unreleased]

### Live Performance Loop Deck, Flow Ribbon, Polar Layer Grid & Mixer `IN` Strip
* **Opt-In RT-Safe Loop Deck (`LoopDeckEngine`, `LoopDeckView`, `PhaseRingWidget`):**
  * Circular Phase Rings with quantized `Record → Play → Overdub`, open-ended `Auto` or `1–64` bar / polymetric (`7/16`) cycles, peelable overdub layers (mute, gain, reverse, half/double speed, live Audio Editor write-back with Global Undo, `Move Layer to Loop ▸` with State migration), Euclidean rhythmic Gate, built-in Metronome + Tap Tempo, live-synced Mixer channel & Instrument routing dropdowns, and exclusive Song Editor ↔ Loop Deck transport.
  * **Flow Ribbon (`FlowRibbonWidget`):** Up to 64 bars of always-listening rolling Audio + MIDI history with freeze/zoom/pan, loopable audition preview (`Space`), intact overlapping Song section tag spans (`FlowTagSpan`) auto-packed into compact micro-rows, 1-click tag selection, **Align as Played** phase/tick preservation (including shorter phrases placed in-position inside longer loops), and flexible target extraction (`→ New Loop`, `→ Layer: <Any Loop>`, `→ New Song Track`, `→ Song: <Existing Track>`).
  * **Concentric Polar Layer Grid (`PolarLayerGridWidget`):** Collapsible `Polar Sync` drawer displaying concentric energy/note rings per layer with live radial playhead needle, `Auto / Steps / Beats / Bars` grid, and drag-to-slip phase alignment (`Shift` fine step, right-click reset 0).
  * **Latched States, Momentary FX, Virtual Pattern Song Rows & Stage Mode (`LoopStateTrack`, `LoopStateClip`):** Editable named States (`Save "<State>"`) mapped 1-to-1 to live-linked Virtual Pattern rows in the Song Editor (with exact Solo MIDI routing, two-way rename sync, and `Unpack to Editable Tracks`), Momentary FX (`Fill`, `Wash`, `Tape Stop`), MIDI Learn footswitch gestures, distraction-free **Stage Mode (`F11`)** with 180 px rings & Silent Pitch Tuner, `<loopdeck>` XML persistence, 10 JSON-RPC methods, and `Studio.loopdeck()` Python SDK.
* **Dedicated Pre-Capture Mixer `IN` Strip & Live Monitor Pills (`MixerInputStrip`, `InputMonitorPill`, `AudioRecorder`):**
  * Pinned `IN` channel strip on the far left of the Mixer with Stereo/Mono routing, Input Gain, **DC Offset Removal**, **Rumble HPF** (40/80/120 Hz), **Phase Invert (`Ø`)**, **Direct Monitor (`MON`)**, **Auto + Custom Latency Offset (ms)**, full pre-capture **Input FX Chain**, `<audioinput>` XML persistence, and live **`IN` Monitor Pills** in both the Song Editor and Loop Deck bars.

### Bitwig-Style Inline Modulator System
* **RT-Safe Per-Track Modulator Engine (`ModulatorRack`, `ModulationRouter`, `AutomatableModel`):**
  * Additive, non-destructive multi-source modulation on `AutomatableModel` (linear and logarithmic scales, untouched `baseValue()`, automatic zipper-free `valueBuffer()` interpolation, and lock-free fast-path teardown with zero audio-thread allocations).
  * **5 Stackable Modulator Devices (up to 8 per track, 64 bipolar routes):** **LFO** (`1/32..8 Bars` tempo-sync or `0.05..30 Hz` free, 6 waveforms, bipolar/unipolar, smoothing, phase, note retrigger — including MIDI FX–generated notes), **Macro** knob, **Env Follower** (self track or any Mixer Channel sidechain with Attack/Release/Gain and **Invert/Duck** polarity), **Step Seq** (2–16 interactive tempo-synced bars), and **Random** (seeded S&H / smooth cosine drift).
  * **Bitwig-Style UI/UX (`ModulatorRackView`, `InstrumentTrackWindow`, `Knob`, `Fader`, `FloatModelEditorBase`):** Collapsible inline `MOD` drawer visible across all track tabs, 30 fps live mini-scopes, glowing **`⊕`** Mod Mapping Mode (click+drag vertically on any knob, slider, or Mixer Fader to set bipolar depth, scroll wheel for ±5%/±1% fine depth, double-click to unmap, `Esc` to exit, `Clear Modulations` context menu), live cyan/amber knob arcs and vertical fader modulation bars with moving live dot, and non-destructive base-value editing while modulated.
  * **Native `CLAP_EVENT_PARAM_MOD` & CLAP Auto-Mapping (`ClapControlBase`):** Forwards genuine non-destructive `CLAP_EVENT_PARAM_MOD` to `isModulatable()` CLAP parameters (while preserving sample-exact controller automation) and auto-maps knobs tweaked inside native CLAP GUIs during Mapping Mode.
  * **Persistence, Global Undo & Scripting:** Full `.olp` XML ID preservation & 3-way target resolution (linear, logarithmic, and CLAP params), Global 100-Step Undo/Redo, JSON-RPC (`list_modulators`, `add_modulator`, `set_modulator`, `remove_modulator`, `map_modulator`, `unmap_modulator`, `clear_modulators`), `openloops-cli mod`, Python SDK `track.mod`, and `ModulatorTest` (11/11).

### Global 100-Step Undo/Redo & Dockable Undo History
* **Hybrid `ProjectJournal` Engine (`ProjectJournal`, `UndoHistoryView`, `MainWindow`):** Unified 100-step session undo/redo combining auto-labeled XML checkpoints, reversible structural commands (MIDI FX, Modulators, Audio FX, Track deletion, Audio Clip destructive edits & recording takes, non-destructive clip properties), atomic `ScopedMacro` transactions, single-pass `jumpTo()`, and preset-burst coalescing.
* **UI & Scripting:** Top-toolbar `[↩ | ↪ | ▾]` pill with live action labels and 20-step quick jump dropdown, dockable **`Undo History`** panel (`Ctrl+Shift+H`) with category badges & timestamps, unified `AudioToolsDialog` + `AudioRecorder` visual/waveform synchronization, JSON-RPC (`undo`, `redo`, `undo_history`), `openloops-cli undo|redo|history`, Python SDK `Studio.undo()`/`redo()`/`undo_history()`, and `GlobalUndoTest`.

### Stackable MIDI FX Rack (FoxDot-Inspired) & Bake-to-MIDI
* **7 Stackable RT-Safe MIDI FX Devices (`MidiFx`, `MidiFxChainView`):** Inline **`MIDI FX`** tab on every instrument track with **`Scale Lock`** (12 scales + downstream diatonic context), **`Chord & Strum`** (14 chromatic + 4 diatonic chords, inversions, timed strum), **`Arpeggiator`** (7 patterns, swing, ratchets, accents), **`Probability & Humanize`** (seeded deterministic), **`Note Echo`** (chromatic & diatonic `.offadd`), **`Stutter`** (FoxDot-style ping-pong rolls), and **`Follow Track`** (lock-free cross-track `MidiLivePitchBus`: `Follow Root`, `Follow Chord`, `Follow Scale`).
* **Universal `When` Cycle Gates & Bake-to-MIDI:** `Always`, `Every N Notes`, or `On Bar X of Y` per device, plus 1-click deterministic **`Bake to MIDI`** into editable Piano Roll notes.
* **FoxDot-Inspired Scripting:** Added `P[...]` composable scale-degree pattern helper, `track.midifx` fluent Python SDK builder, `openloops-cli midifx`, 7 JSON-RPC methods, and `MidiFxTest`.

### Plugin, Workflow & Engine Upgrades
* **CLAP Preset Browser & 1-Click Starter Catalog (`ClapPresetBar`, `ContentManager`):** Native `CLAP_PRESET_DISCOVERY` + `CLAP_EXT_PRESET_LOAD`, universal `.clapstate` user presets, 1-click upstream archive installs (`.deb`/`.zip`/`.tar.*` with companion `usr/share/` factory data), CLAP MIDI note dialect fallback, and RT state/param hardening.
* **`LOMM (OTT)` Factory Presets:** Added 9 factory OTT presets, bottom Preset bar, and `OTT` searchability (`lomm` / `ott`).
* **`DrumRack` Per-Pad Mixer Routing & Piano Keyboard Octave Selector:** Independent per-pad Mixer FX channel outputs on `DrumRack`, starter kit fixes, default `DrumRack` template, and an octave selector on `PianoView`.
* **Groove Designer Overhaul (`GrooveGenerator`, `GrooveDesignerDialog`):** Expanded from 5 to **8 styles** (added `Blues`, `Funk`, `Reggaeton`) with Pattern `DrumRack` integration, variations, sections, and transitions.
* **Automation 60 fps Polish (`AutomationEditor`, `AutomationClipView`):** Optimized 60 fps rendering, direct segment drag, live HUD value pill, and double-click to open Automation Editor.
* **`.olp` Project Format & In-App Floating Plugin Overlays:** Default `.olp` project format with one-way LMMS `.mmp`/`.mmpz` import (ignoring legacy `chordcreator`/`arpeggiator` tags cleanly) and in-app floating Instrument/FX overlays inside `StudioDockWorkspace`.
* **Linux Audio Backend & Recording Hardening:** Filtered unpaced ALSA null sinks, automatic fallback across real backends without persisting `Dummy`, auto-reopen playback device, count-in race fix, off-RT metronome preload, and automatic mute of armed track while recording.
* **Live-Coding Examples & Expanded RPC/CLI:** Added `python/examples/psytrance.py` (32-bar 142 BPM Full-On Psytrance track) alongside `python/examples/acid_jam.py`; exposed Pattern Editor targeting, FX chains, automation clips, and project save over RPC/CLI/SDK.
* **Verification:** **34/34** headless CTest suites passing (100%) with **0 compiler warnings** under Qt 6 / C++20.

---

## [0.1.0-alpha.2] — 2026-12-09

### Built-in Instruments & Effects (37 Curated Plugins)

#### New Instruments
* **`DrumRack`** (`plugins/DrumRack/`): 16-pad multi-sample drum machine (`IsSingleStreamed`, GM MIDI `C2`–`D#3` with configurable base note), 32-voice polyphonic engine with cubic Hermite pitch resampling (`-24..+24 st`), per-pad Volume, Pan, Pitch, Decay (`20–5000 ms`), Choke Groups (`1–4` with 3 ms de-click fadeout), Mute, drag-and-drop / file-picker sample loading, 3 one-click factory starter kits (`Electronic`, `Acoustic`, `Hip-Hop / Lo-Fi`), and live pad activity meters.

#### New Effects, Meters & Mastering Tools
* **`DeEsser`** (`plugins/DeEsser/`): Zero-latency split-band & wide-band vocal sibilance reducer with selectable frequency (`2–12 kHz`), Threshold, Range, Attack/Release, and Sibilance Audition listen mode.
* **`Tuner`** (`plugins/Tuner/`): Zero-latency real-time chromatic YIN pitch tuner with configurable A4 calibration (`415–465 Hz`), analog needle & cents readout, and silent mute-while-tuning toggle.
* **`ParametricEq`** (`plugins/ParametricEq/`): 8-band visual parametric EQ with off-RT-thread FFT spectrum analyzer, default-disabled bands, and automatic zero-overhead bypass for flat `0 dB` bands.
* **`Limiter`** (`plugins/Limiter/`): True-Peak (4× `hiir` SSE2 oversampled) brickwall lookahead limiter (`0–10 ms` `O(1)` monotonic-deque lookahead with full-graph DAG PDC), Transparent / Soft Clip / Warm Sat modes, Auto-Release, and integrated ITU-R BS.1770 LUFS meter + scrolling GR/LUFS display.
* **`SoftClipper`** (`plugins/SoftClipper/`): 1×–8× `hiir` oversampled 8-curve clipper & saturator (`Soft`, `Hard`, `Cubic`, `TubeAsym`, `Analog Tape`, plus authentic **Airwindows** MIT modes `PurestDrive`, `Mackity`, and `ClipOnly2` by Chris Johnson) with DC blocker, Auto-Gain, Mix, and live transfer-curve + clipped-waveform display.
* **`StereoUtility`** (`plugins/StereoUtility/`): Gain staging (`-60..+24 dB`), Pan, Stereo Width (`0–200%`), 24 dB/oct Side HPF Mono-Bass (`0–500 Hz`), mono-compatible 4-stage allpass Stereo Widener, Phase Invert L/R, L/R Swap, Mute, Listen modes (`Stereo`, `Mono`, `Mid`, `Side`), and live stereo correlation meter.
* **`AutoFilter`** (`plugins/AutoFilter/`): Zero-Delay-Feedback State Variable Filter (6 filter shapes) with pre-filter Drive, 4-waveform LFO modulation, and bidirectional Envelope Follower.
* **`ChorusFlanger`** (`plugins/ChorusFlanger/`): 4-in-1 modulation suite (`Chorus`, `Flanger`, `6-Stage Phaser`, `4-Tap Dimension Expander`) with cubic Hermite interpolation, stereo spread, and wet LP Tone damping.
* **`GrooveShaper`** (`plugins/GrooveShaper/`): Tempo-synced drawable 16-node volume shaper (ducking/gating with optional Aux 3/4 external sidechain trigger) plus 5-mode real-time time shaper (`Half-Time`, `Tape Stop`, `Reverse`, `Stutter`, `Scratch`).
* **`LoFiColor`** (`plugins/LoFiColor/`): 5-module retro texture processor — Wobble (wow + flutter), signal-following Vinyl/Tape Noise, Bit-Depth & Sample-Rate Crush, Analog Drive + DC blocker, HP/LP Tone + Vintage Space, and 5 one-click presets.
* **`NoiseGate`** (`plugins/NoiseGate/`): Noise Gate & Downward Expander with Hysteresis (`0–12 dB`), Floor, Ratio (`1:1–20:1`), Attack/Hold/Release, Sidechain HPF (`20–500 Hz`), and Aux 3/4 External Sidechain.
* **`TransientShaper`** (`plugins/TransientShaper/`): Dual-envelope Attack (`-100..+100%`) and Sustain (`-100..+100%`) shaper with configurable Attack Speed, Release, Output Gain, and optional output Soft Clip.

#### Upgraded Stock Effects (100% Project-Compatible Defaults)
* **`ReverbSC`** (`plugins/ReverbSC/`): Added Pre-Delay (`0–150 ms` RT-safe ring buffer), 12 dB/oct Butterworth Low-Cut (`20–800 Hz`), M/S Stereo Width (`0–200%`), Input Ducking, and authentic **Airwindows** MIT reverb engines (`Galactic`, `Plate A`, `ClearCoat` by Chris Johnson) alongside the classic Sean Costello FDN engine.
* **`Delay`** (`plugins/Delay/`): Added classic stereo Ping-Pong cross-feedback bounce, Feedback HP (`20–2000 Hz`) & LP (`500–20000 Hz`) tone damping filters, smooth Input Ducking, fractional linear delay interpolation, and sample-rate buffer length fix.
* **`Compressor`** (`plugins/Compressor/`): Wired OpenLoops' Aux 3/4 External Sidechain bus (`EXT SC 3/4` toggle + `processAudioBufferImpl`) directly into the compressor's detector chain (Tilt EQ, Mid/Side, Peak/RMS, Lookahead, Stereo Link).

---

### Pattern Editor Overhaul (Polymeter, Polyrhythm, Swing & Step Graph)
* **Polymetric & Polyrhythmic Step Engine (`MidiClip`, `PatternStore`, `InstrumentTrack`):** Independent per-track step counts (`1..128`) with independent polymetric loop wrapping inside `PatternStore::play()`, per-track step divisions (`1/8`, `1/8T`, `1/16`, `1/16T`, `1/32`, `5:4`, `7:4`), global Pattern Swing (`0..100%`), per-step micro-timing shift, Euclidean generator, Fill Every N, Rotate, Humanize, and compact ASCII step notation (`X` accent, `x` hit, `o` ghost, `.` rest).
* **Modern Pattern Editor UI (`PatternEditor`, `MidiClipView`, `ClipView`):** Fixed stretched beat-clip rendering, replaced bitmap step buttons with crisp vector rounded step pads (beat-group shading, velocity fill bars, active playhead glow, clickable right-edge polymeter pill), added a clean toolbar with Swing & Graph toggle, `+ Add Instrument / Track` footer, and a pixel-aligned **Inline Step Graph Editor** (`Velocity`, `Pan`, `Pitch`, `Shift`).
* **Scripting & Tests:** Added `pattern_steps` JSON-RPC method, `openloops-cli steps` subcommand, Python SDK helpers (`set_steps`, `set_pattern_swing`), and the `PatternEditorTest` suite.

---

### Audio Recording, Comping & Clip Editor
* **RT-Safe Live Audio Recording (`AudioRecorder`):** Lock-free ring-buffer WAV capture onto armed `SampleTrack`s with live zero-restart Input Device hot-swap (ALSA, JACK, PortAudio, SDL), live monitoring, Input Gain (`-24..+24 dB`), input modes (`Stereo`, `Mono L`, `Mono R`, `Mono Sum`), Count-In pre-roll (`0–4` bars) with **automatic audible metronome clicks** (including parked Bar 1 count-in so recordings land right on Bar 1), On-Input auto-threshold trigger, Recording Round-Trip Latency Compensation, and **Retrospective Audio Capture** (`dump-retro`).
* **Comping, Take Lanes & Punch-In:** Automatic Crossfades on overlapping clips, Take Lanes + Swipe Comping (`comp lanes` / `comp swipe`), Split-Take comping, Loop-Record Auto-Take Lanes, Auto Punch-In/Out, and a 13-bug RT-safety/DSP/comping audit.
* **Audio Recorder & Clip Editor UX (`AudioTools`, `AudioToolsDialog`, `SampleTrackWindow`, `SampleClipView`):**
  * Animated emerald audition playhead sweeping across the waveform with glowing trail, pitch-ratio sync, and `▶ Playing...` / `■ Stop` active feedback.
  * **100-Step Waveform Undo/Redo** (512 MB RAM budget retaining at least 5 steps) with `Ctrl+Z` / `Ctrl+Shift+Z` / `Ctrl+Y`, clickable History dropdown jump menu, and live `SampleClip::sampleChanged` synchronization.
  * Unified Song Editor Record toggle button bound to **`Ctrl+R`**; `SampleTrackWindow` recording strip (`[R] Arm`, `[M] Mon`, `● Recorder...`); double-clicking any `SampleClip` (even empty) opens the Audio Recorder & Clip Editor pre-targeted to that clip and track; `Load Audio...` multi-format label; and plain-English tooltips across all advanced controls.
  * **Real-time non-destructive clip properties:** Clip Gain, tape-style resampling Pitch (`-24..+24 st`), Fade-In/Fade-Out & Curve, De-click, Reverse, Invert Polarity, Swap L↔R, and Mono Sum.
  * **Offline (undoable) DSP tools:** Peak/RMS/pitch analysis, Normalize, Trim Silence, Remove DC, WSOLA pitch-preserving Time-Stretch, Fit-to-Tempo, Fit-to-Bars, Duration-preserving Pitch-Shift, Transient Detection, Transient Auto-Slice onto the track, and Consolidate Range to WAV.
* **Mixer Strip Utilities:** Per-channel Pan (`-100..+100%`), Stereo Separation (`-100..+100%`), Polarity Invert (`Ø`), and L/R Channel Swap (`⇄`) directly on mixer strips and via RPC/CLI.

---

### Workflow, Studio Workspace & Wayland Polish
* **Pure `QSplitter` + `QTabWidget` Studio Workspace (`StudioDockWorkspace`):** Replaced nested `QMainWindow`/`QDockWidget` workspace with a Wayland-native 3-column split-pane & tabbed workspace hosting all core studio panels, adaptive Mixer, Right/Bottom `DeviceRackDock`, drag-to-split / drag-to-tab / float support, layout persistence, and `Reset Workspace Layout`.
* **Wayland & KDE Plasma 6 Hardening:** Fixed stale `wl_subsurface` Song Editor repaint stall, Wayland `SimpleTextFloat` timer init, Wayland knob/Piano Roll/tab UX, and in-window menu bar visibility on KDE Plasma 6.
* **Workspace Layout Presets (`Alt+1..4`), Command Palette (`Ctrl+K`), Telemetry & Dark Theme:** 1-click layouts (`Arrange`, `Compose`, `Beat`, `Mix`, `Free`), fuzzy Command Palette launcher, Live Session Telemetry toolbar pills, and unified slate-dark theme styling.
* **Automation Tier 1 & Tier 2:** 1-click automation clip creation, CLAP last-tweaked capture, per-segment curve bending, inline Song Editor editing, Shape/LFO generators, RDP point simplification, range scaling, and multi-point selection.
* **Piano Roll, Groove Designer & Song Editor:** Piano Roll 1-click Portamento/Slide notes and Slice/Knife tool polish; Groove Designer attached to Pattern Editor with multi-track steps and style Drum Kit loader; Song Editor copy/cut/paste/duplicate, free clip trimming, hover handles, and `[FROZEN]` badges.

---

### Engine, Hosting, Packaging & Scripting
* **Native CLAP Hosting (`ClapInstrument`, `ClapEffect`, `ClapManager`):** Lock-free RT event queues, sample-accurate automation, polyphonic note expressions, multi-bus sidechain routing, XWayland/X11 GUI lifecycle hardening, timer & POSIX FD extensions, main-thread activation, Odin 2 embedded GUI fix, and instant Instrument Plugins sidebar hot-reload.
* **Content & Plugin Manager:** Manifest-driven downloader plus direct local package import for `.clap`, `.sf2`/`.sf3`, `.deb`, `.zip`, and `.tar.*` archives, with installed `share/lmms/content/catalog.json` lookup for packaged binaries.
* **Downloadable Linux Packaging & Automated Releases:** Fixed `cmake/linux/LinuxDeploy.cmake`, desktop entry, AppRun hooks (Wayland + XCB fallback, `openloops` binary detection), Python SDK/CLI & license install rules, and added `.github/workflows/release.yml` to automatically build and publish Linux x86_64 `.AppImage`, portable `.tar.gz`, and `SHA256SUMS.txt` on `v*` tags.
* **Verification:** **29/29** headless CTest suites passing (100%) with **0 compiler warnings** under Qt 6 / C++20.

---

## [0.1.0-alpha.1] — 2026-12-09

* Initial lean Qt 6 / C++20 fork of LMMS (`master`, post-`1.3.0-alpha.2`) stripping legacy plugins, Qt 5 compatibility, bundled LADSPA suites, and Wine/VST2 bridges.
* Native CLAP instrument & effect host, 8-band Visual `ParametricEq`, full-graph DAG PDC & Aux 3/4 sidechain sends, non-destructive `TrackFreezer`, Rhythm & Groove Designer, Content & Plugin Manager, local JSON-RPC 2.0 server (`openloops-rpc`), `openloops-cli`, and Python live-coding SDK (`python/openloops.py`).
* 16/16 initial CTest suites passing with 0 compiler warnings.
