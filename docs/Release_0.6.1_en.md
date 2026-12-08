# Verb Room 0.6.1

[Українською](Release_0.6.1_uk.md) · [User manual](Manual_en.md) · [0.6.0 release notes](Release_0.6.0_en.md)

## What's new

- **Look at and Along path.** In WebView, activating Along path or selecting a Look at target zeros the source Azimuth or listener Yaw in one Undo step. Adjust the angle afterwards to add an offset. Loading a project or preset preserves the saved angles.
- **Path → Shape.** A responsive grid groups position, size, height, orientation and traversal controls. Sliders provide live preview, one Undo step per drag and cancellation with Esc.
- **FX portal (Preview).** **Add FX portal** creates an aperture with Echo on and Dispersion off. Switch and reorder each module independently. With Echo off, the aperture produces a single physical-time arrival through its centre, which Dispersion can process. **Build-up** accumulates dispersion in the Echo loop when both modules are enabled. Dispersion offers Length 0–100 ms, centre Frequency 100–8000 Hz, Width 0.5–6 octaves and Down/Up direction. Classic shows module labels such as **FX E→D**. WebView contract 1.4 exposes `portals.modules`, `echo.enabled`, `dispersion` with read-only `effectiveMs`, and `order` via the portal state and `portal.create` / `portal.set`. [FX portal manual](Manual_en.md#fx-portal-preview)

## Compatibility

The processor exposes 283 APVTS parameters and 16 `Mod Out` parameters at indices 283–298 (299 total). A VST3 host sees 300 parameters with Bypass at index 299. Scene format v2 and XML project state are retained. Both `.verbroom` formats 1 and 2 load, and new presets are saved as format 2.

Ordinary Echo portals with default module settings produce the same audio and save the same scene bytes as 0.6.0. Verb Room 0.6.0 opens an FX portal as an ordinary Echo using its Echo settings. That includes portals saved with Echo off. Saving there drops the module settings. Scenes made with the private D1 prototype (`kind=dispersive`) load as Echo plus Dispersion with Build-up.

## Known limits

- Dispersion has a budget of 128 all-pass sections. At high frequencies the attained length can be shorter than requested. For example, at 2000 Hz with Width 6 octaves and Up, the limit is around 8 ms. The panel shows the effective length when the reduction is substantial. Changes to long sweeps can take up to about 0.3 s to become audible while the new settings warm up.
- Echo and Dispersion are linear in normal operation, so outside Build-up their order generally sounds the same. Pitch and Reverse are candidates for future modules. Doppler amount and Scene State are outside this release.
- Undo from the native editor does not restore a source's Azimuth after a WebView orientation change. The Classic Space zone list (V04e) and the historical Manual `e1_neutral_null` check are known issues. Switching buses or disabling routes in a heavy 32-source/64-point AmbiX3 scene can produce isolated blocks of about 25–43 ms.
- Local verification covers Windows. The macOS and Linux builds come from CI and still need real-host testing.

## Verification

The owner checked the pre-release build in REAPER on Windows. Release checks use an isolated Windows x64 build, sequential WebView tests, the C++ suites and a standalone test host.

Windows checks passed 339/339 WebView tests, 9 schemas, 16 fixtures and 1,083 captured messages, plus 41/41 FX portal processor checks and 38/38 FX portal DSP checks. All four VST3 host smoke modes passed, including enumeration of 300 host parameters. Against 0.6.0, the 32 Echo hashes and 32 deterministic output files matched. All seven settled impulse comparisons and all three project-state reload comparisons passed. The unpacked Windows converter passed CSV and HDF5 SOFA conversion and validation.

## Packages

Each archive has a `.sha256` companion and includes `THIRD_PARTY_DIRECTIVITY.md`, presets and the directivity converter in `tools/`. Close the DAW before replacing the entire VST3 bundle. See the archive's `INSTALL.txt` for requirements.

| Platform | Archive | Build |
| --- | --- | --- |
| Windows x64 | `VerbRoom-0.6.1-win64.zip` | Local Release, AVX2/FMA. WebView2 or Classic. |
| macOS Universal | `VerbRoom-0.6.1-macos-universal.zip` | CI, arm64 and x86_64. WKWebView. |
| Linux x86_64 | `VerbRoom-0.6.1-linux-x86_64.tar.gz` | CI, Ubuntu 24.04 target. Classic. |

[Downloads](https://bodzijun.github.io/sbp-verb-room/#download) · [Packaging](Packaging_en.md)
