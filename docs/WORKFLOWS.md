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

### Multi-Take Comping, Take Lanes & Retrospective Capture
* **Split Take & Loop Auto-Take Lanes:** While recording (or looping a bar range), OpenLoops can automatically file each pass into numbered **Take Lanes** with zero dropout, and apply **Automatic Crossfades** on overlapping clips.
* **Swipe Comping:** Expand Take Lanes on any `SampleTrack` (or run `openloops-cli comp swipe`) to promote the best phrases onto Lane 0 with automatic crossfades.
* **Retrospective Audio Capture:** Even if you forgot to hit Record, dump the rolling input buffer (`openloops-cli record dump-retro --seconds 20`) straight onto a `SampleTrack` clip.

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

## 3. Automation Workflows (Tier 1 & Tier 2)

### Tier 1 — Fast Creation & Inline Editing
* **1-Click Automation Clip:** Right-click any automatable knob, fader, or switch → **Create Automation Clip** to spawn a linked `AutomationClip` directly in the Song Editor. Double-click any `AutomationClip` block to open it directly in the **Automation Editor**.
* **CLAP Last-Tweaked Capture:** Move any parameter inside a CLAP plugin UI, then create an automation clip for the last-tweaked CLAP parameter without digging through parameter lists.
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

### Song Editor & `.olp` Projects
* **Default `.olp` Project Format:** OpenLoops Studio saves projects as `.olp` (storing modulators, MIDI FX chains, CLAP presets, Take Lanes, and per-pad DrumRack routing cleanly) while supporting one-way import of upstream LMMS `.mmp` / `.mmpz` projects.
* **Clip Editing:** Copy, cut, paste, and duplicate clips; drag clip edges for free non-destructive trimming with hover handles.
* **Track Freeze / Bounce-in-Place:** Open a track's gear menu → **Freeze Track** to render heavy instrument + FX chains offline via `TrackFreezer` into a companion `[FROZEN]` `SampleTrack` WAV clip and mute the live instrument. Click **Unfreeze Track** at any time to restore live editing (with optional WAV cleanup).

---

## 5. Mixer, Dedicated Pre-Capture `IN` Strip, Aux 3/4 Sidechaining & Automatic DAG PDC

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

### Full-Graph DAG PDC
OpenLoops automatically traverses the entire audio graph — Instruments, Track FX, Mixer Channel FX, parallel buses, and Aux 3/4 sidechain sends — inserting exact sample-accurate delay compensation buffers wherever paths have unequal latency (such as `Limiter` lookahead or oversampled CLAP plugins). Inspect live latency paths anytime via `./openloops-cli pdc`.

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

## 7. Dockable & Tabbed Workspace, Layouts, Command Palette (`Ctrl+K`) & Live Telemetry

* **Dockable & Tabbed Studio Panels:** All core studio editors (`Song Editor`, `Mixer`, `Piano Roll`, `Pattern Editor`, `Loop Deck`, `Automation Editor`, `Undo History`, `Controller Rack`, `Project Notes`) run inside a native split-pane & tabbed workspace by default:
  * **Drag to Split:** Drag any panel's slim title bar to the top, bottom, left, or right edge of another panel to split the workspace with a draggable divider.
  * **Drag to Tab:** Drop a panel onto the center of another panel to stack them with a clean top tab bar (for example, `Piano Roll | Automation Editor`).
  * **Float / Multi-Monitor:** Drag a panel outside the workspace, click its title-bar float button (`⧉`), or double-click its title bar to undock it onto another monitor; double-click or drag it back to re-dock.
  * **In-App Floating Instrument & FX Overlays:** Opening any instrument or effect UI floats cleanly as an in-app overlay above your docked workspace and hides on close without disturbing your split layout or spawning stray OS windows.
  * **Persistence & Reset:** Your custom dock layout saves automatically when exiting OpenLoops Studio and restores on next launch. Use **`View → Workspace Layout → Reset Workspace Layout`** (or `Ctrl+K → Reset Workspace Layout`) to restore the default `Arrange` layout, or uncheck **`Docked & Tabbed Panels`** anytime to switch back to classic MDI windows.
* **Workspace Layout Presets:** Use the segmented toolbar switcher or **`View → Workspace Layout`** to apply a clean split/tab layout in one click:
  * **`Arrange` (`Alt+1`):** Song Editor (top, 62%) + Mixer (bottom, 38%)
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
  * **MIDI Pill:** Shows connected external MIDI input count (`MIDI 1`), flashes live incoming notes/CCs/bend/program badges (`● C4 98`, `● CC74 82`, `● PB +25%`), and opens a quick-routing popover for Auto-Play Selected Track, per-device **Track / Remote** role toggles, MIDI Panic, and Preferences.
* **Plug-and-Play MIDI Routing & Per-Device Roles (`Edit → Settings → MIDI`):**
  * External hardware keyboards and pads default to **`Track = On`** (automatically play whichever Instrument Track you select, click, or edit with a crisp **3 px emerald focus stripe**, flushing held notes and sustain cleanly on track switch without dirtying the project) and **`Remote = On`** (allowed to drive linked knobs, Loop Deck footswitches, and MIDI Learn). Internal virtual ports like `Midi Through` default to off.
  * Unplugging and re-plugging USB MIDI devices automatically restores both Auto-Play routing and explicit track/controller `inports` across shifting ALSA client IDs (`20:0 → 28:0`), and preserves unplugged bindings in project XML.

---

## 8. Live Performance Loop Deck, Flow Ribbon & Virtual Pattern States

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
