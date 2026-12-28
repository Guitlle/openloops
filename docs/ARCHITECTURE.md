# OpenLoops Studio — Architecture & Developer Guide

OpenLoops Studio is a lean Qt 6 / C++20 fork of LMMS (`master` / post-`1.3.0-alpha.2`) designed for fast incremental builds, strict real-time audio safety, modern native plugins, and clean scriptability.

---

## 1. Fork Scope & Performance Profile

### What Was Stripped vs. Upstream LMMS
To keep the codebase agile and fast to build (~6.6 MB Release `openloops` binary, ~73–177 KB per modern plugin `.so`):
* Removed Qt 5 compatibility branches (Qt 6 + C++20 native).
* Removed legacy bundled LADSPA suites (`CALF`, `CAPS`, `CMT`, `TAP`, `SWH`), Wine/VST2 bridges, and redundant legacy instrument/effect plugins (~70k+ LOC removed).
* Curated the plugin roster in [`cmake/modules/PluginList.cmake`](../cmake/modules/PluginList.cmake) to **37 focused plugins** (9 Instruments, 24 Effects & Meters, 4 I/O & Open Formats).

---

## 2. Building & Testing (Linux / Qt 6 / C++20)

Zero CMake flags are required for the standard build:

```bash
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"
```

### Running the Headless CTest Suite (37 Suites)
Every core subsystem and modern built-in plugin has automated offline DSP, XML round-trip, and headless Qt `offscreen` GUI verification:

```bash
QT_QPA_PLATFORM=offscreen ctest --test-dir build/tests --output-on-failure
```

### Clang 20 RealtimeSanitizer (`-DWANT_RTSAN=ON`) DSP Verification
OpenLoops Studio verifies that its pure-DSP engines (`AudioTools`, `SoftClipper`, `Limiter`, `AutoFilter`, `ChorusFlanger`, `GrooveShaper`, `LoFiColor`, `NoiseGate`, `DeEsser`, `TransientShaper`, `StereoUtility`, `Tuner`) perform **zero heap allocations, locks, or blocking syscalls** on the audio thread via Clang 20's RealtimeSanitizer (`[[clang::nonblocking]]` / `LMMS_NONBLOCKING`), run automatically in CI (`clang20-rtsan` job in `.github/workflows/ci.yml`):

```bash
cmake -B build-rtsan -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo \
  -DCMAKE_C_COMPILER=clang-20 -DCMAKE_CXX_COMPILER=clang++-20 -DWANT_RTSAN=ON
cmake --build build-rtsan --target RtsanDspTest -j"$(nproc)"
QT_QPA_PLATFORM=offscreen ./build-rtsan/tests/RtsanDspTest
```

### On-Demand Live Network E2E Tests (`tests/e2e/`)
End-to-end tests that download real upstream release packages over the network are intentionally separated under [`tests/e2e/`](../tests/e2e/) and declared `EXCLUDE_FROM_ALL` (and **not** registered with `add_test()`), so normal builds and `ctest` runs remain 100% offline, deterministic, and fast.

To build and run the live Content Manager + CLAP preset discovery E2E suite on demand:

```bash
cmake --build build --target ContentManagerLiveE2ETest
# Run all live E2E slots (Dragonfly Reverb 3.2.10, OB-Xf 1.0.3, Surge XT 1.3.4):
QT_QPA_PLATFORM=offscreen ./build/tests/ContentManagerLiveE2ETest
# Or run an individual slot:
QT_QPA_PLATFORM=offscreen ./build/tests/ContentManagerLiveE2ETest dragonflyAndObxfLiveInstall
QT_QPA_PLATFORM=offscreen ./build/tests/ContentManagerLiveE2ETest surgeXtLiveInstallAndPresetDiscovery
```

### Packaging Linux Releases (AppImage & Portable Tarball)
OpenLoops Studio uses CPack + `linuxdeploy` + `linuxdeploy-plugin-qt` ([`cmake/linux/LinuxDeploy.cmake`](../cmake/linux/LinuxDeploy.cmake)) and automates release builds in [`.github/workflows/release.yml`](../.github/workflows/release.yml) whenever a `v*` tag is pushed:

```bash
# Build self-contained Linux x86_64 AppImage (bundles Qt 6, plugins, data, CLI & licenses)
cpack --config build/CPackConfig.cmake

# Or build a portable Linux .tar.gz archive
cmake --install build --prefix dist/OpenLoops-Studio
```

To iterate quickly on a single plugin and its test:

```bash
ninja -C build drumrack DrumRackTest
QT_QPA_PLATFORM=offscreen ctest --test-dir build/tests -R DrumRackTest --output-on-failure
```

All code is expected to compile with **zero warnings** under `-Wall` in C++20 mode.

---

## 3. Real-Time Audio Safety Rules

Audio callbacks (`Effect::processImpl`, `Effect::processAudioBufferImpl`, `Instrument::play`, `Instrument::playNote`) run on real-time audio threads. Every new DSP class and engine subsystem follows strict RT-safety invariants:

1. **Zero heap allocations (`new`, `malloc`, `std::vector::push_back`/`resize`) on the audio thread.** Pre-allocate all delay lines, ring buffers, and oversampling scratch buffers in the constructor or `changeSampleRate()` / `prepare()`.
2. **Zero blocking locks (`QMutex::lock()`, `std::mutex::lock()`) in audio callbacks.**
   * Parameter values are read from `AutomatableModel` / `std::atomic` snapshots.
   * Events crossing GUI ↔ Audio threads (e.g., `DrumRack` pad audition triggers, CLAP note/param events, `AudioRecorder` WAV streaming) use lock-free ring buffers.
   * Sample buffers swapped onto audio threads (`DrumRackInstrument::m_retainedBuffers`) use wait-free `std::atomic<const SampleBuffer*>` reads and defer freeing old `std::shared_ptr<const SampleBuffer>` instances until destruction after play handles are removed.
3. **Avoid giant inline stack arrays inside DSP structs.** Store large delay lines (e.g., `GrooveShaperDsp`, `ReverbSC` pre-delay, `Limiter` lookahead ring) in pre-allocated `std::vector` members so stack frames stay small across Linux, macOS, and Windows.
4. **Always clamp & sanitize.** Prevent denormals, NaN/Inf, and DC drift (use DC blockers after asymmetric saturation or feedback loops).

---

## 4. Key Engine Subsystems

| Subsystem | Core Files | Summary |
| :--- | :--- | :--- |
| **Full-Graph DAG PDC** | `src/core/Mixer.cpp`, `src/core/AudioBusHandle.cpp`, `include/Effect.h`, `include/Instrument.h` | Traverses Instruments, Track FX, Mixer DAG, Pre-FX / Pre-Fader / Post-Fader sends, and Aux 3/4 sidechain sends; inserts automatic delay compensation based on `latencySamples()`. |
| **Multi-Bus Routing Matrix, External I/O & JACK Ports** | `include/Mixer.h`, `src/core/Mixer.cpp`, `include/AudioEngine.h`, `src/core/audio/AudioJack.cpp`, `include/RoutingMatrixDialog.h`, `src/gui/RoutingMatrixDialog.cpp` | Per-send 3-stage tap point (`Pre-FX`, `Pre-Fader` PFL, `Post-Fader`), per-send Mute/Pan/Mono, double-buffered auxiliary hardware stereo output pairs (`Out 1-2`..`Out 15-16`), dynamic named PipeWire/JACK bus ports (`bus_<idx>_<name>_L/R`), `<mixerchannel>`/`<send>` XML persistence, 1-click routing presets, and opt-in visual Routing Matrix UI (`I/O` button in Mixer) with Connection Inspector popover. |
| **Multi-Bus Aux 3/4 Sidechain** | `include/AudioBuffer.h`, `src/core/Effect.cpp` | `AudioBuffer` supports stereo channel groups (`groupBuffers(0)` = Main 1/2, `groupBuffers(1)` = Aux 3/4). Effects override `processAudioBufferImpl(AudioBuffer&)` to read group 1 cleanly while `Effect::processAudioBuffer` handles planar sync and silence tracking. |
| **Live Loop Deck & Virtual Pattern States** | `include/LoopDeck.h`, `src/core/LoopDeck.cpp`, `src/tracks/LoopStateTrack.cpp`, `src/core/LoopStateClip.cpp`, `src/gui/editors/LoopDeckView.cpp`, `src/gui/widgets/FlowRibbonWidget.cpp`, `src/gui/widgets/PolarLayerGridWidget.cpp`, `src/gui/widgets/PhaseRingWidget.cpp` | Zero-overhead opt-in RT-safe Audio/MIDI looper with circular Phase Rings, peelable movable overdub layers, 64-bar Flow Ribbon with intact overlapping `FlowTagSpan` micro-rows & Align-as-Played extraction, concentric Polar Layer Grid (`Polar Sync`), Latched States linked 1-to-1 to Song Editor `LoopStateTrack` Virtual Pattern rows (with exact Solo MIDI bypass), Momentary FX, Stage Mode, MIDI Learn gestures, `<loopdeck>` XML persistence, and RPC/Python SDK control. |
| **Stackable MIDI FX Chain** | `include/MidiFx.h`, `src/core/MidiFx.cpp`, `src/gui/instrument/MidiFxChainView.cpp` | Zero-latency RT-safe MIDI FX chain (`ScaleLock`, `ChordStrum` chromatic+diatonic, `Arpeggiator`, `ProbabilityHumanize`, `NoteEcho`, `Stutter`, `Follow` via lock-free `MidiLivePitchBus`), universal `When` cycle conditions (`Always` / `Every N Notes` / `On Bar X of Y`), deterministic offline Bake-to-MIDI, JSON-RPC control, and `<midifxchain>` XML persistence. |
| **Inline Modulator Engine** | `include/ModulatorRack.h`, `src/core/ModulatorRack.cpp`, `src/gui/instrument/ModulatorRackView.cpp`, `src/core/AutomatableModel.cpp`, `src/core/clap/ClapControlBase.cpp` | Bitwig-style RT-safe per-track `ModulatorRack` (`Lfo`, `Macro`, `EnvFollower` self/sidechain, `StepSeq`, `Random`) + global `ModulationRouter`, additive linear/log `AutomatableModel` modulation with zipper-free `valueBuffer()` interpolation, native non-destructive `CLAP_EVENT_PARAM_MOD` forwarding, live cyan/amber knob arcs, Bitwig click+drag Mod Mapping Mode, Global Undo, `<modulators>` XML persistence, and RPC/CLI/`track.mod` SDK control. |
| **Global 100-Step Undo/Redo** | `include/ProjectJournal.h`, `src/core/ProjectJournal.cpp`, `src/gui/UndoHistoryView.cpp` | Hybrid `QObject`-backed 100-step history engine combining auto-labeled XML checkpoints, reversible structural commands (MIDI FX, Modulators, Audio FX, Audio Clip edits, Track deletion), atomic `ScopedMacro` transactions, `jumpTo()`, MainWindow toolbar dropdown pill, dockable `UndoHistoryView`, and JSON-RPC control. |
| **CLAP Hosting & Presets** | `src/core/clap/`, `src/gui/widgets/ClapPresetBar.cpp`, `plugins/ClapInstrument/`, `plugins/ClapEffect/` | Native CLAP 1.x host with lock-free RT queues, sample-accurate automation, polyphonic note expressions, multi-bus sidechain, XWayland/X11 GUI lifecycle, timer/POSIX-FD extensions, `CLAP_PRESET_DISCOVERY` + `CLAP_EXT_PRESET_LOAD`, universal `.clapstate` user presets, and sidebar hot-reload. |
| **Linux VST3 Hosting & Presets** | `src/core/vst3/`, `src/tools/vst3_scanner/`, `src/gui/widgets/Vst3PluginPanel.cpp`, `src/gui/widgets/Vst3PresetBar.cpp`, `plugins/Vst3Instrument/`, `plugins/Vst3Effect/` | Native Linux VST3 host with `moduleinfo.json` fast-path + crash-isolated `openloops-vst3-scanner` subprocess & blacklist, single- and split-component (`IConnectionPoint`) support, `IMidiMapping`, live Touch/Latch automation recording, `IPlugView` + `Steinberg::Linux::IRunLoop` GUI hosting (inline X11 embed on XCB, XWayland floating window on Wayland), fallback knob grid, and `Vst3PresetBar` (`IUnitInfo` factory programs + `.vstpreset` read/write). |
| **Content & Plugin Manager** | `src/core/ContentManager.cpp`, `src/gui/modals/ContentManagerDialog.cpp`, `data/content/catalog.json` | Manifest-driven streaming downloader with per-platform `platform_sha256` verification, automatic `.deb`/`.zip`/`.tar.*`/`.7z` archive extraction (for CLAP plugins, Linux `.vst3` bundles, SoundFonts, and companion factory data), and multi-file uninstall tracking. |
| **Offline DSP & Track Freeze** | `src/core/AsyncJob.cpp`, `src/core/TrackFreezer.cpp`, `src/core/AudioTools.cpp` | `AsyncAudioJob` seam for off-RT bouncing, non-destructive `TrackFreezer`, WSOLA time-stretch/pitch-shift, transient detection/slicing, and Song range consolidation. |
| **Live Recording & Mixer `IN` Strip** | `src/core/AudioRecorder.cpp`, `src/gui/MixerInputStrip.cpp`, `src/gui/widgets/InputMonitorPill.cpp`, `src/core/audio/AudioJack.cpp`, `src/core/audio/AudioPortAudio.cpp` | Lock-free ring buffer WAV capture, 64-bar retrospective ring with `RetroBucketMeta` clock tracking and `FlowTagSpan` tagging, pre-capture DC blocker, Butterworth HPF, phase invert, Input FX chain, direct monitor, latency offset, `<audioinput>` XML persistence, Count-In, On-Input auto-threshold, and Split-Take comping. |
| **Plug-and-Play MIDI Router** | `include/MidiRouter.h`, `src/core/midi/MidiRouter.cpp`, `src/core/midi/MidiPort.cpp`, `src/core/midi/MidiAlsaSeq.cpp`, `src/gui/widgets/SessionTelemetryWidget.cpp` | Zero-config `Track` auto-play to the focused `InstrumentTrack` with duplicate-note prevention and clean NoteOff/Sustain-Off flushing, per-device `Track` / `Remote` role persistence, canonical ALSA device key reconnect across dynamic client ID changes and unplugged XML saves, lock-free RT MIDI activity telemetry pill, and hot-plug notifications. |
| **Local JSON-RPC Server** | `src/core/rpc/` (`OpenLoopsRpcServer.cpp`, `RpcTracksAndMixer.cpp`, `RpcPatternsAndMidiFx.cpp`, `RpcRecordingAndFx.cpp`, `RpcModulators.cpp`, `RpcLoopDeckAndScripts.cpp`) | Modular Unix domain socket JSON-RPC 2.0 server for live coding, external companion apps (AI stem splitters, DJ/stage controllers), full session/clip/note/automation/selection introspection, `SampleTrack`/`SampleClip` management, and bus I/O routing. |

---

## 5. Adding a New Built-in Plugin

Follow the modular layout used by `plugins/SoftClipper/`, `plugins/LoFiColor/`, and `plugins/DrumRack/`:

1. **Separate pure DSP (`*Dsp.h`) from Qt/LMMS glue:** Keep `*Dsp.h` header-only with zero Qt dependencies so it can be unit-tested directly and audited for RT-safety.
2. **Plugin boilerplate:**
   * **Effects:** Derive from `Effect` + `EffectControls` + `EffectControlDialog`. Override `processImpl(SampleFrame*, f_cnt_t)` (or `processAudioBufferImpl(AudioBuffer&)` for Aux 3/4 sidechain) and `latencySamples() const` if introducing lookahead/oversampling latency.
   * **Instruments:** Derive from `Instrument` (use `Flag::IsSingleStreamed` if voices interact via choke groups or shared FX) + `InstrumentView`.
   * **Backward compatibility on upgrades:** Always default newly added models to transparent/off values so existing `.mmp`/`.mmpz` projects load identically.
3. **Register in CMake:**
   * Add `plugins/<Name>/CMakeLists.txt` using `include(BuildPlugin)` and `build_plugin(<target> ... MOCFILES ... EMBEDDED_RESOURCES logo.png)`.
   * Add `<Name>` to `LMMS_PLUGIN_LIST` in [`cmake/modules/PluginList.cmake`](../cmake/modules/PluginList.cmake).
4. **Add a CTest Suite (`tests/src/core/<Name>Test.cpp`):**
   * Use `QTEST_MAIN(...)` (not `QTEST_GUILESS_MAIN`) when verifying `createView()` + `view->grab()`.
   * Register `QDir::addSearchPath("plugins", QCoreApplication::applicationDirPath() + "/../plugins")` and call `getPluginFactory()->discoverPlugins()` in `initTestCase()`.
   * Set `qputenv("OPENLOOPS_DISABLE_RPC", "1")` in `initTestCase()` so parallel tests never contend on the RPC socket.
   * Register in [`tests/CMakeLists.txt`](../tests/CMakeLists.txt) with `add_dependencies(<TestName> <plugin_target>)` and `set_target_properties(<TestName> PROPERTIES ENABLE_EXPORTS ON)`.
   * Note: `SerializingObject::saveSettings`/`loadSettings` are `protected` — tests should call public `saveState(doc, root)` and `restoreState(el)`. Logarithmic `AutomatableModel`s serialize as child XML elements `<name value="..." scale_type="log"/>` rather than parent attributes.
