# Verb Room 0.5.1

[Українською](Release_0.5.1_uk.md) · [User manual](Manual_en.md) · [0.5.0 release notes](Release_0.5.0_en.md)

## What's new

- **Clutter visibility fix after automatic tail-length settles:** `Engine::Impl::publishTailLength()` now constructs `World(World::AlreadyModeled, Scene, const World&)` instead of re-running `modelScene()`, preventing `clutter.count` and `roughness` from resetting to zero on presets with furniture/clutter (such as `Living room`) and preserving `BakeCache` content hashes.
- **Clearer UI for inactive host buses (`OUT 2–4`):** disabled auxiliary output buses now show dashed amber framing in the bus meters and mixer `OUT` indicator (`stem-off` / `source-out.warning`) along with tooltips explaining how to enable auxiliary outputs (e.g. REAPER Pin Connector) and noting the automatic fallback to `OUT 1`.
- **Cross-platform CI test parity and test hygiene:**
  - `ST-S1`, `ST-S4`, and `ST-S5` (`SourceStemsTest.h`, `StemBusesTest.h`, `DryFoldDownTest.h`) preserve bit-identical Windows AVX2 0.4.0 FNV hashes (`VERB_REQUIRE_AVX2`) and byte-identical 0.4.0 fixture round-trips under `_WIN32`, while verifying structural XML equivalence (relative float tolerance), sample finiteness, non-silence, and deterministic self-repeatability on macOS Universal and Linux x86_64.
  - Resolved an MSVC `C4244` integer-to-float conversion warning in `PluginProcessor.cpp`, refined two boundary tolerances in `e2_freeze_test.cpp` (with freeze DSP untouched), and moved the obsolete pre-E1 `e1_neutral_null` baseline check to CTest `CONFIGURATIONS Manual`.

## Compatibility

Verb Room 0.5.1 keeps the 0.5.0 project state format, `.verbroom` format 2, `BakeCache` schema, WebView contract (`contractVersion: 1`, `contractMinor: 2`), and 299-parameter APVTS layout (`Mod Out 1–16` at indices 283–298) unchanged. Older projects and presets load with identical compatibility behavior.

In settled `0.5.0` to `0.5.1` Windows VST3 impulse comparisons, `default`, `legacy`, `VSL Grand Hall`, and `AmbiX3` matched bit-identically (2,112,000 float samples total), and the remaining three scenes passed within `1.12e-8 FS` (`COMPAT 0 failures`). Saved `0.5.1` project states also passed round-trip impulse reload checks within tolerance (max diff `<= 2.79e-9 FS`, `|dE| <= 9.21e-9 dB`, `0` failures):

| Case | Channels | Samples | Different samples | Max diff | Energy diff (`dE`) |
| --- | --- | ---: | ---: | ---: | ---: |
| `default` | 2→2 | 192,000 | 0 | `0 FS` | `0 dB` |
| `legacy` | 2→2 | 192,000 | 0 | `0 FS` | `0 dB` |
| `VSL Grand Hall` | 64→2 | 192,000 | 0 | `0 FS` | `0 dB` |
| `AmbiX3` | 16→16 | 1,536,000 | 0 | `0 FS` | `0 dB` |
| `Path + azimuth keys` | 2→2 | 192,000 | 79,796 | `1.86e-9 FS` | `2.62e-8 dB` |
| `Modulation` | 2→2 | 192,000 | 75,567 | `1.86e-9 FS` | `7.33e-9 dB` |
| `Wide AmbiX3` | 64→64 | 6,144,000 | 590,869 | `1.12e-8 FS` | `-6.10e-10 dB` |
| Round-trip: `default` | 2→2 | — | — | `2.79e-9 FS` | `9.21e-9 dB` |
| Round-trip: `VSL Grand Hall` | 64→2 | — | — | `6.98e-10 FS` | `-5.41e-9 dB` |
| Round-trip: `Zones + MIDI + linked rig` | 2→2 | — | — | `0 FS` | `0 dB` |

## Known limits

- Unchanged from [0.5.0](Release_0.5.0_en.md): multi-out VST3 routing depends on the host (in REAPER, enable aux inputs/outputs in Pin Connector and set `Plug-in bus size = 2`), real macOS and Linux host testing remains open, and Linux ships the classic editor only.
- Note on Web `About → What's new`: now updated dynamically for `0.5.1`.

## Test status

Verified on Windows x64 (`REAPER` owner check of clutter presets and `OUT 2–4` indicators plus web schema/Playwright suites, C++ core/processor suites, VST3 smoke tests, and `0.5.0 → 0.5.1` impulse compatibility). Ships as VST3 builds only.
