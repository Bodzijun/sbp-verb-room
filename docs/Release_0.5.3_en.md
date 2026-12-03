# Verb Room 0.5.3

[Українською](Release_0.5.3_uk.md) · [User manual](Manual_en.md) · [0.5.2 release notes](Release_0.5.2_en.md)

## What's new

- **Write movement in the DAW.** With Path and **Follow DAW** enabled, drag a source or listener marker along its path in Plan, Front, Side or 3D. In REAPER's Touch, Latch and Write modes, each drag writes one gesture to **Path position**. For a group or linked path, the gesture writes the driver's parameter. Start the drag with Shift or Alt for free X/Y movement. Enable automatic envelope addition in REAPER when writing automation.
- **Path timeline and azimuth.** Turn off **Follow DAW** to scrub independently of the host. **Linked** redistributes automatic timing points between keys. **Independent** moves one marker and retains the positions of the others. Right-click a source name to clear its timing or azimuth keys in one Undo step. The azimuth footer stays in place while editing. Enter angles up to ±23,040°, drag beyond the slider edge for more turns, or use **Azimuth offset °** in Along path mode.
- **Bake and automation ranges.** **Capture DAW pass for Bake** sits inside **Bake late tail** and is available with Motion off. Play the movement once, stop the capture and press **Bake path**. **Fit range** beside Pose lets you fit the default coordinate range to the scene. Click **Confirm fit** to apply it. Changing the range rescales existing X/Y/Z envelopes.
- **Editor details.** **Outputs** in Sources shows or hides the Out 1–4 bus section in both Rows and Strips. Timeline tooltips stay clear of key markers, interface text resists accidental selection, and Mix → Output has more consistent spacing.
- **Directivity converter for Windows.** The Windows archive includes `tools/` with **VerbDir Converter.cmd**, the executable and its helper files. CSV conversion works without Python. HDF5 SOFA needs Python 3 with numpy and h5py. **Set up SOFA support** checks and installs the packages. The launcher reports missing dependencies and missing executables.
- Fixed: Spiral shape no longer collapses when Start Z differs from End Z

## Compatibility

Verb Room 0.5.3 uses the existing 283 APVTS parameters plus 16 Mod Out outputs, with Bypass at index 299. Project states and `.verbroom` use format v2. Multi-turn keys add the optional `AzKey@azUnwrapped` attribute and retain the wrapped `az` fallback. WebView stays at contract 1, minor 2, with optional timing data.

Settled impulse comparisons of the Windows VST3 modules 0.5.2 and 0.5.3 passed all seven cases, with a maximum difference of `1.11758709e-08 FS` and an energy difference of at most `2.61782e-08 dB`. VSL Grand Hall, Modulation and Wide AmbiX3 matched bit for bit. Three old-state or preset reload cases passed, with a maximum difference of `3.7252903e-09 FS` and an energy difference of at most `2.31811e-08 dB`.

## Known limits

- **Follow DAW** and **Linked / Independent** are WebView preferences shared outside the project and presets.
- Live freehand capture into a movement path is planned for 0.6.
- Windows x64 uses AVX2/FMA and WebView2. macOS Universal uses WKWebView and Linux x86_64 uses the classic editor. Real-host verification of 0.5.3 on macOS and Linux is pending. Windows includes the converter folder. The macOS and Linux archives are built in CI and ship without that folder.
- The scene text formatter uses the classic locale and the ST-S1 test compares XML attributes by name. The fix for macOS `source_stems` check #5 still needs confirmation in macOS Universal CI.

## Test status

The owner verified the W2 and W2b timeline changes and the W3 automation workflow in REAPER on Windows. Local release verification uses automated WebView and C++ tests, a standalone VST3 test host, and the unpacked Windows converter.

Windows verification passed 315/315 Web UI tests, 9 schemas, 12 fixtures, 1,083 captured messages, all four VST3 smoke modes, and CSV and HDF5 SOFA conversion followed by profile validation from the unpacked archive. CTest passed 40/41 under load. The directivity CPU check passed when repeated separately. The historical E1 neutral-null and the Classic V04e minimum-height layout checks still show their known failures.
