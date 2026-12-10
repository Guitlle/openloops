# Changelog

All notable changes in **OpenLoops Studio** (forked from LMMS `master` / post-`1.3.0-alpha.2`) are documented here.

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
