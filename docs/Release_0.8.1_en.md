# Verb Room 0.8.1 — walk through two openings in Motion

[Українською](Release_0.8.1_uk.md) · [User manual](Manual_en.md) · [0.8.0 release notes](Release_0.8.0_en.md)

## What's new

- **Motion follows a listener through two openings.** A corridor with two doors, a chain of three rooms, two doors from a house to the outside, or a door and an exterior window: walk through them and the tail follows you from space to space. The openings are the ones a Scene State key changes. The engine prepares a pose graph (up to 8 listener poses) in the background; no new switch or setting. Before, such scenes showed **Unavailable · `motion-door-topology-single-anchor`**. See [Motion through two openings](Manual_en.md#motion-openings).
- **You can see the graph being built.** Scene States shows **Building graph (N/M)** and the status line shows **Motion: building graph (N/M)…**. **Ready** appears only when the graph is complete.
- **Shorter graph build.** The work after ray tracing now runs in parallel. On our two-halls-and-corridor test scene (i7-14700KF, Windows) the graph was ready in about 21 s instead of 23–25 s, and in about 33 s instead of 39 s with the process in the background (9–18 % less across our runs). The result is byte-identical.
- **Fixed: an occasional silent audio block.** If the interface, a project save or a room change held the engine at the moment of an audio block, that whole block, dry signal included, could come out silent.
- **Fixed: a stutter after a room rebuild in Motion.** In scenes with Scene States and up to four acoustic points, a buzz of about 0.3 s could play right after a rebuild while a non-base state (for example an open door) was sounding. The defect dates back to 0.7.0.

## Compatibility

- **Sound.** Scenes with one controlled opening or none behave as in 0.8.0, and the reference hashes of our regression scenes are unchanged. The intended difference is **Motion** in scenes with several openings that fit the graph.
- **Cost of the graph.** The states with their pose graph took about 30–158 MB of the 256 MB budget on our test scenes. Walking with the graph costs about the same audio CPU as walking through a single door, which is about 1.6× of what the same scene cost in 0.8.0, where the walk was not followed.
- **Host parameters and formats.** No new host parameters: the VST3 layout is the same as in 0.8.0 (**Bypass** at index 303). The `.verbroom` format and the WebView contract version (1.7) are unchanged. The pose graph is not saved; it is rebuilt after loading.

## Known limits

- **Graph limits:** at most 3 openings and 8 listener poses (three openings only when all of them are between the same two rooms), no rings of rooms, and a solid global ceiling without floor or ceiling plates. Outside these limits Motion keeps one anchor, as before: use **Physics** for a walking listener. Longer chains and rings are planned for 0.9.
- **Building takes time:** from about 5 s to tens of seconds in our measurements, and several minutes on a busy computer. Until it is ready, movement through the openings is not followed. The plug-in does not wait for the graph during an offline render: start it after **Ready**.
- **Editing while walking:** after an edit the graph is rebuilt, and the tail level can jump if the listener is far from the authored position (up to about 14 dB in our tests).
- **Accuracy:** on the tested scenes (Stereo, 48 kHz) the late tail stayed within 3.7 dB of **Physics**, except outside a house with the doors closed, where a source inside can be up to about 15 dB louder on a very quiet tail. The AmbiX and 88.2/96 kHz graph, which keeps fewer poses in some scenes, was not measured this way.
- **Big scenes remain heavy** on slower processors, and **AmbiX3 at 96 kHz with a 128-sample block** and many points still runs close to the CPU limit. See [Performance on slower CPUs](Manual_en.md#slow-cpu).
- Scene States (Preview) limits from 0.7.0 are unchanged. The Classic Space zone list (`V04e`) remains a known issue.

## Verification

Timing, level and bit-for-bit figures come from Windows x64 Release builds made during 0.8.1 development: state-bank tail hashes, the Motion hand-over hash, pose-graph tests (walking, accuracy against Physics, preset round trip) and a test for the silent block. macOS Universal and Linux x86_64 builds come from CI and have not been tested in real hosts.

## Packages

Each archive has a `.sha256` companion and includes `THIRD_PARTY_DIRECTIVITY.md`, presets, and the directivity converter in `tools/`. Close the DAW before replacing the entire VST3 bundle. See `INSTALL.txt` in each archive for platform requirements.

| Platform | Archive | Build |
| --- | --- | --- |
| Windows x64 | `VerbRoom-0.8.1-win64.zip` | Local Release, AVX2/FMA, static CRT (`/MT`). WebView2 or Classic. |
| macOS Universal | `VerbRoom-0.8.1-macos-universal.zip` | CI, arm64 and x86_64. WKWebView. |
| Linux x86_64 | `VerbRoom-0.8.1-linux-x86_64.tar.gz` | CI, Ubuntu 24.04 target. Classic. |

[Downloads](https://bodzijun.github.io/sbp-verb-room/#download) · [Packaging](Packaging_en.md)
