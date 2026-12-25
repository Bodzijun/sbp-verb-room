# Verb Room 0.8.0 — CPU Mode for slower computers, lighter processing

[Українською](Release_0.8.0_uk.md) · [User manual](Manual_en.md) · [0.7.5 release notes](Release_0.7.5_en.md)

## What's new

- **CPU Mode: Full, Eco 1, Eco 2.** In **Settings → Tail · convolution** (Classic UI: **Decay**). **Full** is the default. **Eco 1** drops the weakest early reflections and keeps the direct sound, diffracted arrivals and the first eight reflections. **Eco 2** drops more and also uses linear delay interpolation for late reflections (after 12 ms) on non-coincident receivers. On our 27-group, 54-point test scene (48 kHz, 256 samples, i7-14700KF performance cores) mean block time was about 16–18 % lower in Eco 1 and 17–19 % lower in Eco 2; on efficiency cores Eco 2 reached 26 % with ORTF. In the stationary impulse comparisons, total and per-band energy changed by less than 0.05 dB in Eco 1 and less than 0.25 dB in Eco 2. Results depend on the CPU and the scene. The mode is saved in the DAW project and switches during playback without restarting the tail.
- **Cheaper early reflections in Full mode, same output.** On the same test scene, mean block time on performance cores is about 6–10 % lower for Decca and ORTF; the gain on efficiency cores is smaller or absent.
- **Lighter room changes.** The room-decay fit used by Freeze now runs outside the audio thread. The audio block that takes over a room change went from 585 to 148 µs on a performance core (1,201 to 307 µs on an efficiency core) in our measurement.
- **Lighter Motion tail hand-over.** The heaviest audio block of a Motion hand-over went from 584 to 482 µs on a performance core (1,138 to 941 µs on an efficiency core) in an AmbiX door room at 256 samples. The output is bit-identical.
- **Doors made of touching segments work in Motion.** Two leaves, glass or a transom that touch count as one opening. Before, such a door gave **Unavailable · `motion-door-topology-single-anchor`**.
- **Fixed: restored state overwritten by room defaults.** If a host loaded the plug-in, did not process audio for a moment and then restored a project or preset state, the default source and listener positions could replace the saved ones.

## Compatibility

- **Full is the default.** Projects saved before 0.8.0 open in **Full**. CPU Mode is kept in the DAW project only: it is not a host parameter and is not stored in `.verbroom` presets, A/B snapshots or Scene States. Older builds ignore it.
- **Sound.** In **Full**, output matched the 0.7.5 reference hashes bit-for-bit on our regression scenes. The intended difference is Motion on a door drawn as several touching segments, which now works.
- **Host parameters and formats.** No new host parameters: the VST3 layout is the same as in 0.7.5 (**Bypass** at index 303). The `.verbroom` format and the WebView contract version (1.7) are unchanged.

## Known limits

- **Several separate openings in Motion** (a corridor, a chain of rooms, two doors to the outside) still show **Unavailable · `motion-door-topology-single-anchor`**. Material keys switch and a listener who stays in place hears the same as in **Physics**, but a listener walking between the rooms is not followed: use **Physics** for that. A walk through two openings is planned for 0.8.1.
- **Big scenes remain heavy** on slower processors, and **AmbiX3 at 96 kHz with a 128-sample block** and many points still runs close to the CPU limit. See [Performance on slower CPUs](Manual_en.md#slow-cpu).
- In Scene States with acoustic overrides, Eco keeps all taps of the prepared early field, so the saving there can be smaller.
- Scene States (Preview) limits from 0.7.0 are unchanged. The Classic Space zone list (`V04e`) remains a known issue.

## Verification

CPU figures and bit-for-bit checks come from Windows x64 Release builds made during 0.8 development: state-bank tail hashes, `motion_test`, stem-bus and Echo hashes, and tests for CPU Mode, the Freeze fit, the Motion hand-over and door openings. macOS Universal and Linux x86_64 builds come from CI and have not been tested in real hosts.

## Packages

Each archive has a `.sha256` companion and includes `THIRD_PARTY_DIRECTIVITY.md`, presets, and the directivity converter in `tools/`. Close the DAW before replacing the entire VST3 bundle. See `INSTALL.txt` in each archive for platform requirements.

| Platform | Archive | Build |
| --- | --- | --- |
| Windows x64 | `VerbRoom-0.8.0-win64.zip` | Local Release, AVX2/FMA, static CRT (`/MT`). WebView2 or Classic. |
| macOS Universal | `VerbRoom-0.8.0-macos-universal.zip` | CI, arm64 and x86_64. WKWebView. |
| Linux x86_64 | `VerbRoom-0.8.0-linux-x86_64.tar.gz` | CI, Ubuntu 24.04 target. Classic. |

[Downloads](https://bodzijun.github.io/sbp-verb-room/#download) · [Packaging](Packaging_en.md)
