# OpenLoops Studio — Producer Workflows Guide

This guide covers the modern production workflows built into OpenLoops Studio: live audio recording, offline audio clip tools, automation, Piano Roll / Pattern / Song editing, Track Freeze, Aux 3/4 sidechaining, and CLAP plugin management.

---

## 1. Live Audio Recording & Comping

OpenLoops Studio uses a lock-free ring buffer (`AudioRecorder`) to stream audio from **ALSA, JACK, PortAudio, or SDL** directly to WAV files without allocating or blocking on the real-time audio thread, with **zero-restart Input Device hot-swap** right inside the Audio Recorder dialog.

### Basic Recording Flow
1. Create or select a **SampleTrack** in the Song Editor (or open its `SampleTrackWindow` to use the compact `[R] Arm`, `[M] Mon`, and `● Recorder...` strip).
2. Arm the track (and optionally enable **Monitor** to hear live input through the track's mixer channel).
3. Configure recording options in the **Audio Recorder & Clip Editor** (`Ctrl+Shift+R`) or toggle recording directly in the Song Editor with **`Ctrl+R`**:
   * **Input Device:** Switch live capture inputs across ALSA/JACK/PortAudio/SDL with zero restart.
   * **Input Mode:** `Stereo (1+2)`, `Mono Left (1)`, `Mono Right (2)`, or `Mono Sum (1+2)`.
   * **Input Gain:** `-24..+24 dB`.
   * **Count-In:** `0–4` bars of automatic **audible metronome clicks** before capture begins (including clean parked Bar 1 Count-In so clips land right on Bar 1).
   * **On-Input Auto-Threshold:** Arm recording to wait automatically until input exceeds your chosen threshold (e.g. `-36 dBFS`), then start capturing seamlessly.
   * **Auto Punch-In/Out & Latency Compensation:** Punch in/out cleanly over a loop/selection range with automatic round-trip latency compensation.
4. Click **Record** (`Ctrl+R`) to start (the armed track automatically mutes existing clips while capturing to prevent bleed, restoring automatically when stopped) and **Stop** to finalize the WAV and place a `SampleClip` on the armed track.

### Multi-Take Comping, Take Lanes & Multi-Track Comp Groups

![Take Lanes and Multi-Track Comp Groups](images/takes_comp_groups.png)

When recording multiple passes on a `SampleTrack` (via **Split Take**, loop recording, or `addTakeClip`), each pass is stored on its own numbered **Take Lane** (`Take 1`, `Take 2`, `Take 3`…) underneath the top **Comp Lane (Lane 0)**:

1. **Collapsed Track View:** Even before you promote clips to the Comp Lane, the collapsed track automatically displays and plays your active audible take (the latest take, or whichever take is soloed) with a **`T<N>`** badge on the track header so the track is never blank.
2. **Expanding Take Lanes (`T<N>`):** Click the **`T<N>`** button on the track header to expand pixel-aligned 32 px sub-lanes underneath the cyan-tinted **Comp Lane (Row 0)**. Each take row shows:
   * **`Take N` / `Take N ★`:** Highlights the currently active audible take with a cyan left accent bar.
   * **`Use`:** One-click promotion of that entire take onto the Comp Lane (Row 0), clearing any active Solo so you immediately hear your promoted comp.
   * **`S` (Solo):** Audition an individual take lane without altering your comp.
   * **`Flat` (Flatten Comp):** Commits the Comp Lane (Row 0) as the track's final audio, removes all unused take lanes, and collapses the track cleanly.
3. **Swipe Comping & Auto-Crossfades:** Drag/swipe regions from any take lane (or run `openloops-cli comp swipe`) to assemble the best phrases onto Row 0 with automatic zero-click crossfades at every edit boundary.
4. **Multi-Track Comp Groups (`G1..G4`):** Recording multi-mic drums, stereo acoustic guitar, or vocal doubles? Click the **`G`** pill on Row 1 of each track and assign them to the same color-coded Comp Group (**`G1`–`G4`**, persisted in `.olp`). All tracks in a group stay 100% phase-locked:
   * Clicking **`T<N>`** expands/collapses the entire group together.
   * Clicking **`S`** solos the same take lane across every mic in the group.
   * Clicking **`Use`** or swipe-comping any region promotes the exact same take and time range across all grouped tracks simultaneously.
   * Clicking **`Flat`** flattens and cleans up the entire group in one click.
5. **Retrospective Audio Capture:** Even if you forgot to hit Record, dump the rolling input buffer (`openloops-cli record dump-retro --seconds 20`) straight onto a `SampleTrack` clip.

---

## 2. Audio Clip Editor & Offline Audio Tools

Double-click **any** `SampleClip` block in the Song Editor (even an empty one) or press **`Ctrl+Shift+R`** to open the **Audio Recorder & Clip Editor** pre-targeted to that clip and track (`Load Audio...` supports WAV, MP3, OGG, Opus, FLAC, AIFF, AU, CAF, VOX, and `.ds`).

* **Audition Playhead & Transport Feedback:** An animated emerald playhead sweeps across the waveform synced to selection bounds and clip pitch ratio, with live `▶ Playing...` / `■ Stop` feedback.
* **Unified 100-Step Global Undo / Redo:** Every destructive edit, recording take, and non-destructive clip property change records a labeled step on the global 100-step `ProjectJournal` timeline (`Ctrl+Z`, `Ctrl+Shift+Z` / `Ctrl+Y`, and the dockable `Undo History` panel) with immediate waveform and clip synchronization.

### Non-Destructive Clip Properties
Applied in real time during playback with zero file rewriting:
* **Gain (dB)** and **Pitch (`-24..+24 st`)**
* **Fade-In / Fade-Out (ms)** & fade curve shapes
* **De-Click Mode:** `0 = None`, `1 = Transient` (2 ms), `2 = Generic` (8 ms), `3 = Smooth` (20 ms)
* **Reverse**, **Invert Polarity**, **Swap L↔R**, **Mono Sum**, and **Reset Clip Props**

### Offline Processing & Analysis
* **Analyze:** Reports Peak dBFS, RMS dBFS, and detected fundamental pitch.
* **Normalize:** Scales clip peak cleanly to a target ceiling (default `-0.1 dBFS`).
* **Trim Silence:** Strips leading/trailing silence below a configurable dBFS threshold (default `-60 dBFS`).
* **Remove DC:** Eliminates DC offset cleanly before compression or clipping.

### WSOLA Time-Stretching & Pitch-Shifting
Built-in Waveform Similarity Overlap-Add (WSOLA) engine lets you warp audio clips without external plugins:
* **Fit to Bars:** Pitch-preserving stretch to an exact bar length (e.g., `0.5`, `1`, `2`, `4` bars at project or custom BPM).
* **Fit to Tempo:** Auto-detects (or accepts) source BPM and stretches to match project BPM.
* **Time-Stretch by Ratio:** Direct `0.25×..4.0×` stretch while preserving pitch.
* **Pitch-Shift:** Duration-preserving pitch shift (`-24..+24 semitones`).

### Transient Detection & Auto-Slice
* **Detect Transients:** Finds percussive/musical onset frames using configurable `sensitivity` (`0.0..1.0`) and `min_gap_ms` (default `60 ms`).
* **Auto-Slice on Track:** Splits a `SampleClip` directly on its `SampleTrack` into individual slice clips at every detected transient so you can rearrange, mute, or pitch individual hits immediately.

### Consolidate Range
* Renders any bar range `[start_bar, start_bar + bars)` of the active Song mix (plus configurable reverb/delay tail) to a new WAV clip on a fresh `SampleTrack`, with an option to mute the source tracks (`--mute-sources`).

---

## 3. Automation Workflows (Collapsible Lanes, Live Recording & Power Tools)

![Collapsible Inline Automation Lanes](images/automation_lanes.png)

### Tier 1 — Collapsible Lanes, Fast Creation & Live Recording
* **Collapsible Inline Automation Lanes (`A`):** Click the **`A`** button on any Song or Pattern track header (or right-click any knob/fader → **Create Automation Clip**) to expand dedicated inline automation lanes right beneath their owning track instead of cluttering the bottom of the arrangement.
* **Live Automation Recording (`●A` — Touch / Latch):** Toggle **`●A`** in the Song Editor toolbar (and pick `Touch` or `Latch` mode) to record live knob/fader movements directly into automation lanes using your mouse, keyboard, or mapped hardware MIDI controller.
* **CLAP / VST3 Last-Tweaked Capture:** Move any parameter inside a CLAP or VST3 plugin UI, then click **`+Last`** in the Song Editor toolbar to create an automation lane for the last-tweaked parameter immediately.
* **Per-Segment Curve Bending & Segment Drag:** Drag any segment vertically to shift both endpoints together, or drag the tension handle between two nodes to bend curves smoothly (exponential, logarithmic, S-curve, or linear) with 60 fps rendering and a live HUD value pill readout.
* **Inline Song Editor Editing:** Edit nodes and segment curves directly inside `AutomationClip` blocks in the Song Editor timeline without switching windows.

### Tier 2 — Power Tools (`AutomationEditor` & Clip Context Menu)
* **Shape & LFO Generators:** Generate synced Sine, Triangle, Saw, Square, Ramp, or Stepped automation shapes directly across a clip or selection.
* **Point Simplification (RDP):** Clean up dense recorded automation lanes using Ramer–Douglas–Peucker simplification while preserving curve fidelity.
* **Range Scaling:** Compress, expand, offset, or invert a selection's vertical min/max range in one step.
* **Multi-Point Selection:** Marquee-select and move, scale, or delete groups of automation points together.

---

## 4. Piano Roll, Pattern Editor Overhaul & Groove Designer

### Pattern Editor (Polymeter, Polyrhythm, Swing & Inline Step Graph)
* **Vector Step Pads:** Crisp bar-aligned rounded step pads with beat-group shading, live velocity fill bars, active playhead glow, and a `+ Add Instrument / Track` footer.
* **Per-Track Polymeter (`1..128` steps) & Polyrhythm (`1/8`, `1/8T`, `1/16`, `1/16T`, `1/32`, `5:4`, `7:4`):** Click any track's right-edge polymeter pill or context menu to set independent step counts and rhythmic subdivisions — each track loops independently inside the pattern.
* **Global Swing & Groove Tools:** Dial global Pattern Swing (`0..100%`) directly in the Pattern Editor toolbar, or apply **Euclidean**, **Fill Every N**, **Rotate**, **Humanize**, and **ASCII Step Input** (`X` accent, `x` hit, `o` ghost, `.` rest).
* **Inline Step Graph Editor:** Toggle **Graph** in the Pattern Editor toolbar to paint per-step **Velocity**, **Pan**, **Pitch**, and **Micro-Shift** directly underneath the active track's step pads.

### Piano Roll & Keyboard Preview
* **1-Click Portamento / Slide Notes:** Toggle the Slide flag on any note to glide pitch smoothly from overlapping notes (supported by native instruments and CLAP synths with note expressions).
* **Slice / Knife Tool:** Split notes cleanly at grid or free positions with visual snap feedback.
* **Instrument Keyboard Octave Selector:** Shift the `PianoView` computer-keyboard octave range directly inside any instrument track window.

### Rhythm & Groove Designer
Open via **`Tools → Rhythm & Groove Designer...`** (or directly inside the Pattern Editor):
* Drag across the **2D X/Y Feel Pad** (`Complexity` × `Intensity`) with live audition preview.
* Choose from **8 built-in styles:** `house`, `hiphop`, `trap`, `rock`, `breakbeat`, `blues`, `funk`, `reggaeton` — complete with **Variations**, **Sections** (Intro/Verse/Chorus/Bridge/Outro), and bar-end **Transitions/Fills**.
* Adjust **Swing**, **Humanize**, **Bar-End Fills**, **Bars (1–8)**, variation **Seed**, and per-lane toggles (`Kick`, `Snare`, `Hats`, `Perc`).
* Load matching style drum kits or apply directly to Pattern **`DrumRack`** / `Sf2Player` / CLAP drum instruments to write fully editable MIDI clips.

### Stackable MIDI FX Rack (FoxDot-Inspired) & Bake-to-MIDI
Open the **`MIDI FX`** tab inside any Instrument Track window (or program it live from Python via `track.midifx` / `./openloops-cli midifx`) to build a reorderable, zero-latency MIDI processing stack that works uniformly across every built-in and CLAP instrument:
* **7 Stackable MIDI FX Devices:**
  * **`Scale Lock`:** Snap or filter notes to 12 musical scales (Major, Minor, Harmonic Minor, Dorian, Phrygian, Phrygian Dominant, Lydian, Mixolydian, Pentatonic Minor/Major, Blues, Whole Tone) in Snap Nearest, Snap Up, Snap Down, or Filter Out mode — and automatically propagates its scale context to downstream diatonic devices.
  * **`Chord & Strum`:** Expand single notes into 14 chromatic chords **or 4 diatonic scale-degree chords** (`Diatonic Triad`, `Diatonic 7th`, `Diatonic Power`, `Diatonic Sus4`) with inversions (`0..3`), octave spread (`1..3`), timed strum (`0..120 ms` Up/Down/Alternate), and velocity ramp (`-50..+50%`).
  * **`Arpeggiator`:** Tempo-synced rates (`1/4..1/32` including triplets), 7 patterns (`Up`, `Down`, `Up/Down`, `Down/Up`, `Converge`, `Random`, `As Played`), octaves (`1..4`), gate (`10..150%`), swing (`0..75%`), per-step ratchets (`1..4x`), and step-0 accent.
  * **`Probability & Humanize`:** Deterministic seeded per-note probability (`0..100%`), velocity jitter, micro-timing delay (`0..40 ms`), and pitch randomization (stack before `Scale Lock` for always-in-key generative melodies).
  * **`Note Echo`:** Tempo-synced MIDI delay (`1/16..3/8`) with `1..8` repeats, velocity decay, chromatic or **Diatonic** scale-degree pitch shift (FoxDot `.offadd`), and alternating stereo pan spread.
  * **`Stutter`:** FoxDot-style `.stutter(n, dur, pan)` glitch/roll generator — slices an incoming note into `2..8` rapid hits (`1/8..1/64`) with ping-pong stereo pan, velocity ramp, and optional chromatic/diatonic pitch climb.
  * **`Follow Track`:** Cross-track reactivity (FoxDot `p2.follow(p1)`) reading a lock-free pitch bus from any other track in **`Follow Root`** (pitch-class transpose), **`Follow Chord`** (expand trigger into source track's held chord), or **`Follow Scale`** mode.
* **Universal `When` Cycle Conditions (FoxDot `.every()` / Elektron Trig Conditions):** Every device supports `Always`, `Every N Notes`, or `On Bar X of Y` (e.g. `Stutter` on `Bar 4 of 4` for automatic bar-4 fills).
* **1-Click Bake to MIDI:** Click **`Bake to MIDI`** (or call `track.midifx.bake()`) to render the entire MIDI FX stack deterministically into editable Piano Roll notes and automatically bypass the chain.

### Bitwig-Style Inline Modulators (`MOD` Strip & Live Knob/Fader Rings)
Click the **`MOD`** pill in the top bar of any Instrument Track window (or program it via `track.mod` / `./openloops-cli mod`) to expand an inline collapsible Modulator Rack right beneath the instrument/FX tabs — staying visible across every tab (`Plugin`, `ENV/LFO`, `FX`, `MIDI FX`, `MIDI`):
* **5 Stackable Modulator Devices (up to 8 per track):**
  * **`LFO`:** Tempo-synced (`1/32..8 Bars`) or free-running (`0.05..30 Hz`), 6 waveforms (`Sine`, `Triangle`, `Saw Up`, `Saw Down`, `Square`, `S&H`), bipolar/unipolar toggle, smoothing, phase offset, note retrigger (including MIDI FX–generated notes), and live 30 fps mini-oscilloscope.
  * **`Macro`:** Single high-resolution macro dial (`0..1` or bipolar `-1..+1`) to sweep multiple synth, FX, and mixer parameters together at different bipolar depths.
  * **`Env Follower`:** Real-time audio envelope follower reading either the track's own output (`Self`) or any Mixer Channel (`ch 0..N`) with Attack, Release, Gain, and **Invert / Duck** mode for instant sidechain filter or fader pumping.
  * **`Step Seq`:** Interactive 2–16 step tempo-synced bar sequencer (click/drag bars directly with 1-step undo) with smoothing and note retrigger.
  * **`Random`:** Deterministic seeded Sample & Hold / smooth organic drift modulator.
* **Bitwig-Style `⊕` Mod Mapping Mode:** Click any modulator's glowing **`⊕`** button (press `Esc` to exit):
  * **Click-drag vertically** on any knob, slider, or **Mixer Fader** anywhere in the DAW to assign bipolar modulation depth (`-100%..+100%`) with a live readout (`LFO 1 → Cutoff: +42%`) and 1-step Global Undo.
  * **Scroll wheel** over a control in Mapping Mode for ±5% (±1% with `Ctrl`) depth nudges, or **double-click** to unmap that modulator immediately. Right-click any modulated knob or fader → **Clear Modulations** to detach all routes cleanly.
* **Live Modulation Overlays & Native `CLAP_EVENT_PARAM_MOD`:** Base knob needles and fader caps stay anchored to your editable base/automated value while glowing **cyan** (positive) and **amber** (negative) arcs/bars plus a bright live white dot show stacked modulation in real time. For CLAP plugins declaring `CLAP_PARAM_IS_MODULATABLE` (such as Surge XT, Vital, or Odin 2), OpenLoops forwards non-destructive **`CLAP_EVENT_PARAM_MOD`** directly so native plugin UIs render modulation rings natively — and tweaking a knob inside a native CLAP GUI during Mapping Mode auto-maps it immediately.

### Song Editor & Self-Contained `.olp` Project Bundles
* **Self-Contained ZIP `.olp` Bundles:** Every `.olp` project is saved as a portable ZIP archive (`project.xml` + `media/` folder) that automatically bundles all referenced audio samples, recorded takes, and Loop Deck audio layers so projects open cleanly on any machine even if the original WAV files are moved or deleted.
  * **Optional Custom SoundFonts (`.sf2`/`.sf3`):** In the Save dialog, check **"Include custom SoundFonts (.sf2/.sf3)"** to bundle third-party SoundFonts alongside your project while keeping factory/bundled SoundFonts excluded automatically.
  * **CLI Bundling & Backward Compatibility:** Convert any existing project into a self-contained bundle with `openloops makebundle input.olp output.olp [--include-soundfonts]`. Legacy XML `.olp` and upstream LMMS `.mmp`/`.mmpz` files continue to load seamlessly.
* **Clip Editing:** Copy, cut, paste, and duplicate clips; drag clip edges for free non-destructive trimming with hover handles.
* **Track Freeze / Bounce-in-Place:** Open a track's gear menu → **Freeze Track** to render heavy instrument + FX chains offline via `TrackFreezer` into a companion `[FROZEN]` `SampleTrack` WAV clip and mute the live instrument. Click **Unfreeze Track** at any time to restore live editing (with optional WAV cleanup).

---

## 5. Mixer, Dedicated Pre-Capture `IN` Strip, Aux 3/4 Sidechaining & Automatic DAG PDC

![Modern Responsive Dark Mixer Console](images/mixer_console.png)

OpenLoops Studio features a unified, responsive dark **Mixer Console** (`F9` to toggle as a bottom drawer, or `Alt+4` for full-height `Mix` layout) where the pinned **`IN`** strip, **`Master`**, and all numbered channels share clean dark styling, responsive vertical faders, peak meters, and quick-access channel utilities.

### Dedicated Pre-Capture `IN` Strip & Live Monitor Pills
OpenLoops Studio pins a dedicated **`IN`** channel strip on the far left of the Mixer (next to `Master`) so you can condition live microphone, guitar, or synth hardware input *before* it reaches Song recording, the Loop Deck, the Flow Ribbon, or live monitoring:

![Mixer Pre-Capture IN Strip](images/mixer_input_strip.png)

* **Channel Routing & Gain:** Choose `Stereo`, `Mono L`, `Mono R`, or `Mono Sum`, and trim **Input Gain** (`-24..+24 dB`) with a live stereo meter.
* **Signal Conditioning:** One-click **DC Offset Removal (`DC`)**, **Rumble High-Pass Filter (`HPF`: Off / 40 / 80 / 120 Hz)**, and **Phase Invert (`Ø`)**.
* **Direct Monitoring (`MON`):** Audition your conditioned + Input FX signal directly through Master (automatically skipped if an armed `SampleTrack` is already live-monitoring or during offline song export).
* **Latency Compensation (`Lat Auto` + Custom `ms`):** Toggle automatic round-trip latency compensation and dial a custom fine latency offset (`-250..+250 ms`) persisted right in your `.olp` project.
* **Pre-Capture Input FX Chain:** Click the `IN` strip to open its dedicated **Effects Chain** rack in the Mixer — insert `NoiseGate`, `ParametricEq`, `Compressor`, or any CLAP amp sim / preamp to shape the input signal before capture.
* **Live `IN` Monitor Pill (Song Editor & Loop Deck):** Both the Song Editor toolbar and Loop Deck bar feature a compact **`IN [meter] MON`** pill — click **`MON`** to toggle direct monitoring from anywhere, or click **`IN`** / the live meter to jump straight to the Mixer `IN` strip.

### Mixer Strip Utilities
Every mixer channel strip includes quick-access utilities:
* **Pan (`-100% L .. +100% R`)**
* **Stereo Separation (`-100% Mono .. 0% Normal .. +100% Wide`)**
* **Polarity Invert (`Ø`)**
* **L/R Channel Swap (`⇄`)**

### Setting Up Aux 3/4 External Sidechain
OpenLoops routes sidechain sends into each destination mixer channel's **Group 1 (Aux 3/4)** buffer with automatic PDC alignment.

1. Route your trigger track (e.g., Kick) to Mixer Channel `1` and your target track (e.g., Bass or Pad) to Mixer Channel `2`.
2. Create a **Sidechain Send** from Channel `1 → 2` (in the Mixer UI, or via CLI: `./openloops-cli mixer sidechain 1 2`).
3. Insert any sidechain-capable effect on Channel `2` and enable its external sidechain switch:
   * **`Compressor`** → toggle **`EXT SC 3/4`**
   * **`NoiseGate`** → toggle **`External Sidechain (Aux 3/4)`**
   * **`GrooveShaper`** → toggle **`Sidechain Trigger`**
   * **`ClapEffect`** → any CLAP plugin declaring an auxiliary sidechain audio port automatically receives Aux 3/4.

### Audio Routing Matrix, Pre-FX / Pre-Fader Sends & External Bus I/O
Click the compact **`I/O`** button next to `+` in the Mixer to open the opt-in **Audio Routing Matrix** (`RoutingMatrixDialog`) for full-graph bus routing, headphone cueing, IEM monitor mixes, and PipeWire/JACK bus ports:

![Audio Routing Matrix](images/routing_matrix.png)

* **3-Stage Per-Send Tap Points:** Left-click any send cell to cycle **`POST`** (Post-Fader) → **`PF`** (Pre-Fader / PFL Cue — taps *after* FX but *before* channel volume & mute) → **`FX-`** (Pre-FX — taps *before* the channel's FX chain with automatic Pre-FX PDC alignment) → **`SC`** (Sidechain Aux 3/4) → Off.
* **Connection Inspector Popover:** Right-click any send cell to adjust **Tap Point**, smooth **Level** (`0–100%`), **Per-Send Mute** (silences the send without losing its dialed-in level), **Independent Send Pan** (`L100..C..R100`), **Mono Sum**, **Sidechain**, or **Remove**.
* **Multi-Channel Hardware Outputs (`Out 1–2`..`Out 15–16`):** Click any `Out` column cell to bind a bus directly to a stereo hardware output pair (e.g., `Master → Out 1–2` for Main PA and `Cue → Out 3–4` for headphones or drummer click track—even when `Cue` is disconnected from `Master`).
* **Named PipeWire / JACK Bus Ports (`JACK ON`):** On Linux with JACK or PipeWire-JACK, toggling **`JACK`** on any bus dynamically registers a named stereo output port pair (`bus_<idx>_<name>_L/R`) visible in `qpwgraph` / `Helvum` alongside OpenLoops' standard stereo OS input.
  * *Linux Pro Audio tip:* For a 4+ output USB audio interface on PipeWire, switch the interface's profile to **Pro Audio** in `pavucontrol` so `Out 3–4` and low-latency 64–128 sample buffers are exposed directly.
* **1-Click Routing Presets:** Use the **Routing Presets** dropdown (or `openloops-cli mixer preset <name>`) to configure common pro setups instantly:
  * `dj_main_cue` — `Deck A` & `Deck B` routed post-fader to `Master (Out 1–2)` and pre-fader to an isolated `Cue (Out 3–4 / JACK)` bus.
  * `live_click_iem` — Isolated `IEM / Click` bus bound to `Out 3–4` and exported as a named JACK port.
  * `stems_bus` — Color-coded `Vocals`, `Drums`, `Bass`, `Other` buses summed into a `Stems` sub-bus.
  * `studio_stereo` — Standard stereo `Master (Out 1–2)` setup.

### Full-Graph DAG PDC
OpenLoops automatically traverses the entire audio graph — Instruments, Track FX, Mixer Channel FX, Pre-FX / Pre-Fader / Post-Fader parallel buses, and Aux 3/4 sidechain sends — inserting exact sample-accurate delay compensation buffers wherever paths have unequal latency (such as `Limiter` lookahead or oversampled CLAP plugins). Inspect live latency paths anytime via `./openloops-cli pdc`.

---

## 6. CLAP Plugins, Preset Browser & Content Manager

Open via **`Tools → Content & Plugin Manager...`**:
* **1-Click Starter Catalog (`data/content/catalog.json`):** Stream-downloads official upstream open-source releases (e.g., **Surge XT**, **OB-Xf**, **Odin 2**, **Dexed**, **Dragonfly Reverb**, **MuseScore General SF3**), verifies per-platform SHA-256 checksums, automatically extracts `.deb` / `.zip` / `.tar.*` packages (including companion `usr/share/` factory patches and wavetables), and supports clean multi-file uninstall.
* **Local Package Import:** Import `.clap` bundles, `.sf2`/`.sf3` SoundFonts, or downloaded archives (`.deb`, `.zip`, `.tar.gz`, `.tar.xz`, `.tar.zst`, `.tar.bz2`) directly into your OpenLoops user plugin directory.
* **Instant Hot-Reload:** Newly installed, uninstalled, or rescanned CLAP instruments and effects update immediately in the Instrument Plugins sidebar and Mixer without restarting OpenLoops Studio.
* **Built-In CLAP Preset Selector (`◀` / `Presets ▾` / `▶` / `Save`):** Every CLAP instrument and effect header includes a compact preset bar:
  * **Native CLAP Preset Discovery & Load:** For plugins supporting `CLAP_PRESET_DISCOVERY` and `CLAP_EXT_PRESET_LOAD` (such as **Surge XT**'s 2,955 factory presets), presets are lazily indexed, searchable by name/category/creator, steppable with `◀` / `▶`, and kept in two-way sync when switching patches inside the plugin's native GUI.
  * **Universal User Presets (`Save`):** For *any* CLAP plugin supporting `clap.state` (even plugins without native CLAP preset discovery), click **`Save`** to store a `.clapstate` user preset under `presets/CLAP/<plugin-id>/` and browse/recall it right alongside factory patches.
  * **Project Persistence:** The active CLAP preset name is saved alongside the plugin state in `.olp` projects.

---

## 7. Full-Width Main Stage, Bottom Mixer Drawer (`F9`), Exposé Overview (`F10`) & Command Palette (`Ctrl+K`)

![Full-Width Main Stage with F9 Bottom Mixer Drawer](images/mixer_drawer.png)

* **Full-Width Main Stage & Bottom Mixer Drawer (`F9`):**
  * Core editors (`Song Editor`, `Piano Roll`, `Pattern Editor`, `Loop Deck`, `Automation Editor`) occupy a full-width tabbed **Main Stage** so timelines and piano rolls get maximum horizontal breathing room.
  * **Collapsible Bottom Mixer Pane (`F9` / `Ctrl+5`) & Always-Visible Mini Meter Strip:**
    * When **collapsed** (`32 px`), the bottom **Mini Meter & Mute Strip** (`MixerPanel`) stays docked along the bottom edge, pinning **`IN`** (live audio input) and **`Master`** on the left followed by a horizontally scrollable strip of **all mixer channels**, plus **`+`** (add channel), **`I/O`** (Routing Matrix), **`↗`** (undock for dual monitors), and **`▲ Mixer`**.
    * Each channel chip displays a color-coded **stereo L/R live peak meter** (emerald → amber → red clip hold) in a single custom-painted widget: **click** to Mute/Unmute immediately, **`Shift+Click` / Right-click** to Solo (or toggle Direct Monitor on `IN`), and **double-click** to expand the Mixer and focus that channel's FX rack.
    * When **expanded**, drag the top resize grip to adjust drawer height (persisted across sessions). Expanding Mixer (`F9`) automatically collapses Flow Ribbon (`F8`) and vice versa so your main editor keeps maximum vertical space.
  * Press **`F8`** (or click **`Flow`** in the top toolbar) to open the **Global Bottom Audio + MIDI Flow Ribbon** (`FlowRibbonPanel`) — a 23-minute (`2²⁶` frames @ 48 kHz) stereo Audio + 65k-event MIDI retrospective idea catcher with a 14 px interactive **Activity Minimap**, zoom/pan/phrase-jump (`⏮` `◀` `▶` `⏭` `−` `+` `Fit`), native trackpad pinch-to-zoom, looping **Preview**, and 1-click extraction to **`→ Song`**, **`→ Pattern`**, or **`→ Loop`**. Collapsing the pane automatically stops retrospective capture (0% idle CPU, zero hidden mic listening) while preserving captured audio/MIDI, with an optional **`📌`** (*Pin Listen*) toggle.
  * **Drag to Split / Tab / Float:** Drag any panel's title bar to split vertically/horizontally, stack as tabs, or float (`⧉`) onto a second monitor. Your layout persists automatically (`View → Workspace Layout → Reset Workspace Layout` restores defaults).
* **Floating Instrument & FX Windows (`📌` Pin & `F12` Hide All):**
  * Instrument and effect windows float cleanly inside the studio bounds (never clipped off-screen or tiled awkwardly).
  * Click **`📌`** on any floating window's title bar to pin it on top while you tweak notes or automation, or press **`F12`** to toggle **Hide All / Restore All** floating windows in one keystroke.
* **KDE-Style Exposé Overview (`F10` or Top-Left Hot Corner):**

![KDE-Style Exposé Overview with Live Search](images/expose_overview.png)

  * Press **`F10`** (or flick your mouse to the **top-left hot corner** of the studio canvas, or click the **`⊞`** Overview button in the top toolbar) to open a frosted-glass **Exposé Overview** of every open floating synth and effect window.
  * Windows are rendered as proportional, borderless live thumbnails with soft drop shadows and overlapping bottom-center icon badges.
  * Start typing immediately into the centered **`Search...`** bar to filter open windows by name, click any thumbnail to bring it straight to the front, or press **`Esc`** to dismiss.
* **Workspace Layout Presets:** Use the segmented toolbar switcher or **`View → Workspace Layout`** to apply a clean layout in one click:
  * **`Arrange` (`Alt+1`):** Full-width Main Stage (`Song Editor`) with collapsible `F9` Mixer drawer
  * **`Compose` (`Alt+2`):** Song Editor (left, 46%) + tabbed `Piano Roll | Automation Editor` (right, 54%)
  * **`Beat` (`Alt+3`):** Pattern Editor (top, 54%) + Mixer (bottom, 46%)
  * **`Mix` (`Alt+4`):** Compact Song timeline (top, 30%) + Full-height Mixer (bottom, 70%)
  * **`Free`:** Keep your current custom split/tab arrangement untouched
* **Quick Command Palette (`Ctrl+K`):** Press `Ctrl+K` (or click **`Quick Ctrl+K`**) from anywhere to fuzzy-search and immediately add built-in or CLAP instruments, insert built-in or CLAP effects onto the active mixer channel, switch or reset workspace layouts, open tools, or trigger transport/session commands.
* **Global 100-Step Undo/Redo & Dockable History Panel (`Ctrl+Z` / `Ctrl+Shift+Z` / `Ctrl+Shift+H`):**
  * **Main Toolbar Pill (`↩` / `↪` / `▾`):** Always visible in the top toolbar with live action labels (`Undo: Bake MIDI FX — Lead`) and a quick 20-step History dropdown to jump back N steps in one click.
  * **Dockable `Undo History` Panel (`View → Undo History` / `Edit → Undo History...` / `Ctrl+Shift+H`):** Full 100-step scrollable history with category badges (`Notes`, `Param`, `MIDI FX`, `FX`, `Track`, `Automation`), timestamps, click-any-step jump-to-state, and atomic macros (e.g., 1 `Ctrl+Z` undoes `Bake to MIDI` and re-enables the MIDI FX rack, or restores a deleted track or effect).
* **Live Session Telemetry Bar:** Right inside the top toolbar:
  * **Position Pill:** Click to switch between `Bars:Beats:Ticks` and `Min:Sec.ms`.
  * **Master Peak / Clip Pill:** Shows live peak hold in dBFS and latches red on `CLIP`; click to reset.
  * **PDC Pill:** Shows total Master DAG PDC latency in milliseconds (hover for sample count, click to open Mixer).
  * **REC Pill:** Shows `ARMED`, `COUNT`, `WAIT IN`, or live `REC MM:SS` timer; click to open Audio Recorder & Editor.
  * **MIDI Pill & Docked Right-Side Tabbed MIDI HUD (`Ctrl+Shift+M`):** Shows connected external MIDI input count (`MIDI 1`) and flashes live incoming notes/CCs/bend/program badges (`● C4 98`, `● CC74 82`, `● PB +25%`). **Left-click** the top-right `MIDI` pill — or click **`◀ MIDI`** next to `▲ Flow` / `▲ Mixer` in the bottom-right bar — to toggle the collapsible right-side **Tabbed MIDI HUD** (`~276 px` wide, one tab per connected controller, per-device routing mode, explicit track channel pin `Ch: All / 1–16`, `[Song]`/`[Pattern]` track navigator, `.xpf` preset browser, touch-draggable 2×4 live controls with amber Pickup Mode catch bars, and live pad activity). **Right-click** the `MIDI` pill for the quick routing popover.
* **Plug-and-Play MIDI Routing, Zero-Click Defaults & Hardware Knobs/Transport (`Edit → Settings → MIDI` & MIDI Pill):**
  * **Zero-Click Startup Session (`default.mpt`):** New projects open with **`Grand Piano`** (SoundFont `sf2player`, auto-focused on launch) and **`WaveForge Organ`** (with 4 pre-mapped performance macros: `DRAWBARS`, `LESLIE`, `DRIVE`, `SUB/PERC`) in the Song Editor, plus **`DrumRack`** in `Pattern 0`.
  * **Generic 2-Rule Channel Routing & Unified `Track < / >`:** Any track explicitly pinned to a MIDI channel (`Ch 1–16` in its `MIDI` tab) receives notes/CCs on that channel directly without hardcoding synth names; all other tracks (`All`) follow the focused track (marked with a **3 px emerald focus stripe**). Press **`Track <` / `Track >`** (`CC 14/15` or DirectLink `CC 110/111`) to step smoothly through all **Song** tracks followed by all **Pattern** tracks without forcing tab switches. Smart Ch 2/10 fallback and USB pad controller auto-routing (`MPD`, `LPD`, `Launchpad`, `BeatStep`, `Maschine`, etc.) remain overridable per device (`Auto`, `Follow Focus`, `Pin to DrumRack`) from the **MIDI Pill**. Internal virtual ports like `Midi Through` default to off.
  * **Universal `PGM` (`.xpf`) Preset Switching, Auto-Mapped Knobs, Pickup Mode & Transport:** Sending `MidiProgramChange` (`0xC0`, e.g., Oxygen **`Select → PGM` + `−/+`**) switches `.xpf` factory/user presets on the focused instrument track (such as all 36 `WaveForge` patches) RT-safely on the main thread, while passing native General MIDI program changes through to `Sf2Player`. Standard hardware CCs (`CC 7` Volume, `CC 10` Pan, `CC 64` Sustain, `CC 1` Mod Wheel, `CC 74/71/73/72` & `CC 20–23` → WaveForge Macros 1–4 or SF2 Cutoff/Res/Attack/Release, `CC 91/93` Reverb/Chorus) and Oxygen/standard Transport buttons (`CC 113` Loop, `CC 114` Rewind, `CC 115` Fast Forward, `CC 116` Stop, `CC 117` Play, `CC 118` Record, plus MIDI Start/Stop) work immediately unless overridden by explicit MIDI Learn. **Knob Pickup Mode (Soft Takeover)** prevents sudden jumps when switching tracks, **Velocity Curves** (`Linear` / `Soft` / `Hard` / `Fixed 100`) tailor keyboard/pad feel, and **MIDI Clock Out (`24 PPQN` + Start/Stop)** syncs external hardware synths and drum machines.
  * Unplugging and re-plugging USB MIDI devices automatically restores both Auto-Play routing and explicit track/controller `inports` across shifting ALSA client IDs (`20:0 → 28:0`), and preserves unplugged bindings in project XML.

---

## 8. Live Performance Loop Deck, Flow Ribbon & Virtual Pattern States {#loopdeck}

Open the opt-in **Loop Deck** from **`View → Loop Deck`** (or `Ctrl+K → Loop Deck`). When the Loop Deck is closed and idle, its engine and capture ring consume zero audio-thread overhead — classic linear LMMS/OpenLoops workflows stay untouched.

![OpenLoops Studio Loop Deck with Flow Ribbon and Polar Layer Grid](images/loop_deck.png)

### Exclusive Transport & Built-In Metronome
* **Exclusive Song ↔ Loop Deck Playback:** Starting live Loop Deck playback, recording, or recalling a State automatically stops Song Editor playback; pressing Play in the Song Editor automatically stops live Loop Deck slots while playing any Virtual Pattern State blocks arranged on the Song timeline.
* **Tempo, Tap Tempo & Click:** Dial BPM directly, tap **`Tap`** in time, or toggle **`Click`** (right-click for Soft / Medium / Loud click level) with live bar/beat pulse dots and **`Locked`** or **`Free → Auto-BPM`** clock modes.

### Audio & MIDI Loop Cards and Peelable Overdub Layers
* **Circular Phase Rings & `/ T-1 / T / T+1 /` Capture Mode:** Click any loop's Phase Ring to cycle **`Record → Play → Overdub`** quantized to `Free`, `1 Beat`, `1 Bar`, or `Cycle`. Use the toolbar **`T-1` | `T` | `T+1`** pill to switch between **Retro Previous Cycle (`T-1`)** (clicking during cycle `T` immediately commits the exact completed previous cycle `T-1` as a new peelable layer), **Retro Current Cycle (`T`)** (arms `RETRO T` to capture the full current cycle at the next wrap), and **Live (`T+1`)** (classic forward overdub). Drag the ring's phase handle (`Shift`+drag) to rotate phase non-destructively.
* **Flexible Lengths & Polymeter:** Choose open-ended **`Auto`** length (adopts the exact bars you played) or fixed **`1–64` Bars** and polymetric cycles like **`7/16`**.
* **Live-Synced Routing:** Route Audio loops to any **Mixer Channel** (live-synced as channels are added, removed, or renamed) and MIDI loops to any **Instrument Track**.
* **Peelable Overdub Layers:** Every overdub pass lands as an independent layer (`L0`, `L1`, `L2`…) with instant mute dot, volume trim, **`↗` Open in Audio Editor** (live write-back with Global Undo), phase slip (`±1 Step` / Reset), reverse/half/double speed, **`Move Layer to Loop ▸`** (move to any compatible loop or split into a new loop with automatic State migration), and **`Split Layer to Song Track`**.
* **Loop Inspector:** Select any loop card to adjust length, `1/2x`/`2x`/`Rev`, beat/step phase slip, `Sync` to master clock, Euclidean rhythmic **`Gate`**, **`Export to Song`** / **`Export Lanes`**, or toggle **`Polar Sync`**.

### Flow Ribbon (Scrolling Idea Stream, Intact Overlapping Tags & Aligned Extraction)
The **Flow Ribbon** continuously records up to **64 bars** of live Audio + MIDI history so you can jam freely without pressing Record and harvest your best takes afterward:
* **Freeze, Zoom & Audition:** Drag across any bars (or click **`Freeze`**) to pause scrolling, mouse-wheel zoom and `Alt`/middle-drag pan across up to 64 bars, adjust snap (`Bar`, `Beat`, `1/8`, `1/16`, `Free`; hold `Shift` for finer snap), and press **`Space`** (or **`▶ Preview`**) to audition your selection in a seamless loop before extracting.
* **Intact Overlapping Section Tags:** When you jam over Song Editor Virtual Pattern States (even irregular overlapping sections like an 8-bar `Verse` overlapped by a 2-bar `Fill`), the Flow Ribbon records each section as an intact color-coded span auto-packed into compact micro-rows above the waveform. Click any tag pill once to select its full span cleanly.
* **Align as Played (`Align`):** Enabled by default — stores musical clock metadata with the rolling capture so extracting a phrase preserves its exact played phase inside loops (including placing a shorter 2-bar fill in-position inside a 4-bar or 8-bar loop with micro-faded edges) or drops it at its exact recorded Song timeline tick.
* **Flexible Target Selector:** Choose where to send your selection directly from the Flow bar: **`→ New Loop`**, **`→ Layer: <Any Loop>`**, **`→ New Song Track`**, or **`→ Song: <Existing Audio/MIDI Track>`**, then click **`Extract`**.

### Concentric Polar Layer Grid (`Polar Sync`)
Click **`Polar Sync`** in the Loop Deck inspector to open the interactive **Polar Layer Grid**:
* Each layer in the selected loop (`L0`, `L1`, `L2`…) is rendered as a concentric ring of polar cells lit by its real audio energy or MIDI hits, swept by a live radial playhead needle.
* Switch grid resolution between **`Auto`**, **`Steps`**, **`Beats`**, and **`Bars`**.
* **Drag any ring clockwise or counter-clockwise** to slip that layer's phase live by step/beat/bar (`Shift`-drag for fine 1/16th steps; **right-click** a ring to reset its phase to `0`).

### Latched States, Momentary FX & Song Editor Virtual Pattern Rows
* **States & Momentary FX:** Click **`+ New State`** to capture your current loop/layer mutes and transforms as a named section (`Intro`, `Verse`, `Chorus`, `Bridge`…). When you tweak layers on an active State, it highlights amber (`● Verse*`) and enables **`Save "Verse"`** to update it cleanly. Hold **`Fill`** (16th stutter), **`Wash`** (stereo shimmer swell), or **`Tape Stop`** (exponential brake + phase snap-back) for live performance transitions, or click **`MIDI Learn`** to bind hardware footswitches (`Tap` = Rec/Play/Overdub, `Double-Tap` = Stop, `Hold` = Undo Layer) and pads.
* **Live-Linked Virtual Pattern Rows in Song Editor:** Every Loop Deck State automatically appears as its own **Virtual Pattern** row (`Intro`, `Verse`, `Chorus`…) in the Song Editor:

![Loop Deck Virtual Pattern Rows in Song Editor](images/loop_state_song.png)

  * Place, resize, trim, or duplicate State blocks just like standard Pattern clips — editing a State in the Loop Deck updates every block live, and renaming works two-way.
  * **Exact Solo Routing:** Soloing a Virtual Pattern row plays only that State's Audio loops and referenced MIDI instruments (respecting explicit instrument mutes while silencing unrelated clips).
  * **Right-Click Options:** Jump directly to **`Edit State in Loop Deck`**, or choose **`Unpack to Editable Tracks`** to convert any Virtual Pattern block into standard editable `SampleClip` / `MidiClip` blocks on normal tracks.

### Distraction-Free Stage Mode (`F11`) & Silent Pitch Tuner
Press **`F11`** (or click **`Stage`**) to switch the Loop Deck into full-focus **Stage Mode**:

![OpenLoops Studio Loop Deck Stage Mode](images/loop_deck_stage.png)

* Strips editing toolbars and expands the Phase Rings to **180 px** alongside a giant **`BAR · BEAT`** counter, BPM badge, **`NEXT: <STATE> >Xb`** quantized countdown, **`Click`** toggle, and a live off-RT **`Tuner`** (`A4 · +0¢`) reading directly from your audio input. Press **`F11`** or **`Esc`** to return to Studio Split view.

---

## Real-Time Elastic Audio Warping & Piecewise Warp Markers
Open any audio clip in the **Audio Clip Editor** (double-click a `SampleClip` or right-click → **`Audio Tools...`**) to stretch and pitch-shift audio non-destructively in real time:

![Elastic Audio Warp Markers Editor](images/warp-markers-editor.png)

* **Enable Warp (`⚡ Warp`):** Toggle **`⚡ Warp`** in the Audio Clip Editor toolbar (or right-click any `SampleClip` → **`Toggle Real-Time Warp`**). Playback automatically syncs to project BPM changes using a lock-free, RTSan-verified WSOLA engine.
* **Independent Pitch & BPM:** Adjust **Clip BPM**, **Pitch Semitones**, and **Fine Cents** without altering the underlying audio file on disk.
* **Piecewise Warp Markers:** Click **`+ Markers`** to drop beat-aligned golden-amber warp flags along the waveform's beat ruler, or drag any flag left/right to tighten timing on individual hits or phrases (click **`Clear`** to reset). Every warp edit is wired into **Global Undo**.

---

## Collapsible Song Editor Folder / Bus Tracks
Organize multi-track arrangements (Drums, Guitars, Synths, Vocals) into collapsible groups routed to shared Mixer buses:

![Collapsible Song Editor Folder and Bus Tracks](images/folder-bus-tracks.png)

* **Create & Group Tracks:** Click the **Add Folder / Bus Track** button on the Song Editor toolbar, or open any track's gear menu → **`Folder / Bus ▸ Move to New Folder Bus`** (or move into an existing folder).
* **Automatic Bus Routing:** Adding a child track automatically routes its Mixer output to the Folder's dedicated **Bus Mixer Channel**, syncing **rename**, **Bus Volume**, **group Mute**, and **group Solo** (soloing a folder keeps its unmuted children audible; soloing a child keeps its parent bus channel open).
* **Collapse & Overview:** Click **`▾` / `▸`** on the folder header to collapse/expand child tracks (and their automation sub-lanes). Translucent color-coded clip overview bars remain visible on the Folder row when collapsed, and grouped child tracks display a 4 px color-coded hierarchy stripe on the left.

---

## Piano Roll Scale Snap, Strum, Humanize & Velocity Ramp
Modernized MIDI composition tools built directly into the Piano Roll:

![Piano Roll Scale Snap and Velocity Ramp](images/pianoroll-scale-snap.png)

* **Scale Highlighting & Scale Snap:** Choose a **Key** (e.g. `C`) and **Scale** (e.g. `Major`, `Minor`, `Dorian`, `Pentatonic`, etc.) to highlight in-scale rows with cyan tonic/root-row markers. Toggle the **`Snap`** pill next to the Scale dropdown to lock newly drawn notes, vertically dragged notes, hover preview, and chord-stamp voices (diatonic chords) to the active scale.
* **Note Tools Menu (all wired into Global Undo):**
  * **Snap to Scale:** Quantizes existing selected notes onto the active scale.
  * **Strum Chords...:** Strums simultaneous chord notes **Up**, **Down**, or **Alternate** with adjustable tick spacing, velocity ramp, and aligned chord release.
  * **Humanize... (`Shift+H`):** Adds subtle timing, velocity, and length variation.
  * **Velocity Ramp... (`Shift+V`):** Applies linear, exponential, or logarithmic velocity ramps (plus 1-click **Crescendo** and **Decrescendo** presets).

---

## Bundled Chiptune CLAP Pack & Generic CLAP UI
OpenLoops Studio bundles **`openloops-chiptune.clap`** (`123 KB`, zero external dependencies) out of the box alongside **OB-Xf** (488 factory `.fxp` patches), **Dexed** (32 DX7 cartridge voices), and **FluidMono** (General MIDI SoundFont):

![Bundled Chiptune CLAP Pack with Upgraded Generic CLAP UI](images/chiptune-clap-ui.png)

* **4 Classic 8-Bit Synths (27 Factory Presets via `CLAP_PRESET_DISCOVERY`):**
  * **OpenLoops NES** (2A03 APU — includes all 5 original LMMS `Nescaline` presets + 3 starters)
  * **OpenLoops FreeBoy** (Game Boy DMG PAPU — 6 presets)
  * **OpenLoops SID** (Commodore 64 MOS 6581/8580 — includes all 6 original LMMS `SID` presets)
  * **OpenLoops Sfxr** (DrPetter retro game SFX — all 7 classic presets)
* **Upgraded Generic CLAP UI:** Any headless CLAP plugin automatically renders module-grouped section cards, **checkboxes** for boolean switches, **dropdown selectors** for stepped enums, and **rotary knobs**, alongside the searchable **`Presets ▾`** bar and 1-click **`Automate`** button.

---

## Unified Live-Coding: Per-Row `</>` Pattern Editor, `Live Pattern` MIDI FX & `Capture </>`
OpenLoops Studio unifies text-based mini-notation across the **Pattern Editor**, the stackable **`Live Pattern` MIDI FX**, and **Project Scripts**:

![Pattern Editor Per-Row Live-Code](images/pattern-livecode.png)

### 1. Per-Row `</>` Live-Code in the Pattern Editor
* Click **`</>`** on any individual row (or the toolbar **`</>`** button for all rows) to switch between classic Step Grid and inline **Live-Code** mode — you can freely mix `</>` rows and Step Grid rows in the same pattern.
* **Smart Instrument Defaults:** `DrumRack` rows default to `Drums` mode with 3 parallel GM layers (`bd`, `sd`, `hh`), single-hit perc tracks default to `Hit A4` (`X x o`), and melodic synths default to `C Min·4`.
* **Mini-Notation Syntax Cheat Sheet:**
  * **Drum Mnemonics:** `bd` (36), `rim` (37), `sd` (38), `cp` (39), `lt`/`mt`/`ht` (41/45/48), `hh` (42), `oh` (46), `cr` (49), `rd` (51), `sh` (50), `zap` (51); single-hit dynamics `X` (130% accent), `x` (100%), `o` (58% ghost).
  * **Parallel Layers:** `bd ~ sd ~ | hh*8 | ~ ~ ~ <~ oh>`
  * **Subdivision, Alternation, Chords & Euclid:** `[2 4]` subdivide, `<7 5>` alternate per pass, `(0,2,4)` chord, `0(3,8)` Euclidean rhythm, `~` rest, `_` tie, `*N` repeat.
  * **Generative & Octave Operators:** `hh?` (50% probability), `sd?0.25` (25% probability), `<0 2 4 7>/2` or `[0 2 4 7]/2` (slow across `N` cycles), `0'` / `0^` (+1 octave), ``0` `` (-1 octave).
* **Phase-Locked `Live` vs `Bar` Quantized Hot-Swap:**
  * **`Live` mode:** Every keystroke hot-swaps immediately while preserving `< >` alternation phase.
  * **`Bar` mode:** Edits stay as an amber draft; press **`Enter` / `Ctrl+Enter`** to queue lock-free for bar 1 of the next measure (**`⏳Bar`** amber pill, flashing cyan on bar promotion; **`Esc`** cancels).
  * **Live Pass Badge:** Playing multi-pass `< >` / `/N` rows display `P2/4` directly on the row pill.
* **Keyboard Shortcuts (inside any `</>` row):** `Ctrl+Space` Play/Pause Pattern · `Ctrl+M` Mute/Unmute row · `Ctrl+Shift+M` Hush/Unmute all rows · `Up`/`Down` Jump between `</>` rows · `Enter`/`Ctrl+Enter` Eval/Queue · `Esc` Revert/Blur.
* **Live-Code Companion Drawer (`Graph` button):** Edit `Dur`, `Oct`, `Vel`, `Gate`, `Swing`, view live syntax diagnostics, or click **Bake to Notes** to convert any `</>` row into editable Piano Roll MIDI (100% Undoable).

### 2. One-Click `Capture </>` Snapshots in Project Scripts
![Project Scripts Capture](images/scripts-panel-capture.png)
* In the **Project Scripts** panel (`PATTERNS` strip, right next to `+ Pat`), click **`Capture </>`** to snapshot all active `</>` Live-Code rows and Step Grid rows in the current pattern into a new runnable Python script using `pat.code(...)` and `pat.set_steps(...)`.
* Check **Pin Macro** to turn any captured scene into a 1-click button on the top `MACROS` bar, or start from the built-in **`Live-Code Rig (DrumRack + WaveForge)`** and **`Live-Code Breakbeat + Acid Mutation`** templates.

---

## Song Editor Python Trigger Tracks (`+ Py`)
Schedule executable Python scripts directly on the Song Editor timeline as first-class tracks & clips:

![Song Editor Python Trigger Track](images/python-trigger-track.png)

* **Add a Track:** Click **`+ Py`** on the Song Editor toolbar (or `ol.script_track("Live Arrangement")` from Python).
* **Place & Edit Trigger Clips:** Click any empty bar (or **`+ Trig`** on the track header) to place a trigger clip; double-click to link any saved **Project Script** (including `Capture </>` snapshots) *or* write **Inline Python Code**.
* **Recurring Mutation Blocks & Lookahead:** Stretch a clip across multiple bars (e.g. Bars 2–8) and set **Repeat: `Every 2 bars`** (`↻2b` amber badge) to run generative mutations automatically while inside the block. Enable **1-beat lookahead** (default ON) so `queue=True` / `queue_pattern` swaps finish before the downbeat and promote sample-accurately on Beat 1.
* **Run On Demand & Safety:** Click the **`▶`** icon directly on any clip (or right-click → **▶ Run Trigger Now**) to execute immediately. All triggers respect the **Project Trust Gate**, never fire while scrubbing, persist in `.olp`/`.mmpz`, and support full **Ctrl+Z Undo/Redo**.

---

## `WaveForge` Sound Design & `SAMPLE` Editor Workflow
![WaveForge Sample Editor](images/waveforge-sample-editor.png)
* Switch **OSC A** or **OSC B** between **`WT`** (Wavetable), **`GRN`** (Granular), and **`SMP`** (Linear Sampler / Vinyl Scrub).
* Open the **`SAMPLE`** tab to zoom deeply into long audio files, drag start/end trim handles, audition the slice, boost quiet material with **`+24 dB` slice gain** or **Auto-Normalize**, and drive playback position dynamically via envelopes, LFOs, or the **Wave Sequencer** (toggleable between discrete bars and **Breakpoint Spline MSEG Curve** mode).
* Map up to **4 Named Macros** in the Mod Matrix for expressive live performance, and load custom **Scala `.scl`** tuning files directly from the tuning bar.

---

## Bundled Three.js Auto-VJ & Live-Coding Toy (`openloops-cli vj`)
Run **`openloops-cli vj`** to launch an offline, zero-dependency Three.js visual stage that streams OpenLoops' live `get_telemetry` RPC (beat/bar phase, active MIDI notes from Piano Roll / Tonnetz / `</> Live-Code` / MIDI keyboards, detected chords, and per-bus mixer peaks) over Server-Sent Events:
* **4 Reactive Presets (`1`–`4`):** *Tonnetz Lattice*, *Neon Tunnel*, *Chord Constellation* (real-time 3D chord polygons on a circle of fifths), and *Spectral Monoliths*, plus **`A`** to auto-cycle every 8 bars.
* **Live-Code Visuals (`Ctrl+E`):** Slide open the translucent Three.js code drawer, tweak `init(ctx)` / `update(ctx, state, dt, t)`, and press **`Ctrl+Enter`** to hot-swap safely without blanking the stage.
* **Stage / OBS Ready:** Press **`H`** to hide the HUD or **`F`** for fullscreen; automatically falls back to synthesized **Demo Mode** when OpenLoops isn't running so you can prototype visuals anytime.
