# OpenLoops Studio

**OpenLoops Studio** is a lean, modernized, open-source pattern-based Digital Audio Workstation forked from [LMMS](https://lmms.io) (`master` / post-`1.3.0-alpha.2`).

## Vision

OpenLoops aims to be a fast, modern, scriptable open-source successor to FL Studio's pattern/Piano Roll workflow:

1. **Lean Qt 6 / C++20 Core:** Strips ~70k+ LOC of legacy plugins, bundled LADSPA suites, Qt 5 compatibility, Wine/VST2 bridges, and redundant submodules from LMMS `master` so the core DAW stays fast to build and easy to refactor.
2. **Modern Native Plugin Ecosystem (CLAP first, then VST3):** Instead of maintaining dozens of aging in-tree synths, OpenLoops focuses on a clean CLAP-inspired internal plugin API so modern cross-platform synths and effects (Surge XT, Vital, OB-Xf, Odin 2, Dexed, Airwindows, Dragonfly Reverb, etc.) work natively across Linux, Windows, and macOS.
3. **Real-Time Safety, DAG PDC & Audio Recording:** Lock-free real-time audio engine (verified with Clang RealtimeSanitizer), multi-channel mixer routing with automatic Plugin Delay Compensation, and self-contained `.olp` project bundles for multi-track audio recording.
4. **Algorithmic Music & Scriptability (`openloops-rpc`):** A clean local JSON-RPC command layer routed through the Undo stack—enabling Python / Sonic Pi-style live coding (quantized pattern hot-swap and parameter automation) as well as optional external AI/MCP project scaffolding with zero AI or Python runtime bloat inside the C++ binary.

## Curated Built-in Plugins (22)

* **Instruments (7):** `AudioFileProcessor` (Sampler), `SlicerT` (Slicer), `TripleOscillator`, `Kicker`, `Sf2Player`, `Lb302`, `Monstro`
* **Effects & Meters (11):** `Eq`, `Compressor`, `LOMM`, `ReverbSC`, `Delay`, `SlewDistortion`, `FrequencyShifter`, `Dispersion`, `PeakControllerEffect`, `Oscilloscope`, `SpectrumAnalyzer`
* **I/O & Open Formats (4):** `MidiImport`, `MidiExport`, `Lv2Instrument`, `Lv2Effect`

## Building (Qt 6 + C++20)

Zero CMake flags are required for the lean Qt 6 build:

```bash
cmake -B build -G Ninja
cmake --build build
```

Run unit tests (headless):

```bash
for t in build/tests/*Test; do QT_QPA_PLATFORM=offscreen "$t"; done
```

Optional sanitizers:
* `-DWANT_RTSAN=ON` (Clang RealtimeSanitizer — audio-thread safety checks)
* `-DWANT_ASAN=ON` / `-DWANT_TSAN=ON` / `-DWANT_UBSAN=ON`

## Roadmap

* **`v0.1.0-alpha.0` (Current Baseline):** Trimmed Qt 6-only fork, 22 curated plugins, zero compiler warnings, green unit test suite.
* **`v0.1.0-alpha.1`:** `PluginInstance` seam, native **CLAP** instrument & effect hosting, and **`openloops-rpc` v0** + Python live-coding SDK.
* **`v0.1.0-alpha.2`:** Lock-free RT audio engine cleanup (`RTSan`-clean), multi-channel DAG PDC, and **VST3** hosting.
* **`v0.2.0-alpha.1`:** Self-contained `.olp` project bundles, lock-free Playlist audio recording, `AsyncAudioJob` worker queue, FL-grade Piano Roll upgrades, and optional MCP scaffolding adapter.

## License & Attribution

OpenLoops Studio is forked from **LMMS** (Copyright © 2008–2026 LMMS Developers) and is licensed under the **GNU General Public License v2.0 or later** (see `LICENSE.txt`), compatible with GPL-3.0.
