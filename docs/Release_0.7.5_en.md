# Verb Room 0.7.5 — Link to path follows the Listener, faster tail tracing

[Українською](Release_0.7.5_uk.md) · [User manual](Manual_en.md) · [0.7.0 release notes](Release_0.7.0_en.md)

## What's new

- **Link to path follows the Listener (first person).** The **Listener** is now a target in **Path → Link to path…**. A source follows the Listener's path with its own **Forward / Left / Up** offset (±50 m), for example footsteps that walk with the camera. **Forward** follows the direction of travel by default, or the Listener's view (**Listener view**, which uses the Listener's Yaw: manual Yaw, Azimuth keys, Along path or Look at). The Listener itself cannot be a follower. Deleting or unlinking the Listener converts the followers into their own paths in one Undo step.
- **Faster tail tracing.** A cheaper attenuation step (a multiplication instead of `pow`), an exact cache for the tail-length probe, and shared work chunks for several sources. On our machine, on one core with 48,000 rays (median of three runs), tracing is up to **1.7× faster**: Hall Stereo 1.73×, Studio door 1.48×, Bedroom 1.39×, AmbiX3 1.24–1.35×. A full tail rebuild is about 1.3–1.8× faster in our measurements, and shared chunks give 1.03–1.19× on a shared tail. Results depend on the CPU and the scene. The energy of the tail changes by at most 8.4·10⁻¹¹ dB per band (our acceptance limit was 0.05 dB), so the sound is unchanged.
- **New Manual section: performance on slower CPUs.** Why big scenes (such as a 32-group hall) are heavy, why a track can crackle at 256 samples and 48 kHz while REAPER processes it live (open MIDI editor, armed or recording track), and what helps: Anticipative FX, not arming the track, a 512–1,024-sample buffer while mixing, fewer sources and groups, a simpler room.
- **WebView contract 1.7.** `capabilities.features["path.followListener"]`, `target` up to 32 meaning the Listener, and `frame`: `path` or `listener`. Clients that do not send `contractMinor 7` get the 1.6 profile. Details are in the WebView contract document.

## Compatibility

- **Bit-for-bit tail hashes changed.** The faster attenuation step changes the last bits of the traced tail. If you compare impulse responses bit-for-bit against 0.7.0, expect different hashes. The sound is unchanged: the energy difference is far below audibility.
- **Presets and older builds.** A Listener link is saved with the source path link (`frame` is `path` or `listener`). Older builds (0.7.0 and earlier) open that source as a static source, and 0.7.5 restores the link. Projects and presets without a Listener link behave as in 0.7.0.
- **Host parameters.** No new host parameters: the VST3 layout is the same as in 0.7.0 (304 parameters, **Bypass** at index 303).

## Known limits

- **AmbiX3 at 96 kHz with a 128-sample block** and many points still runs close to the CPU limit. 0.7.5 makes tracing faster but does not change the architecture of the tail rebuild (there is no rolling re-trace yet).
- Big scenes remain heavy on slower processors. The largest part of block cost is the direct sound and early reflections of all sources, and lowering it is planned for 0.8 (SIMD, a weak-CPU profile). See the [Roadmap](Roadmap_1.0_en.md) and the new Manual section.
- Scene States (Preview) limits from 0.7.0 are unchanged. Local measurements and verification are on Windows x64. macOS Universal and Linux x86_64 builds come from CI without real-host testing. The Classic Space zone list (`V04e`) remains a known issue.

## Verification

Windows x64 Release regression on the final module: both golden `motion_test` hashes, the five `ST-S4` hashes and `Echo` 32/32 are unchanged, `engine_groups` 149/149 passes (one noise-floor line differs by 0.001 dB), new tests for the tail-length cache and shared chunks, Listener-link tests in the plug-in and in WebView, and the WebView contract and fixtures checks. Only the six traced tail hashes of the T0 scenes changed, for the reason given above. Real-host testing on macOS Universal and Linux x86_64 remains open.

## Packages

Each archive has a `.sha256` companion and includes `THIRD_PARTY_DIRECTIVITY.md`, presets, and the directivity converter in `tools/`. Close the DAW before replacing the entire VST3 bundle. See `INSTALL.txt` in each archive for platform requirements.

| Platform | Archive | Build |
| --- | --- | --- |
| Windows x64 | `VerbRoom-0.7.5-win64.zip` | Local Release, AVX2/FMA, static CRT (`/MT`). WebView2 or Classic. |
| macOS Universal | `VerbRoom-0.7.5-macos-universal.zip` | CI, arm64 and x86_64. WKWebView. |
| Linux x86_64 | `VerbRoom-0.7.5-linux-x86_64.tar.gz` | CI, Ubuntu 24.04 target. Classic. |

[Downloads](https://bodzijun.github.io/sbp-verb-room/#download) · [Packaging](Packaging_en.md)
