# Third-Party Licenses & DSP Attributions

OpenLoops Studio is distributed under the **GNU General Public License v2.0 or later** (see [LICENSE.txt](LICENSE.txt)) and is forked from [LMMS](https://lmms.io).

OpenLoops Studio incorporates selected MIT-licensed and open-source DSP algorithms from the following upstream creators and projects. We gratefully acknowledge their work and preserve their original copyright notices and licenses below.

---

## Airwindows DSP Algorithms (MIT License)

Selected audio DSP algorithms in OpenLoops Studio are ported directly from **Airwindows** by **Chris Johnson** (<https://www.airwindows.com/>, <https://github.com/airwindows/airwindows>):

* **`SoftClipper`** (`plugins/SoftClipper/AirwindowsClippers.h`):
  * **PurestDrive** — dynamic slew-sensitive sine harmonic saturation
  * **Mackity** — classic 90s console preamp overdrive & pre/post filtering
  * **ClipOnly2** — slew-smoothing mastering peak clipper
* **`ReverbSC`** (`plugins/ReverbSC/AirwindowsReverbs.h`):
  * **Galactic** — 12-delay Householder ambient/space reverb with quadrature vibrato
  * **kPlateA** — 5×5 Householder studio plate reverb with early-reflection allpass diffusion and bandpass matrix
  * **ClearCoat** — 16-delay 4×4 Householder studio room/ambience reverb with SubTight low-end control

```text
MIT License

Copyright (c) 2016-2026 Chris Johnson (Airwindows)

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

---

## Other Notable Upstream Components

* **LMMS** — Copyright (c) LMMS Developers (<https://lmms.io>), GPL-2.0-or-later.
* **ReverbSC / Soundpipe FDN Reverb** — Algorithm by Sean Costello, C implementation by Paul Batchelor (`plugins/ReverbSC/`).
* **CLAP Audio Plugin API** — Copyright (c) 2021-present Alexandre Bique & CLAP contributors (<https://github.com/free-audio/clap>), MIT License.
* **HIIR Oversampling Library** — Copyright (c) Laurent de Soras, WTFPL.
* **Three.js** (`python/vj_toy/vendor/three.module.min.js`, r170) — Copyright (c) 2010-2024 three.js authors (<https://threejs.org/>), MIT License.

---

## Bundled Release Instruments & SoundFont

Official OpenLoops Studio Linux release archives (AppImage & `.tar.gz`) bundle the following unmodified third-party open-source instruments and SoundFont for out-of-the-box playability:

* **Dexed** (`Dexed.clap`) — 6-operator Yamaha DX7 FM synthesizer by Pascal Gauthier & contributors (<https://github.com/asb2m10/dexed>), licensed under **GPL-3.0**.
* **OB-Xf** (`OB-Xf.clap` + factory patches/themes) — Oberheim OB-X analog synthesizer emulation maintained by the Surge Synth Team (<https://github.com/surge-synthesizer/OB-Xf>), licensed under **GPL-3.0**.
* **FluidR3Mono_GM.sf3** — General MIDI SoundFont (Ogg Vorbis SF3 compressed from FluidR3_GM by Frank Wen, distributed via MuseScore <https://github.com/musescore/MuseScore>), licensed under the **MIT License**.

