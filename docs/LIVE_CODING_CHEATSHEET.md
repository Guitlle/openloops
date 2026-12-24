# Pattern Live-Coding (`</>`) Cheat Sheet

OpenLoops Studio lets you write melodies, chords, polyrhythms, counterpoint, and drum grooves directly inside any Pattern row (or via the stackable **Live Pattern** MIDI FX) using a concise text notation inspired by FoxDot & TidalCycles.

---

## Quick Shortcuts {#shortcuts}

| Action | Shortcut / Control |
|---|---|
| Toggle `</>` Text Pattern mode on a Pattern row | Click the **`</>`** button on the track row |
| Evaluate / apply edits immediately | **`Enter`** or **`Ctrl+Enter`** |
| Queue edit to hot-swap cleanly on the next bar | Enable **Bar-Sync** toggle |
| Hush (silence) all live-coded rows | **`Ctrl+Shift+M`** |
| Open this guide from anywhere | **`F1`** or click **`?`** |

---

## Core Mini-Notation Operators {#operators}

| Syntax | Meaning | Example |
|---|---|---|
| `0 2 4 7` | Scale degrees relative to the row's Root & Scale (negative numbers go below root) | `0 2 3 5 -1 0` |
| `~` or `.` | Rest (silence for one step) | `0 ~ 4 ~` |
| `_` | Sustain / tie the previous note across this step | `0 _ _ 4` |
| `[a b]` | Subdivide one step evenly into faster notes | `0 [2 3] 4 [5 4 3 2]` |
| `(0,2,4)` | Play notes together as a chord | `(0,2,4) ~ (3,5,7) _` |
| `<a b c>` | Alternate: play `a` on cycle 1, `b` on cycle 2, `c` on cycle 3 | `0 2 <4 5 7> 3` |
| `*N` | Repeat / speed up `N` times inside one step | `ch*4` or `[0 4]*2` |
| `/N` | Slow down: stretch across `N` cycles | `[0 2 4 3]/2` |
| `?` or `?0.5` | Probability: randomly play (default 50% or custom `0.0–1.0`) | `0 2 4?0.7 7?0.3` |
| `\|` | **Stack / Counterpoint:** play parallel independent voices at once | `-7 _ -4 _ \| 0 2 [4 3] 2` |
| `x(k,n)` | Euclidean rhythm: distribute `k` hits evenly across `n` steps | `bd(3,8) \| cp(2,8)` |
| `@` / `^` / `'` | Octave shifts (`'` up, `` ` `` down) or explicit note names (`c4`, `eb5`) | `c4 eb4 g4 bb4` |

---

## DrumRack Mnemonics {#drums}

When a Pattern row targets a **DrumRack**, every pad in all 8 banks (128 pads) has its own `</>` mnemonic that you can type directly instead of MIDI note numbers:

- **Default Bank A:** `bd` (Kick), `sd` (Snare), `rm` (Rim), `cp` (Clap), `ch` (Closed Hat), `oh` (Open Hat), `lt`/`mt`/`ht` (Toms), `cr` (Crash), `rd` (Ride), `cb` (Cowbell), `sh` (Shaker), `tb` (Tambourine), `cg` (Conga), `fx` (FX)
- **Banks B–H:** Auto-named `b1..b16`, `c1..c16`, ..., `h1..h16` (plus curated factory kits like `tmbs`, `shk1`, `swp` in the PS1 Jungle/DnB banks).
- **Custom mnemonics:** Click the **`</>`** field inside any DrumRack pad inspector to rename a pad's mnemonic (duplicates and reserved operators are automatically rejected).

**Example — Classic Jungle / Breakbeat in one line:**
```text
bd ~ ~ ~ ~ ~ bd ~ ~ ~ bd ~ ~ ~ ~ ~ | ~ ~ ~ ~ sd ~ ~ [sd?0.6 ~] ~ [sd?0.5 ~] ~ ~ sd ~ ~ ~ | ch*16
```

---

## Contrapunto (Multi-Voice Counterpoint) {#counterpoint}

Because `|` stacks independent voices with their own rhythms and scale degrees, you can compose real multi-voice counterpoint in a single `</>` box:

- **2-Voice Contrary Motion (Bass Cantus Firmus + Florid Soprano):**
  ```text
  -7 _ -5 _ -4 _ -3 _ | 0 2 4 3 [2 1] 0 -1 0
  ```
- **3-Voice Baroque Texture with Alternation:**
  ```text
  -7 _ -4 _ | ~ 0 2 <1 2> | 4 3 [2 4] 3 2 1 [0 -1] 0
  ```
- **Augmentation / Diminution (Half-Speed vs. Double-Speed Motif):**
  ```text
  [0 2 4 3]/2 | [0 2 4 3]*2
  ```
- **Instant Diatonic Canon:** Add a **Note Echo** MIDI FX after the pattern with **Diatonic** enabled, delay `2 beats`, and shift `+4` (canon at the fifth) or `-7` (octave below).

---

## Tonnetz / Neo-Riemannian Harmony (`tz(...)`) {#tonnetz}

Walk Euler's Tonnetz harmonic lattice directly inside any `</>` pattern with automatic parsimonious voice-leading (each move slides only 1–2 notes by a semitone or whole step):

```text
tz(Fm: . L R P)/4
```

| Token | Move | Example (from `C`) |
| :--- | :--- | :--- |
| `.` or `0` | Hold current triad | `C` |
| `H` | Jump back Home | Start triad |
| `P` | **Parallel** (Major ↔ Minor) | `C → Cm` |
| `R` | **Relative** (Major ↔ Rel. Minor) | `C → Am` |
| `L` | **Leading-tone** (dreamy 1-semitone shift) | `C → Em` |
| `PL`, `LP`, `PR`, `RL` | Chain any ops in one step (chromatic mediants) | `C → Ab`, `C → Eb` |
| `N` / `S` / `X` | Nebenverwandt (`C→Fm`), Slide (`C→C#m`), Hexatonic (`C→Abm`) | Cinematic shifts |
| `?` | Algorithmic step (deterministic smooth `P/L/R` walk) | Wandering harmony |

- **Chord flavors & per-step modifiers:** Append `tri`, `maj7`, `m7`, `7` (dom7), `9`/`maj9`/`m9`, `sus2`/`sus4`, `m7b5` (half-dim), or `dim7` to the start chord **or any step**:
  - **Coltrane Changes (*Giant Steps*):** `tz(Bmaj7: . PR7 NPmaj7 PR7 NPmaj7 PR7 NPmaj7 H)/8`
  - **Jazz turnaround with dim7:** `tz(Fm: . Lmaj7 R9 Pdim7 H)/4`
- **Visual Tonnetz Explorer (`Ctrl+Shift+T`):** Press keys **`1`–`7`** to switch flavors live, **Right-click** any triangle for instant `dim7` tension, or turn on **▶ Ambient Walk** (notes capture live into LoopDeck's MIDI Strip!).
- **Melodic & arpeggio modes:**
  - `@root` (Bass root), `@mid` (middle voice), `@top` (top-voice melody)
  - `@arp` (up triad), `@arpd` (down), `@arpud` (4-note up-down wave), `@arp8` (8-note 2-octave cascading wave)
  - **`@{...}` custom chord-tone templates:** Index the active chord's voices directly (`0` = low, `1` = mid, `2` = high, `3`/`4` = 7th or upper octave, `-1` = lower octave), with rests `~`, subdivisions `[...]`, and dyads `(0,2)`:
    - Alberti bass: `tz(C@{0 2 1 2}: . L R P)/4`
    - Syncopated riff: `tz(Fm7@{0 ~ 2 [1 3]}: . L R P)/4`
    - Dyad + sparkle: `tz(Dm@{(0,2) 1 3 4 ~ 3 2 1}: . R L P)/4`

---

## Parameter Lanes & Baking to Piano Roll {#baking}

- **Vel / Oct / Dur lanes:** Pair your note pattern with space-separated velocity (`110 70 95 60`), octave (`0 0 1 0`), or duration patterns for human groove and accents.
- **Bake to Notes:** Click **Bake** anytime to convert a live-coded `</>` pattern into editable MIDI notes in the Piano Roll.
- **Python Script Track:** Place Python trigger clips on a **Script Track** in the Song Editor to live-swap `</>` patterns, mute tracks, or automate macros at exact bars.

