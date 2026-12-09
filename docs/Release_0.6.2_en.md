# Verb Room 0.6.2

[Українською](Release_0.6.2_uk.md) · [User manual](Manual_en.md) · [0.6.1 release notes](Release_0.6.1_en.md)

## What's new

- **Unified Orientation Undo/Redo.** Activating **Along path** or selecting a **Look at** target now resets the source Azimuth (`s{n}az`) or listener Yaw (`laz`) inside the plug-in's own Undo step (`path.setFlags` with `resetAzimuth: true`, WebView contract 1.5, capability `orientation.resetAzimuth`). Undo and Redo restore both the orientation mode and Azimuth/Yaw in one step from WebView, the Classic/native editor, or host Undo, using standard host parameter gestures for Touch/Latch automation. While you hold the Azimuth/Yaw knob, the reset is skipped so only the mode or target changes and Undo reverts only that mode change. Loading projects, states, or `.verbroom` presets preserves saved angles. This resolves the 0.6.1 limit where Undo from the native editor did not restore a source's Azimuth. [Orientation manual](Manual_en.md#movement)
- **Fewer block-time spikes on bus and route switches.** Toggling active output stem buses (`setBusesLayout`) or reassigning a source's stem (`setSourceStem`) now reroutes engine groups in place off the audio thread instead of triggering a full engine rebuild and late-tail retrace, with zero audio-thread allocations. Active-partition FDL slicing balances non-zero partitions across the four control periods while preserving exact ascending accumulation order; dual-bank legacy IR swaps and Motion Tail Off→On handovers are pre-sliced across all four control periods; and E4a settle-handover feeds use AVX2 + zero-skip (with a scalar fallback) and a direct-indexed coefficient cache. In our Windows measurements on heavy 32-stereo-source (64-point), 8-Echo-portal AmbiX3 scenes, transition spikes dropped from 38–46 ms to 6–9 ms.
- **Windows static C runtime (`/MT`).** The Windows x64 VST3 plug-in and directivity converter link the static C runtime so they load on a fresh Windows 10/11 system without Visual C++ Redistributable. WebView2 Runtime is still required for the new web interface; without it the classic editor opens.

## Compatibility

The processor exposes 283 APVTS parameters and 16 `Mod Out` parameters at indices 283–298 (299 total). A VST3 host sees 300 parameters with Bypass at index 299. Scene format v2 and XML project state are unchanged. Both `.verbroom` formats 1 and 2 load, and new presets save as format 2.

Stationary audio output remains bit-identical to 0.6.1, 0.6.0, and 0.4.0 reference baselines across `motion_test`, `ST-S4` (5/5 hashes), and Echo portal scenes (32/32 hashes). Plain Echo scenes and legacy `.verbroom` presets save and load identically. WebView clients without contract 1.5 keep compatible behaviour.

## Known limits

- All measurements and local verification are on Windows. The macOS Universal and Linux x86_64 builds come from CI without audio/host verification there and still need real-host testing.
- At 96 kHz, the steady-state CPU load of a heavy 4-group AmbiX3 scene with 8 Echo portals remains above the block budget (addressing steady-state 96 kHz load requires a non-uniform / hybrid tail, planned for 0.8).
- In the scalar fallback of the E4a handover feed (macOS arm64 and Linux builds without AVX2), floating-point summation order differs from AVX2; differences are limited to least-significant bits during settle-handover transition blocks and do not affect stationary audio.
- The Classic Space zone list (`V04e`) and the historical Manual `e1_neutral_null` check remain known issues. New features, Scene State (0.7), and hybrid/NUPC tails (0.8) are outside this patch release.

## Verification

Verification uses an isolated Windows x64 Release build (`/MT`, AVX2/FMA, 0 compiler/linker warnings), sequential WebView tests, the C++ suites, and a standalone VST3 test host.

Windows checks passed 339/339 WebView tests, 9 schemas, 16 fixtures and 1,083 captured messages; 712/0 `editor_commands`, 370/0 `web_bridge`, 169/0 `web_shell`, 17/0 `r062_orientation_undo` (`VERB_ONLY_R062_UNDO=1`), 32/0 `r062b_transitions` (`VERB_ONLY_R062B=1`), 41/0 FX portal processor checks, 38/0 FX portal DSP checks, 48/0 `motion_test`, 132/0 `ST-S4` (5/5 reference hashes), 30/0 `VerbPluginStress`, 46/46 Release CTest suites (including `engine_groups` separately and quiet-CPU `directivity_integration` at +0.27%), and all four VST3 host smoke modes (300 host parameters). Static CRT verification confirmed zero dynamic VC++/UCRT DLL imports in both `Verb Room.vst3` (19 Windows system DLLs) and `verbdir_tool.exe` (`KERNEL32.dll` only). Against 0.6.1, all 32 Echo hashes (matching 0.6.0/0.6.1/0.6.2), 32 deterministic output files, 7/7 settled impulse comparisons, and 3/3 project-state and legacy `.verbroom` reloads passed (`COMPAT 0 failures`). The unpacked Windows converter passed CSV and HDF5 SOFA conversion and validation, and scalar compilation (`VERB_AVX2=OFF`) passed with 0 warnings.

## Packages

Each archive has a `.sha256` companion and includes `THIRD_PARTY_DIRECTIVITY.md`, presets, and the directivity converter in `tools/`. Close the DAW before replacing the entire VST3 bundle. See the archive's `INSTALL.txt` for requirements.

| Platform | Archive | Build |
| --- | --- | --- |
| Windows x64 | `VerbRoom-0.6.2-win64.zip` | Local Release, AVX2/FMA, static CRT (`/MT`). WebView2 or Classic. |
| macOS Universal | `VerbRoom-0.6.2-macos-universal.zip` | CI, arm64 and x86_64. WKWebView. |
| Linux x86_64 | `VerbRoom-0.6.2-linux-x86_64.tar.gz` | CI, Ubuntu 24.04 target. Classic. |

[Downloads](https://bodzijun.github.io/sbp-verb-room/#download) · [Packaging](Packaging_en.md)
