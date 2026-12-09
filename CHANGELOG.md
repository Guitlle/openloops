# Changelog

All notable changes in **OpenLoops Studio** (forked from LMMS `master` / post-`1.3.0-alpha.2`) are documented here.

---

## [Unreleased] — `main`

### Built-in Instruments & Effects (35 Curated Plugins)

#### New Instruments
* **`DrumRack`** (`plugins/DrumRack/`, ~177 KB): 16-pad multi-sample drum machine (`IsSingleStreamed`, GM MIDI `C2`–`D#3` with configurable base note), 32-voice polyphonic engine with cubic Hermite pitch resampling (`-24..+24 st`), per-pad Volume, Pan, Pitch, Decay (`20–5000 ms`), Choke Groups (`1–4` with 3 ms de-click fadeout), Mute, drag-and-drop / file-picker sample loading, 3 one-click factory starter kits (`Electronic`, `Acoustic`, `Hip-Hop / Lo-Fi`), and live pad activity meters.

#### New Effects & Mastering Tools
* **`ParametricEq`** (`plugins/ParametricEq/`): 8-band visual parametric EQ with off-RT-thread FFT spectrum analyzer, default-disabled bands, and automatic zero-overhead bypass for flat `0 dB` bands.
* **`Limiter`** (`plugins/Limiter/`, ~137 KB): True-Peak (4× `hiir` SSE2 oversampled) brickwall lookahead limiter (`0–10 ms` `O(1)` monotonic-deque lookahead with full-graph DAG PDC), Transparent / Soft Clip / Warm Sat modes, Auto-Release, and integrated ITU-R BS.1770 LUFS meter + scrolling GR/LUFS display.
* **`SoftClipper`** (`plugins/SoftClipper/`, ~141 KB): 1×–8× `hiir` oversampled 5-curve clipper & saturator (`Hard`, `Soft`, `Tanh`, `Tape`, `TubeAsym`) with DC blocker, Auto-Gain, Mix, and live transfer-curve + clipped-waveform display.
* **`StereoUtility`** (`plugins/StereoUtility/`, ~113 KB): Gain staging (`-60..+24 dB`), Pan, Stereo Width (`0–200%`), 24 dB/oct Side HPF Mono-Bass (`0–500 Hz`), mono-compatible 4-stage allpass Stereo Widener, Phase Invert L/R, L/R Swap, Mute, Listen modes (`Stereo`, `Mono`, `Mid`, `Side`), and live stereo correlation meter.
* **`AutoFilter`** (`plugins/AutoFilter/`, ~116 KB): Zero-Delay-Feedback State Variable Filter (6 filter shapes) with pre-filter Drive, 4-waveform LFO modulation, and bidirectional Envelope Follower.
* **`ChorusFlanger`** (`plugins/ChorusFlanger/`, ~112 KB): 4-in-1 modulation suite (`Chorus`, `Flanger`, `6-Stage Phaser`, `4-Tap Dimension Expander`) with cubic Hermite interpolation, stereo spread, and wet LP Tone damping.
* **`GrooveShaper`** (`plugins/GrooveShaper/`, ~130 KB): Tempo-synced drawable 16-node volume shaper (ducking/gating with optional Aux 3/4 external sidechain trigger) plus 5-mode real-time time shaper (`Half-Time`, `Tape Stop`, `Reverse`, `Stutter`, `Scratch`).
* **`LoFiColor`** (`plugins/LoFiColor/`, ~150 KB): 5-module retro texture processor — Wobble (wow + flutter), signal-following Vinyl/Tape Noise, Bit-Depth & Sample-Rate Crush, Analog Drive + DC blocker, HP/LP Tone + Vintage Space, and 5 one-click presets.
* **`NoiseGate`** (`plugins/NoiseGate/`, ~116 KB): Noise Gate & Downward Expander with Hysteresis (`0–12 dB`), Floor, Ratio (`1:1–20:1`), Attack/Hold/Release, Sidechain HPF (`20–500 Hz`), and Aux 3/4 External Sidechain.
* **`TransientShaper`** (`plugins/TransientShaper/`, ~108 KB): Dual-envelope Attack (`-100..+100%`) and Sustain (`-100..+100%`) shaper with configurable Attack Speed, Release, Output Gain, and optional output Soft Clip.

#### Upgraded Stock Effects (100% Project-Compatible Defaults)
* **`Delay`** (`plugins/Delay/`, ~134 KB): Added classic stereo Ping-Pong cross-feedback bounce, Feedback HP (`20–2000 Hz`) & LP (`500–20000 Hz`) tone damping filters, smooth Input Ducking, fractional linear delay interpolation, and sample-rate buffer length fix.
* **`ReverbSC`** (`plugins/ReverbSC/`, ~103 KB): Added Pre-Delay (`0–150 ms` RT-safe ring buffer), 12 dB/oct Butterworth Low-Cut (`20–800 Hz`), M/S Stereo Width (`0–200%`), and Input Ducking in an upgraded 2×4 knob layout.
* **`Compressor`** (`plugins/Compressor/`): Wired OpenLoops' Aux 3/4 External Sidechain bus (`EXT SC 3/4` toggle + `processAudioBufferImpl`) directly into the compressor's detector chain (Tilt EQ, Mid/Side, Peak/RMS, Lookahead, Stereo Link).

---

### Audio Recording, Clip Editing & Mixing
* **RT-Safe Live Audio Recording (`AudioRecorder`):** Lock-free ring-buffer WAV capture onto armed `SampleTrack`s with live monitoring, Input Gain (`-24..+24 dB`), input modes (`Stereo`, `Mono L`, `Mono R`, `Mono Sum`), Count-In pre-roll (`0–4` bars), On-Input auto-threshold recording trigger, and Split-Take comping (`--mute-previous`).
* **Audio Clip Editor & Offline Audio Tools (`AudioTools`, `AudioToolsDialog`):** Peak/RMS/pitch analysis, Normalize, Trim Silence, Remove DC, non-destructive clip Gain/Pitch/Fade-In/Fade-Out/De-click modes (`None`, `Transient`, `Generic`, `Smooth`), WSOLA pitch-preserving Time-Stretch, Fit-to-Tempo, Fit-to-Bars, Duration-preserving Pitch-Shift, Transient Detection, Transient Auto-Slice onto the track, and Consolidate Range to WAV.
* **Mixer Strip Utilities:** Added per-channel Pan (`-100..+100%`), Stereo Separation (`-100..+100%`), Polarity Invert (`Ø`), and L/R Channel Swap (`⇄`) directly on mixer strips and via RPC/CLI.

---

### Workflow, UI & Editor Upgrades
* **Dockable & Tabbed Studio Workspace (`StudioDockWorkspace`):** Native Qt 6 split-pane & tabbed workspace hosting all 7 core studio panels (`Song Editor`, `Mixer`, `Piano Roll`, `Pattern Editor`, `Automation Editor`, `Controller Rack`, `Project Notes`) with slim dark title bars, drag-to-split dividers, drag-to-tab stacks, float/undock multi-monitor support, automatic layout persistence across restarts, floating plugin/instrument UI windows on top, `Reset Workspace Layout`, and an optional fallback toggle to classic MDI mode.
* **Workspace Layout Presets (`MainWindow`):** 1-click layouts in the toolbar and `View → Workspace Layout` (`Arrange` `Alt+1`, `Compose` `Alt+2` with tabbed `Piano Roll | Automation Editor`, `Beat` `Alt+3`, `Mix` `Alt+4`, plus `Free` custom mode).
* **Quick Command Palette (`Ctrl+K`, `CommandPalette`):** Fuzzy-search launcher to add any built-in or CLAP instrument, insert any built-in or CLAP effect onto the active mixer channel, switch workspace layouts, open studio tools, or run transport/session actions.
* **Live Session Telemetry Bar (`SessionTelemetryWidget`):** Compact toolbar strip showing clickable `Bars:Beats:Ticks` / `Min:Sec` position, Master Peak & click-to-reset Clip indicator, live full-graph DAG PDC latency pill, and live Recording/Armed status pill.
* **OpenLoops Dark Theme Polish (`data/themes/default/style.css`):** Unified modern slate-dark surfaces (`#0f131a` / `#141922` / `#1b2230`) with cyan (`#38bdf8`) focus & active accents across toolbars, sidebar, menus, inputs, and subwindows.
* **Automation Tier 1:** 1-click automation clip creation from any automatable control, CLAP last-tweaked parameter capture, per-segment curve bending, and inline Song Editor automation editing.
* **Automation Tier 2:** Shape/LFO generators, Ramer–Douglas–Peucker (RDP) point simplification, range scaling, and multi-point selection/editing.
* **Piano Roll:** 1-click Portamento/Slide notes and Slice/Knife tool polish.
* **Pattern Editor & Groove Designer:** 2D X/Y Feel Pad rhythm generator (`house`, `hiphop`, `trap`, `rock`, `breakbeat`) with multi-track steps, swing, humanization, bar-end fills, and style Drum Kit loader.
* **Song Editor:** Copy/cut/paste/duplicate clips, free clip trimming, hover handles, and `[FROZEN]` track badges.
* **Track Freeze / Bounce-in-Place (`TrackFreezer`):** Non-destructive offline render of instrument tracks (with optional pre-mixer mode and custom reverb tail) to frozen companion `SampleTrack` WAV clips, reversible with one click or CLI command.

---

### Engine, Hosting & Scripting
* **Lean Qt 6 / C++20 Fork:** Stripped ~70k+ LOC of legacy plugins, Qt 5 compatibility layers, bundled LADSPA suites, and Wine/VST2 bridges; core `openloops` Release binary is ~6.6 MB with fast Ninja incremental builds and 27/27 headless CTest suites passing with 0 compiler warnings.
* **Native CLAP Hosting (`ClapInstrument`, `ClapEffect`, `ClapManager`):** Lock-free RT event queues, sample-accurate automation, polyphonic note expressions, multi-bus sidechain routing, XWayland/X11 GUI lifecycle hardening, timer & POSIX FD extensions, main-thread activation, and immediate Instrument Plugins sidebar hot-reload.
* **Content & Plugin Manager:** Manifest-driven downloader plus direct local package import for `.clap`, `.sf2`/`.sf3`, `.deb`, `.zip`, and `.tar.*` archives.
* **Full-Graph DAG PDC & RT Safety:** Automatic Plugin Delay Compensation across Instruments, Track FX, Mixer DAG, and Aux 3/4 sidechain sends; lock-free RT `PlayHandle` retirement and `AsyncAudioJob` offline DSP seam.
* **Local JSON-RPC 2.0, CLI & Python SDK:** `OpenLoopsRpcServer` (`openloops-rpc`), `openloops-cli` (`python/openloops_cli.py`), and zero-dependency Python live-coding library (`python/openloops.py`).
* **Branding & Desktop Polish:** Vector OpenLoops Studio logo/icons/splash emblem, in-window KDE Plasma 6 menu bar fix, and GitHub Actions Linux Qt 6 CI workflow.
