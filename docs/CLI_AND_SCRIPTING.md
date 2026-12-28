# OpenLoops Studio — CLI, JSON-RPC 2.0 & Python SDK Reference

OpenLoops Studio embeds a lightweight local Unix-domain **JSON-RPC 2.0** server (`OpenLoopsRpcServer`) — keeping zero Python or AI runtime bloat inside the C++ DAW binary while enabling full terminal scripting, live coding, and external tooling.

* **Socket location:** `$TMPDIR/openloops-rpc` (override via `OPENLOOPS_RPC_SOCKET` or `--socket <path>`; disable in headless tests with `OPENLOOPS_DISABLE_RPC=1`).
* **Dependencies:** Python 3.10+ standard library only (`python/openloops.py` and `python/openloops_cli.py`, symlinked at repo root as `./openloops-cli`).

---

## 1. Quick Start (`openloops-cli`)

Pass `--json` before any subcommand for machine-readable output.

```bash
# Check connection & session state
./openloops-cli ping
./openloops-cli status
./openloops-cli bpm 126
./openloops-cli plugins

# Build a groove + bassline
./openloops-cli track add Drums drumrack
./openloops-cli groove apply Drums hiphop --complexity 0.65 --intensity 0.8 --swing 0.25 --bars 4
./openloops-cli track add Bass lb302
./openloops-cli pattern Bass --notes F2,Ab2,Bb2,C3 --euclid 7,16 --bars 2
./openloops-cli set Bass cutoff=0.45 res=0.6

# Route Drums (ch 1) -> Bass (ch 2) Aux 3/4 sidechain and inspect PDC
./openloops-cli mixer add Drums
./openloops-cli mixer add Bass
./openloops-cli track mix Drums --channel 1
./openloops-cli track mix Bass --channel 2
./openloops-cli mixer sidechain 1 2 --amount 1.0
./openloops-cli pdc --json

# Start playback
./openloops-cli play
```

---

## 2. Complete `openloops-cli` Command Reference

### Global Flags
| Flag | Description |
| :--- | :--- |
| `--socket <name\|path>` | RPC socket name or absolute path (default `$OPENLOOPS_RPC_SOCKET` or `openloops-rpc`) |
| `--timeout <sec>` | RPC socket timeout in seconds (default `5.0`) |
| `--json` | Output structured JSON instead of human-readable text |

### Session & Transport
| Command | Description |
| :--- | :--- |
| `ping` | Verify connectivity and OpenLoops Studio version |
| `status` | Show transport state, BPM, tracks (`[MUTE]`, `[FROZEN]`), and total Master PDC |
| `bpm [value]` | Get current BPM or set new project tempo |
| `play` / `stop` | Start or stop Song playback |
| `plugins` | List built-in instruments & effects plus discovered CLAP instruments & effects |
| `pdc` | Print full-graph DAG PDC latency breakdown (Master, mixer channels, audio buses) |
| `save <path> [--with-resources]` | Save the current project to an OpenLoops project file (`.olp` / `.mpt`) |
| `undo [steps]` / `redo [steps]` | Undo or redo one or more global session actions (up to 100 steps) |
| `history [--jump N] [--clear]` | List global 100-step undo history, jump directly to step `N` (`0` = initial state), or clear history |

### Tracks, Patterns & Grooves
| Command | Description |
| :--- | :--- |
| `track add <name> [instrument] [--no-reuse]` | Create (or reuse) an instrument track using a native name (`drumrack`, `tripleoscillator`, `lb302`, `sf2player`, …) or CLAP plugin ID/name |
| `track mix <track> [--volume 0..200] [--pan -100..100] [--mute\|--unmute] [--channel N]` | Adjust track mix parameters and destination mixer channel |
| `track freeze <track> [--tail 0.5] [--bars 0] [--pre-mixer] [--output-dir DIR]` | Non-destructively bounce an instrument track to a frozen companion WAV clip |
| `track unfreeze <track> [--remove-file]` | Remove frozen companion track and unmute the live instrument track |
| `pattern <track> --notes <expr> [--steps STR \| --euclid P,S[,R]] [--bar 0] [--bars 1] [--pattern N] [--gate 0.85] [--volume 100]` | Write notes, chords (`chord:F3:min7`, `[F3+Ab3+C4]`), or scales (`scale:F2:minor`) into a Song or Pattern Editor `MidiClip` |
| `steps [track] [--pattern N] [--ascii STR] [--count 1..128] [--div DIV] [--euclid P,S[,R]] [--fill-every N] [--rotate N] [--humanize] [--swing 0..100] [--clear]` | Configure Pattern Editor step tracks: ASCII notation (`X/x/o/.`), polymetric step counts, polyrhythmic divisions (`1/8`, `1/8T`, `1/16`, `1/16T`, `1/32`, `5:4`, `7:4`), Euclidean rhythms, and global swing |
| `groove styles` | List built-in rhythm styles (`house`, `hiphop`, `trap`, `rock`, `breakbeat`, `blues`, `funk`, `reggaeton`) |
| `groove apply <track> <style> [--complexity 0..1] [--intensity 0..1] [--swing 0..0.6] [--humanize 0..1] [--fill 0..1] [--bars 2] [--bar 0] [--seed 1] [--no-kick\|--no-snare\|--no-hats\|--no-perc]` | Generate a multi-bar drum groove directly into `<track>` |
| `params <track> [--filter SUBSTR] [--pattern N]` | List automatable parameters on `<track>` (native or CLAP; Song or Pattern Editor) |
| `set <track> key=value [...] [--raw] [--pattern N]` | Fuzzy-match (hyphen/underscore-tolerant) and set parameters (normalized `0..1` by default, or native units with `--raw`) |

### Mixer, Bus I/O, FX Chains, Automation & Sidechain Routing
| Command | Description |
| :--- | :--- |
| `mixer list` | List all mixer channels, pan, stereo separation, external output pairs, JACK port flags, sends (`Post`/`PF`/`FX-`/`SC`), and PDC latencies |
| `mixer add [name]` | Create a new mixer channel / bus |
| `mixer set <ch> [--name NAME] [--color #HEX] [--volume 0..2] [--pan -100..100] [--sep -100..100] [--invert-phase\|--no-invert-phase] [--swap-lr\|--no-swap-lr] [--mute\|--unmute] [--ext-out-pair -1..7] [--jack-port\|--no-jack-port]` | Configure mixer channel strip controls, hardware output pair (`-1`=internal, `0`=`Out 1-2`, `1`=`Out 3-4`…), or named PipeWire/JACK bus port export |
| `mixer send <from> <to> [--amount 1.0] [--tap post_fader\|pre_fader\|pre_fx] [--pre-fader] [--sidechain] [--muted\|--unmuted] [--pan -100..100] [--mono\|--stereo]` | Create or update a mixer send with tap point, per-send mute, pan, mono sum, or Aux 3/4 sidechain |
| `mixer sidechain <from> <to> [--amount 1.0]` | Shorthand to route `<from>` into `<to>`'s Aux 3/4 sidechain bus |
| `mixer unsend <from> <to>` | Remove a mixer send |
| `mixer io` | Inspect active audio backend, sample rate, available hardware output pairs, and registered named JACK bus ports |
| `mixer preset (studio_stereo\|dj_main_cue\|live_click_iem\|stems_bus)` | Apply a 1-click bus routing preset |
| `sample-track list [--track REF]` / `add <name> [--channel CH] [--color #HEX]` / `add-clip <track> <file_path> [--bar B] [--bars L] [--gain-db dB]` | List `SampleTrack`s (with resolved absolute clip paths), create/reuse audio tracks, and place WAV/FLAC/OGG/MP3 clips |
| `clips [--track NAME] [--type all\|midi\|sample\|pattern\|automation] [--scope song\|pattern]` | List timeline clips across Song or PatternStore tracks |
| `notes <track> [--pattern N] [--clip-index I] [--bar B]` | Read raw MIDI notes (`key`, `pos_tick`, `length_tick`, `volume`, `panning`, `slide`) from a `MidiClip` |
| `automation-list [--track NAME] [--no-nodes]` | List `AutomationTrack`s, canonical target `ParamPath`s, progression curves, and node points |
| `selection` | Return currently selected Song Editor clips (including resolved `file_path` for `SampleClip`s) |
| `fx list (--channel CH \| --track NAME) [--no-params]` | List effects, enabled state, PDC latency, and parameters on a mixer channel or track FX chain |
| `fx add (--channel CH \| --track NAME) <effect> [--no-reuse]` | Insert (or reuse) a built-in (`compressor`, `reverbsc`, `delay`, `limiter`, …) or CLAP effect |
| `fx set (--channel CH \| --track NAME) <effect> [key=val ...] [--normalized] [--enable\|--disable]` | Set parameters (native units by default) or toggle bypass on an effect slot |
| `fx rm (--channel CH \| --track NAME) <effect>` | Remove an effect slot from a chain |
| `midifx list <track>` | List all stackable MIDI FX devices & cycle conditions on `<track>` |
| `midifx add <track> <type> [k=v ...]` | Add a live MIDI FX device (`scale`, `chord`, `arp`, `humanize`, `echo`, `stutter`, `follow`) with inline params (e.g. `when=bar every=4 count=4`) |
| `midifx set <track> <idx> <k=v ...>` | Update parameters or `enabled=true\|false` on MIDI FX device `<idx>` |
| `midifx remove <track> <idx>` / `move <track> <from> <to>` / `clear <track>` | Remove, reorder, or clear MIDI FX devices on `<track>` |
| `midifx bake <track> [--no-bypass]` | Render `<track>`'s MIDI FX stack deterministically into editable Piano Roll clips |
| `mod list <track>` | List all inline modulators, live outputs, and bipolar target routes on `<track>` |
| `mod add <track> <type> [k=v ...]` | Add an inline modulator (`lfo`, `macro`, `env_follower`, `step`, `random`) with inline params (e.g. `rate=1/8 waveform=sine value=0.6`) |
| `mod set <track> <idx> <k=v ...>` | Update parameters or `enabled=true\|false` on modulator `<idx>` |
| `mod map <track> <idx> <param> <depth> [--target-track NAME]` | Route modulator `<idx>` to `<param>` with bipolar depth (`-1.0..+1.0`), optionally targeting another track |
| `mod unmap <track> <idx> <param> [--target-track NAME]` / `remove <track> <idx>` / `clear <track>` | Remove a modulation route, remove a modulator, or clear the track's modulator rack |
| `auto (--track NAME \| --channel CH) [--effect FX] --param P --points "0:0.1,4:0.9" [--bar 0] [--bars N] [--normalized] [--curve linear\|discrete\|cubic]` | Create or update an `AutomationClip` targeting a track, effect, or mixer parameter |

### Live Recording, Comping, Audio Clip Tools & Consolidation
| Command | Description |
| :--- | :--- |
| `record status` | Inspect audio input capture device, live recording state, and frames recorded |
| `record arm <track> [--disarm] [--monitor]` | Arm/disarm a `SampleTrack` (created automatically if missing) and toggle live input monitoring |
| `record start [--track NAME] [--gain dB] [--mode 0..3] [--count-in 0..4] [--auto-thresh dBFS] [--latency-offset ms] [--no-latency-comp] [--output-dir DIR]` | Start RT-safe WAV capture (`mode`: `0=Stereo`, `1=MonoL`, `2=MonoR`, `3=MonoSum`; `--auto-thresh` enables On-Input auto-trigger) |
| `record stop [--no-clip]` | Stop recording and insert the recorded WAV clip onto the armed track |
| `record split-take [--mute-previous] [--no-take-lanes]` | Finalize current take into a Take Lane clip and start the next take immediately |
| `record dump-retro [--track NAME] [--seconds 20] [--output-dir DIR]` | Retrospective Capture: dump the last N seconds of unrecorded audio input to a WAV clip |
| `comp lanes <track> [--expand\|--collapse] [--solo N] [--auto-xf\|--no-auto-xf]` | Inspect or configure Take Lanes and Automatic Crossfades on a `SampleTrack` |
| `comp swipe <track> <take_lane> <start_bar> <end_bar>` | Swipe-comp a bar range from a Take Lane onto Lane 0 with automatic crossfades |
| `clip analyze <track> [--clip 0]` | Report peak dBFS, RMS dBFS, and detected pitch |
| `clip normalize <track> [--target-db -0.1] [--clip 0]` | Normalize WAV peak to target dBFS |
| `clip trim <track> [--threshold-db -60] [--clip 0]` | Trim leading/trailing silence |
| `clip remove-dc <track> [--clip 0]` | Remove DC offset |
| `clip fit-bars <track> <bars> [--bpm BPM] [--clip 0]` | Pitch-preserving WSOLA stretch to exact bar length |
| `clip fit-tempo <track> [--source-bpm BPM] [--target-bpm BPM] [--clip 0]` | Pitch-preserving WSOLA stretch to match BPM |
| `clip stretch <track> <ratio> [--clip 0]` | Pitch-preserving WSOLA stretch (`0.25..4.0`) |
| `clip pitch-shift <track> <semitones> [--clip 0]` | Duration-preserving WSOLA pitch shift (`-24..+24 st`) |
| `clip transients <track> [--sensitivity 0.5] [--min-gap-ms 60] [--clip 0]` | Detect musical/percussive transient frame offsets |
| `clip slice <track> [--sensitivity 0.5] [--min-gap-ms 60] [--clip 0]` | Auto-slice a `SampleClip` on its track at detected transients |
| `clip props <track> [--gain-db dB] [--pitch st] [--fade-in ms] [--fade-out ms] [--declick 0..3] [--clip 0]` | Set non-destructive clip gain, pitch, fades, and de-click mode |
| `consolidate [--start-bar 0] [--bars 0] [--tail 0.5] [--name Consolidated] [--mute-sources] [--output-dir DIR]` | Bounce the Song mix range to a WAV clip on a new `SampleTrack` |
| `rpc <method> [params_json]` | Raw JSON-RPC escape hatch for any server method |

---

## 3. Python Live-Coding SDK (`python/openloops.py`)

```python
import sys
sys.path.insert(0, "python")

from openloops import Studio, P, chord, euclid, scale

with Studio() as s:
    s.bpm = 128

    drums = s.track("Drums", "drumrack")
    drums.groove("house", complexity=0.6, intensity=0.85, fill=0.6, bars=4)

    bass = s.track("Bass", "lb302")
    bass.loop(P[0, 0, 3, 2].in_scale("D2", "phrygian_dom"), steps=euclid(7, 16), bars=2, gate=0.7)
    bass.set(cutoff=0.4, res=0.65)

    # FoxDot-style live MIDI FX rack — populates the track's MIDI FX tab in real time
    lead = s.track("Lead", "tripleoscillator")
    lead.loop(P[0, 2, 4, 7].in_scale("D4", "phrygian_dom"), steps="x...x...x...x...", bars=4)
    (lead.midifx.clear()
        .scale("D", "phrygian_dom")
        .chord("diatonic_triad", strum_ms=12)
        .arp("1/16", direction="up_down", octaves=2)
        .every(4, "stutter", count=4, division="1/32", pan=80)
        .every(8, "echo", division="3/16", repeats=3, diatonic_shift=2, pan=70))

    # Bitwig-style inline ModulatorRack — live cyan/amber knob arcs + CLAP_EVENT_PARAM_MOD
    (lead.mod.clear()
        .lfo("1/8", waveform="sine", smooth=0.1)
        .map("cutoff", 0.35)
        .map("pan", -0.25)
        .macro(0.6, name="Energy")
        .map("res", 0.40)
        .env_follower(source=1, attack_ms=4, release_ms=110, invert=True)
        .map("vol", 0.45))

    # Optional: freeze the generative chain straight into editable Piano Roll notes
    # lead.midifx.bake(bypass=True)

    s.play()
```

### Music Theory & FoxDot-Style Helpers
* `note("F#3")` → MIDI key (`C4 = 60`)
* `scale(root, kind="minor", octaves=1)` & `scale_degree(root, kind, degree)` — `major`, `minor`, `dorian`, `phrygian`, `phrygian_dom`, `lydian`, `mixolydian`, `pentatonic_minor`, `pentatonic_major`, `harmonic_minor`, `blues`, `whole_tone`
* `P[0, 2, 4]` — composable scale-degree pattern with `+ int`, `+ (0, 2, 4)` chord lacing, `.reverse()`, `.rotate()`, `.stutter()`, and `.in_scale(root, kind)`
* `pat.code(track, notes, *, rate="1 bar", root="C", scale="minor", base_oct=4, dur=None, oct=None, vel=None, gate=None, swing=None, queue=False)` / `track.code(...)` — set or bar-queue per-row `</>` Live-Code mini-notation directly in the Pattern Editor (with `.get_code()` and `.bake_code()`)
* `ol.hush(unmute=False)` — FoxDot/Tidal-style mute (or unmute) all Pattern Editor instrument tracks
* `ol.script_track(name)` → `ScriptTrackProxy` — manage Song Editor Python Trigger Tracks (`.trigger(bar, bars=1, script=..., code=..., every=0, lookahead=True)`, `.triggers()`, `.run(bar)`, `.remove(bar)`, `.clear()`)
* `track.midifx` — fluent live MIDI FX rack proxy (`.pattern()`, `.scale()`, `.chord()`, `.arp()`, `.humanize()`, `.echo()`, `.stutter()`, `.follow()`, `.every(N, fx_type, ...)`, `.bake()`)
* `track.mod` — fluent Bitwig-style inline modulator rack proxy (`.lfo()`, `.macro()`, `.env_follower()`, `.step()`, `.random()`, `.map(param, depth)`, `.unmap()`, `.set()`, `.remove()`, `.clear()`)
* `s.loopdeck()` — live Loop Deck controller (`.status()`, `.add()`, `.remove()`, `.primary()`, `.mute()`, `.stop()`, `.undo_layer()`, `.commit_retro()`, `.set_layer()`, `.export_song()`, `.capture_state()`, `.recall_state()`, `.momentary()`, `.bind_midi()`)
* `s.sample_tracks(track=None)` / `s.add_sample_track(name, *, mixer_channel, color, volume, pan, muted)` / `s.add_sample_clip(track, file_path, *, bar, bars, gain_db, pitch_semitones)` — read and populate `SampleTrack` audio clips with resolved OS file paths (ideal for external AI stem splitters and sample companions)
* `s.clips(track=None, clip_type="all", scope="song")` / `s.get_notes(track, *, pattern, clip_index, bar)` / `track.notes()` / `s.automation(track=None)` / `s.selection()` — full read introspection of Song/Pattern clips, MIDI notes, automation curves, and currently selected GUI clips
* `s.audio_io()` / `s.apply_routing_preset(preset)` / `s.send(from_ch, to_ch, amount, *, tap, pre_fader, sidechain, muted, pan, mono)` / `s.set_mixer_channel(ch, *, external_output_pair, export_jack_port)` — programmatic bus I/O, 3-stage send tap points (`pre_fx`/`pre_fader`/`post_fader`), per-send mute/pan/mono, multi-output pairs, and named JACK ports
* `s.midi_outputs()` / `s.send_midi_out(port=..., events=[...])` / `s.set_pad_led(pad_note, color, port=...)` — send single or batched MIDI Note/CC events to writable hardware MIDI ports (works directly inside **Project Scripts**, **Song Editor Python Trigger Tracks**, or `openloops-cli midi-out` for custom pad LED & transport feedback)
* `chord(root, quality="min7")` — `maj`, `min`, `dim`, `aug`, `sus2`, `sus4`, `maj7`, `min7`, `dom7`, `min9`, `maj9`
* `euclid(pulses, steps, rotation=0)` — Bjorklund Euclidean step string (uppercase `X`, `!`, `*` in step strings apply 1.25× velocity accents)

### Live-Coding & Python Trigger Track CLI Subcommands
```bash
# Per-row </> Live-Code in Pattern Editor (supports --queue for bar-quantized hot-swap)
openloops-cli pattern-code Drums "bd ~ [~ bd?] ~ | ~ sd ~ <sd [sd*2]> | hh*8?0.85" --scale drums --rate "1 bar"
openloops-cli pattern-code Lead "0 2 4 <7 5>/2 [4 2] 0' <2 0\`>" --root F --scale minor --rate "1 bar" --queue
openloops-cli pattern-code-get Lead
openloops-cli pattern-code-bake Lead

# Song Editor Python Trigger Tracks
openloops-cli script-track add "Live Arrangement"
openloops-cli script-track trigger "Live Arrangement" 0 --script "Capture: Intro"
openloops-cli script-track trigger "Live Arrangement" 8 --bars 8 --every 2 --script "Live-Code Breakbeat + Acid Mutation"
openloops-cli script-track run "Live Arrangement" 8
openloops-cli script-track list
openloops-cli script-track remove "Live Arrangement" 8
openloops-cli script-track clear "Live Arrangement"
```

### Runnable Live-Coding Examples (`python/examples/`)
* **`python/examples/acid_jam.py`** — Compact multi-track acid jam starter (`python3 python/examples/acid_jam.py`).
* **`python/examples/psytrance.py`** — Full 32-bar, 142 BPM Full-On Psytrance arrangement demonstrating Pattern Editor grooves, multi-channel mixing, FX chains, automation clips, and `.olp` project saving (`python3 python/examples/psytrance.py`).

### Bundled Three.js Auto-VJ & Live-Coding Toy (`openloops-cli vj`)
OpenLoops bundles a zero-dependency, offline-capable Three.js visual companion in `python/vj_toy/` driven by `get_telemetry`:

```bash
openloops-cli vj                       # Starts local SSE server on http://127.0.0.1:8787 and opens browser
openloops-cli vj --port 9000 --fps 60  # Custom port / 60 Hz telemetry polling
openloops-cli vj --demo                # Force built-in Demo Mode (synthesized chords & peaks)
openloops-cli vj --no-browser          # Headless / OBS browser source mode
```

* **Zero setup & offline:** Uses pure Python stdlib (`http.server` + Server-Sent Events `/events`) and a bundled Three.js r170 ES module (`python/vj_toy/vendor/three.module.min.js`). Automatically reconnects when OpenLoops starts and falls back to Demo Mode when OpenLoops is closed.
* **4 Built-In Auto-VJ Presets (`1`–`4` or `A` Auto-Cycle):** `Tonnetz Lattice`, `Neon Tunnel`, `Chord Constellation` (live 3D circle-of-fifths chord polygons), and `Spectral Monoliths`.
* **Live-Coding Overlay (`Ctrl+E`):** Edit any scene's `init(ctx)` / `update(ctx, state, dt, t)` JavaScript live and hot-swap with **`Ctrl+Enter`** (errors are caught without interrupting playback). Press **`H`** to hide the HUD for clean projector/OBS output or **`F`** for fullscreen.

---

## 4. Raw JSON-RPC 2.0 Wire Protocol

Newline-delimited JSON-RPC 2.0 over a Unix domain stream socket (`AF_UNIX`, `SOCK_STREAM`).

```json
{"jsonrpc":"2.0","id":1,"method":"get_pdc","params":{}}
```

### Supported RPC Methods (`OpenLoopsRpcServer`)
* **Session, State, Telemetry & Undo:** `ping`, `get_state`, `get_selection`, `get_telemetry`, `list_midi_outputs`, `send_midi_out`, `poll_midi_in`, `set_bpm`, `play`, `stop`, `list_plugins`, `get_pdc`, `save_project`, `undo`, `redo`, `undo_history`, `begin_undo_macro`, `end_undo_macro`
* **Tracks, Clips, Notes, Patterns & Live-Code:** `add_track`, `list_clips`, `get_notes`, `set_pattern`, `set_pattern_code`, `get_pattern_code`, `bake_pattern_code`, `pattern_steps`, `list_patterns`, `ensure_pattern`, `queue_pattern`, `cancel_queued_pattern`, `list_params`, `set_param`, `set_track_mix`, `set_automation`, `list_automation`, `list_groove_styles`, `generate_groove`, `freeze_track`, `unfreeze_track`
* **Audio / SampleTracks:** `list_sample_tracks`, `add_sample_track`, `add_sample_clip`
* **Python Trigger Tracks:** `add_script_track`, `list_script_tracks`, `add_script_trigger`, `remove_script_trigger`, `run_script_trigger`
* **MIDI FX Rack:** `list_midifx`, `add_midifx`, `set_midifx`, `remove_midifx`, `move_midifx`, `clear_midifx`, `bake_midifx`
* **Inline Modulators:** `list_modulators`, `add_modulator`, `set_modulator`, `remove_modulator`, `map_modulator`, `unmap_modulator`, `clear_modulators`
* **Live Loop Deck:** `loopdeck_status`, `loopdeck_add`, `loopdeck_remove`, `loopdeck_action`, `loopdeck_commit_retro`, `loopdeck_set_layer`, `loopdeck_export_song`, `loopdeck_state`, `loopdeck_momentary`, `loopdeck_bind_midi`
* **Mixer, Bus I/O & FX Chains:** `create_mixer_channel`, `list_mixer`, `set_mixer_channel`, `add_send`, `remove_send`, `list_audio_io`, `apply_routing_preset`, `add_effect`, `list_effects`, `set_effect_param`, `remove_effect`
* **Recording, Comping & Audio:** `record_status`, `record_start`, `record_stop`, `record_split_take`, `record_dump_retro`, `track_arm`, `track_take_lanes`, `track_comp_take`, `clip_audio_tools`, `consolidate`
