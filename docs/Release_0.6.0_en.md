# Verb Room 0.6.0

[Українською](Release_0.6.0_uk.md) · [User manual](Manual_en.md) · [0.5.3 release notes](Release_0.5.3_en.md)

## What's new

- **Spatial modulation drivers.** Creative modulation adds four drivers: **Height above floor**, **Angle off-axis**, **Source-to-source distance** (measured to a chosen **Reference source**) and **Direct occlusion**. Each route can control audio, a `Mod Out` slot or MIDI. See [Modulation](Manual_en.md#motion-modulation) in the manual.
- **New audio targets.** **Portal level Δ** changes the return of Echo Portals, **Out bus level Δ** changes a whole stem bus including its dry signal, and **Directivity amount** blends the instrument profile used for direct, diffracted and early sound.
- **WebView contract 1.3.** The editor detects the new routes through the `modulation.spatialRouting` capability (`contractMinor` 3). The preset container stays at format 2.
- **Less CPU in static Motion.** Motion reuses its acoustic calculations while a pose does not change. Early-path solving does less repeated work, and input gathering reads each input once. Output stayed bit-identical to the previous engine in all reference scenarios.
- **Directivity converter on macOS and Linux.** The macOS Universal and Linux x86_64 packages include a terminal converter (`tools/verbdir_tool` and `tools/verbdir-converter.sh`) for CSV, HDF5 SOFA and directional WAV directories. SOFA dependency setup is optional, asks for consent and supports a user-selected Python environment. SOFA files with literal `*` or `?` in their names now open by their exact path.
- **Windows converter.** **Set up SOFA support** picks Python 3.13, 3.12, 3.11 or 3.10 through the `py` launcher and installs prebuilt `numpy` and `h5py` packages only (`--only-binary`).
- **Examples and guides.** All three packages include a synthetic CC0 example (`tools/examples/example_directivity.csv`) and AI-assisted conversion guides in [English](Directivity_AI_assisted_en.md) and [Ukrainian](Directivity_AI_assisted_uk.md).
- Fixed: Fit range button in the main window did not confirm in the plugin (second click was swallowed by host key handling); the bug existed since 0.5.3.

## Compatibility

Verb Room 0.6.0 keeps 283 APVTS parameters plus `Mod Out 1–16` at indices 283–298. VST3 hosts see 300 parameters, with Bypass at index 299. Project states and presets keep the existing XML structure and `.verbroom` format 2. Format 1 `.verbroom` files still load.

The released 0.5.3 plug-in skips routes with an unknown driver or target. If you save a 0.6.0 project or preset again in 0.5.3, the new routes and their `Mod Out` and MIDI assignments are lost.

Settled impulse comparisons of the Windows VST3 modules 0.5.3 and 0.6.0 passed all seven cases, with a maximum difference of `1.11758709e-08 FS` and an energy difference of at most `2.61782e-08 dB`. Default and Modulation matched bit for bit. Three old-state and preset reload cases passed with no difference. A deterministic comparison with a manually timed tail worker matched all 32 output files (audio, JUCE state, `.verbroom`, Mod Out and MIDI) of eight scenarios byte for byte. Two format 1 `.verbroom` presets from the Windows package and a format 2 fixture reproduced their impulses exactly after saving and reloading.

## Performance

Static Motion is the main beneficiary. In paired measurements (P2), the median mean block time was 4.6% lower with 8 sources (three pairs) and 20.7% lower with 32 sources (two pairs). These samples are small. Other scenarios stayed within run-to-run variation. Background OS load during the measurements was about 6–8%. All 31 accepted runs had zero C++ allocations in `processBlock`.

## Known limits

- **Direct occlusion** typically lags by one or two processing segments and covers only the direct sound. At 100%, diffracted sound can still be audible.
- **Reference source** is not available for the listener.
- **Doppler amount** modulation is deferred. Live freehand capture of movement, animated surfaces, coupled spaces and a hybrid tail are not part of this release.
- In a scene with 32 sources, 64 points and AmbiX3 output, disabling routes or switching stem buses can produce single audio blocks of about 25–43 ms. 0.5.3 shows the same behaviour, so this is not a regression. It is on the backlog.
- The classic Space page zone list (V04e test) and the historical Manual neutral-null test (`e1_neutral_null`) repeat the known 0.5.3 deviations.
- 0.6.0 was tested only on Windows. The macOS and Linux packages and converter smoke tests come from CI. Real-host testing on macOS and Linux is still pending.

## Test status

The owner tested the 0.6.0 build in REAPER on Windows. Local release verification uses automated WebView and C++ tests, a standalone VST3 test host and the unpacked Windows converter.

Windows verification passed 332/332 Web UI tests, 9 schemas, 16 fixtures and 1,083 captured messages, all four VST3 smoke modes (300 host parameters), and CSV and HDF5 SOFA conversion followed by profile validation from the unpacked archive. Release CTest passed 41/41 when run serially. The separate engine groups test passed 149 comparisons with zero audio callback allocations. Motion and stem bus reference hashes match the previous releases. The historical Manual neutral-null test and the classic V04e zone list still show their known 0.5.3 deviations.
