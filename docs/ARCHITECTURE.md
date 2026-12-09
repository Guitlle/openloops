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

### Running the Headless CTest Suite (29 Suites)
Every core subsystem and modern built-in plugin has automated DSP, XML round-trip, and headless Qt `offscreen` GUI verification:

```bash
QT_QPA_PLATFORM=offscreen ctest --test-dir build/tests --output-on-failure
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
| **Full-Graph DAG PDC** | `src/core/Mixer.cpp`, `src/core/AudioBusHandle.cpp`, `include/Effect.h`, `include/Instrument.h` | Traverses Instruments, Track FX, Mixer DAG, and Aux 3/4 sidechain sends; inserts automatic delay compensation based on `latencySamples()`. |
| **Multi-Bus Aux 3/4 Sidechain** | `include/AudioBuffer.h`, `src/core/Effect.cpp` | `AudioBuffer` supports stereo channel groups (`groupBuffers(0)` = Main 1/2, `groupBuffers(1)` = Aux 3/4). Effects override `processAudioBufferImpl(AudioBuffer&)` to read group 1 cleanly while `Effect::processAudioBuffer` handles planar sync and silence tracking. |
| **CLAP Hosting** | `src/core/clap/`, `plugins/ClapInstrument/`, `plugins/ClapEffect/` | Native CLAP 1.x host with lock-free RT queues, sample-accurate automation, polyphonic note expressions, multi-bus sidechain, XWayland/X11 GUI lifecycle, timer/POSIX-FD extensions, and sidebar hot-reload. |
| **Offline DSP & Track Freeze** | `src/core/AsyncJob.cpp`, `src/core/TrackFreezer.cpp`, `src/core/AudioTools.cpp` | `AsyncAudioJob` seam for off-RT bouncing, non-destructive `TrackFreezer`, WSOLA time-stretch/pitch-shift, transient detection/slicing, and Song range consolidation. |
| **Live Recording** | `src/core/AudioRecorder.cpp`, `src/core/audio/AudioJack.cpp`, `src/core/audio/AudioPortAudio.cpp` | Lock-free ring buffer capture to WAV with Count-In, On-Input auto-threshold, monitoring, and Split-Take comping. |
| **Local JSON-RPC Server** | `src/core/rpc/OpenLoopsRpcServer.cpp` | Unix domain socket JSON-RPC 2.0 server dispatching UI/model mutations onto the Qt main thread cleanly. |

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
