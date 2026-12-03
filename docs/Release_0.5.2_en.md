# Verb Room 0.5.2

[Українською](Release_0.5.2_uk.md) · [User manual](Manual_en.md) · [0.5.1 release notes](Release_0.5.1_en.md)

## What's new

- **Acoustic Portals (Preview) — Directional 3D Echo Portals:**
  - Place up to **8** directional 3D echo reflectors anywhere in the scene (`X / Y` `−200…+200 m`, `Z` `0…30 m`, **Facing** `−180…+180°` with normal indicator, **Width** `0.5…40 m`, **Level** `−36…+12 dB`) to model distant slapbacks and echoes off cliffs, treeline banks, building facades, or canyons without enlarging room walls or re-tracing the room or late tail. **Echo** is the first module of an extensible **Portals** slot (ready for future Dispersive / Pitch types).
  - Choose **Distance** (physical source-to-portal-to-listener delay plus optional **Extra delay** `0–1500 ms`) or **Time** (fixed **Delay** `0–1500 ms`), and shape repeats with **Feedback** (`0–85 %`), **Taps** (`1–8`), **Diffusion**, **Damping**, **Spread**, and **Wind mod** (`0–100 %`).
  - Directionally spatialized into the active output layout (stereo, Decca Tree, surround, or AmbiX), updated lock-free in real time with zero audio-thread allocations, kept per stem bus (`Out 1–4`), and automatically captured (with extended tail length) in **Export IR**.
  - Edit via native Verb Room sliders in **Edit room → Scene → Portals (Preview)** (or the compact **Portal** row in Classic UI) and drag reflectors directly across all four views (**Plan** and **3D** horizontally at current height; **Front** and **Side** vertically along `Z` with floor drop-lines) with single-step Undo, `Esc` cancel, and `Delete`/`Backspace` removal.
- **Decca Tree (LRC) and Stereo (Spaced AB) microphone arrays:**
  - **Decca Tree (LRC)** (`3 ch`: `L, R, C = Out 1, 2, 3`, omnidirectional default while retaining 3 capsules under **Human ears**) adds **L–R spacing** (`0.5–4.0 m`, default `2.0 m`), **Center forward** (`0.0–3.0 m`, default `1.5 m`), and **Center trim** (`−18…+6 dB`, applied to wet `Out 3` and synchronized with **Dry Fold down** `C`).
  - **Stereo (Spaced AB)** (`2 ch`, omnidirectional default, collapses to `±radiusM` under **Human ears**) adds **L–R spacing** (`0.2–3.0 m`, default `1.0 m`).
  - Full geometry visualization and sliders in both WebView and Classic UI, **Fit to scene** automation footprint expansion, and backward-compatible conditional XML attributes on `VerbState/Output` (omitted at defaults).
- **Outdoor and forest spaces:**
  - Added the `Tree_bark` clutter material, expanded **Scene → Clutter** bounds (`Count` `0–100`, `Min height` `0.1–20 m`, `Max height` `0.2–25 m`), and added an optional 10th `.txt` `clutter` token `[materialName]` (omitted for default `Furniture_clutter`).
  - Added two built-in outdoor starter presets: **Forest (open clearing)** (`2` Echo Portals) and **Forest (dense canopy)** (`1` Echo Portal; `ceiling open`, irregular `Forest_treeline` perimeter, semi-transparent `Forest_canopy` crown plates above an open central skylight to avoid a boxy indoor room tone, and tall `Tree_bark` trunks).
- **Session-only A/B compare:** Added compact `[ A | B ]` and copy (`A→B` / `B→A`) controls in the WebView header (`comparison.capture` / `comparison.activate`), preserving local editor flags across switches and room loads without altering `.verbroom` or project state (`ab.persistInProject = false`).
- **Per-Stem IR Export (`Out 1–4`):** Added **Per point (flat)**, **Per point by stem folders (Out 1–4)** (`Out1/`–`Out4/`), and **Per stem mix WAV (Out 1–4)** (linear `<base>_OutN.wav` superposition including synchronized `Dry Fold down`) plus **All / Out 1–4** stem filtering in the WebView `Export IR` split menu and Classic UI, with `# Stem Out N` comments in `<base>_room.txt`.
- **Sources, Theme & editor polish:**
  - Widened `Sources → Rows` `Format`, `First In`, and `Ch` columns with `tabular-nums` so two-digit channel numbers (`10+`) and format labels display cleanly without clipping.
  - Added **Theme → Source colours instead of theme role** to colour source markers, multi-channel points, and labels by per-source colour in the 2D/3D viewport (reset by **Reset theme**).
  - Fixed scene-local custom material presets (such as `Forest_treeline` / `Forest_canopy`) in `surface.applyPreset` / `surface.create` and preserved viewport selection on non-resync protocol errors.
- **CI portability and test stability:** Widened non-`_WIN32` `xmlstruct::equivalent` tolerance to `2e-5` with `\r\n` normalization in `ST-S1`/`ST-S5`, and made idle `BakeState::Outdated` invalidation atomic inside `Engine::bakeStats()` to eliminate the `testP4Undo` timing race.

## Compatibility

Verb Room 0.5.2 preserves the `.verbroom` format 2 structure, `BakeCache` schema, WebView contract (`contractVersion: 1`, `contractMinor: 2`), and 299-parameter APVTS layout (`0` new host parameters) from 0.5.1. New `VerbState/Output` spacing/trim attributes and `.txt` clutter material tokens are omitted when equal to defaults so older projects and presets load cleanly and existing states match identically.

Settled `0.5.1 → 0.5.2` Windows VST3 impulse comparisons (`compat_settled`): `legacy` (`2→2`, 192,000 samples) and `VSL Grand Hall` (`64→2`, 192,000 samples) matched bit-identically (`0` different samples, `0 FS`, `0 dB`), and the remaining five scenes passed within `1.12e-8 FS` (`|dE| <= 2.62e-8 dB`, **`COMPAT 0 failures`**). Saved `0.5.2` project states also passed round-trip impulse reload checks within tolerance (`max diff <= 3.73e-9 FS`, `|dE| <= 9.21e-9 dB`, `0` failures):

| Case | Channels | Samples | Different samples | Max diff | Energy diff (`dE`) |
| --- | --- | ---: | ---: | ---: | ---: |
| `default` | 2→2 | 192,000 | 80,138 | `2.79e-9 FS` | `+9.21e-9 dB` |
| `legacy` | 2→2 | 192,000 | 0 | `0 FS` | `0 dB` |
| `VSL Grand Hall` | 64→2 | 192,000 | 0 | `0 FS` | `0 dB` |
| `AmbiX3` | 16→16 | 1,536,000 | 590,869 | `1.12e-8 FS` | `-6.10e-10 dB` |
| `Path + azimuth keys` | 2→2 | 192,000 | 79,796 | `1.86e-9 FS` | `+2.62e-8 dB` |
| `Modulation` | 2→2 | 192,000 | 75,573 | `1.86e-9 FS` | `-5.91e-9 dB` |
| `Wide AmbiX3` | 64→64 | 6,144,000 | 590,869 | `1.12e-8 FS` | `+6.10e-10 dB` |
| Round-trip: `default` | 2→2 | — | — | `2.79e-9 FS` | `+9.21e-9 dB` |
| Round-trip: `VSL Grand Hall` | 64→2 | — | — | `6.98e-10 FS` | `-5.41e-9 dB` |
| Round-trip: `Zones + MIDI + linked rig` | 2→2 | — | — | `3.73e-9 FS` | `-8.23e-9 dB` |

## Known limits

- Unchanged from [0.5.1](Release_0.5.1_en.md): multi-out VST3 routing depends on the host (in REAPER, enable auxiliary inputs/outputs in Pin Connector and set `Plug-in bus size = 2`), real macOS and Linux host testing remains open, and Linux ships the classic editor only.

## Test status

Verified on Windows x64 (`out/R052`: `check:schemas` 9 schemas / 12 frozen fixtures / 1,083 messages PASS, `web_tests` 301/301 PASS, `web_shell` 169/169 PASS, `verify_manual.py` PASS, `0`-warning isolated MSVC Release build in `out/R052/engine`, full C++ suites PASS incl. `w1_052`, `wave2_052`, `editor_commands` 587/587, `web_bridge` 366/366, `directivity_integration` 49/49, `t8_review` 16/16, `st_s1`, `st_s4` with 5/5 bitwise 0.4.0 FNV hashes, `st_s5`, `stage2_test` with 0 audio-thread allocs, `rt_test_scenes`, `5/5` consecutive `P4` undo runs, 4 VST3 smoke tests, and `0.5.1 → 0.5.2` settled VST3 compat `0 failures`); **owner live verification on Windows 11 in REAPER passed**. Ships as VST3 builds only.
